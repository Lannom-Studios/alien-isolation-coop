#pragma once
// Shared containers and placed pickups: a container that either player empties is empty for both, and an item belongs
// to whoever takes it. The ids used here are the same in every level.
//
// A container (Archetypes\Gameplay\Container_SCRIPT) draws its three items at its first use: UI_Icon_1.start ->
// LogicGate_11 -> AllocateGCItemsFromPool_1.trigger -> on_success -> UI_Container_1.start, which builds the menu. Each
// slot's item is in the container's own variables Item<N>_Name (a VariableString: a global string handle at node+0x20)
// and Item<N>_Quantity (a VariableInt). Whoever opens a container first draws, and the other game takes the contents
// over. A take empties the slot in both games, and while one player's menu shows a container, the other's copy is
// locked.
// A placed pickup (Required_Assets\Pickups\<type>) that one player takes is removed in the other game too, by the pins
// of its own type (pickup_table.h). The items that the game spawns at random are in spots.h.
//
// The hook on call_triggers (any thread) only reads and fills rings. The engine thread (EngineTick) owns the state and
// makes every engine call. The main loop sends, receives and prints. The menu's records are edited on the UI thread, in
// the menu's own tick. coop.ini relay_items = 0 on either machine switches all this off for both.
#include "core/pins.h"
#include "core/entity.h"
#include "world/pickup_table.h"

static const uint32_t kLootNameIds[3] = {0x9BB35234u, 0x796B5CBCu, 0x9B53A061u}; // Item1_Name .. Item3_Name
static const uint32_t kLootQtyIds[3] = {0x7B23E190u, 0x60682386u, 0xE5944C55u}; // Item1_Quantity .. Item3_Quantity
static const uint32_t kLootSlotIds[3] = {0x8632D8C4u, 0xAA373F92u, 0x228F3F30u}; // InventoryItem_1 .. 3
// The nodes UI_Container_1, UI_Icon_1 and AllocateGCItemsFromPool_1 of a container
static const uint32_t kLootUiContainer = 0xE10E7B26u, kLootUiIcon = 0xBB79D1EEu, kLootAllocate = 0xC30B5218u;
static const uint32_t kTypeVarString = 0x5531D897u, kTypeVarInt = 0x59F3BFA9u;
static const uint32_t kPinStarted = 0xFBB3171Du, kPinEmptied = 0x5D29C014u, kPinCollect = 0x95073106u,
                      kPinOnSuccess = 0xDE4F553Fu;
static const uint32_t kPinRefresh = 0xBCA62BDAu, kPinStart = 0x830C2104u, kPinLock = 0x6DBE6D4Au,
                      kPinUnlock = 0xA4E68887u, kPinRefreshed = 0xAAB30B8Fu;
// The nodes `item` and VariablePersistentPicupData (the game's spelling) of a pickup_common
static const uint32_t kPickupItemId = 0xF7A88FF5u, kPickupPersistId = 0xDB089630u;
// VA 0x84BBE0 __thiscall(ov, float) ret 4: the tick of the loot menu (pickupOverlay), slot 28 of its vtable 0x12FCA54
#define RVA_OV_TICK 0x44BBE0
// VA 0x5341A0 __thiscall(ov, const char* method, int) ret 8: calls ActionScript in the menu; takes the UI lock itself
#define RVA_OV_INVOKE_SI 0x1341A0
#define RVA_STR_TAKEANIM 0xEFE3BC // VA 0x12FE3BC: the engine's string "PlayTakeItemAnimFromIndex"

#pragma pack(push, 1)
struct LootSlotWire
{
    uint32_t nameHandle;
    int32_t qty;
    char name[40];
}; // nameHandle: 0 = empty. name: its text, so that the receiver can check the handle
struct LootMsg
{
    NetHdr h;
    uint8_t kind, slot, pad[2];
    uint64_t container;
    LootSlotWire slots[3];
}; // kind: 0 the contents, 1 a take, 2 the menu opened, 3 it closed
struct PickMsg
{
    NetHdr h;
    uint64_t parent, item;
}; // A taken pickup. item: its `item` node; parent: its pickup_common's placement {pickup's instance, placement's id}
#pragma pack(pop)
static volatile long g_itemGen = 1; // Goes up with a new level, which voids what was queued for the old one

// The random items (spots.h)
static bool SpotsOnTake(uint64_t item); // Engine thread: this player took something. True = it was spawned, not placed
static void SpotsReset(); // Engine thread: this level was loaded again

// ---- the hook on call_triggers (any thread, called very often: only reads and ring slots) ----
enum : uint8_t
{
    IE_STARTED = 1,
    IE_COLLECT,
    IE_EMPTIED,
    IE_PICKUP
};
struct ItemEvt
{
    uint8_t kind, slot;
    uint64_t h, parent;
    long gen;
};
#define ITEM_EVT_RING 64
static ItemEvt g_ievt[ITEM_EVT_RING];
static volatile long g_ievtHead = 0, g_ievtTail = 0, g_ievtLock = 0, g_ievtFull = 0;
static void ItemEvtPut(const ItemEvt& e)
{
    while (InterlockedExchange(&g_ievtLock, 1)) YieldProcessor();
    const long h = g_ievtHead;
    if (h - g_ievtTail < ITEM_EVT_RING)
    {
        g_ievt[h & (ITEM_EVT_RING - 1)] = e;
        MemoryBarrier();
        g_ievtHead = h + 1;
    }
    else
        InterlockedIncrement(&g_ievtFull);
    InterlockedExchange(&g_ievtLock, 0);
}
// The partner's contents for a container that isn't opened here yet. The engine thread stores them, and the hook takes
// them at the draw's on_success.
struct LootPend
{
    uint32_t inst;
    uint32_t name[3];
    int32_t qty[3];
};
static LootPend g_lootPend[64];
static int g_lootPendN = 0;
static LootPend g_lootFill[16];
static int g_lootFillN = 0; // Held draws, whose contents are written in at the next engine tick
static uint32_t g_lootPreApplied[32];
static int g_lootPreAppliedN = 0; // Containers that opened with the partner's contents
static volatile long g_lootPendLock = 0, g_itemHolds = 0;
static void LootPendLock()
{
    while (InterlockedExchange(&g_lootPendLock, 1)) YieldProcessor();
}
static void LootPendUnlock()
{
    InterlockedExchange(&g_lootPendLock, 0);
}
// The `refreshed` of InventoryItem_1 also starts UI_Container_1, the loot menu. (Container_SCRIPT links
// InventoryItem_1.refreshed to InventoryItem_2.refresh and to UI_Container_1.start, and the `refreshed` of
// InventoryItem_2 to InventoryItem_3.refresh.) So a refresh of slot 1 from here, on a container that the player's menu
// isn't on, would open the menu wherever the player is. The hook swallows that `refreshed`, one for each such refresh
// and within 3 s, and slot 2, which chains to slot 3, is refreshed directly. The refresh in LootFillTick is the one
// that has to open the menu (the player's own use), so it clears the slot's entry first.
// When the table is full, no refresh goes through unswallowed: the change waits for the next tick.
#define LOOT_SWALLOW_N 32
struct LootSwallow
{
    uint64_t h;
    int n;
    DWORD until;
};
static LootSwallow g_lootSwallow[LOOT_SWALLOW_N];
static volatile long g_lootSwallowed = 0, g_lootSwallowFull = 0; // The table is guarded by LootPendLock
static bool LootSwallowArm(uint64_t slotH) // Engine thread. False = the table is full
{
    const DWORD now = GetTickCount();
    int at = -1;
    LootPendLock();
    for (int i = 0; i < LOOT_SWALLOW_N && at < 0; i++)
        if (g_lootSwallow[i].h == slotH) at = i;
    if (at >= 0 && (int32_t)(now - g_lootSwallow[at].until) >= 0)
        g_lootSwallow[at].n = 0; // An old entry: nothing is left of it
    for (int i = 0; i < LOOT_SWALLOW_N && at < 0; i++)
        if (!g_lootSwallow[i].h || (int32_t)(now - g_lootSwallow[i].until) >= 0)
        {
            at = i;
            g_lootSwallow[i].n = 0;
        }
    if (at >= 0)
    {
        g_lootSwallow[at].h = slotH;
        g_lootSwallow[at].n++;
        g_lootSwallow[at].until = now + 3000;
    }
    LootPendUnlock();
    if (at < 0) InterlockedIncrement(&g_lootSwallowFull);
    return at >= 0;
}
// Called by the hook, and with `clear` by the engine thread (LootFillTick, whose refresh has to open the menu)
static bool LootSwallowTake(uint64_t slotH, bool clear = false)
{
    const DWORD now = GetTickCount();
    bool hit = false;
    LootPendLock();
    for (int i = 0; i < LOOT_SWALLOW_N; i++)
        if (g_lootSwallow[i].h == slotH)
        {
            hit = !clear && g_lootSwallow[i].n > 0 && (int32_t)(now - g_lootSwallow[i].until) < 0;
            if (clear || --g_lootSwallow[i].n <= 0) g_lootSwallow[i].h = 0;
            break;
        }
    LootPendUnlock();
    if (hit) InterlockedIncrement(&g_lootSwallowed);
    return hit;
}
static void LootSwallowUndo(uint64_t slotH) // Engine thread: undoes LootSwallowArm for a refresh that wasn't delivered
{
    LootPendLock();
    for (int i = 0; i < LOOT_SWALLOW_N; i++)
        if (g_lootSwallow[i].h == slotH)
        {
            if (--g_lootSwallow[i].n <= 0) g_lootSwallow[i].h = 0;
            break;
        }
    LootPendUnlock();
}
static int LootSwallowFree() // Engine thread: how many entries are free or have run out
{
    const DWORD now = GetTickCount();
    int n = 0;
    LootPendLock();
    for (int i = 0; i < LOOT_SWALLOW_N; i++)
        if (!g_lootSwallow[i].h || (int32_t)(now - g_lootSwallow[i].until) >= 0) n++;
    LootPendUnlock();
    return n;
}
// Any thread: notes what this game's containers and pickups do. Returns true for a fire that is to be held
static bool ItemsOnFire(const uintptr_t* entity, uint32_t pin, const uintptr_t* trig)
{
    (void)trig;
    uintptr_t ho = 0, nat = 0;
    uint32_t own = 0;
    if (!SafeRead(reinterpret_cast<uintptr_t>(entity), &ho) || ho < 0x10000 || !SafeRead(ho + 0xC, &nat) ||
        nat < 0x10000 || !SafeCopy(nat + 0xC, &own, 4))
        return false;
    if (pin == kPinOnSuccess)
    {
        if (own != kLootAllocate || !g_lootPendN) return false;
        const uint32_t inst = (uint32_t)(NodeHandle(nat) >> 32);
        if (!inst) return false;
        bool got = false;
        LootPendLock();
        for (int i = 0; i < g_lootPendN; i++)
            if (g_lootPend[i].inst == inst)
            {
                if (g_lootFillN < 16)
                {
                    g_lootFill[g_lootFillN++] = g_lootPend[i];
                    g_lootPend[i] = g_lootPend[--g_lootPendN];
                    got = true;
                    if (g_lootPreAppliedN < 32) g_lootPreApplied[g_lootPreAppliedN++] = inst;
                }
                break;
            }
        LootPendUnlock();
        if (got) InterlockedIncrement(&g_itemHolds);
        return got;
    }
    // The `refreshed` that follows a refresh by this module, on a container that the menu isn't on
    if (pin == kPinRefreshed) return own == kLootSlotIds[0] && LootSwallowTake(NodeHandle(nat));
    ItemEvt e = {};
    e.gen = g_itemGen;
    if (pin == kPinStarted || pin == kPinEmptied)
    {
        if (own != kLootUiContainer) return false;
        e.kind = pin == kPinStarted ? IE_STARTED : IE_EMPTIED;
        e.h = NodeHandle(nat);
    }
    else if (own == kPickupItemId)
    { // A placed pickup is collected. The placement of its pickup_common is the item's parent instance
        uintptr_t pc = 0;
        e.kind = IE_PICKUP;
        e.h = NodeHandle(nat);
        if (SafeRead(nat + 8, &pc) && pc >= 0x10000) e.parent = HandleObjHandle(pc);
    }
    else
    {
        int s = -1;
        for (int k = 0; k < 3; k++)
            if (own == kLootSlotIds[k]) s = k;
        if (s < 0) return false;
        e.kind = IE_COLLECT;
        e.slot = (uint8_t)s;
        e.h = NodeHandle(nat);
    }
    if (e.h) ItemEvtPut(e);
    return false;
}

