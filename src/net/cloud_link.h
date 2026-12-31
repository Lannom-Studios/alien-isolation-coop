#pragma once
// The co-op link through Cloudflare's relay, part 2: what goes between the two players.
//
// Every packet is sealed end to end with keys that only the two players can work out (X25519, then XChaCha20-Poly1305,
// both from Monocypher). The relay sees noise, a stranger's packet is dropped, and a counter refuses a packet that
// comes twice.
//
// On top of that there are the two kinds of messages that Steam's P2P has too: unreliable ones, and reliable ones that
// arrive in order (split when long, sent again until acknowledged). A keepalive repeats this player's lobby state, so
// the next one makes good for a lost one.
//
// One thread owns the socket (NetMain). Everything else calls in under one lock.
#include "net/cloud_turn.h"
#include "monocypher.h"
#include <cstdarg>
#include <deque>

namespace coopcloud
{
enum
{
    // The longest unreliable message, the same as with Steam. With everything around it, it stays under the 1280 bytes
    // that any path carries.
    MSG_MAX = 1200,
    REL_MAX = 64 * 1024, // The longest reliable message
    FRAG = 1160,
    WINDOW = 64,
    QUEUE_MAX = 1 << 20,
    INBOX_MAX = 4096,
    STATE_MAX = 256,
    PACKET_MAX = 1300,
    SEAL = 24 /* counter 8, tag 16 */
};
enum : uint8_t
{
    P_KEEP = 1,
    P_MSG = 2,
    P_FRAG = 3,
    P_ACK = 4,
    P_BYE = 5,
    P_HAS_ACK = 0x80
};
enum : uint8_t
{
    FF_FIRST = 1,
    FF_LAST = 2
};

struct TxFrag
{
    uint32_t seq, lastMs;
    uint8_t ff;
    int sends;
    bool acked;
    Bytes d;
};
struct RxSlot
{
    bool have = false;
    uint8_t ff = 0;
    Bytes d;
};
struct Message
{
    Bytes d;
    bool reliable;
};
struct Counts
{
    long sentPkt, recvPkt;
    long long sentBytes, recvBytes;
    long resent, twice, refused, inboxFull, queueFull, tooLong;
};

// What belongs to one key of the partner. A partner who restarts has a new key, and all of this starts over.
struct Session
{
    bool on = false, heard = false;
    uint8_t peerPub[32] = {}, txKey[32] = {}, rxKey[32] = {};
    Addr peerRelay;
    uint32_t startedMs = 0, lastHeard = 0, lastKeep = 0;
    uint64_t txCount = 0, rxMax = 0, rxGood = 0, rxFirst = 0;
    uint32_t seen[64] = {}; // Which of the last 2016 packets were received, one bit for each counter (RFC 6479)
    std::deque<TxFrag> tx;
    uint32_t txNext = 1;
    size_t txBytes = 0;
    RxSlot rx[WINDOW];
    uint32_t rxNext = 1;
    Bytes joined;
    bool joining = false;
    int ackDue = 0;
    uint32_t ackSince = 0;
    bool rttSet = false;
    float srtt = 0, rttVar = 0;
    uint32_t pingT = 0, pingAt = 0;
    bool pingSet = false, deaf = false; // deaf: the partner says that nothing arrives from here

