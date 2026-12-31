#pragma once
// Hiding places (lockers and trolleys) that hide either player.
//
// The script of the hiding places (Hiding_logic: one instance for lockers, one for trolleys, moved to whichever is
// used) runs in the game of the player who hides. For the client's player that isn't enough, because the enemies it
// commands there are only copies. So the client's script stays the judge of its own player (the door, the held breath,
// the motion tracker, who stands in front of it, whether they are found, their half of a kill), and what concerns the
// enemies runs on the host, in a second copy of the script which the co-op version of each level adds. That copy is
// moved to the partner's hiding place, and "the player" in it is the partner's body. Everything else in it stays
// silent, as does all of it on the client. No other module (follow.h, items.h) handles the outputs of a hiding place.
//
// The hooks (any thread) read and fill a ring, the engine thread (HidesTick) makes every engine call, and the main loop
// sends, receives and prints. coop.ini relay_hides = 0 on either machine turns all this off for both.
#include "world/doors.h"
#include "partner/prey.h"

// ---- the nodes of the script (Hiding_logic), by their ids, and their pins ----
enum : uint32_t
{
    HN_SEARCH = 0xF795390Fu,
    HN_THINKER = 0xC204084Du,
    HN_HIDING = 0x795739D3u,
    HN_CLIP1 = 0x3CF6B536u,
    HN_CLIP2 = 0x63765EF9u,
    HN_CLIP3 = 0xB46BA55Cu,
    HN_CLIP4 = 0x8DDA548Au,
    HN_CLIPJOE = 0x99F69EF1u,
    HN_WAIT = 0x1E879E1Cu,
    HN_HUMANS = 0x4780F2CEu,
    HN_ONCE = 0x61D1CB2Cu,
    HN_NEARBY = 0x3398016Du,
    HN_DESPAWN = 0xFC8C3B32u,
    HN_TALK = 0x6F2BC0EBu,
    HN_TARGET = 0xBFF22870u,
    HN_SEES = 0x846A6096u,
    HN_SEARCHED = 0x1CB57EB8u,
    HN_SEARCHEND = 0x8E885088u,
    HN_SHOTS = 0xCB09A724u,
    HN_KILLED = 0x1E30D098u,
    HN_ALERT = 0x03098C18u,
    HN_ALERTJOE = 0x443FEC27u,
    HN_KILL1 = 0xC8571E54u,
    HN_KILL2 = 0xD8688B69u,
    HN_KILL3 = 0xFBA5AD56u,
    HN_KILL4 = 0xDFB1530Cu,
    HN_ORDER = 0xFCF846E8u,
    HN_ALIENPOS = 0xC5BDB311u,
    HN_SAFE = 0xE14A8CCEu,
    HN_ATTACKS = 0x3A94A641u,
    HN_GETOUT = 0x8743419Bu,
    HN_ASKOUT = 0x27A7B50Eu,
    HN_EXIT = 0x02A40A63u,
    HN_TRACKER = 0x17BDBDBDu
};
enum : uint32_t
{
    HPIN_ALLOW = 0xBB1480C4u,
    HPIN_SUSPEND = 0x9684C5D7u,
    HPIN_CANCEL = 0xF9E72863u,
    HPIN_START = 0x830C2104u,
    HPIN_STOP = 0xCA6F2439u,
    HPIN_TRUE = 0x5EB0E648u,
    HPIN_FALSE = 0xD2B3CC2Bu,
    HPIN_LOAD = 0x7A82F2D5u,
    HPIN_UNLOAD = 0x041C84A8u,
    HPIN_APPLY = 0x40F9CC50u,
    HPIN_UNAPPLY = 0xBFBB8B7Du,
    HPIN_TRIGGER = 0xD9D0CA29u,
    HPIN_RESET = 0x06478FC6u,
    HPIN_RESETALL = 0x73CD19BDu,
    HPIN_TRIGGERED = 0x0FF02876u,
    HPIN_SUCCESS = 0xDE4F553Fu,
    HPIN_DELAYED = 0x1C80983Au,
    HPIN_FINISHED = 0xFE677987u,
    HPIN_INTERRUPTED = 0x5F8D056Du,
    HPIN_BADINTERRUPTED = 0x23ECE3CAu,
    HPIN_PISTOL = 0x1A636821u,
    HPIN_SHOTGUN = 0x4CE4D900u,
    HPIN_FLAMER = 0xD33D0924u,
    HPIN_KILLED = 0x9653CAB3u
};
// The instances of Hiding_logic in a level's Hiding_logic_common, by kind: 1 High (lockers), 2 LowMoFo (trolleys), 3
// and 4 the copies of these two for the partner's hiding place (Coop_High, Coop_Low).
static const uint32_t kHideInst[5] = {0, 0xDEF5FEC9u, 0x57E3ABD8u, 0xCE6A4A12u, 0x995456DDu};
struct HideBit
{
    uint8_t bit;
    uint32_t own, on, off;
}; // One bit of the client's state: the pins that set it in its own script, and then in the host's copy too
enum : uint8_t
{
    HB_IN = 1,
    HB_ENTER = 2,
    HB_SEARCH = 4,
    HB_CLIP1 = 8,
    HB_CLIPJOE = 128
};
#define HB_CLIPS 0xF8
static const HideBit kHideBits[8] = {
    {HB_IN, HN_HIDING, HPIN_TRUE, HPIN_FALSE}, // is_player_hiding, which keeps the guards' shooting drill going
    {HB_ENTER, HN_THINKER, HPIN_START, HPIN_STOP}, // While they climb in, ten times a second: does an enemy see it?
    {HB_SEARCH, HN_SEARCH, HPIN_ALLOW, HPIN_SUSPEND}, // The job "search this place" (3 times of 4) for any enemy near
    {HB_CLIP1, HN_CLIP1, HPIN_LOAD, HPIN_UNLOAD}, {16, HN_CLIP2, HPIN_LOAD, HPIN_UNLOAD},
    {32, HN_CLIP3, HPIN_LOAD, HPIN_UNLOAD}, {64, HN_CLIP4, HPIN_LOAD, HPIN_UNLOAD},
    {HB_CLIPJOE, HN_CLIPJOE, HPIN_LOAD, HPIN_UNLOAD}};
struct HideStep
{
    uint32_t own, pin;
    bool send;
    const char* name;
};
static const HideStep kHideAsk[] = {
    // What an enemy is to do: held in the client's script. send: the host's copy runs it for that enemy. The others
    // belong to the drag, which the host carries out by itself.
    {HN_WAIT, HPIN_APPLY, true, "wait a second before the door"},
    {HN_HUMANS, HPIN_TRIGGER, true, "found: tell the squad"}, {HN_ONCE, HPIN_TRIGGER, true, "take aim at it"},
    {HN_NEARBY, HPIN_TRIGGER, true, "call the others near"},
    {HN_DESPAWN, HPIN_TRIGGER, true, "a facehugger at the door goes"}, {HN_SEARCH, HPIN_CANCEL, true, "stop searching"},
    {HN_TALK, HPIN_TRIGGER, false, ""}, {HN_TARGET, HPIN_APPLY, false, ""}, {HN_TARGET, HPIN_UNAPPLY, false, ""}};
// What an enemy did: outputs of the host's copy, fired in the client's own script. The client's version of these, which
// comes from its copies of the enemies, is dropped.
static const HideStep kHideTell[] = {{HN_SEES, HPIN_SUCCESS, true, "saw them get in"},
    {HN_SEARCHED, HPIN_TRIGGERED, true, "searches it"}, {HN_SEARCHEND, HPIN_DELAYED, true, "has searched it"},
    {HN_WAIT, HPIN_FINISHED, true, "has waited"}, {HN_SHOTS, HPIN_PISTOL, true, "hit it (a pistol)"},
    {HN_SHOTS, HPIN_SHOTGUN, true, "hit it (a shotgun)"}, {HN_SHOTS, HPIN_FLAMER, true, "hit it (a flamethrower)"},
    {HN_CLIPJOE, HPIN_FINISHED, true, "dragged them out"},
    {HN_CLIPJOE, HPIN_INTERRUPTED, true, "was stopped dragging them out"},
    {HN_CLIPJOE, HPIN_BADINTERRUPTED, true, "was stopped dragging them out"},
    {HN_KILLED, HPIN_KILLED, true, "died: the next one may"}};
#define N_HASK (int)(sizeof(kHideAsk) / sizeof(kHideAsk[0]))
#define N_HTELL (int)(sizeof(kHideTell) / sizeof(kHideTell[0]))
// The nodes of the host's copy whose outputs do run: the state (the look every 0.1 s, the job of searching), the
// guards' drill (the squad, the aim, the shots, the three places they run to, the wait there), and the android's
// strangling after it dragged the player out.
static const uint32_t kHideRuns[] = {0x41BD9E66u /* GatherAllnearbyNPCs */, HN_THINKER, HN_HUMANS,
    0xFFDAF286u /* LogicGate_10: high or low */, 0xFE7ED895u, 0x352CD9DDu /* SetPosition_Hi, _Lo: where they aim */,
    0x4BDB8963u /* the squad */, HN_ONCE, 0x5A41740Eu /* TriggerFilter_1: humans */,
    0xD72A7337u /* ExtractSelectedAttacker */, 0x01317C0Eu, 0x272B3406u /* aim, shoot */, 0x31CFEDD3u, 0x0B154425u,
    0xE93A4C5Bu, 0x966737B3u /* CMD_GoTo_1..3, Goto_Done */, 0x6E185301u, 0x7B946DBAu, 0xC2DBAF41u,
    0x29DA2785u /* CMD_Idle_1, _3 and their gates */, HN_ORDER, HN_NEARBY, 0x8FEFF691u /* TriggerFilter_5 */,
    0x968A4079u /* BustedHumans */, HN_TARGET, 0xD06BE3C2u /* CMD_LaunchMeleeAttack_1 */, HN_SEARCH, HN_HIDING};

