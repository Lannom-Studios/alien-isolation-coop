#pragma once
// Carries the game's own multiplayer script nodes between the two machines.
//
// The game has script nodes for co-op logic. A BroadcastTrigger fires on every machine, a SyncOnFirstPlayer once, for
// the first player who reaches it (with extra outputs _host and _local), a HostOnlyTrigger only on the host.
// SyncOnAllPlayers and NetPlayerCounter follow which players have arrived. The original levels use none of them, the
// co-op script adds them. Except for the HostOnlyTrigger each is a round trip over the engine's bus (bus.h), in
// single-player too: its trigger posts a request (8, 10 or 11), the request's handler an event (10, 12 or 13), and
// applying the event fires the node's outputs.
//
// While the host is in the client's level, the client's requests are posted on the host, and the host's events are
// applied on both. The players travel as roles, and so do their 16-byte ids (each machine's own is all zeros), so
// _local fires on the right machine. This file makes the client answer that it isn't the host, enters the partner in
// the nodes' tables of participants and logs the outputs of the co-op script's nodes. coop.ini relay_nodes = 0: the
// nodes stay each machine's own, as in single-player.
#include "world/bus.h"
#include <intrin.h>
#pragma intrinsic(_ReturnAddress)

// VA 0xA2A4A0 __thiscall(*0x1BE1BD4) -> bool, plain ret: is this machine the bus's authority? Three of its callers get
// our answer, the calls at VA 0x5F3949, 0x5F32DE and 0x5F34A5
#define RVA_BUS_AUTH 0x62A4A0
static const uintptr_t kAuthRet[3] = {0x1F394E, 0x1F32E3, 0x1F34AA}; // The return addresses of those three calls
static const char* const kAuthWho[3] = {
    "HostOnlyTrigger", "SyncOnAllPlayers' on_synchronized_host", "SyncOnFirstPlayer's on_synchronized_host"};
static volatile long g_nodeNotHost[3] = {}, g_nodeAuthOk = 0;

static bool FollowOutOk(); // follow.h: call_triggers is hooked, where our nodes' outputs are seen
static bool NodesSameLevel()
{
    return g_partner.seen && MsAge(g_partner.lastMs, GetTickCount()) < 5000 && g_partner.inLevel && g_levelName[0] &&
           !_stricmp(g_partner.level, g_levelName);
}
// With relay_nodes off on one machine the nodes are each machine's own on both, never half bridged.
static bool NodesHostHere()
{
    return !g_isHost && g_partner.host && NodesSameLevel() && g_partnerNodesOn;
} // Asked by the client
static bool NodesPartnerHere()
{
    return g_isHost && NodesSameLevel() && g_partnerNodesOn;
} // Asked by the host

typedef bool(__fastcall* tBusAuth)(void* bus, void* edx);
static tBusAuth oBusAuth = nullptr;
static bool __fastcall hBusAuth(void* bus, void* edx) // Any thread, so it only compares
{
    if (!g_isHost && g_nodesOn && g_busNodesReady && g_busMode >= 2)
    {
        const uintptr_t ra = reinterpret_cast<uintptr_t>(_ReturnAddress()) - g_base;
        for (int i = 0; i < 3; i++)
            if (ra == kAuthRet[i])
            {
                if (!NodesHostHere()) break;
                InterlockedIncrement(&g_nodeNotHost[i]);
                return false;
            }
    }
    return oBusAuth(bus, edx);
}
static bool InstallNodeHooks(GameBase base)
{
    static const unsigned char pA[] = {
        0x8B, 0x09, 0x85, 0xC9, 0x75, 0x03, 0xB0, 0x01}; // mov ecx,[ecx]; test ecx,ecx; jne +3; mov al,1
    const uintptr_t a = base + RVA_BUS_AUTH;
    if (!BytesAt(a, pA, 8)) return false;
    // The three calls (E8 rel32) must end where kAuthRet says and go to this function.
    for (int i = 0; i < 3; i++)
    {
        const uintptr_t call = base + kAuthRet[i] - 5;
        uint8_t op = 0;
        int32_t rel = 0;
        if (!SafeCopy(call, &op, 1) || op != 0xE8 || !SafeCopy(call + 1, &rel, 4) || call + 5 + rel != a) return false;
    }
    if (MH_CreateHook(reinterpret_cast<LPVOID>(a), reinterpret_cast<LPVOID>(&hBusAuth),
            reinterpret_cast<LPVOID*>(&oBusAuth)) != MH_OK ||
        MH_EnableHook(reinterpret_cast<LPVOID>(a)) != MH_OK)
        return false;
    g_nodeAuthOk = 1;
    return true;
}

