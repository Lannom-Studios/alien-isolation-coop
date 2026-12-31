#pragma once
// The game's own request and event bus, carried between the two machines: the damage, and the events of the level
// scripts' multiplayer nodes.
//
// Every hit is a request, which its poster (any thread) puts on the bus. In the next frame its handler posts the paired
// event, and the event's handler applies it (the main thread): the damage, the victim's reaction, what the NPCs notice.
// The bus was made to cross a network and only its transport is missing, so a hit needs no message of the mod's own:
// - The host sends the damage events on the partner's body. The client applies them to its own player through the
//   game's handler.
// - The client sends its player's hits on the copies and on the partner's body. The host posts them anew.
// - What the other machine decides is dropped where it is posted: the hits of the copies and of the partner's body,
//   whatever else hurts them on the client, and the partner's own hazards on the host.
// Characters travel by their level handles, the same on both machines, but the two players as roles: the sender's, the
// receiver's.
// Also here: the shared world (what a player does to the level happens in both games), friendly fire, and the damage of
// guns to the partner's body.
#include "partner/partner.h" // The partner's handle, the copies, the link

#define RVA_REQ_POST 0x62A290 // VA 0xA2A290 __cdecl(u16 id, const void* p, u32 n): queues a request (any thread)
#define RVA_EVT_POST 0x62A810 // VA 0xA2A810 __cdecl(u16 id, const void* p, u32 n): applies an event (the main thread)
#define RVA_BUS_REPLAY 0x62A4C0 // VA 0xA2A4C0 __cdecl(): is the client applying the server's events? All posters ask it
#define RVA_EVT_FLUSH 0x62A5C0 // VA 0xA2A5C0 __fastcall(evtBus): the frame's event flush (the main thread)
#define RVA_APPLY_DMG 0x3CAAC0 // VA 0x7CAAC0 ApplyDamage __thiscall(chr+0x320, amount, Character* attacker, 7 more)
enum BusKind : uint8_t
{
    BK_KILL,
    BK_ATTACKED,
    BK_MELEE_WARN,
    BK_KO,
    BK_MELEE,
    BK_WEAPON,
    BK_MULTI,
    BK_DOT,
    BK_NBCAST,
    BK_NSYNC1,
    BK_NALL,
    BK_GRABTICK,
    BK_GRABEND,
    BK_N
};
struct BusKindInfo
{
    const char* name;
    uint32_t reqRva;
    uint16_t size;
    uint8_t fwdEvt;
};
// reqRva: the request's type record (its event's is 0x14 bytes further on); size: the payload's bytes; fwdEvt: the host
// sends this event to the client.
// Behind the rows: the ids as request -> event, and the payload. The game numbers them at the first level load, so the
// code takes them from the records (+0xC).
static const BusKindInfo kBusKinds[BK_N] = {
    {"kill", 0x1237D18, 0x18, 1}, // 17 -> 19: killer @0, victim @8, cause @0x10, damage u16 @0x14, kill @0x16
    {"being attacked", 0x1237CF4, 0x14, 0}, // 18 -> 20: for the victim's behaviour manager
    {"melee warning", 0x1237CD0, 0x14, 0}, // 19 -> 21: for the victim's block or dodge
    {"knockout", 0x1237C88, 0x24, 1}, // 21 -> 23
    {"melee hit", 0x1237C64, 0x24, 1}, // 22 -> 24: attacker @0, victim @8, hit point @0x10, damage u16 @0x20
    {"weapon hit", 0x1237C40, 0x3C, 1}, // 23 -> 25: attacker @0, victim @8, weapon @0x18, damage u16 @0x38
    {"multi-hit", 0x1237C1C, 0x28, 1}, // 24 -> 26: gunfire, explosions; n hits @0x24 (at most 16), then 16 bytes each
    {"damage over time", 0x1237DA8, 0x08, 0}, // 13 -> 15: victim @0; never sent, each machine has its own
    // The game's multiplayer script nodes (nodes.h). The client's requests go to the host. The host's events apply
    // there and also go to the client.
    {"BroadcastTrigger", 0x1237E14, 0x14, 1}, // 10 -> 12: the node @0, instigator @8, u32 message kind @0x10 (1)
    {"SyncOnFirstPlayer", 0x1237DF0, 0x20, 1}, // 11 -> 13: the sender's player id @0, the node @0x10, instigator @0x18
    // A player arrived at a SyncOnAllPlayers or NetPlayerCounter node, or left it. The event's handler (VA 0x7E83B0)
    // marks that player in the node's table of participants, and fires the node's outputs when the table's state
    // changes. The payload: that player's 16-byte id @0, the node @0x10, the instigator @0x18, u8 arrived @0x20.
    {"SyncOnAllPlayers / NetPlayerCounter", 0x1237E5C, 0x28, 1}, // 8 -> 10
    // An android's grab (AT 66): each tick of its damage, and its end. The host drops the ticks on the partner's body:
    // on the partner's machine that android's copy holds the real player, and its ticks count. The end is posted there
    // and also sent to the host, whose android then lets go or finishes. The engine takes both events only while the
    // two are in its map of pairs (copies.h).
    {"grab damage", 0x1237BD4, 0x14, 0}, // 26 -> 28: attacker @0, victim @8, damage u16 @0x10, u8 @0x12
    {"grab over", 0x1237BB0, 0x24, 0}, // 27 -> 29: attacker @0, victim @8, freed u8 @0x10, died u8 @0x1C, u32 @0x20
};
static inline bool BusNodeKind(uint8_t k)
{
    return k == BK_NBCAST || k == BK_NSYNC1 || k == BK_NALL;
}
static inline bool BusIdKind(uint8_t k)
{
    return k == BK_NSYNC1 || k == BK_NALL;
} // A player id @0, the node @0x10, the instigator @0x18
// The 16-byte player ids in the nodes' payloads. Each machine's own is all zeros, as in single-player. On the wire the
// sender's own becomes kIdWireSender and the partner's kIdWireReceiver. On each machine the partner has the fixed id
// kIdPartner.
static const uint32_t kIdWireSender[4] = {0x52444E53u, 0, 0, 0x504F4F43u}; // "SNDR" .. "COOP"
static const uint32_t kIdWireReceiver[4] = {0x52564352u, 0, 0, 0x504F4F43u}; // "RCVR" .. "COOP"
static const uint32_t kIdPartner[4] = {0x544E5250u, 0, 0, 0x504F4F43u}; // "PRNT" .. "COOP": the partner here
static const uint32_t kIdLocal[4] = {0, 0, 0, 0};
#define BUS_DATA_MAX (0x28 + 16 * 16)
// The two players' roles on the wire, kRoleSenderPlayer and kRoleReceiverPlayer, are in chars.h.

static volatile int g_busMode = 0; // In force of coop.ini bus_bridge: 0 off, 1 counts only, 2 the bridge (default)
static volatile bool g_ffOn = true;
static volatile float g_ffScale = 0.25f; // coop.ini friendly_fire, friendly_fire_scale
static volatile bool g_busReady = false; // The ids are numbered and the type records as expected
static volatile LONG64 g_busMe = 0; // The local player's level handle (set by the main loop, read on any thread)
static inline uint64_t BusMe()
{
    return (uint64_t)InterlockedCompareExchange64(&g_busMe, 0, 0);
}
static uint16_t g_bkReq[BK_N], g_bkEvt[BK_N]; // The ids of this run
// The events' handlers: __cdecl(ctx, payload), returning the bytes they took
static uintptr_t g_bkEvtFn[BK_N], g_bkEvtCtx[BK_N];
static volatile uint8_t g_reqKindOf[64], g_evtKindOf[64];
static volatile long g_busReqN[64], g_busEvtN[64]; // How many were posted, by id
static volatile long g_busFwd[BK_N], g_busDrop[BK_N], g_busTaken[BK_N], g_busApplied[BK_N], g_busInjected[BK_N],
    g_busBadSize = 0, g_busFaults = 0, g_busLate = 0;
static volatile long g_busSentPkt = 0, g_busRecvPkt = 0, g_busRingFull = 0, g_ffScaled = 0, g_ffDropped = 0,
                     g_busNotMe = 0, g_busNoKind = 0;
static __declspec(thread) int t_busReplay = 0;

static inline uint64_t BusH(const uint8_t* p, int o)
{
    uint64_t h;
    memcpy(&h, p + o, 8);
    return h;
}
static inline void BusSetH(uint8_t* p, int o, uint64_t h)
{
    memcpy(p + o, &h, 8);
}
static inline bool BusIsCopy(uint64_t h)
{
    return h && h != kPartnerHandle && CopyByHandle(h) >= 0;
} // A copy of one of the host's NPCs
static bool BusSizeOk(uint8_t k, const uint8_t* p, uint32_t n)
{
    if (k != BK_MULTI) return n == kBusKinds[k].size;
    if (n < 0x28) return false;
    uint32_t c;
    memcpy(&c, p + 0x24, 4);
    return c <= 16 && n == 0x28 + 16 * c;
}
// BusToWire turns the two players' handles in a payload into roles, BusFromWire turns the roles into the receiver's
// handles. They are at @0 and @8 in a hit (attacker, victim), at @8 in a BroadcastTrigger (the instigator; @0 is the
// node, the same on both machines) and at @0x18 in the other two kinds of nodes (the instigator; a player id is at @0).
static void BusToWire(uint8_t k, uint8_t* p)
{
    if (k == BK_DOT) return;
    const uint64_t me = BusMe();
    const int o0 = BusIdKind(k) ? 0x18 : 0, o1 = BusIdKind(k) ? 0x18 : 8;
    for (int o = o0; o <= o1; o += 8)
    {
        const uint64_t h = BusH(p, o);
        if (me && h == me)
            BusSetH(p, o, kRoleSenderPlayer);
        else if (h == kPartnerHandle || h == kHerDoorHandle)
            BusSetH(p, o, kRoleReceiverPlayer);
    }
    if (BusIdKind(k))
    {
        if (!memcmp(p, kIdLocal, 16))
            memcpy(p, kIdWireSender, 16);
        else if (!memcmp(p, kIdPartner, 16))
            memcpy(p, kIdWireReceiver, 16);
    }
}
static bool BusFromWire(uint8_t k, uint8_t* p) // False: it names this machine's player, and there is none
{
    if (k == BK_DOT) return true;
    const uint64_t me = BusMe();
    const int o0 = BusIdKind(k) ? 0x18 : 0, o1 = BusIdKind(k) ? 0x18 : 8;
    for (int o = o0; o <= o1; o += 8)
    {
        const uint64_t h = BusH(p, o);
        if (h == kRoleSenderPlayer)
            BusSetH(p, o, kPartnerHandle);
        else if (h == kRoleReceiverPlayer)
        {
            if (!me) return false;
            BusSetH(p, o, me);
        }
    }
    if (BusIdKind(k))
    {
        if (!memcmp(p, kIdWireSender, 16))
            memcpy(p, kIdPartner, 16);
        else if (!memcmp(p, kIdWireReceiver, 16))
            memcpy(p, kIdLocal, 16);
    }
    return true;
}

// The source of a node's message is its instigator, and the engine drops a message whose source doesn't resolve:
// send_message (VA 0x930640) looks up the target and then the source in the entity table (VA 0x9236A0), and posts
// nothing if one of them is missing. The partner's body is no entity of the level, and its handle resolves only where a
// handle is turned into a character. So a node event set off by the partner would be lost. The node therefore stands in
// as its own instigator: a node always resolves, and nothing behind the nodes of the co-op scripts asks who the
// instigator was.
static volatile long g_busSelfSrc = 0;
// After BusFromWire: for a node's event or request that is about to be applied or posted here
static void BusNodeSource(uint8_t k, uint8_t* p)
{
    if (!BusNodeKind(k)) return;
    const int oi = BusIdKind(k) ? 0x18 : 8, on = BusIdKind(k) ? 0x10 : 0;
    if (BusH(p, oi) == kPartnerHandle)
    {
        BusSetH(p, oi, BusH(p, on));
        InterlockedIncrement(&g_busSelfSrc);
    }
}

