#pragma once
// Logs how an automatic door reacts to the partner's body. A diagnosis tool: its hooks only read.
//
// An automatic door (Door_Package) opens through its AutomaticDoorSensor, a box volume. The hooks follow the way from
// there to the door:
// - ENTER, exit: a Havok phantom (listener vtable 0x12F9600, slot 0x44) calls TriggerEnter or TriggerExit for any body
//   that has a physics record. That calls send_message (VA 0x930640) with the volume's handle as the target, the body's
//   as the source and the kind 0x1000000 (enter). send_message looks both up (VA 0x9236A0) and posts nothing if one is
//   missing.
// - SENSOR: the message reached the volume, which fires its event.
// - DOOR: the door evaluates who is at it, and looks the handles up again for its filter.
//
// What the log tells about the partner's body (HER). No ENTER: physics doesn't report it. ENTER but no SENSOR:
// send_message dropped it. SENSOR, then DOOR with HER inside, ret 0, closed and not LOCKED: the door's own filter
// refuses it. ret 1, still closed and waiting: the door waits for a zone.
//
// The hooks run on any thread (Havok's workers too) and fill a lock-free ring, the main loop prints. coop.ini
// door_probe = 0: not installed.
#include "core/entity.h"
#include "partner/partner.h" // The partner's body and handle, and hRefByHandle, which counts the lookups of that handle

#define DP_RVA_TRIG_ENTER 0x3F1E50 // VA 0x7F1E50 __thiscall(listener, u32 volume record, u32 object record) ret 8
#define DP_RVA_TRIG_EXIT 0x3F1F60 // VA 0x7F1F60, the same arguments, ret 8
// VA 0x425C20 __thiscall(node+0x18, holder*, holder* context) ret 8: a box volume's callback (interface slot 0x280,
// shared by UiSelectionBox and CameraCollisionBox). It puts the instigator on the list of who is inside or takes it
// off, and fires the volume's event. The context: +8 the instigator, +0x20 the flags (0x11000000 enter, 0x12000000
// exit)
#define DP_RVA_VOL_CB 0x025C20
// VA 0x4E6EE0 __thiscall(door node, holder* door, holder* context) ret 8 -> al: a door's evaluation (12 callers: its
// trigger, request_lock, request_unlock, request_open and others). The list of who is at the door: node+0x14 -> {+8 the
// count, +0xC 8-byte handles}
#define DP_RVA_DOOR_EVAL 0x0E6EE0
// VA 0x1708838: the physics records, 0x30 bytes each: +0xC the handle {own id, instance id}, for a character its level
// handle (chr+0x54)
#define DP_RVA_PHYS_RECS 0x1308838
#define DP_RVA_PHYS_CAP 0x130883C // VA 0x170883C: their count (3000)
#define DP_RVA_TRIGMGR 0x134EF40 // VA 0x174EF40: +0xB8 the mode (2: the two triggers and the doors' logic do nothing)
#define DP_ID_SENSOR 0x240F37FBu // Door_Package/AutomaticDoorSensor (the same id in every level)
#define DP_ID_VICINITY 0xDEA97DC2u // Door_Package/NPCInDoorVicinity
#define DP_TYPE_DOOR 0xAF6549BBu // The type of a door node (node+0x10). Its state word is at node+4, with the DS_ bits
#define DS_LOCKED 0x00000200u
#define DS_CLOSED 0x00000040u
#define DS_OPEN 0x00000020u
#define DS_OPENING 0x00010000u
#define DS_CLOSING 0x00020000u
#define DS_WAIT 0x00040000u
#define DS_B19 0x00080000u // With this bit the door doesn't wait for a zone. Its meaning isn't known

enum : uint8_t
{
    DP_ENTER = 1,
    DP_EXIT,
    DP_SENSOR,
    DP_DOOR
};
enum : uint8_t
{
    DPW_OTHER,
    DPW_YOU,
    DPW_HER
};
struct DpEvt
{
    volatile long seq;
    uint8_t kind, ret, who, pad;
    uint32_t t, a, b, s0, s1, flags, n, caller;
    uint64_t h1, h2, h3;
};
#define DP_RING 256
static DpEvt g_dp[DP_RING];
static volatile long g_dpHead = 0;
static long g_dpTail = 0;
static volatile bool g_dpOn = false;
static volatile long g_dpDrop = 0, g_dpFault = 0;
// The arrays are counted by who it was (DPW_*)
static volatile long g_dpEnter[3], g_dpSensor[3], g_dpDoorN = 0, g_dpDoorHer = 0, g_dpDoorHerOpened = 0;
static volatile long g_dpSaid[4][3]; // How many came, by kind and by who (DpWant)
static volatile LONG64 g_dpMe = 0; // This player's handle (the main loop keeps it)