// ---- the partner as a participant ----
//
// A SyncOnAllPlayers or NetPlayerCounter node keeps a table of every participant, built from the session's roster when
// the node registers or resets (the snapshot, VA 0x7A38F0: one 0x18-byte record for each of the roster's, {16-byte id,
// u8 participating, u8 arrived}). Single-player's roster has one record, so without this whoever arrives first would be
// everyone.
//
// The container of the tables is at +0xB0 of the multiplayer manager, *(Main+0x38). Its vtables are 0x12F781C and, at
// +4, 0x12F7828. Its entries are at +0xC and their count at +0x10, 0x24 bytes each: the record list at +0 (+4 the
// records, +8 their count), the state at +0x10 (0: nobody arrived, 1: some, 2: every participant), the node's handle at
// +0x14, the last instigator at +0x1C. An arrival's event (VA 0x7E83B0) marks a record and, when the state changes,
// calls the container's callback (+0x18, cdecl(entry, &handle, &instigator)), which fires the node's outputs.
//
// - The snapshot gets a record for the partner as well, but only for the two callers that build a table (the calls at
//   VA 0x7E8A02 and 0x7E6D79, told by their return addresses). The level start's call at VA 0x7B54B6 is left alone.
// - Every 0.5 s the main thread, in the frame's event flush, sets who takes part: the partner while these nodes are
//   bridged, the link is up, the partner is in this level (or was within the last 90 s) and isn't a dead player
//   watching; this player unless dead and watching. A death alone changes nothing: it is game over for both, and
//   "everyone is here" must not come from it. A change goes through the game's own table function (VA 0xA5C5A0) and, if
//   the state changed, its callback, so a player who is gone doesn't hold the other up.
// - Once both machines' scripts run in the level, and again after a load of either, each sends its own player's
//   records: the host as events, the client its arrivals as requests. A table that was built while the other machine
//   wasn't there agrees again after that.
#define RVA_ROSTER_SNAP 0x3A38F0 // VA 0x7A38F0 __thiscall(roster, list*) ret 4
#define RVA_LIST_ADD 0x389970 // VA 0x789970 __thiscall(list, const void* entry) ret 4: appends a 0x18-byte entry
// VA 0xA5C5A0 __thiscall(table, const uint32_t id[4], int mode) ret 8. mode 0: arrived, 1: not arrived, 2: not
// participating. Each works out the table's state again
#define RVA_TBL_MARK 0x65C5A0
#define RVA_TBL_VT0 0xEF781C // VA 0x12F781C: the table container's vtable
// VA 0x12F7828: the vtable at its +4, the listener for arrivals (slot 1: the event's apply, VA 0x7E83B0)
#define RVA_TBL_VT1 0xEF7828
#define OFF_MPM_TABLES 0xB0 // The container's place in the multiplayer manager, *(Main+0x38)
static const uintptr_t kSnapRet[2] = {0x3E8A07, 0x3E6D7E}; // The return addresses: a node registers, a node resets
typedef void(__fastcall* tRosterSnap)(void* roster, void* edx, void* list);
typedef void*(__fastcall* tListAdd)(void* list, void* edx, const void* e);
typedef void(__fastcall* tTblMark)(uintptr_t t, void* edx, const uint32_t* id, int mode);
typedef void(__cdecl* tTblCb)(uintptr_t e, uintptr_t h, uintptr_t inst);
static tRosterSnap oRosterSnap = nullptr;
static volatile bool g_partHooked = false;
static volatile long g_partSnap[2] = {}, g_partFaults = 0, g_partTables = 0, g_partOn = 0, g_partOff = 0,
                     g_partMeOn = 0, g_partMeOff = 0, g_partCb = 0, g_partSent = 0;