// ---- the rings ----
// g_busOut: from the posters (any thread) and the event flush (the main thread) to the main loop, which sends. g_busIn:
// from the main loop, which receives, to the event flush.
struct BusSlot
{
    volatile long seq;
    uint8_t kind, pad;
    uint16_t len;
    uint32_t ms;
    long lv, world;
    uint8_t data[BUS_DATA_MAX];
}; // lv, world: g_levelVer and WorldVer when it was put in
#define BUS_RING 64
struct BusRing
{
    BusSlot s[BUS_RING];
    volatile long head;
    long tail;
};
static BusRing g_busOut, g_busIn;
static void BusRingInit(BusRing& r)
{
    for (int i = 0; i < BUS_RING; i++) r.s[i].seq = i;
    r.head = 0;
    r.tail = 0;
}
static bool BusRingPut(BusRing& r, uint8_t k, const void* d, uint32_t n) // Multi-producer. False: the ring is full
{
    long pos = r.head;
    for (int tries = 0; tries < 64; tries++)
    {
        BusSlot& s = r.s[pos & (BUS_RING - 1)];
        const long dif = s.seq - pos;
        if (dif == 0)
        {
            if (InterlockedCompareExchange(&r.head, pos + 1, pos) == pos)
            {
                s.kind = k;
                s.len = (uint16_t)n;
                s.ms = NowMs();
                s.lv = g_levelVer;
                s.world = WorldVer();
                memcpy(s.data, d, n);
                MemoryBarrier();
                s.seq = pos + 1;
                return true;
            }
            pos = r.head;
        }
        else if (dif < 0)
            break;
        else
            pos = r.head;
    }
    InterlockedIncrement(&g_busRingFull);
    return false;
}
static BusSlot* BusRingPeek(BusRing& r)
{
    BusSlot& s = r.s[r.tail & (BUS_RING - 1)];
    return s.seq - (r.tail + 1) == 0 ? &s : nullptr;
} // Single consumer
static void BusRingPop(BusRing& r)
{
    BusSlot& s = r.s[r.tail & (BUS_RING - 1)];
    MemoryBarrier();
    s.seq = r.tail + BUS_RING;
    r.tail++;
}

// ---- the first records of each kind, for the log (any thread puts, the main loop prints at most 12 in 5 s) ----
struct BusNoteRec
{
    uint8_t dir, kind, what, pad;
    uint64_t a, v;
    uint32_t dmg;
}; // dir: 0 here, 1 to the partner, 2 from the partner; a, v: attacker and victim, or a node and its instigator
static BusNoteRec g_busNote[32];
static volatile long g_busNoteHead = 0;
static long g_busNoteTail = 0;
static volatile long g_busNoteN[BK_N][4];
// For 8 s after a throw by either player (throw.h sets this) hits are noted beyond the first 3, also those that stay
// here, to see whom an explosion's hits name as the attacker. That decides whether the client sends the hits on its
// copies to the host, on top of the host's own.
static volatile DWORD g_busWatchUntil = 0;
static inline bool BusWatch()
{
    const DWORD u = g_busWatchUntil;
    return u && (int32_t)(u - GetTickCount()) > 0;
}
// what: 0 kept here, 1 sent, 2 dropped, 3 applied or posted (dir: see BusNoteRec)
static void BusNote(uint8_t dir, uint8_t k, uint8_t what, const uint8_t* p)
{
    if (InterlockedIncrement(&g_busNoteN[k][what & 3]) > 3 && !(BusWatch() && !BusNodeKind(k)))
        return; // Only the first 3 of each
    const long h = g_busNoteHead;
    if (h - g_busNoteTail >= 32) return;
    BusNoteRec& r = g_busNote[h & 31];
    r.dir = dir;
    r.kind = k;
    r.what = what;
    if (k == BK_DOT)
    {
        r.a = 0;
        r.v = BusH(p, 0);
    }
    else if (BusIdKind(k))
    {
        r.a = BusH(p, 0x10);
        r.v = BusH(p, 0x18);
    }
    else
    {
        r.a = BusH(p, 0);
        r.v = BusH(p, 8);
    }
    uint16_t d = 0;
    if (k == BK_KILL)
        memcpy(&d, p + 0x14, 2);
    else if (k == BK_MELEE || k == BK_KO)
        memcpy(&d, p + 0x20, 2);
    else if (k == BK_WEAPON)
        memcpy(&d, p + 0x38, 2);
    else if (k == BK_GRABTICK)
        memcpy(&d, p + 0x10, 2);
    r.dmg = d;
    MemoryBarrier();
    g_busNoteHead = h + 1;
}

// ---- the damage's numbers, for the log ----
// Where an event carries its damage: a multi-hit in the u16 at +0xC of each hit, as the shooter worked it out for its
// target (the receiver, VA 0x7CDCF0, adds them up through VA 0x7A0A40, and ApplyDamage scales the sum by the victim's
// difficulty); a weapon hit in the u16 at +0x38; a melee hit and a knockout at +0x20; a kill at +0x14.
struct DmgNote
{
    uint8_t who, kind;
    uint16_t n;
    uint32_t dmg;
    uint16_t hp0, hp1;
    uint64_t att;
};
// who: 0 on the partner's body (sent), 1 on this machine's player, 2 the host's, applied here; hp0, hp1: before, after
static DmgNote g_dmgNote[32];
static volatile long g_dmgNoteHead = 0;
static long g_dmgNoteTail = 0;
static volatile long g_dmgNoteN[3][BK_N]; // Of each kind the first 10 in a level, for each `who`, and what kills
static uint32_t BusDamage(uint8_t k, const uint8_t* p, uint16_t* nOut)
{
    uint32_t d = 0;
    uint16_t n = 1;
    if (k == BK_MULTI)
    {
        uint32_t c = 0;
        memcpy(&c, p + 0x24, 4);
        if (c > 16) c = 16;
        n = (uint16_t)c;
        for (uint32_t i = 0; i < c; i++)
        {
            uint16_t v = 0;
            memcpy(&v, p + 0x28 + 16 * i + 0xC, 2);
            d += v;
        }
    }
    else if (k == BK_WEAPON)
    {
        uint16_t v = 0;
        memcpy(&v, p + 0x38, 2);
        d = v;
    }
    else if (k == BK_MELEE || k == BK_KO)
    {
        uint16_t v = 0;
        memcpy(&v, p + 0x20, 2);
        d = v;
    }
    else if (k == BK_KILL)
    {
        uint16_t v = 0;
        memcpy(&v, p + 0x14, 2);
        d = v;
    }
    else
        n = 0;
    if (nOut) *nOut = n;
    return d;
}
// The main thread (the event poster and the flush)
static void DmgNotePut(uint8_t who, uint8_t k, const uint8_t* p, uint16_t hp0, uint16_t hp1)
{
    if (who > 2 || k >= BK_N) return;
    if (InterlockedIncrement(&g_dmgNoteN[who][k]) > 10 && (!hp0 || hp1)) return; // The hit that kills is always noted
    const long h = g_dmgNoteHead;
    if (h - g_dmgNoteTail >= 32) return;
    DmgNote& r = g_dmgNote[h & 31];
    r.who = who;
    r.kind = k;
    r.dmg = BusDamage(k, p, &r.n);
    r.hp0 = hp0;
    r.hp1 = hp1;
    r.att = BusH(p, 0);
    MemoryBarrier();
    g_dmgNoteHead = h + 1;
}
// ---- the route of a request, where it is posted ----
// 0 dispatched here, 1 sent to the host, 2 dropped, 3 dealt with (a beat of the shared world: WorldReq), 4 dispatched
// here and also sent to the host
static bool NodesHostHere(); // nodes.h, on the client: the host is in this level, so it decides the nodes
static bool NodesPartnerHere(); // nodes.h, on the host: the client is in this level, so it gets the nodes' events
static inline bool NodesPartnerLinked(); // nodes.h: the partner's status came within the last 15 s

// ---- the shared world ----
// What one player does to the world (a generator, a switch, a door's keypad, a terminal, a strike that saves somebody)
// happens in the other's game too. For this the world part of every player action has a BroadcastTrigger of its own in
// the co-op level scripts, called a beat here. world_beats.h lists them by entity id, the low 32 bits of a node's
// handle. Their modes:
// - WB_ONCE: an ordinary BroadcastTrigger, whose event applies on both machines like any node's. A LogicOnce in the
//   script lets the world part through once in each game.
// - WB_PARTNER: for the partner only, because the player's own game did the world part itself. It goes to the other
//   machine and is never applied where it was posted: the host sends its request to the client as an event, and the
//   client's goes to the host, which applies it and doesn't send it back.
// - WB_LOCAL: the own part of the player who set a shared step off (their scene, their camera, a door behind them). It
//   runs only in their game and never crosses. The instigator tells whose it is: if it is a beat, the partner's. But
//   what finishes later (an animation, a line, a loaded zone) names nobody. For that kWorldBehind lists the beats that
//   can be behind it, and the part belongs to whoever ran one of those last here.
// - WB_ECHO (added to a mode): a step that a player can do directly, but that also follows another shared step and then
//   happens in both games by itself. The partner's beat is dropped if this game fired the same node itself, in the few
//   seconds before or while the beat waits a second.
// - WB_ANSWER (added): a question or its answer (where does your lift stand?), sent even if the partner's signal set it
//   off.
// - WB_SAVE (added): it ends in a save. In the partner's game it waits until that player can be put back where they are
//   (saves.h).
// - WB_WAIT: a gate that waits for both players. Its request isn't posted: waits.h takes it, and posts the event once
//   both are there. WB_WAITED says that a gate had opened in the save that was loaded.
// What the other machine should get while it is loading waits here, for two minutes at most.
#include "world/world_beats.h"
#include "menu/saves.h"
// Rules for the beats:
// - A WB_PARTNER beat is never posted where it was set off, even if the bridge is off or no partner is there: the
//   player's own game has done the world part, and a local post would do it a second time. hReqPost drops it before any
//   other check.
// - A beat goes to the other machine only once the level script runs there, and waits here until then. The partner's
//   player exists about 40 s before the script does.
// - All this needs relay_nodes and relay_world on in both machines' coop.ini (session.h).
enum : uint8_t
{
    WB_ONCE = 1,
    WB_PARTNER = 2,
    WB_ANSWER = 4,
    WB_LOCAL = 8,
    WB_ECHO = 16,
    WB_SAVE = 32,
    WB_WAIT = 64,
    WB_WAITED = 128
};
static void WaitReq(uint64_t node); // waits.h, like the next two
static int WaitOpens(uint64_t node, bool fromHost); // 0: it has opened already, 1: it opens here alone, 2: in both
static void WaitsTick();
static volatile long g_wbSent = 0, g_wbHeld = 0, g_wbFlushed = 0, g_wbAged = 0, g_wbDone = 0, g_wbEcho = 0, g_wbOff = 0,
                     g_wbFull = 0, g_wbChained = 0, g_wbUnrouted = 0, g_wbOwn = 0, g_wbOwnNot = 0, g_wbTwice = 0,
                     g_wbFlood = 0, g_wbFrames = 0;