// ---- the main loop <-> the engine thread ----
struct ItemIn
{
    uint8_t what;
    LootMsg loot;
    PickMsg pick;
}; // From the partner. what: 1 a loot message, 2 a pickup message
#define ITEM_IN_RING 64
static ItemIn g_iin[ITEM_IN_RING];
static volatile long g_iinHead = 0, g_iinTail = 0, g_iinFull = 0;
enum : uint8_t
{
    IO_LOOT_SEND = 1,
    IO_PICK_SEND,
    IO_LOG
};
enum : uint8_t
{
    LG_CLAIM = 1,
    LG_NOREAD,
    LG_PREAPPLIED,
    LG_ADOPTED,
    LG_TAKE,
    LG_ECHO,
    LG_RECV_TAKE,
    LG_RECV_PEND_TAKE,
    LG_RECV_GO,
    LG_RECV_PEND,
    LG_RECV_TIE,
    LG_LOCK,
    LG_UNLOCK,
    LG_NOLOCK,
    LG_MISMATCH,
    LG_PICK_TOOK,
    LG_PICK_UNKNOWN,
    LG_PICK_RECV,
    LG_PICK_NOTYPE,
    LG_FAILED,
    LG_RESENT,
    LG_RESET
};
struct ItemOut
{
    uint8_t what, code, slot, pad;
    uint32_t a, b;
    LootMsg loot;
    PickMsg pick;
    char text[48], text2[48];
};
#define ITEM_OUT_RING 128
static ItemOut g_iout[ITEM_OUT_RING];
static volatile long g_ioutHead = 0, g_ioutTail = 0, g_ioutFull = 0;
static ItemOut* ItemOutNext()
{
    const long h = g_ioutHead;
    if (h - g_ioutTail >= ITEM_OUT_RING)
    {
        InterlockedIncrement(&g_ioutFull);
        return nullptr;
    }
    ItemOut& o = g_iout[h & (ITEM_OUT_RING - 1)];
    memset(&o, 0, sizeof(o));
    return &o;
}
static void ItemOutDone()
{
    MemoryBarrier();
    g_ioutHead = g_ioutHead + 1;
}
static void ItemLog(uint8_t code, uint32_t a, uint32_t b = 0, uint8_t slot = 0, const LootMsg* m = nullptr,
    const char* t1 = nullptr, const char* t2 = nullptr)
{
    ItemOut* o = ItemOutNext();
    if (!o) return;
    o->what = IO_LOG;
    o->code = code;
    o->a = a;
    o->b = b;
    o->slot = slot;
    if (m) o->loot = *m;
    if (t1) strncpy_s(o->text, t1, _TRUNCATE);
    if (t2) strncpy_s(o->text2, t2, _TRUNCATE);
    ItemOutDone();
}

// ---- the engine thread's records ----
struct LootRec
{
    uint64_t h;
    bool loaded, claimed, haveRemote, applied, emptied, lockSkipped, lockedHere, mineSent;
    uint8_t unsent;
    LootMsg remote, mine;
}; // mine: this machine's draw, less what was taken since. unsent: the slots of the partner's draw that were taken
// here while the link was down, one bit each.
static LootRec g_loot[384];
static int g_lootN = 0;
static volatile long g_lootClaims = 0, g_lootAdopted = 0, g_lootTakesSent = 0, g_lootTakesApplied = 0,
                     g_lootApplied = 0, g_lootFailed = 0, g_lootMismatch = 0, g_lootTies = 0, g_lootLocksSent = 0,
                     g_lootLocksHeld = 0, g_lootSame = 0;
