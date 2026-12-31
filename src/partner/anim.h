#pragma once
// References to animation clips and animation sets: each one that is taken is given back.
//
// A copy's scripted animation (AT 18) needs its clip loaded on this machine, or the engine refuses the start and the
// copy stands in the bind pose. On the host the script's own play command loads it; on the client that command never
// runs for a copy, so the clip is asked for here. Each request is a reference that has to go back, because streamed
// clips share a fixed pool of 3.49 MB (CA_ALLOCATOR_STREAMED_ANIMATION). So it is noted with its owner (a copy's entry
// and occupant) and given back a while after the owner last needed the clip, or when the owner is gone.
//
// A set counts its holders too. It is held only while something of it is in use, and everything goes back before the
// game empties its table of sets between two levels. A set still held then would stay in the sets' pool of 900 KB with
// its parents and its file. After some levels a new set's file would find no room there, the game would give that set
// up for good (VA 0xA2FA90), and the characters that wait for it would never be made.
#include "core/base.h"

// VA 0xA37360 cdecl(SharedPtr* out, const HashedString* setKey) -> out: a set's clip DB, made and read if need be
#define RVA_ANIM_SET_DB 0x637360
// VA 0xA39060 __thiscall(setDB, const HashedString* clip, const HashedString* context) ret 8 -> found: asks for a clip,
// which takes a reference (VA 0xA38F00). For a resident clip this and the release do nothing.
#define RVA_ANIM_CLIP_STREAM 0x639060
// VA 0xA36BB0, the same signature: gives one back (VA 0xA30BE0; at 0 the data is freed)
#define RVA_ANIM_CLIP_RELEASE 0x636BB0
#define RVA_ANIM_CLIP_LOADED 0x636970 // VA 0xA36970, the same signature -> loaded
// VA 0xA31490 cdecl(): empties the tables of sets, clips and trees between two levels (its one caller: VA 0x7D9D5A)
#define RVA_ANIM_EMPTY 0x631490
#define RVA_ANIM_NONE_KEY 0x12A6548 // VA 0x16A6548: the "none" context key (valid once bit 0 of VA 0x16A6558 is set)
#define RVA_ANIM_NONE_INIT 0x12A6558
#define RVA_ANIM_LOCK 0x17E1C54 // VA 0x1BE1C54: the animation system's CRITICAL_SECTION, held by its own update too
// VA 0x1BE1BDC -> CA_ALLOCATOR_ANIMATION_DB (0xE1000 bytes): +4 its size, +0x74 in use, +0x78 the most ever in use
#define RVA_ANIM_DB_POOL 0x17E1BDC
// In a set's clip DB: 0 not loaded (or its file couldn't be), 1 asked for, 2 read, 3 ready.
#define ANIM_SET_STATE 0x40
struct AnimKey
{
    const char* text;
    unsigned len;
    unsigned hash;
}; // the engine's HashedString: only the hash is read
typedef void*(__cdecl* tAnimSet)(void* out, const AnimKey* set);
typedef unsigned(__fastcall* tAnimClip)(void* db, void* edx, const AnimKey* clip, const AnimKey* ctx);
struct AnimCalls
{
    tAnimSet set;
    tAnimClip take, give, loaded;
    LPCRITICAL_SECTION lock;
    const unsigned char* noneInit;
    const AnimKey* none;
};
static AnimCalls g_an = {}; // the tests put their own functions in
static bool g_anHooked = false; // the hook at the end of a level is in place; without it nothing is ever held

// 1 = the four functions start as disassembled (each with push ebp; mov ebp,esp; sub esp,0x10; push esi; push edi)
static int AnimFnOk()
{
    static int s_ok = -1;
    if (s_ok < 0 && g_base)
    {
        static const unsigned char pro[8] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x10, 0x56, 0x57};
        s_ok = BytesAt(g_base + RVA_ANIM_SET_DB, pro, 8) && BytesAt(g_base + RVA_ANIM_CLIP_STREAM, pro, 8) &&
                       BytesAt(g_base + RVA_ANIM_CLIP_RELEASE, pro, 8) && BytesAt(g_base + RVA_ANIM_CLIP_LOADED, pro, 8)
                   ? 1
                   : 0;
        if (s_ok)
            g_an = {reinterpret_cast<tAnimSet>(g_base + RVA_ANIM_SET_DB),
                reinterpret_cast<tAnimClip>(g_base + RVA_ANIM_CLIP_STREAM),
                reinterpret_cast<tAnimClip>(g_base + RVA_ANIM_CLIP_RELEASE),
                reinterpret_cast<tAnimClip>(g_base + RVA_ANIM_CLIP_LOADED),
                reinterpret_cast<LPCRITICAL_SECTION>(g_base + RVA_ANIM_LOCK),
                reinterpret_cast<const unsigned char*>(g_base + RVA_ANIM_NONE_INIT),
                reinterpret_cast<const AnimKey*>(g_base + RVA_ANIM_NONE_KEY)};
    }
    return s_ok;
}
struct AnimHold
{
    // The animation system's lock (it nests), held while something of the system is read or changed. on: there is a
    // system to ask.
    bool on;
    AnimHold() : on(g_anHooked && g_an.lock && (*g_an.noneInit & 1))
    {
        if (on) EnterCriticalSection(g_an.lock);
    }
    ~AnimHold()
    {
        if (on) LeaveCriticalSection(g_an.lock);
    }
    AnimHold(const AnimHold&) = delete;
    AnimHold& operator=(const AnimHold&) = delete;
};
static volatile long g_anNoSet = 0, g_anAsked = 0, g_anNotFound = 0, g_anTaken = 0, g_anGiven = 0, g_anStale = 0,
                     g_anFull = 0, g_anHeld = 0, g_anPeak = 0;