static inline bool NodesPartnerLinked()
{
    return g_partner.seen && MsAge(g_partner.lastMs, GetTickCount()) < 15000;
}
static volatile DWORD g_partHere = 0;
// g_partHere: when the partner was last in this level or on the way into it (this level's start counts). g_partHereLv:
// which level that was
static volatile long g_partHereLv = -1;
static bool NodesPartnerTakesPart(DWORD now) // Any thread, only reads
{ // A partner who is somewhere else (at the menu, in another mission) holds up a lift or a train for 90 s, not for ever
    return g_busAllReady && g_busMode >= 2 && g_nodesOn && g_partnerNodesOn && NodesPartnerLinked() &&
           !g_partner.spect && (g_partHereLv != g_levelVer || MsAge(g_partHere, now) < 90000);
}
// Called when a node registers or resets, on the loader's thread or the main thread
static void __fastcall hRosterSnap(void* roster, void* edx, void* list)
{
    oRosterSnap(roster, edx, list);
    if (!g_nodesOn || !list) return;
    const uintptr_t ra = reinterpret_cast<uintptr_t>(_ReturnAddress()) - g_base;
    const int w = ra == kSnapRet[0] ? 0 : ra == kSnapRet[1] ? 1 : -1;
    if (w < 0) return;
    __try
    {
        uint8_t e[0x18] = {};
        memcpy(e, kIdPartner, 16);
        // The partner takes part from the start, before the first arrival, if they do at all. Arrived (+0x11) stays 0
        e[0x10] = NodesPartnerTakesPart(GetTickCount() | 1) ? 1 : 0;
        reinterpret_cast<tListAdd>(g_base + RVA_LIST_ADD)(list, nullptr, e);
        InterlockedIncrement(&g_partSnap[w]);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_partFaults);
    }
}
static bool InstallParticipantHook(GameBase base)
{
    static const unsigned char pS[] = {
        0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8, 0x83, 0xEC}; // push ebp; mov ebp,esp; and esp,-8; sub esp,..
    static const unsigned char pL[] = {0x53, 0x56, 0x8B, 0xF1, 0x8B, 0x5E, 0x08,
        0x3B}; // the append: push ebx; push esi; mov esi,ecx; mov ebx,[esi+8]; cmp
    static const unsigned char pM[] = {
        0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08}; // the table's function: push ebp; mov ebp,esp; sub esp,8
    // VA 0x7E89D1, where a node registers: add ecx, 0x28, from the manager's sync part (+0x88) to the tables (+0xB0)
    static const unsigned char pT[] = {0x83, 0xC1, 0x28};
    const uintptr_t s = base + RVA_ROSTER_SNAP;
    if (!BytesAt(s, pS, 8) || !BytesAt(base + RVA_LIST_ADD, pL, 8) || !BytesAt(base + RVA_TBL_MARK, pM, 6) ||
        !BytesAt(base + kSnapRet[0] - 0x36, pT, 3))
        return false;
    for (int i = 0; i < 2; i++)
    { // The two callers (E8 rel32) must go to this function
        const uintptr_t call = base + kSnapRet[i] - 5;
        uint8_t op = 0;
        int32_t rel = 0;
        if (!SafeCopy(call, &op, 1) || op != 0xE8 || !SafeCopy(call + 1, &rel, 4) || call + 5 + rel != s) return false;
    }
    if (MH_CreateHook(reinterpret_cast<LPVOID>(s), reinterpret_cast<LPVOID>(&hRosterSnap),
            reinterpret_cast<LPVOID*>(&oRosterSnap)) != MH_OK ||
        MH_EnableHook(reinterpret_cast<LPVOID>(s)) != MH_OK)
        return false;
    g_partHooked = true;
    return true;
}
static inline bool NodesLoads(uint8_t st)
{
    return st == STAGE_LOADING || st == STAGE_LINE || st == STAGE_OVER;
}
static inline bool NodesBothRunning()
{
    return g_levelRunning && g_partner.running && NodesSameLevel() && !NodesLoads(g_myStage) &&
           !NodesLoads(g_partner.stage);
}
static volatile long g_partNoTables = 0; // How often the container wasn't where it should be
static bool NodesTables(uintptr_t* ents, uint32_t* n, uintptr_t* cb) // Main thread
{
    uintptr_t m = 0, t = 0, v0 = 0, v1 = 0;
    if (!SafeRead(g_base + RVA_MAIN, &m) || !m || !SafeRead(m + 0x38, &t) || !t) return false;
    t += OFF_MPM_TABLES;
    if (!SafeRead(t, &v0) || v0 != g_base + RVA_TBL_VT0 || !SafeRead(t + 4, &v1) || v1 != g_base + RVA_TBL_VT1)
    {
        InterlockedIncrement(&g_partNoTables);
        return false;
    }
    return SafeRead(t + 0xC, ents) && SafeCopy(t + 0x10, n, 4) && SafeRead(t + 0x18, cb) && *n <= 64;
}
static uintptr_t NodesRec(uintptr_t e, const uint32_t* id) // That id's record in a table, or 0
{
    uintptr_t recs = 0;
    uint32_t rn = 0;
    if (!SafeRead(e + 4, &recs) || !recs || !SafeCopy(e + 8, &rn, 4) || rn > 16) return 0;
    for (uint32_t i = 0; i < rn; i++)
        if (!memcmp(reinterpret_cast<const void*>(recs + i * 0x18), id, 16)) return recs + i * 0x18;
    return 0;
}
struct PartNote
{
    uint32_t node;
    uint8_t who, on, state0, state1;
}; // who: 0 this player, 1 the partner, 2 sent to the partner (on: arrived)
static PartNote g_partNote[32];
static volatile long g_partNoteHead = 0;
static long g_partNoteTail = 0;
static void PartNotePut(uint32_t node, uint8_t who, uint8_t on, uint32_t s0, uint32_t s1)
{
    const long h = g_partNoteHead;
    if (h - g_partNoteTail >= 32) return;
    PartNote& r = g_partNote[h & 31];
    r.node = node;
    r.who = who;
    r.on = on;
    r.state0 = (uint8_t)s0;
    r.state1 = (uint8_t)s1;
    MemoryBarrier();
    g_partNoteHead = h + 1;
}
static void NodesParticipants()
{
    uintptr_t ents = 0, cb = 0;
    uint32_t n = 0;
    const DWORD now = GetTickCount() | 1;
    if (g_partHereLv != g_levelVer ||
        ((g_partner.inLevel || g_partner.stage != STAGE_NONE) && !_stricmp(g_partner.level, g_levelName)))
    {
        g_partHere = now;
        MemoryBarrier();
        g_partHereLv = g_levelVer;
    }
    if (!NodesTables(&ents, &n, &cb)) return;
    g_partTables = (long)n;
    if (!n || !ents) return;
    const bool partnerIn = NodesPartnerTakesPart(now), meIn = !g_specOn;
    const auto mark = reinterpret_cast<tTblMark>(g_base + RVA_TBL_MARK);
    for (uint32_t i = 0; i < n; i++)
    {
        const uintptr_t e = ents + i * 0x24;
        const uint32_t was = *reinterpret_cast<const uint32_t*>(e + 0x10),
                       node = *reinterpret_cast<const uint32_t*>(e + 0x14);
        for (int who = 0; who < 2; who++)
        {
            const uint32_t* id = who ? kIdPartner : kIdLocal;
            const bool want = who ? partnerIn : meIn;
            const uintptr_t r = NodesRec(e, id);
            if (!r) continue;
            uint8_t* const f = reinterpret_cast<uint8_t*>(r + 0x10); // [0] participating, [1] arrived
            if ((f[0] != 0) == want) continue;
            const uint32_t s0 = *reinterpret_cast<const uint32_t*>(e + 0x10);
            if (want)
            {
                f[0] = 1;
                mark(e, nullptr, id, f[1] ? 0 : 1);
            } // An arrival that came before counts
            else
            {
                f[1] = 0;
                mark(e, nullptr, id, 2);
            } // Cleared, so that an old arrival doesn't come back with the player
            InterlockedIncrement(who ? (want ? &g_partOn : &g_partOff) : (want ? &g_partMeOn : &g_partMeOff));
            PartNotePut(node, (uint8_t)who, want ? 1 : 0, s0, *reinterpret_cast<const uint32_t*>(e + 0x10));
        }
        if (*reinterpret_cast<const uint32_t*>(e + 0x10) != was && cb)
        {
            // The instigator is the last one who arrived, or the node itself: the engine drops a message whose source
            // doesn't resolve, and the partner's handle names no entity of the level
            uint64_t from = 0;
            memcpy(&from, reinterpret_cast<const void*>(e + 0x1C), 8);
            if (!from || from == kPartnerHandle) memcpy(&from, reinterpret_cast<const void*>(e + 0x14), 8);
            reinterpret_cast<tTblCb>(cb)(e, e + 0x14, reinterpret_cast<uintptr_t>(&from));
            InterlockedIncrement(&g_partCb);
        }
    }
}
// Sends this player's records in the tables to the partner: the host as events, the client its arrivals as requests
static void NodesResync()
{
    uintptr_t ents = 0, cb = 0;
    uint32_t n = 0;
    if (!NodesTables(&ents, &n, &cb) || !ents) return;
    for (uint32_t i = 0; i < n; i++)
    {
        const uintptr_t e = ents + i * 0x24, r = NodesRec(e, kIdLocal);
        if (!r) continue;
        const uint8_t arrived = *reinterpret_cast<const uint8_t*>(r + 0x11);
        if (!g_isHost && !arrived) continue; // The client's "not arrived" may be older than a request it has just sent
        uint8_t w[0x28] = {};
        memcpy(w, kIdLocal, 16);
        memcpy(w + 0x10, reinterpret_cast<const void*>(e + 0x14), 8);
        BusSetH(w, 0x18, BusMe());
        w[0x20] = arrived;
        BusToWire(BK_NALL, w);
        if (BusRingPut(g_busOut, BK_NALL, w, 0x28))
        {
            InterlockedIncrement(&g_partSent);
            PartNotePut(*reinterpret_cast<const uint32_t*>(e + 0x14), 2, arrived, 0, 0);
        }
    }
}
static void NodesParticipantsTick() // Main thread, in the frame's event flush
{
    if (!g_partHooked || !g_nodesOn || !g_busAllReady || g_busMode < 2 || !g_levelRunning) return;
    static DWORD s_t = 0, s_both = 0;
    static int s_sent = 0;
    static long s_world = -1;
    const DWORD now = GetTickCount();
    if (now - s_t < 500) return;
    s_t = now;
    __try
    {
        NodesParticipants();
        if (!NodesBothRunning() || s_world != WorldVer())
        {
            s_world = WorldVer();
            s_both = 0;
            s_sent = 0;
        } // Starts over after a load on either machine
        else
        {
            if (!s_both) s_both = now;
            if ((s_sent == 0 && now - s_both >= 1000) || (s_sent == 1 && now - s_both >= 5000))
            {
                s_sent++;
                NodesResync();
            } // Sent twice, because the other's tables may come up a little later
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_partFaults);
    }
}

