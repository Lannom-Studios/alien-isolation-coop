#pragma once
// What waits for both players.
//
// Some moments of the story take a player away for good: a film that ends somewhere else, the end of a level, a door
// that shuts behind them. The co-op script holds those back at a gate, a BroadcastTrigger of the mode WB_WAIT, until
// both players are there. Its request means that this player has done their part; bus.h hands it over to this file
// instead of posting it. Each machine tells the partner's how its player stands with the gates of the level, and the
// host opens a gate for both games at once: the node's event goes off in each of them, and what follows is each game's
// own. The table kWaits (world_beats.h) says where a gate is and what it asks for, waitrule.h when it opens.
//
// Nobody waits for a partner who isn't playing here: one who left, whose link has been gone for 15 s, or who has been
// at the menu or in another mission for 90 s. The gate then opens in this game alone. It does the same if the partner's
// game has it open already, because their save was made behind it.
//
// The script saves with the game whether this player has asked and whether the gate has opened. After a load it says
// both again, about two seconds in: the first with the same request, the second with a node of the mode WB_WAITED.
#include "world/nodes.h"
#include "world/waitrule.h"

#define WAIT_LEVEL_MAX 16 // At most so many gates in one level

static WaitGate g_wait[kWaitN]; // The main thread's
static volatile long g_waitWorld = -1; // The world (WorldVer) that g_wait and g_waitMine belong to
static DWORD g_waitBoth = 0; // Since when both levels run (0: they don't)
// Each machine's side of the gates. Mine is written by the main thread, theirs by the main loop.
enum : uint32_t
{
    WS_ASKED = 1,
    WS_HERE = 2,
    WS_OPENED = 4,
    WS_HEARD = 8 // Theirs: something has come from them
};
static volatile uint32_t g_waitMine[kWaitN] = {}, g_waitTheirs[kWaitN] = {};
static volatile DWORD g_waitTheirsMs = 0; // When the partner's side came last
// The upper half of a gate's handle, its composite's place in the level. It is the same on both machines, and the one
// whose script has asked first tells it.
static volatile uint32_t g_waitInst[kWaitN] = {};
static volatile long g_waitAsk[kWaitN] = {},
                     g_waitOver[kWaitN] = {}; // The script's requests: the world they came in + 1
static volatile long g_waitFaults = 0, g_waitLate = 0;