static LootRec* LootFind(uint64_t h, bool create)
{
    for (int i = 0; i < g_lootN; i++)
        if (g_loot[i].h == h) return &g_loot[i];
    if (!create || g_lootN >= 384) return nullptr;
    LootRec* r = &g_loot[g_lootN++];
    memset(r, 0, sizeof(*r));
    r->h = h;
    return r;
}
// The text of a handle of the global string pool ("" for 0), as VA 0x932160 finds it: a negative handle's text is at
// *(VA 0x174EF44) + 4 + handle * 4
static bool PoolString(uint32_t h, char* out, int n)
{
    out[0] = 0;
    if (!h) return true;
    if ((int32_t)h >= 0) return false; // Not in the global pool: never seen for an item's name
    uintptr_t base = 0;
    if (!SafeRead(g_base + 0x134EF44, &base) || !base) return false;
    const uintptr_t p = base + 4 + (uintptr_t)(uint32_t)(h << 2);
    char tmp[64];
    const int m = n < (int)sizeof(tmp) ? n : (int)sizeof(tmp);
    if (!SafeCopy(p, tmp, m - 1)) return false;
    tmp[m - 1] = 0;
    strncpy_s(out, n, tmp, _TRUNCATE); // Not strcpy_s, which ends the process if the source is longer
    return true;
}
static bool LootRead(uint64_t container, LootMsg& m) // Engine thread: reads the container's three slots in this game
{
    const uint64_t inst = container & 0xFFFFFFFF00000000ull;
    memset(&m, 0, sizeof(m));
    m.container = container;
    for (int s = 0; s < 3; s++)
    {
        const uintptr_t nn = NodeOfHandle(inst | kLootNameIds[s], kTypeVarString),
                        qn = NodeOfHandle(inst | kLootQtyIds[s], kTypeVarInt);
        uint32_t name = 0;
        int32_t qty = 0;
        if (!nn || !qn || !SafeCopy(nn + 0x20, &name, 4) || !SafeCopy(qn + 0x20, &qty, 4)) return false;
        m.slots[s].nameHandle = name;
        m.slots[s].qty = qty;
        if (!PoolString(name, m.slots[s].name, sizeof(m.slots[s].name))) strcpy_s(m.slots[s].name, "?");
    }
    return true;
}

// ---- the loot menu (pickupOverlay, on the UI thread) ----
//
// The menu keeps its own copy of the slots. So while it shows a container, the partner's take is played in it like a
// take of its own, only without the item. The partner's contents make every record untakeable, and 0.2 s later the menu
// is rebuilt if it is still open (slot 1's start closes it first). A job that the menu doesn't pick up within 3 s,
// because it closed, goes to the container's slot instead.
// The menu's fields: its records at +0x364 + i * 0x14 {the slot's entity id, instance id, item id (-1: none), quantity,
// taken (a byte)}; +0x350 its state (1 requested, 2 open, 3 closing); +0x35C busy (filling); +0x3BC and +0x3C0 the
// container's handle {UI_Container_1's id, its instance}. UI_Container.start (VA 0x56D100) fills the records and calls
// OpenContainer (VA 0x80AC00), which sets the state and the handle. The menu's own take (VA 0x832FF0) reads them.
typedef void(__fastcall* tOvTick)(void* ov, void* edx, float dt);
typedef void(__fastcall* tOvInvokeSI)(void* ov, void* edx, const char* method, int arg);
static tOvTick oOvTick = nullptr;
static void* volatile g_lootOv = nullptr;
struct OvJob
{
    uint32_t kind, ent, inst;
    long gen;
    DWORD ms;
}; // kind: 0 the partner took the slot `ent`, 1 nothing can be taken until the rebuild
static OvJob g_ovJobs[16];
static volatile long g_ovJobHead = 0, g_ovJobTail = 0;
static OvJob g_ovBack[16];
static volatile long g_ovBackHead = 0, g_ovBackTail = 0;
struct OvSeen
{
    uint32_t inst;
    int32_t id[3], qty[3];
};
static OvSeen g_ovSeen[8];
static volatile long g_ovSeenHead = 0, g_ovSeenTail = 0;
static volatile long g_ovLiveTakes = 0, g_ovClosed = 0, g_ovAlready = 0, g_ovNotListed = 0, g_ovInvalidated = 0,
                     g_ovRebuilds = 0, g_ovFaults = 0, g_ovStale = 0;