    bool Fresh(uint64_t c) const
    {
        return c && (c > rxMax || (rxMax - c < 2016 && !(seen[(c >> 5) & 63] >> (c & 31) & 1)));
    }
    void Mark(uint64_t c)
    {
        if (c > rxMax)
        {
            uint64_t blocks = (c >> 5) - (rxMax >> 5);
            if (blocks > 64) blocks = 64;
            for (uint64_t k = 1; k <= blocks; k++) seen[((rxMax >> 5) + k) & 63] = 0;
            rxMax = c;
        }
        seen[(c >> 5) & 63] |= 1u << (c & 31);
        rxGood++;
        if (!rxFirst || c < rxFirst) rxFirst = c;
    }
    double Loss() const
    {
        return rxGood ? 100.0 * (1.0 - (double)rxGood / (double)(rxMax - rxFirst + 1)) : 0;
    } // In percent, from the first packet that arrived. Those sent while the line was still being made don't count.
    void Rtt(float ms) // RFC 6298
    {
        if (ms < 0 || ms > 10000) return;
        if (!rttSet)
        {
            rttSet = true;
            srtt = ms;
            rttVar = ms / 2;
            return;
        }
        const float off = ms > srtt ? ms - srtt : srtt - ms;
        rttVar += (off - rttVar) / 4;
        srtt += (ms - srtt) / 8;
    }
    // How many ms to wait for an acknowledgement before a piece is sent again. It grows with each try, but only up to a
    // second, or to the line's own time if that is longer, because everything after a lost piece has to wait too.
    int Rto(int sends) const
    {
        float r = rttSet ? srtt + 4 * rttVar : 300;
        if (r < 60) r = 60;
        const float most = r > 1000 ? r : 1000;
        for (int k = 1; k < sends && r < most; k++) r *= 1.5f;
        if (r > most) r = most;
        return (int)(r > 2000 ? 2000 : r);
    }
};

static CRITICAL_SECTION g_cs;
struct Lock
{
    Lock() { EnterCriticalSection(&g_cs); }
    ~Lock() { LeaveCriticalSection(&g_cs); }
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
};
static HANDLE g_netWake = nullptr, g_webWake = nullptr;
// What the threads change is made once and never destroyed. When the game exits, they are ended wherever they are, even
// in the middle of a change.
//
// Log lines that were written under the lock wait here. WebMain prints them outside it, because printing waits for the
// disk.
static std::vector<std::string>& g_say = *new std::vector<std::string>;
static void Say(const char* fmt, ...)
{
    char t[320];
    va_list a;
    va_start(a, fmt);
    vsnprintf(t, sizeof(t), fmt, a);
    va_end(a);
    if (g_say.size() < 200) g_say.push_back(t);
}
static Turn& T = *new Turn;
static Session& S = *new Session;
static Counts C;
// Set by cloud_room.h: whether to hold an address on the relay, with which credentials, and who the two players are.
static bool g_want = false, g_iHost = false, g_haveCreds = false, g_credsBad = false, g_byeSeen = false;
static TurnCreds& g_creds = *new TurnCreds;
static char g_code[8] = "";
static uint8_t g_sk[32], g_pk[32];
static int g_allocFails = 0;
static uint32_t g_allocAt = 0, g_upAt = 0, g_probeAt = 0;
static bool g_secondPort = false;
static std::string& g_relayTrouble = *new std::string;
static long g_sessions = 0;
static std::deque<Message>& g_inbox = *new std::deque<Message>;
static int g_inboxLoose = 0;
static uint8_t g_myState[STATE_MAX], g_peerState[STATE_MAX];
static int g_myStateN = 0, g_peerStateN = 0;
static bool g_stateNews = false;

static bool LinkedAt(uint32_t now)
{
    return S.on && S.heard && Since(S.lastHeard, now) < 10000;
}

// From this player's secret key and the partner's public one, for this room and these two players alone.
static bool MakeKeys()
{
    uint8_t shared[32], out[64], msg[8 + 8 + 64] = "AICOOP1";
    static const uint8_t zero[32] = {};
    crypto_x25519(shared, g_sk, S.peerPub);
    if (!crypto_verify32(shared, zero)) return false; // A public key that gives everyone the same answer
    memcpy(msg + 8, g_code, 8);
    memcpy(msg + 16, g_iHost ? g_pk : S.peerPub, 32);
    memcpy(msg + 48, g_iHost ? S.peerPub : g_pk, 32);
    crypto_blake2b_keyed(out, 64, shared, 32, msg, sizeof(msg));
    memcpy(S.txKey, out + (g_iHost ? 0 : 32), 32);
    memcpy(S.rxKey, out + (g_iHost ? 32 : 0), 32);
    crypto_wipe(shared, sizeof(shared));
    crypto_wipe(out, sizeof(out));
    return true;
}
static void DropSession()
{
    S = Session();
    g_inbox.clear();
    g_inboxLoose = 0;
    g_peerStateN = 0;
}
static uint8_t g_leftPub[32];
// The partner who has left. Their key isn't taken again, because a second session with it would count from 0 again.
// When they come back, they have another one.
static bool g_leftSet = false;
static void PartnerLeft()
{
    if (S.on)
    {
        memcpy(g_leftPub, S.peerPub, 32);
        g_leftSet = true;
    }
    DropSession();
}
static bool HasLeft(const uint8_t pub[32])
{
    return g_leftSet && !memcmp(g_leftPub, pub, 32);
}
static bool SetPartner(const uint8_t pub[32], const Addr& relay) // True: someone new, or the same player restarted
{
    if (S.on && !memcmp(S.peerPub, pub, 32))
    {
        S.peerRelay = relay;
        return false;
    }
    DropSession();
    memcpy(S.peerPub, pub, 32);
    S.peerRelay = relay;
    S.on = MakeKeys();
    S.startedMs = Ms();
    S.lastKeep = S.startedMs - 60000;
    g_byeSeen = false;
    if (S.on) g_sessions++;
    return S.on;
}

// ---- packets ----
// Writes the type, and what has arrived here if there is news of that: the next piece awaited, and which of the 63
// after it are in. Returns the length.
static int Begin(uint8_t* p, uint8_t type)
{
    p[0] = type;
    if (!S.ackDue) return 1;
    uint64_t bits = 0;
    for (int i = 0; i < WINDOW - 1; i++)
        if (S.rx[(S.rxNext + 1 + i) % WINDOW].have) bits |= 1ull << i;
    p[0] |= P_HAS_ACK;
    memcpy(p + 1, &S.rxNext, 4);
    memcpy(p + 5, &bits, 8);
    S.ackDue = 0;
    return 13;
}
static bool Seal(const uint8_t* p, int n)
{
    uint8_t b[SEAL + PACKET_MAX], nonce[24] = {};
    if (n > PACKET_MAX || !S.on || !T.Bound()) return false;
    const uint64_t c = ++S.txCount;
    memcpy(nonce, &c, 8);
    memcpy(b, &c, 8);
    crypto_aead_lock(b + SEAL, b + 8, S.txKey, nonce, nullptr, 0, p, (size_t)n);
    if (!T.Send(b, SEAL + n)) return false;
    C.sentPkt++;
    C.sentBytes += SEAL + n;
    return true;
}
static void SendKeep(uint32_t now)
{
    uint8_t p[PACKET_MAX];
    if (!T.Bound()) return;
    int n = Begin(p, P_KEEP);
    const uint16_t held = S.pingSet && Since(S.pingAt, now) < 60000 ? (uint16_t)Since(S.pingAt, now) : 0xFFFF;
    memcpy(p + n, &now, 4);
    memcpy(p + n + 4, &S.pingT, 4);
    memcpy(p + n + 8, &held, 2);
    n += 10;
    memcpy(p + n, g_myState, (size_t)g_myStateN);
    n += g_myStateN;
    Seal(p, n);
    S.lastKeep = now;
    g_stateNews = false;
}
static void SendFrag(TxFrag& f, uint32_t now)
{
    uint8_t p[PACKET_MAX];
    int n = Begin(p, P_FRAG);
    memcpy(p + n, &f.seq, 4);
    p[n + 4] = f.ff;
    n += 5;
    memcpy(p + n, f.d.data(), f.d.size());
    n += (int)f.d.size();
    if (f.sends++) C.resent++;
    f.lastMs = now;
    Seal(p, n);
}
// Sends what may be on its way: the first pieces that aren't acknowledged yet, each one again when its time is up. The
// partner has room for WINDOW of them.
static void Flush(uint32_t now)
{
    if (!T.Bound()) return;
    int k = 0;
    for (TxFrag& f : S.tx)
    {
        if (++k >= WINDOW) break;
        if (!f.acked && (!f.sends || Since(f.lastMs, now) >= S.Rto(f.sends))) SendFrag(f, now);
    }
}
static bool QueueReliable(const uint8_t* p, int n, uint32_t now)
{
    if (!S.on || n <= 0 || n > REL_MAX) return false;
    if (S.txBytes + (size_t)n > QUEUE_MAX)
    {
        C.queueFull++;
        return false;
    }
    for (int o = 0; o < n; o += FRAG)
    {
        const int len = n - o < FRAG ? n - o : FRAG;
        S.tx.push_back({S.txNext++, 0, (uint8_t)((o ? 0 : FF_FIRST) | (o + len == n ? FF_LAST : 0)), 0, false,
            Bytes(p + o, p + o + len)});
        S.txBytes += (size_t)len;
    }
    Flush(now);
    return true;
}
static void OnAck(uint32_t next, uint64_t bits, uint32_t now)
{
    if ((int32_t)(next - S.txNext) > 0) return; // Acknowledges what was never sent
    uint32_t high = next - 1;
    for (TxFrag& f : S.tx)
    {
        const int32_t d = (int32_t)(f.seq - next);
        if (d > WINDOW - 1) break;
        if (d == 0 || (d > 0 && !(bits >> (d - 1) & 1))) continue;
        if (!f.acked && f.sends)
        {
            f.acked = true;
            if (f.sends == 1) S.Rtt((float)Since(f.lastMs, now));
        }
        if ((int32_t)(f.seq - high) > 0) high = f.seq;
    }
    while (!S.tx.empty() && S.tx.front().acked)
    {
        S.txBytes -= S.tx.front().d.size();
        S.tx.pop_front();
    }
    for (TxFrag& f : S.tx)
    { // Three pieces sent after this one have arrived, so it was lost: send it again without waiting for its time
        if ((int32_t)(high - f.seq) < 3) break;
        if (!f.acked && f.sends && Since(f.lastMs, now) > (int32_t)(S.srtt + S.rttVar) + 5) SendFrag(f, now);
    }
    Flush(now);
}
static void OnFrag(uint32_t seq, uint8_t ff, const uint8_t* p, int n, uint32_t now)
{
    const int32_t d = (int32_t)(seq - S.rxNext);
    if (d >= WINDOW) return;
    // Nobody reads the messages at the moment. This piece isn't acknowledged, so the partner sends it again later.
    if (d >= 0 && (int)g_inbox.size() >= INBOX_MAX) return;
    if (!S.ackDue++) S.ackSince = now;
    RxSlot& s = S.rx[seq % WINDOW];
    if (d < 0 || s.have)
    {
        C.twice++;
        S.ackDue += 2;
        return;
    } // It is here already, so its acknowledgement was lost: send that again at once
    if (d > 0) S.ackDue += 2; // One before it is missing: the sender hears of it at once
    s.have = true;
    s.ff = ff;
    s.d.assign(p, p + n);
    while (S.rx[S.rxNext % WINDOW].have)
    {
        RxSlot& r = S.rx[S.rxNext % WINDOW];
        r.have = false;
        S.rxNext++;
        if (r.ff & FF_FIRST)
        {
            S.joined.clear();
            S.joining = true;
        }
        if (S.joining && S.joined.size() + r.d.size() <= REL_MAX)
            S.joined.insert(S.joined.end(), r.d.begin(), r.d.end());
        else
            S.joining = false;
        if ((r.ff & FF_LAST) && S.joining)
        {
            g_inbox.push_back({std::move(S.joined), true});
            S.joined = Bytes();
            S.joining = false;
        }
    }
}
// What the relay passed on. It is dropped unless it comes from the partner and is here for the first time. from: the
// sender's address on the relay.
static void OnSealed(const uint8_t* p, int n, const Addr& from, uint32_t now)
{
    uint64_t c;
    uint8_t b[PACKET_MAX], nonce[24] = {};
    if (!S.on || n <= SEAL || n > SEAL + PACKET_MAX)
    {
        C.refused++;
        return;
    }
    memcpy(&c, p, 8);
    if (!S.Fresh(c))
    {
        C.twice++;
        return;
    }
    memcpy(nonce, &c, 8);
    if (crypto_aead_unlock(b, p + 8, S.rxKey, nonce, nullptr, 0, p + SEAL, (size_t)(n - SEAL)))
    {
        C.refused++;
        return;
    }
    S.Mark(c);
    C.recvPkt++;
    C.recvBytes += n;
    n -= SEAL;
    if (!S.heard)
    {
        S.lastKeep = now - 60000;
        SetEvent(g_webWake);
    } // Answer at once, the partner may not have heard anything from here yet
    S.heard = true;
    S.lastHeard = now;
    if (from.Set() && from != S.peerRelay && c == S.rxMax)
    {
        S.peerRelay = from;
        Say("[room] the other player has a new address on the relay\n");
    } // Certainly the partner's address: nobody else can seal a packet
    int at = 1;
    if (b[0] & P_HAS_ACK)
    {
        uint32_t next;
        uint64_t bits;
        if (n < 13) return;
        memcpy(&next, b + 1, 4);
        memcpy(&bits, b + 5, 8);
        at = 13;
        OnAck(next, bits, now);
    }
    p = b + at;
    n -= at;
    switch (b[0] & 0x7F)
    {
    case P_KEEP: {
        uint32_t echo;
        uint16_t held;
        if (n < 10) return;
        memcpy(&S.pingT, p, 4);
        S.pingAt = now;
        S.pingSet = true;
        memcpy(&echo, p + 4, 4);
        memcpy(&held, p + 8, 2);
        if (held != 0xFFFF) S.Rtt((float)(Since(echo, now) - (int32_t)held));
        S.deaf = held > 4000 && Since(S.startedMs, now) > 8000; // A keepalive goes out every second
        if (n - 10 <= STATE_MAX)
        {
            memcpy(g_peerState, p + 10, (size_t)(n - 10));
            g_peerStateN = n - 10;
        }
        break;
    }
    case P_MSG:
        if (g_inboxLoose >= INBOX_MAX / 2)
        {
            C.inboxFull++;
            break;
        }
        g_inbox.push_back({Bytes(p, p + n), false});
        g_inboxLoose++;
        break;
    case P_FRAG: {
        uint32_t seq;
        if (n < 6) return;
        memcpy(&seq, p, 4);
        OnFrag(seq, p[4], p + 5, n - 5, now);
        break;
    }
    case P_BYE:
        g_byeSeen = true;
        SetEvent(g_webWake);
        break;
    default: break;
    }
}
static void SendBye()
{
    uint8_t p[16];
    for (int k = 0; k < 3; k++)
    {
        const int n = Begin(p, P_BYE);
        if (!Seal(p, n)) return;
    }
}

static void LinkTick(uint32_t now)
{
    // The address on the relay: made when a room wants one, made again when the relay has lost it.
    if (g_want && T.st == Turn::OFF && g_haveCreds && !g_credsBad && Due(g_allocAt, now))
        T.Open(g_creds, g_secondPort, now);
    if (T.st == Turn::UP && !T.refreshing)
    {
        // Nothing comes from the partner: ask the relay whether it still has the address. During the wait for a partner
        // this also keeps the router's way back open.
        const int32_t quiet = !S.on || !S.heard ? 3600000 : S.deaf ? 10000 : Since(S.lastHeard, now);
        if (quiet > 3000 && Since(g_probeAt, now) > (quiet < 60000 ? 4000 : 20000))
        {
            g_probeAt = now;
            T.refreshAt = now;
        }
    }
    const bool wasUp = T.st == Turn::UP;
    T.Tick(now);
    if (T.st == Turn::FAILED)
    { // The failure was found in Tick, or before that in OnDatagram. lost: the relay had given an address.
        const bool lost = T.relayed.Set(), quick = lost && Since(g_upAt, now) > 10000;
        Say("[room] !! %s%s: asking again\n", T.why.c_str(), lost ? " (it had given one)" : "");
        g_relayTrouble = T.why;
        // New credentials are needed first, and cloud_room.h asks for them. A 441 after a renewal is different: the
        // relay doesn't take the newer credentials for an old address, so they are used for a new one.
        if (T.code == 401 || T.code == 403 || (T.code == 441 && T.made == T.c.user)) g_credsBad = true;
        if (!T.code && !lost) g_secondPort = !g_secondPort; // No answer: this network may block the port
        T.Close(false);
        g_allocFails = quick ? 0 : g_allocFails + 1;
        const int wait = quick ? 100 : g_allocFails < 5 ? 500 << g_allocFails : 15000;
        g_allocAt = now + (uint32_t)wait;
        SetEvent(g_webWake);
    }
    if (T.st == Turn::UP && !wasUp) g_upAt = g_probeAt = now;
    if (T.st == Turn::UP && Since(g_upAt, now) > 10000)
    {
        g_allocFails = 0;
        g_relayTrouble.clear();
    }
    static Addr s_told;
    if (T.st == Turn::UP && T.relayed != s_told)
    {
        s_told = T.relayed;
        SetEvent(g_webWake);
    } // The partner must hear of it (cloud_room.h)
    if (!S.on || T.st != Turn::UP) return;
    if (S.peerRelay.Set()) T.Peer(S.peerRelay);
    if (!T.Bound()) return;
    const int every = LinkedAt(now) ? 1000 : Since(S.startedMs, now) < 30000 || S.heard ? 200 : 1000;
    if (g_stateNews || Since(S.lastKeep, now) >= every) SendKeep(now);
    Flush(now);
    if (S.ackDue && (S.ackDue >= 2 || Since(S.ackSince, now) >= 15))
    {
        uint8_t p[16];
        const int n = Begin(p, P_ACK);
        Seal(p, n);
    }
}
static DWORD WINAPI NetMain(LPVOID)
{
    static uint8_t b[2048];
    for (;;)
    {
        SOCKET s;
        {
            Lock l;
            s = T.s;
        }
        if (s == INVALID_SOCKET)
            WaitForSingleObject(g_netWake, 20);
        else
        {
            fd_set r;
            FD_ZERO(&r);
            FD_SET(s, &r);
            timeval tv = {0, 5000};
            if (select(0, &r, nullptr, nullptr, &tv) == SOCKET_ERROR) Sleep(1);
        }
        Lock l;
        const uint32_t now = Ms();
#ifdef COOPCLOUD_TEST
        WireFlush(now);
#endif
        for (int k = 0; k < 512 && T.s != INVALID_SOCKET; k++)
        {
            sockaddr_in a = {};
            int al = sizeof(a);
            const int n = recvfrom(T.s, (char*)b, sizeof(b), 0, (sockaddr*)&a, &al);
            if (n < 0) break;
            Addr from;
            from.ip = ntohl(a.sin_addr.s_addr);
            from.port = ntohs(a.sin_port);
            if (from == T.server) T.OnDatagram(b, n, now, OnSealed); // Only the relay knows this socket
        }
        LinkTick(now);
    }
}
} // namespace coopcloud