// A bounded ring for many producers (Vyukov's). Its sequence numbers are set at install
static DpEvt* DpClaim(long* pos)
{
    long p = g_dpHead;
    for (int tries = 0; tries < 64; tries++)
    {
        DpEvt& s = g_dp[p & (DP_RING - 1)];
        const long d = s.seq - p;
        if (d == 0)
        {
            if (InterlockedCompareExchange(&g_dpHead, p + 1, p) == p)
            {
                *pos = p;
                return &s;
            }
            p = g_dpHead;
        }
        else if (d < 0)
            break;
        else
            p = g_dpHead;
    }
    InterlockedIncrement(&g_dpDrop);
    return nullptr;
}
static inline void DpPublish(DpEvt* s, long p)
{
    MemoryBarrier();
    s->seq = p + 1;
}
static inline uint8_t DpWho(uint64_t h)
{
    const uint64_t me = (uint64_t)InterlockedCompareExchange64(&g_dpMe, 0, 0);
    return h == kPartnerHandle || h == kHerDoorHandle ? DPW_HER : (me && h == me) ? DPW_YOU : DPW_OTHER;
}
// Who a context's instigator is: by its handle, or by the character that its holder holds
static inline uint8_t DpWhoIns(uintptr_t ins, uint64_t ih)
{
    const uint8_t w = DpWho(ih);
    if (w != DPW_OTHER) return w;
    uintptr_t t = 0;
    if (ins < 0x10000 || !SafeRead(ins + 0xC, &t) || t < 0x10000) return DPW_OTHER;
    const uintptr_t her = g_partnerChr, me = g_localChr;
    return (her && t == her) ? DPW_HER : (me && t == me) ? DPW_YOU : DPW_OTHER;
}
// Of each kind all events of the partner's body go into the ring, the first 6 of this player (to show that it works)
// and the first 3 of the others
static inline bool DpWant(uint8_t kind, uint8_t who)
{
    const long n = InterlockedIncrement(&g_dpSaid[kind & 3][who]);
    return who == DPW_HER || n <= (who == DPW_YOU ? 6 : 3);
}
static inline uint64_t DpRecHandle(uint32_t idx)
{
    uintptr_t arr = 0;
    uint32_t cap = 0;
    uint64_t h = 0;
    if (!SafeRead(g_base + DP_RVA_PHYS_RECS, &arr) || !arr || !SafeCopy(g_base + DP_RVA_PHYS_CAP, &cap, 4) ||
        idx >= cap)
        return 0;
    SafeCopy(arr + idx * 0x30 + 0xC, &h, 8);
    return h; // {own id, instance id}, laid out as kPartnerHandle is
}
static inline uint32_t DpMode()
{
    uintptr_t m = 0;
    uint32_t v = 0;
    if (SafeRead(g_base + DP_RVA_TRIGMGR, &m) && m) SafeCopy(m + 0xB8, &v, 4);
    return v;
}

typedef void(__fastcall* tDpTrig)(void* self, void* edx, uint32_t volRec, uint32_t objRec);
static tDpTrig oDpEnter = nullptr, oDpExit = nullptr;
static void DpTrig(uint8_t kind, uint32_t vol, uint32_t obj)
{
    const uint64_t vh = DpRecHandle(vol);
    const uint32_t vid = (uint32_t)vh;
    if (vid != DP_ID_SENSOR && vid != DP_ID_VICINITY) return; // Only a door's volumes
    const uint64_t oh = DpRecHandle(obj);
    const uint8_t who = DpWho(oh);
    if (kind == DP_ENTER) InterlockedIncrement(&g_dpEnter[who]);
    if (!DpWant(kind, who)) return;
    long p;
    DpEvt* e = DpClaim(&p);
    if (!e) return;
    e->kind = kind;
    e->who = who;
    e->t = GetTickCount();
    e->a = vol;
    e->b = obj;
    e->h1 = vh;
    e->h2 = oh;
    e->flags = DpMode();
    DpPublish(e, p);
}
static void __fastcall hDpEnter(void* self, void* edx, uint32_t vol, uint32_t obj)
{
    if (g_dpOn)
    {
        __try
        {
            DpTrig(DP_ENTER, vol, obj);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            InterlockedIncrement(&g_dpFault);
        }
    }
    t_dpInTrig = 1;
    oDpEnter(self, edx, vol, obj);
    t_dpInTrig = 0; // hRefByHandle (partner.h) counts the lookups of the partner's handle in between
}
static void __fastcall hDpExit(void* self, void* edx, uint32_t vol, uint32_t obj)
{
    if (g_dpOn)
    {
        __try
        {
            DpTrig(DP_EXIT, vol, obj);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            InterlockedIncrement(&g_dpFault);
        }
    }
    oDpExit(self, edx, vol, obj);
}

