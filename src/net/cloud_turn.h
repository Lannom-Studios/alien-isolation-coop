#pragma once
// The co-op link through Cloudflare's relay, part 1: the TURN client.
//
// Each player gets an address on Cloudflare's TURN relay and sends only to the relay. So no router has to let anything
// in, and neither player learns the other's address. The protocol is RFC 8656 over UDP. A Turn is one allocation, which
// is kept alive, with a channel to the partner's relayed address. cloud_link.h has two of them, and hears when one is
// lost.
//
// Nothing here needs the game, so the link test (tests/link) runs it alone. Every call is made under the link's lock
// (cloud_link.h).
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mswsock.h> // SIO_UDP_CONNRESET
#include <Windows.h>
#include <bcrypt.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "bcrypt.lib")

namespace coopcloud
{
typedef std::vector<uint8_t> Bytes;
struct Addr // An IPv4 address, host byte order. The relay gives out no other kind.
{
    uint32_t ip = 0;
    uint16_t port = 0;
    bool operator==(const Addr& o) const { return ip == o.ip && port == o.port; }
    bool operator!=(const Addr& o) const { return !(*this == o); }
    bool Set() const { return ip != 0 && port != 0; }
    std::string Text() const
    {
        char t[32];
        sprintf_s(t, "%u.%u.%u.%u:%u", ip >> 24, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255, (unsigned)port);
        return t;
    }
    static Addr Parse(const char* t)
    {
        unsigned a, b, c, d, p;
        char end;
        Addr r;
        if (t && sscanf_s(t, "%u.%u.%u.%u:%u%c", &a, &b, &c, &d, &p, &end, 1) == 5 && a < 256 && b < 256 && c < 256 &&
            d < 256 && p > 0 && p < 65536)
        {
            r.ip = a << 24 | b << 16 | c << 8 | d;
            r.port = (uint16_t)p;
        }
        return r;
    }
};

#ifdef COOPCLOUD_TEST
static uint32_t g_msShift = 0; // Moves the clock, to test with a PC that has been on for weeks
#else
static const uint32_t g_msShift = 0;
#endif
static uint32_t Ms() // In ms, compared signed (Since, Due): a stamp may be a tick ahead of another thread's `now`
{
    static LARGE_INTEGER f = {};
    LARGE_INTEGER c;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (uint32_t)(c.QuadPart / (f.QuadPart / 1000)) + g_msShift;
}
static inline int32_t Since(uint32_t then, uint32_t now)
{
    return (int32_t)(now - then);
}
static inline bool Due(uint32_t at, uint32_t now)
{
    return (int32_t)(now - at) >= 0;
}
static bool Random(void* p, size_t n)
{
    return BCryptGenRandom(nullptr, (PUCHAR)p, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG) >= 0;
}

// ---- the wire: one datagram to the relay (the link test loses, doubles and delays some) ----
#ifdef COOPCLOUD_TEST
struct Fault
{
    double loss = 0, dup = 0;
    int delayMs = 0, jitterMs = 0;
    std::vector<SOCKET> noOut, noIn; // Nothing gets out of these any more, or in: the relay has forgotten them
    bool deaf = false; // Nothing gets in at all
    bool strict = false; // Every address on the relay has an IP of its own: none of an unknown address gets through
};
static Fault g_fault;
static bool Cut(const std::vector<SOCKET>& v, SOCKET s)
{
    for (SOCKET x : v)
        if (x == s) return true;
    return false;
}
static void Mend(SOCKET s) // Its number may come again for a new socket
{
    for (std::vector<SOCKET>* v : {&g_fault.noOut, &g_fault.noIn})
        for (size_t i = v->size(); i-- > 0;)
            if ((*v)[i] == s) v->erase(v->begin() + i);
}
struct Held
{
    uint32_t at;
    SOCKET s;
    sockaddr_in to;
    Bytes b;
};
static std::vector<Held> g_held;
static double Dice()
{
    uint32_t r = 0;
    Random(&r, 4);
    return r / 4294967296.0;
}
static void WireFlush(uint32_t now)
{
    for (size_t i = 0; i < g_held.size();)
    {
        if (!Due(g_held[i].at, now))
        {
            i++;
            continue;
        }
        sendto(g_held[i].s, (const char*)g_held[i].b.data(), (int)g_held[i].b.size(), 0, (const sockaddr*)&g_held[i].to,
            sizeof(sockaddr_in));
        g_held.erase(g_held.begin() + i);
    }
}
#endif
static bool WireSend(SOCKET s, const Addr& to, const uint8_t* p, int n)
{
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(to.ip);
    a.sin_port = htons(to.port);
#ifdef COOPCLOUD_TEST
    if (Dice() < g_fault.loss || Cut(g_fault.noOut, s)) return true; // Lost, and nobody is told, as in a real network
    for (int copies = Dice() < g_fault.dup ? 2 : 1; copies > 1 || g_fault.delayMs || g_fault.jitterMs; copies--)
    {
        if (!copies) return true;
        g_held.push_back({Ms() + (uint32_t)(g_fault.delayMs + Dice() * g_fault.jitterMs), s, a, Bytes(p, p + n)});
    }
#endif
    return sendto(s, (const char*)p, n, 0, (const sockaddr*)&a, sizeof(a)) == n; // Non-blocking: a full buffer drops it
}

// ---- STUN messages (RFC 8489), signed with HMAC-SHA1 under the relay's long-term credentials ----
static const uint32_t STUN_COOKIE = 0x2112A442;
enum : uint16_t
{
    STUN_ALLOCATE = 0x003,
    STUN_REFRESH = 0x004,
    STUN_DATA_IND = 0x017,
    STUN_BIND = 0x009,
    STUN_OK = 0x100,
    STUN_REFUSED = 0x110
};
enum : uint16_t
{
    SA_USERNAME = 0x0006,
    SA_INTEGRITY = 0x0008,
    SA_ERROR = 0x0009,
    SA_CHANNEL = 0x000C,
    SA_LIFETIME = 0x000D,
    SA_PEER = 0x0012,
    SA_DATA = 0x0013,
    SA_REALM = 0x0014,
    SA_NONCE = 0x0015,
    SA_RELAYED = 0x0016,
    SA_TRANSPORT = 0x0019
};
static inline uint16_t R16(const uint8_t* p)
{
    return (uint16_t)(p[0] << 8 | p[1]);
}
static inline uint32_t R32(const uint8_t* p)
{
    return (uint32_t)R16(p) << 16 | R16(p + 2);
}

static bool Digest(const wchar_t* alg, const uint8_t* key, size_t kn, const uint8_t* p, size_t n, uint8_t* out,
    size_t on) // MD5 without a key, HMAC-SHA1 with one
{
    BCRYPT_ALG_HANDLE a = nullptr;
    BCRYPT_HASH_HANDLE h = nullptr;
    bool ok = false;
    if (BCryptOpenAlgorithmProvider(&a, alg, nullptr, key ? BCRYPT_ALG_HANDLE_HMAC_FLAG : 0) < 0) return false;
    if (BCryptCreateHash(a, &h, nullptr, 0, (PUCHAR)key, (ULONG)(key ? kn : 0), 0) >= 0)
    {
        ok = BCryptHashData(h, (PUCHAR)p, (ULONG)n, 0) >= 0 && BCryptFinishHash(h, out, (ULONG)on, 0) >= 0;
        BCryptDestroyHash(h);
    }
    BCryptCloseAlgorithmProvider(a, 0);
    return ok;
}

struct StunOut
{
    Bytes b;
    StunOut(uint16_t type, const uint8_t id[12])
    {
        U16(type);
        U16(0);
        U32(STUN_COOKIE);
        b.insert(b.end(), id, id + 12);
    }
    void U16(unsigned v)
    {
        b.push_back((uint8_t)(v >> 8));
        b.push_back((uint8_t)v);
    }
    void U32(uint32_t v)
    {
        U16(v >> 16);
        U16(v & 0xFFFF);
    }
    void Raw(uint16_t at, const void* p, size_t n)
    {
        U16(at);
        U16((unsigned)n);
        const uint8_t* q = (const uint8_t*)p;
        b.insert(b.end(), q, q + n);
        while (b.size() & 3) b.push_back(0);
    }
    void Text(uint16_t at, const std::string& t) { Raw(at, t.data(), t.size()); }
    void Num(uint16_t at, uint32_t v)
    {
        U16(at);
        U16(4);
        U32(v);
    }
    void Address(uint16_t at, const Addr& a)
    {
        U16(at);
        U16(8);
        U16(1);
        U16(a.port ^ (STUN_COOKIE >> 16));
        U32(a.ip ^ STUN_COOKIE);
    }
    void Length(size_t n)
    {
        b[2] = (uint8_t)(n >> 8);
        b[3] = (uint8_t)n;
    }
    // The signature covers everything before it, and the length in the header already counts the signature itself.
    void Finish(const uint8_t* key)
    {
        if (key)
        {
            uint8_t mac[20];
            Length(b.size() - 20 + 24);
            Digest(BCRYPT_SHA1_ALGORITHM, key, 16, b.data(), b.size(), mac, 20);
            Raw(SA_INTEGRITY, mac, 20);
        }
        Length(b.size() - 20);
    }
};

struct StunIn
{
    const uint8_t* b;
    int n;
    bool ok;
    StunIn(const uint8_t* p, int len) : b(p), n(len)
    {
        ok = len >= 20 && !(p[0] & 0xC0) && R32(p + 4) == STUN_COOKIE && 20 + R16(p + 2) == len && !(len & 3);
        for (int at = 20; ok && at < n;)
        {
            ok = n - at >= 4 && ((R16(b + at + 2) + 3) & ~3) <= n - at - 4;
            if (ok) at += 4 + ((R16(b + at + 2) + 3) & ~3);
        }
    }
    uint16_t Type() const { return R16(b); }
    const uint8_t* Find(uint16_t what, int* len) const
    {
        for (int at = 20; at < n; at += 4 + ((R16(b + at + 2) + 3) & ~3))
            if (R16(b + at) == what)
            {
                *len = R16(b + at + 2);
                return b + at + 4;
            }
        return nullptr;
    }
    bool Text(uint16_t what, std::string* out) const
    {
        int l;
        const uint8_t* p = Find(what, &l);
        if (p) out->assign((const char*)p, (size_t)l);
        return p != nullptr;
    }
    uint32_t Num(uint16_t what, uint32_t none) const
    {
        int l;
        const uint8_t* p = Find(what, &l);
        return p && l == 4 ? R32(p) : none;
    }
    Addr Address(uint16_t what) const
    {
        int l;
        Addr a;
        const uint8_t* p = Find(what, &l);
        if (p && l == 8 && p[1] == 1)
        {
            a.port = (uint16_t)(R16(p + 2) ^ (STUN_COOKIE >> 16));
            a.ip = R32(p + 4) ^ STUN_COOKIE;
        }
        return a;
    }
    int Error() const
    {
        int l;
        const uint8_t* p = Find(SA_ERROR, &l);
        return p && l >= 4 ? (p[2] & 7) * 100 + p[3] : 0;
    }
    bool SignedWith(const uint8_t* key) const
    {
        int l;
        const uint8_t* p = Find(SA_INTEGRITY, &l);
        if (!p || l != 20) return false;
        Bytes part(b, p - 4);
        const size_t len = part.size() - 20 + 24;
        part[2] = (uint8_t)(len >> 8);
        part[3] = (uint8_t)len;
        uint8_t mac[20];
        return Digest(BCRYPT_SHA1_ALGORITHM, key, 16, part.data(), part.size(), mac, 20) && !memcmp(mac, p, 20);
    }
};

// ---- the client ----
struct TurnCreds
{
    std::string user, pass;
    Addr server;
    uint16_t altPort = 0;
}; // altPort: the relay's second port, for a network that blocks the first

struct Turn
{
    enum State
    {
        OFF,
        ASKING,
        UP,
        FAILED
    };
    enum
    {
        RETRY_MS = 500,
        ANSWER_MS = 5000, // How long the relay may take for an answer
        LIFETIME = 600,
        CHANNEL_MS = 240000
    }; // CHANNEL_MS: when a channel is renewed. The relay keeps it for 10 minutes, but its permission only for 5.
    struct Req
    {
        uint8_t id[12];
        uint16_t what;
        int chan;
        Bytes msg;
        uint32_t first, next;
        int sends;
    };
    struct Chan
    {
        Addr peer;
        uint16_t no;
        bool bound, asking;
        uint32_t renewAt;
    };
    typedef void (*Deliver)(const uint8_t* p, int n, const Addr& from, uint32_t now);