static SaveWait g_sv;
static volatile DWORD g_svOwnMs = 0; // When this game last saved by itself; g_sv: the partner's save, waiting here
static volatile long g_svDone = 0, g_svWaited = 0, g_svDropped = 0, g_svLongest = 0;
static inline bool WbOn()
{
    return g_worldOn && g_nodesOn && g_partnerWorldOn && g_partnerNodesOn;
}
static const WorldBeat* WorldBeatOf(uint64_t node) // The beat of a node's handle, or null
{
    const uint32_t id = (uint32_t)node;
    int lo = 0, hi = kWorldBeatN - 1;
    while (lo <= hi)
    {
        const int m = (lo + hi) >> 1;
        const uint32_t v = kWorldBeats[m].id;
        if (v == id) return &kWorldBeats[m];
        if (v < id)
            lo = m + 1;
        else
            hi = m - 1;
    }
    return nullptr;
}
static inline bool WbThere() // The other machine's level script runs in this level, so a beat can be applied there
{
    return g_partner.running && (g_isHost ? NodesPartnerHere() : NodesHostHere());
}
static BusRing g_wbHold; // Beats held for the other machine: put by any thread, taken by WbFlush (the main loop)
// The client's own WB_ONCE requests, whose events come back from the host. By the whole handle, because a composite
// that is placed twice has the same ids.
static volatile LONG64 g_wbEchoH[16];
static volatile LONG g_wbEchoMs[16];
static volatile long g_wbEchoN = 0;
static void WbEchoNote(uint64_t h)
{
    const long i = InterlockedIncrement(&g_wbEchoN) & 15;
    g_wbEchoMs[i] = (LONG)GetTickCount();
    InterlockedExchange64(&g_wbEchoH[i], (LONG64)h);
}
static bool WbEchoTake(uint64_t h)
{
    const DWORD now = GetTickCount();
    for (int i = 0; i < 16; i++)
        if ((uint64_t)InterlockedCompareExchange64(&g_wbEchoH[i], 0, 0) == h && now - (DWORD)g_wbEchoMs[i] < 10000)
        {
            InterlockedExchange64(&g_wbEchoH[i], 0);
            return true;
        }
    return false;
}
// When each node last ran here and whose step it was, by its whole handle (see above). Any thread. An entry from an
// older level counts as empty and is taken over if there is no room.
struct WbRun
{
    volatile LONG64 h;
    volatile long lv;
    volatile DWORD mine, maybe, theirs, fired, win;
    volatile long winN;
    volatile unsigned frame;
    volatile long row;
}; // mine: surely this player's; maybe: fired here, not known whose; theirs: the partner's; fired: here, whoever's
#define WB_RUNS 4096
#define WB_RUN_PROBE 32
#define WB_BEHIND_MS 180000 // The longest scene, ride or conversation
#define WB_TWICE_MS 4000 // A beat is this game's own step if the same node fired here within this time before it came
#define WB_WAIT_MS 1000 // or while it waits this long
#define WB_FLOOD_N 12 // A node sent more often than this in 2 s is running away
static WbRun g_wbRun[WB_RUNS];
static inline void WbRunClear(WbRun& r)
{
    r.mine = r.maybe = r.theirs = r.fired = r.win = 0;
    r.winN = 0;
    r.frame = 0;
    r.row = 0;
    r.lv = g_levelVer;
}
static WbRun* WbRunOf(uint64_t h, bool add)
{
    if (!h) return nullptr;
    const uint32_t x = ((uint32_t)h ^ ((uint32_t)(h >> 32) * 0x9E3779B1u)) * 0x85EBCA6Bu >> 7;
    for (int pass = 0; pass < 2; pass++)
    {
        for (uint32_t i = 0; i < WB_RUN_PROBE; i++)
        {
            WbRun& r = g_wbRun[(x + i) & (WB_RUNS - 1)];
            uint64_t have = (uint64_t)InterlockedCompareExchange64(&r.h, 0, 0);
            if (!have)
            {
                if (!add) return nullptr;
                have = (uint64_t)InterlockedCompareExchange64(&r.h, (LONG64)h, 0);
                if (!have)
                {
                    WbRunClear(r);
                    return &r;
                }
            }
            if (have == h)
            {
                if (r.lv != g_levelVer) WbRunClear(r);
                return &r;
            }
            if (pass && r.lv != g_levelVer &&
                (uint64_t)InterlockedCompareExchange64(&r.h, (LONG64)h, (LONG64)have) == have)
            {
                WbRunClear(r);
                return &r;
            }
        }
        if (!add) return nullptr;
    }
    return nullptr;
}
// Whether an own part is the partner's, if it follows something that finished, which names nobody. The beats that can
// be behind it tell who did those last here. A WB_ECHO step that was fired here doesn't count, since nobody is named
// for it either; the step that started it is in the list as well.
// - Nobody did, or this player was the last: it isn't. Only the partner did: it is.
// - Both did, the partner after this player: each player gets their own part once, so it is this player's unless it has
//   run here since this player's step. That is so when both act at once, each game hearing of the other's step a moment
//   later, or when one acts while the other's step is still on its way to this part.
static void WbLatest(const WbRun& r, DWORD now, long* mine, long* theirs)
{
    if (r.lv != g_levelVer) return;
    const DWORD m = r.mine, t = r.theirs;
    if (m)
    {
        const long a = MsAge(m, now);
        if (a < *mine) *mine = a;
    }
    if (t)
    {
        const long a = MsAge(t, now);
        if (a < *theirs) *theirs = a;
    }
}
static bool WbBehindTheirs(uint64_t node, DWORD now)
{
    const uint32_t own = (uint32_t)node;
    int lo = 0, hi = kWorldBehindN;
    while (lo < hi)
    {
        const int m = (lo + hi) >> 1;
        if (kWorldBehind[m].own < own)
            lo = m + 1;
        else
            hi = m;
    }
    long mine = WB_BEHIND_MS, theirs = WB_BEHIND_MS;
    for (; lo < kWorldBehindN && kWorldBehind[lo].own == own; lo++)
    {
        const uint32_t beat = kWorldBehind[lo].beat;
        if (kWorldBehind[lo].same)
        {
            const WbRun* r = WbRunOf((node & 0xFFFFFFFF00000000ull) | beat, false);
            if (r) WbLatest(*r, now, &mine, &theirs);
        }
        else
            for (int i = 0; i < WB_RUNS; i++)
                if (*reinterpret_cast<const volatile uint32_t*>(&g_wbRun[i].h) == beat)
                    WbLatest(g_wbRun[i], now, &mine, &theirs);
    }
    if (theirs >= mine) return false; // Nobody's, or this player was the last
    if (mine >= WB_BEHIND_MS) return true;
    const WbRun* r = WbRunOf(node, false);
    const DWORD ran = r && r->lv == g_levelVer ? r->mine : 0;
    return ran && MsAge(ran, now) <= mine;
}
// A step that the script repeats on every frame (`highlight` of a locked door's panel, while a player looks at it)
// counts as one step: it crosses when it begins, and again after a pause. This counts frames and not time, so that
// nothing done by hand is taken for it, however fast.
#define WB_FRAME_ROW 2 // It still crosses for this many frames after the first
static bool WbEveryFrame(WbRun* r) // True: such a step, and it has crossed already
{
    if (!r) return false;
    const unsigned f = g_tickFires, d = f - r->frame;
    r->frame = f;
    if (d > 2)
    {
        r->row = 0;
        return false;
    }
    return (d ? InterlockedIncrement(&r->row) : r->row) > WB_FRAME_ROW;
}
static bool WbFlooding(WbRun* r, DWORD now) // True: this node has been sent too often in the last 2 s
{
    if (!r) return false;
    if (!r->win || MsAge(r->win, now) > 2000)
    {
        r->win = now;
        r->winN = 0;
    }
    return InterlockedIncrement(&r->winN) > WB_FLOOD_N;
}

