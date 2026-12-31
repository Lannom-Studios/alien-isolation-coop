#pragma once
// The gunfire of the host's NPCs on their copies, seen and heard where the host's shots are fired.
//
// A weapon reports what it does to its own script node: send_message with the weapon's handle (weapon+0x14) as target
// and source. The types: 0x14 fired, with its hit records; 0x3A reload started, 0x16 reload done; 0x12 / 0x13 aim
// started / stopped; 0x29 / 0x2A shooting started / finished. The node plays the muzzle flash, the smoke, the trail,
// the fire sound and the impact.
// The host takes the messages of its NPCs' weapons where they are sent. The client sends each to its copy's weapon when
// the playback reaches the moment it was sent on the host. For a shot it rebuilds the host's first hit record: the
// copy's weapon as the shooter, the raycast's own internals cleared, no damage (the hit itself travels on the bus,
// bus.h). It also plays the recoil on the copy's body. A shot never goes without a record: the node reads the first one
// and would crash the game.
// The hook on send_message also serves props.h (this player's own weapon), follow.h and doors.h.
// With relay_gunfire = 0 in the client's coop.ini the copies' weapons stay silent.
#include "world/bus.h"
#include "npc/hands.h"

// VA 0x930640 send_message __thiscall(entity manager, target, source, 0x100000 | type, size, data, double) ret 0x1C
#define RVA_SEND_MSG 0x530640
#define RVA_ENTITY_MGR 0x134EF40 // VA 0x174EF40: pointer to the entity manager (send_message's this)
#define RVA_CUR_WEAPON 0x382A40 // VA 0x782A40 __thiscall(inventory): the item in hand, or 0
#define RVA_SEC_RECOIL 0x254D20 // VA 0x654D20 __fastcall(the hands' second object): the recoil (type 4)
#define WEV_HITD 0x44544948u // 'HITD': the tag of a hit record (0x60 bytes)
static volatile bool g_wevOn = true; // coop.ini relay_gunfire
static bool g_wevOk = false; // The game's functions used here are as expected
// The events that a copy's weapon replays: its effects, its sounds and its reload. withData: the event goes with its
// data
static inline bool WevReplayable(unsigned t, bool* withData)
{
    const bool fx = t == 0x14 || t == 0x15 || t == 0x5C || t == 0x12 || t == 0x13 || t == 0x29 || t == 0x2A ||
                    t == 0x2E || t == 0x2F || t == 0x30 || t == 0x25 || t == 0x26 || t == 0x27 || t == 0x28 ||
                    t == 0x39 || t == 0x40;
    const bool wd = t == 0x3A || t == 0x7F || t == 0x80 || t == 0x3B || t == 0x16 || t == 0x17;
    if (withData) *withData = wd;
    return fx || wd;
}

// ---- the host: the weapons in its NPCs' hands, and their events where they are sent ----
// The body sampler fills the table.
struct WevTab
{
    volatile uintptr_t weapH;
    uint64_t id64;
}; // weapH is the key: written last, read first
static WevTab g_wtab[64];
static volatile int g_wtabN = 0;
static int g_wtabFill = 0;
static volatile long g_wevCap = 0, g_wevSent = 0, g_wevNoRec = 0, g_wevRecv = 0, g_wevPlayed = 0, g_wevNoWeapon = 0,
                     g_wevLate = 0, g_wevNoCopy = 0, g_wevFaults = 0, g_wevRecoils = 0, g_wevBad = 0;
