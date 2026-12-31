#pragma once
// The items that the game places at random, the same in both games. They don't lie in a level from the start: a spot
// draws one from the level's pool when its area says so, and by itself each game would draw its own.
//
// A spot is a node of the type GCIP_WorldPickup, which the engine makes for every placement of the prefab of that name
// (Archetypes\Gameplay). It has {item u32 (0: none), u16 1, u16 quantity} at ent+0x24. Its trigger (VA 0x5CD430) draws
// (0x5CCD90), spawns (0x5CD390) and writes a record {spot, item, quantity} into a list of the GC manager, which the
// game saves. A taken one moves to the list of the collected spots.
// Whoever's game gets to a spot first draws, and the host says who that was. The client's trigger is held and the host
// is asked: it names what it has there, or says "yours", and then its own later trigger takes the client's draw.
// Without an answer the client draws by itself after 3 s. The host's own draws go over at once, and are taken over as
// soon as the spot is loaded there. If the two ever hold different items (a draw while the link was down), both stay,
// and the taking is shared all the same.
//
// The hook on the trigger runs in the script, the engine thread (EngineTick) makes the engine calls, the main loop
// sends and prints. The table's lock is held for a few reads and writes only. coop.ini relay_spots = 0 on either
// machine switches this off for both.
#include "world/items.h"

#define RVA_SPOT_TRIGGER 0x1CD430 // VA 0x5CD430 __thiscall(ent + 0x14, ctx, unk) ret 8; al = 1 always
// VA 0x5CD390 __thiscall(ent, ctx) ret 4: spawns the prop of ent's item; al = whether it knows that item
#define RVA_SPOT_SPAWN 0x1CD390
#define RVA_SPOT_NOITEM 0xEF3044 // VA 0x12F3044: the item id that means none
// VA 0x794BC0 __thiscall(gc, const u64* spot, item, quantity) ret 12: adds a record, unless the spot has one
#define RVA_GC_RECORD 0x394BC0
// VA 0x794C40 __thiscall(gc, const u64* spot) ret 4: moves the spot's record to the collected ones
#define RVA_GC_TAKE 0x394C40
// VA 0x786E10 __thiscall(gc, const u64* spot) ret 4 -> the spot's record {u64 spot, u32 item, u16 quantity}, or 0
#define RVA_GC_FIND 0x386E10
#define RVA_GC_TAKEN 0x386E60 // VA 0x786E60 __thiscall(gc, const u64* spot) ret 4: al = collected
#define RVA_PICK_MGR 0x12F0DE8 // VA 0x16F0DE8: pointer to the pickup manager (0x400 slots of 0x9C bytes from +0x3C)
#define RVA_PICK_REMOVE 0x3A2B30 // VA 0x7A2B30 __thiscall(PM, holder**) ret 4: removes a spawned pickup (request 35)
// VA 0x7A3080 __thiscall(PM, holder** out, const u64* source) ret 8: a spot's live pickup, with a reference added
#define RVA_PICK_FIND 0x3A3080
#define OFF_MAIN_GC 0xA0
// Records: a pointer to 14-byte entries {u64 spot, u32 item, u16 quantity}, their count at +4 (VA 0x786E10, 0x794BC0)
#define OFF_GC_RECORDS 0x4578
#define OFF_GC_COLLECTED 0x5580 // The collected spots: a pointer to u64s, their count at +4 (VA 0x786E60)
// The type of a spot's node (the prefab's id, not that of the type's name), and its trigger pin
static const uint32_t kTypeSpot = 0x758A8A77u, kSpotPinTrig = 0xD9D0CA29u;
enum : uint8_t
{
    SP_UNKNOWN = 0,
    SP_ITEM,
    SP_TAKEN,
    SP_NONE,
    SP_ASK,
    SP_YOURS
}; // The state of an entry. The last two are only sent: the client asks, the host answers "undecided here, you draw"
#pragma pack(push, 1)
struct SpotEnt
{
    uint64_t h;
    uint32_t item;
    uint16_t qty;
    uint8_t st, pad;
};
struct SpotMsg
{
    NetHdr h;
    uint32_t lvHash;
    uint8_t n, pad[3];
    SpotEnt e[40];
};
#pragma pack(pop)
static_assert(sizeof(SpotEnt) == 16, "an entry is 16 bytes");