// Notes for the log, in a bounded multi-producer ring: a slot is claimed, written and then published. A full ring drops
// the note.
struct WbNote
{
    volatile long seq;
    uint64_t h, inst;
    uint8_t what;
};
// what: 0 the partner's beat, applied here; 1 this player's, held; 2 this player's, sent late; 3 an own part of the
// partner's, not run here; 4 the partner's, which this game has done already; 5 a node running away; 6 the partner's
// save, waiting (inst: why); 7 that save, made (inst: after how many ms); 8 that save, not needed
static WbNote g_wbNote[64];
static volatile long g_wbNoteHead = 0;
static long g_wbNoteTail = 0;
static void WbNoteInit()
{
    for (int i = 0; i < 64; i++) g_wbNote[i].seq = i;
    g_wbNoteHead = 0;
    g_wbNoteTail = 0;
}
static void WbNotePut(uint64_t h, uint8_t what, uint64_t inst = 0) // Any thread
{
    long pos = g_wbNoteHead;
    for (int tries = 0; tries < 64; tries++)
    {
        WbNote& s = g_wbNote[pos & 63];
        const long dif = s.seq - pos;
        if (dif == 0)
        {
            if (InterlockedCompareExchange(&g_wbNoteHead, pos + 1, pos) == pos)
            {
                s.h = h;
                s.inst = inst;
                s.what = what;
                MemoryBarrier();
                s.seq = pos + 1;
                return;
            }
            pos = g_wbNoteHead;
        }
        else if (dif < 0)
            return; // Full
        else
            pos = g_wbNoteHead;
    }
}
static bool WbHoldEmpty()
{
    return BusRingPeek(g_wbHold) == nullptr;
} // A beat is sent directly only if nothing is held before it
// Holds a beat for the other machine, in its wire form, until the level script runs there (WbFlush sends it then)
static void WbHold(const uint8_t* b, uint32_t n)
{
    static __declspec(thread) uint8_t w[BUS_DATA_MAX];
    memcpy(w, b, n);
    BusToWire(BK_NBCAST, w);
    if (BusRingPut(g_wbHold, BK_NBCAST, w, n))
    {
        InterlockedIncrement(&g_wbHeld);
        WbNotePut(BusH(b, 0), 1);
    }
    else
        InterlockedIncrement(&g_wbFull);
}
// The route of a beat's request, where it is posted (any thread): 0 posted here, 1 sent to the host, 3 dealt with
static int WorldReq(const WorldBeat* wb, const uint8_t* b, uint32_t n)
{
    if (!WbOn())
    {
        InterlockedIncrement(&g_wbOff);
        return (wb->mode & WB_PARTNER) ? 3 : 0;
    } // Off: the partner-only beats are dropped, the rest stays each game's own
    const uint64_t node = BusH(b, 0), inst = BusH(b, 8);
    if (wb->mode & (WB_WAIT | WB_WAITED))
    {
        WaitReq(node);
        return 3;
    }
    const DWORD now = GetTickCount() | 1;
    // Set off by one of the partner's beats here
    const bool theirs = inst == kPartnerHandle || inst == kHerDoorHandle || WorldBeatOf(inst);
    if (wb->mode & WB_LOCAL)
    {
        // The own part of whoever set the step off. It is this player's too if the partner isn't here to have it,
        // because the story waits for it.
        const bool here = WbThere() && NodesPartnerLinked(), me = inst && inst == BusMe();
        if (!here || me || (!theirs && !WbBehindTheirs(node, now)))
        {
            WbRun* r = WbRunOf(node, true);
            if (r) r->mine = now;
            InterlockedIncrement(&g_wbOwn);
            return 0;
        }
        InterlockedIncrement(&g_wbOwnNot);
        WbNotePut(node, 3, inst);
        return 3;
    }
    // This game saves by itself, so a waiting save of the partner's isn't needed. The checkpoints of a player who
    // watches the partner's death don't count (spectate.h).
    if ((wb->mode & WB_SAVE) && !theirs && !g_dsWatch) g_svOwnMs = now;
    WbRun* r = WbRunOf(node, true);
    if (r)
    {
        r->fired = now;
        if (theirs)
            r->theirs = now;
        else if (inst == BusMe() || !(wb->mode & WB_ECHO))
            r->mine = now;
        else
            r->maybe = now;
    }
    if (theirs && !(wb->mode & WB_ANSWER))
    {
        InterlockedIncrement(&g_wbChained);
        return 3;
    } // Never sent back
    if (WbEveryFrame(r) && (wb->mode & WB_PARTNER))
    {
        InterlockedIncrement(&g_wbFrames);
        return 3;
    }
    if (WbFlooding(r, now))
    {
        if (InterlockedIncrement(&g_wbFlood) <= 20) WbNotePut(node, 5, inst);
        return 3;
    }
    if (g_isHost)
    {
        if (!(wb->mode & WB_PARTNER)) return 0; // Posted here; hEvtPost sends its event, or holds it
        if (WbThere() && WbHoldEmpty())
        { // To the client as an event, but never ahead of what is held; not applied here
            static __declspec(thread) uint8_t w[BUS_DATA_MAX];
            memcpy(w, b, n);
            BusToWire(BK_NBCAST, w);
            if (BusRingPut(g_busOut, BK_NBCAST, w, n))
                InterlockedIncrement(&g_wbSent);
            else
                InterlockedIncrement(&g_wbFull);
        }
        else if (NodesPartnerLinked())
            WbHold(b, n);
        return 3;
    }
    if (WbThere() && WbHoldEmpty())
    {
        if (!(wb->mode & WB_PARTNER)) WbEchoNote(BusH(b, 0));
        InterlockedIncrement(&g_wbSent);
        return 1;
    }
    // The host's script isn't running yet, or other beats wait in front. The world part has already happened here.
    if (NodesPartnerLinked()) WbHold(b, n);
    return 3;
}
// The main loop: sends the held beats once the level script runs on the other machine, at most 16 in a pass. After two
// minutes a beat is dropped.
static void WbFlush()
{
    const bool there = WbThere(), on = WbOn();
    for (int i = 0, sent = 0; i < 64 && sent < 16; i++)
    {
        BusSlot* s = BusRingPeek(g_wbHold);
        if (!s) break;
        if (s->world != WorldVer() || NowMs() - s->ms > 120000 || !on)
        {
            BusRingPop(g_wbHold);
            InterlockedIncrement(on ? &g_wbAged : &g_wbOff);
            continue;
        }
        if (!there) break;
        const uint64_t h = BusH(s->data, 0);
        if (!BusRingPut(g_busOut, s->kind, s->data, s->len)) break;
        const WorldBeat* wb = WorldBeatOf(h);
        if (!g_isHost && wb && !(wb->mode & WB_PARTNER)) WbEchoNote(h);
        WbNotePut(h, 2);
        BusRingPop(g_wbHold);
        InterlockedIncrement(&g_wbFlushed);
        sent++;
    }
}
// nodes.h: keeps the nodes' tables of participants to who is here and alive (the main thread, in the flush)
static void NodesParticipantsTick();
// ---- an android's grab of the client's player ends where that player is ----
static void HerDiesInGrab(uintptr_t joe); // health.h
// The client, any thread: the route of a "grab over" posted here. The end of its own player's grab also goes to the
// host (4).
static int GrabEndRoute(const uint8_t* p)
{
    const uint64_t me = BusMe();
    const int i = CopyByHandle(BusH(p, 0));
    if (!MeleeOn() || !me || BusH(p, 8) != me || i < 0 || i >= COPY_NPCS) return 0;
    const int cls = ChrClass(g_copy[i].chr);
    if (cls != 2 && cls != 7) return 0; // Only an android's: the Alien's ends in a death that both players share
    g_rc[i].grabTold = 1;
    return 4;
}
// The client, on the thread of the controllers' slot 4 (copies.h): a copy's grab of this player ended, or couldn't
// start, without an event on the bus. Tells the host that the player broke free.
static void GrabTellHost(uintptr_t chr)
{
    const uint64_t me = BusMe();
    uint64_t a = 0;
    if (g_isHost || !MeleeOn() || !g_busReady || g_busMode < 2 || !me || !SafeCopy(chr + OFF_CHR_LEVELHANDLE, &a, 8) ||
        !a)
        return;
    uint8_t w[0x24];
    memset(w, 0, sizeof(w));
    BusSetH(w, 0, a);
    BusSetH(w, 8, me);
    // Broke free. The receiver reads only this flag and the one for a death (@0x1C); the rest comes from the grab.
    w[0x10] = 1;
    BusNote(1, BK_GRABEND, 1, w);
    BusToWire(BK_GRABEND, w);
    if (BusRingPut(g_busOut, BK_GRABEND, w, sizeof(w)))
    {
        InterlockedIncrement(&g_busFwd[BK_GRABEND]);
        InterlockedIncrement(&g_grabToldHost);
    }
}
// The host, the main thread: how an android's grab of the partner ended on their machine. If they died in it, the
// partner's body dies in its hands here too. False: this isn't such a grab.
static bool GrabEndTake(const uint8_t* w)
{
    if (!MeleeOn() || BusH(w, 8) != kPartnerHandle) return false;
    const uintptr_t joe = FindCharByHandle(BusH(w, 0));
    const int cls = joe ? ChrClass(joe) : -1;
    if (cls != 2 && cls != 7) return false;
    if (w[0x1C])
    {
        HerDiesInGrab(joe);
        InterlockedIncrement(&g_grabDied);
    }
    else
        InterlockedIncrement(&g_grabFreed);
    return true;
}
static int BusRouteClient(uint8_t k, const uint8_t* p)
{
    // Only a copy that holds this machine's player posts one (Rc15 in copies.h), and it counts here
    if (k == BK_GRABTICK) return 0;
    if (k == BK_GRABEND) return GrabEndRoute(p);
    // A node's request is for the host to apply. Without a host in this level it is this machine's own, dispatched
    // here.
    if (BusNodeKind(k)) return g_nodesOn && NodesHostHere() ? 1 : 0;
    if (k == BK_DOT)
    {
        const uint64_t v = BusH(p, 0);
        return (v == kPartnerHandle || BusIsCopy(v)) ? 2 : 0;
    }
    const uint64_t me = BusMe(), a = BusH(p, 0), v = BusH(p, 8);
    if (me && a == me)
    {
        if (v != kPartnerHandle && !BusIsCopy(v))
            return 0; // Its own hazards, script and props, or a character that the host doesn't have
        if (k == BK_KILL)
        {
            uint32_t cause;
            memcpy(&cause, p + 0x10, 4);
            if (cause == 0x1B || cause == 0x1E || cause == 0x1F) return 2;
        } // A copy's death action that names this player as the killer: the host's NPC posts that one
        return 1; // Its hit on one of the host's characters: the host applies it
    }
    if (a == kPartnerHandle || BusIsCopy(a))
    { // The hits of the host's NPCs and of the partner are dealt on the host
        if (k == BK_MELEE && v == kPartnerHandle) HerStruck(a); // A copy strikes the partner's body, which flinches
        return 2;
    }
    if (v == kPartnerHandle || BusIsCopy(v)) return 2; // The host also decides what else hurts its NPCs and its player
    return 0;
}
static int BusRouteHost(uint8_t k, const uint8_t* p)
{
    // A grab's damage to the partner's body counts on the partner's machine
    if (k == BK_GRABTICK) return BusH(p, 8) == kPartnerHandle ? 2 : 0;
    if (k == BK_GRABEND) return 0;
    if (BusNodeKind(k))
        return 0; // The host's own node requests are dispatched here; their events then also go to the client
    if (k == BK_DOT) return BusH(p, 0) == kPartnerHandle ? 2 : 0;
    const uint64_t a = BusH(p, 0), v = BusH(p, 8);
    if (a == kPartnerHandle) return 2; // The partner's hits are decided on their machine
    if (v == kPartnerHandle && a != BusMe() && !FindCharByHandle(a)) return 2; // The partner's own hazards are theirs
    return 0;
}

