#pragma once
// Doors, vents and lockers take notice of the partner's body.
//
// A door opens for the characters that its sensor reports by a message (send_message, VA 0x930640). The engine drops a
// message whose source names no entity of the level, and the partner's handle names none (chars.h). So there are four
// parts, with node ids that are the same in all 19 levels:
// 1. A script Character entity stands in for the partner's body, with a handle of its own. The partner's handle still
// names nothing, for the scripts that must not react to the partner (scares, traps, CMD_Die, despawn volumes).
// 2. The partner's body at a door's sensor is reported with the stand-in as the source. The door's own rules decide
// then: its class filter, its lock, its wait for the area behind it, its closing.
// 3. Each machine tells the other which doors its player is at, and the door there gets the same report.
// 4. A floor vent or low vent door that the partner opens by its prompt opens here too, and their locker's events are
// played here.
// Lifts, trains and the tunnels' emergency exits (484 doors) are left out: the car may be elsewhere in this game.
//
// The hooks (any thread) only read and fill a ring, the engine thread (DoorsTick) owns the tables and makes every call
// into the engine, the main loop sends, receives and prints. coop.ini relay_doors = 0: off (parts 3 and 4 need it on at
// both machines).
#include "core/pins.h"
#include "core/entity.h"
#include "partner/partner.h"
#include "net/session.h"
#include "partner/props.h" // The hook on the save

// ---- what the levels hold (each id belongs to one composite, the same in all 19 levels) ----
struct DoorKind
{
    uint32_t door, sensor;
    const char* name;
    uint32_t opener, openPin;
}; // sensor 0: a prompt opens it, through the pin openPin of its part opener
static const uint32_t kPinRequestOpen = 0x8DA169A3u, kPinTrigger = 0xD9D0CA29u;
static const DoorKind kDoorKinds[] = {
    {0x11C160BDu, 0x240F37FBu, "an automatic door", 0, 0}, // Door_Package, AutomaticDoorSensor (627 in 17 levels)
    {0xA048A126u, 0x5091D87Au, "a vent's iris", 0, 0}, // vent_y075 (95 in 13 levels)
    {0x7DE6A461u, 0xC8C8C666u, "a maintenance tunnel's door", 0, 0}, // Radiactive_Tunnel_Maintenance_Door (4, TECH_RND)
    // Door_floor_vent_logic (43 in 10 levels). Its LogicGate_4 passes force_open on only if the vent isn't open already
    // and the story doesn't hold it shut (is_forced)
    {0xA8318D65u, 0, "a floor vent", 0xACAA2F2Fu, kPinTrigger},
    // Door_Sml_Low_Vent (12 in 2 levels). The opener is the door itself, because that is what its prompt calls
    {0xDAA7C5B0u, 0, "a low vent door", 0xDAA7C5B0u, kPinRequestOpen},
};
// GlobalEventMonitor_2 of Hiding_Door (287 in 13 levels) and of Hiding_Trolley (69 in 9 levels)
static const uint32_t kLockerDoor = 0xFFA58379u, kLockerTrolley = 0x63527A4Du;
// Their prompts (UI_Icon_1, UI_Icon_2): event 2 disables them, events 1 and 3 enable them
static const uint32_t kLockerDoorIcon = 0x5DC33E3Eu, kLockerTrolleyIcon = 0x61B51D78u;
// Coop_DoorKill, a node of the co-op script: the door as the Alien opens it, seen by the player who watches
static const uint32_t kLockerDoorKill = 0x387EFED4u;
static const uint32_t kTypeDoorNode = 0xAF6549BBu, kTypeCharacterEnt = 0xC561798Au, kTypeBox = 0x51BE8134u,
                      kTypeUiIcon = 0x5669DD46u;
static const uint32_t ENT_ENABLED = 0x80u; // At +4 of any node. `enable` sets it, `disable` clears it, a save keeps it
enum : uint32_t
{
    DOOR_ST_OPEN = 0x20,
    DOOR_ST_LOCKED = 0x200,
    DOOR_ST_OPENING = 0x10000,
    DOOR_ST_WAIT = 0x40000
}; // The state bits at a door node's +4
static const DoorKind* DoorKindOf(uint32_t own)
{
    for (const DoorKind& k : kDoorKinds)
        if (k.door == own) return &k;
    return nullptr;
}
static inline uint64_t DoorSibling(uint64_t h, uint32_t own)
{
    return (h & 0xFFFFFFFF00000000ull) | own;
} // Another entity of the same placement
// The one door of these 781 whose opening takes the player along: the ending's, BSP_TORRENS Door_SML_6. Its
// started_opening starts ANIM_PlayerFinalScene 0.6 s later, wherever this player stands. It is locked until its button
// is pressed, and the co-op script unlocks it here too when the partner presses it (Door_Mechanism, button_is_pushed).
// From then on the partner's message or the partner's body would open it, so neither ever does: only this player's own
// walk up to it. (In Mission 1 the same door is forced open from the start.)
// Its instance id, folded (entity.h) from Door_Package_1 C26866C0, Door_SML_6 6602E638, Torrens_1 8FEA9155,
// ENVIRONMENT_Torrens_1 58D1D945 and the root 4AF05BFE. No other door of the 19 levels has it
static const uint32_t kEndingDoor = 0xF1B028BAu;
static inline bool DoorIsEnding(uint64_t node)
{
    return (uint32_t)(node >> 32) == kEndingDoor;
}