    SOCKET s = INVALID_SOCKET;
    State st = OFF;
    Addr server, relayed;
    TurnCreds c;
    std::string made, realm, nonce, why;
    int code = 0; // made: with which user name the address was asked for. why, code: the reason of a failure.
    uint8_t key[16];
    bool haveKey = false, refreshing = false;
    uint32_t refreshAt = 0, heardAt = 0; // heardAt: the last sign of life from the relay
    int patience = ANSWER_MS; // How long it may take for an answer about the address that it has given
    std::vector<Req> reqs;
    std::vector<Chan> chans;
    int cur = -1;
    uint16_t nextNo = 0x4000;
    long badSends = 0;

    void MakeKey()
    {
        const std::string j = c.user + ":" + realm + ":" + c.pass;
        haveKey = Digest(BCRYPT_MD5_ALGORITHM, nullptr, 0, (const uint8_t*)j.data(), j.size(), key, 16);
    }
    void Fail(int errorCode, const char* text)
    {
        if (st == FAILED) return;
        st = FAILED;
        code = errorCode;
        why = text;
    }

    bool Open(const TurnCreds& creds, bool secondPort, uint32_t now)
    {
        Close(false);
        c = creds;
        made = c.user;
        server = c.server;
        if (secondPort && c.altPort) server.port = c.altPort;
        s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (s == INVALID_SOCKET)
        {
            Fail(0, "no network socket");
            return false;
        }
        u_long on = 1;
        ioctlsocket(s, FIONBIO, &on);
        int big = 1 << 20;
        setsockopt(s, SOL_SOCKET, SO_RCVBUF, (const char*)&big, sizeof(big));
        setsockopt(s, SOL_SOCKET, SO_SNDBUF, (const char*)&big, sizeof(big));
        BOOL off = FALSE;
        DWORD got = 0;
        // An answer that the relay can't be reached (ICMP) must not come back as an error of the next recvfrom.
        WSAIoctl(s, SIO_UDP_CONNRESET, &off, sizeof(off), nullptr, 0, &got, nullptr, nullptr);
        sockaddr_in a = {};
        a.sin_family = AF_INET;
        bind(s, (const sockaddr*)&a, sizeof(a));
        st = ASKING;
        code = 0;
        why.clear();
        Ask(STUN_ALLOCATE, -1, now);
        return true;
    }
    // giveBack: end the allocation with a refresh that asks for no time. Without that it lapses by itself.
    void Close(bool giveBack)
    {
        if (s != INVALID_SOCKET)
        {
            if (giveBack && st == UP)
            {
                uint8_t id[12];
                Random(id, 12);
                const Bytes m = Build(STUN_REFRESH, -1, id, 0);
                WireSend(s, server, m.data(), (int)m.size());
            }
#ifdef COOPCLOUD_TEST
            for (Held& h : g_held) h.at = 0;
            WireFlush(1);
            Mend(s);
#endif
            closesocket(s);
        }
        s = INVALID_SOCKET;
        st = OFF;
        relayed = Addr();
        reqs.clear();
        chans.clear();
        cur = -1;
        nextNo = 0x4000;
        haveKey = refreshing = false;
        realm.clear();
        nonce.clear();
    }
    void Renew(const TurnCreds& creds, uint32_t now) // Newer credentials for the same allocation
    {
        c.user = creds.user;
        c.pass = creds.pass;
        if (haveKey) MakeKey();
        refreshAt = now;
    }