// ---- the hooks ----
typedef int(__cdecl* tBusPost)(uint32_t id, const void* p, uint32_t n);
static tBusPost oReqPost = nullptr, oEvtPost = nullptr;
static int __cdecl hReqPost(uint32_t id, const void* p, uint32_t n) // Any thread: only reads, and fills a ring slot
{
    const uint16_t rid = (uint16_t)id;
    const uint8_t k = rid < 64 ? g_reqKindOf[rid] : 0xFF; // Read once: at a level load the main loop rewrites it
    // partner: a partner-only beat, which is never posted here; own: an own part that names no instigator
    bool partner = false, own = false;
    if (p && n == 0x14)
    {
        __try
        {
            const uint8_t* b = static_cast<const uint8_t*>(p);
            const WorldBeat* wb = WorldBeatOf(BusH(b, 0));
            const bool fire = wb && *reinterpret_cast<const uint32_t*>(b + 0x10) == 1;
            partner = fire && (wb->mode & WB_PARTNER);
            own = fire && (wb->mode & WB_LOCAL) && !BusH(b, 8);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            partner = own = false;
        }
        if (partner && !(g_busMode >= 2 && g_busReady && !t_busReplay && k == BK_NBCAST))
        {
            InterlockedIncrement(&g_wbUnrouted);
            return 0;
        }
    }
    if (rid < 64)
    {
        InterlockedIncrement(&g_busReqN[rid]);
        if (g_busMode >= 2 && g_busReady && p && !t_busReplay)
        {
            if (k < BK_N)
            {
                int act = 0;
                __try
                {
                    const uint8_t* b = static_cast<const uint8_t*>(p);
                    const WorldBeat* wb = k == BK_NBCAST && BusSizeOk(k, b, n) ? WorldBeatOf(BusH(b, 0)) : nullptr;
                    if (!BusSizeOk(k, b, n))
                        InterlockedIncrement(&g_busBadSize);
                    else if (wb)
                        act = WorldReq(wb, b, n); // 3: sent as an event, held or dropped
                    else if (BusNodeKind(k))
                        act = g_isHost ? 0 : BusRouteClient(k, b); // A node's request goes over even without copies
                    else if (g_isHost ? g_capOn : g_copiesOn)
                        act = g_isHost ? BusRouteHost(k, b) : BusRouteClient(k, b);
                    if (act == 1 || act == 4)
                    { // 4: sent, and also dispatched here
                        static __declspec(thread) uint8_t w[BUS_DATA_MAX];
                        memcpy(w, b, n);
                        BusNote(1, k, 1, b);
                        BusToWire(k, w);
                        if (BusRingPut(g_busOut, k, w, n))
                            InterlockedIncrement(&g_busFwd[k]);
                        else if (wb)
                        {
                            act = 3;
                            InterlockedIncrement(&g_wbFull);
                        } // The world part of a beat has already happened here
                        else
                            act = 0; // No room: it stays here
                    }
                    else if (act == 2)
                    {
                        InterlockedIncrement(&g_busDrop[k]);
                        BusNote(0, k, 2, b);
                    }
                    else if (!act && BusWatch() && !BusNodeKind(k) && k != BK_DOT && BusSizeOk(k, b, n))
                        BusNote(0, k, 0, b); // A hit that stays here, noted after a throw
                }
                __except (EXCEPTION_EXECUTE_HANDLER)
                {
                    act = 0;
                    InterlockedIncrement(&g_busFaults);
                }
                if (act && act != 4) return 0; // The posters ignore the result
            }
        }
    }
    if (partner)
    {
        InterlockedIncrement(&g_wbUnrouted);
        return 0;
    } // The bridge went off since the check above, or there was a fault: still never posted here
    if (own && !t_busReplay)
    {
        // An own part that names no instigator: the engine drops a message without a source, so this player is put in.
        // This is needed with the bridge off, too.
        static __declspec(thread) uint8_t w[0x14];
        bool named = false;
        __try
        {
            if (BusMe())
            {
                memcpy(w, p, 0x14);
                BusSetH(w, 8, BusMe());
                named = true;
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            named = false;
        }
        if (named) return oReqPost(id, w, n);
    }
    return oReqPost(id, p, n);
}
static int __cdecl hEvtPost(uint32_t id, const void* p, uint32_t n) // The main thread
{
    const uint16_t eid = (uint16_t)id;
    if (eid < 64)
    {
        InterlockedIncrement(&g_busEvtN[eid]);
        // Read once: the main loop writes the table anew when a level loads
        const uint8_t k = g_evtKindOf[eid];
        if (g_busReady && p && k < BK_N && BusNodeKind(k))
        { // A node's event: applied here, and the host's also goes to the client
            int gate = -1; // A gate that waits for both players opens: in this game alone, or in both
            __try
            {
                const uint8_t* b = static_cast<const uint8_t*>(p);
                const WorldBeat* wb = k == BK_NBCAST && BusSizeOk(k, b, n) ? WorldBeatOf(BusH(b, 0)) : nullptr;
                if (wb && (wb->mode & WB_WAIT)) gate = WaitOpens(BusH(b, 0), false);
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                InterlockedIncrement(&g_busFaults);
            }
            if (!gate) return 0;
            if (g_isHost && g_busMode >= 2 && g_nodesOn && gate != 1)
            {
                __try
                {
                    const uint8_t* b = static_cast<const uint8_t*>(p);
                    const WorldBeat* wb = k == BK_NBCAST && BusSizeOk(k, b, n) ? WorldBeatOf(BusH(b, 0)) : nullptr;
                    if (wb && (wb->mode & (WB_PARTNER | WB_LOCAL)))
                    {
                    } // The client's own partner-only request isn't sent back to it, and an own part never crosses
                    else if (wb && !WbOn())
                    {
                    } // The shared world is off on one of the two machines
                    else if (wb ? WbThere() && WbHoldEmpty() : NodesPartnerHere())
                    { // A beat goes only once the client's script runs, and behind what is held
                        if (BusSizeOk(k, b, n))
                        {
                            static uint8_t w[BUS_DATA_MAX];
                            memcpy(w, b, n);
                            BusNote(1, k, 1, b);
                            BusToWire(k, w);
                            if (BusRingPut(g_busOut, k, w, n)) InterlockedIncrement(&g_busFwd[k]);
                        }
                    }
                    else if (wb && NodesPartnerLinked())
                        WbHold(b, n); // The client is loading: it gets the beat once its script runs
                }
                __except (EXCEPTION_EXECUTE_HANDLER)
                {
                    InterlockedIncrement(&g_busFaults);
                }
            }
            return oEvtPost(id, p, n);
        }
        if (g_isHost && g_busMode >= 2 && g_busReady && g_capOn && p)
        {
            if (k < BK_N && kBusKinds[k].fwdEvt)
            {
                bool took = false;
                __try
                {
                    const uint8_t* b = static_cast<const uint8_t*>(p);
                    if (BusSizeOk(k, b, n) && BusH(b, 8) == kPartnerHandle && BusH(b, 0) != kPartnerHandle)
                    { // Damage to the partner's body is damage to the client's player
                        static uint8_t w[BUS_DATA_MAX];
                        memcpy(w, b, n);
                        BusNote(1, k, 1, b);
                        BusToWire(k, w);
                        if (BusRingPut(g_busOut, k, w, n))
                        {
                            took = true;
                            InterlockedIncrement(&g_busTaken[k]);
                            if (k == BK_MELEE) HerStruck(BusH(b, 0));
                        } // The body flinches at a melee hit
                    }
                }
                __except (EXCEPTION_EXECUTE_HANDLER)
                {
                    took = false;
                    InterlockedIncrement(&g_busFaults);
                }
                if (took)
                {
                    __try
                    {
                        DmgNotePut(0, k, static_cast<const uint8_t*>(p), 0, 0);
                    }
                    __except (EXCEPTION_EXECUTE_HANDLER)
                    {
                    }
                    return 0;
                } // Not applied here: the body's health and its death are the partner's
            }
        }
        if (g_busReady && p && k < BK_N && kBusKinds[k].fwdEvt)
        { // The damage to this machine's player, for the log
            uint64_t v = 0;
            __try
            {
                if (BusSizeOk(k, static_cast<const uint8_t*>(p), n)) v = BusH(static_cast<const uint8_t*>(p), 8);
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                v = 0;
            }
            const uint64_t me = BusMe();
            const uintptr_t pl = g_localChr;
            if (me && v == me && pl)
            {
                const uint16_t h0 = ChrHealth(pl);
                const int r = oEvtPost(id, p, n);
                __try
                {
                    DmgNotePut(1, k, static_cast<const uint8_t*>(p), h0, ChrHealth(pl));
                }
                __except (EXCEPTION_EXECUTE_HANDLER)
                {
                }
                return r;
            }
        }
    }
    return oEvtPost(id, p, n);
}
typedef int(__cdecl* tBusReplaying)();
static tBusReplaying oBusReplaying = nullptr;
static int __cdecl hBusReplaying()
{
    if (t_busReplay) return 1;
    return oBusReplaying();
} // As the game's own client does: no requests while the server's events are applied
// What came from the partner, on the main thread in the frame's event flush: the client applies the host's events, the
// host posts the client's requests (its dispatch takes them in the next frame).
typedef void(__fastcall* tEvtFlush)(void* bus, void* edx);
static tEvtFlush oEvtFlush = nullptr;
// One record from the partner, already in this machine's handles: the host posts it, the client applies it (wb: its
// beat)
static void BusApplyIn(uintptr_t bus, uint8_t k, uint8_t* w, uint32_t len, const WorldBeat* wb)
{
    if (g_isHost && ((BusNodeKind(k) && !g_nodesOn) || !g_bkReq[k]))
    {
        InterlockedIncrement(&g_busNoKind);
        return;
    } // A kind that this host doesn't route or that has no id
    if (k == BK_GRABTICK || (k == BK_GRABEND && !(g_isHost && GrabEndTake(w))))
    {
        InterlockedIncrement(&g_busNoKind);
        return;
    } // Of a grab only its end comes over, and only to the host
    if (wb && (wb->mode & WB_WAIT))
    { // A gate opens in both games, on the host's word: what follows is each player's own, so nothing is held back
        if (g_isHost || !WaitOpens(BusH(w, 0), true)) return;
        BusSetH(w, 8, BusMe());
    }
    else if (wb)
    {
        if (!g_isHost && !(wb->mode & WB_PARTNER) && WbEchoTake(BusH(w, 0)))
        {
            InterlockedIncrement(&g_wbEcho);
            return;
        } // This player's own beat, back from the host: it was done here at the time
        // The node becomes its own instigator, so that WorldReq takes what it sets off here for the partner's
        BusSetH(w, 8, BusH(w, 0));
        WbRun* r = WbRunOf(BusH(w, 0), true);
        if (r) r->theirs = GetTickCount() | 1;
        InterlockedIncrement(&g_wbDone);
        WbNotePut(BusH(w, 0), 0);
    }
    if (g_isHost)
    { // Through the original poster, so that the routing above doesn't see the client's request
        oReqPost(g_bkReq[k], w, len);
        InterlockedIncrement(&g_busInjected[k]);
        BusNote(2, k, 3, w);
        return;
    }
    // The host's damage to this machine's player, or an event of the host's nodes, through the game's own handler.
    // bus+0x2C is the flag that VA 0xA2A4C0 reads.
    const uintptr_t fn = g_bkEvtFn[k], ctx = g_bkEvtCtx[k];
    if (!fn) return;
    const bool node = BusNodeKind(k);
    if (node && !g_nodesOn) return;
    if (!node && BusH(w, 8) != BusMe())
    {
        InterlockedIncrement(&g_busNotMe);
        return;
    }
    const uintptr_t pl = g_localChr;
    const uint16_t h0 = pl ? ChrHealth(pl) : 0; // For the log
    t_busReplay = 1;
    *reinterpret_cast<uint8_t*>(bus + 0x2C) = 1;
    reinterpret_cast<uint32_t(__cdecl*)(uintptr_t, const void*)>(fn)(ctx, w);
    *reinterpret_cast<uint8_t*>(bus + 0x2C) = 0;
    t_busReplay = 0;
    if (!node) DmgNotePut(2, k, w, h0, pl ? ChrHealth(pl) : 0);
    InterlockedIncrement(reinterpret_cast<volatile long*>(bus + 0x24));
    InterlockedIncrement(&g_busApplied[k]);
    BusNote(2, k, 3, w);
}
// The partner's beats of WB_ECHO steps wait a second. If this game's own script fires the node by then, or did so a
// moment before, both games have done the step by themselves. Only the main thread.
struct WbPend
{
    bool used;
    DWORD came;
    long lv;
    uint8_t w[0x14];
};
static WbPend g_wbPend[32];
static bool WbDoneHere(uint64_t node, DWORD came)
{
    const WbRun* r = WbRunOf(node, false);
    const DWORD f = r && r->lv == g_levelVer ? r->fired : 0;
    return f && MsAge(f, came) < WB_TWICE_MS;
}
static bool WbWait(const uint8_t* w) // False: no room, so it is applied at once
{
    for (WbPend& q : g_wbPend)
        if (!q.used)
        {
            q.came = GetTickCount() | 1;
            q.lv = WorldVer();
            memcpy(q.w, w, 0x14);
            q.used = true;
            return true;
        }
    return false;
}
static void WbWaited(uintptr_t bus)
{
    const DWORD now = GetTickCount() | 1;
    for (;;)
    {
        WbPend* o = nullptr;
        for (WbPend& q : g_wbPend)
            if (q.used && (!o || MsAge(q.came, o->came) > 0)) o = &q; // In the order they came
        if (!o) return;
        const uint64_t node = BusH(o->w, 0);
        const WorldBeat* wb = WorldBeatOf(node);
        if (o->lv != WorldVer() || !wb || !WbOn())
        {
            o->used = false;
            continue;
        }
        if (WbDoneHere(node, o->came))
        {
            o->used = false;
            InterlockedIncrement(&g_wbTwice);
            WbNotePut(node, 4);
            continue;
        }
        if (MsAge(o->came, now) < WB_WAIT_MS) return;
        uint8_t w[0x14];
        memcpy(w, o->w, 0x14);
        o->used = false;
        BusApplyIn(bus, BK_NBCAST, w, 0x14, wb);
    }
}
static void SaveStep(uintptr_t bus) // The partner's save, once this player is free for it (saves.h)
{
    if (!g_sv.on) return;
    const DWORD now = GetTickCount() | 1;
    const uint64_t node = BusH(g_sv.w, 0);
    const WorldBeat* wb = WorldBeatOf(node);
    if (g_sv.lv != WorldVer() || !wb || !WbOn() || (g_svOwnMs && MsAge(g_sv.came, g_svOwnMs) >= 0) ||
        ((wb->mode & WB_ECHO) && WbDoneHere(node, g_sv.came)))
    { // Another level, a load since then, or this game has saved after it
        g_sv.on = false;
        InterlockedIncrement(&g_svDropped);
        if (g_sv.told) WbNotePut(node, 8);
        return;
    }
    if (!g_sv.Step(now, SaveBusy()))
    {
        if (!g_sv.told && g_sv.why && MsAge(g_sv.since, now) > 1500)
        {
            g_sv.told = true;
            InterlockedIncrement(&g_svWaited);
            WbNotePut(node, 6, (uint64_t)g_sv.why);
        }
        return;
    }
    const long ms = MsAge(g_sv.since, now);
    if (ms > g_svLongest) g_svLongest = ms;
    uint8_t w[0x14];
    memcpy(w, g_sv.w, 0x14);
    g_sv.on = false;
    g_svGoMs = now;
    InterlockedIncrement(&g_svDone);
    if (g_sv.told) WbNotePut(node, 7, (uint64_t)ms);
    BusApplyIn(bus, BK_NBCAST, w, 0x14, wb);
}
static void BusDrainIn(uintptr_t bus)
{
    WbWaited(bus);
    SaveStep(bus);
    for (int n = 0; n < 16; n++)
    {
        BusSlot* s = BusRingPeek(g_busIn);
        if (!s) break;
        const uint8_t k = s->kind;
        const uint32_t len = s->len;
        static uint8_t w[BUS_DATA_MAX];
        memcpy(w, s->data, len);
        const bool stale = s->world != WorldVer();
        BusRingPop(g_busIn);
        if (k >= BK_N || len > BUS_DATA_MAX || !BusSizeOk(k, w, len))
        {
            InterlockedIncrement(&g_busBadSize);
            continue;
        }
        if (stale)
        {
            InterlockedIncrement(&g_busLate);
            continue;
        } // From before this load
        if (!BusFromWire(k, w))
        {
            InterlockedIncrement(&g_busNotMe);
            continue;
        }
        BusNodeSource(k, w);
        const WorldBeat* wb = k == BK_NBCAST ? WorldBeatOf(BusH(w, 0)) : nullptr;
        if (wb && (!WbOn() || (wb->mode & (WB_LOCAL | WB_WAITED)))) continue;
        if (wb && (wb->mode & WB_SAVE))
        { // A save waits for its moment. This client's own, back from the host, has already been made.
            if (!g_isHost && !(wb->mode & WB_PARTNER) && WbEchoTake(BusH(w, 0)))
                InterlockedIncrement(&g_wbEcho);
            else
                g_sv.Come(w, GetTickCount() | 1, WorldVer());
            continue;
        }
        if (wb && (wb->mode & WB_ECHO))
        {
            if (WbDoneHere(BusH(w, 0), GetTickCount() | 1))
            {
                InterlockedIncrement(&g_wbTwice);
                WbNotePut(BusH(w, 0), 4);
                continue;
            }
            if (WbWait(w)) continue;
        }
        BusApplyIn(bus, k, w, len, wb);
    }
}
// The main thread, in START_NEXT_FRAME. The lock of the request poster is free here, so requests can be posted.
static void __fastcall hEvtFlush(void* bus, void* edx)
{
    if (g_busMode >= 2 && g_busReady)
    {
        __try
        {
            BusDrainIn(reinterpret_cast<uintptr_t>(bus));
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            t_busReplay = 0;
            __try
            {
                *reinterpret_cast<uint8_t*>(reinterpret_cast<uintptr_t>(bus) + 0x2C) = 0;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
            }
            InterlockedIncrement(&g_busFaults);
        }
        NodesParticipantsTick(); // These have their own exception guards
        WaitsTick();
    }
    oEvtFlush(bus, edx);
}
// Friendly fire: a hit by the partner's body on this machine's player is scaled, or dropped with friendly_fire = 0.
typedef void(__fastcall* tApplyDmg)(void* hc, void* edx, uint32_t amount, void* attacker, uint32_t p4, uint32_t p5,
    uint32_t p6, uint32_t p7, uint32_t p8, uint32_t p9, uint32_t p10);
static tApplyDmg oApplyDmg = nullptr;
static void __fastcall hApplyDmg(void* hc, void* edx, uint32_t amount, void* attacker, uint32_t p4, uint32_t p5,
    uint32_t p6, uint32_t p7, uint32_t p8, uint32_t p9, uint32_t p10)
{
    if (attacker && g_busMode >= 2)
    {
        const uintptr_t me = g_localChr, her = g_copy[COPY_PARTNER].chr;
        if (me && her && reinterpret_cast<uintptr_t>(attacker) == her && reinterpret_cast<uintptr_t>(hc) == me + 0x320)
        {
            if (!g_ffOn)
            {
                InterlockedIncrement(&g_ffDropped);
                return;
            }
            uint32_t a = (uint32_t)((float)amount * g_ffScale + 0.5f);
            if (!a) a = 1;
            amount = a;
            InterlockedIncrement(&g_ffScaled);
        }
    }
    oApplyDmg(hc, edx, amount, attacker, p4, p5, p6, p7, p8, p9, p10);
}

// ---- a gun's hit on the partner's body whose handle didn't resolve ----
// A gun's fire routine (VA 0x7C92E0) works out the damage of each hit of a shot, called its price here. It turns the
// victim's handle in the hit record (at the weapon component's +0xB4, 0x60 bytes each) into a character through the
// entity table (VA 0x9236A0, then VA 0x8B4760), and VA 0x779E20 takes the price for that character from the ammo's row
// at the hit's range band, *(*(*0x16F182C + 0x20C) + ammo * 4) + 0x4C + band * 0x30: +8 a player (told by the
// character's +0x31C, its +0x48), +0xA a person, +0xC the Alien, +0xE and +0x10 the androids, +0x12 a facehugger. If
// the handle names no character, the routine takes +0x14, the price of an object, which is only a few points. The
// partner's body is no entity of the level, so that can happen to it.
// This patch sits in the branch for such a handle (VA 0x7C97B0: movsx eax,[esi+6]; cmp eax,-1). It gives the partner's
// body the price of a player, or of a person if a player fired (friendly fire). The routine then goes on at VA 0x7C97F5
// as for any priced hit, with the scaling for a player who shoots and the weapon's multiplier.
// In the branch esi = the record + 0x18, ebx = the record + 0x1C (its ammo, u16) and edi = the weapon component
// (+0x1528: the shooter). The price goes to the record's +0x4E ([esi+0x36]). `zone` is the number of the range band.
#define RVA_GUN_NOCHR 0x3C97B0 // VA 0x7C97B0: the branch for a handle that names no character
#define RVA_GUN_RESUME 0x3C97F5 // VA 0x7C97F5: where the routine goes on
#define RVA_AMMO_MGR 0x12F182C // VA 0x16F182C: the weapons' manager (+0x20C: the ammo rows)
static uintptr_t g_gunTramp = 0, g_gunResume = 0;
static volatile long g_gunHer = 0, g_gunHerFF = 0, g_gunHerOdd = 0;
struct GunRow
{
    volatile long ready;
    uint16_t ammo;
    int8_t zone;
    uint8_t ff;
    uint16_t pl, person, obj;
};
static GunRow g_gunRow[16];
static volatile long g_gunRowClaim = 0;
static long g_gunRowSaid = 0; // The first 16 rows used for the partner's body, for the log
// Called in the guns' fire routine (any thread): only reads, no I/O. -1: leave it to the routine
static int __cdecl GunHerPrice(const uint8_t* r, const uint16_t* ammo, uintptr_t wc)
{
    __try
    {
        uint64_t h;
        memcpy(&h, r + 0x18, 8);
        if (h != kPartnerHandle) return -1;
        const int zone = (int8_t)r[6];
        const uintptr_t mgr = *reinterpret_cast<const uintptr_t*>(g_base + RVA_AMMO_MGR),
                        arr = mgr ? *reinterpret_cast<const uintptr_t*>(mgr + 0x20C) : 0;
        const uintptr_t row = arr ? *reinterpret_cast<const uintptr_t*>(arr + (uintptr_t)*ammo * 4) : 0;
        if (zone < 0 || !row)
        {
            InterlockedIncrement(&g_gunHerOdd);
            return -1;
        } // The routine does it its own way then
        const uint8_t* s = reinterpret_cast<const uint8_t*>(row + 0x4C + zone * 0x30);
        const uintptr_t shooter = *reinterpret_cast<const uintptr_t*>(wc + 0x1528);
        const uintptr_t pc = shooter ? *reinterpret_cast<const uintptr_t*>(shooter + 0x31C) : 0;
        const bool ff = pc && *reinterpret_cast<const uint8_t*>(pc + 0x48);
        uint16_t pl, person, obj;
        memcpy(&pl, s + 8, 2);
        memcpy(&person, s + 0xA, 2);
        memcpy(&obj, s + 0x14, 2);
        bool seen = false;
        const long n = g_gunRowClaim < 16 ? g_gunRowClaim : 16;
        for (long i = 0; i < n && !seen; i++)
            seen = g_gunRow[i].ready && g_gunRow[i].ammo == *ammo && g_gunRow[i].zone == zone &&
                   g_gunRow[i].ff == (uint8_t)ff;
        if (!seen)
        {
            const long i = InterlockedIncrement(&g_gunRowClaim) - 1;
            if (i < 16)
            {
                GunRow& g = g_gunRow[i];
                g.ammo = *ammo;
                g.zone = (int8_t)zone;
                g.ff = ff ? 1 : 0;
                g.pl = pl;
                g.person = person;
                g.obj = obj;
                MemoryBarrier();
                g.ready = 1;
            }
        }
        InterlockedIncrement(ff ? &g_gunHerFF : &g_gunHer);
        return ff ? person : pl;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_gunHerOdd);
        return -1;
    }
}
static __declspec(naked) void hGunNoChr() // At VA 0x7C97B0, in place of its first two instructions
{
    __asm {
        push eax
        push ecx
        push edx
        push edi // the weapon component
        push ebx // the record + 0x1C: its ammo
        push esi // the record + 0x18
        call GunHerPrice
        add esp, 12
        test eax, eax
        js gun_own
        mov word ptr [esi + 0x36], ax
        pop edx
        pop ecx
        pop eax
        jmp dword ptr [g_gunResume]
    gun_own:
        pop edx
        pop ecx
        pop eax
        jmp dword ptr [g_gunTramp]
    }
}
static bool InstallGunHerHook(GameBase base)
{
    static const unsigned char b0[] = {
        0x0F, 0xBE, 0x46, 0x06, 0x83, 0xF8, 0xFF, 0x74}; // movsx eax,byte [esi+6]; cmp eax,-1; je
    static const unsigned char b9[] = {0x0F, 0xB7, 0x0B, 0x8B,
        0x15}; // movzx ecx,word [ebx]; mov edx,[the manager] (its operand relocated: not compared)
    static const unsigned char b12[] = {
        0x8B, 0x92, 0x0C, 0x02, 0x00, 0x00, 0x8B, 0x0C}; // mov edx,[edx+0x20C]; mov ecx,[edx+ecx*4]
    static const unsigned char b20[] = {0x66, 0x8B, 0x54, 0xC1, 0x60, 0x8D, 0x44,
        0xC1}; // mov dx,[ecx+eax*8+0x60] (the row's +0x14); lea eax,[ecx+eax*8+0x4C]
    static const unsigned char b29[] = {
        0x66, 0x89, 0x56, 0x36, 0xEB, 0x16}; // mov [esi+0x36],dx; jmp +0x16 (the resume)
    static const unsigned char bR[] = {
        0x8B, 0x97, 0x28, 0x15, 0x00, 0x00, 0x8B, 0x42}; // the resume: mov edx,[edi+0x1528]; mov eax,[edx+0x64]
    const uintptr_t t = base + RVA_GUN_NOCHR;
    if (!BytesAt(t, b0, 8) || !BytesAt(t + 9, b9, 5) || !BytesAt(t + 0x12, b12, 8) || !BytesAt(t + 0x20, b20, 8) ||
        !BytesAt(t + 0x29, b29, 6) || !BytesAt(base + RVA_GUN_RESUME, bR, 8))
        return false;
    uintptr_t op = 0;
    if (!SafeRead(t + 0xE, &op) || op != base + RVA_AMMO_MGR)
        return false; // The operand is the manager's address, as relocated in this launch
    g_gunResume = base + RVA_GUN_RESUME;
    return MH_CreateHook(reinterpret_cast<LPVOID>(t), reinterpret_cast<LPVOID>(&hGunNoChr),
               reinterpret_cast<LPVOID*>(&g_gunTramp)) == MH_OK &&
           MH_EnableHook(reinterpret_cast<LPVOID>(t)) == MH_OK;
}