static bool OvShows(uint32_t inst) // Any thread: does the loot menu show this container at the moment?
{
    const uintptr_t o = reinterpret_cast<uintptr_t>(g_lootOv);
    if (!o) return false;
    int32_t st = 0;
    uint32_t lo = 0, hi = 0;
    if (!SafeCopy(o + 0x350, &st, 4) || !SafeCopy(o + 0x3BC, &lo, 4) || !SafeCopy(o + 0x3C0, &hi, 4)) return false;
    return (st == 1 || st == 2) && lo == kLootUiContainer && hi == inst;
}
// Engine thread. False = the queue is full, and the caller writes the slot instead
static bool OvQueue(uint32_t kind, uint32_t ent, uint32_t inst)
{
    const long h = g_ovJobHead;
    if (h - g_ovJobTail >= 16) return false;
    g_ovJobs[h & 15] = {kind, ent, inst, g_itemGen, GetTickCount()};
    MemoryBarrier();
    g_ovJobHead = h + 1;
    return true;
}
static bool OvPop(long t)
{
    return InterlockedCompareExchange(&g_ovJobTail, t + 1, t) == t;
} // Either thread: claims job t
static void OvBack(const OvJob& j)
{
    const long h = g_ovBackHead;
    if (h - g_ovBackTail >= 16) return;
    g_ovBack[h & 15] = j;
    MemoryBarrier();
    g_ovBackHead = h + 1;
}
static void OvApply(uintptr_t o, const OvJob& j) // UI thread, in the menu's tick
{
    const int32_t st = *reinterpret_cast<volatile int32_t*>(o + 0x350);
    const bool shows = (st == 1 || st == 2) && *reinterpret_cast<uint32_t*>(o + 0x3BC) == kLootUiContainer &&
                       *reinterpret_cast<uint32_t*>(o + 0x3C0) == j.inst;
    if (!shows || *reinterpret_cast<uint8_t*>(o + 0x35C))
    {
        if (j.kind == 0) OvBack(j);
        InterlockedIncrement(&g_ovClosed);
        return;
    } // Closed, or still filling: the container's slot takes it
    for (int i = 0; i < 3; i++)
    {
        const uintptr_t rec = o + 0x364 + i * 0x14;
        if (j.kind == 1)
        {
            if (*reinterpret_cast<int32_t*>(rec + 8) != -1)
            {
                *reinterpret_cast<int32_t*>(rec + 8) = -1;
                InterlockedIncrement(&g_ovInvalidated);
            }
            continue;
        }
        if (*reinterpret_cast<uint32_t*>(rec) != j.ent || *reinterpret_cast<uint32_t*>(rec + 4) != j.inst) continue;
        if (*reinterpret_cast<int32_t*>(rec + 8) == -1)
        {
            InterlockedIncrement(&g_ovAlready);
            return;
        } // Taken here too: both players pressed at once
        *reinterpret_cast<uint8_t*>(rec + 0x10) = 1;
        *reinterpret_cast<int32_t*>(rec + 8) = -1;
        if (st == 2)
            reinterpret_cast<tOvInvokeSI>(g_base + RVA_OV_INVOKE_SI)(
                reinterpret_cast<void*>(o), nullptr, reinterpret_cast<const char*>(g_base + RVA_STR_TAKEANIM), i);
        InterlockedIncrement(&g_ovLiveTakes);
        return;
    }
    if (j.kind == 0)
    {
        InterlockedIncrement(&g_ovNotListed);
        OvBack(j);
    } // Not in the list that the menu drew: the container's slot takes it
}
static void __fastcall hOvTick(void* ov, void* edx, float dt)
{
    g_lootOv = ov;
    for (;;)
    {
        const long t = g_ovJobTail;
        if (t == g_ovJobHead) break;
        const OvJob j = g_ovJobs[t & 15];
        MemoryBarrier();
        bool filling = false; // The menu is filling its list for that container: the job waits for it, up to 2 s
        if (j.gen == g_itemGen) __try
            {
                const uintptr_t o = reinterpret_cast<uintptr_t>(ov);
                const int32_t st = *reinterpret_cast<volatile int32_t*>(o + 0x350);
                filling = (st == 1 || st == 2) && *reinterpret_cast<uint32_t*>(o + 0x3C0) == j.inst &&
                          *reinterpret_cast<volatile uint8_t*>(o + 0x35C);
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
            }
        if (filling && GetTickCount() - j.ms < 2000) break;
        if (!OvPop(t)) continue;
        if (j.gen != g_itemGen) continue;
        __try
        {
            OvApply(reinterpret_cast<uintptr_t>(ov), j);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            InterlockedIncrement(&g_ovFaults);
        }
    }
    oOvTick(ov, edx, dt);
    { // For the log: what a container's menu lists as it opens. The same item ids on both machines are the same items
        static uint32_t s_inst = 0;
        static int32_t s_st = 0;
        __try
        {
            const uintptr_t o = reinterpret_cast<uintptr_t>(ov);
            const int32_t st = *reinterpret_cast<volatile int32_t*>(o + 0x350);
            const uint32_t lo = *reinterpret_cast<volatile uint32_t*>(o + 0x3BC),
                           hi = *reinterpret_cast<volatile uint32_t*>(o + 0x3C0);
            const bool busy = *reinterpret_cast<volatile uint8_t*>(o + 0x35C) != 0;
            if (st == 2 && lo == kLootUiContainer && (s_st != 2 || s_inst != hi) && !busy)
            {
                OvSeen m;
                m.inst = hi;
                for (int i = 0; i < 3; i++)
                {
                    m.id[i] = *reinterpret_cast<int32_t*>(o + 0x364 + i * 0x14 + 8);
                    m.qty[i] = *reinterpret_cast<int32_t*>(o + 0x364 + i * 0x14 + 0xC);
                }
                const long hh = g_ovSeenHead;
                if (hh - g_ovSeenTail < 8)
                {
                    g_ovSeen[hh & 7] = m;
                    MemoryBarrier();
                    g_ovSeenHead = hh + 1;
                }
            }
            if (!(st == 2 && lo == kLootUiContainer && busy))
            {
                s_st = st;
                s_inst = hi;
            } // Not while it is filling: then it is looked at again in the next tick
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }
}

// ---- the engine thread ----
static uint64_t g_lootEcho[8];
static DWORD g_lootEchoT[8];
static int g_lootEchoNext = 0; // The partner's takes that the menu plays: their `collect` isn't sent back
static void LootEchoExpect(uint64_t h)
{
    const int i = g_lootEchoNext++ & 7;
    g_lootEcho[i] = h;
    g_lootEchoT[i] = GetTickCount() + 10000;
}
static bool LootEchoTake(uint64_t h)
{
    const DWORD now = GetTickCount();
    for (int i = 0; i < 8; i++)
        if (g_lootEcho[i] == h && (int32_t)(g_lootEchoT[i] - now) > 0)
        {
            g_lootEcho[i] = 0;
            return true;
        }
    return false;
}
struct LootRebuild
{
    uint32_t inst;
    DWORD due;
    long gen;
};
static LootRebuild g_lootRebuild[8];
static int g_lootRebuildN = 0;
// Makes a slot read its variables again. The menu's start that slot 1 sets off is swallowed, unless the menu shows the
// container. Returns 1: delivered, 0: not, -1: the swallow table is full and nothing was delivered (try again in the
// next tick).
static int LootRefresh(uint64_t inst, int s, bool shows)
{
    const uint64_t h = inst | kLootSlotIds[s];
    const bool sw = s == 0 && !shows;
    if (sw && !LootSwallowArm(h)) return -1;
    const int rc = PinDeliver(h, kPinRefresh);
    if (sw && rc != 1) LootSwallowUndo(h); // No refresh, so there is no `refreshed` to swallow
    return rc == 1 ? 1 : 0;
}
// Changes that found the swallow table full. They are done again as a whole in a later tick (the variables get the same
// values once more).
struct LootRetry
{
    LootMsg m;
    long gen;
    int tries;
};
static LootRetry g_lootRetry[16];
static int g_lootRetryN = 0;
static volatile long g_lootRetried = 0, g_lootRetryLost = 0;
static void LootRetryPut(const LootMsg& m, int tries)
{
    if (g_lootRetryN >= 16 || tries >= 120)
    {
        InterlockedIncrement(&g_lootRetryLost);
        return;
    } // 120 tries are about 2 s; the table has room again within a frame or two
    g_lootRetry[g_lootRetryN++] = {m, g_itemGen, tries};
}
static int g_lootTriesNow = 0; // Engine thread: how often the change that is being applied was tried
// Engine thread: applies the partner's contents (kind 0) or take (kind 1) to this game's container or its open menu
static void LootApplyNow(const LootMsg& m)
{
    const uint64_t inst = m.container & 0xFFFFFFFF00000000ull;
    const uint32_t instId = (uint32_t)(m.container >> 32);
    if (m.kind == 1 && m.slot <= 2 && OvShows(instId) && OvQueue(0, kLootSlotIds[m.slot], instId))
    {
        LootEchoExpect(inst | kLootSlotIds[m.slot]);
        return;
    }
    int wrote = 0;
    for (int s = 0; s < 3; s++)
    {
        if (m.kind == 1 && s != m.slot) continue;
        const uintptr_t nn = NodeOfHandle(inst | kLootNameIds[s], kTypeVarString),
                        qn = NodeOfHandle(inst | kLootQtyIds[s], kTypeVarInt);
        if (!nn || !qn)
        {
            InterlockedIncrement(&g_lootFailed);
            ItemLog(LG_FAILED, instId, (uint32_t)s);
            return;
        }
        const uint32_t h = m.kind == 1 ? 0 : m.slots[s].nameHandle;
        if (h && m.kind == 0)
        { // Does this game have the same text under that handle? A name the two pools don't share is left alone
            char mine[48];
            if (!PoolString(h, mine, sizeof(mine)) || strcmp(mine, m.slots[s].name))
            {
                InterlockedIncrement(&g_lootMismatch);
                ItemLog(LG_MISMATCH, instId, h, (uint8_t)s, nullptr, m.slots[s].name, mine);
                continue;
            }
        }
        __try
        {
            *reinterpret_cast<volatile uint32_t*>(nn + 0x20) = h;
            if (m.kind == 0) *reinterpret_cast<volatile int32_t*>(qn + 0x20) = m.slots[s].qty;
            wrote++;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            InterlockedIncrement(&g_lootFailed);
            return;
        }
    }
    if (!wrote) return;
    const bool shows = OvShows(instId);
    // For contents, slot 1 is refreshed. It chains to slots 2 and 3, unless its `refreshed` is swallowed
    const int rs = LootRefresh(inst, m.kind == 1 ? m.slot : 0, shows);
    if (rs < 0)
    {
        LootRetryPut(m, g_lootTriesNow + 1);
        return;
    }
    const bool ok = rs == 1;
    if (m.kind == 0 && !shows) LootRefresh(inst, 1, false); // Then slot 2 is refreshed too, which chains to slot 3
    if (m.kind == 0 && shows)
    {
        // The menu shows this game's own draw. Slot 1's start closes it. Until then nothing can be taken, and it is
        // rebuilt after 0.2 s if it stays open.
        OvQueue(1, 0, instId);
        if (g_lootRebuildN < 8) g_lootRebuild[g_lootRebuildN++] = {instId, GetTickCount() + 200, g_itemGen};
    }
    else
        PinDeliver(inst | kLootUiContainer, kPinRefresh, 0.15f); // An open menu redraws, as after this player's take
    InterlockedIncrement(ok ? &g_lootApplied : &g_lootFailed);
}
static void LootSendOut(const LootMsg& m) // To the main loop, for the partner
{
    ItemOut* o = ItemOutNext();
    if (!o) return;
    o->what = IO_LOOT_SEND;
    o->loot = m;
    ItemOutDone();
}
// This machine's container started: its draw is done, or the partner's contents are written in. on: the partner is
// here. Whoever opens a container first draws: if nothing has come from the partner, this machine's draw is sent, and
// the partner's game adopts it.
static void LootOnStarted(uint64_t h, bool on)
{
    LootRec* r = LootFind(h, true);
    if (!r) return;
    const uint32_t id = (uint32_t)(h >> 32);
    r->loaded = true;
    bool pre = false;
    LootPendLock();
    for (int i = 0; i < g_lootPreAppliedN; i++)
        if (g_lootPreApplied[i] == id)
        {
            g_lootPreApplied[i] = g_lootPreApplied[--g_lootPreAppliedN];
            pre = true;
            break;
        }
    LootPendUnlock();
    if (r->haveRemote && !r->applied && pre)
    {
        r->applied = true;
        InterlockedIncrement(&g_lootAdopted);
        ItemLog(LG_PREAPPLIED, id, 0, 0, &r->remote);
        return;
    }
    if (r->haveRemote)
    {
        if (!r->applied)
        {
            r->applied = true;
            LootApplyNow(r->remote);
            InterlockedIncrement(&g_lootAdopted);
            ItemLog(LG_ADOPTED, id, 0, 0, &r->remote);
        }
        return;
    }
    if (r->claimed) return; // A later start, after this player's own takes
    LootMsg m;
    if (!LootRead(h, m))
    {
        ItemLog(LG_NOREAD, id);
        return;
    }
    if (!m.slots[0].nameHandle && !m.slots[1].nameHandle && !m.slots[2].nameHandle)
        return; // Not filled yet, or empty: no claim
    r->claimed = true;
    m.kind = 0;
    r->mine = m;
    r->mineSent = on;
    InterlockedIncrement(&g_lootClaims);
    if (on) LootSendOut(m); // Without the partner here it is sent when they arrive (LootSendClaims)
    ItemLog(LG_CLAIM, id, on ? 1 : 0, 0, &m);
}
static void LootOnCollect(uint64_t h, uint8_t s, bool on) // This player took a slot. It is emptied for the partner too
{
    if (LootEchoTake(h))
    {
        ItemLog(LG_ECHO, (uint32_t)(h >> 32), 0, s);
        return;
    }
    LootMsg m;
    memset(&m, 0, sizeof(m));
    m.kind = 1;
    m.slot = s;
    m.container = (h & 0xFFFFFFFF00000000ull) | kLootUiContainer;
    if (LootRec* r = LootFind(m.container, true))
    {
        if (r->haveRemote) r->remote.slots[s].nameHandle = 0;
        if (r->claimed) r->mine.slots[s].nameHandle = 0; // A claim that is sent later goes without it
        if (r->haveRemote && !on && s < 3) r->unsent |= 1 << s;
    }
    if (!on) return;
    InterlockedIncrement(&g_lootTakesSent);
    LootSendOut(m);
    ItemLog(LG_TAKE, (uint32_t)(h >> 32), 0, s);
}
// The partner arrived: sends the containers that were opened here first, as they are now (less what both players took).
// All of them go out each time, because a partner who reloaded or lost a message needs them again. One that the partner
// has already is written over with the same items.
static void LootSendClaims()
{
    int again = 0;
    for (int i = 0; i < g_lootN; i++)
    {
        LootRec& r = g_loot[i];
        for (uint8_t s = 0; s < 3; s++)
            if (r.unsent & 1 << s)
            {
                LootMsg m;
                memset(&m, 0, sizeof(m));
                m.kind = 1;
                m.slot = s;
                m.container = r.h;
                InterlockedIncrement(&g_lootTakesSent);
                LootSendOut(m);
                ItemLog(LG_TAKE, (uint32_t)(r.h >> 32), 0, s);
            }
        r.unsent = 0;
        if (!r.claimed || r.haveRemote) continue;
        if (r.mineSent)
            again++;
        else
            ItemLog(LG_CLAIM, (uint32_t)(r.h >> 32), 2, 0, &r.mine);
        r.mineSent = true;
        LootSendOut(r.mine);
    }
    if (again) ItemLog(LG_RESENT, (uint32_t)again);
}
static void LootPendPut(uint32_t inst, const LootMsg& m)
{
    LootPend e = {};
    e.inst = inst;
    for (int s = 0; s < 3; s++)
    {
        const uint32_t h = m.slots[s].nameHandle;
        char mine[48];
        if (h && (!PoolString(h, mine, sizeof(mine)) || strcmp(mine, m.slots[s].name)))
            return; // A name that the pools don't share: it is written later, and checked then
        e.name[s] = h;
        e.qty[s] = m.slots[s].qty;
    }
    LootPendLock();
    int at = -1;
    for (int i = 0; i < g_lootPendN; i++)
        if (g_lootPend[i].inst == inst) at = i;
    if (at < 0 && g_lootPendN < 64) at = g_lootPendN++;
    if (at >= 0) g_lootPend[at] = e;
    LootPendUnlock();
}
static void LootPendTake(uint32_t inst, int slot)
{
    LootPendLock();
    for (int i = 0; i < g_lootPendN; i++)
        if (g_lootPend[i].inst == inst && slot >= 0 && slot < 3) g_lootPend[i].name[slot] = 0;
    LootPendUnlock();
}
// One player at a time: while the partner's menu shows a container, it is locked here (UI_Icon_1). This is the wanted
// state. It is applied at most every 0.25 s, so that a lock and an unlock that arrive together cancel out.
struct LootLockSt
{
    uint64_t c;
    bool want, have;
    DWORD changed, since, again;
};
static LootLockSt g_lootLk[16];
static int g_lootLkN = 0;
static void LootLockWant(uint64_t c, bool lock)
{
    const DWORD now = GetTickCount();
    int at = -1;
    for (int i = 0; i < g_lootLkN; i++)
        if (g_lootLk[i].c == c) at = i;
    if (at < 0)
    {
        if (g_lootLkN >= 16) return;
        at = g_lootLkN++;
        g_lootLk[at] = {c, false, false, now - 1000, 0, 0};
    }
    g_lootLk[at].want = lock;
    if (lock) g_lootLk[at].since = now;
}
static void LootOnMsg(const LootMsg& m) // A message from the partner
{
    const uint32_t id = (uint32_t)(m.container >> 32);
    if ((m.container & 0xFFFFFFFFull) != kLootUiContainer) return;
    LootRec* r = LootFind(m.container, true);
    if (!r) return;
    if (m.kind == 2 || m.kind == 3)
    { // The partner's menu opened or closed on it
        if (r->emptied && (m.kind == 2 || !r->lockedHere))
        {
            if (!r->lockSkipped) ItemLog(LG_NOLOCK, id, m.kind);
            r->lockSkipped = true;
            return;
        } // Emptied here: no lock, so that its light stays on "empty"
        r->lockedHere = m.kind == 2;
        LootLockWant(m.container, m.kind == 2);
        ItemLog(m.kind == 2 ? LG_LOCK : LG_UNLOCK, id);
        return;
    }
    if (m.kind == 1)
    { // A take
        if (m.slot > 2) return;
        if (r->haveRemote) r->remote.slots[m.slot].nameHandle = 0;
        if (r->claimed) r->mine.slots[m.slot].nameHandle = 0; // A claim that is sent again goes without it
        if (r->loaded)
        {
            InterlockedIncrement(&g_lootTakesApplied);
            LootApplyNow(m);
            ItemLog(LG_RECV_TAKE, id, 0, m.slot);
        }
        else
        {
            LootPendTake(id, m.slot);
            ItemLog(LG_RECV_PEND_TAKE, id, 0, m.slot);
        }
        return;
    }
    if (m.kind != 0) return;
    if (r->claimed && g_isHost)
    { // Both players drew at once: the host's draw stands. It is sent again, in case the first one was lost
        InterlockedIncrement(&g_lootTies);
        r->mineSent = true;
        LootSendOut(r->mine);
        ItemLog(LG_RECV_TIE, id, 0, 0, &m);
        return;
    }
    LootMsg in = m;
    if (r->haveRemote)
    {
        // Sent again by the partner. A slot that was emptied here stays empty, because this player's take may still be
        // on its way to them. If the items are the same, there is nothing to do: no write, no refresh, and no menu gets
        // closed.
        bool same = true;
        for (int s = 0; s < 3; s++)
        {
            if (!r->remote.slots[s].nameHandle) in.slots[s] = r->remote.slots[s];
            if (in.slots[s].nameHandle != r->remote.slots[s].nameHandle || in.slots[s].qty != r->remote.slots[s].qty)
                same = false;
        }
        if (same && (r->applied || !r->loaded))
        {
            InterlockedIncrement(&g_lootSame);
            return;
        }
    }
    r->remote = in;
    r->haveRemote = true;
    r->claimed = false;
    if (r->loaded)
    {
        r->applied = true;
        LootApplyNow(in);
        ItemLog(LG_RECV_GO, id, 0, 0, &in);
    }
    else
    {
        LootPendPut(id, in);
        ItemLog(LG_RECV_PEND, id, 0, 0, &in);
    }
}
// A take by the partner that the menu couldn't show: it goes to the container's slot
static void OvSlotTake(const OvJob& j)
{
    int s = -1;
    for (int i = 0; i < 3; i++)
        if (kLootSlotIds[i] == j.ent) s = i;
    if (s < 0) return;
    const uint64_t inst = (uint64_t)j.inst << 32;
    if (const uintptr_t nn = NodeOfHandle(inst | kLootNameIds[s], kTypeVarString))
    {
        __try
        {
            *reinterpret_cast<volatile uint32_t*>(nn + 0x20) = 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
        const int rs = LootRefresh(inst, s, OvShows(j.inst));
        if (rs < 0)
        { // The swallow table is full: tried again as a take in the next tick
            LootMsg m;
            memset(&m, 0, sizeof(m));
            m.kind = 1;
            m.slot = (uint8_t)s;
            m.container = inst | kLootUiContainer;
            LootRetryPut(m, 1);
            return;
        }
        InterlockedIncrement(rs == 1 ? &g_lootApplied : &g_lootFailed);
    }
}
// The held draws. A container that is opened here while the partner's contents are waiting runs its own draw, but the
// draw's on_success is held, so there is no menu yet. Here its variables get the partner's items, and slots 3, 2, 1 are
// refreshed. Slot 1's `refreshed` starts the container, so the menu opens once, with the shared items.
static void LootFillTick()
{
    LootPend f[16];
    int n = 0;
    LootPendLock();
    n = g_lootFillN;
    memcpy(f, g_lootFill, sizeof(LootPend) * n);
    g_lootFillN = 0;
    LootPendUnlock();
    for (int k = 0; k < n; k++)
    {
        const uint64_t ih = (uint64_t)f[k].inst << 32;
        bool wrote = true;
        for (int s = 0; s < 3 && wrote; s++)
        {
            const uintptr_t nn = NodeOfHandle(ih | kLootNameIds[s], kTypeVarString),
                            qn = NodeOfHandle(ih | kLootQtyIds[s], kTypeVarInt);
            if (!nn || !qn)
            {
                wrote = false;
                break;
            }
            __try
            {
                *reinterpret_cast<volatile uint32_t*>(nn + 0x20) = f[k].name[s];
                *reinterpret_cast<volatile int32_t*>(qn + 0x20) = f[k].qty[s];
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                wrote = false;
            }
        }
        bool opened = false;
        LootSwallowTake(ih | kLootSlotIds[0], true); // This refresh is the one that has to open the menu
        for (int s = 2; s >= 0; s--)
        {
            const bool ok = PinDeliver(ih | kLootSlotIds[s], kPinRefresh) == 1;
            if (s == 0) opened = ok;
        }
        // If slot 1 isn't there, the container is started directly, so that the prompt always does something
        if (!opened) opened = PinDeliver(ih | kLootUiContainer, kPinStart) == 1;
        InterlockedIncrement(wrote && opened ? &g_lootApplied : &g_lootFailed);
    }
}
// Applies the wanted locks, and tells the partner when this machine's own menu opens or closes
static void LootLockTick(bool on)
{
    static uint32_t s_openInst = 0;
    const DWORD now = GetTickCount();
    int held = 0;
    for (int i = 0; i < g_lootLkN;)
    {
        LootLockSt& e = g_lootLk[i];
        if (e.want && MsAge(e.since, now) > 90000) e.want = false; // A lock whose unlock never came
        if (e.want != e.have && MsAge(e.changed, now) >= 250)
        {
            const uint64_t icon = (e.c & 0xFFFFFFFF00000000ull) | kLootUiIcon;
            InterlockedIncrement(
                PinDeliver(icon, e.want ? kPinLock : kPinUnlock) == 1 ? &g_lootApplied : &g_lootFailed);
            e.have = e.want;
            e.changed = now;
            e.again = e.want ? 0 : (now + 1000) | 1;
        }
        else if (!e.have && !e.want && e.again && (int32_t)(now - e.again) >= 0)
        { // The unlock is given once more after a second
            PinDeliver((e.c & 0xFFFFFFFF00000000ull) | kLootUiIcon, kPinUnlock);
            e.again = 0;
        }
        if (e.have) held++;
        if (!e.want && !e.have && !e.again)
        {
            g_lootLk[i] = g_lootLk[--g_lootLkN];
            continue;
        }
        i++;
    }
    g_lootLocksHeld = held;
    uint32_t openInst = 0; // This machine's own menu
    {
        const uintptr_t o = reinterpret_cast<uintptr_t>(g_lootOv);
        int32_t st = 0;
        uint32_t lo = 0, hi = 0;
        if (o && SafeCopy(o + 0x350, &st, 4) && SafeCopy(o + 0x3BC, &lo, 4) && SafeCopy(o + 0x3C0, &hi, 4) &&
            (st == 1 || st == 2) && lo == kLootUiContainer)
            openInst = hi;
    }
    if (openInst != s_openInst)
    {
        LootMsg m;
        memset(&m, 0, sizeof(m));
        if (s_openInst && on)
        {
            m.kind = 3;
            m.container = ((uint64_t)s_openInst << 32) | kLootUiContainer;
            LootSendOut(m);
        }
        if (openInst && on)
        {
            m.kind = 2;
            m.container = ((uint64_t)openInst << 32) | kLootUiContainer;
            LootSendOut(m);
            InterlockedIncrement(&g_lootLocksSent);
        }
        s_openInst = openInst;
    }
}
// ---- placed pickups ----
//
// Taking one fires `collect` of the InventoryItem `item` in its pickup_common. The taker sends the handle of the
// pickup_common's placement, and the other game fires the type's own removal pins on its copy (pickup_table.h: the
// suspend, disable and hide pins of its pickup_collected) and marks it collected. This works for keycards as well:
// their grant follows the suspend of their Master_1, so the partner gets the keycard too.
struct PickJob
{
    uint64_t parent, item;
    long gen;
    DWORD firstMs;
};
#define PICK_WAIT_MAX 128
static PickJob g_pickWait[PICK_WAIT_MAX];
static int g_pickWaitN = 0;
static volatile long g_pickSent = 0, g_pickRecv = 0, g_pickApplied = 0, g_pickUnknown = 0, g_pickWaiting = 0,
                     g_pickGaveUp = 0;
static const PickupType* PickupFind(uint32_t pcId)
{
    int lo = 0, hi = (int)(sizeof(kPickupTypes) / sizeof(kPickupTypes[0])) - 1;
    while (lo <= hi)
    {
        const int m = (lo + hi) / 2;
        if (kPickupTypes[m].pcId == pcId) return &kPickupTypes[m];
        if (kPickupTypes[m].pcId < pcId)
            lo = m + 1;
        else
            hi = m - 1;
    }
    return nullptr;
}
// Fires this type's own removal pins on the copy in `inst`. Returns how many were delivered
static int PickupApplyAt(const PickupType* t, uint32_t inst, uint32_t pcInst)
{
    int done = 0;
    for (int k = 0; k < t->count; k++)
    {
        const PickupTarget& tg = kPickupTargets[t->first + k];
        if (PinDeliver(((uint64_t)inst << 32) | tg.ent, tg.pin) == 1) done++;
    }
    // Marks it collected: the value that its own `collect` writes
    if (done && pcInst)
        if (const uintptr_t pn = NodeOfHandle(((uint64_t)pcInst << 32) | kPickupPersistId, kTypeVarInt)) __try
            {
                *reinterpret_cast<volatile int32_t*>(pn + 0x20) = -2;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
            }
    return done;
}
static bool PickupApply(const PickJob& j) // False = not found here yet
{
    const PickupType* t = PickupFind((uint32_t)j.parent);
    if (!t) return true;
    if (!PickupApplyAt(t, (uint32_t)(j.parent >> 32), (uint32_t)(j.item >> 32))) return false;
    InterlockedIncrement(&g_pickApplied);
    return true;
}
static void PickupOnTake(uint64_t item, uint64_t parent) // This player took a placed pickup
{
    const PickupType* t = parent ? PickupFind((uint32_t)parent) : nullptr;
    if (!t)
    {
        InterlockedIncrement(&g_pickUnknown);
        ItemLog(LG_PICK_UNKNOWN, (uint32_t)(parent >> 32), (uint32_t)parent);
        return;
    }
    ItemOut* o = ItemOutNext();
    if (!o) return;
    o->what = IO_PICK_SEND;
    o->pick.parent = parent;
    o->pick.item = item;
    strncpy_s(o->text, t->name, _TRUNCATE);
    ItemOutDone();
    InterlockedIncrement(&g_pickSent);
}
static void PickupOnMsg(const PickMsg& m) // The partner took a placed pickup
{
    InterlockedIncrement(&g_pickRecv);
    const PickupType* t = PickupFind((uint32_t)m.parent);
    if (!t)
    {
        ItemLog(LG_PICK_NOTYPE, (uint32_t)(m.parent >> 32), (uint32_t)m.parent);
        return;
    }
    const PickJob j = {m.parent, m.item, g_itemGen, GetTickCount() | 1};
    const bool now = PickupApply(j);
    if (!now)
    { // Not loaded here yet: tried again every 2 s for 10 minutes, or until the level changes
        if (g_pickWaitN < PICK_WAIT_MAX)
            g_pickWait[g_pickWaitN++] = j;
        else
        {
            int o = 0;
            for (int i = 1; i < g_pickWaitN; i++)
                if ((int32_t)(g_pickWait[i].firstMs - g_pickWait[o].firstMs) < 0) o = i;
            g_pickWait[o] = j;
        }
    }
    ItemLog(LG_PICK_RECV, (uint32_t)(m.parent >> 32), now ? 1 : 0, 0, nullptr, t->name);
}
// Set by the main loop: the partner is in this level, and relay_items is on for both
static volatile bool g_itemsLink = false;
static volatile long g_itemReload = 0; // Counted by the main loop: reloads of the same level (ItemsReloadPoll)
static void ItemsTick() // Engine thread (EngineTick)
{
    static long s_lv = -1, s_rl = 0;
    if (g_levelVer != s_lv || g_itemReload != s_rl)
    { // A new level, or this one loaded again: its containers and pickups are different ones
        if (g_levelVer == s_lv)
        {
            ItemLog(LG_RESET, 0, 1);
            SpotsReset();
        }
        s_lv = g_levelVer;
        s_rl = g_itemReload;
        InterlockedIncrement(&g_itemGen);
        g_lootN = 0;
        g_lootRebuildN = 0;
        g_lootLkN = 0;
        g_pickWaitN = 0;
        g_lootRetryN = 0;
        memset(g_lootEcho, 0, sizeof(g_lootEcho));
        LootPendLock();
        g_lootPendN = 0;
        g_lootFillN = 0;
        g_lootPreAppliedN = 0;
        memset(g_lootSwallow, 0, sizeof(g_lootSwallow));
        LootPendUnlock();
        g_iinTail = g_iinHead; // The partner's messages that were held for the old level are dropped
    }
    static bool s_on = false;
    const bool on = g_itemsLink;
    if (on && !s_on) LootSendClaims();
    s_on = on;
    LootFillTick();
    if (g_lootRetryN)
    { // Changes that found the swallow table full are done again as a whole
        LootRetry r[16];
        const int n = g_lootRetryN;
        memcpy(r, g_lootRetry, sizeof(LootRetry) * n);
        g_lootRetryN = 0;
        for (int k = 0; k < n; k++)
            if (r[k].gen == g_itemGen)
            {
                g_lootTriesNow = r[k].tries;
                InterlockedIncrement(&g_lootRetried);
                LootApplyNow(r[k].m);
            }
        g_lootTriesNow = 0;
    }
    while (g_ievtTail != g_ievtHead)
    { // What this game's containers and pickups did
        const ItemEvt e = g_ievt[g_ievtTail & (ITEM_EVT_RING - 1)];
        MemoryBarrier();
        g_ievtTail++;
        if (e.gen != g_itemGen) continue;
        if (e.kind == IE_EMPTIED)
        {
            if (LootRec* r = LootFind(e.h, true)) r->emptied = true;
            continue;
        }
        if (e.kind == IE_STARTED)
            LootOnStarted(e.h, on); // Also without the partner: the claim is kept until they arrive
        else if (e.kind == IE_COLLECT)
            LootOnCollect(e.h, e.slot, on);
        else if (e.kind == IE_PICKUP && !SpotsOnTake(e.h) && on)
            PickupOnTake(e.h, e.parent); // A pickup that is taken while the partner is elsewhere isn't sent
    }
    while (on && g_iinTail != g_iinHead)
    { // The partner's messages. While the link is down they are held, so that nothing is lost. A reset drops them.
        if (g_lootRetryN || LootSwallowFree() < 4) break; // A batch of messages waits until the swallow table has room
        const ItemIn& in = g_iin[g_iinTail & (ITEM_IN_RING - 1)];
        MemoryBarrier();
        if (in.what == 1)
            LootOnMsg(in.loot);
        else if (in.what == 2)
            PickupOnMsg(in.pick);
        g_iinTail++;
    }
    LootLockTick(on);
    while (g_ovBackTail != g_ovBackHead)
    { // Takes that the menu couldn't show go to the slot
        const OvJob j = g_ovBack[g_ovBackTail & 15];
        MemoryBarrier();
        g_ovBackTail++;
        if (j.gen == g_itemGen) OvSlotTake(j);
    }
    for (;;)
    { // Jobs that the menu never picked up, because it closed before its next tick
        const long t = g_ovJobTail;
        if (t == g_ovJobHead) break;
        const OvJob j = g_ovJobs[t & 15];
        MemoryBarrier();
        if (GetTickCount() - j.ms < 3000) break;
        if (!OvPop(t)) continue;
        InterlockedIncrement(&g_ovStale);
        if (j.gen == g_itemGen && j.kind == 0) OvSlotTake(j);
    }
    const DWORD now = GetTickCount();
    for (int i = 0; i < g_lootRebuildN;)
    { // The menu is rebuilt from the shared contents if it is still open
        LootRebuild& r = g_lootRebuild[i];
        if ((int32_t)(now - r.due) < 0)
        {
            i++;
            continue;
        }
        if (r.gen == g_itemGen && OvShows(r.inst) &&
            PinDeliver(((uint64_t)r.inst << 32) | kLootUiContainer, kPinStart) == 1)
            InterlockedIncrement(&g_ovRebuilds);
        g_lootRebuild[i] = g_lootRebuild[--g_lootRebuildN];
    }
    static DWORD s_pickMs = 0;
    if (g_pickWaitN && now - s_pickMs >= 2000)
    {
        s_pickMs = now;
        for (int i = 0; i < g_pickWaitN;)
        {
            const PickJob& j = g_pickWait[i];
            if (j.gen != g_itemGen || MsAge(j.firstMs, now) > 600000)
            {
                if (j.gen == g_itemGen) InterlockedIncrement(&g_pickGaveUp);
                g_pickWait[i] = g_pickWait[--g_pickWaitN];
                continue;
            }
            if (PickupApply(j))
            {
                g_pickWait[i] = g_pickWait[--g_pickWaitN];
                continue;
            }
            i++;
        }
    }
    g_pickWaiting = g_pickWaitN;
}

// ---- the main loop ----
static void ItemsOnLootPacket(const unsigned char* p, int n)
{
    if (n < (int)sizeof(LootMsg))
    {
        InterlockedIncrement(&g_netShort);
        return;
    }
    const long h = g_iinHead;
    if (h - g_iinTail >= ITEM_IN_RING)
    {
        InterlockedIncrement(&g_iinFull);
        return;
    }
    ItemIn& in = g_iin[h & (ITEM_IN_RING - 1)];
    in.what = 1;
    memcpy(&in.loot, p, sizeof(LootMsg));
    for (int s = 0; s < 3; s++) in.loot.slots[s].name[sizeof(in.loot.slots[s].name) - 1] = 0;
    MemoryBarrier();
    g_iinHead = h + 1;
}
static void ItemsOnPickPacket(const unsigned char* p, int n)
{
    if (n < (int)sizeof(PickMsg))
    {
        InterlockedIncrement(&g_netShort);
        return;
    }
    const long h = g_iinHead;
    if (h - g_iinTail >= ITEM_IN_RING)
    {
        InterlockedIncrement(&g_iinFull);
        return;
    }
    ItemIn& in = g_iin[h & (ITEM_IN_RING - 1)];
    in.what = 2;
    memcpy(&in.pick, p, sizeof(PickMsg));
    MemoryBarrier();
    g_iinHead = h + 1;
}
static void ItemsDescribe(const LootMsg& m, char* out, int n)
{
    int w = 0;
    out[0] = 0;
    for (int s = 0; s < 3 && w < n - 1; s++)
    {
        const int r = m.slots[s].nameHandle
                          ? sprintf_s(out + w, n - w, "%s%s x%d", s ? ", " : "", m.slots[s].name, m.slots[s].qty)
                          : sprintf_s(out + w, n - w, "%s-", s ? ", " : "");
        if (r < 0) break;
        w += r;
    }
}
// Main loop: notices that the same level was loaded again. There are two signs:
// - The local player was gone for 2 s (the loading screen). A player who is replaced within a moment (a change of
//   clothes or the suit in Missions 1 and 2) keeps everything.
// - A Continue, from the game over or the pause menu, restores the world in place, often with the same player object: a
//   living player after a dead one. It counts once for each death. The death is remembered across a gap without a
//   player, and a gap that began dead isn't counted again by the 2 s rule.
static void ItemsReloadPoll()
{
    static uintptr_t s_pl = 0;
    static DWORD s_goneMs = 0;
    static bool s_gone = false, s_dead = false;
    const uintptr_t pl = LocalPlayer();
    if (pl)
    {
        const bool dead = g_selfOver; // Dead, or alive at the game over after the partner's death
        if (s_dead && !dead)
        {
            s_gone = false;
            InterlockedIncrement(&g_itemReload);
        } // A Continue
        s_dead = dead;
    }
    if (pl != s_pl)
    {
        if (s_pl && !pl)
        {
            if (!s_dead)
            {
                s_gone = true;
                s_goneMs = GetTickCount();
            }
        }
        else if (pl)
            s_gone = false;
        s_pl = pl;
    }
    if (s_gone && GetTickCount() - s_goneMs >= 2000)
    {
        s_gone = false;
        InterlockedIncrement(&g_itemReload);
    }
}
static void ItemsPump(bool link) // Main loop
{
    ItemsReloadPoll();
    {
        // No link while either player is dead: until its Continue resets them, a dead player's machine has the records
        // of the old world. Both sides hold and nothing is sent. When both are alive again the link comes back, and the
        // claims go out as they are then.
        if (g_selfOver || PartnerOver()) link = false;
    }
    g_itemsLink = link;
    while (g_ioutTail != g_ioutHead)
    {
        const ItemOut o = g_iout[g_ioutTail & (ITEM_OUT_RING - 1)];
        MemoryBarrier();
        g_ioutTail++;
        if (o.what == IO_LOOT_SEND)
        {
            LootMsg m = o.loot;
            NetHeader(m.h, NK_LOOT);
            if (link) cooplink::SendReliable(&m, sizeof(m));
            continue;
        }
        if (o.what == IO_PICK_SEND)
        {
            PickMsg m = o.pick;
            NetHeader(m.h, NK_PICKUP);
            const bool sent = link && cooplink::SendReliable(&m, sizeof(m));
            static int s_said = 0;
            if (s_said < 12)
            {
                s_said++;
                printf("[pickup] took %s (%08X, placed in the level) -- %s\n", o.text, (unsigned)(m.parent >> 32),
                    sent ? "removed for the partner too" : "not sent (no partner in your level)");
            }
            continue;
        }
        static int s_lines = 0;
        if (s_lines >= 60) continue; // Only the first 60 lines are printed; the statistics count the rest
        s_lines++;
        char d[200];
        ItemsDescribe(o.loot, d, sizeof(d));
        switch (o.code)
        {
        case LG_CLAIM:
            printf("[loot] %08X opened here first: %s -- %s\n", o.a, d,
                o.b == 1   ? "sent: the partner's copy holds the same"
                : o.b == 2 ? "sent now the partner is here"
                           : "kept for when the partner comes into your level");
            break;
        case LG_NOREAD: printf("[loot] !! %08X started, but its slots don't read (another layout?)\n", o.a); break;
        case LG_PREAPPLIED:
            printf("[loot] %08X opened on the partner's contents (written in after its own draw): %s\n", o.a, d);
            break;
        case LG_ADOPTED: printf("[loot] %08X loaded here -- the partner's contents go in: %s\n", o.a, d); break;
        case LG_TAKE:
            printf("[loot] you took slot %d of %08X -- emptied for the partner too\n", o.slot + 1, o.a);
            break;
        case LG_ECHO:
            printf("[loot] slot %d of %08X: the partner's take finished here (not sent back)\n", o.slot + 1, o.a);
            break;
        case LG_RECV_TAKE: printf("[loot] the partner took slot %d of %08X -- emptied here\n", o.slot + 1, o.a); break;
        case LG_RECV_PEND_TAKE:
            printf("[loot] the partner took slot %d of %08X (not opened here yet: it opens without it)\n", o.slot + 1,
                o.a);
            break;
        case LG_RECV_GO: printf("[loot] the partner opened %08X first: their contents go in here: %s\n", o.a, d); break;
        case LG_RECV_PEND:
            printf("[loot] the partner opened %08X first: %s -- kept until you open it\n", o.a, d);
            break;
        case LG_RECV_TIE:
            printf(
                "[loot] the partner's draw for %08X ignored: you both opened it at once, the host's stands (yours sent again)\n",
                o.a);
            break;
        case LG_RESENT:
            printf("[loot] the partner is back in your level: %u container(s) you opened first sent again\n", o.a);
            break;
        case LG_RESET:
            printf("[loot] your level reloaded (a load, or a Continue): its containers and pickups start over\n");
            break;
        case LG_LOCK: printf("[loot] the partner is searching %08X -- locked here\n", o.a); break;
        case LG_UNLOCK: printf("[loot] the partner closed %08X -- unlocked here\n", o.a); break;
        case LG_NOLOCK:
            printf("[loot] the partner %s %08X -- it's empty here: no lock (its light stays on empty)\n",
                o.b == 2 ? "is searching" : "closed", o.a);
            break;
        case LG_MISMATCH:
            printf(
                "[loot] !! %08X slot %d: the partner's '%s' is '%s' under that name here (handle %08X) -- left as it is\n",
                o.a, o.slot + 1, o.text, o.text2, o.b);
            break;
        case LG_FAILED: printf("[loot] !! %08X slot %d: its variables don't resolve here\n", o.a, o.b + 1); break;
        case LG_PICK_UNKNOWN:
            printf(
                "[pickup] took a pickup of a kind this build doesn't know (placement %08X:%08X) -- not removed for the partner\n",
                o.a, o.b);
            break;
        case LG_PICK_NOTYPE:
            printf("[pickup] the partner took a pickup of a kind this build doesn't know (%08X:%08X) -- left here\n",
                o.a, o.b);
            break;
        case LG_PICK_RECV:
            printf("[pickup] the partner took %s (%08X) -- %s\n", o.text, o.a,
                o.b ? "removed here" : "not loaded here yet: removed when it loads");
            break;
        }
    }
    while (g_ovSeenTail != g_ovSeenHead)
    {
        const OvSeen m = g_ovSeen[g_ovSeenTail & 7];
        MemoryBarrier();
        g_ovSeenTail++;
        static int s_said = 0;
        if (s_said < 30)
        {
            s_said++;
            printf(
                "[loot] the menu shows %08X: item %d x%d, item %d x%d, item %d x%d (the same ids on both machines = the same items)\n",
                m.inst, m.id[0], m.qty[0], m.id[1], m.qty[1], m.id[2], m.qty[2]);
        }
    }
}
static void ItemsStatsLine() // Part of the statistics logged every 30 s
{
    if (!(g_lootClaims | g_lootAdopted | g_lootTakesSent | g_lootTakesApplied | g_pickSent | g_pickRecv |
            g_lootLocksSent))
        return;
    printf(
        "[loot] containers: opened here first %ld, the partner's adopted %ld (%ld held draws), ties %ld | takes: yours %ld, the partner's %ld (%ld played live in your menu, %ld already taken, %ld via the slot) | locks: yours %ld, held here now %ld | written %ld, failed %ld, names not shared %ld, the same again %ld | menu starts kept shut %ld (table full %ld: applied again %ld, lost %ld) | rings full %ld/%ld/%ld\n",
        (long)g_lootClaims, (long)g_lootAdopted, (long)g_itemHolds, (long)g_lootTies, (long)g_lootTakesSent,
        (long)g_lootTakesApplied, (long)g_ovLiveTakes, (long)g_ovAlready,
        (long)(g_ovClosed + g_ovNotListed + g_ovStale), (long)g_lootLocksSent, (long)g_lootLocksHeld,
        (long)g_lootApplied, (long)g_lootFailed, (long)g_lootMismatch, (long)g_lootSame, (long)g_lootSwallowed,
        (long)g_lootSwallowFull, (long)g_lootRetried, (long)g_lootRetryLost, (long)g_ievtFull, (long)g_iinFull,
        (long)g_ioutFull);
    printf(
        "[pickup] placed pickups: yours %ld sent (%ld of a kind not known) | the partner's %ld: removed here %ld, waiting to load %ld, given up %ld | pins delivered %ld, not found %ld, faults %ld\n",
        (long)g_pickSent, (long)g_pickUnknown, (long)g_pickRecv, (long)g_pickApplied, (long)g_pickWaiting,
        (long)g_pickGaveUp, (long)g_pinDelivered, (long)g_pinUnres, (long)g_pinFaults);
}
// Hooks the loot menu's tick, for the partner's takes in an open menu, the lock and the log of what it shows
static bool InstallItemsHook(GameBase base)
{
    // VA 0x84BBE0 begins: sub esp,0x18; push ebx; push esi; push edi; xor ebx,ebx
    static const unsigned char pTick[] = {0x83, 0xEC, 0x18, 0x53, 0x56, 0x57, 0x33, 0xDB};
    char s[26] = "";
    if (!SafeCopy(base + RVA_STR_TAKEANIM, s, 25) || strcmp(s, "PlayTakeItemAnimFromIndex")) return false;
    static const unsigned char pInv[] = {0x6A, 0xFF, 0x68}; // push -1; push <SEH handler, relocated: not compared>
    if (!BytesAt(base + RVA_OV_INVOKE_SI, pInv, 3)) return false;
    const LPVOID t = reinterpret_cast<LPVOID>(base + RVA_OV_TICK);
    return BytesAt(base + RVA_OV_TICK, pTick, 8) &&
           MH_CreateHook(t, &hOvTick, reinterpret_cast<LPVOID*>(&oOvTick)) == MH_OK && MH_EnableHook(t) == MH_OK;
}