// ---- the log of the co-op script's nodes: a self-test, Mission 2's train, the lifts ----
#define N_TEST_NODES 20
static const uint32_t kTestNode[N_TEST_NODES] = {0x83212379u, 0x23BC0A41u,
    0x8F1D9ED6u, // The ids of Coop_SelfTest_Broadcast, _First and _HostOnly
    0x9331A30Cu, 0xAA663C91u, 0xCCA16B13u, 0xAA6784CFu, // Coop_CallSync, Coop_CallMine, Coop_WaitHost, Coop_ArriveCast
    0xA0DC963Fu, 0x7EBA5E0Cu, 0xA23569CEu, // Coop_CarCount, Coop_BoardGate, Coop_LeaveSync
    0x318E05B5u, 0x9330F839u, 0x11D4B31Cu, // Coop_AwayHost, Coop_AwayGate, Coop_AwayCast
    0xE2479DEDu, 0xB9A23AE9u, 0x57C9CD58u,
    0x6AFC80F1u, // The lifts: Coop_TopCount, _BottomCount, _TopWait, _BottomWait, _DownJump, _UpJump, _Late
    0x70F9A144u, 0xFB1B40E8u, 0xE2D19314u};
static const char* const kTestNodeName[N_TEST_NODES] = {"Coop_SelfTest_Broadcast (BroadcastTrigger)",
    "Coop_SelfTest_First (SyncOnFirstPlayer)", "Coop_SelfTest_HostOnly (HostOnlyTrigger)",
    "the train's Coop_CallSync (SyncOnFirstPlayer: one call for both)",
    "the train's Coop_CallMine (the call's station effects where it wasn't pressed)",
    "the train's Coop_WaitHost (HostOnlyTrigger: the host draws the wait)",
    "the train's Coop_ArriveCast (BroadcastTrigger: the 20 s on both)",
    "the train's Coop_CarCount (NetPlayerCounter: the players in the car)",
    "the train's Coop_BoardGate (\"Travel to...\" only with both aboard)",
    "the train's Coop_LeaveSync (SyncOnFirstPlayer: one departure for both)",
    "the train's Coop_AwayHost (HostOnlyTrigger: the host sends it away)",
    "the train's Coop_AwayGate (only with nobody in the car)",
    "the train's Coop_AwayCast (BroadcastTrigger: it leaves on both)", "a lift's upper car (the players in it)",
    "a lift's lower car (the players in it)",
    "a lift's upper car with one player in it (on_disallowed: its keypad waits for the partner)",
    "a lift's lower car with one player in it (on_disallowed: its keypad waits for the partner)",
    "a lift going down (on_allowed: you ride; on_disallowed: it goes without you)",
    "a lift going up (on_allowed: you ride; on_disallowed: it goes without you)",
    "a lift's floor that never said it was loaded (its doors open by the clock)"};