// ---- a gun's hit on the partner's body ----
// Usually the handle of the partner's body does resolve in the guns' lookup (partner.h). The hit's point is then on one
// of the body's bones, and its range band is the real one: VA 0x78A7E0 picks the first band whose distance (the band's
// +0) covers that from the gun to the point. The price comes from VA 0x779E20 __thiscall(the band, Character*) ret 4,
// as for any character. The body isn't a player to that function, so it would get a person's price. The hook makes it a
// player's if an NPC's gun fired, and leaves the person's for a player's gun (friendly fire) and for VA 0x7A1230 (this
// player's own attack).
// A second hook, on the fire routine (VA 0x7C92E0 __fastcall(the weapon component), plain ret), keeps which gun fires
// on this thread. The bands used for both players are logged ([dmg]).
#define RVA_DMG_FOR 0x379E20 // VA 0x779E20: the price for a character
#define RVA_GUN_FIRE 0x3C92E0 // VA 0x7C92E0: a gun's fire routine
static __declspec(thread) uintptr_t t_gunWc = 0;
typedef void(__fastcall* tGunFire)(void* wc, void* edx);
static tGunFire oGunFire = nullptr;
static void __fastcall hGunFire(void* wc, void* edx) // Any thread
{
    const uintptr_t was = t_gunWc;
    t_gunWc = reinterpret_cast<uintptr_t>(wc);
    oGunFire(wc, edx);
    t_gunWc = was;
}
typedef uint32_t(__fastcall* tDmgFor)(void* band, void* edx, uintptr_t chr);
static tDmgFor oDmgFor = nullptr;
struct DmgBand
{
    volatile long ready;
    uintptr_t band;
    uint8_t who, ff;
    uint16_t price, pl, person;
    float upTo;
}; // who: 0 the partner's body, 1 this player; ff: friendly fire; upTo: the band's distance, m
static DmgBand g_dmgBand[24];
static volatile long g_dmgBandClaim = 0;
static long g_dmgBandSaid = 0;
static volatile long g_dmgHer = 0, g_dmgHerFF = 0;
static uint32_t __fastcall hDmgFor(void* band, void* edx, uintptr_t chr) // On the guns' threads: only reads, no I/O
{
    const uint32_t own = oDmgFor(band, edx, chr);
    const uintptr_t her = g_partnerChr, me = g_localChr;
    if (!band || !chr || (chr != her && chr != me)) return own;
    uint32_t price = own;
    __try
    {
        const uint8_t* s = static_cast<const uint8_t*>(band);
        uint16_t pl, person;
        float upTo;
        memcpy(&pl, s + 8, 2);
        memcpy(&person, s + 0xA, 2);
        memcpy(&upTo, s, 4);
        bool ff = false;
        const uint8_t who = chr == her ? 0 : 1;
        if (who == 0)
        {
            if (t_gunWc)
            {
                const uintptr_t sh = *reinterpret_cast<const uintptr_t*>(t_gunWc + 0x1528),
                                pc = sh ? *reinterpret_cast<const uintptr_t*>(sh + 0x31C) : 0;
                ff = pc && *reinterpret_cast<const uint8_t*>(pc + 0x48);
            }
            else
                ff = true; // VA 0x7A1230: this player's own attack
            price = ff ? person : pl;
            InterlockedIncrement(ff ? &g_dmgHerFF : &g_dmgHer);
        }
        bool seen = false;
        const long n = g_dmgBandClaim < 24 ? g_dmgBandClaim : 24;
        for (long i = 0; i < n && !seen; i++)
            seen = g_dmgBand[i].ready && g_dmgBand[i].band == reinterpret_cast<uintptr_t>(band) &&
                   g_dmgBand[i].who == who && g_dmgBand[i].ff == (uint8_t)ff;
        if (!seen)
        {
            const long i = InterlockedIncrement(&g_dmgBandClaim) - 1;
            if (i < 24)
            {
                DmgBand& g = g_dmgBand[i];
                g.band = reinterpret_cast<uintptr_t>(band);
                g.who = who;
                g.ff = ff ? 1 : 0;
                g.price = (uint16_t)price;
                g.pl = pl;
                g.person = person;
                g.upTo = upTo;
                MemoryBarrier();
                g.ready = 1;
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        price = own;
    }
    return price;
}
static int InstallDmgForHooks(GameBase base) // Returns bits: 1 the price, 2 the guns' fire routine
{
    static const unsigned char pD[] = {
        0x8B, 0x54, 0x24, 0x04, 0x8B, 0x82, 0x1C, 0x03}; // mov edx,[esp+4]; mov eax,[edx+0x31C]
    static const unsigned char pD8[] = {
        0x00, 0x00, 0x85, 0xC0, 0x74, 0x0D, 0x80, 0x78}; // ..; test eax,eax; je; cmp byte [eax+0x48]
    static const unsigned char pF[] = {
        0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x64, 0xA1}; // push ebp; mov ebp,esp; and esp,-16; mov eax,fs:[0]
    int r = 0;
    const uintptr_t d = base + RVA_DMG_FOR, f = base + RVA_GUN_FIRE;
    if (BytesAt(d, pD, 8) && BytesAt(d + 8, pD8, 8) &&
        MH_CreateHook(reinterpret_cast<LPVOID>(d), reinterpret_cast<LPVOID>(&hDmgFor),
            reinterpret_cast<LPVOID*>(&oDmgFor)) == MH_OK &&
        MH_EnableHook(reinterpret_cast<LPVOID>(d)) == MH_OK)
        r |= 1;
    if (BytesAt(f, pF, 8) &&
        MH_CreateHook(reinterpret_cast<LPVOID>(f), reinterpret_cast<LPVOID>(&hGunFire),
            reinterpret_cast<LPVOID*>(&oGunFire)) == MH_OK &&
        MH_EnableHook(reinterpret_cast<LPVOID>(f)) == MH_OK)
        r |= 2;
    return r;
}

// ---- the ids ----
// The game numbers them at the first level load. The main loop reads them every 2 s until they are there, and checks
// that the records are paired. The kinds of the nodes and of the grab are checked apart, because the hits work without
// them.
static volatile bool g_busNodesReady = false; // BroadcastTrigger and SyncOnFirstPlayer are numbered and paired
static volatile bool g_busAllReady = false; // So is SyncOnAllPlayers; without it the partner never takes part in one
static void BusIdsRefresh()
{
    static DWORD s_t = 0;
    static long s_lv = -1;
    const DWORD now = GetTickCount();
    if (g_busReady && s_lv == g_levelVer) return;
    if (now - s_t < 2000 && s_lv == g_levelVer) return;
    s_t = now;
    s_lv = g_levelVer;
    uint16_t rq[BK_N], ev[BK_N];
    uintptr_t fn[BK_N], ctx[BK_N];
    bool okk[BK_N];
    __try
    {
        for (int k = 0; k < BK_N; k++)
        {
            const uintptr_t req = g_base + kBusKinds[k].reqRva, evt = req + 0x14;
            rq[k] = *reinterpret_cast<const uint16_t*>(req + 0xC);
            ev[k] = *reinterpret_cast<const uint16_t*>(evt + 0xC);
            fn[k] = *reinterpret_cast<const uintptr_t*>(evt + 4);
            ctx[k] = *reinterpret_cast<const uintptr_t*>(evt + 8);
            // The request's handler posts the event whose id stands where +0x10 of the request's record points. That
            // has to be the event of this pair.
            okk[k] = *reinterpret_cast<const uintptr_t*>(req + 0x10) == evt + 0xC && rq[k] && ev[k] && rq[k] < 64 &&
                     ev[k] < 64 && fn[k];
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        for (int k = 0; k < BK_N; k++) okk[k] = false;
    }
    for (int a = 0; a < BK_N; a++)
        for (int b = a + 1; b < BK_N; b++)
            if (okk[a] && okk[b] && (rq[a] == rq[b] || ev[a] == ev[b])) okk[a] = okk[b] = false;
    bool ok = true;
    for (int k = 0; k < BK_NBCAST; k++) ok = ok && okk[k];
    const bool nodesOk = okk[BK_NBCAST] && okk[BK_NSYNC1], allOk = nodesOk && okk[BK_NALL],
               grabOk = okk[BK_GRABTICK] && okk[BK_GRABEND];
    if (!ok)
    {
        if (g_busReady)
        {
            g_busReady = false;
            printf("[bus] !! the bus's type records are no longer as expected: the bridge is off\n");
        }
        static bool s_said = false;
        if (!s_said && LocalPlayer())
        {
            s_said = true;
            printf(
                "[bus] !! in a level, but the bus's type records aren't as expected (not numbered, or not this game's): the bridge stays off\n");
        }
        return;
    }
    for (int i = 0; i < 64; i++)
    {
        g_reqKindOf[i] = 0xFF;
        g_evtKindOf[i] = 0xFF;
    }
    for (int k = 0; k < BK_N; k++)
    {
        if (BusNodeKind((uint8_t)k) && !nodesOk) continue; // The nodes stay each machine's own
        if (k == BK_NALL && !allOk) continue;
        if ((k == BK_GRABTICK || k == BK_GRABEND) && !grabOk) continue;
        g_bkReq[k] = rq[k];
        g_bkEvt[k] = ev[k];
        g_bkEvtFn[k] = fn[k];
        g_bkEvtCtx[k] = ctx[k];
        g_reqKindOf[rq[k]] = (uint8_t)k;
        g_evtKindOf[ev[k]] = (uint8_t)k;
    }
    MemoryBarrier();
    g_busNodesReady = nodesOk;
    g_busAllReady = allOk;
    if (!g_busReady)
    {
        g_busReady = true;
        printf(
            "[bus] the type records: kill %u->%u, being attacked %u->%u, melee warning %u->%u, knockout %u->%u, melee hit %u->%u, weapon hit %u->%u, multi-hit %u->%u, damage over time %u->%u\n",
            rq[0], ev[0], rq[1], ev[1], rq[2], ev[2], rq[3], ev[3], rq[4], ev[4], rq[5], ev[5], rq[6], ev[6], rq[7],
            ev[7]);
        if (nodesOk)
            printf(
                "[bus] the nodes' type records: BroadcastTrigger %u->%u, SyncOnFirstPlayer %u->%u, SyncOnAllPlayers / NetPlayerCounter %u->%u%s\n",
                rq[BK_NBCAST], ev[BK_NBCAST], rq[BK_NSYNC1], ev[BK_NSYNC1], rq[BK_NALL], ev[BK_NALL],
                allOk ? ""
                      : " (!! not as expected: those two stay each machine's own, with no partner in their tables)");
        else
            printf(
                "[bus] !! the nodes' type records aren't as expected (%u->%u, %u->%u): CA's nodes stay each machine's own\n",
                rq[BK_NBCAST], ev[BK_NBCAST], rq[BK_NSYNC1], ev[BK_NSYNC1]);
        if (grabOk)
            printf("[bus] a grab's type records: its damage %u->%u, its end %u->%u\n", rq[BK_GRABTICK], ev[BK_GRABTICK],
                rq[BK_GRABEND], ev[BK_GRABEND]);
        else
        {
            printf("[bus] !! a grab's type records aren't as expected (%u->%u, %u->%u)%s\n", rq[BK_GRABTICK],
                ev[BK_GRABTICK], rq[BK_GRABEND], ev[BK_GRABEND], g_meleeCfg ? ": relay_melee is off" : "");
            g_meleeCfg = false;
        }
    }
}
// ---- the main loop: the mode, the local player's handle, sending, receiving ----
#pragma pack(push, 1)
struct BusMsgHdr
{
    NetHdr h;
    uint8_t kind, dir;
    uint16_t len;
    uint32_t ms;
}; // dir: 0 the host's event, 1 the client's request
#pragma pack(pop)
static void BusPump() // The main loop
{
    // The lower of the two machines' settings is in force. While the other one's isn't known (-1), the host goes by its
    // own and the client stays off.
    g_busMode = g_isHost ? (g_busClientMode < 0 || g_busCfg < g_busClientMode ? g_busCfg : g_busClientMode)
                         : (g_busHostMode < 0 ? 0 : (g_busCfg < g_busHostMode ? g_busCfg : g_busHostMode));
    {
        const uintptr_t pl = LocalPlayer();
        uint64_t h = 0;
        if (pl) SafeCopy(pl + OFF_CHR_LEVELHANDLE, &h, 8);
        if (h != BusMe()) InterlockedExchange64(&g_busMe, (LONG64)h);
    }
    BusIdsRefresh();
    WbFlush(); // The beats held while the other machine was loading
    for (int n = 0; n < 32; n++)
    {
        BusSlot* s = BusRingPeek(g_busOut);
        if (!s) break;
        unsigned char buf[sizeof(BusMsgHdr) + BUS_DATA_MAX];
        BusMsgHdr hd;
        NetHeader(hd.h, NK_BUS);
        hd.kind = s->kind;
        hd.dir = g_isHost ? 0 : 1;
        hd.len = s->len;
        hd.ms = s->ms;
        memcpy(buf, &hd, sizeof(hd));
        memcpy(buf + sizeof(hd), s->data, s->len);
        const bool fresh = s->lv == g_levelVer;
        BusRingPop(g_busOut);
        if (fresh && cooplink::Ready() && cooplink::SendReliable(buf, (int)sizeof(hd) + hd.len))
            InterlockedIncrement(&g_busSentPkt);
    }
}
static void BusOnPacket(const unsigned char* p, int n) // The main loop
{
    if (n < (int)sizeof(BusMsgHdr)) return;
    BusMsgHdr hd;
    memcpy(&hd, p, sizeof(hd));
    if (hd.kind >= BK_N || hd.len > BUS_DATA_MAX || n < (int)sizeof(hd) + hd.len)
    {
        InterlockedIncrement(&g_busBadSize);
        return;
    }
    InterlockedIncrement(&g_busRecvPkt);
    if (g_busMode < 2 || (hd.dir == 0) == g_isHost) return; // Events are for the client, requests for the host
    BusRingPut(g_busIn, hd.kind, p + sizeof(hd), hd.len);
}
static void DmgLogPump() // The main loop: logs the damage's numbers
{
    static long s_lv = -1;
    if (g_levelVer != s_lv)
    {
        s_lv = g_levelVer;
        for (int w = 0; w < 3; w++)
            for (int k = 0; k < BK_N; k++) InterlockedExchange(&g_dmgNoteN[w][k], 0);
    }
    while (g_gunRowSaid < 16 && g_gunRowSaid < g_gunRowClaim && g_gunRow[g_gunRowSaid].ready)
    { // The rows used for hits on the partner's body
        const GunRow& g = g_gunRow[g_gunRowSaid++];
        if (g.ff)
            printf(
                "[dmg] %s: your gun hits her (friendly fire), ammo %u, zone %d: %u, a person's price (a player's %u; an object's %u)\n",
                g_isHost ? "host" : "client", (unsigned)g.ammo, (int)g.zone, (unsigned)g.person, (unsigned)g.pl,
                (unsigned)g.obj);
        else
            printf(
                "[dmg] %s: an NPC's gun hits her, ammo %u, zone %d: %u, a player's price (a person's %u; an object's %u)\n",
                g_isHost ? "host" : "client", (unsigned)g.ammo, (int)g.zone, (unsigned)g.pl, (unsigned)g.person,
                (unsigned)g.obj);
    }
    while (g_dmgBandSaid < 24 && g_dmgBandSaid < g_dmgBandClaim && g_dmgBand[g_dmgBandSaid].ready)
    { // The range bands used for each player
        const DmgBand& g = g_dmgBand[g_dmgBandSaid++];
        if (g.who == 1)
            printf("[dmg] %s: a gun hits you in its band up to %.1f m: %u (a player's price; a person's %u)\n",
                g_isHost ? "host" : "client", (double)g.upTo, (unsigned)g.price, (unsigned)g.person);
        else
            printf("[dmg] %s: %s hits her in its band up to %.1f m: %u (%s; a player's %u, a person's %u)\n",
                g_isHost ? "host" : "client", g.ff ? "your gun (friendly fire)" : "an NPC's gun", (double)g.upTo,
                (unsigned)g.price, g.ff ? "a person's price" : "a player's price", (unsigned)g.pl, (unsigned)g.person);
    }
    while (g_dmgNoteTail != g_dmgNoteHead)
    {
        const DmgNote r = g_dmgNote[g_dmgNoteTail & 31];
        MemoryBarrier();
        g_dmgNoteTail++;
        char a[24];
        const int i = CopyByHandle(r.att);
        if (i >= 0 && i < COPY_NPCS && g_copy[i].name[0])
            strcpy_s(a, g_copy[i].name);
        else
            sprintf_s(a, "%016llX", (unsigned long long)r.att);
        const char* kn = r.kind < BK_N ? kBusKinds[r.kind].name : "?";
        if (r.who == 0)
            printf("[dmg] host: %s from %s on her (the partner's body): %u hit(s), %u damage -- sent to the partner\n",
                kn, a, r.n, r.dmg);
        else if (r.who == 1)
            printf("[dmg] %s: %s from %s on you: %u hit(s), %u damage -- your health %u -> %u\n",
                g_isHost ? "host" : "client", kn, a, r.n, r.dmg, r.hp0, r.hp1);
        else
            printf("[dmg] client: the host's %s from %s on you: %u hit(s), %u damage -- your health %u -> %u\n", kn, a,
                r.n, r.dmg, r.hp0, r.hp1);
    }
}
static void WorldLogPump() // The main loop: logs the beats as they cross, at most 16 lines in 5 s
{
    static DWORD s_win = 0;
    static int s_lines = 0;
    const DWORD now = GetTickCount();
    for (;;)
    {
        WbNote& s = g_wbNote[g_wbNoteTail & 63];
        if (s.seq - (g_wbNoteTail + 1) != 0) break; // Not published yet
        const uint64_t h = s.h, inst = s.inst;
        const uint8_t kind = s.what;
        MemoryBarrier();
        s.seq = g_wbNoteTail + 64;
        g_wbNoteTail++;
        if (now - s_win >= 5000)
        {
            s_win = now;
            s_lines = 0;
        }
        if (s_lines++ >= 16) continue;
        const WorldBeat* wb = WorldBeatOf(h);
        const char* what = wb ? wb->what : "(not in world_beats.h)";
        if (kind == 0)
            printf("[world] the partner's %s: done here too\n", what);
        else if (kind == 1)
            printf("[world] yours, %s: held until the partner's script runs\n", what);
        else if (kind == 2)
            printf("[world] yours, %s: sent now (held while the partner loaded)\n", what);
        else if (kind == 3)
            printf("[world] %s: the partner's, not done here (%s)\n", what,
                inst == kPartnerHandle || inst == kHerDoorHandle || WorldBeatOf(inst)
                    ? "their step set it off"
                    : "their step ran last before it");
        else if (kind == 4)
            printf("[world] the partner's %s: your game did it by itself already, not done twice\n", what);
        else if (kind == 6)
            printf("[save] the partner saved (%s): your game saves too as soon as you're free (%s)\n", what,
                inst < SV_N ? kSaveBusy[inst] : "?");
        else if (kind == 7)
            printf("[save] your game saves now, %.1f s after the partner's\n", (unsigned)inst / 1000.0);
        else if (kind == 8)
            printf(
                "[save] the partner's save isn't needed here any more (your game has saved since, or another level)\n");
        else
        {
            const char* who = !inst                     ? "nobody"
                              : inst == BusMe()         ? "you"
                              : CopyByHandle(inst) >= 0 ? "an NPC"
                                                        : "another entity";
            printf("[world] !! %s runs away (over %d in 2 s; its instigator: %s, %016llX): not sent\n", what,
                WB_FLOOD_N, who, (unsigned long long)inst);
        }
    }
}
static void WorldStatsLine() // Part of the statistics that are logged every 30 s
{
    static long s_sv = 0;
    const long sv = g_svDone + g_svDropped;
    if (sv != s_sv)
    {
        s_sv = sv;
        printf(
            "[save] the partner's saves: made here too %ld (waited for you %ld, the longest %.1f s), not needed %ld\n",
            (long)g_svDone, (long)g_svWaited, g_svLongest / 1000.0, (long)g_svDropped);
    }
    if (!(g_wbSent | g_wbDone | g_wbHeld | g_wbChained | g_wbOff | g_wbFull | g_wbUnrouted | g_wbOwn | g_wbOwnNot |
            g_wbTwice | g_wbFlood))
        return;
    printf(
        "[world] the shared world (%d nodes in the levels' scripts): yours sent %ld (held while the partner loaded %ld, sent late %ld, too old %ld) | the partner's done here %ld (your own back from the host %ld; done here already %ld) | own parts: yours %ld, the partner's not done here %ld | not sent: set off by the partner's %ld, no room %ld, the layer off %ld, not routed %ld, every frame's %ld, running away %ld%s\n",
        kWorldBeatN, (long)g_wbSent, (long)g_wbHeld, (long)g_wbFlushed, (long)g_wbAged, (long)g_wbDone, (long)g_wbEcho,
        (long)g_wbTwice, (long)g_wbOwn, (long)g_wbOwnNot, (long)g_wbChained, (long)g_wbFull, (long)g_wbOff,
        (long)g_wbUnrouted, (long)g_wbFrames, (long)g_wbFlood,
        WbOn() ? "" : " | OFF between the two machines (relay_world or relay_nodes is 0 on one of them)");
}
static void BusLogPump() // The main loop: logs the first records of each kind
{
    DmgLogPump();
    WorldLogPump();
    static DWORD s_win = 0;
    static int s_lines = 0;
    const DWORD now = GetTickCount();
    while (g_busNoteTail != g_busNoteHead)
    {
        const BusNoteRec r = g_busNote[g_busNoteTail & 31];
        MemoryBarrier();
        g_busNoteTail++;
        if (now - s_win >= 5000)
        {
            s_win = now;
            s_lines = 0;
        }
        if (s_lines++ >= 12) continue;
        static const char* const what[4] = {"kept here", "sent", "dropped", "applied"};
        static const char* const dir[3] = {"", " to the partner", " from the partner"};
        auto who = [&](uint64_t h, char* b, int bn) -> const char* {
            if (!h) return "nobody";
            if (h == BusMe()) return "you";
            if (h == kPartnerHandle) return "her (the partner's body)";
            const int i = CopyByHandle(h);
            if (i >= 0 && i < COPY_NPCS && g_copy[i].name[0]) return g_copy[i].name;
            sprintf_s(b, bn, "%016llX", (unsigned long long)h);
            return b;
        };
        char b1[20], b2[20], b3[24] = "";
        if (r.dmg) sprintf_s(b3, " (damage %u)", r.dmg);
        printf("[bus] %s: %s -> %s%s, %s%s\n", kBusKinds[r.kind].name, who(r.a, b1, sizeof(b1)),
            who(r.v, b2, sizeof(b2)), b3, what[r.what & 3], dir[r.dir < 3 ? r.dir : 0]);
    }
}
// Returns bits: 1 the request poster, 2 the event poster, 4 the replay gate, 8 the flush, 16 ApplyDamage
static int InstallBusHooks(GameBase base)
{
    static const unsigned char pPost[] = {
        0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x10, 0x8B, 0x4D}; // push ebp; mov ebp,esp; mov eax,[ebp+0x10]; mov ecx,[ebp+0xc]
    static const unsigned char aReq[] = {0x8B, 0x55, 0x08, 0x50, 0x51}; // +9: mov edx,[ebp+8]; push eax; push ecx
    static const unsigned char pGate[] = {0xA1}; // mov eax,[evtBus] (its operand relocated: not compared)
    static const unsigned char aGate[] = {
        0x85, 0xC0, 0x74, 0x1D, 0x80, 0x78, 0x2C, 0x00}; // +5: test eax,eax; je; cmp byte [eax+0x2c],0
    static const unsigned char pFlush[] = {
        0x56, 0x8B, 0xF1, 0x8B, 0x0E, 0x85, 0xC9, 0x74}; // push esi; mov esi,ecx; mov ecx,[esi]; test ecx,ecx; je
    static const unsigned char pDmg[] = {0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x6A, 0xFF}; // mov eax,fs:[0]; push -1
    BusRingInit(g_busOut);
    BusRingInit(g_busIn);
    BusRingInit(g_wbHold);
    WbNoteInit();
    for (int i = 0; i < 64; i++)
    {
        g_reqKindOf[i] = 0xFF;
        g_evtKindOf[i] = 0xFF;
    }
    int n = 0;
    struct H
    {
        uintptr_t at;
        const unsigned char* p;
        int pn;
        const unsigned char* a;
        int ao, an;
        LPVOID fn;
        LPVOID* orig;
        int bit;
    } hk[] = {
        {base + RVA_REQ_POST, pPost, 8, aReq, 9, 5, reinterpret_cast<LPVOID>(&hReqPost),
            reinterpret_cast<LPVOID*>(&oReqPost), 1},
        {base + RVA_EVT_POST, pPost, 8, aReq, 9, 5, reinterpret_cast<LPVOID>(&hEvtPost),
            reinterpret_cast<LPVOID*>(&oEvtPost), 2},
        {base + RVA_BUS_REPLAY, pGate, 1, aGate, 5, 8, reinterpret_cast<LPVOID>(&hBusReplaying),
            reinterpret_cast<LPVOID*>(&oBusReplaying), 4},
        {base + RVA_EVT_FLUSH, pFlush, 8, nullptr, 0, 0, reinterpret_cast<LPVOID>(&hEvtFlush),
            reinterpret_cast<LPVOID*>(&oEvtFlush), 8},
        {base + RVA_APPLY_DMG, pDmg, 8, nullptr, 0, 0, reinterpret_cast<LPVOID>(&hApplyDmg),
            reinterpret_cast<LPVOID*>(&oApplyDmg), 16},
    };
    for (H& h : hk)
    {
        if (!BytesAt(h.at, h.p, h.pn) || (h.a && !BytesAt(h.at + h.ao, h.a, h.an))) continue;
        if (MH_CreateHook(reinterpret_cast<LPVOID>(h.at), h.fn, h.orig) == MH_OK &&
            MH_EnableHook(reinterpret_cast<LPVOID>(h.at)) == MH_OK)
            n |= h.bit;
    }
    return n;
}