static int WaitIndex(uint64_t node, bool* over) // The gate of a node's handle, or -1; over: it is the WB_WAITED one
{
    for (int i = 0; i < kWaitN; i++)
        if (kWaits[i].id == (uint32_t)node || kWaits[i].done == (uint32_t)node)
        {
            if (over) *over = kWaits[i].done == (uint32_t)node;
            return i;
        }
    return -1;
}
static void WaitReq(uint64_t node) // A request of the script's (any thread)
{
    bool over = false;
    const int i = WaitIndex(node, &over);
    if (i < 0) return;
    g_waitInst[i] = (uint32_t)(node >> 32);
    InterlockedExchange(over ? &g_waitOver[i] : &g_waitAsk[i], WorldVer() + 1);
}
static void WaitWorld() // The main thread: a new world begins with every gate closed
{
    const long w = WorldVer();
    if (g_waitWorld == w) return;
    for (int i = 0; i < kWaitN; i++)
    {
        g_wait[i].Reset();
        g_waitMine[i] = 0;
    }
    g_waitBoth = 0;
    MemoryBarrier();
    g_waitWorld = w;
}
static inline uint32_t WaitState(const WaitGate& g, bool here)
{
    return (g.asked ? WS_ASKED : 0) | (here ? WS_HERE : 0) | (g.opened ? WS_OPENED : 0);
}
// A gate's event is about to go off here, on the main thread. 0: it has opened already and the event has to be dropped,
// 1: it opens in this game alone, 2: in both (the host then sends the event on)
static int WaitOpens(uint64_t node, bool fromHost)
{
    const int i = WaitIndex(node, nullptr);
    if (i < 0) return 1;
    WaitWorld();
    WaitGate& g = g_wait[i];
    const WaitGo by = fromHost ? WAIT_BOTH : g.going ? g.going : WAIT_ALONE;
    if (!g.Open(by, GetTickCount() | 1))
    {
        InterlockedIncrement(&g_waitLate);
        return 0;
    }
    g_waitMine[i] = WaitState(g, true);
    return by == WAIT_BOTH ? 2 : 1;
}
static void WaitsLook() // One look at the level's gates
{
    const DWORD now = GetTickCount() | 1;
    const bool both = NodesBothRunning();
    if (!both)
        g_waitBoth = 0;
    else if (!g_waitBoth)
        g_waitBoth = now;
    const uintptr_t me = g_localChr;
    if (!me || !g_levelRunning || !g_bkReq[BK_NBCAST]) return;
    const bool heard = both && g_waitTheirsMs && MsAge(g_waitTheirsMs, now) < 5000;
    const bool partner = NodesPartnerTakesPart(now), settled = both && MsAge(g_waitBoth, now) >= WAIT_SETTLE_MS;
    const float* pos = reinterpret_cast<const float*>(me + OFF_CHR_POS);
    int busy = -1; // SaveBusy, asked only if this player is at a gate
    for (int i = 0; i < kWaitN; i++)
    {
        const WaitRow& r = kWaits[i];
        if (_stricmp(r.level, g_levelName)) continue;
        WaitGate& g = g_wait[i];
        if (InterlockedExchange(&g_waitOver[i], 0) == g_waitWorld + 1 && g.Open(WAIT_NO, now)) g.asked = false;
        if (InterlockedExchange(&g_waitAsk[i], 0) == g_waitWorld + 1) g.Ask(r, pos, now);
        const uint32_t st = g_waitTheirs[i];
        const WaitSide theirs{(st & WS_ASKED) != 0, (st & WS_HERE) != 0, (st & WS_OPENED) != 0};
        bool here = false;
        if (!g.opened)
        {
            bool there = g.There(r, pos), other = false; // other: they do something else there
            if (there)
            {
                if (busy < 0) busy = SaveBusy();
                there = busy != SV_DEAD && busy != SV_LOAD;
                other = busy != SV_FREE && busy != SV_RIDES && busy != SV_ALIEN && busy != SV_SAVING;
            }
            here = g.Here(there, other, g.asked || (heard && theirs.asked), now);
        }
        const WaitNow n{g_isHost, partner, heard && (st & WS_HEARD), settled};
        if (g.Step(r, here, theirs, n, now) && g_waitInst[i])
        { // The node's event, set off by this player: what follows is their own step
            uint8_t w[0x14];
            const uint32_t fire = 1;
            BusSetH(w, 0, ((uint64_t)g_waitInst[i] << 32) | r.id);
            BusSetH(w, 8, BusMe());
            memcpy(w + 0x10, &fire, 4);
            oReqPost(g_bkReq[BK_NBCAST], w, sizeof(w));
        }
        g_waitMine[i] = WaitState(g, here);
    }
}
static void WaitsTick() // The main thread, once a frame behind the partner's events
{
    if (!g_nodesOn) return;
    WaitWorld();
    __try
    {
        WaitsLook();
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_waitFaults);
    }
}