#define N_TEST_PINS 9
static const uint32_t kTestPin[N_TEST_PINS] = {0x19D97B56u, 0xD4B3C941u, 0x516CD9D0u, 0x0B6EE103u, 0x2BFF4DE1u,
    0xE99B26F6u, // on_triggered, on_synchronized, _host, _local, on_allowed, on_disallowed
    0xCBB25841u, 0x54AF3788u, 0xCB381ADAu}; // on_full, on_empty, on_intermediate
static const char* const kTestPinName[N_TEST_PINS] = {"on_triggered", "on_synchronized", "on_synchronized_host",
    "on_synchronized_local", "on_allowed", "on_disallowed", "on_full", "on_empty", "on_intermediate"};
static const char* NodeNameOf(uint32_t id)
{
    for (int i = 0; i < N_TEST_NODES; i++)
        if (kTestNode[i] == id) return kTestNodeName[i];
    return nullptr;
}
struct NodeFire
{
    uint8_t node, pin;
    uint16_t pad;
    uint64_t inst;
    DWORD ms;
};
static NodeFire g_nodeFire[32];
static volatile long g_nodeFireHead = 0;
static long g_nodeFireTail = 0;
static volatile long g_nodeFires = 0;
static inline int NodeTestPin(uint32_t p)
{
    for (int i = 0; i < N_TEST_PINS; i++)
        if (p == kTestPin[i]) return i;
    return -1;
}
// Called by hCallTriggers (follow.h), any thread
static void NodeProbeFire(const uintptr_t* entity, int pin, const uintptr_t* trig)
{
    uintptr_t ho = 0, nat = 0;
    uint32_t own = 0;
    if (!SafeRead(reinterpret_cast<uintptr_t>(entity), &ho) || ho < 0x10000 || !SafeRead(ho + 0xC, &nat) ||
        nat < 0x10000 || !SafeCopy(nat + 0xC, &own, 4))
        return;
    int node = -1;
    for (int i = 0; i < N_TEST_NODES; i++)
        if (own == kTestNode[i]) node = i;
    if (node < 0) return;
    uintptr_t ctx = 0, inst = 0;
    if (trig && SafeRead(reinterpret_cast<uintptr_t>(trig), &ctx) && ctx >= 0x10000) SafeRead(ctx + 8, &inst);
    InterlockedIncrement(&g_nodeFires);
    const long h = g_nodeFireHead;
    if (h - g_nodeFireTail >= 32) return;
    NodeFire& f = g_nodeFire[h & 31];
    f.node = (uint8_t)node;
    f.pin = (uint8_t)pin;
    f.inst = inst >= 0x10000 ? HandleObjHandle(inst) : 0;
    f.ms = GetTickCount();
    MemoryBarrier();
    g_nodeFireHead = h + 1;
}

