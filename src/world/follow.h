#pragma once
// Repeats what the host's NPCs do to the level's script in the client's script.
//
// A level gives its NPCs orders through CMD_* nodes and waits for what comes back: a command's result, the relay of its
// start, a weapon put away, the outputs of the nodes around an NPC's behaviour (monitors, jobs, path nodes, aim and
// shoot requests). The client's NPCs are copies without a mind of their own (copies.h), so its script would stop where
// the host's goes on. The host takes these events where the engine raises them, and the client raises them on its own
// nodes, which have the same level handles:
// - A command's result is an entity message: send_message (VA 0x930640) with the CMD node as the target, the NPC as the
//   source and the kind 0x100000 | k (FollowKindName has the numbers, 0x800000 marks a restart).
// - The rest are outputs that fire: call_triggers (VA 0x8BD920), for the rows of world_follow.h.
// The same events of the client's own script are held back, so that each happens once. The hooks run on any thread and
// only fill rings, the main loop sends and receives, the engine thread plays (FollowTick).
//
// coop.ini world_follow: 0 off, 1 shadow (the client only logs what it would do), 2 live (the default). The host's
// setting caps the client's.
#include "npc/weapons.h"
#include "world/world_follow.h"
#include "world/nodes.h" // NodeProbeFire, for hCallTriggers below

// VA 0x930490 post_callback __thiscall(entity manager, target holder*, context holder*, double delay) ret 0x10
#define RVA_POST_CALLBACK 0x530490
// VA 0x1234960: the vtable of CMD_PlayAnimation's entity interface. Its request for the animation's stream is at +0x38
#define RVA_EI_PLAYANIM 0xE34960
// VA 0x8BD920 call_triggers __thiscall(entity interface, entity holder*, pin*, context holder*, double) ret 0x14
#define RVA_CALL_TRIGGERS 0x4BD920
// VA 0x9236A0 __thiscall(entity manager, holder* out, const handle*) ret 8 -> out, with a reference added. A holder is
// the engine's counted reference to an entity: +4 the count, +0xC the entity
#define RVA_RESOLVE 0x5236A0
// VA 0x926FF0 build_context __thiscall(entity manager, holder* out, const holder* instigator, flag, size, data) ret
// 0x14
#define RVA_BUILD_CTX 0x526FF0
#define RVA_HOLDER_FREE 0x4BAA10 // VA 0x8BAA10 __fastcall(holder): frees it when its last reference is gone
#define RVA_HOLDER_WATCH 0x12437F4 // VA 0x16437F4: the one holder that the engine's debugging code watches
#define RVA_CTX_CLEAN 0x522800 // VA 0x922800 __fastcall(context): cleans it before it goes back to the pool
#define RVA_CTX_POOL 0x134EF3C // VA 0x174EF3C: the contexts' pool {+4 the free list, +0xC the count in use}
#define RVA_ZONE_MGR 0x134F860 // VA 0x174F860: the zone manager
// VA 0x9456C0 __thiscall(zone manager, slot, zone) ret 8: sets a viewpoint in that zone for this frame
#define RVA_SET_VP_ZONE 0x5456C0
// VA 0x943AA0 __thiscall(zone record, priority, a 12-byte handle by value, which it releases itself) ret 0x10. The
// record: +0 the priority, +8 its flags, +0xC its zone
#define RVA_ZONE_PRIO 0x543AA0
#define OFF_CHR_ZONE 0x1B0 // The character's zone
static volatile int g_followMode = 0; // The mode in force (on the client capped by the host's: session.h)
// call_triggers is hooked, and the functions that the output path calls have the expected bytes
static bool g_fOutOk = false;
static bool FollowOutOk()
{
    return g_fOutOk;
}
enum : uint8_t
{
    FG_TASK = 0x10
};
// FG_TASK goes with a record's group when a job is its cause. What an NPC does as a job (sitting, leaning, work at a
// desk, a talk) names the job's node as the cause, not the NPC. The host sends such events like the NPC's own, the
// client plays them without waiting for a copy and drops its own.
static inline bool FollowTaskType(uint32_t t)
{
    return t == 0x4CCAC7F5u || t == 0x5DF35245u || t == 0x3E4009B3u || t == 0x2446BAA8u;
} // IdleTask, Task, FollowTask, FlareTask
static bool g_zoneOk = false; // The viewpoint setter has the expected bytes and the priority setter is hooked
// Set by the main loop on the host: the partner is in this level or loading it, so events are taken
static volatile bool g_fCapOn = false;
static volatile bool g_fZoneShare = true; // coop.ini follow_zone_share (the host's counts)
enum : uint8_t
{
    FP_MSG = 0,
    FP_OUT = 1
};
#define F_ROWS ((int)(sizeof(kFollowRows) / sizeof(kFollowRows[0])))

static inline bool FollowKind(uint32_t id)
{
    if ((id & 0xFF700000u) != 0x100000u) return false;
    switch (id & 0xFFFFFu)
    {
    case 1:
    case 2:
    case 3:
    case 4:
    case 7:
    case 8:
    case 9:
    case 0x49:
    case 0x56:
    case 0x94: return true;
    }
    return false;
}
static int FollowKindIdx(uint32_t id) // The kind's index in kFollowKind, for the counters and the log
{
    switch (id & 0xFFFFFu)
    {
    case 1: return 0;
    case 2: return 1;
    case 3: return (id & 0x800000u) ? 3 : 2;
    case 4:
    case 9: return 4;
    }
    return 5;
}
static const char* const kFollowKind[6] = {"succeeded", "failed", "started", "restarted", "finished", "other"};
static const char* const kFollowGroup[4] = {"-", "start_applied", "success", "brain"};
static const char* FollowKindName(uint32_t id)
{
    switch (id & 0xFFFFFu)
    {
    case 1: return "succeeded";
    case 2: return "failed";
    case 3: return (id & 0x800000u) ? "restarted" : "started";
    case 4:
    case 9: return "finished";
    case 7: return "entered its inner radius";
    case 8: return "left its outer radius";
    case 0x49: return "interrupted";
    case 0x56: return "entered cover";
    case 0x94: return "interrupted (bad)";
    }
    return "?";
}
static uint32_t FollowLevelHash()
{
    uint32_t h = 2166136261u;
    for (const char* s = g_levelName; *s; s++)
    {
        h ^= (uint8_t)*s;
        h *= 16777619u;
    }
    return h;
}
// Finds a row of the table by the node's own id and the pin, among equal ones by the type (0: any).
static const FollowRow* FollowRowFind(uint32_t own, uint32_t pin, uint32_t type)
{
    int lo = 0, hi = F_ROWS - 1;
    while (lo <= hi)
    {
        const int mid = (lo + hi) >> 1;
        const FollowRow& r = kFollowRows[mid];
        if (r.own < own || (r.own == own && r.pin < pin))
            lo = mid + 1;
        else if (r.own > own || r.pin > pin)
            hi = mid - 1;
        else
        {
            int k = mid;
            while (k > 0 && kFollowRows[k - 1].own == own && kFollowRows[k - 1].pin == pin) k--;
            for (; k < F_ROWS && kFollowRows[k].own == own && kFollowRows[k].pin == pin; k++)
                if (!type || kFollowRows[k].type == type) return &kFollowRows[k];
            return nullptr;
        }
    }
    return nullptr;
}
// One bit for each of the table's pins, by its low 12 bits: the first test in call_triggers
static uint32_t g_fPinBits[128];
static inline bool FollowPinMaybe(uint32_t p)
{
    return (g_fPinBits[(p >> 5) & 127] >> (p & 31)) & 1;
}

#pragma pack(push, 1)
struct FollowRec
{
    uint32_t seq;
    uint64_t tgt, src;
    uint32_t kind, pin;
    uint16_t count;
    uint32_t hostMs;
    uint8_t path, group;
}; // kind: a message's kind, or for an output its context's flag. tgt, src: the handles of the node and the NPC
struct FollowHdr
{
    NetHdr h;
    uint32_t gen, lvHash;
    uint8_t n, mode, pad[2];
};
#pragma pack(pop)
static_assert(sizeof(FollowRec) == 36, "the follow record's wire size");
#define F_BATCH 30 // Records in one packet (30 x 36 + 20 bytes)