struct SpotRec
{
    uint64_t h;
    uint8_t mine, theirs, out, tries;
    bool freeDraw, applied;
    uint32_t item, tItem;
    uint16_t qty, tQty;
    DWORD heldMs, resMs, tryMs, noneMs;
}; // mine, theirs: its state in the two games; out: the state to send; noneMs: when this game's draw last gave nothing
#define SPOT_MAX 1200 // The game's own two lists hold 512 each
static SpotRec g_spot[SPOT_MAX];
static int g_spotN = 0;
static long g_spotLv = -1;
static volatile long g_spotLock = 0;
static DWORD(WINAPI* g_spClock)() = &GetTickCount; // A pointer, so that a test can put its own clock in
static volatile long g_spKept = 0, g_spDrawn = 0, g_spAdopted = 0, g_spHeld = 0, g_spLate = 0, g_spNone = 0,
                     g_spTook = 0, g_spGone = 0, g_spMarked = 0, g_spDiffer = 0, g_spSent = 0, g_spRecv = 0,
                     g_spOther = 0, g_spFull = 0, g_spFaults = 0, g_spNoSpawn = 0;
static inline bool SpotsOn()
{
    return g_spotsCfg && g_partnerSpotsOn && ItemsOn();
}
static void SpotLock()
{
    while (InterlockedExchange(&g_spotLock, 1)) YieldProcessor();
}
static void SpotUnlock()
{
    InterlockedExchange(&g_spotLock, 0);
}
static SpotRec* SpotFind(uint64_t h, bool add) // Under the lock
{
    if (g_spotLv != g_levelVer)
    {
        g_spotLv = g_levelVer;
        g_spotN = 0;
    } // The first call in a new level empties the table
    for (int i = 0; i < g_spotN; i++)
        if (g_spot[i].h == h) return &g_spot[i];
    if (!add || !h) return nullptr;
    if (g_spotN >= SPOT_MAX)
    {
        InterlockedIncrement(&g_spFull);
        return nullptr;
    }
    SpotRec* r = &g_spot[g_spotN++];
    memset(r, 0, sizeof(*r));
    r->h = h;
    return r;
}

// ---- the engine's calls (pointers, so that a test can put its own in) ----
typedef uint32_t(__fastcall* tSpotTrig)(uintptr_t iface, void* edx, uintptr_t ctx, uintptr_t unk);
typedef uint32_t(__fastcall* tSpotSpawn)(uintptr_t ent, void* edx, uintptr_t ctx);
typedef void(__fastcall* tGcRecord)(uintptr_t gc, void* edx, const uint64_t* spot, uint32_t item, uint32_t qty);
typedef void(__fastcall* tGcTake)(uintptr_t gc, void* edx, const uint64_t* spot);
typedef uintptr_t(__fastcall* tGcFind)(uintptr_t gc, void* edx, const uint64_t* spot);
typedef uint32_t(__fastcall* tGcTaken)(uintptr_t gc, void* edx, const uint64_t* spot);
typedef void(__fastcall* tPickRemove)(uintptr_t pm, void* edx, uintptr_t* holder);
typedef uintptr_t(__fastcall* tPickFind)(uintptr_t pm, void* edx, uintptr_t* out, const uint64_t* source);
struct SpotFns
{
    tSpotSpawn spawn;
    tGcRecord record;
    tGcTake take;
    tGcFind find;
    tGcTaken taken;
    tPickRemove remove;
    tPickFind live;
    int (*pin)(uint64_t, uint32_t, float);
    uintptr_t (*node)(uint64_t, uint32_t);
    bool (*send)(const void*, int);
    bool (*peer)();
};
static SpotFns g_spf = {};
static tSpotTrig oSpotTrig = nullptr;
static uintptr_t SpotGc()
{
    uintptr_t m = 0, gc = 0;
    return SafeRead(g_base + RVA_MAIN, &m) && m && SafeRead(m + OFF_MAIN_GC, &gc) ? gc : 0;
}
static uintptr_t SpotPm()
{
    uintptr_t pm = 0;
    return SafeRead(g_base + RVA_PICK_MGR, &pm) && pm >= 0x10000 ? pm : 0;
}