    Bytes Build(uint16_t what, int chan, const uint8_t id[12], uint32_t lifetime) const
    {
        StunOut m(what, id);
        if (what == STUN_ALLOCATE) m.Num(SA_TRANSPORT, 17u << 24); // UDP
        if (what == STUN_BIND)
        {
            m.Num(SA_CHANNEL, (uint32_t)chans[chan].no << 16);
            m.Address(SA_PEER, chans[chan].peer);
        }
        else
            m.Num(SA_LIFETIME, lifetime);
        if (haveKey)
        {
            m.Text(SA_USERNAME, c.user);
            m.Text(SA_REALM, realm);
            m.Text(SA_NONCE, nonce);
        }
        m.Finish(haveKey ? key : nullptr);
        return m.b;
    }
    void Ask(uint16_t what, int chan, uint32_t now)
    {
        Req r;
        Random(r.id, 12);
        r.what = what;
        r.chan = chan;
        r.msg = Build(what, chan, r.id, LIFETIME);
        r.first = now;
        r.next = now + RETRY_MS / 2;
        r.sends = 1;
        if (!WireSend(s, server, r.msg.data(), (int)r.msg.size())) badSends++;
        if (what == STUN_REFRESH) refreshing = true;
        if (what == STUN_BIND) chans[chan].asking = true;
        reqs.push_back(r);
    }
    // Whom to talk to from here on. An earlier address isn't renewed, and its channel number can't be reused.
    void Peer(const Addr& peer)
    {
        if (cur >= 0 && chans[cur].peer == peer) return;
        for (size_t i = 0; i < chans.size(); i++)
            if (chans[i].peer == peer)
            {
                cur = (int)i;
                return;
            }
        chans.push_back({peer, nextNo++, false, false, 0});
        cur = (int)chans.size() - 1;
    }
    bool Bound(const Addr& peer) const { return st == UP && cur >= 0 && chans[cur].bound && chans[cur].peer == peer; }
    bool Send(const uint8_t* p, int n) // To the partner, through the channel
    {
        uint8_t b[1500];
        if (n + 4 > (int)sizeof(b)) return false;
        const uint16_t no = chans[cur].no;
        b[0] = (uint8_t)(no >> 8);
        b[1] = (uint8_t)no;
        b[2] = (uint8_t)(n >> 8);
        b[3] = (uint8_t)n;
        memcpy(b + 4, p, (size_t)n);
        return WireSend(s, server, b, n + 4);
    }