// ---- the main loop: telling the partner, and the log ----
#pragma pack(push, 1)
struct WaitMsg
{
    NetHdr h;
    uint8_t n;
    struct
    {
        uint32_t id, inst;
        uint8_t st;
    } g[WAIT_LEVEL_MAX];
};
#pragma pack(pop)
static void WaitsOnPacket(const unsigned char* p, int n) // The partner's side of their level's gates
{
    const int head = (int)offsetof(WaitMsg, g), one = (int)sizeof(((WaitMsg*)nullptr)->g[0]);
    if (n < head) return;
    WaitMsg m;
    memset(&m, 0, sizeof(m));
    memcpy(&m, p, n < (int)sizeof(m) ? n : sizeof(m));
    if (m.n > WAIT_LEVEL_MAX || n < head + m.n * one) return;
    for (int k = 0; k < m.n; k++)
    {
        const int i = WaitIndex(m.g[k].id, nullptr);
        if (i < 0) continue;
        if (m.g[k].inst && !g_waitInst[i]) g_waitInst[i] = m.g[k].inst;
        g_waitTheirs[i] = (m.g[k].st & (WS_ASKED | WS_HERE | WS_OPENED)) | WS_HEARD;
    }
    g_waitTheirsMs = GetTickCount() | 1;
}
static void WaitsSay(int i, uint32_t mine, uint32_t theirs, DWORD now) // The log lines of one gate
{
    static uint32_t s_mine[kWaitN] = {}, s_theirs[kWaitN] = {};
    static DWORD s_since[kWaitN] = {};
    static bool s_said[kWaitN] = {};
    const WaitRow& r = kWaits[i];
    const uint32_t was = s_mine[i], wasT = s_theirs[i];
    s_mine[i] = mine;
    s_theirs[i] = theirs;
    if ((mine & WS_ASKED) && !(was & WS_ASKED))
    {
        s_since[i] = now | 1;
        s_said[i] = false;
    }
    if (mine & WS_OPENED)
    {
        if (was & WS_OPENED) return;
        const WaitGo how = g_wait[i].how;
        const double s = was & WS_ASKED && s_since[i] ? MsAge(s_since[i], now) / 1000.0 : 0;
        if (how == WAIT_BOTH)
            printf("[wait] %s: both of you are ready, it goes on in both games (you waited %.1f s)\n", r.what, s);
        else if (how == WAIT_BEHIND)
            printf(
                "[wait] %s: your partner has been through already, it goes on here (you waited %.1f s)\n", r.what, s);
        else if (how == WAIT_ALONE)
            printf("[wait] %s: no partner to wait for, it goes on (you waited %.1f s)\n", r.what, s);
        else
            printf("[wait] %s: was over in this save\n", r.what);
        return;
    }
    if ((mine & WS_ASKED) && !s_said[i] && MsAge(s_since[i], now) > 1000)
    {
        s_said[i] = true;
        const float dx = g_partner.pos[0] - r.at[0], dy = g_partner.pos[1] - r.at[1], dz = g_partner.pos[2] - r.at[2];
        if ((r.how & WAIT_EACH) && !(theirs & WS_ASKED))
            printf("[wait] %s: you are ready, your partner has yet to do it\n", r.what);
        else if (r.how & (WAIT_NEAR | WAIT_ZONE))
            printf("[wait] %s: you are ready, waiting for your partner (%.0f m from there%s)\n", r.what,
                (double)sqrtf(dx * dx + dy * dy + dz * dz), theirs & WS_HERE ? ", there" : "");
        else
            printf("[wait] %s: you are ready, waiting for your partner\n", r.what);
    }
    if ((theirs & WS_ASKED) && !(wasT & WS_ASKED) && !(theirs & WS_OPENED) && !(mine & WS_ASKED))
        printf("[wait] %s: your partner is ready and waits for you\n", r.what);
    if ((theirs & WS_OPENED) && !(wasT & WS_OPENED)) printf("[wait] %s: open in your partner's game\n", r.what);
}
static void WaitsPump(bool link) // Sends this machine's side of the level's gates at each change and once a second
{
    static uint32_t s_sent[WAIT_LEVEL_MAX] = {};
    static int s_n = 0;
    static DWORD s_ms = 0;
    static long s_faults = 0;
    const DWORD now = GetTickCount();
    const bool current = g_waitWorld == WorldVer(); // Otherwise a load is on, and this world has no gate yet
    WaitMsg m;
    memset(&m, 0, sizeof(m));
    bool changed = false;
    for (int i = 0; i < kWaitN && m.n < WAIT_LEVEL_MAX; i++)
    {
        if (_stricmp(kWaits[i].level, g_levelName)) continue;
        const uint32_t st = current ? g_waitMine[i] : 0;
        WaitsSay(i, st, g_waitTheirs[i], now);
        m.g[m.n].id = kWaits[i].id;
        m.g[m.n].inst = g_waitInst[i];
        m.g[m.n].st = (uint8_t)st;
        if (s_sent[m.n] != (st | m.g[m.n].inst << 3)) changed = true;
        s_sent[m.n] = st | m.g[m.n].inst << 3;
        m.n++;
    }
    if (m.n != s_n) changed = true;
    s_n = m.n;
    if (link && m.n && (changed || now - s_ms >= 1000))
    {
        s_ms = now;
        NetHeader(m.h, NK_WAIT);
        cooplink::SendReliable(&m, (int)offsetof(WaitMsg, g) + m.n * (int)sizeof(m.g[0]));
    }
    if (g_waitFaults != s_faults)
    {
        s_faults = g_waitFaults;
        printf("[wait] !! %ld fault(s) at the gates\n", s_faults);
    }
}