// ---- the log's events: any thread adds them, the main loop prints them ----
enum : uint8_t
{
    FE_PLAYED = 1,
    FE_NOCOPY,
    FE_UNRESOLVED,
    FE_GATED_LATE,
    FE_LOCAL_LATE,
    FE_SHADOW,
    FE_FAULT,
    FE_NOTREADY,
    FE_LOCAL_DROP,
    FE_OLD
};
struct FollowEvent
{
    volatile long seq;
    uint8_t kind, path, group, pad;
    uint64_t tgt, src;
    uint32_t id, pin;
    uint16_t count, extra;
};
#define FEV_N 64
static FollowEvent g_fev[FEV_N];
static volatile long g_fevHead = 0;
static long g_fevTail = 0;
static volatile long g_fevDropped = 0;
static volatile bool g_fevReady = false;
static void FevPut(uint8_t kind, uint8_t path, uint8_t group, uint64_t tgt, uint64_t src, uint32_t id, uint32_t pin,
    uint16_t count, uint16_t extra)
{
    if (!g_fevReady) return;
    long pos = g_fevHead;
    for (int tries = 0; tries < 16; tries++)
    {
        FollowEvent& e = g_fev[pos & (FEV_N - 1)];
        const long dif = e.seq - pos;
        if (dif == 0)
        {
            if (InterlockedCompareExchange(&g_fevHead, pos + 1, pos) == pos)
            {
                e.kind = kind;
                e.path = path;
                e.group = group;
                e.tgt = tgt;
                e.src = src;
                e.id = id;
                e.pin = pin;
                e.count = count;
                e.extra = extra;
                MemoryBarrier();
                e.seq = pos + 1;
                return;
            }
            pos = g_fevHead;
        }
        else if (dif < 0)
            break;
        else
            pos = g_fevHead;
    }
    InterlockedIncrement(&g_fevDropped);
}
static bool FevTake(FollowEvent* out)
{
    FollowEvent& e = g_fev[g_fevTail & (FEV_N - 1)];
    if (e.seq - (g_fevTail + 1) != 0) return false;
    MemoryBarrier();
    *out = e;
    MemoryBarrier();
    e.seq = g_fevTail + FEV_N;
    g_fevTail++;
    return true;
}

// ---- the host: its NPCs' results are taken in send_message, the table's rows in call_triggers (any thread) ----
struct FRaw
{
    uint64_t tgt, src;
    uint32_t kind, pin, ms;
    uint8_t path, group, pad[2];
};
struct FRawSlot
{
    volatile long seq;
    FRaw r;
};
#define F_RAW 1024
static FRawSlot g_fRaw[F_RAW];
static volatile long g_fRawHead = 0;
static long g_fRawTail = 0;
static volatile long g_fCap = 0, g_fCapFull = 0, g_fCapData = 0, g_fCapKind[6], g_fCapOut[4], g_fCoalesced = 0,
                     g_fSentRec = 0, g_fSentPkt = 0, g_fGen = 0, g_fCapTask = 0;
static bool FRawPush(const FRaw& r)
{
    long pos = g_fRawHead;
    for (int tries = 0; tries < 64; tries++)
    {
        FRawSlot& sl = g_fRaw[pos & (F_RAW - 1)];
        const long dif = sl.seq - pos;
        if (dif == 0)
        {
            if (InterlockedCompareExchange(&g_fRawHead, pos + 1, pos) == pos)
            {
                sl.r = r;
                MemoryBarrier();
                sl.seq = pos + 1;
                return true;
            }
            pos = g_fRawHead;
        }
        else if (dif < 0)
            break;
        else
            pos = g_fRawHead;
    }
    InterlockedIncrement(&g_fCapFull);
    return false;
}
static bool HostNpcSource(uint64_t s) // One of this machine's NPCs (not a player, not the partner's body)
{
    if (!s || s == kPartnerHandle) return false;
    const uintptr_t chr = FindCharByHandle(s);
    return chr && chr != LocalPlayer();
}
static void HolderRelease(uintptr_t* ph);
// Is this the handle of a job? Any thread: the engine's own lookup under its script lock, as send_message is about to
// do it
static bool FollowTaskHandle(uint64_t h)
{
    if (!g_fOutOk || !h || h == kPartnerHandle) return false;
    uintptr_t mgr = 0, th = 0, n = 0;
    uint32_t type = 0;
    if (!SafeRead(g_base + RVA_ENTITY_MGR, &mgr) || !mgr) return false;
    LPCRITICAL_SECTION cs = reinterpret_cast<LPCRITICAL_SECTION>(g_base + RVA_SCRIPT_LOCK);
    EnterCriticalSection(cs);
    __try
    {
        reinterpret_cast<uintptr_t*(__fastcall*)(void*, void*, uintptr_t*, const uint64_t*)>(g_base + RVA_RESOLVE)(
            reinterpret_cast<void*>(mgr), nullptr, &th, &h);
        if (th && (n = *reinterpret_cast<uintptr_t*>(th + 0xC)) != 0) type = *reinterpret_cast<uint32_t*>(n + 0x10);
        HolderRelease(&th);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        type = 0;
    }
    LeaveCriticalSection(cs);
    return FollowTaskType(type);
}
// The message path: an NPC's result goes into the ring for the main loop
static void FollowCapture(const void* target, const void* source, uint32_t id, uint32_t size)
{
    uint64_t t = 0, s = 0;
    if (!SafeCopy(reinterpret_cast<uintptr_t>(target), &t, 8) || !SafeCopy(reinterpret_cast<uintptr_t>(source), &s, 8))
        return;
    if (!t || s == t) return;
    const bool npc = HostNpcSource(s), task = !npc && FollowTaskHandle(s);
    if (!npc && !task) return;
    if (size)
    {
        InterlockedIncrement(&g_fCapData);
        return;
    } // A result carries no data, so this is something else
    FRaw r = {};
    r.tgt = t;
    r.src = s;
    r.kind = id;
    r.ms = NowMs();
    r.path = FP_MSG;
    r.group = task ? FG_TASK : 0;
    if (FRawPush(r))
    {
        InterlockedIncrement(&g_fCap);
        InterlockedIncrement(&g_fCapKind[FollowKindIdx(id)]);
        if (task) InterlockedIncrement(&g_fCapTask);
    }
}
// The main loop's part: an event goes out at once, its repeats within 250 ms as one more record with their count. There
// is one FKey for each node, NPC, path and pin.
struct FKey
{
    uint64_t tgt, src;
    uint32_t kind, pin;
    DWORD winMs, lastMs;
    uint16_t pending;
    uint8_t path, group;
    bool used;
};
static FKey g_fKey[128];
static FollowRec g_fOut[F_BATCH];
static int g_fOutN = 0;
static uint32_t g_fSeq = 0;
static void FollowFlush()
{
    if (!g_fOutN) return;
    unsigned char buf[sizeof(FollowHdr) + F_BATCH * sizeof(FollowRec)];
    FollowHdr hd;
    NetHeader(hd.h, NK_FOLLOW);
    hd.gen = (uint32_t)g_fGen;
    hd.lvHash = FollowLevelHash();
    hd.n = (uint8_t)g_fOutN;
    hd.mode = (uint8_t)g_followMode;
    hd.pad[0] = hd.pad[1] = 0;
    memcpy(buf, &hd, sizeof(hd));
    memcpy(buf + sizeof(hd), g_fOut, g_fOutN * sizeof(FollowRec));
    if (cooplink::Ready() && cooplink::SendReliable(buf, (int)(sizeof(hd) + g_fOutN * sizeof(FollowRec))))
    {
        InterlockedIncrement(&g_fSentPkt);
        InterlockedExchangeAdd(&g_fSentRec, g_fOutN);
    }
    g_fOutN = 0;
}
static void FollowEmit(const FKey& k, uint16_t count, uint32_t ms)
{
    if (g_fOutN >= F_BATCH) FollowFlush();
    FollowRec& r = g_fOut[g_fOutN++];
    r.seq = ++g_fSeq;
    r.tgt = k.tgt;
    r.src = k.src;
    r.kind = k.kind;
    r.pin = k.pin;
    r.count = count;
    r.hostMs = ms;
    r.path = k.path;
    r.group = k.group;
}
static void FollowHostPump(bool on) // Main loop, host. on: the partner is in this level or loading it
{
    {
        // The generation counts this machine's loads and goes with every packet: a new level, or the same one again
        // (its player is built anew). It is raised at the end of a load (g_worldSeq, startline.h), because the player
        // comes about a second after the script's first frame and what the NPCs do in between belongs to the new world
        // already. The player who comes then (s_first) is not another load.
        static long s_lv = -1, s_seq = 0;
        static uintptr_t s_pl = 0;
        static bool s_first = false;
        const uintptr_t pl = LocalPlayer();
        const long seq = g_worldSeq;
        const bool world = seq != s_seq, reload = pl && pl != s_pl && !s_first;
        if (world || g_levelVer != s_lv || reload)
        {
            s_lv = g_levelVer;
            InterlockedIncrement(&g_fGen);
            memset(g_fKey, 0, sizeof(g_fKey));
            g_fOutN = 0;
        }
        if (world)
        {
            s_seq = seq;
            s_first = true;
        }
        if (pl && pl != s_pl)
        {
            s_pl = pl;
            s_first = false;
        }
    }
    const DWORD now = GetTickCount();
    FRaw r;
    for (int n = 0; n < 512; n++)
    {
        FRawSlot& sl = g_fRaw[g_fRawTail & (F_RAW - 1)];
        if (sl.seq - (g_fRawTail + 1) != 0) break;
        MemoryBarrier();
        r = sl.r;
        MemoryBarrier();
        sl.seq = g_fRawTail + F_RAW;
        g_fRawTail++;
        if (!on || g_followMode < 1) continue; // Nobody to send to: the ring is only emptied
        FKey* e = nullptr;
        FKey* freeE = nullptr;
        FKey* oldest = nullptr;
        for (FKey& k : g_fKey)
        {
            if (k.used && k.tgt == r.tgt && k.src == r.src && k.path == r.path && k.pin == r.pin)
            {
                e = &k;
                break;
            }
            if (!k.used)
            {
                if (!freeE) freeE = &k;
            }
            else if (!oldest || k.lastMs < oldest->lastMs)
                oldest = &k;
        }
        if (e && e->kind == r.kind && now - e->winMs < 250)
        {
            if (e->pending < 64) e->pending++;
            e->lastMs = now;
            InterlockedIncrement(&g_fCoalesced);
            continue;
        }
        if (e && e->pending)
        {
            FollowEmit(*e, e->pending, r.ms);
            e->pending = 0;
        } // Its waiting repeats go first, so that the order is kept
        if (!e)
        {
            e = freeE ? freeE : oldest;
            if (e->used && e->pending) FollowEmit(*e, e->pending, r.ms);
        }
        e->used = true;
        e->tgt = r.tgt;
        e->src = r.src;
        e->kind = r.kind;
        e->pin = r.pin;
        e->path = r.path;
        e->group = r.group;
        e->winMs = now;
        e->lastMs = now;
        e->pending = 0;
        FollowEmit(*e, 1, r.ms);
    }
    for (FKey& k : g_fKey)
    { // A window is over: its repeats go as one record with their count
        if (!k.used) continue;
        if (k.pending && now - k.winMs >= 250)
        {
            FollowEmit(k, k.pending, NowMs());
            k.pending = 0;
            k.winMs = now;
        }
        else if (!k.pending && now - k.lastMs > 3000)
            k.used = false;
    }
    FollowFlush();
}