static void WevTabBegin()
{
    g_wtabFill = 0;
} // The body sampler (the engine thread) starts a pass
static void WevTabAdd(uintptr_t chr, uintptr_t inv) // An NPC with its weapon in hand; inside the sampler's __try
{
    if (g_wtabFill >= 64 || !inv) return;
    const uintptr_t w = reinterpret_cast<uintptr_t(__fastcall*)(void*, void*)>(g_base + RVA_CUR_WEAPON)(
        reinterpret_cast<void*>(inv), nullptr);
    if (w < 0x10000) return;
    WevTab& e = g_wtab[g_wtabFill];
    const uintptr_t wh = w + 0x14;
    uint64_t id = 0;
    memcpy(&id, reinterpret_cast<const void*>(chr + OFF_CHR_LEVELHANDLE), 8);
    if (e.weapH != wh || e.id64 != id)
    {
        e.weapH = 0;
        MemoryBarrier();
        e.id64 = id;
        MemoryBarrier();
        e.weapH = wh;
    }
    g_wtabFill++;
}
static void WevTabEnd() // The end of a pass: empties the entries that it didn't fill
{
    const int n = g_wtabFill;
    for (int k = n; k < 64; k++)
        if (g_wtab[k].weapH) g_wtab[k].weapH = 0;
    MemoryBarrier();
    g_wtabN = n;
}
#pragma pack(push, 1)
struct WevMsg
{
    NetHdr h;
    uint64_t id64;
    uint32_t ms;
    uint8_t type, size, pad[2];
    uint8_t data[0x60];
}; // size: the bytes of data used (0x60: a hit record)
#pragma pack(pop)
struct WevSlot
{
    volatile long seq;
    WevMsg m;
};
static WevSlot g_wevOut[64];
static volatile long g_wevOutHead = 0;
static long g_wevOutTail = 0;
static void WevOutInit()
{
    for (int i = 0; i < 64; i++) g_wevOut[i].seq = i;
}
static void WevCapture(const void* target, uint32_t id, uint32_t size, const void* data) // Any thread: a weapon's event
{
    const uintptr_t t = reinterpret_cast<uintptr_t>(target);
    const int n = g_wtabN;
    uint64_t id64 = 0;
    bool found = false;
    for (int k = 0; k < n && !found; k++)
        if (g_wtab[k].weapH == t)
        {
            const uint64_t v = g_wtab[k].id64;
            MemoryBarrier();
            if (g_wtab[k].weapH == t)
            {
                id64 = v;
                found = true;
            }
        }
    bool withData = false;
    const unsigned type = id & 0xFF;
    if (!found || !WevReplayable(type, &withData)) return;
    WevMsg m;
    memset(&m, 0, sizeof(m));
    m.id64 = id64;
    m.ms = NowMs();
    m.type = (uint8_t)type;
    __try
    {
        if (type == 0x14)
        { // Fired: its whole first hit record, which the client rebuilds
            if (!data || size < 0x60 || *static_cast<const uint32_t*>(data) != WEV_HITD)
            {
                InterlockedIncrement(&g_wevNoRec);
                return;
            }
            memcpy(m.data, data, 0x60);
            m.size = 0x60;
        }
        else if (withData)
        {
            if (!data || !size || size > 8) return;
            memcpy(m.data, data, size);
            m.size = (uint8_t)size;
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_wevFaults);
        return;
    }
    long pos = g_wevOutHead;
    for (int tries = 0; tries < 64; tries++)
    {
        WevSlot& s = g_wevOut[pos & 63];
        const long dif = s.seq - pos;
        if (dif == 0)
        {
            if (InterlockedCompareExchange(&g_wevOutHead, pos + 1, pos) == pos)
            {
                s.m = m;
                MemoryBarrier();
                s.seq = pos + 1;
                InterlockedIncrement(&g_wevCap);
                return;
            }
            pos = g_wevOutHead;
        }
        else if (dif < 0)
            return; // Full
        else
            pos = g_wevOutHead;
    }
}
static volatile uintptr_t g_myWeapH = 0; // props.h: the address of the handle of this player's weapon, 0: none
static void MyWevCapture(uint32_t id, uint32_t size, const void* data);
static void HerWevOnPacket(const unsigned char* p, int n);
typedef void(__fastcall* tSendMsg)(
    void* mgr, void* edx, void* target, void* source, uint32_t id, uint32_t size, const void* data, double t);