    // Asks whether the address and the channel are still there.
    void Check(uint32_t now)
    {
        refreshAt = now;
        if (cur >= 0 && chans[cur].bound) chans[cur].renewAt = now;
    }

    void Tick(uint32_t now)
    {
        if (st != ASKING && st != UP) return;
        for (Req& r : reqs)
        {
            if (Since(r.first, now) >= (r.what == STUN_ALLOCATE ? ANSWER_MS : patience))
            {
                Fail(0, "the relay doesn't answer");
                return;
            }
            if (!Due(r.next, now)) continue;
            if (!WireSend(s, server, r.msg.data(), (int)r.msg.size())) badSends++;
            r.sends++;
            r.next = now + (r.sends < 4 ? RETRY_MS / 2 : RETRY_MS);
        }
        if (st != UP) return;
        if (!refreshing && Due(refreshAt, now)) Ask(STUN_REFRESH, -1, now);
        if (cur >= 0 && !chans[cur].asking && (!chans[cur].bound || Due(chans[cur].renewAt, now)))
            Ask(STUN_BIND, cur, now);
    }
    void OnDatagram(const uint8_t* p, int n, uint32_t now, Deliver deliver)
    {
        heardAt = now;
        if (n >= 4 && (p[0] & 0xC0) == 0x40)
        { // Channel data: the channel's number, the length, then what the partner sent
            const uint16_t no = R16(p);
            const int len = R16(p + 2);
            if (len <= n - 4)
                for (const Chan& ch : chans)
                    if (ch.no == no)
                    {
                        deliver(p + 4, len, ch.peer, now);
                        return;
                    }
            return;
        }
        const StunIn m(p, n);
        if (!m.ok) return;
        if (m.Type() == STUN_DATA_IND)
        {
#ifdef COOPCLOUD_TEST
            if (g_fault.strict) return;
#endif
            int l;
            const uint8_t* d = m.Find(SA_DATA, &l);
            if (d) deliver(d, l, m.Address(SA_PEER), now);
            return;
        } // From an address that has no channel yet
        size_t i = 0;
        while (i < reqs.size() && memcmp(reqs[i].id, p + 8, 12)) i++;
        if (i == reqs.size()) return; // Answered already
        const uint16_t what = reqs[i].what;
        const int chan = reqs[i].chan;
        const bool good = m.Type() == (what | STUN_OK);
        if (!good && m.Type() != (what | STUN_REFUSED)) return;
        if (good && haveKey && !m.SignedWith(key)) return; // Not from the relay: nobody else has the key
        reqs.erase(reqs.begin() + i);
        if (what == STUN_REFRESH) refreshing = false;
        if (what == STUN_BIND) chans[chan].asking = false;
        if (good)
        {
            if (what == STUN_BIND)
            {
                chans[chan].bound = true;
                chans[chan].renewAt = now + CHANNEL_MS;
                return;
            }
            if (what == STUN_ALLOCATE)
            {
                relayed = m.Address(SA_RELAYED);
                if (!relayed.Set())
                {
                    Fail(0, "the relay gave no address");
                    return;
                }
                st = UP;
            }
            const uint32_t life = m.Num(SA_LIFETIME, LIFETIME);
            refreshAt = now + (life > 120 ? life - 60 : life / 2) * 1000;
            return;
        }
        const int e = m.Error();
        std::string v;
        if ((e == 401 && what == STUN_ALLOCATE && !haveKey) || (e == 438 && haveKey))
        {
            // The first request goes out unsigned, and the refusal says what to sign with (401). A nonce expires at
            // some point (438), and the refusal brings the next one.
            if (m.Text(SA_REALM, &v)) realm = v;
            if (!m.Text(SA_NONCE, &nonce) || realm.empty())
            {
                Fail(e, "the relay asked for credentials without saying what for");
                return;
            }
            MakeKey();
            Ask(what, chan, now);
            return;
        }
        char t[80];
        sprintf_s(t, "the relay refused %s (%d)",
            what == STUN_ALLOCATE  ? "an address"
            : what == STUN_REFRESH ? "to keep the address"
                                   : "the partner's address",
            e);
        if (what == STUN_BIND && e == 403)
        {
            chans[chan].asking = true;
            why = t;
            return;
        } // The relay doesn't send to that address. `asking` stays set, so only a newer address is asked for.
        Fail(e, t);
    }
};
} // namespace coopcloud