// ---- the client: the host's events, raised on its own script by the engine thread ----
struct FIn
{
    FollowRec r;
    uint32_t gen, lvHash;
};
#define F_IN 1024
static FIn g_fIn[F_IN];
static volatile long g_fInHead = 0;
static long g_fInTail = 0; // From the main loop to the engine thread
static volatile uint32_t g_fHostGen = 0;
static volatile long g_fRecvPkt = 0, g_fRecvRec = 0, g_fInFull = 0, g_fBad = 0;
static void FollowOnPacket(const unsigned char* p, int n) // Main loop
{
    if (g_isHost || n < (int)sizeof(FollowHdr)) return;
    FollowHdr hd;
    memcpy(&hd, p, sizeof(hd));
    if (hd.n > F_BATCH || (int)sizeof(hd) + hd.n * (int)sizeof(FollowRec) > n)
    {
        InterlockedIncrement(&g_fBad);
        return;
    }
    InterlockedIncrement(&g_fRecvPkt);
    g_fHostGen = hd.gen; // After a new load of the host's, FollowTick drops what came before it
    for (int i = 0; i < hd.n; i++)
    {
        FollowRec r;
        memcpy(&r, p + sizeof(hd) + i * sizeof(FollowRec), sizeof(r));
        const FollowRow* row = r.path == FP_OUT ? FollowRowFind((uint32_t)r.tgt, r.pin, 0) : nullptr;
        if (r.path == FP_OUT ? !row || row->group != (r.group & ~FG_TASK)
                             : r.path != FP_MSG || (r.group & ~FG_TASK) || !FollowKind(r.kind))
        {
            InterlockedIncrement(&g_fBad);
            continue;
        } // Not a row of the table, or not a command's result
        const long h = g_fInHead;
        if (h - g_fInTail >= F_IN)
        {
            InterlockedIncrement(&g_fInFull);
            break;
        }
        FIn& e = g_fIn[h & (F_IN - 1)];
        e.r = r;
        e.gen = hd.gen;
        e.lvHash = hd.lvHash;
        MemoryBarrier();
        g_fInHead = h + 1;
        InterlockedIncrement(&g_fRecvRec);
    }
}
// Events of this machine's own script, held where they fire (any thread) until the host's version comes, and the host's
// events played lately, to recognise a double.
struct FHeld
{
    uint64_t tgt, src;
    uint32_t kind, pin;
    DWORD ms;
    uintptr_t pl;
    uint8_t path, group;
    bool used;
}; // pl: this machine's player at that time, which tells one load of the level from another
struct FHist
{
    uint64_t tgt, src;
    uint32_t kind, pin;
    DWORD ms;
    uintptr_t pl;
    uint8_t path;
};
static FHeld g_fHeld[96];
static FHist g_fHist[96];
static int g_fHistHead = 0;
static volatile long g_fLock = 0;
// Set by the main loop: the mode is live and the host is in this level or loading it
static volatile bool g_fHoldOn = false;
// Set by the engine thread: since when this machine's copies have been on (0: not yet)
static volatile DWORD g_fReadyMs = 0;
static volatile long g_fLocalHeld = 0, g_fLocalDropped = 0, g_fLocalDouble = 0, g_fLocalLate = 0, g_fLocalPassed = 0,
                     g_fLocalBrainDrop = 0;