static tSendMsg oSendMsg = nullptr;
// follow.h: takes the result of an NPC's command. True: it is held back here
static bool FollowOnSendMsg(const void* target, const void* source, uint32_t id, uint32_t size);
// doors.h: whether a volume's enter or exit is that of the partner's body at a door's sensor
static bool DoorsHerMsg(const void* target, const void* source, uint32_t kind);
// Called very often (any thread), so a cheap test of the message's id comes before anything else
static void __fastcall hSendMsg(
    void* mgr, void* edx, void* target, void* source, uint32_t id, uint32_t size, const void* data, double t)
{
    if ((id & 0xFFFFFF00u) == 0x100000u && target)
    {
        if (g_myWeapH && reinterpret_cast<uintptr_t>(target) == g_myWeapH)
            MyWevCapture(id, size, data); // This player's own weapon, for the partner's machine
        else if (g_wtabN && g_isHost && g_capOn && g_wevOn)
            WevCapture(target, id, size, data);
    }
    if ((id & 0xFF700000u) == 0x100000u && target && source && FollowOnSendMsg(target, source, id, size))
        return; // The result of an NPC's command
    if ((id == 0x1000000u || id == 0x2000000u) && target && source && DoorsHerMsg(target, source, id))
    {
        // A volume's enter or exit. The message goes on with the handle of the partner's stand-in entity, because the
        // body's own handle names no entity and the message would be dropped.
        const uint64_t her = kHerDoorHandle;
        oSendMsg(mgr, edx, target, const_cast<uint64_t*>(&her), id, size, data, t);
        return;
    }
    oSendMsg(mgr, edx, target, source, id, size, data, t);
}
static void WevSend() // The main loop, on the host
{
    for (int n = 0; n < 32; n++)
    {
        WevSlot& s = g_wevOut[g_wevOutTail & 63];
        if (s.seq - (g_wevOutTail + 1) != 0) break;
        MemoryBarrier();
        WevMsg m = s.m;
        MemoryBarrier();
        s.seq = g_wevOutTail + 64;
        g_wevOutTail++;
        NetHeader(m.h, NK_WEV);
        if (cooplink::Ready() && cooplink::SendReliable(&m, (int)sizeof(m))) InterlockedIncrement(&g_wevSent);
    }
}