// ---- the main loop: the log ----
static void NodesRosterLog() // Once a level, when its script runs
{
    uintptr_t m = 0, R = 0, B = 0, recs = 0;
    uint32_t n = 0;
    uint8_t li = 0xFF;
    if (!SafeRead(g_base + RVA_MAIN, &m) || !m || !SafeRead(m + 0xC, &R) || !R || !SafeRead(R, &B) || !B ||
        !SafeRead(B + 0xAC0, &recs) || !SafeCopy(B + 0xAC4, &n, 4))
    {
        printf("[nodes] the roster: unreadable\n");
        return;
    }
    SafeCopy(R + 4, &li, 1);
    char line[400];
    int o = sprintf_s(line, "[nodes] the roster: %u record(s), the local one %u", n, (unsigned)li);
    for (uint32_t i = 0; i < n && i < 8 && o < 330; i++)
    {
        uint32_t id[4] = {}, fl = 0;
        uintptr_t ch = 0;
        const uintptr_t r = recs + i * 0x158;
        SafeCopy(r + 0x80, id, 16);
        SafeCopy(r + 0xC8, &fl, 4);
        SafeRead(r + 0xD0, &ch);
        o += sprintf_s(line + o, sizeof(line) - o, " | #%u id %08X%08X%08X%08X flags %X character %s", i, id[0], id[1],
            id[2], id[3], fl,
            ch == g_localChr && ch ? "yours"
            : ch                   ? "another"
                                   : "none");
    }
    printf("%s\n", line);
}
static void NodesLogPump()
{
    static long s_lv = -1;
    if (s_lv != g_levelVer && g_levelRunning)
    {
        s_lv = g_levelVer;
        NodesRosterLog();
    }
    while (g_nodeFireTail != g_nodeFireHead)
    {
        const NodeFire f = g_nodeFire[g_nodeFireTail & 31];
        MemoryBarrier();
        g_nodeFireTail++;
        static struct
        {
            DWORD ms;
            long n;
        } s_same[N_TEST_NODES][N_TEST_PINS];
        // Repeats within 3 s are only counted: the train asks twice a second while someone is aboard
        auto& sm = s_same[f.node < N_TEST_NODES ? f.node : 0][f.pin < N_TEST_PINS ? f.pin : 0];
        const DWORD now = GetTickCount(), was = sm.ms;
        sm.ms = now;
        if (was && now - was < 3000)
        {
            sm.n++;
            continue;
        }
        static LogLimit s_fires;
        if (!s_fires.Take(24, "[nodes]")) continue;
        const uint64_t me = BusMe();
        char who[24];
        if (!f.inst)
            strcpy_s(who, "none");
        else if (me && f.inst == me)
            strcpy_s(who, "you");
        else if (f.inst == kPartnerHandle)
            strcpy_s(who, "her (the partner)");
        else
            sprintf_s(who, "%016llX", (unsigned long long)f.inst);
        char more[48] = "";
        if (sm.n)
        {
            sprintf_s(more, " (and %ld times right after the last one)", sm.n);
            sm.n = 0;
        }
        printf("[nodes] %s fired %s (instigator: %s)%s\n", kTestNodeName[f.node < N_TEST_NODES ? f.node : 0],
            kTestPinName[f.pin < N_TEST_PINS ? f.pin : 0], who, more);
    }
    while (g_partNoteTail != g_partNoteHead)
    { // The participants' tables
        const PartNote r = g_partNote[g_partNoteTail & 31];
        MemoryBarrier();
        g_partNoteTail++;
        static LogLimit s_parts;
        if (!s_parts.Take(24, "[nodes]")) continue;
        const char* nm = NodeNameOf(r.node);
        char nb[24];
        if (!nm)
        {
            sprintf_s(nb, "node %08X", r.node);
            nm = nb;
        }
        static const char* const st[] = {"nobody arrived", "some arrived", "everyone arrived"};
        if (r.who == 2)
            printf("[nodes] %s: your player's %s sent to the partner\n", nm, r.on ? "arrival" : "absence");
        else
            printf("[nodes] %s: %s %s its table (%s -> %s)\n", nm, r.who ? "the partner" : "your player",
                r.on ? "takes part in" : "no longer takes part in", st[r.state0 < 3 ? r.state0 : 0],
                st[r.state1 < 3 ? r.state1 : 0]);
    }
}
static void NodesStatsLine() // Part of the statistics that are printed every 30 s
{
    const long nh = g_nodeNotHost[0] + g_nodeNotHost[1] + g_nodeNotHost[2];
    const long sent = g_busFwd[BK_NBCAST] + g_busFwd[BK_NSYNC1] + g_busFwd[BK_NALL];
    const long got = g_busApplied[BK_NBCAST] + g_busApplied[BK_NSYNC1] + g_busApplied[BK_NALL] +
                     g_busInjected[BK_NBCAST] + g_busInjected[BK_NSYNC1] + g_busInjected[BK_NALL];
    if (!(g_nodeFires | nh | sent | got | g_partSnap[0] | g_partSnap[1] | g_partFaults)) return;
    printf(
        "[nodes] %s: %s %ld BroadcastTrigger + %ld SyncOnFirstPlayer + %ld arrivals | %s %ld + %ld + %ld (her body as the instigator: the node stood in %ld) | our nodes' outputs %ld%s | \"not host\" answered: HostOnlyTrigger %ld, _host %ld + %ld\n",
        g_isHost ? "host" : "client", g_isHost ? "events sent to the partner" : "requests sent to the host",
        (long)g_busFwd[BK_NBCAST], (long)g_busFwd[BK_NSYNC1], (long)g_busFwd[BK_NALL],
        g_isHost ? "the partner's requests posted here" : "the host's events applied here",
        g_isHost ? (long)g_busInjected[BK_NBCAST] : (long)g_busApplied[BK_NBCAST],
        g_isHost ? (long)g_busInjected[BK_NSYNC1] : (long)g_busApplied[BK_NSYNC1],
        g_isHost ? (long)g_busInjected[BK_NALL] : (long)g_busApplied[BK_NALL], (long)g_busSelfSrc, (long)g_nodeFires,
        FollowOutOk() ? "" : " (!! not seen: call_triggers isn't hooked)", (long)g_nodeNotHost[0],
        (long)g_nodeNotHost[2], (long)g_nodeNotHost[1]);
    if (g_partHooked && (g_partSnap[0] | g_partSnap[1] | g_partFaults))
        printf(
            "[nodes]   participant tables: %ld here%s | the partner given a record at %ld registrations and %ld resets | the partner joined %ld, left %ld; your player joined %ld, left %ld | CA's callback on a change %ld | own records sent %ld | faults %ld\n",
            (long)g_partTables,
            g_partNoTables ? " (!! NOT FOUND where they should be: the counters don't wait for the partner)" : "",
            (long)g_partSnap[0], (long)g_partSnap[1], (long)g_partOn, (long)g_partOff, (long)g_partMeOn,
            (long)g_partMeOff, (long)g_partCb, (long)g_partSent, (long)g_partFaults);
}
