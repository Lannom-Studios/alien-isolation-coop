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
// There are two ways through the relay, each with an address of its own on both sides. Every now and then the relay
// stops answering one of the addresses for good, while a new one works at once. The second way is kept ready for that:
// a player who hears nothing for a moment asks for everything on both ways, and stays with the one it comes on.
//
// One thread owns the sockets (NetMain). Everything else calls in under one lock.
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
    KEEP_HEAD = 22, // A keepalive up to the state: three numbers for the ping, and this player's two addresses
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
    P_PROBE = 6, // A keepalive on the way that isn't in use
    P_TYPE = 0x1F,
    // On every packet, what its sender hears: on which way (set: the second), and whether that one has gone silent, so
    // that everything is wanted on both.
    P_SECOND = 0x20,
    P_BOTH = 0x40,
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
    uint32_t startedMs = 0, lastHeard = 0, lastKeep = 0, lastSent = 0;
    // hear: the way that the partner's packets come on. send: the way that they hear this player on, as they say.
    int hear = 0, send = 0;
    uint32_t bothAt = 0; // When they last wanted everything on both ways
    bool both = false, doubt = false; // doubt: nothing came for a while, so this player wants it on both
    bool spareSaid = false;
    float pace = 100; // The usual ms from one packet to the next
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
struct Way
{
    Turn t; // This player's address on the relay
    Addr peer; // The partner's
    int fails = 0;
    uint32_t openAt = 0, upAt = 0, checkAt = 0;
    uint32_t heard = 0, any = 0,
             probed = 0; // The last packet from the partner on it, the last one or probe, and the last
    // probe to them
    int news = 0; // Packets from the partner on it since the last one on the way they usually come on
    int creds = 0; // Which credentials it uses (g_credsNo)
    bool secondPort = false, up = false, ready = false;
    bool check = false; // At the next chance: whether the relay still has the address
};
static Way* const W = new Way[2];
static int g_inWay = 0; // The way that the datagram in hand came on
static Session& S = *new Session;
static Counts C;
// Set by cloud_room.h: whether to hold an address on the relay, with which credentials, and who the two players are.
static bool g_want = false, g_iHost = false, g_haveCreds = false, g_credsBad = false, g_byeSeen = false;
static TurnCreds& g_creds = *new TurnCreds;
static int g_credsNo = 0; // Goes up with every new credentials
static uint32_t g_credsAt = 0;
static char g_code[8] = "";
static uint8_t g_sk[32], g_pk[32];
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
static bool Ready(const Way& w) // Can something be sent on it?
{
    return w.peer.Set() && w.t.Bound(w.peer);
}
static bool Reachable()
{
    return Ready(W[0]) || Ready(W[1]);
}
static void DropSession()
{
    S = Session();
    for (int i = 0; i < 2; i++)
    {
        W[i].peer = Addr();
        W[i].news = 0;
        W[i].ready = false;
    }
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
        W[0].peer = relay;
        return false;
    }
    DropSession();
    memcpy(S.peerPub, pub, 32);
    W[0].peer = relay; // The server knows the address on the first way only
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
    p[0] = (uint8_t)(type | (S.hear ? P_SECOND : 0) | (S.doubt ? P_BOTH : 0));
    if (!S.ackDue || type == P_PROBE) return 1;
    uint64_t bits = 0;
    for (int i = 0; i < WINDOW - 1; i++)
        if (S.rx[(S.rxNext + 1 + i) % WINDOW].have) bits |= 1ull << i;
    p[0] |= P_HAS_ACK;
    memcpy(p + 1, &S.rxNext, 4);
    memcpy(p + 5, &bits, 8);
    S.ackDue = 0;
    return 13;
}
// only: on this way alone, whichever is in use.
static bool Seal(const uint8_t* p, int n, int only = -1)
{
    uint8_t b[SEAL + PACKET_MAX], nonce[24] = {};
    if (n > PACKET_MAX || !S.on || !Reachable()) return false;
    const uint64_t c = ++S.txCount;
    memcpy(nonce, &c, 8);
    memcpy(b, &c, 8);
    crypto_aead_lock(b + SEAL, b + 8, S.txKey, nonce, nullptr, 0, p, (size_t)n);
    const int one = only >= 0 ? only : Ready(W[S.send]) ? S.send : 1 - S.send;
    bool sent = false;
    for (int i = 0; i < 2; i++)
        if ((i == one || (only < 0 && S.both)) && Ready(W[i])) sent |= W[i].t.Send(b, SEAL + n);
    if (!sent) return false;
    C.sentPkt++;
    C.sentBytes += SEAL + n;
    if (only < 0) S.lastSent = Ms();
    return true;
}
static void PutAddr(uint8_t* p, const Addr& a)
{
    memcpy(p, &a.ip, 4);
    memcpy(p + 4, &a.port, 2);
}
static Addr GetAddr(const uint8_t* p)
{
    Addr a;
    memcpy(&a.ip, p, 4);
    memcpy(&a.port, p + 4, 2);
    return a;
}
static void SendKeep(uint32_t now, int probe = -1) // probe: the way that isn't in use, to see if it works
{
    uint8_t p[PACKET_MAX];
    if (!Reachable()) return;
    int n = Begin(p, probe >= 0 ? P_PROBE : P_KEEP);
    const uint16_t held = S.pingSet && Since(S.pingAt, now) < 60000 ? (uint16_t)Since(S.pingAt, now) : 0xFFFF;
    memcpy(p + n, &now, 4);
    memcpy(p + n + 4, &S.pingT, 4);
    memcpy(p + n + 8, &held, 2);
    for (int i = 0; i < 2; i++) PutAddr(p + n + 10 + 6 * i, W[i].t.st == Turn::UP ? W[i].t.relayed : Addr());
    n += KEEP_HEAD;
    if (probe >= 0)
    {
        Seal(p, n, probe);
        W[probe].probed = now;
        return;
    }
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
    if (!Reachable()) return;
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
static void PartnerAt(int way, const Addr& at)
{
    if (W[way].peer == at) return;
    const bool moved = W[way].peer.Set();
    W[way].peer = at;
    if (moved) Say("[room] the other player has a new address on the relay\n");
}
// A packet from the partner came on the way g_inWay: notes it, and decides on which way they are heard from here on.
static void HeardOn(uint8_t type, uint32_t now)
{
    Way &w = W[g_inWay], &usual = W[S.hear];
    w.any = now;
    if ((type & P_TYPE) == P_PROBE) return;
    if (g_inWay == S.hear)
    {
        const float gap = (float)Since(w.heard, now);
        if (gap >= 0 && gap < 1000) S.pace += (gap - S.pace) / 16;
        W[1 - S.hear].news = 0;
    }
    w.heard = now;
    if (g_inWay != S.hear && ++w.news >= 4 && S.doubt)
    {
        Say("[room] !! nothing came on the %s way through the relay for %d ms: the other one is in use now\n",
            S.hear ? "second" : "first", (int)Since(usual.heard, now));
        S.hear = g_inWay;
        w.news = usual.news = 0;
        usual.check = true;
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
    memcpy(nonce, &c, 8);
    if (crypto_aead_unlock(b, p + 8, S.rxKey, nonce, nullptr, 0, p + SEAL, (size_t)(n - SEAL)))
    {
        C.refused++;
        return;
    }
    if (S.heard) HeardOn(b[0], now);
    if (!S.Fresh(c))
    {
        C.twice++;
        return;
    } // Here already, from the other way or sent twice
    S.Mark(c);
    C.recvPkt++;
    C.recvBytes += n;
    n -= SEAL;
    if (!S.heard)
    {
        S.lastKeep = now - 60000;
        for (int i = 0; i < 2; i++) W[i].heard = W[i].any = now;
        SetEvent(g_webWake);
    } // Answer at once, the partner may not have heard anything from here yet
    S.heard = true;
    S.lastHeard = now;
    if (c == S.rxMax)
    {
        if (from.Set()) PartnerAt(g_inWay, from); // Certainly theirs: nobody else can seal a packet
        S.send = b[0] & P_SECOND ? 1 : 0;
        if (b[0] & P_BOTH) S.bothAt = now;
    }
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
    switch (b[0] & P_TYPE)
    {
    case P_KEEP:
    case P_PROBE: {
        uint32_t echo;
        uint16_t held;
        if (n < KEEP_HEAD) return;
        memcpy(&S.pingT, p, 4);
        S.pingAt = now;
        S.pingSet = true;
        memcpy(&echo, p + 4, 4);
        memcpy(&held, p + 8, 2);
        if (held != 0xFFFF) S.Rtt((float)(Since(echo, now) - (int32_t)held));
        S.deaf = held > 4000 && Since(S.startedMs, now) > 8000; // A keepalive goes out every second
        for (int i = 0; i < 2 && c == S.rxMax; i++)
        {
            const Addr theirs = GetAddr(p + 10 + 6 * i);
            if (theirs.Set()) PartnerAt(i, theirs);
        }
        if ((b[0] & P_TYPE) == P_KEEP && n - KEEP_HEAD <= STATE_MAX)
        {
            memcpy(g_peerState, p + KEEP_HEAD, (size_t)(n - KEEP_HEAD));
            g_peerStateN = n - KEEP_HEAD;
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

// One way's address on the relay: made when it is wanted, checked when nothing comes on it, made again when the relay
// has lost it.
static void WayTick(int i, uint32_t now)
{
    Way &w = W[i], &other = W[1 - i];
    Turn& t = w.t;
    const bool met = S.on && S.heard;
    if (i == 1 && t.st != Turn::OFF && !(g_want && met))
    { // The second way is for two players who have found each other
        t.Close(true);
        w.fails = 0;
        w.openAt = now;
    }
    if (g_want && (i == 0 || met) && t.st == Turn::OFF && g_haveCreds && !g_credsBad && Due(w.openAt, now))
    {
        t.Open(g_creds, w.secondPort, now);
        w.creds = g_credsNo;
    }
    // A relay may refuse newer credentials for an address that it has given before, and that costs the address. So the
    // way in use gets them only once the other one works with them.
    if (t.st == Turn::UP && w.creds != g_credsNo &&
        (!met || i != S.send || (Ready(other) && other.creds == g_credsNo && !other.t.refreshing) ||
            Since(g_credsAt, now) > 10000))
    {
        w.creds = g_credsNo;
        t.Renew(g_creds, now);
    }
    if (t.st == Turn::UP && !t.refreshing)
    {
        // Nothing comes from the partner on this way: ask the relay whether it still has the address. During the wait
        // for a partner this also keeps the router's way back open.
        const bool wanted = i == S.send && S.bothAt && Since(S.bothAt, now) < 1000; // They don't hear this player on it
        const int32_t quiet = !met ? 3600000 : S.deaf ? 10000 : Since(w.any, now);
        const bool silent = !met || S.deaf || wanted || (i == S.hear ? S.doubt : quiet > 5000);
        if (w.check || (silent && Since(w.checkAt, now) > (quiet < 60000 ? 2000 : 20000)))
        {
            w.check = false;
            w.checkAt = now;
            t.Check(now);
        }
    }
    // The relay that answers on one way and not on the other has lost that address. If it answers on neither, this
    // player's own line may be down: then the second way waits for it, because both addresses are still good after that.
    // The other way may be the first to come back. The answer to this one gets a moment more to come then.
    const bool answers = other.t.st == Turn::UP && Since(other.t.heardAt, now) < 1500 && Since(other.upAt, now) > 1500;
    t.patience = answers ? 1500 : i == 0 ? 2500 : 60000;
    t.Tick(now);
    if (t.st == Turn::FAILED)
    { // The failure was found in Tick, or before that in OnDatagram. lost: the relay had given an address.
        const bool lost = t.relayed.Set(), quick = lost && Since(w.upAt, now) > 10000;
        if (i == 0 || w.fails < 2)
            Say("[room] !! %s%s: asking again%s\n", t.why.c_str(), lost ? " (it had given one)" : "",
                i ? " (the second way)" : "");
        if (i == 0) g_relayTrouble = t.why;
        // New credentials are needed first, and cloud_room.h asks for them. A 441 after a renewal is different: the
        // relay doesn't take the newer credentials for an old address, so they are used for a new one.
        if (t.code == 401 || t.code == 403 || (t.code == 441 && t.made == t.c.user)) g_credsBad = true;
        if (!t.code && !lost) w.secondPort = !w.secondPort; // No answer: this network may block the port
        if (S.hear == i && Ready(other))
        { // Something may still come on this way, and that ends now: the other player hears of it before they notice
            S.hear = 1 - i;
            other.heard = now;
            S.lastKeep = now - 60000;
        }
        t.Close(false);
        w.fails = quick ? 0 : w.fails + 1;
        const int wait = quick ? 100 : w.fails < 5 ? 500 << w.fails : 15000 << (i ? 2 : 0);
        w.openAt = now + (uint32_t)wait;
        SetEvent(g_webWake);
    }
    if (t.st == Turn::UP && !w.up)
    { // Since the last look: the relay's answer comes in OnDatagram
        w.upAt = w.checkAt = now;
        S.lastKeep = now - 60000; // The partner hears of the new address with the next keepalive
    }
    w.up = t.st == Turn::UP;
    if (t.st == Turn::UP && Since(w.upAt, now) > 10000)
    {
        w.fails = 0;
        if (i == 0) g_relayTrouble.clear();
    }
    if (S.on && t.st == Turn::UP && w.peer.Set()) t.Peer(w.peer);
    if (Ready(w) == w.ready) return;
    w.ready = !w.ready;
    w.any = now; // The partner's side may take a moment longer
    if (i == 0 || !w.ready || S.spareSaid) return;
    S.spareSaid = true;
    Say("[room] a second way through the relay is ready\n");
}
static void LinkTick(uint32_t now)
{
    for (int i = 0; i < 2; i++) WayTick(i, now);
    static Addr s_told;
    if (W[0].t.st == Turn::UP && W[0].t.relayed != s_told)
    {
        s_told = W[0].t.relayed;
        SetEvent(g_webWake);
    } // The partner must hear of it (cloud_room.h)
    if (!S.on) return;
    // Nothing for much longer than usual: everything is wanted on both ways. The other player notices the same at the
    // same time, if the whole way is gone.
    const int usual = (int)(S.pace * 8), most = usual < 350 ? 350 : usual > 700 ? 700 : usual;
    S.doubt = S.heard && Since(W[S.hear].heard, now) > most;
    S.both = S.doubt || (S.bothAt && Since(S.bothAt, now) < 500);
    if (!Reachable()) return;
    const int every = LinkedAt(now) ? 1000 : Since(S.startedMs, now) < 30000 || S.heard ? 200 : 1000;
    if (g_stateNews || Since(S.lastKeep, now) >= every || (S.heard && Since(S.lastSent, now) >= 300)) SendKeep(now);
    const int spare = 1 - S.send;
    if (S.heard && Ready(W[spare]) && Ready(W[S.send]) && Since(W[spare].probed, now) >= 2000) SendKeep(now, spare);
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
        fd_set r;
        FD_ZERO(&r);
        {
            Lock l;
            for (int i = 0; i < 2; i++)
                if (W[i].t.s != INVALID_SOCKET) FD_SET(W[i].t.s, &r);
        }
        if (!r.fd_count)
            WaitForSingleObject(g_netWake, 20);
        else
        {
            timeval tv = {0, 5000};
            if (select(0, &r, nullptr, nullptr, &tv) == SOCKET_ERROR) Sleep(1);
        }
        Lock l;
        const uint32_t now = Ms();
#ifdef COOPCLOUD_TEST
        WireFlush(now);
#endif
        for (g_inWay = 0; g_inWay < 2; g_inWay++)
        {
            Turn& t = W[g_inWay].t;
            for (int k = 0; k < 512 && t.s != INVALID_SOCKET; k++)
            {
                sockaddr_in a = {};
                int al = sizeof(a);
                const int n = recvfrom(t.s, (char*)b, sizeof(b), 0, (sockaddr*)&a, &al);
                if (n < 0) break;
#ifdef COOPCLOUD_TEST
                if (g_fault.deaf || Cut(g_fault.noIn, t.s)) continue;
#endif
                Addr from;
                from.ip = ntohl(a.sin_addr.s_addr);
                from.port = ntohs(a.sin_port);
                if (from == t.server) t.OnDatagram(b, n, now, OnSealed); // Only the relay knows this socket
            }
        }
        LinkTick(now);
    }
}
} // namespace coopcloud