// ---- the client: each event on its copy's weapon, at its moment of the playback (the engine thread) ----
struct WevItem
{
    WevMsg m;
    long lv;
    DWORD firstMs;
};
static WevItem g_wevIn[64];
static volatile long g_wevInHead = 0;
static long g_wevInTail = 0; // From the main loop to the engine thread
static WevItem g_wevPend[48];
static int g_wevPendN = 0; // The engine thread: waiting for their moment
static void WevOnPacket(const unsigned char* p, int n) // The main loop
{
    if (n >= (int)sizeof(WevMsg) && !memcmp(p + offsetof(WevMsg, id64), &kPartnerHandle, 8))
    {
        HerWevOnPacket(p, n);
        return;
    } // An event of the partner's own weapon (on both machines)
    if (g_isHost || !g_copiesOn || !g_wevOn || n < (int)sizeof(WevMsg)) return;
    InterlockedIncrement(&g_wevRecv);
    WevMsg m;
    memcpy(&m, p, sizeof(m));
    bool withData = false;
    float hit[6], h3[3];
    memcpy(hit, m.data + 4, sizeof(hit));
    // The floats that the impact uses are checked first: +0x04 where it hit, +0x10 the surface's direction, +0x54 three
    // more for its effect
    memcpy(h3, m.data + 0x54, sizeof(h3));
    const bool ok = WevReplayable(m.type, &withData) &&
                    (m.type == 0x14 ? m.size == 0x60 && BodyFinite(hit, 3, 1e5f) && BodyFinite(hit + 3, 3, 100.0f) &&
                                          BodyFinite(h3, 3, 1e5f)
                        : withData  ? m.size >= 1 && m.size <= 8
                                    : m.size == 0);
    if (!ok)
    {
        InterlockedIncrement(&g_wevBad);
        return;
    }
    const long h = g_wevInHead;
    if (h - g_wevInTail >= 64) return;
    WevItem& e = g_wevIn[h & 63];
    e.m = m;
    e.lv = g_levelVer;
    e.firstMs = 0;
    MemoryBarrier();
    g_wevInHead = h + 1;
}
static void WevPlay(uintptr_t chr, uintptr_t w, const WevMsg& m) // Called inside WevTick's __try
{
    const uintptr_t mgr = *reinterpret_cast<const uintptr_t*>(g_base + RVA_ENTITY_MGR);
    if (!mgr) return;
    const uintptr_t wh = w + 0x14;
    if (m.type == 0x14)
    {
        uint32_t rec[24];
        memcpy(rec, m.data, 0x60);
        rec[0] = WEV_HITD;
        memcpy(&rec[10], reinterpret_cast<const void*>(wh), 8); // +0x28 the shooter: this copy's weapon
        uint64_t hit;
        // +0x30 what it hit. The player's handle is the same on both machines: from the host it means the host's
        // player, who is the partner's body here.
        memcpy(&hit, &rec[12], 8);
        if (hit && hit == BusMe())
            hit = kPartnerHandle;
        else if (hit == kPartnerHandle)
            hit = 0; // This player: only the impact is shown
        memcpy(&rec[12], &hit, 8);
        rec[9] = 0;
        for (int k = 14; k <= 18; k++) rec[k] = 0; // +0x24, +0x38 to +0x4B: the host's raycast's own (pointers)
        rec[19] &= 0xFFFFu;
        rec[20] &= 0xFFu; // +0x4C the bone is kept, +0x4E no damage, +0x50 the flags
        reinterpret_cast<tSendMsg>(oSendMsg
                                       ? reinterpret_cast<void*>(oSendMsg)
                                       : reinterpret_cast<void*>(g_base + RVA_SEND_MSG))(reinterpret_cast<void*>(mgr),
            nullptr, reinterpret_cast<void*>(wh), reinterpret_cast<void*>(wh), 0x100014u, 0x60, rec, 0.0);
        const uintptr_t inv = *reinterpret_cast<const uintptr_t*>(chr + OFF_CHR_INV);
        const uint32_t cur = inv ? *reinterpret_cast<const uint32_t*>(inv + 0x150C) : 0;
        // The recoil of the copy's body (its hands' second object, type 4). The flamethrower (slot 4) has none.
        const uintptr_t a1 = *reinterpret_cast<const uintptr_t*>(chr + OFF_CHR_SECONDARY + 3 * 8 + 4);
        if (cur != 4 && a1 >= 0x10000 &&
            (*reinterpret_cast<const uint16_t*>(a1 + 0x1E) == 4 || (*reinterpret_cast<const uint8_t*>(a1 + 8) & 2)))
        {
            t_rcSelf = 1;
            reinterpret_cast<tThisV>(g_base + RVA_SEC_RECOIL)(reinterpret_cast<void*>(a1), nullptr);
            t_rcSelf = 0;
            InterlockedIncrement(&g_wevRecoils);
        }
    }
    else
    {
        reinterpret_cast<tSendMsg>(
            oSendMsg ? reinterpret_cast<void*>(oSendMsg) : reinterpret_cast<void*>(g_base + RVA_SEND_MSG))(
            reinterpret_cast<void*>(mgr), nullptr, reinterpret_cast<void*>(wh), reinterpret_cast<void*>(wh),
            0x100000u | m.type, m.size, m.size ? m.data : nullptr, 0.0);
    }
    InterlockedIncrement(&g_wevPlayed);
}
static void WevTick() // The engine thread (EngineTick), on the client
{
    while (g_wevInTail != g_wevInHead && g_wevPendN < 48)
    {
        g_wevPend[g_wevPendN++] = g_wevIn[g_wevInTail & 63];
        MemoryBarrier();
        g_wevInTail++;
    }
    const DWORD now = GetTickCount();
    for (int k = 0; k < g_wevPendN;)
    {
        WevItem& e = g_wevPend[k];
        bool done = true;
        if (e.lv != g_levelVer || !g_wevOk || !g_wevOn)
            InterlockedIncrement(&g_wevLate);
        else
        {
            double due = 0.0, tn = 0.0;
            if (BodyMoment(e.m.ms, &due, &tn) && tn < due && due - tn < 2.0)
                done = false; // Not its moment of the playback yet
            else
            {
                const int i = CopyByHandle(e.m.id64);
                const uintptr_t chr = i >= 0 && i < COPY_NPCS && g_rc[i].state == 1 ? g_copy[i].chr : 0;
                if (!chr)
                    InterlockedIncrement(&g_wevNoCopy);
                else
                {
                    __try
                    {
                        const uintptr_t inv = *reinterpret_cast<const uintptr_t*>(chr + OFF_CHR_INV);
                        const uintptr_t w = inv >= 0x10000
                                                ? reinterpret_cast<uintptr_t(__fastcall*)(void*, void*)>(
                                                      g_base + RVA_CUR_WEAPON)(reinterpret_cast<void*>(inv), nullptr)
                                                : 0;
                        if (w < 0x10000)
                        { // Its weapon isn't in its hand yet (it is being drawn): waits up to 1.5 s
                            if (!e.firstMs) e.firstMs = now | 1;
                            if (MsAge(e.firstMs, now) < 1500)
                                done = false;
                            else
                                InterlockedIncrement(&g_wevNoWeapon);
                        }
                        else
                            WevPlay(chr, w, e.m);
                    }
                    __except (EXCEPTION_EXECUTE_HANDLER)
                    {
                        t_rcSelf = 0;
                        InterlockedIncrement(&g_wevFaults);
                    }
                }
            }
        }
        if (done)
        {
            memmove(&g_wevPend[k], &g_wevPend[k + 1], (size_t)(g_wevPendN - k - 1) * sizeof(WevItem));
            g_wevPendN--;
        } // Keeps their order
        else
            k++;
    }
}
static int InstallWevHooks(GameBase base) // 1: send_message is hooked; g_wevOk: the other functions are as expected
{
    static const unsigned char pMsg[] = {
        0x55, 0x8B, 0xEC, 0x6A, 0xFF, 0x68}; // push ebp; mov ebp,esp; push -1; push <SEH handler>
    static const unsigned char aMsg[] = {0x64, 0xA1, 0x00, 0x00, 0x00, 0x00}; // +10: mov eax,fs:[0]
    static const unsigned char pCur[] = {
        0x80, 0xB9, 0x10, 0x15, 0x00, 0x00, 0x00, 0x74}; // cmp byte [ecx+0x1510],0 (in hand); je
    static const unsigned char pRec[] = {0x56, 0x8B, 0xF1, 0x85, 0xF6, 0x74, 0x08, 0x8B};
    static const unsigned char aRec[] = {
        0xBA, 0x04, 0x00, 0x00, 0x00, 0xC7, 0x46, 0x0C}; // +0x21: mov edx,4 (the type); mov dword [esi+0xc],..
    WevOutInit();
    g_wevOk = BytesAt(base + RVA_CUR_WEAPON, pCur, 8) && BytesAt(base + RVA_SEC_RECOIL, pRec, 8) &&
              BytesAt(base + RVA_SEC_RECOIL + 0x21, aRec, 8);
    const uintptr_t sm = base + RVA_SEND_MSG;
    if (!BytesAt(sm, pMsg, sizeof(pMsg)) || !BytesAt(sm + 10, aMsg, sizeof(aMsg)))
    {
        g_wevOk = false;
        return 0;
    }
    if (MH_CreateHook(reinterpret_cast<LPVOID>(sm), reinterpret_cast<LPVOID>(&hSendMsg),
            reinterpret_cast<LPVOID*>(&oSendMsg)) != MH_OK ||
        MH_EnableHook(reinterpret_cast<LPVOID>(sm)) != MH_OK)
    {
        g_wevOk = false;
        return 0;
    }
    return 1;
}