static inline void FLock()
{
    while (InterlockedExchange(&g_fLock, 1)) YieldProcessor();
}
static inline void FUnlock()
{
    InterlockedExchange(&g_fLock, 0);
}
static __declspec(thread) int t_fReplay = 0, t_fPosted = 0, t_fGated = 0, t_fForce = 0, t_fNotReady = 0, t_fDepth = 0;
static __declspec(thread) int t_fLate = 0; // Inside a late event of this machine's own: its cascade isn't held back
// Counters: the host's events taken inside another's cascade, the client's own dropped inside a replay's
static volatile long g_fCapInner = 0, g_fInnerDrop = 0;
// Inside our own call of send_message only: hPostCb checks that post, not the engine's posts in a replay's cascade
static __declspec(thread) int t_fPostOwn = 0;
static inline bool FHeldMatch(const FHeld& e, uint8_t path, uint64_t t, uint64_t s, uint32_t kind, uint32_t pin)
{
    return e.path == path && e.tgt == t && (path == FP_MSG ? (e.src == s && e.kind == kind) : e.pin == pin);
}
// Holds an event of this machine's own back. Returns true if it is held and must not fire now
static bool FollowHold(uint8_t path, uint8_t group, uint64_t t, uint64_t s, uint32_t kind, uint32_t pin)
{
    const DWORD now = GetTickCount();
    bool held = false;
    const uintptr_t pl = LocalPlayer();
    FLock();
    for (const FHist& h : g_fHist) // The host's was played less than 10 s ago: this one is a double
        if (h.ms && MsAge(h.ms, now) < 10000 && h.path == path && h.tgt == t &&
            (path == FP_MSG ? (h.src == s && h.kind == kind) : h.pin == pin))
        {
            held = true;
            InterlockedIncrement(&g_fLocalDouble);
            break;
        }
    if (!held)
        for (FHeld& e : g_fHeld)
            if (!e.used)
            {
                e.used = true;
                e.tgt = t;
                e.src = s;
                e.kind = kind;
                e.pin = pin;
                e.ms = now;
                e.pl = pl;
                e.path = path;
                e.group = group;
                held = true;
                InterlockedIncrement(&g_fLocalHeld);
                break;
            }
    FUnlock();
    if (!held) InterlockedIncrement(&g_fLocalPassed); // The table is full: the event goes on as usual
    return held;
}
// The same for the message path
static bool FollowHoldLocal(const void* target, const void* source, uint32_t id, uint32_t size)
{
    if (size) return false;
    uint64_t t = 0, s = 0;
    if (!SafeCopy(reinterpret_cast<uintptr_t>(target), &t, 8) ||
        !SafeCopy(reinterpret_cast<uintptr_t>(source), &s, 8) || !t || !s || s == t)
        return false;
    if (s == BusMe() || s == kPartnerHandle) return false; // This player's own commands, the partner's body
    const bool npc = FindCharByHandle(s) != 0;
    if (!npc && !FollowTaskHandle(s)) return false; // Neither an NPC nor an NPC's job
    return FollowHold(FP_MSG, npc ? 0 : FG_TASK, t, s, id, 0);
}
// post_callback, any thread. It acts only inside our own call of send_message, where being called at all means that
// both handles resolved. If the engine would drop the callback when it is due, the post is given up here and tried
// again later: the instigator isn't initialised yet, or a CMD_PlayAnimation is still streaming its animation (the
// engine's test is at VA 0x57B108).
typedef int(__fastcall* tPostCb)(void* mgr, void* edx, void* tgt, void* ctx, double delay);
static tPostCb oPostCb = nullptr;
static int __fastcall hPostCb(void* mgr, void* edx, void* tgt, void* ctx, double delay)
{
    if (t_fPostOwn)
    {
        t_fPosted = 1;
        __try
        {
            // Bit 28 at +4 of the instigator's node: it is initialised. Without it the engine's check when the callback
            // is due (VA 0x9264F0) would drop it.
            const uintptr_t co = *reinterpret_cast<uintptr_t*>(ctx);
            const uintptr_t ih = co >= 0x10000 ? *reinterpret_cast<uintptr_t*>(co + 8) : 0;
            const uintptr_t in = ih >= 0x10000 ? *reinterpret_cast<uintptr_t*>(ih + 0xC) : 0;
            if (in >= 0x10000 && !((*reinterpret_cast<uint32_t*>(in + 4) >> 28) & 1))
            {
                t_fNotReady = 1;
                return 0;
            }
            if (!t_fForce)
            {
                const uintptr_t ho = *reinterpret_cast<uintptr_t*>(tgt);
                const uintptr_t nat = ho >= 0x10000 ? *reinterpret_cast<uintptr_t*>(ho + 0xC) : 0;
                if (nat >= 0x10000)
                {
                    const uintptr_t ei = reinterpret_cast<uintptr_t(__fastcall*)(void*, void*)>(
                        (*reinterpret_cast<void***>(nat))[0x70 / 4])(reinterpret_cast<void*>(nat), nullptr);
                    if (ei >= 0x10000 && *reinterpret_cast<uintptr_t*>(ei) == g_base + RVA_EI_PLAYANIM)
                    {
                        const uintptr_t sr = *reinterpret_cast<uintptr_t*>(ei + 0x38);
                        if (sr >= 0x10000 && !*reinterpret_cast<uint8_t*>(sr + 0xF))
                        {
                            t_fGated = 1;
                            return 0;
                        } // Its animation isn't loaded yet: the engine would drop the callback
                    }
                }
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }
    return oPostCb(mgr, edx, tgt, ctx, delay);
}
// ---- the output path: fires a pin the way the engine does ----
typedef void(__fastcall* tCallTriggers)(
    void* ei, void* edx, const uintptr_t* entity, const uint32_t* pin, const uintptr_t* trig, double unk);
static tCallTriggers oCallTriggers = nullptr;
typedef uintptr_t*(__fastcall* tResolve)(void* mgr, void* edx, uintptr_t* out, const uint64_t* handle);
typedef uintptr_t*(__fastcall* tBuildCtx)(
    void* mgr, void* edx, uintptr_t* out, const uintptr_t* inst, uint32_t flag, uint32_t size, const void* data);
static volatile long g_fWatchSkipped = 0;
static void HolderRelease(uintptr_t* ph) // Releases a holder as send_message does (VA 0x930744)
{
    const uintptr_t h = *ph;
    if (!h) return;
    *ph = 0;
    if (*reinterpret_cast<volatile long*>(h + 4) == 1)
    { // The last reference: the entity is told first (vtable +0x4C, with 0)
        const uintptr_t nat = *reinterpret_cast<uintptr_t*>(h + 0xC);
        if (nat)
            reinterpret_cast<void(__fastcall*)(void*, void*, uint32_t)>((*reinterpret_cast<void***>(nat))[0x4C / 4])(
                reinterpret_cast<void*>(nat), nullptr, 0);
    }
    if (InterlockedExchangeAdd(reinterpret_cast<volatile long*>(h + 4), -1) == 1)
        reinterpret_cast<void(__fastcall*)(void*, void*)>(g_base + RVA_HOLDER_FREE)(
            reinterpret_cast<void*>(h), nullptr);
    // Here the engine makes a note for its debugging code, which we only count
    if (h == *reinterpret_cast<const uintptr_t*>(g_base + RVA_HOLDER_WATCH)) InterlockedIncrement(&g_fWatchSkipped);
}
// Releases a context as send_message does (VA 0x9306FD). The script lock must be held
static void CtxRelease(uintptr_t* pc)
{
    const uintptr_t c = *pc;
    if (!c) return;
    *pc = 0;
    long& ref = *reinterpret_cast<long*>(c + 0x24);
    if (--ref != 0) return;
    const uintptr_t pool = *reinterpret_cast<const uintptr_t*>(g_base + RVA_CTX_POOL);
    reinterpret_cast<void(__fastcall*)(void*, void*)>(g_base + RVA_CTX_CLEAN)(reinterpret_cast<void*>(c), nullptr);
    memset(reinterpret_cast<void*>(c), 0, 0x28);
    if (pool)
    {
        *reinterpret_cast<uintptr_t*>(c) = *reinterpret_cast<uintptr_t*>(pool + 4);
        --*reinterpret_cast<long*>(pool + 0xC);
        *reinterpret_cast<uintptr_t*>(pool + 4) = c;
    }
}
// Fires an output of a node. The node and the instigator are resolved, a context is built with the host's flag,
// call_triggers runs on the node's entity interface, and all three are released, under the engine's script lock.
// Returns 1 (fired), 0 (the node didn't resolve), 3 (the instigator isn't initialised yet) or -1 (a fault).
static int FollowFire(uintptr_t mgr, uint64_t tgt, uint64_t src, uint32_t pin, uint32_t flag)
{
    LPCRITICAL_SECTION cs = reinterpret_cast<LPCRITICAL_SECTION>(g_base + RVA_SCRIPT_LOCK);
    EnterCriticalSection(cs);
    uintptr_t th = 0, sh = 0, ch = 0;
    int rc = 0;
    __try
    {
        const uint64_t t = tgt, s = src;
        reinterpret_cast<tResolve>(g_base + RVA_RESOLVE)(reinterpret_cast<void*>(mgr), nullptr, &th, &t);
        if (th)
        {
            if (s && s != t)
                reinterpret_cast<tResolve>(g_base + RVA_RESOLVE)(reinterpret_cast<void*>(mgr), nullptr, &sh, &s);
            const uintptr_t* inst = sh ? &sh : &th; // No instigator, or it isn't here: the node itself
            const uintptr_t in = *reinterpret_cast<uintptr_t*>(*inst + 0xC);
            if (!in || !((*reinterpret_cast<uint32_t*>(in + 4) >> 28) & 1))
                rc = 3; // Not initialised yet (see hPostCb)
            else
            {
                const uintptr_t tn = *reinterpret_cast<uintptr_t*>(th + 0xC);
                const uintptr_t ei =
                    tn ? reinterpret_cast<uintptr_t(__fastcall*)(void*, void*)>(
                             (*reinterpret_cast<void***>(tn))[0x70 / 4])(reinterpret_cast<void*>(tn), nullptr)
                       : 0;
                if (ei)
                {
                    reinterpret_cast<tBuildCtx>(g_base + RVA_BUILD_CTX)(
                        reinterpret_cast<void*>(mgr), nullptr, &ch, inst, flag, 0, nullptr);
                    if (ch)
                    {
                        const uint32_t p = pin;
                        t_fReplay = 1;
                        oCallTriggers(reinterpret_cast<void*>(ei), nullptr, &th, &p, &ch, 0.0);
                        t_fReplay = 0;
                        rc = 1;
                    }
                }
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        t_fReplay = 0;
        rc = -1;
    }
    __try
    {
        CtxRelease(&ch);
        HolderRelease(&sh);
        HolderRelease(&th);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        rc = -1;
    }
    LeaveCriticalSection(cs);
    return rc;
}
// call_triggers, any thread: the host takes the table's rows, the client holds its own. Returns 0 (it runs), 1 (held)
// or 2 (taken: t_fDepth is raised while it runs).
//
// The groups of rows: R is the relay of a command's start (start_applied), B the success of CMD_HolsterWeapon and
// CMD_ForceReloadWeapon, C the outputs of the nodes around an NPC's behaviour. An output runs everything it sets off
// (its cascade) before call_triggers returns. An R row in the cascade of another taken row isn't taken, because the
// client's replay of the outer one brings it. B and C rows are taken there too: they are what an NPC answers at once
// (such as success, when the weapon wasn't out), and no replay brings those, because the client's NPCs are copies. What
// the client's own nodes answer inside a replay is dropped.
//
// The context: +8 the instigator's holder, +0x20 the flag.
static int FollowOnFire(const uintptr_t* entity, uint32_t pin, const uintptr_t* trig)
{
    uintptr_t ho = 0, nat = 0;
    uint32_t own = 0, type = 0;
    if (!SafeRead(reinterpret_cast<uintptr_t>(entity), &ho) || ho < 0x10000 || !SafeRead(ho + 0xC, &nat) ||
        nat < 0x10000 || !SafeCopy(nat + 0xC, &own, 4) || !SafeCopy(nat + 0x10, &type, 4))
        return 0;
    const FollowRow* row = FollowRowFind(own, pin, type);
    if (!row) return 0;
    uintptr_t ctx = 0, inst = 0;
    uint32_t flag = 0;
    if (trig && SafeRead(reinterpret_cast<uintptr_t>(trig), &ctx) && ctx >= 0x10000)
    {
        SafeCopy(ctx + 0x20, &flag, 4);
        SafeRead(ctx + 8, &inst);
    }
    const uint64_t src = inst >= 0x10000 ? HandleObjHandle(inst) : 0;
    // R and B rows are an NPC's own commands. C rows concern only the world, whatever the instigator is
    const bool npcRow = row->group != FG_C;
    uintptr_t by = 0;
    uint32_t byType = 0;
    if (npcRow && inst >= 0x10000 && SafeRead(inst + 0xC, &by) && by >= 0x10000) SafeCopy(by + 0x10, &byType, 4);
    const bool task = FollowTaskType(byType);
    // The relay of a command in a job runs by itself on both machines: it names the job, not an NPC, so the client's
    // hold on its copies' commands lets it through
    if (task && row->group == FG_R) return 0;
    if (g_isHost)
    {
        if (!g_fCapOn || (t_fDepth > 0 && row->group == FG_R)) return 0; // The outer one's replay brings this relay
        if (npcRow && !task && !HostNpcSource(src)) return 0;
        const uint64_t tgt = NodeHandle(nat);
        if (!tgt) return 0;
        FRaw r = {};
        r.tgt = tgt;
        r.src = src;
        r.kind = flag;
        r.pin = pin;
        r.ms = NowMs();
        r.path = FP_OUT;
        r.group = row->group | (task ? FG_TASK : 0);
        if (FRawPush(r))
        {
            InterlockedIncrement(&g_fCapOut[row->group & 3]);
            if (t_fDepth > 0) InterlockedIncrement(&g_fCapInner);
        }
        return 2;
    }
    if (!g_fHoldOn) return 0;
    if (npcRow && !task)
    {
        const int ci = src ? CopyByHandle(src) : -1;
        if (ci < 0 || ci >= COPY_NPCS) return 0;
    }
    if (t_fReplay)
    {
        if (row->group == FG_R) return 0;
        InterlockedIncrement(&g_fInnerDrop);
        return 1;
    } // Inside a replay of the host's: the host sends its own of these
    const uint64_t tgt = NodeHandle(nat);
    if (!tgt) return 0;
    return FollowHold(FP_OUT, row->group | (task ? FG_TASK : 0), tgt, src, flag, pin) ? 1 : 0;
}
// Set by the main loop: the table's rows are being taken (host) or held (client)
static volatile bool g_fRowsOn = false;
static volatile bool g_itemsOn = false; // items.h: containers and placed pickups are watched here (set at install)
// items.h. Returns true to hold this output
static bool ItemsOnFire(const uintptr_t* entity, uint32_t pin, const uintptr_t* trig);
static inline bool ItemsPin(uint32_t p)
{
    return p == 0xFBB3171Du || p == 0x95073106u || p == 0x5D29C014u || p == 0xDE4F553Fu || p == 0xAAB30B8Fu;
} // started, collect, emptied, on_success, refreshed
// The pins that doors.h watches: a volume's `event`, a door's `started_opening`, a locker monitor's Event_1 to 6 and 10
// to 15. Their low bytes are all different, so one bit test lets only 14 of 256 pins through, and DoorsOnFire compares
// the rest.
static volatile bool g_doorsOn = false;
static void DoorsOnFire(const uintptr_t* entity, uint32_t pin, const uintptr_t* trig);
#define N_DOOR_PINS 14
static constexpr uint32_t kDoorPins[N_DOOR_PINS] = {0x12A75FBDu, 0xB38E4FA7u, 0x7827D4E0u, 0xFDFA5FCBu, 0x0B792CF3u,
    0xA2A958F9u, 0x4F35B3A2u, 0x5DB6A98Cu, 0x934D5A8Au, 0x9E7BD1D4u, 0x0AC509B6u, 0x10229358u, 0x65882E0Cu,
    0xBAF9A598u};
static constexpr uint8_t kDoorPinEvent[N_DOOR_PINS] = {0, 0, 1, 2, 3, 4, 5, 6, 10, 11, 12, 13, 14, 15};
struct DoorPinBits
{
    uint32_t w[8];
};
static constexpr DoorPinBits DoorPinBitsMake()
{
    DoorPinBits b = {};
    for (int i = 0; i < N_DOOR_PINS; i++) b.w[(kDoorPins[i] >> 5) & 7] |= 1u << (kDoorPins[i] & 31);
    return b;
}
static constexpr DoorPinBits kDoorPinBits = DoorPinBitsMake();
static inline bool DoorsPin(uint32_t p)
{
    return ((kDoorPinBits.w[(p >> 5) & 7] >> (p & 31)) & 1) != 0;
}
// hides.h. Returns 0 (no part of a hiding place), 1 (held) or 2 (it runs, and no other module looks at it)
static int HidesOnFire(const uintptr_t* entity, uint32_t pin, const uintptr_t* trig);
// Called very often, so the cheap tests come first
static void __fastcall hCallTriggers(
    void* ei, void* edx, const uintptr_t* entity, const uint32_t* pin, const uintptr_t* trig, double unk)
{
    if (g_hidesHook && entity && pin)
    {
        uint32_t p = 0;
        __try
        {
            p = *pin;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            p = 0;
        }
        const int r = p ? HidesOnFire(entity, p, trig) : 0;
        if (r == 1) return;
        if (r == 2)
        {
            oCallTriggers(ei, edx, entity, pin, trig, unk);
            return;
        }
    }
    if (entity && pin)
    { // nodes.h logs the outputs of the co-op script's own nodes: their pins are compared first, then the node's id
        uint32_t p = 0;
        __try
        {
            p = *pin;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            p = 0;
        }
        const int tp = p ? NodeTestPin(p) : -1;
        if (tp >= 0) NodeProbeFire(entity, tp, trig);
        if (g_itemsOn && p && ItemsPin(p) && !t_fReplay && ItemsOnFire(entity, p, trig)) return; // Held by items.h
        if (g_doorsOn && p && DoorsPin(p) && !t_fReplay) DoorsOnFire(entity, p, trig); // Only watched, never held
    }
    if (g_fRowsOn && entity && pin && (!t_fReplay || (g_fHoldOn && !t_fLate)))
    {
        uint32_t p = 0;
        __try
        {
            p = *pin;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            p = 0;
        }
        if (p && FollowPinMaybe(p))
        {
            const int r = FollowOnFire(entity, p, trig);
            if (r == 1) return; // Held: the host's comes instead
            if (r == 2)
            {
                t_fDepth++;
                oCallTriggers(ei, edx, entity, pin, trig, unk);
                t_fDepth--;
                return;
            }
        }
    }
    oCallTriggers(ei, edx, entity, pin, trig, unk);
}
struct FPend
{
    FollowRec r;
    uint32_t gen, lvHash;
    DWORD inMs, inPlay, readyMs, unresMs, gateMs, notReadyMs, nextMs;
    uint16_t left;
}; // inPlay, readyMs and unresMs are on g_fPlayMs' clock, the other times on GetTickCount's
// How long this machine's world has run, in ms. It stands still while the game is paused (a movie, a menu, a load),
// because the NPCs that an event waits for don't come in then either
static DWORD g_fPlayMs = 1;
// On the same clock: 5 s after the world last began to run again. What a movie or a load held back comes in during that
// time (NPCs have come 2.7 s after a movie)
static DWORD g_fSettled = 1;
static DWORD FPlayed(DWORD since)
{
    if ((long)(since - g_fSettled) < 0) since = g_fSettled;
    return (long)(g_fPlayMs - since) > 0 ? g_fPlayMs - since : 0;
} // How long something has been waited for, on that clock and from g_fSettled at the earliest
// Enough for a client who watches both movies of Mission 1 to their end: 3.6 minutes of the host's events, about 630 at
// the busiest rate seen
#define F_PEND 1024
static FPend g_fPend[F_PEND];
static int g_fPendN = 0;
static volatile long g_fPlayed = 0, g_fPlayedKind[6], g_fFired[4], g_fStale = 0, g_fNoCopy = 0, g_fUnres = 0,
                     g_fGatedFrames = 0, g_fGatedLate = 0, g_fFaults = 0, g_fShadow = 0, g_fWaitCopy = 0,
                     g_fNotReady = 0, g_fNotReadyLost = 0, g_fOfGone = 0;
static bool GoneSince(uint64_t id64, DWORD at, long before); // copies.h
// Posts a command's result.
// Returns 1 (posted), 0 (a handle didn't resolve), 2 (its animation isn't loaded yet), 3 (the instigator isn't
// initialised yet) or -1 (a fault).
static int FollowPost(uintptr_t mgr, uint64_t t, uint64_t s, uint32_t kind, double delay, bool force)
{
    uint64_t tt = t, ss = s;
    int rc = 0;
    t_fReplay = 1;
    t_fPostOwn = 1;
    t_fPosted = 0;
    t_fGated = 0;
    t_fNotReady = 0;
    t_fForce = force ? 1 : 0;
    __try
    {
        reinterpret_cast<tSendMsg>(
            oSendMsg ? reinterpret_cast<void*>(oSendMsg) : reinterpret_cast<void*>(g_base + RVA_SEND_MSG))(
            reinterpret_cast<void*>(mgr), nullptr, &tt, &ss, kind, 0, nullptr, delay);
        rc = t_fNotReady ? 3 : t_fGated ? 2 : t_fPosted ? 1 : 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        rc = -1;
    }
    t_fReplay = 0;
    t_fPostOwn = 0;
    t_fForce = 0;
    return rc;
}
static void FollowHistAdd(const FollowRec& r, DWORD now) // Called with FLock held
{
    FHist& h = g_fHist[g_fHistHead++ % 96];
    h.tgt = r.tgt;
    h.src = r.src;
    h.kind = r.kind;
    h.pin = r.pin;
    h.ms = now;
    h.pl = g_localChr;
    h.path = r.path;
}
static void FollowTick() // Engine thread, client
{
    const DWORD now = GetTickCount();
    {
        // This machine's own loads. A new level drops the pending records (those meant for it come later, because the
        // level is named at the start of its load). Any load, also of the same level again, drops what was held or
        // played in the old player's world. What the host sent while this machine loaded stays queued: the host's
        // generation and level tell which of it is stale.
        static long s_lv = -1;
        static uintptr_t s_pl = 0;
        const uintptr_t pl = g_localChr;
        const bool newLevel = g_levelVer != s_lv;
        if (newLevel || (pl && pl != s_pl))
        {
            if (newLevel) g_fPendN = 0;
            const uintptr_t old = s_pl;
            FLock();
            for (FHeld& e : g_fHeld)
                if (e.used && old && e.pl == old) e.used = false;
            for (FHist& h : g_fHist)
                if (h.ms && old && h.pl == old) h.ms = 0;
            FUnlock();
            s_lv = g_levelVer;
            if (pl) s_pl = pl;
        }
    }
    { // A frame counts as 250 ms at most
        static DWORD s_was = 0;
        static bool s_stood = true;
        const bool stands = WorldStands();
        if (s_was && !stands) g_fPlayMs += now - s_was < 250 ? now - s_was : 250;
        if (s_stood && !stands) g_fSettled = g_fPlayMs + 5000;
        s_stood = stands;
        s_was = now;
    }
    const bool ready = g_copiesOn && g_localChr && g_followMode >= 1;
    if (!ready)
        g_fReadyMs = 0;
    else if (!g_fReadyMs)
        g_fReadyMs = now | 1;
    while (g_fInTail != g_fInHead && g_fPendN < F_PEND)
    {
        const FIn& e = g_fIn[g_fInTail & (F_IN - 1)];
        FPend& d = g_fPend[g_fPendN++];
        d.r = e.r;
        d.gen = e.gen;
        d.lvHash = e.lvHash;
        d.inMs = now;
        d.inPlay = g_fPlayMs;
        d.readyMs = 0;
        d.unresMs = 0;
        d.gateMs = 0;
        d.notReadyMs = 0;
        d.nextMs = 0;
        d.left = e.r.count ? (e.r.count > 64 ? 64 : e.r.count) : 1;
        MemoryBarrier();
        g_fInTail++;
    }
    const uintptr_t mgr = *reinterpret_cast<const uintptr_t*>(g_base + RVA_ENTITY_MGR);
    const uint32_t myLv = FollowLevelHash(), hostGen = g_fHostGen;
    int slot = 0, posted = 0;
    for (int k = 0; k < g_fPendN;)
    {
        FPend& d = g_fPend[k];
        int verdict = 0; // 0: kept, 1: done, 2: dropped
        const bool out = d.r.path == FP_OUT;
        if (d.gen != hostGen)
        {
            verdict = 2;
            InterlockedIncrement(&g_fStale);
        }
        else if (g_fPlayMs - d.inPlay > 120000)
        {
            verdict = 2;
            InterlockedIncrement(&g_fStale);
            if (d.notReadyMs) InterlockedIncrement(&g_fNotReadyLost);
            FevPut(d.notReadyMs ? FE_NOTREADY : FE_OLD, d.r.path, d.r.group, d.r.tgt, d.r.src, d.r.kind, d.r.pin,
                d.r.count, 0);
        }
        else if (!ready || !mgr)
        {
        } // Kept: this machine's level isn't in yet
        else if (d.lvHash != myLv)
        {
            verdict = 2;
            InterlockedIncrement(&g_fStale);
        } // Meant for another level
        else if (d.nextMs && (long)(now - d.nextMs) < 0)
        {
        } // Kept: the instigator isn't initialised yet, tried again once a second (120 s at most)
        else if (posted < 96)
        {
            if (!d.readyMs) d.readyMs = g_fPlayMs;
            bool blocked = false; // The host's order is kept for each node and each NPC
            for (int j = 0; j < k && !blocked; j++)
                if (g_fPend[j].r.tgt == d.r.tgt || (d.r.src && g_fPend[j].r.src == d.r.src)) blocked = true;
            // A job's event or a C row has no copy to wait for
            const bool npcRow = !(d.r.group & FG_TASK) && (!out || d.r.group != FG_C);
            const int ci = blocked || !npcRow ? -1 : CopyByHandle(d.r.src);
            // The host has sent the NPC away meanwhile (its last command ended and the script despawned it at once), so
            // there is no copy to wait for. None is needed: the node's outputs only use the NPC's Character node, which
            // stays. Example: CMD_GoTo_David.succeeded in Mission 4.
            const bool left = !blocked && npcRow && ci < 0 && GoneSince(d.r.src, d.inMs, 2000);
            if (blocked)
            {
            }
            else if (npcRow && !left && (ci < 0 || ci >= COPY_NPCS))
            { // Its NPC isn't a copy here yet: waited for, 5 s of play at most
                if (FPlayed(d.readyMs) > 5000)
                {
                    verdict = 2;
                    InterlockedIncrement(&g_fNoCopy);
                    FevPut(FE_NOCOPY, d.r.path, d.r.group, d.r.tgt, d.r.src, d.r.kind, d.r.pin, d.r.count, 0);
                }
                else
                    InterlockedIncrement(&g_fWaitCopy);
            }
            else if (g_followMode < 2)
            { // Shadow mode: only logged
                verdict = 1;
                InterlockedIncrement(&g_fShadow);
                if (left) InterlockedIncrement(&g_fOfGone);
                FevPut(FE_SHADOW, d.r.path, d.r.group, d.r.tgt, d.r.src, d.r.kind, d.r.pin, d.r.count, 0);
            }
            else
            {
                FLock(); // This machine's own held ones of it are dropped, the host's counts
                for (FHeld& e : g_fHeld)
                    if (e.used && FHeldMatch(e, d.r.path, d.r.tgt, d.r.src, d.r.kind, d.r.pin))
                    {
                        e.used = false;
                        InterlockedIncrement(&g_fLocalDropped);
                    }
                FUnlock();
                const bool force = d.gateMs && now - d.gateMs > 10000;
                while (d.left > 0)
                {
                    const int rc = out ? FollowFire(mgr, d.r.tgt, d.r.src, d.r.pin, d.r.kind)
                                       : FollowPost(mgr, d.r.tgt, d.r.src, d.r.kind, (double)(slot++) * 1e-6, force);
                    if (rc == 1)
                    {
                        d.left--;
                        posted++;
                        d.notReadyMs = 0;
                        d.nextMs = 0;
                        if (out)
                            InterlockedIncrement(&g_fFired[d.r.group & 3]);
                        else
                        {
                            InterlockedIncrement(&g_fPlayed);
                            InterlockedIncrement(&g_fPlayedKind[FollowKindIdx(d.r.kind)]);
                        }
                        continue;
                    }
                    if (rc == 2)
                    {
                        if (!d.gateMs) d.gateMs = now;
                        InterlockedIncrement(&g_fGatedFrames);
                        break;
                    }
                    if (rc == 3)
                    {
                        if (!d.notReadyMs)
                        {
                            d.notReadyMs = now;
                            InterlockedIncrement(&g_fNotReady);
                        }
                        d.nextMs = now + 1000;
                        break;
                    } // The instigator isn't initialised yet
                    if (rc < 0)
                    {
                        InterlockedIncrement(&g_fFaults);
                        FevPut(FE_FAULT, d.r.path, d.r.group, d.r.tgt, d.r.src, d.r.kind, d.r.pin, d.r.count, 0);
                        d.left = 0;
                        verdict = 2;
                        break;
                    }
                    if (!d.unresMs) d.unresMs = g_fPlayMs; // A handle didn't resolve: its area isn't loaded here yet
                    if (FPlayed(d.unresMs) > 3000)
                    {
                        InterlockedIncrement(&g_fUnres);
                        FevPut(FE_UNRESOLVED, d.r.path, d.r.group, d.r.tgt, d.r.src, d.r.kind, d.r.pin, d.r.count, 0);
                        d.left = 0;
                        verdict = 2;
                    }
                    break;
                }
                if (!d.left && verdict == 0)
                {
                    verdict = 1;
                    FLock();
                    FollowHistAdd(d.r, now);
                    FUnlock();
                    if (force) InterlockedIncrement(&g_fGatedLate);
                    if (left) InterlockedIncrement(&g_fOfGone);
                    FevPut(force ? FE_GATED_LATE : FE_PLAYED, d.r.path, d.r.group, d.r.tgt, d.r.src, d.r.kind, d.r.pin,
                        d.r.count, (uint16_t)(now - d.inMs > 65535 ? 65535 : now - d.inMs));
                }
            }
        }
        if (verdict)
        {
            memmove(&g_fPend[k], &g_fPend[k + 1], (size_t)(g_fPendN - k - 1) * sizeof(FPend));
            g_fPendN--;
        } // The others keep their order
        else
            k++;
    }
    // This machine's own events that the host never sent, 8 s after they fired or after this machine got ready (at once
    // when the hold ends because the host left). What comes from a behaviour node or a job is dropped, because the
    // host's NPC decides that. The rest is fired late.
    if (mgr)
    {
        FHeld late[8];
        int nl = 0;
        const bool holdOn = g_fHoldOn;
        FLock();
        for (FHeld& e : g_fHeld)
        {
            if (!e.used || nl >= 8) continue;
            const DWORD from = g_fReadyMs && (long)(g_fReadyMs - e.ms) > 0 ? g_fReadyMs : e.ms;
            if (holdOn && (!g_fReadyMs || MsAge(from, now) < 8000)) continue;
            late[nl++] = e;
            e.used = false;
        }
        FUnlock();
        for (int i = 0; i < nl; i++)
        {
            const FHeld& e = late[i];
            if ((e.path == FP_OUT && e.group == FG_C) || (e.group & FG_TASK))
            {
                InterlockedIncrement(&g_fLocalBrainDrop);
                FevPut(FE_LOCAL_DROP, e.path, e.group, e.tgt, e.src, e.kind, e.pin, 1, 0);
                continue;
            }
            t_fLate = 1;
            const int rc = e.path == FP_OUT ? FollowFire(mgr, e.tgt, e.src, e.pin, e.kind)
                                            : FollowPost(mgr, e.tgt, e.src, e.kind, (double)(slot++) * 1e-6, true);
            t_fLate = 0;
            InterlockedIncrement(&g_fLocalLate);
            FevPut(FE_LOCAL_LATE, e.path, e.group, e.tgt, e.src, e.kind, e.pin, 1, (uint16_t)(rc == 1 ? 1 : 0));
        }
    }
}

// ---- the host keeps the partner's area awake ----
//
// The zone the partner is in (from its status) gets a viewpoint of its own every frame, and the host's own script can't
// lower that zone's priority below the viewpoint's.
typedef void(__fastcall* tSetVpZone)(void* zm, void* edx, uint32_t slot, uint32_t zone);
typedef void(__fastcall* tZonePrio)(void* rec, void* edx, uint32_t value, uint32_t h0, uint32_t h1, uint32_t h2);
static tZonePrio oZonePrio = nullptr;
static volatile uint32_t g_fZoneNow = 0; // The partner's zone this frame (0: none, or this player's own)
static volatile long g_zoneCalls = 0, g_zoneClamps = 0;
// The zone manager's thread.
// The original releases the handle (h0 to h2).
static void __fastcall hZonePrio(void* rec, void* edx, uint32_t value, uint32_t h0, uint32_t h1, uint32_t h2)
{
    oZonePrio(rec, edx, value, h0, h1, h2);
    const uint32_t z = g_fZoneNow;
    if (z && value == 100)
    {
        // 100 is a viewpoint's priority. Inside the original the script's requests can lower it: in the partner's zone
        // it is put back.
        __try
        {
            uint32_t* p = reinterpret_cast<uint32_t*>(rec);
            if (p[3] == z && p[0] != 100)
            {
                p[0] = 100;
                InterlockedIncrement(&g_zoneClamps);
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }
}
static void FollowZoneTick() // Engine thread, host
{
    static uint32_t s_valid = 0;
    static DWORD s_validMs = 0;
    uint32_t z = 0;
    if (g_fCapOn && g_levelRunning && g_fZoneShare && g_zoneOk && g_partner.zoneMs &&
        GetTickCount() - g_partner.zoneMs < 3500)
    { // Not while this level still loads
        const uint32_t pz = g_partner.zone;
        if (pz && pz != 0xFFFFFFFFu)
        {
            s_valid = pz;
            s_validMs = GetTickCount();
            z = pz;
        }
        else if (s_valid && GetTickCount() - s_validMs < 10000)
            z = s_valid; // In a vent or on a ladder a player has no zone: the last one counts, for 10 s
    }
    uint32_t mine = 0;
    if (g_localChr) SafeCopy(g_localChr + OFF_CHR_ZONE, &mine, 4);
    if (z == mine) z = 0; // This player's own viewpoint holds that zone already
    g_fZoneNow = z;
    if (!z) return;
    uintptr_t zm = 0;
    if (!SafeRead(g_base + RVA_ZONE_MGR, &zm) || !zm) return;
    __try
    {
        reinterpret_cast<tSetVpZone>(g_base + RVA_SET_VP_ZONE)(reinterpret_cast<void*>(zm), nullptr, 0, z);
        InterlockedIncrement(&g_zoneCalls);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        g_zoneOk = false;
    }
}

// ---- the main loop's part, and the hooks ----
static void FollowPoll() // Main loop, both machines: the mode in force, the host's capture, the client's hold
{
    g_followMode = g_isHost
                       ? g_followCfg
                       : (g_followHostMode < 0 ? 0 : (g_followCfg < g_followHostMode ? g_followCfg : g_followHostMode));
    // Once it runs, the capture survives 15 s without a word from the partner, like the other captures.
    const bool partnerHere = g_partner.seen &&
                             MsAge(g_partner.lastMs, GetTickCount()) < (g_fCapOn || g_fHoldOn ? 15000 : 5000) &&
                             g_levelName[0] && !_stricmp(g_partner.level, g_levelName);
    { // The world is up from the end of its load (startline.h) until its player goes or another level loads
        static uintptr_t s_pl = 0;
        static long s_lv = -1;
        const uintptr_t pl = LocalPlayer();
        if ((s_pl && !pl) || g_levelVer != s_lv) g_worldUp = false;
        s_pl = pl;
        s_lv = g_levelVer;
    }
    // Events are taken from the end of this machine's load, also while the partner is still loading the level
    g_fCapOn = g_isHost && g_followMode >= 1 && cooplink::HasPeer() && partnerHere && (LocalPlayer() != 0 || g_worldUp);
    { // Logged once a load, with the time of the loader's end, which is about when the script's first frame runs
        static bool s_cap = false;
        static long s_seq = -1;
        const bool cap = g_fCapOn;
        if (cap && (!s_cap || g_worldSeq != s_seq))
        {
            s_seq = g_worldSeq;
            printf(
                "[follow] host: taking your NPCs' results from now on (tick %u; the loader's end was at %u; your player %s; the partner %s)\n",
                GetTickCount(), g_worldMs, LocalPlayer() ? "is there" : "isn't there yet",
                g_partner.inLevel ? "is in it" : "is loading it");
        }
        s_cap = cap;
    }
    // When it goes off, FollowTick (which runs with the copies) fires or drops what was held back until then
    g_fHoldOn = !g_isHost && g_followMode >= 2 && g_charsMode && partnerHere && g_partner.host;
    g_fRowsOn = g_fOutOk && (g_fCapOn || g_fHoldOn);
}
// Called by the send_message hook (weapons.h), any thread: the host's capture, the client's hold. Returns true if the
// message is held.
static bool FollowOnSendMsg(const void* target, const void* source, uint32_t id, uint32_t size)
{
    if (!FollowKind(id) || t_fReplay) return false;
    if (g_isHost)
    {
        if (g_fCapOn) FollowCapture(target, source, id, size);
        return false;
    }
    return g_fHoldOn && FollowHoldLocal(target, source, id, size);
}
// Main loop: prints the events, at most 12 lines in 5 s, and only the first 24 played ones of a level
static void FollowLogPump()
{
    static DWORD s_win = 0;
    static int s_lines = 0;
    static long s_over = 0, s_lv = -1;
    static int s_played = 0;
    if (g_levelVer != s_lv)
    {
        s_lv = g_levelVer;
        s_played = 0;
    }
    const DWORD now = GetTickCount();
    FollowEvent e;
    while (FevTake(&e))
    {
        if (e.kind == FE_PLAYED && s_played++ >= 24) continue;
        if (now - s_win >= 5000)
        {
            if (s_over) printf("[follow]   (%ld more events not shown)\n", s_over);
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
        const int ci = CopyByHandle(e.src);
        const char* nm = ci >= 0 && g_copy[ci].name[0] ? g_copy[ci].name : "?";
        // The node's own id, printed low byte first, as it stands in the level's files
        const uint32_t own = (uint32_t)e.tgt;
        char node[16];
        sprintf_s(node, "%02X-%02X-%02X-%02X", own & 0xFF, (own >> 8) & 0xFF, (own >> 16) & 0xFF, own >> 24);
        char what[96];
        if (e.path == FP_OUT)
        {
            const FollowRow* row = FollowRowFind(own, e.pin, 0);
            sprintf_s(what, "%s.%s", row ? kFollowNames[row->typeName] : "?", row ? kFollowNames[row->pinName] : "?");
        }
        else
            sprintf_s(what, "command %s", FollowKindName(e.id));
        switch (e.kind)
        {
        case FE_PLAYED:
            if (e.extra == 65535)
                printf("[follow] the host's %s of [%s] (%s) played here%s, over a minute after it came\n", what, node,
                    nm, e.count > 1 ? " (repeats)" : "");
            else
                printf("[follow] the host's %s of [%s] (%s) played here%s, %u ms after it came\n", what, node, nm,
                    e.count > 1 ? " (repeats)" : "", (unsigned)e.extra);
            break;
        case FE_GATED_LATE:
            printf(
                "[follow] !! the host's %s of [%s] (%s) played past its animation's stream gate after 10 s (the engine may drop it)\n",
                what, node, nm);
            break;
        case FE_NOCOPY:
            printf("[follow] !! the host's %s of [%s]: its NPC %016llX isn't a copy here after 5 s of play -- let go\n",
                what, node, (unsigned long long)e.src);
            break;
        case FE_UNRESOLVED:
            printf(
                "[follow] !! the host's %s of [%s] (%s): the node or its NPC isn't loaded here (3 s of play) -- let go\n",
                what, node, nm);
            break;
        case FE_NOTREADY:
            printf(
                "[follow] !! the host's %s of [%s] (%s): its instigator never got ready here (120 s of play) -- let go\n",
                what, node, nm);
            break;
        case FE_OLD:
            printf(
                "[follow] !! the host's %s of [%s] (%s): it waited 120 s of play here, for others before it or for the host's NPCs -- let go\n",
                what, node, nm);
            break;
        case FE_LOCAL_LATE:
            printf("[follow] !! this machine's own %s of [%s] (%s) -- the host never sent it: fired 8 s late%s\n", what,
                node, nm, e.extra ? "" : " (didn't resolve)");
            break;
        case FE_LOCAL_DROP:
            printf("[follow] this machine's own %s of [%s] -- the host's brain never did it: dropped\n", what, node);
            break;
        case FE_SHADOW: printf("[follow] (shadow) would play the host's %s of [%s] (%s)\n", what, node, nm); break;
        case FE_FAULT: printf("[follow] !! the host's %s of [%s] (%s): a fault playing it\n", what, node, nm); break;
        }
    }
}
static int InstallFollowHooks(GameBase base) // Returns bits: 1 post_callback, 2 the output path, 4 the zones
{
    int bits = 0;
    for (const FollowRow& r : kFollowRows) g_fPinBits[(r.pin >> 5) & 127] |= 1u << (r.pin & 31);
    for (int k = 0; k < FEV_N; k++) g_fev[k].seq = k;
    for (int k = 0; k < F_RAW; k++) g_fRaw[k].seq = k;
    // Not from 0: after a crash of the host the client may still hold records of its earlier run
    g_fGen = (long)(NowMs() * 2654435761u);
    MemoryBarrier();
    g_fevReady = true;
    static const unsigned char pSeh[] = {
        0x55, 0x8B, 0xEC, 0x6A, 0xFF, 0x68}; // push ebp; mov ebp,esp; push -1; push <SEH handler> (not compared)
    static const unsigned char aFs[] = {0x64, 0xA1, 0x00, 0x00, 0x00, 0x00}; // +10: mov eax,fs:[0]
    { // post_callback
        static const unsigned char aCb2[] = {0x8B, 0xD9, 0x68}; // +0x28: mov ebx,ecx; push <the script lock>
        const uintptr_t pc = base + RVA_POST_CALLBACK;
        if (BytesAt(pc, pSeh, sizeof(pSeh)) && BytesAt(pc + 10, aFs, sizeof(aFs)) &&
            BytesAt(pc + 0x28, aCb2, sizeof(aCb2)) &&
            MH_CreateHook(reinterpret_cast<LPVOID>(pc), reinterpret_cast<LPVOID>(&hPostCb),
                reinterpret_cast<LPVOID*>(&oPostCb)) == MH_OK &&
            MH_EnableHook(reinterpret_cast<LPVOID>(pc)) == MH_OK)
            bits |= 1;
    }
    { // call_triggers, and the functions that the output path calls
        static const unsigned char pCt[] = {0x55, 0x8B, 0xEC, 0xDD, 0x45, 0x14, 0x8B,
            0x55}; // push ebp; mov ebp,esp; fld qword [ebp+0x14]; mov edx,[ebp+0x10]
        static const unsigned char aRes[] = {
            0x8B, 0xF9, 0xC7, 0x45, 0xF0, 0x00, 0x00, 0x00}; // resolver +0x28: mov edi,ecx; mov dword [ebp-0x10],0
        static const unsigned char pFree[] = {
            0x56, 0x8B, 0xF1, 0x8B, 0x06, 0x8B, 0x50, 0x04}; // push esi; mov esi,ecx; mov eax,[esi]; mov edx,[eax+4]
        // partner.h has hooked the resolver by now, after checking its first bytes itself (g_rawLookupVerified).
        const bool calls =
            (BytesAt(base + RVA_RESOLVE, pSeh, sizeof(pSeh)) || g_rawLookupVerified) &&
            BytesAt(base + RVA_RESOLVE + 10, aFs, sizeof(aFs)) &&
            BytesAt(base + RVA_RESOLVE + 0x28, aRes, sizeof(aRes)) &&
            BytesAt(base + RVA_BUILD_CTX, pSeh, sizeof(pSeh)) && BytesAt(base + RVA_BUILD_CTX + 10, aFs, sizeof(aFs)) &&
            BytesAt(base + RVA_CTX_CLEAN, pSeh, sizeof(pSeh)) && BytesAt(base + RVA_CTX_CLEAN + 10, aFs, sizeof(aFs)) &&
            BytesAt(base + RVA_HOLDER_FREE, pFree, sizeof(pFree));
        const uintptr_t ct = base + RVA_CALL_TRIGGERS;
        if (calls && BytesAt(ct, pCt, sizeof(pCt)) &&
            MH_CreateHook(reinterpret_cast<LPVOID>(ct), reinterpret_cast<LPVOID>(&hCallTriggers),
                reinterpret_cast<LPVOID*>(&oCallTriggers)) == MH_OK &&
            MH_EnableHook(reinterpret_cast<LPVOID>(ct)) == MH_OK)
        {
            g_fOutOk = true;
            bits |= 2;
        }
    }
    { // The zones: the viewpoint setter (called) and the priority setter (hooked)
        static const unsigned char pPrio[] = {
            0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x08, 0x89, 0x01}; // push ebp; mov ebp,esp; mov eax,[ebp+8]; mov [ecx],eax
        const uintptr_t pz = base + RVA_ZONE_PRIO;
        if (BytesAt(base + RVA_SET_VP_ZONE, pSeh, sizeof(pSeh)) &&
            BytesAt(base + RVA_SET_VP_ZONE + 10, aFs, sizeof(aFs)) && BytesAt(pz, pPrio, sizeof(pPrio)) &&
            MH_CreateHook(reinterpret_cast<LPVOID>(pz), reinterpret_cast<LPVOID>(&hZonePrio),
                reinterpret_cast<LPVOID*>(&oZonePrio)) == MH_OK &&
            MH_EnableHook(reinterpret_cast<LPVOID>(pz)) == MH_OK)
        {
            g_zoneOk = true;
            bits |= 4;
        }
    }
    return bits;
}