// Set by the main loop: the partner is in this level, relay_hides is on for both, and neither player's game is over.
static volatile bool g_hidesLink = false;
static __declspec(thread) int t_hidePlay = 0; // Set while this module fires a pin of the script: it isn't held
static inline uint64_t HidePart(int kind, uint32_t com, uint32_t own)
{
    return ((uint64_t)CathodeCombine(kHideInst[kind], com) << 32) | own;
}
static int HideKindOf(uintptr_t nat) // Any thread, called very often: this node's instance (1 to 4), or 0
{
    __try
    {
        const uintptr_t p = *reinterpret_cast<const uintptr_t*>(nat + 8);
        if (p < 0x10000) return 0;
        const uintptr_t pn = *reinterpret_cast<const uintptr_t*>(p + 0xC);
        if (pn < 0x10000) return 0;
        const uint32_t id = *reinterpret_cast<const uint32_t*>(pn + 0xC);
        return id == kHideInst[1] ? 1 : id == kHideInst[2] ? 2 : id == kHideInst[3] ? 3 : id == kHideInst[4] ? 4 : 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return 0;
    }
}
static uint32_t HideComOf(uintptr_t nat)
{
    uintptr_t p = 0;
    return SafeRead(nat + 8, &p) ? (uint32_t)(HandleObjHandle(p) >> 32) : 0;
} // The id of Hiding_logic_common in this level
// The character a step of the script is about: the first in its chain of causes that is a character of the level and
// not this player. 0 if there is none.
static uint64_t HideWho(uintptr_t ctx)
{
    const uint64_t me = BusMe();
    for (int d = 0; d < 4 && ctx >= 0x10000 && ctx <= 0x7FFFFFFF; d++)
    {
        uintptr_t e = 0, up = 0;
        SafeRead(ctx + 8, &e);
        SafeRead(ctx + 12, &up);
        const uint64_t h = e >= 0x10000 ? HandleObjHandle(e) : 0;
        if (h && h != me && FindCharByHandle(h)) return h;
        ctx = up;
    }
    return 0;
}

// ---- the hooks' ring (any thread) ----
enum : uint8_t
{
    HE_BIT = 1,
    HE_ASK,
    HE_KILL,
    HE_TELL,
    HE_WATCH
};
enum : uint8_t
{
    HW_SEARCH = 1,
    HW_SEARCHED,
    HW_ATTACK,
    HW_DRAG,
    HW_DRAGGED
}; // What the script of the host's own player's place has just done (HE_WATCH). For the partner's place: HE_TELL.
struct HideEvt
{
    uint8_t what, kind, n;
    bool on;
    uint32_t com, flag;
    uint64_t npc, node;
    long lv;
};
#define HIDE_RING 64
static HideEvt g_hevt[HIDE_RING];
static volatile long g_hevtHead = 0, g_hevtTail = 0, g_hevtLock = 0, g_hevtFull = 0;
static volatile long g_hAsked = 0, g_hDropped = 0, g_hSilent = 0, g_hKillHeld = 0;
// The client's own script: when its player wanted to get out while in danger, and when it last let them out.
static volatile DWORD g_hAskOutMs = 0, g_hExitMs = 0;
static void HideEvtPut(const HideEvt& e)
{
    while (InterlockedExchange(&g_hevtLock, 1)) YieldProcessor();
    const long h = g_hevtHead;
    if (h - g_hevtTail < HIDE_RING)
    {
        g_hevt[h & (HIDE_RING - 1)] = e;
        MemoryBarrier();
        g_hevtHead = h + 1;
    }
    else
        InterlockedIncrement(&g_hevtFull);
    InterlockedExchange(&g_hevtLock, 0);
}
// Called by copies.h's hook on the pin dispatcher, on any thread. True: the step is held here, because the host's enemy
// does it.
static bool HidesOnPin(const unsigned* node, uintptr_t ctx, unsigned pin)
{
    if (g_isHost) return false;
    switch (pin)
    {
    case HPIN_ALLOW:
    case HPIN_SUSPEND:
    case HPIN_CANCEL:
    case HPIN_START:
    case HPIN_STOP:
    case HPIN_TRUE:
    case HPIN_FALSE:
    case HPIN_LOAD:
    case HPIN_UNLOAD:
    case HPIN_APPLY:
    case HPIN_UNAPPLY:
    case HPIN_TRIGGER: break;
    default: return false;
    }
    const uintptr_t tgt = node[2];
    uintptr_t nat = 0;
    uint32_t own = 0;
    if (tgt < 0x10000 || !SafeRead(tgt + 0xC, &nat) || nat < 0x10000 || !SafeCopy(nat + 0xC, &own, 4)) return false;
    if (pin == HPIN_TRIGGER && (own == HN_ASKOUT || own == HN_EXIT))
    {
        const int k = HideKindOf(nat);
        if (k == 1 || k == 2) (own == HN_EXIT ? g_hExitMs : g_hAskOutMs) = GetTickCount() | 1;
        return false;
    }
    int bi = -1, ai = -1;
    for (int k = 0; k < 8 && bi < 0; k++)
        if (own == kHideBits[k].own && (pin == kHideBits[k].on || pin == kHideBits[k].off)) bi = k;
    for (int k = 0; k < N_HASK && ai < 0; k++)
        if (own == kHideAsk[k].own && pin == kHideAsk[k].pin) ai = k;
    if (bi < 0 && ai < 0) return false;
    const int kind = HideKindOf(nat);
    if (kind != 1 && kind != 2) return false;
    HideEvt e = {};
    e.kind = (uint8_t)kind;
    e.com = HideComOf(nat);
    e.lv = g_levelVer;
    if (!e.com) return false;
    if (bi >= 0)
    {
        e.what = HE_BIT;
        e.n = kHideBits[bi].bit;
        e.on = pin == kHideBits[bi].on;
        HideEvtPut(e);
    } // Recorded without a partner too: one may join while this player hides
    if (ai < 0 || !g_hidesLink) return false;
    if (kHideAsk[ai].send)
    {
        e.what = HE_ASK;
        e.n = (uint8_t)ai;
        e.npc = HideWho(ctx);
        HideEvtPut(e);
    }
    InterlockedIncrement(&g_hAsked);
    return true;
}
// Called by follow.h's hook on call_triggers, on any thread and very often. 0: the node isn't part of a hiding place.
// 1: held. 2: it runs, and no other module handles it.
static int HidesOnFire(const uintptr_t* entity, uint32_t pin, const uintptr_t* trig)
{
    uintptr_t ho = 0, nat = 0;
    uint32_t own = 0;
    if (!SafeRead(reinterpret_cast<uintptr_t>(entity), &ho) || ho < 0x10000 || !SafeRead(ho + 0xC, &nat) ||
        nat < 0x10000)
        return 0;
    const int kind = HideKindOf(nat);
    if (!kind) return 0;
    const bool copy = kind > 2, on = HidesOn();
    if (copy && !(on && g_isHost))
    {
        InterlockedIncrement(&g_hSilent);
        return 1;
    } // The copies for the partner's place run on the host alone
    if (!on) return 0; // Off on one of the machines: left to the script and the other modules
    if (t_hidePlay || !SafeCopy(nat + 0xC, &own, 4)) return 2;
    if (g_isHost && (!copy || (own == HN_SEARCHEND && pin == HPIN_TRIGGERED)))
    {
        // The host's own player's place runs as it is. HidesWatch learns of its searches, attacks and drags, and of the
        // end of a search in the partner's copy.
        const uint8_t w =
            own == HN_SEARCHED && pin == HPIN_TRIGGERED    ? HW_SEARCH
            : own == HN_SEARCHEND && pin == HPIN_TRIGGERED ? HW_SEARCHED
            : own == HN_ALERTJOE && pin == HPIN_TRIGGERED  ? HW_DRAG
            : pin == HPIN_TRIGGERED && (own == HN_KILL1 || own == HN_KILL2 || own == HN_KILL3 || own == HN_KILL4)
                ? HW_ATTACK
            : own == HN_CLIPJOE && (pin == HPIN_FINISHED || pin == HPIN_INTERRUPTED || pin == HPIN_BADINTERRUPTED)
                ? HW_DRAGGED
                : 0;
        if (w)
        {
            uintptr_t c = 0;
            if (trig) SafeRead(reinterpret_cast<uintptr_t>(trig), &c);
            HideEvt e = {};
            e.what = HE_WATCH;
            e.kind = (uint8_t)kind;
            e.n = w;
            e.com = HideComOf(nat);
            e.npc = w == HW_SEARCH ? HideWho(c) : 0;
            e.lv = g_levelVer;
            if (e.com) HideEvtPut(e);
        }
        if (!copy) return 2;
    }
    if (copy)
        for (uint32_t r : kHideRuns)
            if (r == own) return 2;
    int ti = -1;
    for (int k = 0; k < N_HTELL && ti < 0; k++)
        if (own == kHideTell[k].own && pin == kHideTell[k].pin) ti = k;
    uintptr_t ctx = 0;
    if (trig) SafeRead(reinterpret_cast<uintptr_t>(trig), &ctx);
    if (copy)
    {
        if (ti < 0)
        {
            InterlockedIncrement(&g_hSilent);
            return 1;
        }
        HideEvt e = {};
        e.what = HE_TELL;
        e.kind = (uint8_t)(kind - 2);
        e.n = (uint8_t)ti;
        e.com = HideComOf(nat);
        e.npc = HideWho(ctx);
        e.lv = g_levelVer;
        HideEvtPut(e);
        return 1;
    }
    if (!g_hidesLink) return 2;
    if (ti >= 0)
    {
        InterlockedIncrement(&g_hDropped);
        return 1;
    } // From this machine's copies of the enemies: the host's report comes instead
    if (pin == HPIN_TRIGGERED)
    { // The script has picked its kill
        const int k = own == HN_KILL1      ? 1
                      : own == HN_KILL2    ? 2
                      : own == HN_KILL3    ? 3
                      : own == HN_KILL4    ? 4
                      : own == HN_ALERTJOE ? 5
                                           : 0;
        if (k)
        {
            HideEvt e = {};
            e.what = HE_KILL;
            e.kind = (uint8_t)kind;
            e.n = (uint8_t)k;
            e.com = HideComOf(nat);
            e.npc = HideWho(ctx);
            e.node = NodeHandle(nat);
            e.lv = g_levelVer;
            if (ctx >= 0x10000) SafeCopy(ctx + 0x20, &e.flag, 4);
            const int ci = e.npc ? CopyByHandle(e.npc) : -1;
            if (ci < 0 || ci >= COPY_NPCS) return 2; // Not a copy of one of the host's: this machine's own affair
            HideEvtPut(e);
            InterlockedIncrement(&g_hKillHeld);
            return 1;
        }
    }
    return 2;
}