typedef uint8_t(__fastcall* tDpVolCb)(void* iface, void* edx, uintptr_t* vol, uintptr_t* ctxHolder);
static tDpVolCb oDpVolCb = nullptr;
static uint8_t __fastcall hDpVolCb(void* iface, void* edx, uintptr_t* vol, uintptr_t* ctxHolder)
{
    if (g_dpOn) __try
        {
            const uintptr_t node = reinterpret_cast<uintptr_t>(iface) - 0x18;
            uint32_t own = 0;
            if (SafeCopy(node + 0xC, &own, 4) && (own == DP_ID_SENSOR || own == DP_ID_VICINITY))
            {
                uintptr_t ctx = 0, ins = 0;
                uint32_t fl = 0;
                if (ctxHolder && SafeRead(reinterpret_cast<uintptr_t>(ctxHolder), &ctx) && ctx)
                {
                    SafeCopy(ctx + 0x20, &fl, 4);
                    SafeRead(ctx + 8, &ins);
                }
                const uint64_t ih = ins ? HandleObjHandle(ins) : 0;
                const uint8_t who = DpWhoIns(ins, ih);
                InterlockedIncrement(&g_dpSensor[who]);
                long p;
                DpEvt* e = DpWant(DP_SENSOR, who) ? DpClaim(&p) : nullptr;
                if (e)
                {
                    e->kind = DP_SENSOR;
                    e->who = who;
                    e->t = GetTickCount();
                    e->flags = fl;
                    e->h1 = NodeHandle(node);
                    e->h2 = ih;
                    e->a = own;
                    DpPublish(e, p);
                }
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            InterlockedIncrement(&g_dpFault);
        }
    return oDpVolCb(iface, edx, vol, ctxHolder);
}

typedef uint8_t(__fastcall* tDpDoor)(void* node, void* edx, uintptr_t* door, uintptr_t* ctxHolder);
static tDpDoor oDpDoor = nullptr;
static uint8_t __fastcall hDpDoor(void* nodeP, void* edx, uintptr_t* door, uintptr_t* ctxHolder)
{
    const uintptr_t node = reinterpret_cast<uintptr_t>(nodeP);
    uint32_t type = 0, s0 = 0, n = 0, fl = 0;
    uint64_t h0 = 0, ih = 0;
    bool her = false, mine = false, ok = false;
    if (g_dpOn) __try
        {
            if (SafeCopy(node + 0x10, &type, 4) && type == DP_TYPE_DOOR && SafeCopy(node + 4, &s0, 4))
            {
                ok = true;
                uintptr_t v = 0, d = 0, ctx = 0, ins = 0;
                // The list of who is at the door: node+0x14 -> {+8 the count, +0xC 8-byte handles}. Only the first 16
                // are looked at
                if (SafeRead(node + 0x14, &v) && v && SafeCopy(v + 8, &n, 4) && SafeRead(v + 0xC, &d) && d)
                    for (uint32_t i = 0; i < n && i < 16; i++)
                    {
                        uint64_t h = 0;
                        if (SafeCopy(d + i * 8, &h, 8))
                        {
                            if (!i) h0 = h;
                            const uint8_t w = DpWho(h);
                            her |= w == DPW_HER;
                            mine |= w == DPW_YOU;
                        }
                    }
                if (ctxHolder && SafeRead(reinterpret_cast<uintptr_t>(ctxHolder), &ctx) && ctx)
                {
                    SafeCopy(ctx + 0x20, &fl, 4);
                    if (SafeRead(ctx + 8, &ins) && ins) ih = HandleObjHandle(ins);
                }
                const uint8_t wi = ins ? DpWhoIns(ins, ih) : DPW_OTHER;
                her |= wi == DPW_HER;
                mine |= wi == DPW_YOU;
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            InterlockedIncrement(&g_dpFault);
            ok = false;
        }
    t_dpInDoor = her ? 1 : 0;
    const uint8_t r = oDpDoor(nodeP, edx, door, ctxHolder);
    t_dpInDoor = 0;
    if (ok) __try
        {
            InterlockedIncrement(&g_dpDoorN);
            uint32_t s1 = 0;
            SafeCopy(node + 4, &s1, 4);
            if (her)
            {
                InterlockedIncrement(&g_dpDoorHer);
                if (r && !(s0 & DS_OPEN) && (s1 & (DS_OPEN | DS_OPENING))) InterlockedIncrement(&g_dpDoorHerOpened);
            }
            const uint8_t who = her ? DPW_HER : mine ? DPW_YOU : DPW_OTHER;
            long p;
            DpEvt* e = DpWant(DP_DOOR, who) ? DpClaim(&p) : nullptr;
            if (e)
            {
                e->kind = DP_DOOR;
                e->who = who;
                e->t = GetTickCount();
                e->ret = r;
                e->s0 = s0;
                e->s1 = s1;
                e->n = n;
                e->flags = fl;
                e->h1 = NodeHandle(node);
                e->h2 = ih;
                e->h3 = h0;
                e->caller = (uint32_t)(reinterpret_cast<uintptr_t>(_ReturnAddress()) - g_base);
                DpPublish(e, p);
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            InterlockedIncrement(&g_dpFault);
        }
    return r;
}

// Checks the bytes of all four before the first hook goes in. Returns how many went in
static int InstallDoorProbe(GameBase base)
{
    static const unsigned char kTrig[8] = {0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x6A,
        0xFF}; // +0: mov eax,fs:[0]; push -1 (then push <SEH handler, relocated>)
    static const unsigned char kSeh0[3] = {
        0x6A, 0xFF, 0x68}; // +0: push -1; push <SEH handler: +3..+6 relocated, not compared>
    static const unsigned char kSeh7[8] = {
        0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x50, 0x64}; // +7: mov eax,fs:[0]; push eax; mov fs:[0],esp
    for (int k = 0; k < DP_RING; k++) g_dp[k].seq = k;
    LPVOID en = reinterpret_cast<LPVOID>(base + DP_RVA_TRIG_ENTER),
           ex = reinterpret_cast<LPVOID>(base + DP_RVA_TRIG_EXIT);
    LPVOID cb = reinterpret_cast<LPVOID>(base + DP_RVA_VOL_CB), ev = reinterpret_cast<LPVOID>(base + DP_RVA_DOOR_EVAL);
    const bool gEn = BytesAt(base + DP_RVA_TRIG_ENTER, kTrig, 8), gEx = BytesAt(base + DP_RVA_TRIG_EXIT, kTrig, 8);
    const bool gCb = BytesAt(base + DP_RVA_VOL_CB, kSeh0, 3) && BytesAt(base + DP_RVA_VOL_CB + 7, kSeh7, 8);
    const bool gEv = BytesAt(base + DP_RVA_DOOR_EVAL, kSeh0, 3) && BytesAt(base + DP_RVA_DOOR_EVAL + 7, kSeh7, 8);
    int n = 0;
    if (gEn && MH_CreateHook(en, &hDpEnter, reinterpret_cast<LPVOID*>(&oDpEnter)) == MH_OK &&
        MH_EnableHook(en) == MH_OK)
        n++;
    if (gEx && MH_CreateHook(ex, &hDpExit, reinterpret_cast<LPVOID*>(&oDpExit)) == MH_OK && MH_EnableHook(ex) == MH_OK)
        n++;
    if (gCb && MH_CreateHook(cb, &hDpVolCb, reinterpret_cast<LPVOID*>(&oDpVolCb)) == MH_OK &&
        MH_EnableHook(cb) == MH_OK)
        n++;
    if (gEv && MH_CreateHook(ev, &hDpDoor, reinterpret_cast<LPVOID*>(&oDpDoor)) == MH_OK && MH_EnableHook(ev) == MH_OK)
        n++;
    return n;
}

static void DpStateStr(char* b, size_t cb, uint32_t s)
{
    sprintf_s(b, cb, "%08X%s%s%s%s%s%s%s", s, s & DS_LOCKED ? " LOCKED" : "", s & DS_CLOSED ? " closed" : "",
        s & DS_OPEN ? " open" : "", s & DS_OPENING ? " opening" : "", s & DS_CLOSING ? " closing" : "",
        s & DS_WAIT ? " waiting" : "", s & DS_B19 ? " b19" : "");
}
// Main loop: keeps this player's handle up to date for the hooks and prints what came, at most 12 lines in 5 s
static void DoorProbeTick()
{
    {
        const uintptr_t pl = LocalPlayer();
        uint64_t h = 0;
        if (pl) SafeCopy(pl + 0x54, &h, 8);
        InterlockedExchange64(&g_dpMe, (LONG64)h);
    }
    static DWORD s_win = 0;
    static int s_lines = 0;
    static long s_over = 0;
    const DWORD now = GetTickCount();
    static const char* const kWho[3] = {"", " = YOU", " = HER"};
    for (int k = 0; k < 64; k++)
    {
        DpEvt& s = g_dp[g_dpTail & (DP_RING - 1)];
        if (s.seq - (g_dpTail + 1) != 0) break;
        const DpEvt e = s;
        MemoryBarrier();
        s.seq = g_dpTail + DP_RING;
        g_dpTail++;
        if (now - s_win >= 5000)
        {
            if (s_over) printf("[doorprobe]   (%ld more not shown)\n", s_over);
            s_win = now;
            s_lines = 0;
            s_over = 0;
        }
        if (s_lines >= 12)
        {
            s_over++;
            continue;
        }
        s_lines++;
        char a[96], b[96];
        switch (e.kind)
        {
        case DP_ENTER:
        case DP_EXIT:
            printf(
                "[doorprobe] %s %s %08X:%08X (record %u) <- object %08X:%08X (record %u)%s | mode %u | her lookups in a volume's enter so far %ld\n",
                e.kind == DP_ENTER ? "ENTER" : "exit ", (uint32_t)e.h1 == DP_ID_SENSOR ? "door sensor" : "NPC vicinity",
                (unsigned)(e.h1 >> 32), (unsigned)e.h1, e.a, (unsigned)(e.h2 >> 32), (unsigned)e.h2, e.b,
                kWho[e.who % 3], e.flags, (long)g_dpTrigHerLookups);
            break;
        case DP_SENSOR:
            printf("[doorprobe] SENSOR %s %08X:%08X fired its event (%s, flags %08X), instigator %08X:%08X%s\n",
                e.a == DP_ID_SENSOR ? "door sensor" : "NPC vicinity", (unsigned)(e.h1 >> 32), (unsigned)e.h1,
                (e.flags & 0x0F000000) == 0x01000000   ? "enter"
                : (e.flags & 0x0F000000) == 0x02000000 ? "exit"
                                                       : "?",
                e.flags, (unsigned)(e.h2 >> 32), (unsigned)e.h2, kWho[e.who % 3]);
            break;
        case DP_DOOR:
            DpStateStr(a, sizeof(a), e.s0);
            DpStateStr(b, sizeof(b), e.s1);
            printf(
                "[doorprobe] DOOR %08X:%08X (from AI+0x%X) ret %u | %s -> %s | inside %u (first %08X:%08X)%s | instigator %08X:%08X, flags %08X | her lookups in a door's evaluation so far %ld\n",
                (unsigned)(e.h1 >> 32), (unsigned)e.h1, e.caller, e.ret, a, b, e.n, (unsigned)(e.h3 >> 32),
                (unsigned)e.h3,
                e.who == DPW_HER   ? " -- HER among them"
                : e.who == DPW_YOU ? " -- you among them"
                                   : "",
                (unsigned)(e.h2 >> 32), (unsigned)e.h2, e.flags, (long)g_dpDoorHerLookups);
            break;
        }
    }
}
static void DoorProbeStatsLine() // Part of the statistics that are printed every 30 s
{
    if (!g_dpOn || !(g_dpEnter[0] | g_dpEnter[1] | g_dpEnter[2] | g_dpDoorN)) return;
    printf(
        "[doorprobe] door volumes entered: by you %ld, by her %ld, by others %ld | their events fired: for you %ld, for her %ld, for others %ld | door evaluations %ld (with her %ld, opened for her %ld) | her lookups: in a volume's enter %ld, in a door's evaluation %ld | ring drops %ld, faults %ld\n",
        (long)g_dpEnter[1], (long)g_dpEnter[2], (long)g_dpEnter[0], (long)g_dpSensor[1], (long)g_dpSensor[2],
        (long)g_dpSensor[0], (long)g_dpDoorN, (long)g_dpDoorHer, (long)g_dpDoorHerOpened, (long)g_dpTrigHerLookups,
        (long)g_dpDoorHerLookups, (long)g_dpDrop, (long)g_dpFault);
}