// ---- what a trigger does ----
enum SpotAct
{
    SA_PASS,
    SA_DRAW,
    SA_ADOPT,
    SA_TAKE,
    SA_NOTHING
}; // PASS: only the original, DRAW: and send its result, ADOPT: the partner's item, TAKE: mark it taken, NOTHING: wait
static bool SpotTogether() // Any thread: is there a partner to ask or to wait for, in this level or on the way into it?
{
    return SpotsOn() && g_spf.peer() && g_partner.seen && MsAge(g_partner.lastMs, g_spClock()) < 15000 &&
           !PartnerOver() && !_stricmp(g_partner.level, g_levelName) &&
           (g_partner.inLevel || g_partner.stage == STAGE_LOADING || g_partner.stage == STAGE_LINE);
}
// What this game's trigger of a spot has to do. as: a copy of the entry, for SA_ADOPT and SA_TAKE
static SpotAct SpotTriggered(uint64_t h, bool together, DWORD now, SpotRec* as)
{
    SpotAct a = SA_DRAW;
    bool held = false;
    SpotLock();
    if (SpotRec* r = SpotFind(h, true))
    {
        if (r->mine == SP_ITEM || r->mine == SP_TAKEN)
            a = SA_PASS;
        else if (r->theirs == SP_TAKEN)
        {
            a = SA_TAKE;
            r->mine = SP_TAKEN;
            r->heldMs = 0;
        }
        else if (r->theirs == SP_ITEM)
        {
            a = SA_ADOPT;
            r->mine = SP_ITEM;
            r->item = r->tItem;
            r->qty = r->tQty;
            r->heldMs = 0;
        }
        else if (r->freeDraw || !together)
        {
            r->freeDraw = false;
            r->heldMs = 0;
        }
        else if (!g_isHost && r->theirs == SP_NONE)
        {
            r->theirs = SP_UNKNOWN;
            r->mine = SP_NONE;
            a = SA_NOTHING;
        } // The host's draw gave nothing this time
        else if (!g_isHost || (r->resMs && MsAge(r->resMs, now) < 5000))
        {
            if (!r->heldMs)
            {
                r->heldMs = now;
                held = true;
            }
            if (!g_isHost) r->out = SP_ASK;
            a = SA_NOTHING;
        }
        *as = *r;
    }
    SpotUnlock();
    if (held) InterlockedIncrement(&g_spHeld);
    return a;
}
static void SpotDrawn(uint64_t h, uint8_t st, uint32_t item, uint16_t qty) // This game's own draw is done
{
    SpotLock();
    if (SpotRec* r = SpotFind(h, true))
    {
        r->mine = st;
        r->item = item;
        r->qty = qty;
        r->out = st;
        r->resMs = 0;
        r->noneMs = st == SP_NONE ? g_spClock() | 1 : 0;
    }
    SpotUnlock();
    InterlockedIncrement(st == SP_ITEM ? &g_spDrawn : &g_spNone);
}
// The hook on a spot's trigger. It runs on the script's thread, so there is no I/O in it
static uint32_t __fastcall hSpotTrig(uintptr_t iface, void* edx, uintptr_t ctx, uintptr_t unk)
{
    if (!SpotsOn()) return oSpotTrig(iface, edx, ctx, unk);
    const uintptr_t ent = iface - 0x14;
    uint64_t h = 0;
    uint32_t none = 0, item = 0;
    __try
    {
        h = NodeHandle(ent);
        item = *reinterpret_cast<const uint32_t*>(ent + 0x24);
        none = *reinterpret_cast<const uint32_t*>(g_base + RVA_SPOT_NOITEM);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        h = 0;
    }
    const uintptr_t gc = SpotGc();
    if (!h || !gc || item != none || (g_spf.taken(gc, nullptr, &h) & 0xFF))
        return oSpotTrig(iface, edx, ctx, unk); // It has its item, or had it: that is the game's own business
    if (const uintptr_t rec = g_spf.find(gc, nullptr, &h))
    {
        // No item yet, but a record: the partner's, written in while this area wasn't loaded (SpotsTick) or as it
        // began. The game reads a record only when a spot starts, and would draw another item.
        bool ok = false;
        __try
        {
            memcpy(reinterpret_cast<void*>(ent + 0x24), reinterpret_cast<const void*>(rec + 8), 4);
            *reinterpret_cast<uint16_t*>(ent + 0x28) = 1;
            memcpy(reinterpret_cast<void*>(ent + 0x2A), reinterpret_cast<const void*>(rec + 12), 2);
            ok = (g_spf.spawn(ent, nullptr, ctx) & 0xFF) != 0;
            if (!ok) *reinterpret_cast<uint32_t*>(ent + 0x24) = none;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            InterlockedIncrement(&g_spFaults);
        }
        InterlockedIncrement(ok ? &g_spAdopted : &g_spNoSpawn);
        return 1;
    }
    SpotRec e = {};
    const SpotAct a = SpotTriggered(h, SpotTogether(), g_spClock() | 1, &e);
    if (a == SA_NOTHING) return 1;
    if (a == SA_TAKE)
    {
        __try
        {
            g_spf.record(gc, nullptr, &h, e.tItem ? e.tItem : 1, 1);
            g_spf.take(gc, nullptr, &h);
            InterlockedIncrement(&g_spMarked);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            InterlockedIncrement(&g_spFaults);
        }
        return 1;
    }
    if (a == SA_ADOPT)
    {
        bool ok = false;
        __try
        {
            *reinterpret_cast<uint32_t*>(ent + 0x24) = e.item;
            *reinterpret_cast<uint16_t*>(ent + 0x28) = 1;
            *reinterpret_cast<uint16_t*>(ent + 0x2A) = e.qty;
            ok = (g_spf.spawn(ent, nullptr, ctx) & 0xFF) != 0;
            if (ok)
                g_spf.record(gc, nullptr, &h, e.item, e.qty);
            else
                *reinterpret_cast<uint32_t*>(ent + 0x24) = none;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            InterlockedIncrement(&g_spFaults);
        }
        InterlockedIncrement(ok ? &g_spAdopted : &g_spNoSpawn);
        return 1;
    }
    const uint32_t rc = oSpotTrig(iface, edx, ctx, unk);
    if (a == SA_DRAW)
    {
        uint32_t it = none;
        uint16_t q = 0;
        __try
        {
            it = *reinterpret_cast<const uint32_t*>(ent + 0x24);
            q = *reinterpret_cast<const uint16_t*>(ent + 0x2A);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            it = none;
        }
        SpotDrawn(h, it != none ? SP_ITEM : SP_NONE, it != none ? it : 0, q);
    }
    return rc;
}
// ---- the engine thread ----
// What spawned a taken item. item: {the id of pickup_common's `item`, its instance}. 0 if it was placed in the level
static uint64_t SpotOfItem(uint64_t item)
{
    const uintptr_t pm = SpotPm();
    const uint32_t inst = (uint32_t)(item >> 32);
    if (!pm || !inst) return 0;
    static uint8_t s[0x400 * 0x9C];
    if (!SafeCopy(pm + 0x3C, s, sizeof(s))) return 0; // s is static: engine thread only
    // The slot of an item taken just now has already lost its mark 4 (0x87 became 0x88), but still names its spot
    uint64_t going = 0;
    for (int i = 0; i < 0x400; i++)
    {
        const uint8_t* e = s + i * 0x9C;
        uint32_t k;
        uint64_t src;
        memcpy(&k, e + 0x5C, 4);
        if (k != inst) continue;
        memcpy(&src, e + 0x68, 8);
        if (src && (e[0x96] & 4)) return src;
        if (src) going = src;
    }
    return going;
}
// Called by ItemsTick (items.h): this player took something. True: it was a spawned item. If the pickup manager has a
// source for the item, that is its spot, and the other game removes its own. A spawned item never goes the way of the
// placed pickups, even with this module switched off.
static bool SpotsOnTake(uint64_t item)
{
    const uint64_t src = SpotOfItem(item);
    if (!src) return false;
    if (!g_spotsCfg || !g_spf.node(src, kTypeSpot))
        return true; // From another spawner, such as a keycard's: each player takes their own
    SpotLock();
    if (SpotRec* r = SpotFind(src, true))
    {
        r->mine = SP_TAKEN;
        r->out = SP_TAKEN;
        r->applied = true;
        r->heldMs = 0;
    }
    SpotUnlock();
    InterlockedIncrement(&g_spTook);
    return true;
}
// Removes the spot's item, if one lies there, as PickupSpawner.despawn does it: the spot, the list, the prompt and the
// prop follow.
static bool SpotRemoveLive(uint64_t h)
{
    const uintptr_t pm = SpotPm();
    uintptr_t ho = 0;
    bool was = false;
    if (!pm) return false;
    LPCRITICAL_SECTION cs = reinterpret_cast<LPCRITICAL_SECTION>(g_base + RVA_SCRIPT_LOCK);
    EnterCriticalSection(cs);
    __try
    {
        const uint64_t src = h;
        g_spf.live(pm, nullptr, &ho, &src);
        if (ho)
        {
            was = true;
            g_spf.remove(pm, nullptr, &ho);
            HolderRelease(&ho);
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_spFaults);
    }
    LeaveCriticalSection(cs);
    return was;
}
// The partner took it, so this game's item goes too: it is removed, or its spot is marked as collected if the area
// isn't loaded. True: done, or it can't be done.
static bool SpotMarkTaken(const SpotRec& e)
{
    if (SpotRemoveLive(e.h))
    {
        InterlockedIncrement(&g_spGone);
        return false;
    } // Looked at again in a second: the prop, its spot and the list follow by themselves
    const uintptr_t gc = SpotGc();
    if (!gc) return false;
    LPCRITICAL_SECTION cs = reinterpret_cast<LPCRITICAL_SECTION>(g_base + RVA_SCRIPT_LOCK);
    EnterCriticalSection(cs);
    __try
    {
        if (!(g_spf.taken(gc, nullptr, &e.h) & 0xFF))
        {
            if (!g_spf.find(gc, nullptr, &e.h))
                g_spf.record(gc, nullptr, &e.h, e.tItem ? e.tItem : e.item ? e.item : 1, 1);
            g_spf.take(gc, nullptr, &e.h);
            InterlockedIncrement(&g_spMarked);
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_spFaults);
    }
    LeaveCriticalSection(cs);
    return true;
}
// Engine thread: what this game has at a spot unknown to the table (a Continue put it back). r: a copy of the entry
static void SpotKnow(SpotRec& r)
{
    const uintptr_t gc = SpotGc();
    if (!gc) return;
    LPCRITICAL_SECTION cs = reinterpret_cast<LPCRITICAL_SECTION>(g_base + RVA_SCRIPT_LOCK);
    EnterCriticalSection(cs);
    __try
    {
        if (g_spf.taken(gc, nullptr, &r.h) & 0xFF)
            r.mine = SP_TAKEN;
        else if (const uintptr_t rec = g_spf.find(gc, nullptr, &r.h))
        {
            r.mine = SP_ITEM;
            memcpy(&r.item, reinterpret_cast<const void*>(rec + 8), 4);
            memcpy(&r.qty, reinterpret_cast<const void*>(rec + 12), 2);
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_spFaults);
    }
    LeaveCriticalSection(cs);
}
#define SPOT_IN 2048 // More than a whole table: the game's own two lists, sent when the link comes up
struct SpotIn
{
    SpotEnt e;
    long lv, rl;
};
static SpotIn g_spIn[SPOT_IN];
// The partner's entries, from the main loop to the engine thread, each with the level and the load of it that it is for
static volatile long g_spInHead = 0, g_spInTail = 0;
static void SpotTake(const SpotEnt& e, DWORD now) // One entry from the partner
{
    InterlockedIncrement(&g_spRecv);
    if (e.st == SP_ASK)
    { // The client asks what is there
        if (!g_isHost) return;
        SpotRec c = {};
        c.h = e.h;
        SpotLock();
        if (const SpotRec* r = SpotFind(e.h, true)) c = *r;
        SpotUnlock();
        if (c.mine == SP_UNKNOWN) SpotKnow(c);
        SpotLock();
        if (SpotRec* r = SpotFind(e.h, true))
        {
            if (r->mine == SP_UNKNOWN && c.mine)
            {
                r->mine = c.mine;
                r->item = c.item;
                r->qty = c.qty;
            }
            // There was nothing a while ago: the game would draw again at this point, so the client does
            const bool open =
                r->mine == SP_UNKNOWN || (r->mine == SP_NONE && !(r->noneMs && MsAge(r->noneMs, now) < 5000));
            if (open)
            {
                r->mine = SP_UNKNOWN;
                r->resMs = now;
                r->out = SP_YOURS;
            }
            else
                r->out = r->mine;
        }
        SpotUnlock();
        return;
    }
    SpotLock();
    if (SpotRec* r = SpotFind(e.h, true))
    {
        if (e.st == SP_TAKEN)
        {
            r->theirs = SP_TAKEN;
            if (r->mine == SP_TAKEN) r->applied = true;
            r->tryMs = 0;
            r->tries = 0;
        }
        else if (r->theirs != SP_TAKEN && (e.st != SP_YOURS || (r->heldMs && !r->theirs)))
        {
            r->theirs = e.st;
            if (e.st == SP_ITEM)
            {
                r->tItem = e.item;
                r->tQty = e.qty;
                if (r->mine == SP_NONE) r->mine = SP_UNKNOWN;
                r->tryMs = 0;
                r->tries = 0;
            }
            if (e.st == SP_ITEM && r->mine == SP_ITEM && (r->item != e.item || r->qty != e.qty))
                InterlockedIncrement(&g_spDiffer);
        }
    }
    SpotUnlock();
}
// Since when the two games' own lists are to be compared (0: done). The two players' saves can be up to two minutes
// apart (saves.h), so what one of them took in between is in one save only.
static DWORD g_spAll = 0;
// Engine thread: puts everything the game itself holds into the table and sends it to the partner. There, "taken" goes
// before "it lies here".
static void SpotsAll()
{
    struct Own
    {
        uint64_t h;
        uint32_t item;
        uint16_t qty;
        uint8_t st;
    };
    static Own s_o[0x400];
    int n = 0;
    const uintptr_t gc = SpotGc();
    LPCRITICAL_SECTION cs = reinterpret_cast<LPCRITICAL_SECTION>(g_base + RVA_SCRIPT_LOCK);
    EnterCriticalSection(cs);
    __try
    {
        if (gc)
            for (int k = 0; k < 2; k++)
            {
                const uintptr_t at = gc + (k ? OFF_GC_COLLECTED : OFF_GC_RECORDS),
                                a = *reinterpret_cast<const uintptr_t*>(at);
                uint32_t m = *reinterpret_cast<const uint32_t*>(at + 4);
                if (a < 0x10000 || m > 0x200) continue;
                for (uint32_t i = 0; i < m; i++)
                {
                    Own& o = s_o[n++];
                    o = {};
                    const uintptr_t e = a + i * (k ? 8 : 14);
                    memcpy(&o.h, reinterpret_cast<const void*>(e), 8);
                    o.st = k ? SP_TAKEN : SP_ITEM;
                    if (!k)
                    {
                        memcpy(&o.item, reinterpret_cast<const void*>(e + 8), 4);
                        memcpy(&o.qty, reinterpret_cast<const void*>(e + 12), 2);
                    }
                }
            }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_spFaults);
    }
    LeaveCriticalSection(cs);
    SpotLock();
    for (int i = 0; i < n; i++)
        if (SpotRec* r = SpotFind(s_o[i].h, true))
        {
            if (r->mine == SP_TAKEN)
            {
                r->out = SP_TAKEN;
                continue;
            }
            r->mine = r->out = s_o[i].st;
            if (s_o[i].st == SP_ITEM)
            {
                r->item = s_o[i].item;
                r->qty = s_o[i].qty;
            }
            r->heldMs = 0;
        }
    SpotUnlock();
}
// Called by ItemsTick (items.h): this level was loaded again (a Continue). In a new level the table starts over by
// itself (SpotFind).
static void SpotsReset()
{
    const DWORD now = g_spClock();
    SpotLock();
    int n = 0; // Kept: a wait that the new world's script began a moment ago, before this was noticed
    for (int i = 0; i < g_spotN; i++)
        if (g_spot[i].heldMs && MsAge(g_spot[i].heldMs, now) < 5000)
        {
            SpotRec r = {};
            r.h = g_spot[i].h;
            r.heldMs = g_spot[i].heldMs;
            r.out = g_isHost ? 0 : SP_ASK;
            g_spot[n++] = r;
        }
    g_spotN = n;
    SpotUnlock();
    g_spAll = now | 1;
}
static bool g_spLink = false;
static DWORD g_spUp = 0, g_spRun = 0;
static void SpotsTick(bool link) // Engine thread, after ItemsTick. link: the partner is in this level, both alive
{
    const DWORD now = g_spClock() | 1;
    if (link && !g_spLink)
    { // Everything goes out again, and what is still to be asked: the partner's game may be a new one
        g_spUp = g_spAll = now;
        SpotLock();
        if (g_spotLv == g_levelVer)
            for (int i = 0; i < g_spotN; i++)
            {
                SpotRec& r = g_spot[i];
                if (r.mine)
                    r.out = r.mine;
                else if (r.heldMs && !g_isHost)
                    r.out = SP_ASK;
            }
        SpotUnlock();
    }
    g_spLink = link;
    while (link && g_spInTail != g_spInHead)
    {
        const SpotIn in = g_spIn[g_spInTail & (SPOT_IN - 1)];
        MemoryBarrier();
        g_spInTail++;
        if (in.lv == g_levelVer && in.rl == g_itemReload) SpotTake(in.e, now);
    }
    if (g_spRun && MsAge(g_spRun, now) < 100) return;
    g_spRun = now;
    if (link && g_spAll && MsAge(g_spAll, now) >= 1000)
    {
        g_spAll = 0;
        SpotsAll();
    } // After a second the script has begun, and the saved lists are in
    for (int i = 0;; i++)
    {
        SpotRec e;
        SpotLock();
        const bool in = g_spotLv == g_levelVer && i < g_spotN;
        if (in) e = g_spot[i];
        SpotUnlock();
        if (!in) break;
        enum
        {
            NOTHING,
            PLACE,
            TAKE,
            NONE,
            DRAW
        } act = NOTHING;
        // For an area that isn't loaded yet: every second, after ten tries every 5 s
        const bool due = !e.tryMs || MsAge(e.tryMs, now) >= (e.tries < 10 ? 1000 : 5000);
        if (e.theirs == SP_TAKEN)
        {
            if (!e.applied && (e.heldMs || due)) act = TAKE;
        }
        else if (e.theirs == SP_ITEM)
        {
            if (!e.mine && (e.heldMs || due)) act = PLACE;
        }
        else if (e.heldMs)
        {
            const long held = MsAge(e.heldMs, now), up = link ? MsAge(g_spUp, now) : 0;
            const long most = g_isHost ? 5000 : 3000;
            if (e.theirs == SP_NONE)
                act = NONE;
            else if (e.theirs == SP_YOURS || (held > most && up > most) || held > 12000)
                act = DRAW;
        }
        if (act == NOTHING) continue;
        if (!e.mine)
        { // What does the game itself have there? (A Continue may have put it back.)
            SpotRec k = e;
            SpotKnow(k);
            if (k.mine)
            {
                SpotLock();
                if (SpotRec* r = SpotFind(e.h, false))
                {
                    r->mine = k.mine;
                    r->item = k.item;
                    r->qty = k.qty;
                    r->heldMs = 0;
                    r->out = k.mine;
                }
                SpotUnlock();
                if (act == PLACE && k.mine == SP_ITEM && (k.item != e.tItem || k.qty != e.tQty))
                    InterlockedIncrement(&g_spDiffer);
                if (act != TAKE) continue;
                e = k;
            }
        }
        uint8_t mine = 0;
        bool done = false, fire = false;
        switch (act)
        {
        case TAKE:
            done = SpotMarkTaken(e);
            mine = SP_TAKEN;
            break;
        case NONE: mine = SP_NONE; break;
        case PLACE: // The partner's item
            if (g_spf.node(e.h, kTypeSpot))
                fire = true; // The hook puts it there, because the spawn needs the trigger's own context
            else if (const uintptr_t gc = SpotGc())
            { // Not loaded: it goes into the saved record, which the spot reads when it starts
                LPCRITICAL_SECTION cs = reinterpret_cast<LPCRITICAL_SECTION>(g_base + RVA_SCRIPT_LOCK);
                EnterCriticalSection(cs);
                __try
                {
                    g_spf.record(gc, nullptr, &e.h, e.tItem, e.tQty);
                    mine = SP_ITEM;
                    InterlockedIncrement(&g_spKept);
                }
                __except (EXCEPTION_EXECUTE_HANDLER)
                {
                    InterlockedIncrement(&g_spFaults);
                }
                LeaveCriticalSection(cs);
            }
            break;
        default: // DRAW: this game draws by itself
            if (e.theirs != SP_YOURS) InterlockedIncrement(&g_spLate);
            fire = true;
            break;
        }
        SpotLock();
        if (SpotRec* r = SpotFind(e.h, false))
        {
            r->heldMs = 0;
            r->tryMs = now;
            if (r->tries < 255) r->tries++;
            if (done) r->applied = true;
            if (mine)
            {
                r->mine = mine;
                if (act == PLACE)
                {
                    r->item = e.tItem;
                    r->qty = e.tQty;
                }
            }
            if (act == NONE || act == DRAW) r->theirs = SP_UNKNOWN;
            if (act == DRAW) r->freeDraw = true;
        }
        SpotUnlock();
        if (fire) g_spf.pin(e.h, kSpotPinTrig, 0.0f);
    }
}