// ---- the messages between the two games, and the rings between the main loop and the engine thread ----
// - HM_PLACE (client to host, at every change and twice a second while the place is in use): where the hiding place is,
//   and the client's state (kHideBits). The host carries out the differences, so a late join, a reload or a lost link
//   needs nothing of its own. After 3 s without a message it switches its copy off.
// - HM_ASK (client to host): what an enemy is to do (kHideAsk), with the enemy's handle.
// - HM_TELL (host to client): what an enemy did (kHideTell), with its handle.
// - HM_KILL (client to host): the script has picked its kill. n: 1 to 4 one of the Alien's, 5 an android that drags the
//   player out.
// - HM_NO: from the host, that enemy doesn't come. From the client, it hasn't got its player.
enum : uint8_t
{
    HM_PLACE = 1,
    HM_ASK,
    HM_TELL,
    HM_KILL,
    HM_NO
};
#pragma pack(push, 1)
struct HideMsg
{
    NetHdr h;
    uint32_t lvHash;
    uint8_t what, kind, n, bits;
    uint32_t com;
    uint64_t npc;
    float m[12];
}; // m (HM_PLACE): the place of the client's script in the world, in rows (the position at 3, 7 and 11)
#pragma pack(pop)
enum : uint8_t
{
    HL_ON = 100,
    HL_OFF,
    HL_ASK,
    HL_TELL,
    HL_KILL,
    HL_GO,
    HL_NOTHERE,
    HL_NO,
    HL_BROKEN,
    HL_FREED
}; // Lines for the log
struct HideOut
{
    uint8_t what, kind, n, bits;
    uint32_t com;
    uint64_t npc;
    float m[12];
    long lv;
};
static HideMsg g_hin[HIDE_RING];
static volatile long g_hinHead = 0, g_hinTail = 0, g_hinFull = 0;
static HideOut g_hout[HIDE_RING];
static volatile long g_houtHead = 0, g_houtTail = 0, g_houtFull = 0;
static void HideOutPut(uint8_t what, int kind, int n, uint8_t bits, uint32_t com, uint64_t npc,
    const float* m = nullptr) // Engine thread only
{
    const long h = g_houtHead;
    if (h - g_houtTail >= HIDE_RING)
    {
        InterlockedIncrement(&g_houtFull);
        return;
    }
    HideOut& o = g_hout[h & (HIDE_RING - 1)];
    memset(&o, 0, sizeof(o));
    o.what = what;
    o.kind = (uint8_t)kind;
    o.n = (uint8_t)n;
    o.bits = bits;
    o.com = com;
    o.npc = npc;
    o.lv = g_levelVer;
    if (m) memcpy(o.m, m, 48);
    MemoryBarrier();
    g_houtHead = h + 1;
}