static volatile long g_anSets = 0, g_anSetsTaken = 0, g_anSetsGiven = 0;

// ---- the sets held here (under AnimHold) ----
struct SetRef
{
    unsigned h;
    uintptr_t db, count;
    DWORD idleMs, missMs;
}; // db 0 = there is no such set (asked again after 2 s)
#define SETREF_MAX 24
#define SETREF_GRACE_MS 3000
static SetRef g_aset[SETREF_MAX];
static int g_asetN = 0;
// The set's clip DB once it is ready, else 0. *state: how far its file is (ANIM_SET_STATE), -1 = there is no such set.
static uintptr_t AnimSetDb(unsigned setHash, int* state)
{
    *state = -1;
    if (!setHash) return 0;
    const DWORD now = GetTickCount();
    int k = 0;
    while (k < g_asetN && g_aset[k].h != setHash) k++;
    if (k == g_asetN)
    {
        if (g_asetN >= SETREF_MAX)
        {
            InterlockedIncrement(&g_anNoSet);
            return 0;
        }
        g_aset[g_asetN++] = {setHash, 0, 0, 0, 0};
    }
    SetRef& s = g_aset[k];
    s.idleMs = 0;
    if (!s.db)
    {
        if (s.missMs && MsAge(s.missMs, now) < 2000) return 0;
        struct
        {
            uintptr_t obj, count;
        } sp = {0, 0};
        const AnimKey key = {"", 0, setHash};
        __try
        {
            g_an.set(&sp, &key);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            sp.obj = 0;
        }
        if (sp.obj < 0x10000 || sp.count < 0x10000)
        {
            s.missMs = now | 1;
            InterlockedIncrement(&g_anNoSet);
            return 0;
        }
        s.db = sp.obj;
        s.count = sp.count;
        InterlockedIncrement(&g_anSets);
        InterlockedIncrement(&g_anSetsTaken);
    }
    if (!SafeCopy(s.db + ANIM_SET_STATE, state, 4))
    {
        *state = -1;
        return 0;
    }
    return *state == 3 ? s.db : 0;
}
// Gives up a set. Its other holders keep it; without any, the game's own update lets it go.
static void AnimSetGive(int k)
{
    const SetRef s = g_aset[k];
    g_aset[k] = g_aset[--g_asetN];
    if (!s.db) return;
    InterlockedDecrement(&g_anSets);
    InterlockedIncrement(&g_anSetsGiven);
    __try
    {
        uintptr_t* const c = reinterpret_cast<uintptr_t*>(s.count);
        typedef void(__fastcall * tVoid)(void*); // c, the count block: {vtable, holders, watchers}
        if (InterlockedDecrement(reinterpret_cast<volatile long*>(c + 1)) == 0)
        {
            // The last holder, which it never is while the game's table has the set. If it is, this does what the game
            // does.
            reinterpret_cast<tVoid*>(c[0])[0](c);
            if (InterlockedDecrement(reinterpret_cast<volatile long*>(c + 2)) == 0)
                reinterpret_cast<tVoid*>(c[0])[1](c);
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}
static int AnimCall(tAnimClip fn, uintptr_t db, unsigned clip, unsigned ctx) // returns 1 or 0, -1 after a fault
{
    const AnimKey ck = {"", 0, clip}, cx = {"", 0, ctx};
    __try
    {
        return (fn(reinterpret_cast<void*>(db), nullptr, &ck, ctx ? &cx : g_an.none) & 0xFF) ? 1 : 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return -1;
    }
}
// Where a clip was found: in the default table ("none", ctx 0) or in the table of one animation context (a stance:
// crouched, in a vent and so on).
#define AN_NOTFOUND 0xFFFFFFFFu
static struct
{
    unsigned set, clip, ctx;
} s_anMemo[128];
static int s_anMemoN = 0, s_anMemoNext = 0;
static bool AnimMemo(unsigned set, unsigned clip, unsigned* ctx)
{
    for (int k = 0; k < s_anMemoN; k++)
        if (s_anMemo[k].set == set && s_anMemo[k].clip == clip)
        {
            *ctx = s_anMemo[k].ctx;
            return true;
        }
    return false;
}
// Under AnimHold. Returns 1 = taken, 0 = in no table, -1 = not possible now.
static int AnimTakeRef(unsigned set, unsigned clip, unsigned* outCtx)
{
    int st = 0;
    const uintptr_t db = AnimSetDb(set, &st);
    if (!db || !clip) return -1;
    unsigned memo = 0;
    if (AnimMemo(set, clip, &memo))
    { // its table is known: one call, one reference
        if (memo == AN_NOTFOUND) return 0;
        const int r = AnimCall(g_an.take, db, clip, memo);
        if (r == 1) *outCtx = memo;
        return r;
    }
    InterlockedIncrement(&g_anAsked);
    // First "none", then each context of the set. Only the call that finds the clip takes a reference.
    unsigned ctx = AN_NOTFOUND;
    int r = AnimCall(g_an.take, db, clip, 0);
    if (r == 1)
        ctx = 0;
    else if (r == 0)
    {
        uintptr_t cm = 0, keys = 0;
        unsigned n = 0, nz = 0;
        if (SafeRead(db + 0x28, &cm) && cm >= 0x10000 && SafeRead(cm + 8, &keys) && keys >= 0x10000 &&
            SafeCopy(cm + 0x10, &n, 4) && SafeCopy(cm + 0x14, &nz, 4) && nz && n <= 512)
            for (unsigned k = 0; k < n; k++)
            {
                unsigned h = 0;
                if (!SafeCopy(keys + k * 8, &h, 4) || !h) continue;
                const int rc = AnimCall(g_an.take, db, clip, h);
                if (rc == 1)
                {
                    ctx = h;
                    break;
                }
                if (rc < 0) return -1;
            }
        if (ctx == AN_NOTFOUND) InterlockedIncrement(&g_anNotFound);
    }
    else
        return -1;
    const int k = s_anMemoN < 128 ? s_anMemoN++ : (s_anMemoNext++ & 127);
    s_anMemo[k].set = set;
    s_anMemo[k].clip = clip;
    s_anMemo[k].ctx = ctx;
    if (ctx == AN_NOTFOUND) return 0;
    *outCtx = ctx;
    return 1;
}
// Engine thread. Returns 1 = loaded, 0 = not yet (or its set isn't), -1 = can't tell. The check takes no reference.
static int AnimLoaded(unsigned set, unsigned clip)
{
    AnimHold a;
    if (!a.on || !clip) return -1;
    int st = 0;
    const uintptr_t db = AnimSetDb(set, &st);
    if (!db) return st == 1 || st == 2 ? 0 : -1;
    unsigned ctx = 0;
    if (!AnimMemo(set, clip, &ctx) || ctx == AN_NOTFOUND) return -1;
    return AnimCall(g_an.loaded, db, clip, ctx);
}
// ---- the references and their owners (engine thread, and at the end of a level) ----
struct ClipRef
{
    unsigned set, clip, ctx;
    int owner;
    long gen;
    DWORD idleMs;
};
#define CLIPREF_MAX 256
#define CLIPREF_GRACE_MS 1500
static ClipRef g_cref[CLIPREF_MAX];
static int g_crefN = 0;
static bool ClipTake(int owner, long gen, unsigned set, unsigned clip) // true = the owner holds it now
{
    if (!set || !clip) return false;
    AnimHold a;
    if (!a.on) return false;
    for (int k = 0; k < g_crefN; k++)
    {
        ClipRef& c = g_cref[k];
        if (c.owner == owner && c.gen == gen && c.set == set && c.clip == clip)
        {
            c.idleMs = 0;
            return true;
        }
    }
    if (g_crefN >= CLIPREF_MAX)
    {
        InterlockedIncrement(&g_anFull);
        return false;
    }
    unsigned ctx = 0;
    if (AnimTakeRef(set, clip, &ctx) != 1) return false;
    g_cref[g_crefN++] = {set, clip, ctx, owner, gen, 0};
    InterlockedIncrement(&g_anTaken);
    g_anHeld = g_crefN;
    if (g_crefN > g_anPeak) g_anPeak = g_crefN;
    return true;
}
// Under AnimHold. A set is held as long as a clip of it is, so this is the set the reference was taken on.
static void ClipGive(int k)
{
    const ClipRef c = g_cref[k];
    int st = 0;
    g_cref[k] = g_cref[--g_crefN];
    g_anHeld = g_crefN;
    const uintptr_t db = AnimSetDb(c.set, &st);
    InterlockedIncrement(db && AnimCall(g_an.give, db, c.clip, c.ctx) == 1 ? &g_anGiven : &g_anStale);
}
// Each frame: the owner (occupant gen) needs the clip it plays and the one it waits for. Its other references go back
// after a while.
static void ClipKeep(int owner, long gen, unsigned set0, unsigned clip0, unsigned set1, unsigned clip1, DWORD now)
{
    if (!g_crefN) return;
    AnimHold a;
    if (!a.on) return;
    for (int k = 0; k < g_crefN;)
    {
        ClipRef& c = g_cref[k];
        if (c.owner != owner)
        {
            k++;
            continue;
        }
        const bool need = c.gen == gen &&
                          ((clip0 && c.clip == clip0 && c.set == set0) || (clip1 && c.clip == clip1 && c.set == set1));
        if (need)
        {
            c.idleMs = 0;
            k++;
            continue;
        }
        if (!c.idleMs)
        {
            c.idleMs = now | 1;
            k++;
            continue;
        }
        if (MsAge(c.idleMs, now) >= CLIPREF_GRACE_MS)
        {
            ClipGive(k);
            continue;
        }
        k++;
    }
}
// Engine thread, every frame, host and client. ownerLive(owner, gen) says whether an owner still exists; one that is
// gone (a copy let go, or another occupant in its entry) gives everything back.
static void ClipSweep(bool (*ownerLive)(int owner, long gen), DWORD now)
{
    if (!g_crefN && !g_asetN) return;
    AnimHold a;
    if (!a.on) return;
    for (int k = 0; k < g_crefN;)
    {
        ClipRef& c = g_cref[k];
        if (ownerLive(c.owner, c.gen))
        {
            k++;
            continue;
        }
        if (!c.idleMs)
        {
            c.idleMs = now | 1;
            k++;
            continue;
        }
        if (MsAge(c.idleMs, now) >= CLIPREF_GRACE_MS)
        {
            ClipGive(k);
            continue;
        }
        k++;
    }
    for (int k = 0; k < g_asetN;)
    { // a set of which nothing is held or asked for
        SetRef& s = g_aset[k];
        bool used = false;
        for (int j = 0; j < g_crefN && !used; j++) used = g_cref[j].set == s.h;
        if (used)
            s.idleMs = 0;
        else if (!s.idleMs)
            s.idleMs = now | 1;
        else if (MsAge(s.idleMs, now) >= SETREF_GRACE_MS)
        {
            AnimSetGive(k);
            continue;
        }
        k++;
    }
}
static void AnimDbPool(int* used, int* size) // how full the pool of the sets' files is, for the log
{
    uintptr_t p = 0;
    if (SafeRead(g_base + RVA_ANIM_DB_POOL, &p) && p >= 0x10000)
    {
        SafeCopy(p + 4, size, 4);
        SafeCopy(p + 0x74, used, 4);
    }
}
// ---- the end of a level: everything goes back before the game empties its tables ----
static void AnimGiveAll(int* clips, int* sets)
{
    *clips = *sets = 0;
    AnimHold a;
    if (!a.on) return;
    while (g_crefN)
    {
        ClipGive(g_crefN - 1);
        ++*clips;
    }
    while (g_asetN)
    {
        AnimSetGive(g_asetN - 1);
        ++*sets;
    }
}
typedef void(__cdecl* tAnimEmpty)();
static tAnimEmpty oAnimEmpty = nullptr;
static void __cdecl hAnimEmpty()
{
    int c, s;
    AnimGiveAll(&c, &s);
    if (c || s)
        printf("[anim] the level ends: %d clip%s and %d animation set%s of ours given back\n", c, c == 1 ? "" : "s", s,
            s == 1 ? "" : "s");
    oAnimEmpty();
}
static bool InstallAnimHook(GameBase base)
{
    // push <the lock>; call [EnterCriticalSection]; mov ecx,[..]; call ..; mov ecx,[..]
    const uintptr_t a = base + RVA_ANIM_EMPTY;
    unsigned char b[0x18] = {};
    uint32_t lock = 0;
    if (AnimFnOk() != 1 || !SafeCopy(a, b, sizeof(b))) return false;
    memcpy(&lock, b + 1, 4);
    if (b[0] != 0x68 || lock != (uint32_t)(base + RVA_ANIM_LOCK) || b[5] != 0xFF || b[6] != 0x15 || b[11] != 0x8B ||
        b[12] != 0x0D || b[17] != 0xE8 || b[22] != 0x8B || b[23] != 0x0D)
        return false;
    g_anHooked = MH_CreateHook(reinterpret_cast<LPVOID>(a), reinterpret_cast<LPVOID>(&hAnimEmpty),
                     reinterpret_cast<LPVOID*>(&oAnimEmpty)) == MH_OK &&
                 MH_EnableHook(reinterpret_cast<LPVOID>(a)) == MH_OK;
    return g_anHooked;
}