// ---- the main loop ----
static void SpotsOnPacket(const unsigned char* p, int n)
{
    if (n < (int)offsetof(SpotMsg, e))
    {
        InterlockedIncrement(&g_netShort);
        return;
    }
    SpotMsg m;
    memset(&m, 0, sizeof(m));
    memcpy(&m, p, n < (int)sizeof(m) ? n : (int)sizeof(m));
    if (m.n > 40 || n < (int)(offsetof(SpotMsg, e) + m.n * sizeof(SpotEnt)))
    {
        InterlockedIncrement(&g_netShort);
        return;
    }
    if (m.lvHash != FollowLevelHash())
    {
        InterlockedIncrement(&g_spOther);
        return;
    }
    for (int i = 0; i < m.n; i++)
    {
        if (!m.e[i].h || m.e[i].st < SP_ITEM || m.e[i].st > SP_YOURS) continue;
        const long h = g_spInHead;
        if (h - g_spInTail >= SPOT_IN)
        {
            InterlockedIncrement(&g_spFull);
            return;
        }
        g_spIn[h & (SPOT_IN - 1)] = {m.e[i], g_levelVer, g_itemReload};
        MemoryBarrier();
        g_spInHead = h + 1;
    }
}
static void SpotsPump(bool link) // link: the same as in ItemsPump
{
    if (!link || !SpotsOn()) return;
    SpotMsg m;
    memset(&m, 0, sizeof(m));
    uint8_t was[40];
    int at[40];
    SpotLock();
    if (g_spotLv == g_levelVer)
        for (int i = 0; i < g_spotN && m.n < 40; i++)
        {
            SpotRec& r = g_spot[i];
            if (!r.out) continue;
            at[m.n] = i;
            was[m.n] = r.out;
            SpotEnt& e = m.e[m.n++];
            e.h = r.h;
            e.st = r.out;
            e.item = r.item;
            e.qty = r.qty;
            r.out = 0;
        }
    SpotUnlock();
    if (!m.n) return;
    NetHeader(m.h, NK_SPOT);
    m.lvHash = FollowLevelHash();
    if (g_spf.send(&m, (int)(offsetof(SpotMsg, e) + m.n * sizeof(SpotEnt))))
    {
        InterlockedExchangeAdd(&g_spSent, m.n);
        return;
    }
    SpotLock();
    for (int k = 0; k < m.n; k++)
        if (at[k] < g_spotN && g_spot[at[k]].h == m.e[k].h && !g_spot[at[k]].out) g_spot[at[k]].out = was[k];
    SpotUnlock(); // Not taken by the link: sent again next time
}
static void SpotsStatsLine() // Part of the statistics logged every 30 s
{
    if (!(g_spDrawn | g_spAdopted | g_spKept | g_spTook | g_spRecv | g_spHeld)) return;
    printf(
        "[spot] random items: drawn here %ld (nothing %ld), the partner's taken over %ld (kept for an area not loaded %ld, could not be placed %ld) | held for the partner's word %ld, drawn without it %ld, different in the two games %ld | you took %ld, the partner's gone here %ld, marked for later %ld | entries sent %ld, received %ld (another level %ld), no room %ld, faults %ld%s\n",
        (long)g_spDrawn, (long)g_spNone, (long)g_spAdopted, (long)g_spKept, (long)g_spNoSpawn, (long)g_spHeld,
        (long)g_spLate, (long)g_spDiffer, (long)g_spTook, (long)g_spGone, (long)g_spMarked, (long)g_spSent,
        (long)g_spRecv, (long)g_spOther, (long)g_spFull, (long)g_spFaults,
        SpotsOn() ? "" : " | OFF between the two machines (relay_spots or relay_items is 0 on one of them)");
}
static bool InstallSpots(GameBase base)
{
    const auto fn = [&](uintptr_t rva) { return base + rva; };
    // The first bytes of each function, compared before anything is hooked:
    // pT  VA 0x5CD430 at +5: sub esp,8; push ebx; mov ebx,[eax+A0h]; push esi; push edi; mov edi,ecx
    // pS  VA 0x5CD390: sub esp,38h; push esi; mov esi,ecx; mov eax,[esi+24h]
    // pR  VA 0x794BC0: push esi; mov esi,ecx; cmp dword [esi+457Ch],200h
    // pK  VA 0x794C40: push esi; push edi; mov edi,[esp+0Ch]; push edi
    // pF  VA 0x786E10: push ebx; push ebp; push esi; mov esi,[ecx+457Ch]
    // pC  VA 0x786E60: push ebx; push esi; mov esi,[ecx+5584h]
    // pX  VA 0x7A2B30: mov eax,[esp+4]; mov eax,[eax]; sub esp,8; push esi; mov esi,ecx; test eax,eax
    // pL  VA 0x7A3080: push ecx; lea eax,[ecx+0D2h]
    static const unsigned char pT[] = {
        0x83, 0xEC, 0x08, 0x53, 0x8B, 0x98, 0xA0, 0x00, 0x00, 0x00, 0x56, 0x57, 0x8B, 0xF9};
    static const unsigned char pS[] = {0x83, 0xEC, 0x38, 0x56, 0x8B, 0xF1, 0x8B, 0x46, 0x24};
    static const unsigned char pR[] = {0x56, 0x8B, 0xF1, 0x81, 0xBE, 0x7C, 0x45, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00};
    static const unsigned char pK[] = {0x56, 0x57, 0x8B, 0x7C, 0x24, 0x0C, 0x57};
    static const unsigned char pF[] = {0x53, 0x55, 0x56, 0x8B, 0xB1, 0x7C, 0x45, 0x00, 0x00};
    static const unsigned char pC[] = {0x53, 0x56, 0x8B, 0xB1, 0x84, 0x55, 0x00, 0x00};
    static const unsigned char pX[] = {
        0x8B, 0x44, 0x24, 0x04, 0x8B, 0x00, 0x83, 0xEC, 0x08, 0x56, 0x8B, 0xF1, 0x85, 0xC0};
    static const unsigned char pL[] = {0x51, 0x8D, 0x81, 0xD2, 0x00, 0x00, 0x00};
    const uintptr_t t = fn(RVA_SPOT_TRIGGER);
    if (!BytesAt(t + 5, pT, sizeof(pT)) || !BytesAt(fn(RVA_SPOT_SPAWN), pS, sizeof(pS)) ||
        !BytesAt(fn(RVA_GC_RECORD), pR, sizeof(pR)) || !BytesAt(fn(RVA_GC_TAKE), pK, sizeof(pK)) ||
        !BytesAt(fn(RVA_GC_FIND), pF, sizeof(pF)) || !BytesAt(fn(RVA_GC_TAKEN), pC, sizeof(pC)) ||
        !BytesAt(fn(RVA_PICK_REMOVE), pX, sizeof(pX)) || !BytesAt(fn(RVA_PICK_FIND), pL, sizeof(pL)))
        return false;
    g_spf = {reinterpret_cast<tSpotSpawn>(fn(RVA_SPOT_SPAWN)), reinterpret_cast<tGcRecord>(fn(RVA_GC_RECORD)),
        reinterpret_cast<tGcTake>(fn(RVA_GC_TAKE)), reinterpret_cast<tGcFind>(fn(RVA_GC_FIND)),
        reinterpret_cast<tGcTaken>(fn(RVA_GC_TAKEN)), reinterpret_cast<tPickRemove>(fn(RVA_PICK_REMOVE)),
        reinterpret_cast<tPickFind>(fn(RVA_PICK_FIND)), &PinDeliver, &NodeOfHandle, &cooplink::SendReliable,
        &cooplink::HasPeer};
    return MH_CreateHook(reinterpret_cast<LPVOID>(t), reinterpret_cast<LPVOID>(&hSpotTrig),
               reinterpret_cast<LPVOID*>(&oSpotTrig)) == MH_OK &&
           MH_EnableHook(reinterpret_cast<LPVOID>(t)) == MH_OK;
}