// ---- a node's place in the world: 12 floats in rows, the position at 3, 7 and 11 ----
#define RVA_SET_PLACE 0x4BC500 // VA 0x8BC500 __cdecl(handle object**, const float[12]): how SetPosition sets its Result
static bool HideResolved(uint64_t h, bool set, float* m) // Engine thread: sets it, or reads it (set = false)
{
    const uintptr_t mgr = PinMgr();
    if (!mgr || !h) return false;
    LPCRITICAL_SECTION cs = reinterpret_cast<LPCRITICAL_SECTION>(g_base + RVA_SCRIPT_LOCK);
    EnterCriticalSection(cs);
    uintptr_t th = 0;
    bool ok = false;
    __declspec(align(16)) float t[16] = {};
    __try
    {
        const uint64_t hh = h;
        reinterpret_cast<tResolve>(g_base + RVA_RESOLVE)(reinterpret_cast<void*>(mgr), nullptr, &th, &hh);
        const uintptr_t nat = th ? *reinterpret_cast<const uintptr_t*>(th + 0xC) : 0;
        if (nat && set)
        {
            memcpy(t, m, 48);
            reinterpret_cast<uintptr_t(__cdecl*)(uintptr_t*, const float*)>(g_base + RVA_SET_PLACE)(&th, t);
            ok = true;
        }
        else if (nat)
        {
            const uintptr_t ei = reinterpret_cast<uintptr_t(__fastcall*)(void*, void*)>(
                (*reinterpret_cast<void***>(nat))[0x70 / 4])(reinterpret_cast<void*>(nat), nullptr);
            const float* r =
                ei ? reinterpret_cast<const float*(__fastcall*)(void*, void*, float*, uintptr_t*)>(
                         (*reinterpret_cast<void***>(ei))[0x20 / 4])(reinterpret_cast<void*>(ei), nullptr, t, &th)
                   : nullptr;
            if (r)
            {
                memcpy(m, r, 48);
                ok = true;
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        ok = false;
    }
    __try
    {
        HolderRelease(&th);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        ok = false;
    }
    LeaveCriticalSection(cs);
    return ok;
}
// ---- a clip of the partner's copy, loaded and released ----
// The script's own request_load (VA 0x57A4F0) moves the clip out of the zone it is in, and only High and LowMoFo are in
// one (HighAnims, LowAnims). For the copies it does nothing, and without its clip the enemy's half of a kill never
// begins. So a clip is loaded here as a zone loads each of its members (VA 0x946950): first "on_load" (the clip's count
// + 1, and its loader, VA 0x5793F0, takes its first steps), then the entity's own update in each frame for as long as
// it isn't done (bit 25 of its flags), which a zone does from its list of the unfinished. Bit 27 of the flags means
// "loaded once more", which is this load.
#define RVA_MEMBER_LOAD 0x53A1F0 // VA 0x93A1F0 __thiscall(node+4, handle object**, context**) ret 8: "on_load"
#define RVA_MEMBER_UNLOAD 0x539800 // VA 0x939800, with the same arguments: "on_unload"
typedef uint32_t(__fastcall* tMember)(uintptr_t flags, void* edx, uintptr_t* holder, uintptr_t* ctx);
static bool HideClip(uint64_t h, bool on) // Engine thread. Called again in each frame until HideClipIn
{
    const uintptr_t mgr = PinMgr();
    if (!mgr || !h) return false;
    LPCRITICAL_SECTION cs = reinterpret_cast<LPCRITICAL_SECTION>(g_base + RVA_SCRIPT_LOCK);
    EnterCriticalSection(cs);
    uintptr_t th = 0, ch = 0;
    bool ok = false;
    __try
    {
        const uint64_t hh = h;
        reinterpret_cast<tResolve>(g_base + RVA_RESOLVE)(reinterpret_cast<void*>(mgr), nullptr, &th, &hh);
        const uintptr_t nat = th ? *reinterpret_cast<const uintptr_t*>(th + 0xC) : 0;
        if (nat && *reinterpret_cast<const uintptr_t*>(nat + 0x20) == g_base + RVA_EI_PLAYANIM)
        {
            const uint32_t f = *reinterpret_cast<const uint32_t*>(nat + 4);
            const bool other = ((f >> 27) & 1) != (on ? 1u : 0u);
            if (other || (on && ((f >> 25) & 1)))
            {
                reinterpret_cast<tBuildCtx>(g_base + RVA_BUILD_CTX)(
                    reinterpret_cast<void*>(mgr), nullptr, &ch, &th, 0x4000000u, 0, nullptr);
                if (other)
                    reinterpret_cast<tMember>(g_base + (on ? RVA_MEMBER_LOAD : RVA_MEMBER_UNLOAD))(
                        nat + 4, nullptr, &th, &ch);
                else
                {
                    const uintptr_t ei = nat + 0x20;
                    reinterpret_cast<tMember>((*reinterpret_cast<uintptr_t**>(ei))[0x20C / 4])(ei, nullptr, &th, &ch);
                } // The entity's own update (VA 0x579AF0)
            }
            ok = true;
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        ok = false;
    }
    __try
    {
        CtxRelease(&ch);
        HolderRelease(&th);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        ok = false;
    }
    LeaveCriticalSection(cs);
    return ok;
}
// Engine thread: the clip can start at once (the state of its loader, the interface's +0x7C, is 8). A start before that
// is kept by the node and takes effect whenever the clip comes in.
static bool HideClipIn(uint64_t h)
{
    const uintptr_t nat = NodeOfHandle(h, 0);
    uint32_t st = 0;
    return nat && SafeCopy(nat + 0x20 + 0x7C, &st, 4) && st == 8;
}
static void HideAt(const float* m, float x, float y, float z, float* out)
{
    for (int i = 0; i < 3; i++) out[i] = m[i * 4] * x + m[i * 4 + 1] * y + m[i * 4 + 2] * z + m[i * 4 + 3];
}

// ---- the client ----
// Its player's hiding place is told to the host. When its script has picked a kill, the player's half is held until
// this machine's copy of that enemy begins the clip, so that the two halves run together. After 2.7 s without it the
// player's half begins anyway. If that enemy is dead by then or far away, the host says no, and the script lets its
// player out instead.
struct HideMine
{
    uint32_t com;
    uint8_t bits, sent;
    bool said;
    DWORD ms;
};
static HideMine g_hMine[3]; // [1] a locker, [2] a trolley
struct HideKill
{
    bool on;
    uint8_t k, kind, seq0, type0;
    uint32_t com, flag;
    uint64_t npc, node;
    DWORD ms;
};
static HideKill g_hKill = {};
struct HideDrag
{
    bool on;
    uint8_t kind;
    uint32_t com;
    DWORD seen;
};
static HideDrag g_hDrag = {}; // An android drags this machine's own player out of there (HidesWatch)
static volatile long g_hNone = 0, g_hBroken = 0, g_hFreed = 0;
static uint32_t g_hKillClips[8];
static volatile long g_hPlaces = 0, g_hKills = 0, g_hInStep = 0, g_hLate = 0, g_hTold = 0, g_hTellFail = 0;
static bool HideKillClip(uint32_t clip)
{
    for (uint32_t c : g_hKillClips)
        if (c && c == clip) return true;
    return false;
}
// Engine thread: what this machine's copy of that enemy does at the moment (clip: for a scripted animation only).
static bool HideActionOf(uint64_t npc, uint8_t* type, uint8_t* seq, uint32_t* clip)
{
    const int ci = CopyByHandle(npc);
    *type = *seq = 0;
    *clip = 0;
    if (ci < 0 || ci >= COPY_NPCS) return false;
    __try
    {
        const uintptr_t act = *reinterpret_cast<const uintptr_t*>(g_copy[ci].chr + OFF_CHR_ACTION);
        if (act < 0x10000) return false;
        *type = *reinterpret_cast<const uint8_t*>(act + 0x1A);
        *seq = *reinterpret_cast<const uint8_t*>(act + 0x19);
        if (*type == 18) *clip = *reinterpret_cast<const uint32_t*>(act + 0x44 + 10 * 4);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}
// The held half of the kill starts: the player's own clip, the door, the rest of the script (inStep: with the enemy's).
static void HideKillGo(bool inStep, DWORD now)
{
    const HideKill k = g_hKill;
    g_hKill.on = false;
    const uintptr_t mgr = PinMgr();
    int rc = 0;
    if (mgr)
    {
        t_hidePlay = 1;
        rc = FollowFire(mgr, k.node, k.npc, HPIN_TRIGGERED, k.flag);
        if (rc == 0 || rc == 3) rc = FollowFire(mgr, k.node, 0, HPIN_TRIGGERED, k.flag);
        t_hidePlay = 0;
    } // Fired without the enemy if its copy is gone meanwhile
    if (k.k == 5)
    {
        g_hDrag = {};
        g_hDrag.kind = k.kind;
        g_hDrag.com = k.com;
        g_hDrag.seen = now | 1;
        g_hDrag.on = true;
    }
    InterlockedIncrement(inStep ? &g_hInStep : &g_hLate);
    HideOutPut(HL_GO, k.kind, inStep ? 1 : 0, (uint8_t)(rc == 1 ? 1 : 0), (uint32_t)MsAge(k.ms, now), k.npc);
}
static bool HideGoes(DWORD now)
{
    return g_hExitMs && MsAge(g_hExitMs, now) < MsAge(g_hKill.ms, now) + 600;
} // True: the script lets its player out in the same moment, as it does with nobody right before the door
// No attack after all. Either the player gets away (HideGoes; the way out would end their half of the attack 0.2 s
// after it began), or the enemy is dead, too far away by now, or its game is gone. The player gets out, or stays in
// there as if nothing had happened.
static void HideKillNone(DWORD now)
{
    const HideKill k = g_hKill;
    const bool goes = HideGoes(now);
    g_hKill.on = false;
    if (g_selfOver) return;
    const bool joe = k.k == 5, asked = g_hAskOutMs && MsAge(g_hAskOutMs, now) < MsAge(k.ms, now) + 600;
    auto own = [&](uint32_t part, uint32_t pin) { PinDeliverFor(HidePart(k.kind, k.com, part), pin, 0.0f, 0); };
    if (joe)
    {
        own(HN_ATTACKS, HPIN_RESET);
        own(HN_GETOUT, HPIN_RESET);
        own(HN_TRACKER, HPIN_TRUE);
    }
    // For an android's attack, the two "once" nodes reset above are all that has run yet, so the player can stay. An
    // Alien's has switched the place off already, which leaves only the way out.
    own(HN_SAFE, HPIN_TRIGGER);
    const bool out = !goes && (!joe || asked);
    if (out) own(HN_EXIT, HPIN_TRIGGER);
    InterlockedIncrement(&g_hNone);
    HideOutPut(HM_NO, k.kind, k.k, 0, k.com, k.npc);
    HideOutPut(HL_NO, k.kind, k.k, (uint8_t)(goes ? 1 : out ? 2 : 0), (uint32_t)MsAge(k.ms, now), k.npc);
}
static uint8_t g_hSearched = 0;
static uint32_t g_hSearchedCom = 0; // This player's place that the host's enemy searches: its kind (0: none) and id
static void HidesClientTick(DWORD now, bool link)
{
    if (!link && g_hSearched)
    { // Nobody will report the end of the search any more
        const uintptr_t mgr = PinMgr();
        if (mgr)
        {
            t_hidePlay = 1;
            FollowFire(mgr, HidePart(g_hSearched, g_hSearchedCom, HN_SEARCHEND), 0, HPIN_DELAYED, 0x80000000u);
            t_hidePlay = 0;
        }
        g_hSearched = 0;
    }
    for (int kind = 1; kind <= 2; kind++)
    {
        HideMine& p = g_hMine[kind];
        if (!link)
        {
            p.sent = 0;
            p.said = false;
            continue;
        } // Told again when the link is back
        if (!(p.bits | p.sent) || (p.said && p.bits == p.sent && now - p.ms < 500)) continue;
        float m[12] = {};
        if (!HideResolved(((uint64_t)p.com << 32) | kHideInst[kind], false, m) && p.bits) continue;
        HideOutPut(HM_PLACE, kind, 0, p.bits, p.com, 0, m);
        if (p.bits != p.sent) InterlockedIncrement(&g_hPlaces);
        p.sent = p.bits;
        p.ms = now;
        p.said = p.bits != 0;
    }
    if (g_hKill.on)
    {
        uint8_t type = 0, seq = 0;
        uint32_t clip = 0;
        HideActionOf(g_hKill.npc, &type, &seq, &clip);
        const bool begins = type == 18 && (seq != g_hKill.seq0 || g_hKill.type0 != 18) && HideKillClip(clip);
        if (!link || (begins && HideGoes(now)))
            HideKillNone(now);
        else if (begins)
            HideKillGo(true, now);
        else if (MsAge(g_hKill.ms, now) > 2700)
        {
            if (HideGoes(now))
                HideKillNone(now);
            else
                HideKillGo(false, now);
        }
    }
}

// ---- the host: the partner's hiding place, in its own copy of the script ----
struct HideTheirs
{
    uint32_t com;
    uint8_t want, have, in;
    bool placed, on;
    DWORD ms, retry;
    float m[12];
}; // want, have: the state asked for and the one carried out. in: the clips that are loaded.
static HideTheirs g_hTheirs[3];
// Where an enemy stands to search or attack the partner's hiding place (PositionMarker_2). g_hHerPlaceOf: the kind of
// place that counts, 0 for none. g_hHerPlace: the position for each kind.
static volatile int g_hHerPlaceOf = 0;
static float g_hHerPlace[3][3];
static volatile long g_hNotHere = 0, g_hRan = 0, g_hTells = 0, g_hSpared = 0;
static int HideDo(int kind, uint32_t com, uint32_t own, uint32_t pin, uint64_t npc = 0) // A pin of the partner's copy
{
    const int rc = PinDeliverFor(HidePart(kind + 2, com, own), pin, 0.0f, npc);
    if (rc != 1)
        InterlockedIncrement(&g_hNotHere);
    else
        InterlockedIncrement(&g_hRan);
    return rc;
}
static bool HideSet(int kind, uint32_t com, const HideBit& b, bool on) // One bit of the client's state, in the copy
{
    if (!(b.bit & HB_CLIPS)) return HideDo(kind, com, b.own, on ? b.on : b.off) == 1;
    const bool ok = HideClip(HidePart(kind + 2, com, b.own), on);
    InterlockedIncrement(ok ? &g_hRan : &g_hNotHere);
    return ok;
}
static void HidePlaceCopy(int kind, uint32_t com, const float* m)
{
    float t[12];
    memcpy(t, m, 48);
    HideResolved(((uint64_t)com << 32) | kHideInst[kind + 2], true, t);
    if (kind == 1)
    { // The lockers' own correction of where the Alien stands (an override on High alone, in Hiding_logic_common)
        float a[3];
        HideAt(m, 0.006f, -0.86f, 0.4f, a);
        memcpy(t, m, 48);
        t[3] = a[0];
        t[7] = a[1];
        t[11] = a[2];
        HideResolved(HidePart(3, com, HN_ALIENPOS), true, t);
    }
}
// Puts the copy back as the level's start left it, except for its place. The partner's word that they are done comes
// while the last frames of a kill still run, and those read their place from the copy: moving it away would take the
// Alien with it, under the floor and in full view. The game leaves its own instances in place too, until the next use.
static void HideCopyOff(int kind)
{
    HideTheirs& p = g_hTheirs[kind];
    if (!p.com) return;
    for (int k = 7; k >= 0; k--)
        if (p.have & kHideBits[k].bit) HideSet(kind, p.com, kHideBits[k], false);
    HideDo(kind, p.com, HN_SEARCH, HPIN_CANCEL);
    HideDo(kind, p.com, HN_SHOTS, HPIN_STOP);
    HideDo(kind, p.com, HN_ORDER, HPIN_RESETALL);
    HideDo(kind, p.com, HN_ONCE, HPIN_RESET);
    if (p.on) HideOutPut(HL_OFF, kind, 0, 0, p.com, 0);
    p.have = p.want = p.in = 0;
    p.placed = p.on = false;
    if (g_hHerPlaceOf == kind) g_hHerPlaceOf = 0;
}
static void HidesHostTick(DWORD now, bool link)
{
    for (int kind = 1; kind <= 2; kind++)
    {
        HideTheirs& p = g_hTheirs[kind];
        if (!p.on) continue;
        if (!link || !p.want || now - p.ms > 3000)
        {
            HideCopyOff(kind);
            continue;
        }
        if (!p.placed)
        {
            HidePlaceCopy(kind, p.com, p.m);
            float a[3];
            HideAt(p.m, -0.022f, -1.01f, 1.512f, a);
            g_hHerPlaceOf = 0;
            MemoryBarrier();
            memcpy(g_hHerPlace[kind], a, 12);
            MemoryBarrier();
            g_hHerPlaceOf = kind;
            p.placed = true;
        }
        for (const HideBit& b : kHideBits)
            if (p.have & ~p.in & b.bit & HB_CLIPS)
            {
                const uint64_t h = HidePart(kind + 2, p.com, b.own);
                if (HideClipIn(h))
                    p.in |= b.bit;
                else
                    HideClip(h, true);
            }
        if (p.want == p.have || (p.retry && MsAge(p.retry, now) < 500)) continue;
        p.retry = 0;
        p.in &= p.want;
        for (const HideBit& b : kHideBits)
            if ((p.want ^ p.have) & b.bit)
            {
                if (HideSet(kind, p.com, b, (p.want & b.bit) != 0))
                    p.have ^= b.bit;
                else
                    p.retry = now | 1;
            }
    }
}
static void HideTheirPlace(const HideMsg& m, DWORD now)
{
    HideTheirs& p = g_hTheirs[m.kind];
    if (p.on && p.com != m.com) HideCopyOff(m.kind);
    if (!m.bits && !p.on) return;
    if (!p.on)
    {
        p.com = m.com;
        p.have = p.in = 0;
        p.placed = false;
        p.retry = 0;
        p.on = true;
        InterlockedIncrement(&g_hPlaces);
        HideOutPut(HL_ON, m.kind, 0, m.bits, m.com, 0, m.m);
    }
    if (m.bits)
    {
        float d = 0.0f;
        for (int i = 0; i < 12; i++) d += fabsf(m.m[i] - p.m[i]);
        if (d > 0.002f)
        {
            memcpy(p.m, m.m, 48);
            p.placed = false;
        }
    }
    p.want = m.bits;
    p.ms = now;
}
// ---- a search or a drag that was cut short ----
// A second player can shoot the enemy that searches a hiding place, or the android that drags the other one out. The
// script doesn't expect either: it would never hear that the search is over, and never give the dragged player back.
// HidesWatch notices and tells it, for either player's place.
struct HideHunt
{
    bool on;
    uint8_t kind;
    uint32_t com;
    uint64_t npc;
    DWORD seen;
};
// The enemies that search [0] the place of the host's own player and [1] the partner's. kind is 1 or 2 in both cases.
static HideHunt g_hHunt[2] = {};
static void HideHuntStart(int i, int kind, uint32_t com, uint64_t npc, DWORD now)
{
    HideHunt& h = g_hHunt[i];
    h = {};
    h.kind = (uint8_t)kind;
    h.com = com;
    h.npc = npc;
    h.seen = now | 1;
    h.on = npc != 0;
}
// Engine thread: alive and in a scripted animation (action 18), which is all that a search or being dragged out is.
static bool HideBusy(uintptr_t chr)
{
    if (!chr || ChrDead(chr)) return false;
    __try
    {
        const uintptr_t act = *reinterpret_cast<const uintptr_t*>(chr + OFF_CHR_ACTION);
        return act >= 0x10000 && *reinterpret_cast<const uint8_t*>(act + 0x1A) == 18;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}
static void HidesWatch(DWORD now, bool link) // Engine thread
{
    if (g_isHost)
        for (int i = 0; i < 2; i++)
        {
            // The script takes a search for over when its last clip has played out (and two seconds more, HW_SEARCHED).
            // An enemy that is shot, burnt or drawn away leaves "danger" on, and would attack the player as they step
            // out, from wherever it is.
            HideHunt& h = g_hHunt[i];
            if (!h.on) continue;
            if (i && !link)
            {
                h.on = false;
                continue;
            }
            if (HideBusy(FindCharByHandle(h.npc)))
            {
                h.seen = now | 1;
                continue;
            }
            if (MsAge(h.seen, now) < 600) continue; // An Alien's search is three clips, one after the other
            h.on = false;
            int rc = 1;
            if (i)
            {
                for (int k = 0; k < N_HTELL; k++)
                    if (kHideTell[k].own == HN_SEARCHEND) HideOutPut(HM_TELL, h.kind, k, 0, h.com, 0);
            }
            else
            {
                const uintptr_t mgr = PinMgr();
                rc = 0;
                if (mgr)
                {
                    t_hidePlay = 1;
                    rc = FollowFire(mgr, HidePart(h.kind, h.com, HN_SEARCHEND), 0, HPIN_DELAYED, 0x80000000u);
                    t_hidePlay = 0;
                }
            }
            InterlockedIncrement(&g_hBroken);
            HideOutPut(HL_BROKEN, h.kind, i, (uint8_t)(rc == 1 ? 1 : 0), 0, h.npc);
        }
    if (g_hDrag.on)
    {
        // The android's clip gives the player back at its end (Reset, the door's end). An android that was killed
        // during it, or never came, doesn't.
        const uintptr_t me = g_localChr;
        if (!me || ChrDead(me))
            g_hDrag.on = false;
        else if (HideBusy(me))
            g_hDrag.seen = now | 1;
        else if (MsAge(g_hDrag.seen, now) > 2000)
        {
            const HideDrag d = g_hDrag;
            g_hDrag.on = false;
            const uintptr_t mgr = PinMgr();
            int rc = 0;
            if (mgr)
            {
                t_hidePlay = 1;
                rc = FollowFire(mgr, HidePart(d.kind, d.com, HN_CLIPJOE), 0, HPIN_INTERRUPTED, 0x80000000u);
                t_hidePlay = 0;
            }
            InterlockedIncrement(&g_hFreed);
            HideOutPut(HL_FREED, d.kind, 0, (uint8_t)(rc == 1 ? 1 : 0), 0, 0);
        }
    }
}

struct HideWaits
{
    bool on;
    HideMsg m;
    DWORD ms;
};
static HideWaits g_hWaits = {};
static void HideKillNo(const HideMsg& m)
{
    HideOutPut(HM_NO, m.kind, m.n, 0, m.com, m.npc);
}
// The enemy's half of the kill and the door, once its clip is loaded. After 2.1 s it is given up, because the client
// waits no more than 2.7 s.
static void HideKillStart(DWORD now)
{
    const HideMsg& m = g_hWaits.m;
    const bool joe = m.n == 5;
    const uint32_t clip = joe ? HN_CLIPJOE : kHideBits[2 + m.n].own;
    if (!HideClipIn(HidePart(m.kind + 2, m.com, clip)))
    {
        if (MsAge(g_hWaits.ms, now) > 2100)
        {
            g_hWaits.on = false;
            HideOutPut(HL_NOTHERE, m.kind, m.n, 0, 0, m.npc);
            HideKillNo(m);
        }
        return;
    }
    g_hWaits.on = false;
    g_hHunt[1].on = false;
    HideDo(m.kind, m.com, joe ? HN_ALERTJOE : HN_ALERT, HPIN_TRIGGER, m.npc);
    if (joe) HideDo(m.kind, m.com, HN_TALK, HPIN_TRIGGER, m.npc);
    if (HideDo(m.kind, m.com, clip, HPIN_APPLY, m.npc) != 1)
    {
        HideKillNo(m);
        return;
    }
    InterlockedIncrement(&g_hKills);
    if (!joe) g_herTakenMs = now | 1;
    const int ev = joe ? 10 : 10 + m.n;
    if (g_dLocker)
    {
        DoorLocker(g_dLocker, ev, 0x80000000u);
        g_dLockerDone = ev;
        g_dLockerDoneMs = now | 1;
    } // The client reports the same event as its half begins. doors.h drops it (g_dLockerDone)
}
// The client's script has picked a kill: refused unless that enemy is alive, of the right kind and within 15 m.
static void HideKillHere(const HideMsg& m, DWORD now)
{
    const uintptr_t chr = FindCharByHandle(m.npc);
    int cls = -1;
    float d2 = 1e9f;
    HideTheirs& p = g_hTheirs[m.kind];
    if (chr) __try
        {
            cls = PreyClass(chr);
            if (*reinterpret_cast<const uint32_t*>(chr + 0x320 + 0xC) == 4) cls = -1;
            float q[3];
            memcpy(q, reinterpret_cast<const void*>(chr + OFF_CHR_POS), 12);
            d2 = (q[0] - p.m[3]) * (q[0] - p.m[3]) + (q[1] - p.m[7]) * (q[1] - p.m[7]) +
                 (q[2] - p.m[11]) * (q[2] - p.m[11]);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            cls = -1;
        }
    const bool joe = m.n == 5, ok = p.on && p.com == m.com && (joe ? cls == 2 || cls == 7 : cls == 1) && d2 < 225.0f;
    HideOutPut(HL_KILL, m.kind, m.n, ok ? 1 : 0, (uint32_t)sqrtf(d2 > 1e8f ? 0.0f : d2), m.npc);
    if (!ok)
    {
        HideKillNo(m);
        return;
    }
    HidesHostTick(now, true); // Its place and its clips may have come in the same frame
    g_hWaits.m = m;
    g_hWaits.ms = now;
    g_hWaits.on = true;
    HideKillStart(now);
}

// ---- the engine thread (EngineTick, after DoorsTick) ----
// An enemy's look at a player who climbs in is repeated ten times a second. The client is told of it twice a second.
static bool HideSeenLately(uint64_t npc, DWORD now)
{
    static struct
    {
        uint64_t npc;
        DWORD ms;
    } s[8] = {};
    int at = 0;
    for (int i = 0; i < 8; i++)
    {
        if (s[i].npc == npc)
        {
            if (now - s[i].ms < 450) return true;
            at = i;
            break;
        }
        if (s[i].ms < s[at].ms) at = i;
    }
    s[at].npc = npc;
    s[at].ms = now;
    return false;
}
static void HidesTick()
{
    const DWORD now = GetTickCount();
    const bool link = g_hidesLink;
    static long s_lv = -1, s_rl = 0;
    static uintptr_t s_pl = 0;
    static DWORD s_fresh = 0;
    if (g_levelVer != s_lv || g_itemReload != s_rl || (g_localChr && g_localChr != s_pl))
    {
        // Another level, or the same one loaded again (the player may be at the same place in memory then): the
        // script's own state is new
        s_lv = g_levelVer;
        s_rl = g_itemReload;
        if (g_localChr) s_pl = g_localChr;
        memset(g_hMine, 0, sizeof(g_hMine));
        g_hKill.on = false;
        g_hWaits.on = false;
        g_hHerPlaceOf = 0;
        g_hinTail = g_hinHead;
        g_herTakenMs = 0;
        g_hHunt[0].on = g_hHunt[1].on = g_hDrag.on = false;
        g_hAskOutMs = g_hExitMs = 0;
        g_hSearched = 0;
        for (HideTheirs& p : g_hTheirs) memset(&p, 0, sizeof(p));
        s_fresh = g_isHost ? now | 1 : 0;
    }
    if (s_fresh && g_localChr && MsAge(s_fresh, now) > 1500 && !WorldStands())
    {
        // The host: in a save made while the partner was hiding, the copy is at work. It is switched off, unless they
        // hide again.
        s_fresh = 0;
        static const uint32_t kCom[] = {0x26CBFDCBu, 0x39D94935u, 0xEFB20D17u}; // Hiding_logic_common's ids (19 levels)
        for (int kind = 1; kind <= 2; kind++)
            if (!g_hTheirs[kind].on)
                for (uint32_t com : kCom)
                    if (NodeOfHandle(HidePart(kind + 2, com, HN_HIDING), 0))
                    {
                        g_hTheirs[kind].com = com;
                        g_hTheirs[kind].have = HB_IN | HB_ENTER | HB_SEARCH;
                        HideCopyOff(kind);
                        g_hTheirs[kind].com = 0;
                    }
    }
    while (g_hevtTail != g_hevtHead)
    { // What the hooks saw
        const HideEvt e = g_hevt[g_hevtTail & (HIDE_RING - 1)];
        MemoryBarrier();
        g_hevtTail++;
        if (e.lv != g_levelVer) continue;
        if (e.what == HE_BIT)
        {
            HideMine& p = g_hMine[e.kind];
            if (p.com != e.com)
            {
                p.com = e.com;
                p.bits = 0;
            }
            p.bits = e.on ? p.bits | e.n : p.bits & ~e.n;
        }
        else if (e.what == HE_ASK)
        {
            if (link)
            {
                HideOutPut(HM_ASK, e.kind, e.n, 0, e.com, e.npc);
                HideOutPut(HL_ASK, e.kind, e.n, 0, e.com, e.npc);
            }
        }
        else if (e.what == HE_KILL)
        {
            if (g_hKill.on) HideKillGo(false, now);
            HideKill& k = g_hKill;
            k = {};
            k.k = e.n;
            k.kind = e.kind;
            k.com = e.com;
            k.npc = e.npc;
            k.node = e.node;
            k.flag = e.flag;
            k.ms = now;
            uint32_t c = 0;
            HideActionOf(e.npc, &k.type0, &k.seq0, &c);
            k.on = true;
            HideOutPut(HM_KILL, e.kind, e.n, 0, e.com, e.npc);
            HideOutPut(HL_KILL, e.kind, e.n, 2, 0, e.npc);
        }
        else if (e.what == HE_WATCH)
        {
            HideHunt& h = g_hHunt[e.kind > 2 ? 1 : 0];
            if (e.n == HW_SEARCH)
                HideHuntStart(0, e.kind, e.com, e.npc, now);
            else if (e.n == HW_DRAGGED)
                g_hDrag.on = false;
            else
            {
                h.on = false;
                if (e.n == HW_DRAG && link)
                {
                    g_hDrag = {};
                    g_hDrag.kind = e.kind;
                    g_hDrag.com = e.com;
                    g_hDrag.seen = now | 1;
                    g_hDrag.on = true;
                }
            }
        }
        else if (e.what == HE_TELL && link)
        {
            if (kHideTell[e.n].own == HN_SEARCHED) HideHuntStart(1, e.kind, e.com, e.npc, now);
            if (kHideTell[e.n].own == HN_SEES && HideSeenLately(e.npc, now)) continue;
            InterlockedIncrement(&g_hTells);
            HideOutPut(HM_TELL, e.kind, e.n, 0, e.com, e.npc);
            HideOutPut(HL_TELL, e.kind, e.n, 0, e.com, e.npc);
            // Once the player is out of the locker the android strangles them: the copy's script goes on with that.
            if (kHideTell[e.n].own == HN_CLIPJOE && kHideTell[e.n].pin == HPIN_FINISHED)
                HideDo(e.kind, e.com, HN_TARGET, HPIN_APPLY, e.npc);
        }
    }
    while (g_hinTail != g_hinHead)
    { // The partner's messages
        const HideMsg m = g_hin[g_hinTail & (HIDE_RING - 1)];
        MemoryBarrier();
        g_hinTail++;
        if (!link) continue;
        if (g_isHost)
        {
            if (m.what == HM_PLACE)
                HideTheirPlace(m, now);
            else if (m.what == HM_ASK && m.n < N_HASK && kHideAsk[m.n].send)
            {
                HideTheirs& p = g_hTheirs[m.kind];
                const bool here = p.on && p.com == m.com;
                if (here) HideDo(m.kind, m.com, kHideAsk[m.n].own, kHideAsk[m.n].pin, m.npc);
                HideOutPut(HL_ASK, m.kind, m.n, here ? 1 : 0, m.com, m.npc);
            }
            else if (m.what == HM_KILL && m.n >= 1 && m.n <= 5)
                HideKillHere(m, now);
            else if (m.what == HM_NO)
            {
                g_herTakenMs = 0;
                g_hWaits.on = false;
            }
        }
        else if (m.what == HM_NO)
        {
            if (g_hKill.on && g_hKill.kind == m.kind && g_hKill.k == m.n && g_hKill.com == m.com) HideKillNone(now);
        }
        else if (m.what == HM_TELL && m.n < N_HTELL)
        {
            if (kHideTell[m.n].own == HN_CLIPJOE) g_hDrag.on = false;
            g_hSearched = kHideTell[m.n].own == HN_SEARCHED    ? m.kind
                          : kHideTell[m.n].own == HN_SEARCHEND ? 0
                                                               : g_hSearched;
            if (g_hSearched) g_hSearchedCom = m.com;
            const uintptr_t mgr = PinMgr();
            int rc = 0;
            if (mgr)
            {
                t_hidePlay = 1;
                rc = FollowFire(
                    mgr, HidePart(m.kind, m.com, kHideTell[m.n].own), m.npc, kHideTell[m.n].pin, 0x80000000u);
                t_hidePlay = 0;
            }
            InterlockedIncrement(rc == 1 ? &g_hTold : &g_hTellFail);
            HideOutPut(HL_TELL, m.kind, m.n, rc == 1 ? 1 : 2, m.com, m.npc);
        }
    }
    if (g_isHost)
    {
        HidesHostTick(now, link);
        if (g_hWaits.on)
        {
            if (link)
                HideKillStart(now);
            else
                g_hWaits.on = false;
        }
    }
    else
        HidesClientTick(now, link);
    HidesWatch(now, link);
}

// ---- the host: the partner's body as "the player" ----
// The marks the script puts on its player (hiding, to be attacked in there, held out, not to be touched) are set on the
// partner's body by partner.h (HerStateTick). Below are the places that ask for "the player" outright, or that only
// believe a character with a player's controller: VariableThePlayer in the partner's copies (three reads, each
// __thiscall on its interface, which is node+0x14), the way to a hidden target, an Alien's search, and the end of the
// role HIDING_PLAYER. The question "is my target the player?" is in prey.h.
#define RVA_PL_CHR 0x0931A0 // VA 0x4931A0 (arg) ret 4: the Character
#define RVA_PL_OBJ 0x093220 // VA 0x493220 (arg) ret 4: the Character + 0x3570
#define RVA_PL_PLACE 0x093240 // VA 0x493240 (float out[12], arg) ret 8: the place, in rows, from chr+0x70 and +0x174
#define RVA_PL_IFACE 0xDD1028 // VA 0x11D1028: the vtable of that interface
typedef uintptr_t(__fastcall* tPlRead)(uintptr_t iface, void* edx, uintptr_t arg);
typedef float*(__fastcall* tPlPlace)(uintptr_t iface, void* edx, float* out, uintptr_t arg);
static tPlRead oPlChr = nullptr, oPlObj = nullptr;
static tPlPlace oPlPlace = nullptr;
static volatile long g_hAsHer = 0, g_hRoutes = 0, g_hRoles = 0, g_hSearches = 0;
static inline uintptr_t HideHerFor(uintptr_t iface) // The partner's body, for a node of the partner's copies (else 0)
{
    if (!g_isHost || !g_partnerChr || !iface || HideKindOf(iface - 0x14) < 3) return 0;
    InterlockedIncrement(&g_hAsHer);
    return g_partnerChr;
}
static uintptr_t __fastcall hPlChr(uintptr_t iface, void* edx, uintptr_t arg)
{
    const uintptr_t her = HideHerFor(iface);
    return her ? her : oPlChr(iface, edx, arg);
}
static uintptr_t __fastcall hPlObj(uintptr_t iface, void* edx, uintptr_t arg)
{
    const uintptr_t her = HideHerFor(iface);
    return her ? her + 0x3570 : oPlObj(iface, edx, arg);
}
static float* __fastcall hPlPlace(uintptr_t iface, void* edx, float* out, uintptr_t arg)
{
    const uintptr_t her = HideHerFor(iface);
    if (her) __try
        {
            const float* p = reinterpret_cast<const float*>(her + OFF_CHR_POS);
            const float y = *reinterpret_cast<const float*>(her + OFF_CHR_YAW), c = cosf(y), s = sinf(y);
            const float r[12] = {c, 0, s, p[0], 0, 1, 0, p[1], -s, 0, c, p[2]};
            memcpy(out, r, 48);
            return out;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    return oPlPlace(iface, edx, out, arg);
}
// ---- the way to a target that hides ----
// VA 0x71CFD0 __thiscall(a target's record, u32) ret 4: the way to the target (+0x42C). It asks for the mark "hiding"
// only if the target has a player's controller (chr+0x31C, +0x48).
#define RVA_ROUTE 0x31CFD0
#define RVA_ROUTE_HIDE 0x30FF20 // VA 0x70FF20, the same arguments: the way to the front of the hiding place
// That front is one global, VA 0x16B18A8: 3 floats, written by the script's NPC_SetHidingNearestLocation (VA 0x6C4516)
// and read in VA 0x70FF20 only.
#define RVA_HIDE_FRONT 0x12B18A8
typedef uint32_t(__fastcall* tRoute)(uintptr_t rec, void* edx, uint32_t a);
static tRoute oRoute = nullptr, oRouteHide = nullptr;
static CRITICAL_SECTION g_hRouteCs;
static bool g_hRouteCsUp = false;
static bool HerHides()
{
    if (!HidesOn() || !g_hHerPlaceOf) return false;
    const int st = HerState();
    return st > 0 && (st & SW_HIDING);
}
static uint32_t __fastcall hRoute(uintptr_t rec, void* edx, uint32_t a)
{
    if (g_isHost && g_partnerChr && rec && HerHides())
    {
        bool hers = false;
        __try
        {
            const uintptr_t t = *reinterpret_cast<const uintptr_t*>(rec + OFF_REC_TARGET);
            hers = t == g_partnerChr && !*reinterpret_cast<const uint8_t*>(t + 0x2B4) &&
                   !*reinterpret_cast<const uint8_t*>(t + 0x2B3);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
        if (hers)
        {
            InterlockedIncrement(&g_hRoutes);
            return reinterpret_cast<tRoute>(g_base + RVA_ROUTE_HIDE)(rec, edx, a);
        } // This call goes through hRouteHide
    }
    return oRoute(rec, edx, a);
}
// Both players may hide, but there is only one global. The partner's place is put into it for as long as this runs.
static uint32_t __fastcall hRouteHide(uintptr_t rec, void* edx, uint32_t a)
{
    EnterCriticalSection(&g_hRouteCs);
    float* const at = reinterpret_cast<float*>(g_base + RVA_HIDE_FRONT);
    float was[3] = {}, hers[3];
    bool swap = false;
    const int kind = g_hHerPlaceOf;
    __try
    {
        swap = g_isHost && g_partnerChr && *reinterpret_cast<const uintptr_t*>(rec + OFF_REC_TARGET) == g_partnerChr &&
               kind;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        swap = false;
    }
    if (swap)
    {
        memcpy(hers, g_hHerPlace[kind], 12);
        memcpy(was, at, 12);
        memcpy(at, hers, 12);
    }
    const uint32_t r = oRouteHide(rec, edx, a);
    if (swap && !memcmp(at, hers, 12)) memcpy(at, was, 12); // Not if this player hid meanwhile: theirs is in it
    LeaveCriticalSection(&g_hRouteCs);
    return r;
}
// ---- an Alien's search near its target ----
// Whether the target hides (data+0x58) decides how long the Alien looks. The game sees that only of a target with a
// player's controller.
#define RVA_SEARCH_SET 0x30BBB0 // VA 0x70BBB0 __thiscall(node, Character*, a, b, its data, c) ret 0x14
typedef void(__fastcall* tSearchSet)(
    void* node, void* edx, uintptr_t chr, uint32_t a, uint32_t b, uintptr_t d, uint32_t c);
static tSearchSet oSearchSet = nullptr;
static void __fastcall hSearchSet(void* node, void* edx, uintptr_t chr, uint32_t a, uint32_t b, uintptr_t d, uint32_t c)
{
    oSearchSet(node, edx, chr, a, b, d, c);
    if (PreyActive() && chr && d && HerHides()) __try
        {
            if (PreyTargetOf(chr) == g_partnerChr)
            {
                *reinterpret_cast<uint8_t*>(d + 0x58) = 1;
                InterlockedIncrement(&g_hSearches);
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
}
// ---- the end of the role HIDING_PLAYER ----
// VA 0x763E80 (esi = the role, +0x10 its character) reads the player by itself: `mov eax,[Main]`, and on from there.
// These five bytes become a call that returns the same, or, for an NPC that hunts the partner, a stand-in whose first
// player is the partner's body. In the stand-in, Main's +8 is the character manager, whose +0x80 are the players and
// +0x84 their number.
#define RVA_ROLE_MAIN 0x363E9F // VA 0x763E9F
static uint32_t g_hStandMain[4], g_hStandMgr[0x24], g_hStandHer[1];
static uintptr_t __cdecl HideRoleMain(uintptr_t npc)
{
    const uintptr_t m = *reinterpret_cast<const uintptr_t*>(g_base + RVA_MAIN);
    if (PreyActive() && npc) __try
        {
            if (PreyTargetOf(npc) == g_partnerChr)
            {
                g_hStandHer[0] = (uint32_t)g_partnerChr;
                g_hStandMgr[0x80 / 4] = (uint32_t)(uintptr_t)g_hStandHer;
                g_hStandMgr[0x84 / 4] = 1;
                g_hStandMain[2] = (uint32_t)(uintptr_t)g_hStandMgr;
                InterlockedIncrement(&g_hRoles);
                return reinterpret_cast<uintptr_t>(g_hStandMain);
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    return m;
}
static __declspec(naked) void HideRoleStub()
{
    __asm {
        push ecx
        push edx
        push dword ptr [esi + 0x10]
        call HideRoleMain
        add esp, 4
        pop edx
        pop ecx
        ret
    }
}
static bool HideRolePatch(GameBase base)
{
    const uintptr_t c = base + RVA_ROLE_MAIN;
    uint8_t op = 0;
    uint32_t at = 0;
    static const unsigned char after[] = {
        0x8B, 0x40, 0x08, 0x8B, 0x88, 0x84, 0x00, 0x00, 0x00}; // mov eax,[eax+8]; mov ecx,[eax+0x84]
    if (!SafeCopy(c, &op, 1) || op != 0xA1 || !SafeCopy(c + 1, &at, 4) || at != base + RVA_MAIN ||
        !BytesAt(c + 5, after, sizeof(after)))
        return false;
    uint8_t b[5] = {0xE8};
    const int32_t rel = (int32_t)(reinterpret_cast<uintptr_t>(&HideRoleStub) - (c + 5));
    memcpy(b + 1, &rel, 4);
    DWORD old = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(c), 5, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(reinterpret_cast<void*>(c), b, 5);
    VirtualProtect(reinterpret_cast<void*>(c), 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(c), 5);
    return true;
}

// ---- the main loop ----
static volatile long g_hSent = 0, g_hRecv = 0, g_hOtherLevel = 0;
static void HidesOnPacket(const unsigned char* p, int n)
{
    if (n < (int)sizeof(HideMsg))
    {
        InterlockedIncrement(&g_netShort);
        return;
    }
    HideMsg m;
    memcpy(&m, p, sizeof(m));
    if (!HidesOn() || m.what < HM_PLACE || m.what > HM_NO || m.kind < 1 || m.kind > 2 || !m.com ||
        !BodyFinite(m.m, 12, 1e4f))
        return;
    if (m.lvHash != FollowLevelHash())
    {
        InterlockedIncrement(&g_hOtherLevel);
        return;
    }
    const long h = g_hinHead;
    if (h - g_hinTail >= HIDE_RING)
    {
        InterlockedIncrement(&g_hinFull);
        return;
    }
    g_hin[h & (HIDE_RING - 1)] = m;
    MemoryBarrier();
    g_hinHead = h + 1;
    InterlockedIncrement(&g_hRecv);
}
static void HidesPump(bool link)
{
    if (g_selfOver || PartnerOver()) link = false;
    g_hidesLink = link;
    while (g_houtTail != g_houtHead)
    {
        const HideOut o = g_hout[g_houtTail & (HIDE_RING - 1)];
        MemoryBarrier();
        g_houtTail++;
        if (o.what < HL_ON)
        {
            if (!link || o.lv != g_levelVer) continue;
            HideMsg m;
            memset(&m, 0, sizeof(m));
            NetHeader(m.h, NK_HIDE);
            m.lvHash = FollowLevelHash();
            m.what = o.what;
            m.kind = o.kind;
            m.n = o.n;
            m.bits = o.bits;
            m.com = o.com;
            m.npc = o.npc;
            memcpy(m.m, o.m, 48);
            if (cooplink::SendReliable(&m, sizeof(m))) InterlockedIncrement(&g_hSent);
            continue;
        }
        static int s_lines = 0;
        if (s_lines >= 120) continue; // The first 120 of a session. HidesStatsLine counts the rest
        s_lines++;
        const char* const at = o.kind == 1 ? "locker" : "trolley";
        const unsigned who = (unsigned)o.npc;
        switch (o.what)
        {
        case HL_ON:
            printf(
                "[hide] the partner uses a %s at %.1f, %.1f, %.1f: this game's enemies know it as theirs (state %02X)\n",
                at, o.m[3], o.m[7], o.m[11], o.bits);
            break;
        case HL_OFF: printf("[hide] the partner is done with the %s\n", at); break;
        case HL_ASK:
            if (g_isHost)
                printf("[hide] the partner's %s: %08X is to %s%s\n", at, who, kHideAsk[o.n].name,
                    o.bits ? "" : " -- !! but its place isn't known here");
            else
                printf("[hide] your %s: the host's %08X is to %s\n", at, who, kHideAsk[o.n].name);
            break;
        case HL_TELL:
            if (g_isHost)
                printf("[hide] the partner's %s: %08X %s\n", at, who, kHideTell[o.n].name);
            else
                printf("[hide] your %s: the host's %08X %s%s\n", at, who, kHideTell[o.n].name,
                    o.bits == 1 ? "" : " -- !! not played");
            break;
        case HL_KILL:
            if (o.bits == 2)
                printf("[hide] your %s: %08X has you (kill %d), held till the host's begins\n", at, who, o.n);
            else
                printf("[hide] the partner's %s: %08X takes them (kill %d, from %u m)%s\n", at, who, o.n, o.com,
                    o.bits ? "" : " -- !! refused: not that enemy, or not there");
            break;
        case HL_NOTHERE:
            printf("[hide] the partner's %s: !! the clip of kill %d didn't load in time: %08X does nothing here\n", at,
                o.n, who);
            break;
        case HL_NO:
            printf("[hide] your %s: %08X doesn't get you (kill %d, after %u ms)%s\n", at, who, o.n, o.com,
                o.bits == 1   ? ": you get out"
                : o.bits == 2 ? ": the way out opened"
                              : ": you stay in there");
            break;
        case HL_BROKEN:
            printf("[hide] %s %s: %08X was stopped searching it%s\n", o.n ? "the partner's" : "your", at, who,
                o.bits ? "" : " -- !! the script couldn't be told");
            break;
        case HL_FREED:
            printf("[hide] your %s: whoever dragged you out is gone%s\n", at,
                o.bits ? "" : " -- !! the script couldn't be told");
            break;
        case HL_GO:
            printf("[hide] your half of it began %s after %u ms%s\n",
                o.n ? "with the host's," : "!! without the host's,", o.com, o.bits ? "" : " -- !! it didn't go in");
            break;
        }
    }
}
static void HidesStatsLine()
{
    if (g_hNone | g_hBroken | g_hFreed)
        printf(
            "[hide] attacks with nobody to make them any more %ld | searches broken off %ld | players nobody held any more %ld\n",
            (long)g_hNone, (long)g_hBroken, (long)g_hFreed);
    if (!(g_hPlaces | g_hAsked | g_hTold | g_hTells | g_hKills | g_hKillHeld)) return;
    if (g_isHost)
        printf(
            "[hide] host: the partner's hiding places %ld | steps run here for them %ld (not here %ld), told them %ld, kills %ld | asked for the player, given her %ld; ways to her place %ld, searches %ld, the role's end %ld | silent %ld\n",
            (long)g_hPlaces, (long)g_hRan, (long)g_hNotHere, (long)g_hTells, (long)g_hKills, (long)g_hAsHer,
            (long)g_hRoutes, (long)g_hSearches, (long)g_hRoles, (long)g_hSilent);
    else
        printf(
            "[hide] client: changes of your hiding place told %ld | steps of the enemies held here %ld, of the host's played %ld (failed %ld), your copies' own dropped %ld | kills %ld: in step %ld, late %ld\n",
            (long)g_hPlaces, (long)g_hAsked, (long)g_hTold, (long)g_hTellFail, (long)g_hDropped, (long)g_hKillHeld,
            (long)g_hInStep, (long)g_hLate);
    if (g_hevtFull | g_hinFull | g_houtFull | g_hOtherLevel)
        printf("[hide] !! rings full %ld, %ld, %ld | of another level %ld\n", (long)g_hevtFull, (long)g_hinFull,
            (long)g_houtFull, (long)g_hOtherLevel);
}
// Returns what is in, as bits: 1 "the player" in the copies, 2 the ways, 4 the search, 8 the role's end, 16 the
// functions it calls. Without all of them (31) the module stays off (coop.cpp).
static int InstallHides(GameBase base)
{
    static const unsigned char pA[] = {0xA1}, pB[] = {0x8B, 0x48, 0x0C, 0xE8},
                               pB3[] = {0x8B, 0x48, 0x0C, 0x81, 0xEC, 0x98, 0x00, 0x00, 0x00,
                                   0xE8}; // mov eax,[Main]; mov ecx,[eax+0xC]; (sub esp,0x98;) call
    static const unsigned char pE1[] = {0xC2, 0x04, 0x00},
                               pE2[] = {0x85, 0xC0, 0x74, 0x08, 0x05, 0x70, 0x35, 0x00, 0x00, 0xC2, 0x04,
                                   0x00}; // ret 4 | test eax,eax; je; add eax,0x3570; ret 4
    static const unsigned char pS[] = {0x6A, 0xFF, 0x68}; // push -1; push <SEH>
    // Both at +0x15: sub esp,0xC4; push esi; mov esi,ecx | sub esp,0xD0; three pushes; mov esi,ecx; xor ebp,ebp
    static const unsigned char pR[] = {0x81, 0xEC, 0xC4, 0x00, 0x00, 0x00, 0x56, 0x8B, 0xF1},
                               pH[] = {0x81, 0xEC, 0xD0, 0x00, 0x00, 0x00, 0x53, 0x55, 0x56, 0x8B, 0xF1, 0x33, 0xED};
    // At +0x15: sub esp,0x20; push ebx; push ebp; push esi; push edi; mov edi,[esp+0x40] | at +0xD0: mov [ebp+0x58],al
    static const unsigned char pQ[] = {0x83, 0xEC, 0x20, 0x53, 0x55, 0x56, 0x57, 0x8B, 0x7C, 0x24, 0x40},
                               pQ2[] = {0x88, 0x45, 0x58};
    // push ebp; mov ebp,esp; push -1; push <SEH> | VA 0x7260A0: push esi; mov esi,ecx; mov ecx,[esi+0x128]
    static const unsigned char pP[] = {0x55, 0x8B, 0xEC, 0x6A, 0xFF, 0x68},
                               pN[] = {0x56, 0x8B, 0xF1, 0x8B, 0x8E, 0x28, 0x01, 0x00, 0x00};
    auto hook = [&](uintptr_t at, void* fn, void* orig) {
        return MH_CreateHook(reinterpret_cast<LPVOID>(at), fn, reinterpret_cast<LPVOID*>(orig)) == MH_OK &&
               MH_EnableHook(reinterpret_cast<LPVOID>(at)) == MH_OK;
    };
    auto slot = [&](uint32_t off, uintptr_t fn) {
        uintptr_t v = 0;
        return SafeRead(base + RVA_PL_IFACE + off, &v) && v == fn;
    };
    static const char* const kc[8] = {"kill_fp_hiding_locker_001", "kill_fp_hiding_locker_002",
        "kill_fp_hiding_locker_low_001", "kill_fp_hiding_locker_low_002", "kill_fp_hiding_locker_low_003",
        "kill_fp_hiding_locker_low_004", "player_hiding_draggedout_android", "player_hiding_low_draggedout_android"};
    for (int i = 0; i < 8; i++) g_hKillClips[i] = Fnv1a(kc[i]);
    if (!g_hRouteCsUp)
    {
        InitializeCriticalSection(&g_hRouteCs);
        g_hRouteCsUp = true;
    }
    int r = 0;
    const uintptr_t c1 = base + RVA_PL_CHR, c2 = base + RVA_PL_OBJ, c3 = base + RVA_PL_PLACE, w = base + RVA_ROUTE,
                    wh = base + RVA_ROUTE_HIDE, q = base + RVA_SEARCH_SET;
    static const unsigned char pL[] = {0x8B, 0x01, 0x8B, 0xC8, 0xC1, 0xE9, 0x1A, 0xF6, 0xC1, 0x01},
                               pU[] = {0x8B, 0x01, 0x8B, 0x75, 0x08, 0x8B, 0xC8, 0xC1, 0xE9, 0x1B, 0x33, 0xDB, 0xF6,
                                   0xC1, 0x01}; // The tests of the flags: bit 26 in "on_load", bit 27 in "on_unload"
    if (BytesAt(base + RVA_SET_PLACE, pP, 6) && BytesAt(base + RVA_HID_NEWS, pN, 9) &&
        BytesAt(base + RVA_MEMBER_LOAD, pP, 6) && BytesAt(base + RVA_MEMBER_LOAD + 0x29, pL, 10) &&
        BytesAt(base + RVA_MEMBER_UNLOAD, pP, 6) && BytesAt(base + RVA_MEMBER_UNLOAD + 0x25, pU, 15))
        r |= 16;
    if (BytesAt(c1, pA, 1) && BytesAt(c1 + 5, pB, 4) && BytesAt(c1 + 0xD, pE1, 3) && BytesAt(c2, pA, 1) &&
        BytesAt(c2 + 5, pB, 4) && BytesAt(c2 + 0xD, pE2, 12) && BytesAt(c3, pA, 1) && BytesAt(c3 + 5, pB3, 10) &&
        slot(0x20, c3) && slot(0xB0, c1) && hook(c1, reinterpret_cast<void*>(&hPlChr), &oPlChr) &&
        hook(c2, reinterpret_cast<void*>(&hPlObj), &oPlObj) && hook(c3, reinterpret_cast<void*>(&hPlPlace), &oPlPlace))
        r |= 1;
    if (BytesAt(w, pS, 3) && BytesAt(w + 0x15, pR, 9) && BytesAt(wh, pS, 3) && BytesAt(wh + 0x15, pH, 13) &&
        hook(wh, reinterpret_cast<void*>(&hRouteHide), &oRouteHide) &&
        hook(w, reinterpret_cast<void*>(&hRoute), &oRoute))
        r |= 2;
    if (BytesAt(q, pS, 3) && BytesAt(q + 0x15, pQ, 11) && BytesAt(q + 0xD0, pQ2, 3) &&
        hook(q, reinterpret_cast<void*>(&hSearchSet), &oSearchSet))
        r |= 4;
    if (HideRolePatch(base)) r |= 8;
    return r;
}