// ---- 1. the stand-in entity ----
//
// One script Character entity, built by the engine's own constructor in our memory and registered nowhere. Its handle
// (kHerDoorHandle) resolves to its holder through the lookup hook in partner.h. It finds the partner's body as a
// level's own Character entity does, by a weak pointer: +0xE4 the character, +0xE8 its serial.
#define RVA_CHRENT_CTOR 0x0903F0 // VA 0x4903F0 __thiscall(this, its composite's holder by value, own id, type) ret 0xC
// The constructor of the script's Character entity (0xF4 bytes) allocates and registers nothing, only a count of live
// entities goes up. In the game only the entity's factory calls it (VA 0x4B5040).
alignas(16) static uint8_t g_herEnt[0x100];
typedef void*(__fastcall* tChrEntCtor)(void* self, void* edx, uintptr_t parent, uint32_t own, uint32_t type);
// relay_doors is on, the constructor has the expected bytes, the lookup and send_message are hooked (set at install)
static bool g_herEntCfg = false;
// 1: made, -1: a fault, -2: its fields aren't as expected, -3: this player's own entity isn't there yet (tried again)
static volatile int g_herEntRc = 0;
static int g_herEntTries = 0; // How often the constructor was called, five times at most
static void HerEntityBuild() // Engine thread: made once, as soon as this machine's player is in a level
{
    static DWORD s_next = 0;
    const DWORD now = GetTickCount();
    if (g_herEntReady || !g_herEntCfg || g_herEntTries >= 5 || (s_next && (int32_t)(now - s_next) < 0)) return;
    s_next = (now + 2000) | 1;
    const uint64_t me = BusMe();
    const uintptr_t mgr = PinMgr();
    if (!me || !mgr || !g_localChr) return;
    LPCRITICAL_SECTION cs = reinterpret_cast<LPCRITICAL_SECTION>(g_base + RVA_SCRIPT_LOCK);
    EnterCriticalSection(cs);
    uintptr_t h = 0, vt = 0;
    int rc = -3;
    __try
    {
        // Resolves this player's own entity, to take the vtable from a holder of the engine's
        reinterpret_cast<tResolve>(g_base + RVA_RESOLVE)(reinterpret_cast<void*>(mgr), nullptr, &h, &me);
        if (h)
        {
            g_herEntTries++;
            vt = *reinterpret_cast<const uintptr_t*>(h);
            memset(g_herEnt, 0, sizeof(g_herEnt));
            reinterpret_cast<tChrEntCtor>(g_base + RVA_CHRENT_CTOR)(
                g_herEnt, nullptr, 0, (uint32_t)kHerDoorHandle, kTypeCharacterEnt);
            const uint32_t* const w = reinterpret_cast<const uint32_t*>(g_herEnt);
            rc = w[0] && !w[2] && w[4] == kTypeCharacterEnt && !w[0xE4 / 4] &&
                         NodeHandle(reinterpret_cast<uintptr_t>(g_herEnt)) == kHerDoorHandle
                     ? 1
                     : -2;
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        rc = -1;
    }
    __try
    {
        HolderRelease(&h);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    if (rc == 1)
    {
        // Bit 28 says that it is initialised. The casts (VA 0x932CC0) and the event queue (VA 0x9264F0) ask for it
        *reinterpret_cast<uint32_t*>(g_herEnt + 4) |= 0x10000000u;
        g_herHolder.vt = vt;
        g_herHolder.refs = 0x40000000;
        g_herHolder.size = 0;
        g_herHolder.obj = reinterpret_cast<uintptr_t>(g_herEnt); // refs is so high that no release is ever the last
        MemoryBarrier();
        g_herEntReady = true;
    }
    LeaveCriticalSection(cs);
    g_herEntRc = rc;
}
static void HerEntityPoint() // Engine thread, every tick: points the stand-in at the partner's body
{
    if (!g_herEntReady) return;
    static uint32_t s_chr = 0, s_ser = 0;
    const uint32_t chr = (uint32_t)g_partnerChr;
    uint32_t ser = 0;
    if (chr && !SafeCopy(chr + 0x50, &ser, 4)) return; // The serial a weak pointer is checked against (VA 0x491DE0)
    if (chr == s_chr && ser == s_ser) return;
    // VA 0x491DE0 reads the pointer three times, on any thread and without a lock, so it is never set back to 0. The
    // serial is made wrong instead, the way the engine's own weak pointers go stale: the entity is no character then,
    // and every filter refuses it.
    volatile uint32_t* const w = reinterpret_cast<volatile uint32_t*>(g_herEnt + 0xE4);
    w[1] = s_ser ^ 0x80000000u;
    MemoryBarrier();
    if (chr)
    {
        w[0] = chr;
        MemoryBarrier();
        w[1] = ser;
    }
    s_chr = chr;
    s_ser = ser;
}

// ---- the hooks' ring (any thread) ----
enum : uint8_t
{
    DE_SENSOR = 1,
    DE_OPENS,
    DE_LOCKER,
    DE_HER
}; // This player at a sensor, a door they opened by its prompt, their locker's event, the partner's body at a sensor
struct DoorEvt
{
    uint8_t what, n;
    uint32_t flag;
    uint64_t node;
    long lv;
};
#define DOOR_EVT_RING 64
static DoorEvt g_devt[DOOR_EVT_RING];
static volatile long g_devtHead = 0, g_devtTail = 0, g_devtLock = 0, g_devtFull = 0;
static void DoorEvtPut(const DoorEvt& e)
{
    while (InterlockedExchange(&g_devtLock, 1)) YieldProcessor();
    const long h = g_devtHead;
    if (h - g_devtTail < DOOR_EVT_RING)
    {
        g_devt[h & (DOOR_EVT_RING - 1)] = e;
        MemoryBarrier();
        g_devtHead = h + 1;
    }
    else
        InterlockedIncrement(&g_devtFull);
    InterlockedExchange(&g_devtLock, 0);
}
// The doors the partner is at, by their instance ids (the high half of a handle). The engine thread writes them, the
// hook reads them
static volatile long g_dAtInst[8] = {};
static volatile long g_dHerIn = 0, g_dHerOut = 0, g_dHerKept = 0, g_dNotMine = 0;
// Called by the send_message hook (weapons.h), any thread. Returns true if the message goes on with the stand-in as its
// source: the partner's body enters or leaves a door's sensor.
static bool DoorsHerMsg(const void* target, const void* source, uint32_t kind)
{
    if (!g_herEntReady) return false;
    uint64_t s = 0, t = 0;
    __try
    {
        s = *static_cast<const uint64_t*>(source);
        if (s != kPartnerHandle) return false;
        t = *static_cast<const uint64_t*>(target);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
    bool hit = false;
    for (const DoorKind& k : kDoorKinds)
        if (k.sensor && k.sensor == (uint32_t)t) hit = true;
    if (!hit || DoorIsEnding(t)) return false;
    const bool in = (kind & 0x1000000u) != 0;
    bool kept = false;
    // An exit while the partner's machine still says they are at this door is kept back: DoorHerGone sends it later
    if (!in)
        for (int i = 0; i < 8; i++)
            if ((uint32_t)g_dAtInst[i] == (uint32_t)(t >> 32)) kept = true;
    InterlockedIncrement(in ? &g_dHerIn : kept ? &g_dHerKept : &g_dHerOut);
    DoorEvt e = {};
    e.what = DE_HER;
    e.n = in ? 1 : kept ? 2 : 0;
    e.node = t;
    e.lv = g_levelVer;
    DoorEvtPut(e);
    return !kept;
}
// Called by the call_triggers hook (follow.h), on any thread. It only reads, and fills a slot of the ring
static void DoorsOnFire(const uintptr_t* entity, uint32_t pin, const uintptr_t* trig)
{
    int at = -1;
    for (int i = 0; i < N_DOOR_PINS && at < 0; i++)
        if (kDoorPins[i] == pin) at = i;
    if (at < 0) return;
    uintptr_t ho = 0, nat = 0;
    uint32_t own = 0;
    if (!SafeRead(reinterpret_cast<uintptr_t>(entity), &ho) || ho < 0x10000 || !SafeRead(ho + 0xC, &nat) ||
        nat < 0x10000 || !SafeCopy(nat + 0xC, &own, 4) || !own)
        return;
    DoorEvt e = {};
    e.lv = g_levelVer;
    if (at >= 2)
    { // A locker's monitor listens only in the locker that this player uses
        if (own != kLockerDoor && own != kLockerTrolley) return;
        e.what = DE_LOCKER;
        e.n = kDoorPinEvent[at];
    }
    else
    {
        const DoorKind* k = nullptr;
        for (const DoorKind& d : kDoorKinds)
            if (at == 0 ? own == d.sensor : own == d.door && !d.sensor) k = &d;
        if (!k) return;
        e.what = at == 0 ? DE_SENSOR : DE_OPENS;
    }
    uintptr_t ctx = 0, ins = 0;
    if (trig && SafeRead(reinterpret_cast<uintptr_t>(trig), &ctx) && ctx >= 0x10000)
    {
        SafeCopy(ctx + 0x20, &e.flag, 4);
        SafeRead(ctx + 8, &ins);
    }
    if (e.what != DE_LOCKER)
    {
        const uint64_t me = BusMe();
        if (!me || ins < 0x10000 || HandleObjHandle(ins) != me)
        {
            if (e.what == DE_OPENS) InterlockedIncrement(&g_dNotMine);
            return;
        }
    } // Only what this machine's player did
    e.node = NodeHandle(nat);
    if (e.node) DoorEvtPut(e);
}

// ---- between the main loop and the engine thread ----
enum : uint8_t
{
    DM_AT = 1,
    DM_LEFT,
    DM_OPENS,
    DM_LOCKER
};
#pragma pack(push, 1)
struct DoorMsg
{
    NetHdr h;
    uint32_t lvHash;
    uint8_t what, n;
    uint16_t pad;
    uint32_t flag;
    uint64_t node;
}; // n: the door is open there (DM_AT), the event's number (DM_LOCKER). node: the door, or the locker's monitor
#pragma pack(pop)
#define DOOR_IO_RING 64
static DoorMsg g_din[DOOR_IO_RING];
static volatile long g_dinHead = 0, g_dinTail = 0, g_dinFull = 0;
enum : uint8_t
{
    DL_SEND = 1,
    DL_READY,
    DL_HER,
    DL_AT,
    DL_OPENS,
    DL_LOCKER
};
enum : uint8_t
{
    DH_OPEN = 1,
    DH_OPENS,
    DH_LOCKED,
    DH_WAITS,
    DH_NOTHERE,
    DH_FAILED
}; // How the door stands in this game
struct DoorOut
{
    uint8_t what, n, here;
    uint32_t flag;
    uint64_t node;
    long lv;
};
static DoorOut g_dout[DOOR_IO_RING];
static volatile long g_doutHead = 0, g_doutTail = 0, g_doutFull = 0;
static void DoorOutPut(uint8_t what, uint8_t n, uint8_t here, uint32_t flag, uint64_t node) // Engine thread only
{
    const long h = g_doutHead;
    if (h - g_doutTail >= DOOR_IO_RING)
    {
        InterlockedIncrement(&g_doutFull);
        return;
    }
    g_dout[h & (DOOR_IO_RING - 1)] = {what, n, here, flag, node, g_levelVer};
    MemoryBarrier();
    g_doutHead = h + 1;
}
static void DoorSend(uint8_t msg, uint8_t n, uint32_t flag, uint64_t node)
{
    DoorOutPut(DL_SEND, n, msg, flag, node);
}

// ---- the engine thread ----
// Set by the main loop: the partner is in this level, relay_doors is on at both machines, neither player is dead
static volatile bool g_doorsLink = false;
static volatile long g_dAtN = 0, g_dSetOff = 0, g_dPassed = 0, g_dNotHere = 0, g_dPromptN = 0, g_dOpened = 0,
                     g_dAlready = 0, g_dLockN = 0, g_dFireFail = 0, g_dSwept = 0, g_dTwice = 0;
// Is h in a door's list of who is at it? node+0x14 -> {+8 the count, +0xC the handles}, as the door's own evaluation
// reads it (VA 0x93D5A0, 0x93D7E0)
static bool DoorListHas(uintptr_t nat, uint64_t h)
{
    uintptr_t list = 0, items = 0;
    uint32_t n = 0;
    if (!h || !SafeRead(nat + 0x14, &list) || list < 0x10000 || !SafeCopy(list + 8, &n, 4) ||
        !SafeRead(list + 0xC, &items) || items < 0x10000 || n > 256)
        return false;
    for (uint32_t i = 0; i < n; i++)
    {
        uint64_t v = 0;
        if (!SafeCopy(items + i * 8, &v, 8)) return false;
        if (v == h) return true;
    }
    return false;
}
// ---- this player at a door: the partner's machine is told while they are in its list, again every 3 s ----
struct DoorMine
{
    uint64_t door;
    bool sentIn, sentOpen;
    DWORD lastSent, outMs;
};
static DoorMine g_dMine[8];
static int g_dMineN = 0;
static void DoorsMineTick(DWORD now, bool on)
{
    for (int i = 0; i < g_dMineN;)
    {
        DoorMine& m = g_dMine[i];
        const uintptr_t nat = NodeOfHandle(m.door, kTypeDoorNode);
        uint32_t st = 0;
        const bool in = nat && SafeCopy(nat + 4, &st, 4) && DoorListHas(nat, BusMe()),
                   open = in && (st & (DOOR_ST_OPEN | DOOR_ST_OPENING)) != 0;
        if (!on) m.sentIn = m.sentOpen = false; // Told again when the link is back
        if (in)
        {
            m.outMs = 0;
            if (on && (!m.sentIn || open != m.sentOpen || now - m.lastSent >= 3000))
            {
                DoorSend(DM_AT, open ? 1 : 0, 0, m.door);
                m.sentIn = true;
                m.sentOpen = open;
                m.lastSent = now;
            }
        }
        else
        {
            if (m.sentIn)
            {
                DoorSend(DM_LEFT, 0, 0, m.door);
                m.sentIn = m.sentOpen = false;
            }
            if (!m.outMs)
                m.outMs = now | 1;
            else if (MsAge(m.outMs, now) >= 2000)
            {
                g_dMine[i] = g_dMine[--g_dMineN];
                continue;
            }
        }
        i++;
    }
}
// ---- the partner at a door ----
//
// The door's own sensor gets the message that physics sends, from the stand-in, also where physics has no body to
// report (the partner's body is held in a vent, or lags behind). Until the door is fully open here the body follows the
// partner's exact path, as on a ladder (g_dPass, partner.h).
//
// A door that is locked, unpowered or waits for an area in this game is never forced, the body passes through it. It
// may have been shut behind this player, its area may not be loaded, its lock is this player's own to open (a keycard,
// a hack, the sign-in of Mission 1), and a story door's started_opening runs this player's script.
struct DoorHers
{
    uint64_t door;
    bool open, said;
    DWORD last, openMs;
};
static DoorHers g_dHers[8];
static int g_dHersN = 0;
struct DoorWas
{
    uint64_t door;
    bool body;
}; // body: the partner's body is in its sensor, as physics last reported
static DoorWas g_dWas[16];
static int g_dWasN = 0, g_dWasAt = 0; // The last 16 doors the partner was at, by their message or by their body
static DoorWas* DoorWasOf(uint64_t door)
{
    for (int i = 0; i < g_dWasN; i++)
        if (g_dWas[i].door == door) return &g_dWas[i];
    LPCRITICAL_SECTION cs = reinterpret_cast<LPCRITICAL_SECTION>(g_base + RVA_SCRIPT_LOCK);
    EnterCriticalSection(cs); // A save reads them, on any thread (DoorsAroundSave)
    DoorWas* const w = &g_dWas[g_dWasN < 16 ? g_dWasN++ : (g_dWasAt++ & 15)];
    *w = {door, false};
    LeaveCriticalSection(cs);
    return w;
}
static void DoorsAtPublish()
{
    for (int i = 0; i < 8; i++) g_dAtInst[i] = i < g_dHersN ? (long)(uint32_t)(g_dHers[i].door >> 32) : 0;
}
// The stand-in walks into the door's sensor, or out of it: the message that physics sends (VA 0x7F1E50 and 0x7F1F60: no
// data, no delay). The script gets it at its next update.
static void DoorHerFire(uint64_t door, const DoorKind* k, bool in)
{
    if (in && DoorIsEnding(door)) return;
    const uintptr_t mgr = PinMgr();
    uint32_t phase = 2;
    // Physics doesn't send it either while phase == 2 or while the world stands still. It is tried again later
    if (!mgr || !g_herEntReady || !oSendMsg || !SafeCopy(mgr + 0xB8, &phase, 4) || phase == 2 || WorldStands()) return;
    uint64_t sensor = DoorSibling(door, k->sensor), her = kHerDoorHandle;
    bool ok = false;
    if (in)
    {
        const uintptr_t sn = NodeOfHandle(sensor, kTypeBox);
        uint32_t fl = 0;
        if (!sn || !SafeCopy(sn + 4, &fl, 4) || !(fl & ENT_ENABLED)) return;
    } // A sensor that the story switched off notices nobody (two scenes do that)
    __try
    {
        oSendMsg(reinterpret_cast<void*>(mgr), nullptr, &sensor, &her, in ? 0x1000000u : 0x2000000u, 0, nullptr, 0.0);
        ok = true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    if (!ok)
        InterlockedIncrement(&g_dFireFail);
    else if (in)
        InterlockedIncrement(&g_dSetOff);
}
// The partner left the door. Their body may still be in the sensor (it is a moment behind, and a vent's iris shuts at
// once): then the body's own exit does it.
static void DoorHerGone(int i)
{
    const DoorHers h = g_dHers[i];
    g_dHers[i] = g_dHers[--g_dHersN];
    DoorsAtPublish();
    if (g_partnerChr && DoorWasOf(h.door)->body) return;
    if (const DoorKind* k = DoorKindOf((uint32_t)h.door)) DoorHerFire(h.door, k, false);
}
// Every 2 s: a door that still lists the stand-in, with neither the partner nor their body there (after a reload, or
// with the body gone), gets its exit. A door's list is saved with the game, so it would stand open from then on.
static void DoorsJanitor()
{
    for (int i = 0; i < g_dWasN; i++)
    {
        const DoorWas& w = g_dWas[i];
        if (w.body && g_partnerChr) continue;
        bool at = false;
        for (int j = 0; j < g_dHersN; j++)
            if (g_dHers[j].door == w.door) at = true;
        const DoorKind* k = at ? nullptr : DoorKindOf((uint32_t)w.door);
        const uintptr_t nat = k ? NodeOfHandle(w.door, kTypeDoorNode) : 0;
        if (nat && DoorListHas(nat, kHerDoorHandle))
        {
            DoorHerFire(w.door, k, false);
            InterlockedIncrement(&g_dSwept);
        }
    }
}
static uint8_t DoorHere(uint64_t door, uint32_t* st) // How the door stands in this game (DH_*)
{
    const uintptr_t nat = NodeOfHandle(door, kTypeDoorNode);
    *st = 0;
    if (!nat || !SafeCopy(nat + 4, st, 4)) return DH_NOTHERE;
    return (*st & DOOR_ST_OPEN)      ? DH_OPEN
           : (*st & DOOR_ST_OPENING) ? DH_OPENS
           : (*st & DOOR_ST_LOCKED)  ? DH_LOCKED
                                     : DH_WAITS;
}
static void DoorHerAt(uint64_t door, bool open, DWORD now)
{
    const DoorKind* k = DoorKindOf((uint32_t)door);
    if (!k || !k->sensor) return;
    int at = -1;
    for (int i = 0; i < g_dHersN; i++)
        if (g_dHers[i].door == door) at = i;
    if (at < 0)
    {
        if (g_dHersN >= 8) DoorHerGone(0);
        at = g_dHersN++;
        g_dHers[at] = {door, false, false, now, 0};
        DoorsAtPublish();
        InterlockedIncrement(&g_dAtN);
        DoorWasOf(door);
    }
    if (open && !g_dHers[at].open) g_dHers[at].openMs = now;
    g_dHers[at].open = open;
    g_dHers[at].last = now;
    const uintptr_t nat = NodeOfHandle(door, kTypeDoorNode);
    if (!nat)
    {
        InterlockedIncrement(&g_dNotHere);
        return;
    } // Its area isn't loaded here. The partner's machine tells it again in 3 s
    if (!DoorListHas(nat, kHerDoorHandle)) DoorHerFire(door, k, true);
}
static float g_dPromptAt[3] = {0, 0, 0};
static DWORD g_dPromptMs = 0; // Where and when the partner opened a floor vent or a low vent door
// Until a door that the partner goes through is open here too, their body follows their exact path (g_dPass,
// partner.h). The same within 3 m of a floor vent or low vent door they opened, for 15 s at most: no animation carries
// a player through a floor vent, they drop 1.3 m through the hole, crouched.
static void DoorsHersTick(DWORD now)
{
    bool pass = false;
    if (g_dPromptMs)
    {
        BodyNow bn;
        float d2 = 0.0f;
        if (MsAge(g_dPromptMs, now) > 15000 || !BodyNowRead(COPY_PARTNER, &bn))
            g_dPromptMs = 0;
        else
        {
            for (int j = 0; j < 3; j++) d2 += (bn.s.pos[j] - g_dPromptAt[j]) * (bn.s.pos[j] - g_dPromptAt[j]);
            if (d2 < 9.0f)
                pass = true;
            else
                g_dPromptMs = 0;
        }
    }
    for (int i = 0; i < g_dHersN;)
    {
        DoorHers& h = g_dHers[i];
        if (now - h.last > 10000)
        {
            DoorHerGone(i);
            continue;
        } // Nothing for 10 s, though it is told every 3 s
        if (h.open)
        {
            uint32_t st = 0;
            const uint8_t here = DoorHere(h.door, &st);
            if (here != DH_OPEN && here != DH_NOTHERE) pass = true;
            if (!h.said && (here == DH_OPEN || ((here == DH_LOCKED || here == DH_WAITS) && now - h.openMs > 700)))
            { // A door that is told to open starts within a few frames: after 0.7 s it counts as shut here
                h.said = true;
                if (here != DH_OPEN) InterlockedIncrement(&g_dPassed);
                DoorOutPut(DL_AT, 0, here, st, h.door);
            }
        }
        i++;
    }
    g_dPass = pass;
}
// ---- what a prompt opened, and the lockers ----
//
// A floor vent or low vent door that the partner opens is opened here by the step its own prompt takes (kDoorKinds), so
// a floor vent that the story holds shut stays shut. The levels' own scripts shut them again.
//
// The events of the monitor of a locker the partner uses (in, out, kicked open, torn open) are played on the same
// locker here. Its prompt is off meanwhile.
static void DoorPromptOpen(uint64_t door)
{
    const DoorKind* k = DoorKindOf((uint32_t)door);
    if (!k || k->sensor || !k->opener) return; // A door with a sensor is never forced
    uint32_t st = 0;
    uint8_t here = DoorHere(door, &st);
    InterlockedIncrement(&g_dPromptN);
    {
        BodyNow bn;
        if (BodyNowRead(COPY_PARTNER, &bn))
        {
            memcpy(g_dPromptAt, bn.s.pos, 12);
            g_dPromptMs = GetTickCount() | 1;
        }
    }
    if (here == DH_NOTHERE)
        InterlockedIncrement(&g_dNotHere);
    else if (here == DH_OPEN || here == DH_OPENS)
        InterlockedIncrement(&g_dAlready); // The co-op script's shared step came first
    else
    {
        const int rc = PinDeliver(DoorSibling(door, k->opener), k->openPin);
        here = rc == 1 ? (uint8_t)DH_OPENS : (uint8_t)DH_FAILED;
        if (rc == 1) InterlockedIncrement(&g_dOpened);
    }
    DoorOutPut(DL_OPENS, 0, here, st, door);
}
static uint64_t g_dLocker = 0; // The monitor of the partner's locker. Written under the script lock: a save reads it
static uint64_t g_dMyLocker = 0; // The monitor of the locker that this player is in (engine thread)
static int g_dLockerDone = 0;
// The event (its number) and when: the host's enemy opened the partner's locker, and hides.h played it here already.
// The partner's message of the same is skipped
static DWORD g_dLockerDoneMs = 0;
static void DoorLockerIs(uint64_t node)
{
    LPCRITICAL_SECTION cs = reinterpret_cast<LPCRITICAL_SECTION>(g_base + RVA_SCRIPT_LOCK);
    EnterCriticalSection(cs);
    g_dLocker = node;
    LeaveCriticalSection(cs);
}
static struct
{
    uintptr_t icon;
    int n;
    struct
    {
        uintptr_t list;
        uint32_t n;
    } in[16];
} g_dSv = {};
static volatile long g_dSvIcons = 0, g_dSvLists = 0;
// Called by the hook on the entity manager's save (props.h), before it and after it, with the script lock held and
// inside a __try. What this machine does to the level for the partner must not be saved: in the save the prompt of the
// partner's locker is on, and no door lists the stand-in.
static void DoorsAroundSave(bool before)
{
    if (!before)
    {
        if (g_dSv.icon) *reinterpret_cast<uint32_t*>(g_dSv.icon + 4) &= ~ENT_ENABLED;
        for (int i = 0; i < g_dSv.n; i++)
        {
            const uintptr_t l = g_dSv.in[i].list;
            const uint32_t n = g_dSv.in[i].n; // Nothing else touched the list: the stand-in goes back at its end
            (*reinterpret_cast<uint64_t**>(l + 0xC))[n - 1] = kHerDoorHandle;
            *reinterpret_cast<uint32_t*>(l + 8) = n;
        }
        g_dSv.icon = 0;
        g_dSv.n = 0;
        return;
    }
    g_dSv.icon = 0;
    g_dSv.n = 0;
    if (g_dLocker)
    {
        const uintptr_t ic = NodeOfHandle(
            DoorSibling(g_dLocker, (uint32_t)g_dLocker == kLockerDoor ? kLockerDoorIcon : kLockerTrolleyIcon),
            kTypeUiIcon);
        if (ic && !(*reinterpret_cast<const uint32_t*>(ic + 4) & ENT_ENABLED))
        {
            *reinterpret_cast<uint32_t*>(ic + 4) |= ENT_ENABLED;
            g_dSv.icon = ic;
            InterlockedIncrement(&g_dSvIcons);
        }
    }
    for (int i = 0; i < g_dWasN; i++)
    {
        const uintptr_t nat = NodeOfHandle(g_dWas[i].door, kTypeDoorNode);
        if (!nat || !DoorListHas(nat, kHerDoorHandle)) continue;
        const uintptr_t l = *reinterpret_cast<const uintptr_t*>(nat + 0x14);
        const uint32_t n = *reinterpret_cast<const uint32_t*>(l + 8);
        uint64_t* const v = *reinterpret_cast<uint64_t**>(l + 0xC);
        for (uint32_t k = 0; k < n; k++)
            if (v[k] == kHerDoorHandle)
            {
                v[k] = v[n - 1];
                *reinterpret_cast<uint32_t*>(l + 8) = n - 1;
                g_dSv.in[g_dSv.n++] = {l, n};
                InterlockedIncrement(&g_dSvLists);
                break;
            }
    }
}
static volatile DWORD g_dLockerOutMs = 0; // When the partner left their last hiding place
#ifdef COOP_TEST
// For tests: HerInHiding() answers no, so that the partner's dead body becomes a ragdoll in a hiding place as well
extern "C" __declspec(dllexport) volatile long g_coopTestRag = 0;
#endif
static bool HerInHiding()
{
#ifdef COOP_TEST
    if (g_coopTestRag) return false;
#endif
    const DWORD out = g_dLockerOutMs;
    return g_dLocker || (out && MsAge(out, GetTickCount()) < 600); // Any thread (health.h asks)
}
static void DoorLocker(uint64_t node, int n, uint32_t flag)
{
    uint32_t pin = 0;
    for (int i = 2; i < N_DOOR_PINS; i++)
        if (kDoorPinEvent[i] == n) pin = kDoorPins[i];
    const uint32_t own = (uint32_t)node;
    const uintptr_t mgr = PinMgr();
    if (!pin || !mgr || (own != kLockerDoor && own != kLockerTrolley)) return;
    int rc = 0;
    // Both players were in the same one, and the partner leaves it: if that were played, the monitor would stop
    // listening to this player, and its prompt would come back in front of them.
    const bool shared = node == g_dMyLocker && (n == 1 || n == 3);
    if (shared)
        rc = 1;
    else if (own == kLockerDoor && n >= 11 && n <= 14)
        // The game's own animation would leave the door hanging in the air, seen from outside
        rc = PinDeliver(DoorSibling(node, kLockerDoorKill), 0x40F9CC50u /* apply_start */);
    // The monitor's own output, with the monitor itself as the instigator: nothing behind it asks for a character
    if (rc != 1) rc = FollowFire(mgr, node, 0, pin, flag);
    if (rc == 1)
        InterlockedIncrement(&g_dLockN);
    else
        InterlockedIncrement(rc == 0 ? &g_dNotHere : &g_dFireFail);
    if (n == 2)
        DoorLockerIs(node);
    else if (n == 1 || n == 3)
    {
        g_dLockerOutMs = GetTickCount() | 1;
        DoorLockerIs(0);
    }
    DoorOutPut(DL_LOCKER, (uint8_t)n,
        rc == 1   ? (uint8_t)DH_OPENS
        : rc == 0 ? (uint8_t)DH_NOTHERE
                  : (uint8_t)DH_FAILED,
        flag, node);
}
static void DoorsTick() // Engine thread, every frame, after ItemsTick
{
    HerEntityBuild();
    HerEntityPoint();
    {
        static bool s_said = false;
        if (!s_said && (g_herEntReady || g_herEntTries >= 5))
        {
            s_said = true;
            DoorOutPut(DL_READY, 0, 0, (uint32_t)g_herEntRc, 0);
        }
    }
    const DWORD now = GetTickCount();
    const bool on = g_doorsLink;
    {
        static uintptr_t s_body = 0;
        if (g_partnerChr != s_body)
        {
            s_body = g_partnerChr;
            for (int i = 0; i < g_dWasN; i++) g_dWas[i].body = false;
        }
    } // Another body: physics will report it anew
    { // Another level or a loaded save: this player is in no locker, as the game doesn't save in one
        static long s_wv = -1;
        if (WorldVer() != s_wv)
        {
            s_wv = WorldVer();
            g_dMyLocker = 0;
        }
    }
    static long s_lv = -1;
    if (g_levelVer != s_lv)
    {
        s_lv = g_levelVer;
        g_dMineN = 0;
        g_dHersN = 0;
        DoorsAtPublish();
        DoorLockerIs(0);
        g_dPass = false;
        g_dPromptMs = 0;
        g_dinTail = g_dinHead;
    } // Another level has other doors
    while (g_devtTail != g_devtHead)
    { // What the hooks saw
        const DoorEvt e = g_devt[g_devtTail & (DOOR_EVT_RING - 1)];
        MemoryBarrier();
        g_devtTail++;
        if (e.lv != g_levelVer) continue;
        if (e.what == DE_HER)
        {
            for (const DoorKind& k : kDoorKinds)
                if (k.sensor && k.sensor == (uint32_t)e.node) DoorWasOf(DoorSibling(e.node, k.door))->body = e.n == 1;
            if (e.n != 2) DoorOutPut(DL_HER, e.n, 0, 0, e.node);
            continue;
        }
        if (e.what == DE_SENSOR)
        {
            uint64_t door = 0;
            for (const DoorKind& k : kDoorKinds)
                if (k.sensor == (uint32_t)e.node) door = DoorSibling(e.node, k.door);
            bool known = !door;
            for (int i = 0; i < g_dMineN; i++)
                if (g_dMine[i].door == door) known = true;
            if (!known && g_dMineN < 8) g_dMine[g_dMineN++] = {door, false, false, 0, 0};
            continue;
        }
        if (e.what == DE_LOCKER)
        {
            if (e.n == 2)
                g_dMyLocker = e.node;
            else if (e.n == 1 || e.n == 3)
                g_dMyLocker = 0;
        }
        if (on)
        {
            if (e.what == DE_LOCKER)
            {
                // After each checkpoint loaded again the game's monitor says an event once more (2, 3, 4 times): a
                // repeat within 0.3 s is skipped
                static uint64_t s_node = 0;
                static int s_n = 0;
                static DWORD s_ms = 0;
                if (s_ms && e.node == s_node && e.n == s_n && MsAge(s_ms, now) < 300)
                {
                    InterlockedIncrement(&g_dTwice);
                    continue;
                }
                s_node = e.node;
                s_n = e.n;
                s_ms = now | 1;
            }
            DoorSend(e.what == DE_OPENS ? DM_OPENS : DM_LOCKER, e.n, e.flag, e.node);
        }
    }
    { // The link comes, or comes back, while this player is in a locker
        static bool s_on = false;
        if (on && !s_on && g_dMyLocker) DoorSend(DM_LOCKER, 2, 0x80000000u, g_dMyLocker);
        s_on = on;
    }
    static DWORD s_mine = 0;
    if (now - s_mine >= 50)
    {
        s_mine = now;
        DoorsMineTick(now, on);
    }
    static DWORD s_offMs = 0;
    if (on)
    {
        s_offMs = 0;
        while (g_dinTail != g_dinHead)
        { // The partner's messages
            const DoorMsg m = g_din[g_dinTail & (DOOR_IO_RING - 1)];
            MemoryBarrier();
            g_dinTail++;
            if (m.what == DM_AT)
                DoorHerAt(m.node, m.n != 0, now);
            else if (m.what == DM_LEFT)
            {
                for (int i = 0; i < g_dHersN; i++)
                    if (g_dHers[i].door == m.node)
                    {
                        DoorHerGone(i);
                        break;
                    }
            }
            else if (m.what == DM_OPENS)
                DoorPromptOpen(m.node);
            else if (m.what == DM_LOCKER)
            {
                if (g_dLockerDone == m.n && g_dLockerDoneMs && MsAge(g_dLockerDoneMs, now) < 4000)
                {
                    g_dLockerDone = 0;
                    continue;
                }
                DoorLocker(m.node, m.n, m.flag);
            }
        }
    }
    else
    {
        g_dinTail = g_dinHead;
        g_dPromptMs = 0;
        while (g_dHersN) DoorHerGone(0);
        if (g_dLocker)
        {
            if (!s_offMs)
                s_offMs = now | 1;
            else if (MsAge(s_offMs, now) >= 3000)
                DoorLocker(g_dLocker, 1, 0x80000000u);
        } // The partner is gone while hiding: after 3 s this game's locker can be used again
    }
    DoorsHersTick(now);
    static DWORD s_jan = 0;
    if (now - s_jan >= 2000)
    {
        s_jan = now;
        DoorsJanitor();
    }
}

// ---- the main loop ----
static volatile long g_dSent = 0, g_dRecv = 0, g_dOtherLevel = 0;
static void DoorsOnPacket(const unsigned char* p, int n)
{
    if (n < (int)sizeof(DoorMsg))
    {
        InterlockedIncrement(&g_netShort);
        return;
    }
    DoorMsg m;
    memcpy(&m, p, sizeof(m));
    if (!DoorsOn() || m.what < DM_AT || m.what > DM_LOCKER || !m.node) return;
    if (m.lvHash != FollowLevelHash())
    {
        InterlockedIncrement(&g_dOtherLevel);
        return;
    }
    const long h = g_dinHead;
    if (h - g_dinTail >= DOOR_IO_RING)
    {
        InterlockedIncrement(&g_dinFull);
        return;
    }
    g_din[h & (DOOR_IO_RING - 1)] = m;
    MemoryBarrier();
    g_dinHead = h + 1;
    InterlockedIncrement(&g_dRecv);
}
static const char* DoorName(uint32_t id)
{
    for (const DoorKind& k : kDoorKinds)
        if (id == k.door || (k.sensor && id == k.sensor)) return k.name;
    return id == kLockerDoor ? "a locker" : id == kLockerTrolley ? "a trolley" : "?";
}
static void DoorsPump(bool link)
{
    // The world of a machine whose player died is the old one until it has loaded again
    if (g_selfOver || PartnerOver()) link = false;
    g_doorsLink = link;
    while (g_doutTail != g_doutHead)
    {
        const DoorOut o = g_dout[g_doutTail & (DOOR_IO_RING - 1)];
        MemoryBarrier();
        g_doutTail++;
        if (o.what == DL_SEND)
        {
            if (!link || o.lv != g_levelVer) continue;
            DoorMsg m;
            memset(&m, 0, sizeof(m));
            NetHeader(m.h, NK_DOOR);
            m.lvHash = FollowLevelHash();
            m.what = o.here;
            m.n = o.n;
            m.flag = o.flag;
            m.node = o.node;
            if (cooplink::SendReliable(&m, sizeof(m))) InterlockedIncrement(&g_dSent);
            continue;
        }
        static int s_lines = 0;
        if (s_lines >= 60) continue; // Only the first 60 lines of a session, the statistics count the rest
        s_lines++;
        const char* const name = DoorName((uint32_t)o.node);
        const unsigned inst = (unsigned)(o.node >> 32);
        switch (o.what)
        {
        case DL_READY:
            printf(
                (int)o.flag == 1
                    ? "[doors] her stand-in entity is made: her body sets off the doors' sensors as any character does\n"
                    : "[doors] !! her stand-in entity wasn't made (%d): automatic doors don't open for her body\n",
                (int)o.flag);
            break;
        case DL_HER:
            printf("[doors] her body %s the sensor of %s (%08X)\n", o.n ? "walked into" : "left", name, inst);
            break;
        case DL_AT:
            printf("[doors] the partner goes through %s (%08X) -- %s (state %08X)\n", name, inst,
                o.here == DH_OPEN ? "open here too"
                : o.here == DH_LOCKED
                    ? "locked here: left shut, she passes through it"
                    : "shut here (the area behind it isn't in yet, or its own rules): she passes through it",
                (unsigned)o.flag);
            break;
        case DL_OPENS:
            printf("[doors] the partner opened %s (%08X) -- %s\n", name, inst,
                o.here == DH_OPENS     ? "opens here too"
                : o.here == DH_OPEN    ? "open here already"
                : o.here == DH_NOTHERE ? "its area isn't loaded here"
                                       : "!! its opening didn't go in");
            break;
        case DL_LOCKER:
            printf(
                "[doors] the partner's hiding place (%s %08X), event %d (1 out, 2 in, 5 leaving, 10-14 found) -- %s\n",
                name, inst, o.n,
                o.here == DH_OPENS     ? "played here"
                : o.here == DH_NOTHERE ? "its area isn't loaded here"
                                       : "!! didn't play here");
            break;
        }
    }
}
static void DoorsStatsLine() // Part of the statistics that are printed every 30 s
{
    if (!(g_dSent | g_dRecv | g_dHerIn | g_dHerOut)) return;
    printf(
        "[doors] sent %ld, came %ld (%ld for another level) | the partner at doors %ld: set off here %ld, passed shut %ld, not loaded %ld | prompts' doors %ld: opened %ld, open already %ld | lockers' events played %ld | "
        "her body at sensors: in %ld, out %ld (kept by the partner's word %ld), taken out of a list %ld | prompts' doors opened by others %ld | saves: prompts kept on %ld, her kept out of lists %ld | failed %ld, rings full %ld/%ld/%ld\n",
        (long)g_dSent, (long)g_dRecv, (long)g_dOtherLevel, (long)g_dAtN, (long)g_dSetOff, (long)g_dPassed,
        (long)g_dNotHere, (long)g_dPromptN, (long)g_dOpened, (long)g_dAlready, (long)g_dLockN, (long)g_dHerIn,
        (long)g_dHerOut, (long)g_dHerKept, (long)g_dSwept, (long)g_dNotMine, (long)g_dSvIcons, (long)g_dSvLists,
        (long)g_dFireFail, (long)g_devtFull, (long)g_dinFull, (long)g_doutFull);
}
// Returns bits: 1 the stand-in (parts 1 and 2), 2 the partner's doors (parts 3 and 4). Its only hook is the one on the
// save, shared with props.h
static int InstallDoors(GameBase base, bool cfg)
{
    static const unsigned char p0[] = {0x6A, 0xFF, 0x68}; // push -1; push <SEH handler, relocated: not compared>
    static const unsigned char p7[] = {0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x50, 0x64, 0x89, 0x25, 0x00, 0x00, 0x00,
        0x00, 0x51, 0x53, 0x56, 0x8B, 0xF1, 0x57};
    int r = 0;
    if (BytesAt(base + RVA_CHRENT_CTOR, p0, 3) && BytesAt(base + RVA_CHRENT_CTOR + 7, p7, sizeof(p7)) && oRefByHandle &&
        oSendMsg)
        r |= 1;
    if (FollowOutOk() && oPinDispatch) r |= 2;
    if (cfg && r == 3)
    {
        if (InstallSaveHook(base))
            g_saveDoors = &DoorsAroundSave;
        else
            printf(
                "[doors] !! the entity manager's save is NOT as disassembled: a save made while the partner hides or stands at a door keeps it that way\n");
    }
    g_herEntCfg = cfg && (r & 1);
    g_doorsCfg = cfg && r == 3;
    g_doorsOn = g_doorsCfg;
    return r;
}
