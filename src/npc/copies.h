#pragma once
// The client's copies of the host's NPCs and Alien.
//
// Only on the host do the NPCs and the Alien decide what they do. The client's character with the same level handle is
// a copy: its own brain doesn't tick (hBtTick), the client's script can't command it (hPinDispatch), and a controller
// of ours replays on it what the host's character does (RelayCtrl; its apply is Rc4). The host's changes of action come
// as records (chars.h). The body stream (body.h) gives the place, the facing and the inputs of the walk at the
// playback's moment, and each action starts when the playback reaches the moment it began on the host.
//
// A character becomes a copy when a record of the host's names it. It is let go when it leaves the NPC list, when the
// host hasn't named it for 10 s, or when the partner leaves the level. The main loop keeps the table of copies and the
// engine's threads read it; the controllers are attached and detached on the engine thread, in EngineTick, after the
// frame's ticks.
//
// Also here: the replay of strikes and grabs, the despawning of NPCs on both machines, and the hold on the client's
// NPCs until the host has named them.
#include "npc/chars.h"
#include "core/entity.h"
#include "partner/anim.h"

static volatile int g_charsMode = 2; // coop.ini relay_chars: 0 off, 1 the controller alone (pass-through), 2 the replay
static volatile bool g_copiesOn = false; // set by the main loop: this is the client, and the host is in the same level

// ---- the copy table ----
// The main loop makes and lets go of the entries, the engine's threads read them. The last entry is the partner's body
// (partner.h): it has the same controller, hooks, idle gate and correction of its place as the copy of an NPC, but it
// is driven from the partner's own stream instead of the host's records. The other entries are for the host's NPCs.
#define COPY_MAX 64
#define COPY_NPCS (COPY_MAX - 1)
#define COPY_PARTNER (COPY_MAX - 1)
struct Copy
{
    volatile uintptr_t chr;
    uint64_t id64;
    volatile long gen;
    volatile DWORD lastRecMs;
    volatile bool brainOff;
    int cls;
    char name[17];
    // despawned by this machine's script (held back); despawned by the host
    volatile bool despawnHeld, hostGone;
    volatile bool stayed;
}; // stayed: this machine's script has despawned it and asked for it again since (roster.h)
static Copy g_copy[COPY_MAX];
static volatile bool g_copyAny = false;
static volatile long g_copyMade = 0, g_copyGone = 0, g_copyFull = 0, g_brainSkips = 0, g_brainOffs = 0,
                     g_brainFaults = 0, g_cmdHeld = 0;
static volatile unsigned g_cmdHeldType = 0;

// ---- the host's latest state of each copy ----
// The main loop writes it from the records, the apply reads it (a seqlock).
struct HostSec
{
    uint8_t type, seq, len, extLen, have, pad[3];
    uint16_t type16;
    uint8_t data[CR_DATA];
};
struct HostAct
{ // a change of the host's primary action, with its later continuous updates
    long n; // its number, counted up with every change: the apply runs each change once
    uint8_t type, seq, aflags, lenP, lenS, extLen, cls, pad;
    uint32_t actVt, hostMs; // its class (the RVA of the vtable); when it began, on the host's clock
    uint32_t extMs; // when the extra fields E were read there (AT 18: the time of its clip is of that moment)
    DWORD recvMs; // when it arrived here
    uint8_t P[128], S[128], E[48];
};
struct HostState
{
    volatile long ver; // odd: being written (must stay the first field)
    uint8_t have, haveInfreq, pad[2];
    long changes; // how many changes have come
    // the latest change; the one before it, played until the latest one's moment has come
    HostAct cur, prev;
    uint32_t hostMs;
    float pos[3], yaw; // the place in the newest record of any kind
    HostSec sec[6];
    uint8_t infreq[24];
};
static HostState g_hs[COPY_MAX];
static volatile long g_hsChange = 0, g_hsCont = 0, g_hsContStale = 0, g_hsSec = 0, g_hsInf = 0;
// Takes a continuous update of an action: its P block and, if it has any, the extra fields.
static void HostActCont(HostAct& a, const CharRec& h, const unsigned char* d)
{
    a.lenP = h.lenP;
    memcpy(a.P, d, h.lenP);
    if (h.extLen)
    {
        a.extLen = h.extLen;
        memcpy(a.E, d + h.lenP + h.lenS, h.extLen < sizeof(a.E) ? h.extLen : sizeof(a.E));
        a.extMs = h.timeMs;
    }
}
static volatile long g_hsSame = 0; // changes that named the action known already (from a keyframe)
static void HostStateWrite(int i, const CharRec& h, const unsigned char* d) // main loop
{
    HostState& s = g_hs[i];
    InterlockedIncrement(&s.ver); // odd: being written
    switch (h.kind)
    {
    case CK_CHANGE: {
        // A keyframe repeats the action of every NPC (one copy that lacks its change is enough to ask for it). The same
        // action with the same start data isn't started a second time: otherwise every walk, idle and clip here would
        // begin anew at each keyframe.
        if (s.have && s.cur.n && h.type == s.cur.type && h.seq == s.cur.seq && h.actVt == s.cur.actVt &&
            h.lenS == s.cur.lenS && !memcmp(s.cur.S, d + h.lenP, h.lenS))
        {
            HostActCont(s.cur, h, d);
            InterlockedIncrement(&g_hsSame);
            break;
        }
        s.prev = s.cur;
        HostAct& a = s.cur;
        a.n = ++s.changes;
        a.type = h.type;
        a.seq = h.seq;
        a.aflags = h.aflags;
        a.cls = h.cls;
        a.actVt = h.actVt;
        a.lenP = h.lenP;
        a.lenS = h.lenS;
        a.extLen = h.extLen;
        memcpy(a.P, d, h.lenP);
        memcpy(a.S, d + h.lenP, h.lenS);
        memcpy(a.E, d + h.lenP + h.lenS, h.extLen < sizeof(a.E) ? h.extLen : sizeof(a.E));
        a.hostMs = h.timeMs;
        a.extMs = h.timeMs;
        a.recvMs = GetTickCount();
        s.have = 1;
        InterlockedIncrement(&g_hsChange);
        break;
    }
    case CK_CONT: // only for an action whose change is known: an unreliable update may overtake the change
        if (s.cur.n && h.type == s.cur.type && h.seq == s.cur.seq)
            HostActCont(s.cur, h, d);
        else if (s.prev.n && h.type == s.prev.type && h.seq == s.prev.seq)
            HostActCont(s.prev, h, d);
        else
        {
            InterlockedIncrement(&g_hsContStale);
            break;
        }
        InterlockedIncrement(&g_hsCont);
        break;
    case CK_SEC_CHANGE:
    case CK_SEC_CONT:
        if (h.cat < 6)
        {
            HostSec& c = s.sec[h.cat];
            c.type = h.type;
            c.type16 = h.type16;
            c.seq = h.seq;
            c.len = h.lenP;
            c.extLen = h.extLen;
            memcpy(c.data, d, h.len);
            c.have = 1;
        }
        InterlockedIncrement(&g_hsSec);
        break;
    case CK_INFREQ:
        memcpy(s.infreq, d, h.len < sizeof(s.infreq) ? h.len : sizeof(s.infreq));
        s.haveInfreq = 1;
        InterlockedIncrement(&g_hsInf);
        break;
    }
    if (h.kind && (!s.hostMs || (int32_t)(h.timeMs - s.hostMs) >= 0))
    {
        s.hostMs = h.timeMs;
        memcpy(s.pos, h.pos, 12);
        s.yaw = h.yaw;
    } // reliable and unreliable records can overtake each other
    MemoryBarrier();
    InterlockedIncrement(&s.ver); // even: complete
}
static bool HostStateRead(int i, HostState* out) // any thread; a consistent snapshot, or false: it is being written
{
    const HostState& s = g_hs[i];
    for (int tries = 0; tries < 4; tries++)
    {
        const long v0 = s.ver;
        if (v0 & 1) continue;
        MemoryBarrier();
        memcpy(out, (const void*)&s, sizeof(HostState));
        MemoryBarrier();
        if (s.ver == v0) return true;
    }
    return false;
}
static int CopyIndex(uintptr_t chr) // any thread; -1: not a copy
{
    if (!chr || !g_copyAny) return -1;
    for (int i = 0; i < COPY_MAX; i++)
        if (g_copy[i].chr == chr) return i;
    return -1;
}
static int CopyByHandle(uint64_t id64)
{
    for (int i = 0; i < COPY_MAX; i++)
        if (g_copy[i].chr && g_copy[i].id64 == id64) return i;
    return -1;
}
static int CopyMake(uintptr_t chr, uint64_t id64) // main loop: a record of the host's has named this character
{
    int k = CopyByHandle(id64);
    if (k >= 0) return k;
    for (int i = 0; i < COPY_NPCS; i++)
    {
        Copy& c = g_copy[i];
        if (c.chr) continue;
        c.id64 = id64;
        c.lastRecMs = GetTickCount();
        c.brainOff = false;
        c.cls = ChrClass(chr);
        c.despawnHeld = false;
        c.hostGone = false;
        c.stayed = false;
        memset(c.name, 0, sizeof(c.name));
        SafeCopy(chr + OFF_CHR_NAME, c.name, 16);
        for (int j = 0; j < 16; j++)
            if (c.name[j] && (c.name[j] < 32 || c.name[j] > 126))
            {
                c.name[j] = 0;
                break;
            }
        InterlockedIncrement(&c.gen);
        {
            HostState& s = g_hs[i];
            InterlockedIncrement(&s.ver);
            memset(reinterpret_cast<char*>(&s) + sizeof(long), 0, sizeof(HostState) - sizeof(long));
            MemoryBarrier();
            InterlockedIncrement(&s.ver);
        }
        MemoryBarrier();
        c.chr = chr;
        g_copyAny = true;
        InterlockedIncrement(&g_copyMade);
        printf("[copy] %s (%016llX, class %d) is now the host's: its brain stops here, the host's actions drive it\n",
            c.name[0] ? c.name : "?", (unsigned long long)id64, c.cls);
        return i;
    }
    InterlockedIncrement(&g_copyFull);
    return -1;
}
static void DespawnQueue(uintptr_t chr, bool held, uint64_t id64 = 0); // under "despawning", below
static void CopyRelease(int i, const char* why) // main loop; the engine thread detaches its controller at the next tick
{
    Copy& c = g_copy[i];
    if (!c.chr) return;
    printf("[copy] %s let go (%s)\n", c.name[0] ? c.name : "?", why);
    if (c.despawnHeld && !c.hostGone) DespawnQueue(c.chr, true, c.id64); // this machine's held despawn goes ahead
    c.chr = 0;
    InterlockedIncrement(&g_copyGone);
    bool any = false;
    for (int k = 0; k < COPY_MAX; k++)
        if (g_copy[k].chr)
        {
            any = true;
            break;
        }
    g_copyAny = any;
}
// ---- the copies' event log ----
// For what the counters can't tell. Any thread adds an event (a bounded lock-free ring, as in chars.h); the main loop
// prints them, at most 12 lines in 5 s.
//
// About a copy: SNAP (set to the host's place at once), ENGINE_IDLE (the engine put it into an idle), LOST (something
// here replaced the host's action), DESPAWN_HELD and DESPAWNED (by this machine's script and held back; by the host),
// BEHIND (more than 1 m from the host's place), HANDS (its hands can't follow the host's), TELEPORT (a teleport of the
// host's), SCENE (this machine's own scene on it), VENT (into or out of the vents), GHOST (blocked here, so it is led
// to the host's place), AGAIN (a lost action of the host's is started again), CLIPSEEK and LAID (its scripted animation
// is moved to the host's moment; laid at the host's place).
//
// About the partner's body: UNREACHABLE (the partner's place is off its navmesh), HITCH (a jolt in its movement), STUCK
// (its movement is blocked), PCLIP and PCLIPMOVE (a scripted animation of the partner's on it; how far that moved it),
// PROP (an item in its hands, props.h).
enum : uint8_t
{
    CE_SNAP = 1,
    CE_ENGINE_IDLE,
    CE_LOST,
    CE_DESPAWN_HELD,
    CE_DESPAWNED,
    CE_BEHIND,
    CE_UNREACHABLE,
    CE_HITCH,
    CE_STUCK,
    CE_PCLIP,
    CE_PCLIPMOVE,
    CE_HANDS,
    CE_TELEPORT,
    CE_SCENE,
    CE_SCENE_END,
    CE_VENT,
    CE_GHOST,
    CE_AGAIN,
    CE_CLIPSEEK,
    CE_PROP,
    CE_LAID
};
// GRAB, GRAB_END: a grab of this machine's player starts (or can't), and ends. REACT: one half of a grab was started by
// the engine's own reaction.
enum : uint8_t
{
    CE_GRAB = 40,
    CE_GRAB_END,
    CE_REACT
};
struct CopyEvent
{
    volatile long seq;
    uint8_t kind, idx, a;
    uint16_t b;
    float f0, f1, f2;
    uint32_t ms;
};
#define CEV_N 128
static CopyEvent g_cev[CEV_N];
static volatile long g_cevHead = 0;
static long g_cevTail = 0;
static volatile long g_cevDropped = 0;
static volatile bool g_cevReady = false;
static void CevInit()
{
    if (g_cevReady) return;
    for (int k = 0; k < CEV_N; k++) g_cev[k].seq = k;
    MemoryBarrier();
    g_cevReady = true;
}
static void CevPut(uint8_t kind, int idx, uint8_t a, uint16_t b, float f0, float f1, float f2 = 0.0f)
{
    if (!g_cevReady) return;
    long pos = g_cevHead;
    for (int tries = 0; tries < 16; tries++)
    {
        CopyEvent& e = g_cev[pos & (CEV_N - 1)];
        const long dif = e.seq - pos;
        if (dif == 0)
        {
            if (InterlockedCompareExchange(&g_cevHead, pos + 1, pos) == pos)
            {
                e.kind = kind;
                e.idx = (uint8_t)idx;
                e.a = a;
                e.b = b;
                e.f0 = f0;
                e.f1 = f1;
                e.f2 = f2;
                e.ms = GetTickCount();
                MemoryBarrier();
                e.seq = pos + 1;
                return;
            }
            pos = g_cevHead;
        }
        else if (dif < 0)
        {
            InterlockedIncrement(&g_cevDropped);
            return;
        } // the ring is full
        else
            pos = g_cevHead;
    }
    InterlockedIncrement(&g_cevDropped);
}
static bool CevTake(CopyEvent* out) // main loop only
{
    CopyEvent& e = g_cev[g_cevTail & (CEV_N - 1)];
    if (e.seq - (g_cevTail + 1) != 0) return false;
    MemoryBarrier();
    out->kind = e.kind;
    out->idx = e.idx;
    out->a = e.a;
    out->b = e.b;
    out->f0 = e.f0;
    out->f1 = e.f1;
    out->f2 = e.f2;
    out->ms = e.ms;
    MemoryBarrier();
    e.seq = g_cevTail + CEV_N;
    g_cevTail++;
    return true;
}

static volatile long g_kfAsk = 0; // the main loop asks the host for a keyframe when this rises
static volatile long g_goneNoCopy = 0;
// The characters that were despawned lately, by a record of the host's or by the roster (roster.h). For some frames
// such a character is still in the level's list. Its Character node keeps saying that it is there (the apply of a
// despawn doesn't tell the node), and what its last command set off may still arrive here (follow.h).
struct GoneId
{
    volatile uint64_t id64;
    volatile DWORD ms;
};
static GoneId g_goneLog[32];
static int g_goneAt = 0; // the main loop writes; the script's and the engine's threads read
static void GoneNote(uint64_t id64)
{
    if (!id64) return;
    GoneId& e = g_goneLog[g_goneAt++ & 31];
    e.ms = 0;
    MemoryBarrier();
    e.id64 = id64;
    MemoryBarrier();
    e.ms = GetTickCount() | 1;
}
static bool GoneSince(uint64_t id64, DWORD at, long before) // despawned after `at`, or at most `before` ms before it
{
    for (const GoneId& e : g_goneLog)
    {
        const DWORD ms = e.ms;
        if (ms && e.id64 == id64 && (long)(at - ms) <= before) return true;
    }
    return false;
}
static void RosterWanted(uint64_t id64); // roster.h
static void CopiesOnRecord(const CharRec& h, const unsigned char* d) // main loop: a record of the host's, for its copy
{
    if (!g_copiesOn || g_isHost || !g_charsMode) return;
    int i = CopyByHandle(h.id64);
    if (h.kind == CK_GONE) GoneNote(h.id64);
    if (i < 0)
    {
        if (h.kind == CK_GONE)
        { // the host despawned one that isn't a copy here yet: it goes too, otherwise it would stand here for good
            if (const uintptr_t chr = FindCharByHandle(h.id64))
                if (chr != g_localChr && chr != g_copy[COPY_PARTNER].chr && ChrClass(chr) > 0)
                {
                    InterlockedIncrement(&g_goneNoCopy);
                    DespawnQueue(chr, false, h.id64);
                }
            return;
        }
        if (h.kind != CK_CHANGE && h.kind != CK_CONT) return; // a copy is made from a record of its primary action
        const uintptr_t chr = FindCharByHandle(h.id64);
        if (!chr)
        {
            InterlockedIncrement(&g_crNoChar);
            return;
        }
        if ((i = CopyMake(chr, h.id64)) < 0) return;
        if (h.kind == CK_CONT) InterlockedIncrement(&g_kfAsk); // its change is missing: ask for the full state
    }
    if (h.kind == CK_GONE)
    { // the host despawned it, so this machine does too: with its own held despawn, or with a new one
        Copy& c = g_copy[i];
        c.hostGone = true;
        if (c.stayed) RosterWanted(h.id64); // wanted here again: the host's next one is spawned here at once
        CevPut(CE_DESPAWNED, i, c.despawnHeld ? 1 : 0, 0, 0.0f, 0.0f);
        DespawnQueue(c.chr, c.despawnHeld, c.id64);
        CopyRelease(i, "the host despawned it");
        return;
    }
    g_copy[i].lastRecMs = GetTickCount();
    HostStateWrite(i, h, d);
}
static void CopiesPoll(bool partnerHere) // main loop, every pass: lets go of copies that have left or aren't named
{
    if (!g_copyAny) return;
    static uintptr_t live[256];
    int liveN = 0;
    uintptr_t m = 0, cm = 0, arr = 0;
    uint32_t n = 0;
    if (SafeRead(g_base + RVA_MAIN, &m) && m && SafeRead(m + OFF_MAIN_CHRMGR, &cm) && cm &&
        SafeRead(cm + OFF_CHRMGR_NPCS, &arr) && arr && SafeCopy(cm + OFF_CHRMGR_NPCCOUNT, &n, 4))
    {
        if (n > 256) n = 256;
        for (uint32_t k = 0; k < n; k++)
        {
            uintptr_t c = 0;
            if (SafeRead(arr + k * 4, &c) && c) live[liveN++] = c;
        }
    }
    const DWORD now = GetTickCount();
    for (int i = 0; i < COPY_NPCS; i++)
    { // the partner's body has its own lifecycle (partner.h)
        const uintptr_t c = g_copy[i].chr;
        if (!c) continue;
        bool alive = false;
        for (int k = 0; k < liveN; k++)
            if (live[k] == c)
            {
                alive = true;
                break;
            }
        uint64_t idNow = 0;
        if (alive && !(SafeCopy(c + OFF_CHR_LEVELHANDLE, &idNow, 8) && idNow == g_copy[i].id64))
            alive = false; // another NPC is at this address now (after a reload)
        if (!alive)
            CopyRelease(i, "it left the level here");
        else if (!partnerHere || !g_charsMode)
            CopyRelease(i, "the partner left the level");
        else if (now - g_copy[i].lastRecMs > 10000)
            CopyRelease(i, "the host hasn't named it for 10 s");
    }
}

// ---- the body stream's playback for each copy ----
// The host's character at the moment the playback shows, and that moment on the host's timeline. body.h fills this
// every frame on the engine thread; the apply, the agent's step and CopiesTick read it.
enum : uint8_t
{
    BF_NAV = 1,
    BF_CYCLE = 2,
    BF_BACKSTAGE = 4,
    BF_DEAD = 8,
    BF_CROUCH = 16,
    BF_HUNT = 16,
    BF_DEEP = 32,
    BF_HANDS = 64,
    BF_SNAP = 128
};
// BF_CROUCH and BF_HUNT share a value: in the partner's samples it is their crouch, in an NPC's it marks an Alien whose
// brain is after someone (menace.h). BF_DEEP isn't used. BF_HANDS: the sample has the hands, the stance and the head
// (hands.h). BF_SNAP is the client's own mark: the host teleported the character just before this sample (its teleport
// count has changed).
//
// The size of the walk cycle's P fields: its block is at act+0x40, the fields are at +0x44..+0x5F (in the logic's
// record: +0x10..+0x2B).
#define BODY_CYCP 28
// A sample of a character, with its time on the stream's timeline. nav: the locomotion record; blend, P: the walk
// cycle's; spd: the ground speed; vel, yawRate: the ground velocity (x, z) and the turn rate; vy: the vertical speed
// (on a ladder it tells climbing from holding still). seq: the number of the action; clip: the partner's scripted
// animation; word, st: the partner's HW_* and SW_* bits. hand to w3b, ctx and aim: an NPC's hands, stance and head
// (BF_HANDS, hands.h), carried over from the last sample that had them. tps: the host's count of its teleports.
struct BodySnap
{
    double t;
    float pos[3], yaw, nav[4], blend[4], spd, vel[2], yawRate, vy;
    uint8_t P[BODY_CYCP];
    uint8_t type, flags, seq, word;
    uint32_t clip;
    uint8_t hand, w3, hfl, w0, w2, w3b, tps;
    uint16_t st;
    uint32_t ctx[3];
    float aim[3];
};
struct BodyNow
{
    volatile long ver;
    bool valid;
    long gen;
    BodySnap s;
};
static BodyNow g_bnow[COPY_MAX];
static volatile long g_bclkVer = 0;
static volatile bool g_bclkHave = false;
static volatile uint32_t g_bclkLastMs = 0;
static volatile double g_bclkSenderT = 0.0, g_bPlayT = 0.0, g_bPlayAt = 0.0;
static bool BodyNowRead(int i, BodyNow* out) // any thread; false: no sample for it now, or it is being written
{
    const BodyNow& s = g_bnow[i];
    for (int tries = 0; tries < 4; tries++)
    {
        const long v0 = s.ver;
        if (v0 & 1) continue;
        MemoryBarrier();
        memcpy(out, (const void*)&s, sizeof(BodyNow));
        MemoryBarrier();
        if (s.ver == v0) return out->valid;
    }
    return false;
}
// What the game asks only of a player, which the partner's body isn't here. Each bit is as the partner's own game has
// it (partner.h, SelfWord). A script keeps them from grabs (HW_NOGRAB: the logic flag 0x1E, PREVENT_GRAPPLES; also
// while a scripted animation runs) or from every attack (HW_NOHIT: 0x1F, PREVENT_ALL_ATTACKS). They are in a locker or
// a vent (HW_HIDDEN), or crouched deep (HW_DEEP). They hold a loaded weapon that the Alien respects, the flamethrower
// (HW_FLAME), and aim it (HW_AIM).
enum : uint8_t
{
    HW_NOGRAB = 1,
    HW_NOHIT = 2,
    HW_HIDDEN = 4,
    HW_DEEP = 32,
    HW_FLAME = 64,
    HW_AIM = 128,
    HW_ALL = 0xE7
}; // HW_ALL: the bits that BF_DEAD and BF_CROUCH leave free in the sample's flags
static_assert(!(HW_ALL & (BF_DEAD | BF_CROUCH)), "her word and her flags share a byte on the wire");
// When the Alien's kill of the partner in a hiding place began here (hides.h); 0: none. Until they are dead here too,
// nothing else goes for them: the news of their death comes only after the end of the clip, and without this they would
// be attacked a second time.
static volatile DWORD g_herTakenMs = 0;
static inline bool HerTaken()
{
    const DWORD t = g_herTakenMs;
    return t && MsAge(t, GetTickCount()) < 13000;
} // the longest clip takes 10.4 s
static int HerWord(float* yaw = nullptr) // any thread; the HW_* bits now (and their facing), or -1: not known
{
    static __declspec(thread) BodyNow bn;
    if (!g_copy[COPY_PARTNER].chr || !BodyNowRead(COPY_PARTNER, &bn) || bn.gen != g_copy[COPY_PARTNER].gen) return -1;
    if (yaw) *yaw = bn.s.yaw;
    return HerTaken() ? bn.s.word | HW_NOHIT | HW_NOGRAB : bn.s.word;
}
// Where the partner is, as the engine's questions about a player find it on their own machine: in a vent (chr+0x2B4),
// at the entrance of a vent (+0x2B3), under something low (+0x2B0), on a ladder (mark 38). What their hiding place has
// told their game: hiding (mark 13), to be attacked in there (14), held out (21). What a script has said of them:
// nobody attacks them (31), nobody grabs them (30).
enum : uint16_t
{
    SW_VENT = 1,
    SW_ATVENT = 2,
    SW_DEEP = 4,
    SW_LADDER = 8,
    SW_HIDING = 16,
    SW_BUST = 32,
    SW_WON = 64,
    SW_NOHIT = 128,
    SW_NOGRAB = 256
};
#define OFF_CHR_MARKS 0x423C // a character's marks, one byte each (VA 0x785B00 reads one, 0x785B10 sets it)
static int HerState() // any thread; the SW_* bits now, or -1: not known
{
    static __declspec(thread) BodyNow bn;
    if (!g_copy[COPY_PARTNER].chr || !BodyNowRead(COPY_PARTNER, &bn) || bn.gen != g_copy[COPY_PARTNER].gen) return -1;
    return bn.s.st;
}
// A moment of the host's clock (ms) on the playback's timeline, and the moment that the playback shows now (both in
// seconds). False: there is no stream.
static bool BodyMoment(uint32_t hostMs, double* due, double* now)
{
    for (int tries = 0; tries < 4; tries++)
    {
        const long v0 = g_bclkVer;
        if (v0 & 1) continue;
        MemoryBarrier();
        const bool have = g_bclkHave;
        const uint32_t lm = g_bclkLastMs;
        const double st = g_bclkSenderT, pt = g_bPlayT, at = g_bPlayAt;
        MemoryBarrier();
        if (g_bclkVer != v0) continue;
        if (!have || at <= 0.0) return false;
        *due = st + (int32_t)(hostMs - lm) / 1000.0;
        *now = pt + (NowSec() - at);
        return true;
    }
    return false;
}

// ---- the controller ----
// An action has two data blocks: S, its start data (act+0x0C), and P, its continuous input (act+0x10). Its class fills
// P in its pull (vtable slot [3]) and acts on it in its apply (slot [8]).
//
// Each Character has a stack of two controllers: chr+0x1158 the NetChar, +0x115C ours, the count at +0x1164 (the
// engine's push doesn't check it). The engine asks the top one each frame. Slot [4], the display tick, takes the place
// of NetChar::Tick: Rc4 replays the host's character there. Slot [15] answers IsAuthority = 0 for this copy alone, so
// that the replayed actions post nothing on the bus. Slot [11] hands out a listener that hears of every new primary
// action. NetChars are freed only in the pool's release (VA 0x7DE700), and a hook there takes ours off first.
#define RVA_CTRL_REMOVE 0x37A120 // VA 0x77A120 __thiscall(Character*, ctrl*) ret 4
#define RVA_NC_MAINUPD 0x3DE530 // VA 0x7DE530 NetChar vt[5] __thiscall() ret
#define RVA_NC_POOLREL 0x3DE700 // VA 0x7DE700 the NetChar pool's release __thiscall(pool, nc) ret 4
#define RVA_SEC_DISPATCH 0x272940 // VA 0x672940 __thiscall(chr+0x370) ret: the dispatcher of the secondary actions
#define RVA_PULL_NOP 0x669C90 // VA 0xA69C90: the base class's pull (a plain ret)
#define RVA_LISTENER_GET 0x38AAA0 // VA 0x78AAA0 __thiscall(chr): the top controller's listener (slot [11])
#define RVA_VT_HUMAN_IDLE 0xDBB428 // VA 0x11BB428: AT 1 for humans; it has a pull (ActNPCIdle, VA 0x12AD858, has none)
#define RVA_VT_LOCO_CYCLE 0xEABF80 // VA 0x12ABF80: AT 56, the walk cycle
#define OFF_CTRL_SLOT0 0x1158 // NetChar
#define OFF_CTRL_SLOT1 0x115C // our controller
#define OFF_CTRL_COUNT 0x1164 // capacity 2
typedef void(__fastcall* tThisV)(void* self, void* edx);
typedef void(__fastcall* tThisU)(void* self, void* edx, uint32_t a);
typedef void(__fastcall* tCtrlRemove)(void* chr, void* edx, void* ctrl);
typedef void(__fastcall* tPoolRel)(void* pool, void* edx, void* nc);
typedef uintptr_t(__fastcall* tGetter)(void* self, void* edx);
static __declspec(thread) int t_rcSelf = 0; // set around our own changes of an action (the listener counts them apart)
struct RelayCtrl;
struct RcListener
{
    void* const* vt;
    RelayCtrl* owner;
};
struct RelayCtrl
{
    void* const* vt; // +0x00 our 16 slots
    uintptr_t pool; // +0x04 as in NetChar
    uintptr_t chr; // +0x08 as in NetChar: the base class keeps its Character there
    uintptr_t zero[11]; // +0x0C..+0x37 NetChar's message senders, kept 0: a send through top+0x28 then does nothing
    // ---- ours ----
    uintptr_t nc; // the NetChar beneath (checked again at each use)
    volatile long state; // 0 free, 1 attached, 2 orphaned (that stack isn't touched again)
    long idx, gen; // its entry in the copy table, and the occupant it was attached for
    RcListener lsn;
    long chgDone; // the last of the host's changes that ran here (or was dropped)
    uint8_t mySeq, startedType, startedOk, pad;
    uint32_t startedVt; // the class that our start made (the RVA of its vtable)
    volatile long clipReadyFor; // EngineTick: the change whose clip is loaded or needs none; negative: dropped as late
    volatile long nTick, nMain, nAuth, nMove, nSnapL, nOwnBecome, nLocalBecome, nFault, nWait, nDead, nHold, nCycLive,
        nFaced, nLost;
    long lostFor; // the change whose loss on this copy was logged
    volatile float hp;
    // Only for the partner's body (partner.h): walking now (with hysteresis); the crouch asked for; the action has to
    // be started again (after a change of the crouch, so that its tree picks its clips for the new stance); when the
    // last start was.
    uint8_t pMoving, pCrouch, pPad[2];
    volatile long pRestart;
    DWORD pSwitchMs;
    // The partner's scripted animation on their body, by key (the partner's seq and clip): the one started, the one the
    // playback shows and since when, the one whose clip is loaded (set by the engine thread), and the one whose start
    // was refused.
    volatile long pClipKey, pSeenKey, pReadyKey, pFailKey;
    DWORD pSeenMs;
    uint8_t pClipTries, pClipFlags, pHold, pPad2; // failed starts; the clip's kHerClips flags; still on a ladder
    volatile long pDoneKey; // the request whose clip has played out (it isn't started again)
    DWORD pHoldMs; // since when the partner has held still on the ladder
    // A scene of this machine's own plays on the copy (a scripted animation that the mod didn't start); since when; in
    // how many frames a change of the host's waited for its end
    uint8_t sceneOn, scPad[3];
    DWORD sceneMs;
    volatile long nScene;
    // cover.h: the host's cover action that the copy was started into (0: none); since when its side has differed from
    // the host's
    uint8_t covType, covPad[3];
    DWORD covSideMs;
    // This copy's grab of this machine's own player, by its type: 78 the Alien's (the host's later changes wait until
    // it ends), 66 an android's (they don't wait), 0 none. Whether the host knows, or has decided, how it ends.
    uint8_t grabLocal, grabTold, grPad[2];
    // The half of a pair that the engine's own reaction started here (CopyReaction): its type and number; since when
    // (0: the host's record has taken it over)
    uint8_t reOn, reType, reSeq, rePad;
    DWORD reMs;
    // grabMs: since when the grab lasts. ck*: the clock of its scripted clip (ClipClock): the speed it was started at,
    // when the clock was last read, when it last moved the clip. lost*: an action of the host's that something here
    // replaced and that is started again: which change, how often, since when it has been lost.
    DWORD grabMs, grabWait; // grabWait: since when the grab waits for the host's choice of its hold
    float ckSpeed;
    DWORD ckMs, ckLate;
    long lostTry;
    int lostN;
    DWORD lostMs;
    DWORD ventMs; // since when it has been hidden in the vents here while the host's one is out
    float laidAt[3];
    DWORD laidMs;
    // laid* (ClipPlace): where this machine has the marker of its clip, when that last moved, for which change; the
    // change that was logged
    long laidFor, laidTold;
};
static RelayCtrl g_rc[COPY_MAX]; // static, so that a late caller never finds freed memory
// hands.h: the copy's hands, stance and raised weapon as the host's (returns the aim point to give its aim, or null);
// the dispatcher of its secondary actions, with the host's choices
static const float* HandsApply(RelayCtrl* c, uintptr_t chr, const BodySnap* s);
static void HandsDispatch(RelayCtrl* c, uintptr_t chr, const BodySnap* s);
static volatile long g_rcAttached = 0, g_rcDetached = 0, g_rcOrphaned = 0, g_rcRefused = 0, g_rcPoolDetach = 0;
static volatile long g_rcStarts[256], g_rcUnsupported[256], g_rcLate = 0, g_rcRefusedType = 0, g_rcFaults = 0;
static volatile long g_rcAgain = 0, g_ckSeeks = 0, g_ckFrames = 0, g_ckNoClock = 0, g_grabTimeout = 0;
// This machine's own scenes on copies: the host's changes dropped for them, the frames in which no snap moved the copy,
// the number of scenes
static volatile long g_rcSceneLet = 0, g_rcSceneFrames = 0, g_rcScenes = 0;
static uintptr_t RcBelow(const RelayCtrl* c) // the live NetChar beneath ours, or 0
{
    const uintptr_t chr = c->chr;
    if (*reinterpret_cast<const uint32_t*>(chr + OFF_CTRL_COUNT) != 2) return 0;
    if (*reinterpret_cast<const uintptr_t*>(chr + OFF_CTRL_SLOT1) != reinterpret_cast<uintptr_t>(c)) return 0;
    const uintptr_t nc = *reinterpret_cast<const uintptr_t*>(chr + OFF_CTRL_SLOT0);
    if (nc != c->nc || *reinterpret_cast<const uintptr_t*>(nc) != g_base + RVA_VT_NETCHAR ||
        *reinterpret_cast<const uintptr_t*>(nc + 8) != chr)
        return 0;
    return nc;
}
static void RcDetach(RelayCtrl* c) // called from EngineTick and from the hook on the pool's release
{
    if (InterlockedExchange(&c->state, 0) != 1) return; // free or orphaned: that stack must not be touched
    __try
    {
        const uintptr_t chr = c->chr;
        if (*reinterpret_cast<uint32_t*>(chr + OFF_CTRL_COUNT) == 2 &&
            *reinterpret_cast<uintptr_t*>(chr + OFF_CTRL_SLOT1) == reinterpret_cast<uintptr_t>(c))
            *reinterpret_cast<uint32_t*>(chr + OFF_CTRL_COUNT) = 1; // as VA 0x77A120 does for the top entry
        else if (*reinterpret_cast<uint32_t*>(chr + OFF_CTRL_COUNT) == 2)
            reinterpret_cast<tCtrlRemove>(g_base + RVA_CTRL_REMOVE)(reinterpret_cast<void*>(chr), nullptr, c);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    InterlockedIncrement(&g_rcDetached);
}
// The slots. __thiscall is written as __fastcall(this, edx, ...): the callee pops the stack arguments, so each `ret N`
// matches the engine's.
static void* __fastcall Rc0(RelayCtrl* c, void*, uint32_t)
{
    RcDetach(c);
    return c;
} // only the pool's release calls this slot, so never ours; it frees nothing
static uint32_t __fastcall Rc1(RelayCtrl* c, void*)
{
    InterlockedIncrement(&c->nDead);
    return 0;
}
static void __fastcall RcNop(RelayCtrl* c, void*)
{
    InterlockedIncrement(&c->nDead);
}
static void __fastcall Rc2(RelayCtrl*, void*) {} // the push calls it on the old top; nobody pushes over ours
static void __fastcall Rc4(RelayCtrl* c, void*); // the apply (below)
static void RcPartner(RelayCtrl* c); // the apply for the partner's body (partner.h)
static void __fastcall Rc5(RelayCtrl* c, void*) // the update on the main thread: NetChar's own one runs
{
    InterlockedIncrement(&c->nMain);
    __try
    {
        if (const uintptr_t nc = RcBelow(c))
            reinterpret_cast<tThisV>(g_base + RVA_NC_MAINUPD)(reinterpret_cast<void*>(nc), nullptr);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&c->nFault);
    }
}
static void __fastcall Rc8(RelayCtrl* c, void*, const float*, float, uint32_t disc)
{
    InterlockedIncrement(&c->nMove);
    if ((disc & 0xFF) && !t_rcSelf) InterlockedIncrement(&c->nSnapL);
} // a move (disc: a discontinuous one); ret 0xC
static void __fastcall Rc9(RelayCtrl*, void*, const uint32_t*, uint32_t, const void*, uint32_t) {} // weapons; ret 0x10
static void __fastcall Rc10(RelayCtrl* c, void*, uint32_t hp)
{
    c->hp = (float)(hp & 0xFFFF);
} // a change of health; ret 4
static void* __fastcall Rc11(RelayCtrl* c, void*)
{
    return &c->lsn;
}
static void __fastcall Rc12(RelayCtrl* c, void*, uint32_t)
{
    InterlockedIncrement(&c->nDead);
} // multiplayer pings of the game's, never called; ret 4
// IsAuthority: 0 for a copy. It is 1 while the copy grabs this machine's own player, because that grab is this
// machine's to run: its damage ticks (request 26) and the Alien's kill (request 25) are posted only by an authority
// (the five places that ask: VA 0x6559C1, 0x6630BC, 0x6634C2, 0x66352C, 0x66BE18).
static bool __fastcall Rc15(RelayCtrl* c, void*)
{
    InterlockedIncrement(&c->nAuth);
    return c->grabLocal != 0 && MeleeOn();
}
static void* const g_rcVt[16] = {(void*)Rc0, (void*)Rc1, (void*)Rc2, (void*)RcNop, (void*)Rc4, (void*)Rc5, (void*)RcNop,
    (void*)RcNop, (void*)Rc8, (void*)Rc9, (void*)Rc10, (void*)Rc11, (void*)Rc12, (void*)Rc12, (void*)Rc12, (void*)Rc15};
// The listener. Only its slots [2] (a move) and [4] (the primary action changed; with the old type) are ever called.
static void __fastcall Ls0(RcListener*, void*) {}
static void __fastcall Ls4(RcListener* l, void*, uint32_t)
{
    InterlockedIncrement(t_rcSelf ? &l->owner->nOwnBecome : &l->owner->nLocalBecome);
} // ret 4
static void* const g_lsVt[8] = {
    (void*)Ls0, (void*)Ls0, (void*)Ls0, (void*)Ls0, (void*)Ls4, (void*)Ls0, (void*)Ls0, (void*)Ls0};

// ---- the starts of the action types ----
// The engine's own function for each type, which turns the character's action object into that type. A row marked "raw"
// is only the part that builds the new class: the steps around it are made here (OwnPrologue before it, the action's
// start, slot [24], after it), so that the host's start block S can be copied in before the action starts. In the
// signatures act is `this`. Every entry is checked by its first bytes (mask: which of them) and by an anchor further
// in; no relocated byte and no operand of a call is compared.
struct StartEntry
{
    uint32_t rva;
    uint8_t pro[8];
    uint8_t mask;
    uint16_t aoff;
    uint8_t anchor[8];
    bool ok;
};
enum
{
    SE_IDLE_HUMAN,
    SE_IDLE_KIND,
    SE_14,
    SE_18,
    SE_55,
    SE_56,
    SE_57,
    SE_59,
    SE_77,
    SE_83,
    SE_RAW11,
    SE_RAW13,
    SE_RAW80,
    SE_LISTENER,
    SE_DISPATCH,
    SE_74,
    SE_78,
    SE_84,
    SE_88,
    SE_89,
    SE_RAW65,
    SE_RAW66,
    SE_70,
    SE_71,
    SE_79,
    SE_RAW68,
    SE_RAW12,
    SE_RAW15,
    SE_RAW52,
    SE_RAW62,
    SE_86,
    SE_87,
    SE_91,
    SE_2,
    SE_CONVO,
    SE_PAIR_PUT,
    SE_PAIR_DEL,
    SE_PAIR_HAS,
    SE_N
};
#define SEH_PRO {0x6A, 0xFF, 0x68, 0, 0, 0, 0, 0x64}
#define STD_PRO {0x56, 0x8B, 0xF1, 0x8A, 0x46, 0x1A, 0x8B, 0x4E}
static StartEntry g_se[SE_N] = {
    // AT 1, the human idle: (act, phase) ret 4
    {0x25FC80, SEH_PRO, 0x87, 0x3C, {0x83, 0xF8, 0x02, 0x74, 0x19, 0x83, 0xF8, 0x07}},
    // AT 1, the idle for this kind of character, also the Alien's (in the vents AT 77): (act)
    {0x25BDD0, SEH_PRO, 0x87, 0xA3, {0xEB, 0x23, 0x83, 0xF8, 0x05, 0x75, 0x09, 0x8B}},
    // AT 14, instant death: (act, impulse) ret 4
    {0x258000, STD_PRO, 0xFF, 0x62, {0xC6, 0x46, 0x1A, 0x0E, 0x80, 0x60, 0x01, 0xFE}},
    // AT 18, a scripted animation: (act, req[22], extra) ret 8
    {0x2579F0, STD_PRO, 0xFF, 0x43, {0x8B, 0xCE, 0xFF, 0xD0, 0x5E, 0xC2, 0x08, 0x00}},
    // AT 55, start walking: (act)
    {0x2577F0, STD_PRO, 0xFF, 0x57, {0xC6, 0x46, 0x1A, 0x37, 0x66, 0x89, 0x46, 0x30}},
    // AT 56, the walk cycle: (act)
    {0x257900, STD_PRO, 0xFF, 0x5E, {0xC6, 0x46, 0x1A, 0x38, 0x80, 0x60, 0x01, 0xFE}},
    // AT 57, turn while standing: (act, u8 kind, flag) ret 8
    {0x257860, STD_PRO, 0xFF, 0x68, {0xC6, 0x46, 0x1A, 0x39, 0x80, 0x66, 0x41, 0xFE}},
    // AT 59, stop walking: (act, unused) ret 4
    {0x2625E0, SEH_PRO, 0x87, 0x4D, {0x8B, 0x44, 0x24, 0x1C, 0x50, 0x8B, 0xCE, 0xC7}},
    // AT 77, the Alien's idle in the vents: (act)
    {0x24A9C0, SEH_PRO, 0x87, 0x4D, {0x0F, 0x57, 0xC0, 0x51, 0x8B, 0xCE, 0xC7, 0x44}},
    // AT 83, suspect response: (act, phase) ret 4
    {0x257D10, STD_PRO, 0xFF, 0x63, {0xC6, 0x46, 0x1A, 0x53, 0x80, 0x60, 0x01, 0xFE}},
    // AT 11 raw, hit by a bullet: (act, src*, a, bone, dir*, b) ret 0x14
    {0x255EE0, {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x6A, 0xFF}, 0xFF, 0x48,
        {0xC6, 0x46, 0x1A, 0x0B, 0x66, 0x89, 0x4E, 0x30}},
    // AT 13 raw, killed by a bullet: (act, kind) ret 4
    {0x25FFE0, {0x83, 0xEC, 0x10, 0x56, 0x8B, 0xF1, 0x8A, 0x46}, 0xFF, 0, {0}},
    // AT 80 raw, a stumble from an impact: (act, src*, a, bone, c) ret 0x10
    {0x2561F0, {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x6A, 0xFF}, 0xFF, 0x4B,
        {0xC6, 0x46, 0x1A, 0x50, 0x66, 0x89, 0x4E, 0x30}},
    // the listener's getter: (chr)
    {0x38AAA0, {0x83, 0xB9, 0x64, 0x11, 0x00, 0x00, 0x00, 0x74}, 0xFF, 0, {0}},
    // the dispatcher of the secondary actions: (chr+0x370)
    {0x272940, SEH_PRO, 0x87, 0x1B, {0x8B, 0xD9, 0x8D, 0x73, 0x48, 0x57, 0x33, 0xED}},
    // AT 74, a suspicious item: (act, u32 level, u32 kind) ret 8
    {0x258740, STD_PRO, 0xFF, 0, {0}},
    // AT 78, the Alien's grab: (act, Character* victim, u16 id, u8 flag) ret 0xC
    {0x25C4E0, SEH_PRO, 0x87, 0, {0}},
    // AT 84, the deep search: (act) plain ret
    {0x24A820, SEH_PRO, 0x87, 0, {0}},
    // AT 88, aware of a threat: (act, Character* target) ret 4
    {0x2584A0, SEH_PRO, 0x87, 0, {0}},
    // AT 89, play a tree and face the target: (act, Character* target, u32 tree, u32 event) ret 0xC
    {0x258580, SEH_PRO, 0x87, 0, {0}},
    // AT 65 raw, a strike: (act, Character* target) ret 4
    {0x25A0E0, SEH_PRO, 0x87, 0x46, {0xC6, 0x46, 0x1A, 0x41, 0x66, 0x89, 0x56, 0x30}},
    // AT 66 raw, a grab: (act, Character* victim, u8 id, u8 attached, u8 counter) ret 0x10
    {0x2596D0, SEH_PRO, 0x87, 0x4B, {0xC6, 0x46, 0x1A, 0x42, 0x66, 0x89, 0x4E, 0x30}},
    // AT 70, a grab's break or kill: (act, Character* other, u8 isVictim, u8 dead, u32) ret 0x10
    {0x25C090, SEH_PRO, 0x87, 0x4D, {0x8B, 0x44, 0x24, 0x28, 0x8B, 0x4C, 0x24, 0x24}},
    // AT 71, a grab's victim: (act, Character* attacker, vec*, float yaw) ret 0xC
    {0x25C1D0, SEH_PRO, 0x87, 0x4D, {0xF3, 0x0F, 0x10, 0x44, 0x24, 0x24, 0x8B, 0x44}},
    // AT 79, the Alien's victim: (act, Character* attacker, vec*, its AT 78) ret 0xC
    {0x25C450, SEH_PRO, 0x87, 0x4D, {0x8B, 0x44, 0x24, 0x24, 0x8B, 0x4C, 0x24, 0x20}},
    // AT 68 raw, hit in melee: (act, Character* attacker, u32, vec*, float) ret 0x10
    {0x25A5D0, {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x6A, 0xFF}, 0xFF, 0x4D,
        {0xC6, 0x46, 0x1A, 0x44, 0x66, 0x89, 0x7E, 0x30}},
    // AT 12 raw, a glancing hit: (act, Character* attacker) ret 4
    {0x256060, {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x6A, 0xFF}, 0xFF, 0x49,
        {0xC6, 0x46, 0x1A, 0x0C, 0x66, 0x89, 0x7E, 0x30}},
    // AT 15 raw, a ragdoll death: (act, vec* from, u32 ammo, u16 bone, vec* dir) ret 0x10
    {0x258C70, {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x6A, 0xFF}, 0xFF, 0x46,
        {0xC6, 0x46, 0x1A, 0x0F, 0x66, 0x89, 0x56, 0x30}},
    // AT 52 raw, killed in melee: (act, Character* attacker) ret 4
    {0x2590D0, SEH_PRO, 0x87, 0x3E, {0xC6, 0x46, 0x1A, 0x34, 0x66, 0x89, 0x56, 0x30}},
    // AT 62 raw, the facehugger's leap: (act, Character* target) ret 4
    {0x258E50, SEH_PRO, 0x87, 0x42, {0xC6, 0x46, 0x1A, 0x3E, 0x66, 0x89, 0x7E, 0x30}},
    // AT 86, stunned: (act, float seconds, u32 what stunned it) ret 8
    {0x258100, STD_PRO, 0xFF, 0x68, {0xC6, 0x46, 0x1A, 0x56, 0x80, 0x60, 0x01, 0xFE}},
    // AT 87, in the flamethrower's fire: (act, float yaw) ret 4
    {0x257DA0, STD_PRO, 0xFF, 0x64, {0xC6, 0x46, 0x1A, 0x57, 0x80, 0x60, 0x01, 0xFE}},
    // AT 91, a single step of the Alien's: (act, const vec*) ret 4
    {0x2586A0, {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x83, 0xEC}, 0xFF, 0x6E,
        {0x80, 0x60, 0x01, 0xFE, 0xC6, 0x00, 0x20, 0x52}},
    // AT 2, the conversation idle: (act) plain ret (InstallGateHooks hooks it)
    {0x25FD60, SEH_PRO, 0x87, 0x15, {0x83, 0xEC, 0x08, 0x56, 0x8B, 0xF1, 0x8B, 0x4E}},
    // is this character in a conversation: (the manager, Character*) ret 4
    {0x005F40, {0x8B, 0x11, 0x56, 0x8B, 0x71, 0x04, 0x57, 0x3B}, 0xFF, 0, {0}},
    // the map of grab pairs, put in: (map, the attacker's handle, the victim's handle, 3 x u32) ret 0x1C
    {0x254820, {0x83, 0xEC, 0x24, 0x53, 0x8B, 0x5C, 0x24, 0x2C}, 0xFF, 0, {0}},
    // the map of grab pairs, take out: (map, either one's handle) ret 8
    {0x25ADE0, {0x83, 0xEC, 0x14, 0x53, 0x8B, 0x5C, 0x24, 0x1C}, 0xFF, 0, {0}},
    // the map of grab pairs, is this handle in one, as either half: (map, handle) ret 8, al
    {0x2546A0, {0x51, 0x53, 0x8B, 0x5C, 0x24, 0x0C, 0x56, 0x8B}, 0xFF, 0, {0}},
};
// The character that a host record names, on this machine. The roles come first: the host's player is the partner's
// body here, and the host's partner is this machine's player.
static uintptr_t RoleChr(uint64_t h)
{
    if (!h) return 0;
    if (h == kRoleSenderPlayer) return g_copy[COPY_PARTNER].chr;
    if (h == kRoleReceiverPlayer) return g_localChr;
    const int i = CopyByHandle(h);
    if (i >= 0) return g_copy[i].chr;
    return FindCharByHandle(h);
}
static volatile long g_grabStarts = 0, g_grabLocal = 0, g_grabHeld = 0, g_grabNoVictim = 0, g_grabTook = 0;
// The replay of melee: an android's strikes and grabs (those of this machine's own player apart), grabs that couldn't
// start, breaks that this machine made first, "it is over here" sent to the host. On the host: the partner's messages
// that they broke free or died in a grab, and grabs ended by the guard against hanging (health.h).
static volatile long g_joeStrikes = 0, g_joeGrabs = 0, g_joeGrabsMine = 0, g_grabFailed = 0, g_grabAdopted = 0,
                     g_grabToldHost = 0, g_grabFreed = 0, g_grabDied = 0, g_grabGuard = 0;
static volatile long g_rcReact[32], g_rcReactPlayed = 0, g_rcReactFaults = 0;
static int StartEntriesCheck() // how many are as disassembled (a type whose entry isn't gets an idle instead)
{
    int ok = 0;
    for (StartEntry& e : g_se)
    {
        unsigned char got[8];
        e.ok = SafeCopy(g_base + e.rva, got, 8);
        for (int i = 0; i < 8 && e.ok; i++)
            if (((e.mask >> i) & 1) && got[i] != e.pro[i]) e.ok = false;
        if (e.ok && e.aoff) e.ok = BytesAt(g_base + e.rva + e.aoff, e.anchor, 8);
        if (e.ok) ok++;
    }
    return ok;
}
static inline void Vcall(uintptr_t obj, int slot)
{
    reinterpret_cast<tThisV>((*reinterpret_cast<void***>(obj))[slot])(reinterpret_cast<void*>(obj), nullptr);
}
static inline void VcallU(uintptr_t obj, int slot, uint32_t a)
{
    reinterpret_cast<tThisU>((*reinterpret_cast<void***>(obj))[slot])(reinterpret_cast<void*>(obj), nullptr, a);
}
static __declspec(align(16)) float g_zeroVec[4] = {0, 0, 0, 0};
// The first steps of the engine's wrappers (VA 0x657E30, 0x660A10): the listener is told, then the old class is torn
// down in place.
static void OwnPrologue(uintptr_t act)
{
    *reinterpret_cast<uint8_t*>(act + 0x1B) = *reinterpret_cast<uint8_t*>(act + 0x1A);
    const uintptr_t chr = *reinterpret_cast<uintptr_t*>(act + 4);
    const uintptr_t L =
        reinterpret_cast<tGetter>(g_base + g_se[SE_LISTENER].rva)(reinterpret_cast<void*>(chr), nullptr);
    if (L) VcallU(L, 4, *reinterpret_cast<uint8_t*>(act + 0x1A));
    VcallU(act, 0, 1);
}
// Copies the host's start data over the new S block; the block's own 2-byte header stays.
static void OwnCopyS(uintptr_t act, const HostAct& h)
{
    uint8_t* S = *reinterpret_cast<uint8_t**>(act + 0x0C);
    if (S && h.lenS > 2 && S[0] == h.lenS) memcpy(S + 2, h.S + 2, h.lenS - 2);
}
// For the walk types: copies the host's locomotion record into the copy's nav object, where their starts and updates
// read it.
static void FeedNav(uintptr_t chr, const HostAct& h)
{
    if (h.extLen < 16) return;
    float e0;
    memcpy(&e0, h.E, 4);
    if (e0 != e0) return; // NaN: the host's character had no nav object
    const uintptr_t nav = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_NAV);
    if (nav < 0x10000) return;
    memcpy(reinterpret_cast<void*>(nav + 0x18), h.E, 12);
    memcpy(reinterpret_cast<void*>(nav + 0x184), h.E + 12, 4);
}
// A dead character's own action plays out (its death: health.h). Only the classes' own pulls and applies run: nothing
// of the host's or the partner's is written, and neither the nav object nor the inventory is touched (both were torn
// down at the death).
static void RcDeadTick(uintptr_t chr, uintptr_t act)
{
    if (act)
    {
        Vcall(act, 3);
        Vcall(act, 8);
    }
    for (int k = 0; k < 6; k++)
    {
        const uintptr_t s0 = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_SECONDARY + k * 8);
        if (!s0) continue;
        const uintptr_t s1 = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_SECONDARY + 4 + k * 8);
        Vcall(s0, 3);
        if (s1) Vcall(s1, 3);
        Vcall(s0, 8);
        if (s1) Vcall(s1, 8);
    }
}
// ---- the pairs (coop.ini relay_melee) ----
// An android's strike and grab, the Alien's grab and how they end, run on each machine by the engine's own pieces.
//
// A grab has two halves, each an action of its own: the attacker's (AT 66 for an android, AT 78 for the Alien) and the
// victim's (AT 71, AT 79). When the attacker's animation reaches its hold, the attacker posts a reaction to the victim
// (0x18, 0x17), whose brain starts the victim's half at the attacker's place; from then on the pair places both. Its
// end (event 29) posts a reaction to each, 2 to the victim and 3 to the attacker, which starts AT 70: broke free, or
// died. A brain that doesn't tick never takes these reactions, so CopyReaction takes them where the brain is off.
//
// The pair is also in a map of the attacker's and the victim's handles (at the hub *(*0x16F0C88) + 0x90). The
// attacker's brain puts it there before the start (VA 0x6DC310). Without it both halves end at once, and no damage,
// kill or break is taken. The starts below put it there.
//
// A grab of this machine's own player is run by this machine (Rc15): the first person, the struggle (its presses post
// request 27 here) and the damage, once. Its end goes to the host too (bus.h), whose android then breaks off or
// finishes. The host's own next action for that android (it was shot or stunned) ends the grab here.
#define RVA_CONVO_MGR 0x12A653C // VA 0x16A653C: the conversation manager
#define RVA_AMMO_ROWS 0x12F182C // VA 0x16F182C: the weapon manager; +0x20C its ammo rows (AT 15's start reads row 0)
// The reaction posted to a character (by its vt+0x2C, VA 0x7760C0, ret 4): 0x50 bytes, the type (u32) at +0x40
#define OFF_CHR_REACT 0x33F0
#define OFF_CHR_MELEE 0x34B4 // the melee component: +0x800 (u8) how many attacks, +0x818 their table (0x74 bytes each)
static void GrabTellHost(uintptr_t chr); // bus.h: this player's grab is over here, the host's android is to let go
static void HerStandUp(uintptr_t chr); // partner.h: ends the crouch of the partner's body (inside the caller's __try)
static inline bool PairType(uint8_t t)
{
    return t == 66 || t == 70 || t == 71 || t == 78 || t == 79;
}
// An attack's row in this character's own table, or 0. (The engine's lookup, slot [13] of the component, doesn't check
// for a missing table and takes any id below 25.) There are two kinds of component: an android's or a person's (lookup
// VA 0x6C5A10) and the Alien's (VA 0x6D60F0).
#define RVA_ATTACK_GET_ALIEN 0x2D60F0
static uintptr_t AttackDesc(uintptr_t chr, uint32_t id)
{
    uintptr_t mm = 0, vt = 0, get = 0, tab = 0;
    uint8_t n = 0;
    if (!SafeRead(chr + OFF_CHR_MELEE, &mm) || mm < 0x10000 || !SafeRead(mm, &vt) || vt < 0x10000 ||
        !SafeRead(vt + 13 * 4, &get))
        return 0;
    if (get == g_base + RVA_ATTACK_GET_ALIEN)
    {
        uintptr_t arr = 0;
        uint32_t many = 0; // mm+0x1C0 -> +4 the rows (0x84 bytes each), +8 how many
        if (!SafeRead(mm + 0x1C0, &arr) || arr < 0x10000 || !SafeRead(arr + 4, &tab) || tab < 0x10000 ||
            !SafeCopy(arr + 8, &many, 4))
            return 0;
        return id < many && id < 25 ? tab + id * 0x84 : 0;
    }
    if (!SafeCopy(mm + 0x800, &n, 1) || !SafeRead(mm + 0x818, &tab) || tab < 0x10000) return 0;
    return id < n && id < 25 ? tab + id * 0x74 : 0;
}
// The host's attack if it is of `kind` and made for whoever is held here, else the first row that is. In a row, +8 is
// the kind (0 a strike, 1 a grab, 2 a finisher and so on) and +0xC whom it is for (1 a player, 2 a person; an android's
// finishers come in two sets). Inside the caller's __try.
static uint32_t AttackFor(uintptr_t chr, uint32_t id, bool player, int kind)
{
    const uint32_t bit = player ? 1 : 2;
    for (int k = -1; k < 25; k++)
    {
        const uint32_t i = k < 0 ? id : (uint32_t)k;
        const uintptr_t d = AttackDesc(chr, i);
        if (d && *reinterpret_cast<const int*>(d + 8) == kind && (*reinterpret_cast<const uint32_t*>(d + 0xC) & bit))
            return i;
    }
    return id;
}
static uintptr_t PairMap()
{
    const uintptr_t m = *reinterpret_cast<const uintptr_t*>(g_base + RVA_MAIN),
                    hub = m ? *reinterpret_cast<const uintptr_t*>(m) : 0;
    return hub ? hub + 0x90 : 0;
} // inside the caller's __try
static void PairClose(uintptr_t chr) // takes this character's pair (either half) out of the map; in the caller's __try
{
    const uintptr_t map = PairMap();
    if (!map || !g_se[SE_PAIR_DEL].ok) return;
    uint32_t h[2];
    memcpy(h, reinterpret_cast<const void*>(chr + OFF_CHR_LEVELHANDLE), 8);
    reinterpret_cast<void(__fastcall*)(void*, void*, uint32_t, uint32_t)>(g_base + g_se[SE_PAIR_DEL].rva)(
        reinterpret_cast<void*>(map), nullptr, h[0], h[1]);
}
// Puts the pair into the map, inside the caller's __try. The engine refuses it while either of them is in a pair, so a
// stale one is taken out first.
static bool PairOpen(uintptr_t attacker, uintptr_t victim)
{
    const uintptr_t map = PairMap();
    if (!map || !g_se[SE_PAIR_PUT].ok || !g_se[SE_PAIR_DEL].ok) return false;
    uint32_t a[2], v[2];
    memcpy(a, reinterpret_cast<const void*>(attacker + OFF_CHR_LEVELHANDLE), 8);
    memcpy(v, reinterpret_cast<const void*>(victim + OFF_CHR_LEVELHANDLE), 8);
    const auto put = reinterpret_cast<uint32_t(__fastcall*)(void*, void*, uint32_t, uint32_t, uint32_t, uint32_t,
        uint32_t, uint32_t, uint32_t)>(g_base + g_se[SE_PAIR_PUT].rva);
    if (put(reinterpret_cast<void*>(map), nullptr, a[0], a[1], v[0], v[1], 1, 0, 1) & 0xFF)
        return true; // the last three arguments are notes of the brain's, which nobody reads
    PairClose(attacker);
    PairClose(victim);
    return (put(reinterpret_cast<void*>(map), nullptr, a[0], a[1], v[0], v[1], 1, 0, 1) & 0xFF) != 0;
}
static bool PairHas(uintptr_t chr) // it is in a pair now, as either half (inside the caller's __try)
{
    const uintptr_t map = PairMap();
    if (!map || !g_se[SE_PAIR_HAS].ok) return true; // it can't be asked: taken to be in one
    uint32_t h[2];
    memcpy(h, reinterpret_cast<const void*>(chr + OFF_CHR_LEVELHANDLE), 8);
    return (reinterpret_cast<uint32_t(__fastcall*)(void*, void*, uint32_t, uint32_t)>(g_base + g_se[SE_PAIR_HAS].rva)(
                reinterpret_cast<void*>(map), nullptr, h[0], h[1]) &
               0xFF) != 0;
}
// Is the partner body's half of a grab (AT 71, AT 79) still held by somebody? The map has the pair, or the Alien that
// the half names is still in its own half with this victim. Inside the caller's __try.
static bool HerHeld(uintptr_t chr, uintptr_t act, uint8_t t)
{
    if (PairHas(chr)) return true;
    uintptr_t by = 0, a = 0, v = 0;
    uint8_t k = 0, f = 0;
    return t == 79 && SafeRead(act + 0x68, &by) && by >= 0x10000 && SafeRead(by + OFF_CHR_ACTION, &a) && a >= 0x10000 &&
           SafeCopy(a + 0x1A, &k, 1) && k == 78 && SafeCopy(a + 8, &f, 1) && !(f & 4) && SafeRead(a + 0x44, &v) &&
           v == chr;
}
static bool InConvoHere(uintptr_t chr) // this machine's manager has it in a conversation (in the caller's __try)
{
    const uintptr_t mgr = *reinterpret_cast<const uintptr_t*>(g_base + RVA_CONVO_MGR);
    return mgr && (reinterpret_cast<uint32_t(__fastcall*)(void*, void*, uintptr_t)>(g_base + g_se[SE_CONVO].rva)(
                       reinterpret_cast<void*>(mgr), nullptr, chr) &
                      0xFF);
}
static void GrabOver(RelayCtrl* c, uintptr_t chr) // its grab of this machine's own player has ended (slot [4])
{
    if (!c->grabLocal) return;
    if (!MeleeOn())
    {
        c->grabLocal = 0;
        return;
    }
    if (c->grabLocal == 66 && !c->grabTold)
    {
        c->grabTold = 1;
        GrabTellHost(chr);
    } // an end that the bus didn't carry: the player's half ended, or never began
    CevPut(CE_GRAB_END, c->idx, c->grabLocal, 0, MsAge(c->grabMs, GetTickCount()) / 1000.0f, 0.0f);
    c->grabLocal = 0;
    c->startedOk = 0;
}
// CopyReaction, below, takes a reaction posted to a character whose brain is off here (a copy, or the partner's body).
// The halves of a pair are started as the brain would have done it (VA 0x717F70: the current action is interrupted,
// then the reaction's own start); the others are dropped, because the host's records bring what they cause. It runs on
// any thread that posts a reaction (the post ticks the brain at once: hBtTick) or in the character's own slot [4].
//
// kills.h: the attack row, + 1, that the host's Alien took for the hold which this copy of it is about to begin (0: not
// known), and the heading of the two
static __declspec(thread) uint8_t t_grabRow = 0;
static __declspec(thread) float t_grabYaw = 0.0f;
// How often the host's choice came too late and this machine made its own, and in how many frames a hold waited for it
static volatile long g_grabRowAlone = 0, g_grabRowWaits = 0;
// kills.h: the victim's half of the Alien's grab is being started on the partner's body, with a player's animations
static __declspec(thread) bool t_herPlayerHalf = false;
// The hooks of kills.h that are in, as bits: 1 the choice of an attack (three functions), 2 the Alien's half, 4 the
// victim's half, 8 the Alien's step, 16 the choice of the hold, 32 the screen effects, 64 the behaviour trees' melee
// node
static volatile int g_killHooks = 0;
// True when the Alien's half (AT 78) holds the partner's body with an attack made for a player: the victim's half is a
// player's too then. The start of the victim's half copies the Alien's "player or NPC" (+0xB0), possibly before
// hGrabBegin has corrected it (the hold can begin at once, while the body's tick is on another thread), so it is
// corrected here as well. Inside the caller's __try.
static bool HerPlayerHalf(uintptr_t chr, uintptr_t half)
{
    if (!MeleeOn() || (g_killHooks & 7) != 7 || half < 0x10000 ||
        *reinterpret_cast<const uint8_t*>(half + 0x1A) != 78 || *reinterpret_cast<const uintptr_t*>(half + 0x44) != chr)
        return false;
    const uintptr_t row = *reinterpret_cast<const uintptr_t*>(half + 0x4C);
    if (row < 0x10000 || *reinterpret_cast<const uint32_t*>(row + 0xC) != 1)
        return *reinterpret_cast<const uint32_t*>(half + 0xB0) == 0;
    *reinterpret_cast<uint32_t*>(half + 0xB0) = 0;
    return true;
}
static void CopyReaction(int i, uintptr_t chr)
{
    __declspec(align(16)) uint8_t r[0x50];
    const int was = t_rcSelf;
    __try
    {
        uint32_t* const pt = reinterpret_cast<uint32_t*>(chr + OFF_CHR_REACT + 0x40);
        const uint32_t ty = *pt;
        if (!ty) return;
        memcpy(r, reinterpret_cast<const void*>(chr + OFF_CHR_REACT), sizeof(r));
        *pt = 0;
        if (ty < 32) InterlockedIncrement(&g_rcReact[ty]);
        RelayCtrl* const c = &g_rc[i];
        const bool her = i == COPY_PARTNER;
        const uintptr_t other = *reinterpret_cast<const uintptr_t*>(r);
        uintptr_t act = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_ACTION);
        if (c->state != 1 || c->chr != chr || other < 0x10000 || !act) return;
        const int e = ty == 0x18 ? SE_71 : ty == 0x17 ? SE_79 : (ty == 2 && her) || (ty == 3 && !her) ? SE_70 : -1;
        if (e < 0 || !g_se[e].ok || ((ty == 0x17 || ty == 0x18 || ty == 3) && (ChrDead(chr) || !ChrHealth(chr))))
            return;
        const uintptr_t fn = g_base + g_se[e].rva;
        void* const a = reinterpret_cast<void*>(act);
        t_rcSelf = 1;
        if (her && (ty == 0x18 || ty == 0x17)) HerStandUp(chr); // the halves' clips are standing ones
        if (!(*reinterpret_cast<const uint8_t*>(act + 8) & 2)) Vcall(act, 0x34 / 4);
        if (ty == 0x18)
            reinterpret_cast<void(__fastcall*)(void*, void*, uintptr_t, const void*, uint32_t)>(fn)(
                a, nullptr, other, r + 0x10, *reinterpret_cast<const uint32_t*>(r + 0x20));
        else if (ty == 0x17)
        {
            const uintptr_t half = *reinterpret_cast<const uint32_t*>(r + 0x30); // the Alien's own half, AT 78
            t_herPlayerHalf = her && HerPlayerHalf(chr, half);
            reinterpret_cast<void(__fastcall*)(void*, void*, uintptr_t, const void*, uint32_t)>(fn)(
                a, nullptr, other, r + 0x10, (uint32_t)half);
            t_herPlayerHalf = false;
        }
        else
            reinterpret_cast<void(__fastcall*)(void*, void*, uintptr_t, uint32_t, uint32_t, uint32_t)>(fn)(
                a, nullptr, other, ty == 2 ? 1 : 0, r[4], *reinterpret_cast<const uint32_t*>(r + 8));
        t_rcSelf = was;
        act = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_ACTION);
        c->reType = *reinterpret_cast<uint8_t*>(act + 0x1A);
        c->reSeq = *reinterpret_cast<uint8_t*>(act + 0x19);
        c->reMs = GetTickCount() | 1;
        c->reOn = 1;
        InterlockedIncrement(&g_rcReactPlayed);
        CevPut(CE_REACT, i, (uint8_t)ty, c->reType, 0.0f, 0.0f);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        t_rcSelf = was;
        t_herPlayerHalf = false;
        InterlockedIncrement(&g_rcReactFaults);
    }
}
static inline bool ReactPending(uintptr_t chr)
{
    return *reinterpret_cast<const uint32_t*>(chr + OFF_CHR_REACT + 0x40) != 0;
} // inside the caller's __try
// One change of the host's on this copy, in slot [4]: the thread and the point of the frame at which the game's own
// client would have done it. True: it was started.
static bool RunChange(RelayCtrl* c, uintptr_t chr, uintptr_t act, const HostAct& h)
{
    const uint8_t t = h.type;
    const GameBase b = g_base;
    auto ok = [](int e) { return g_se[e].ok; };
    auto idleNow = [&]() {
        if (*reinterpret_cast<uint8_t*>(act + 0x1A) != 1 && ok(SE_IDLE_KIND))
            reinterpret_cast<tThisV>(b + g_se[SE_IDLE_KIND].rva)(reinterpret_cast<void*>(act), nullptr);
    };
    bool started = true;
    // The first four read a field of the start block (0 past its end). notNow: it can't be replayed here, so an idle
    // stands in and the position follows the host. up: the start took (a refused one has no tree or is already
    // finished). deathStand: for a death that has no start of its own here. can: the entry is usable and the start
    // block is long enough.
    auto SH = [&](unsigned o) {
        uint64_t v = 0;
        if (h.lenS >= o + 8) memcpy(&v, h.S + o, 8);
        return v;
    };
    auto S32 = [&](unsigned o) {
        uint32_t v = 0;
        if (h.lenS >= o + 4) memcpy(&v, h.S + o, 4);
        return v;
    };
    auto S16 = [&](unsigned o) {
        uint16_t v = 0;
        if (h.lenS >= o + 2) memcpy(&v, h.S + o, 2);
        return (uint32_t)v;
    };
    auto S8 = [&](unsigned o) { return h.lenS > o ? (uint32_t)h.S[o] : 0u; };
    auto actNow = [&]() { return *reinterpret_cast<uint8_t*>(act + 0x1A); };
    auto notNow = [&]() {
        InterlockedIncrement(&g_rcUnsupported[t]);
        idleNow();
        started = false;
    };
    auto up = [&]() {
        return actNow() == t && *reinterpret_cast<uintptr_t*>(act + 0x14) &&
               !(*reinterpret_cast<uint8_t*>(act + 8) & 4);
    };
    auto deathStand = [&]() {
        if (ok(SE_14))
            reinterpret_cast<tThisU>(b + g_se[SE_14].rva)(reinterpret_cast<void*>(act), nullptr, 0);
        else
            notNow();
    };
    auto can = [&](int e, unsigned needS) { return MeleeOn() && ok(e) && ok(SE_LISTENER) && h.lenS >= needS; };
    void* const A0 = reinterpret_cast<void*>(act);
    t_rcSelf = 1;
    switch (t)
    {
    case 2: // the conversation idle, if the copy is in a conversation here too; otherwise an idle (below)
        if (MeleeOn() && ok(SE_2) && ok(SE_CONVO) && InConvoHere(chr))
        {
            reinterpret_cast<tThisV>(b + g_se[SE_2].rva)(A0, nullptr);
            if (actNow() == 2) break;
        }
        [[fallthrough]];
    case 1:
        if (h.actVt == RVA_VT_HUMAN_IDLE && ok(SE_IDLE_HUMAN))
        {
            uint32_t phase = 0;
            if (h.lenS >= 8) memcpy(&phase, h.S + 4, 4);
            reinterpret_cast<tThisU>(b + g_se[SE_IDLE_HUMAN].rva)(reinterpret_cast<void*>(act), nullptr, phase);
        }
        else if (ok(SE_IDLE_KIND))
            reinterpret_cast<tThisV>(b + g_se[SE_IDLE_KIND].rva)(reinterpret_cast<void*>(act), nullptr);
        else
            started = false;
        break;
    case 14:
        if (ok(SE_14))
        {
            uint32_t imp = h.lenS >= 3 ? h.S[2] : 0;
            reinterpret_cast<tThisU>(b + g_se[SE_14].rva)(reinterpret_cast<void*>(act), nullptr, imp);
        }
        else
            started = false;
        break;
    case 18:
        if (ok(SE_18) && h.lenS >= 0x60)
        {
            uint32_t req[22], extra = 0;
            memcpy(req, h.S + 4, sizeof(req));
            memcpy(&extra, h.S + 0x5C, 4);
            reinterpret_cast<void(__fastcall*)(void*, void*, const uint32_t*, uint32_t)>(b + g_se[SE_18].rva)(
                reinterpret_cast<void*>(act), nullptr, req, extra);
        }
        else
            started = false;
        break;
    case 55:
        if (ok(SE_55))
        {
            FeedNav(chr, h);
            reinterpret_cast<tThisV>(b + g_se[SE_55].rva)(reinterpret_cast<void*>(act), nullptr);
            if (h.extLen >= 32)
            {
                memcpy(reinterpret_cast<void*>(act + 0x44), h.E + 16, 12);
                memcpy(reinterpret_cast<void*>(act + 0x54), h.E + 28, 4);
            }
        } // its entry velocity and the rest, as the host's start set them
        else
            started = false;
        break;
    case 56:
        if (ok(SE_56))
        {
            FeedNav(chr, h);
            reinterpret_cast<tThisV>(b + g_se[SE_56].rva)(reinterpret_cast<void*>(act), nullptr);
        }
        else
            started = false;
        break;
    case 57:
        if (ok(SE_57) && h.extLen >= 36)
        {
            FeedNav(chr, h);
            uint32_t flag = 0, kind = 0;
            memcpy(&flag, h.E + 16, 4);
            memcpy(&kind, h.E + 20, 4);
            reinterpret_cast<void(__fastcall*)(void*, void*, uint32_t, uint32_t)>(b + g_se[SE_57].rva)(
                reinterpret_cast<void*>(act), nullptr, kind & 0xFF, flag);
            memcpy(reinterpret_cast<void*>(act + 0x68), h.E + 24, 12);
        } // +0x68, +0x6C and +0x70 as on the host (the target heading, +0x70, can't be computed here)
        else
            started = false;
        break;
    case 59:
        if (ok(SE_59))
        {
            FeedNav(chr, h);
            reinterpret_cast<tThisU>(b + g_se[SE_59].rva)(reinterpret_cast<void*>(act), nullptr, 0);
            if (h.extLen >= 28)
            {
                memcpy(reinterpret_cast<void*>(act + 0x4C), h.E + 16, 8);
                memcpy(reinterpret_cast<void*>(act + 0x60), h.E + 24, 4);
            }
        }
        else
            started = false;
        break;
    case 75:
    case 76:
    case 77: // in the vents (75 to 77): the hidden idle; CopiesTick writes the host's position meanwhile
        // It is in that idle already. That counts as started: otherwise the engine would put it into a normal idle (the
        // idle gate, below).
        if (*reinterpret_cast<uint8_t*>(act + 0x1A) == 77) break;
        if (ok(SE_77))
            reinterpret_cast<tThisV>(b + g_se[SE_77].rva)(reinterpret_cast<void*>(act), nullptr);
        else
            started = false;
        break;
    case 83:
        if (ok(SE_83))
        {
            uint32_t ph = h.lenS >= 3 ? h.S[2] : 0;
            reinterpret_cast<tThisU>(b + g_se[SE_83].rva)(reinterpret_cast<void*>(act), nullptr, ph);
        }
        else
            started = false;
        break;
    case 11:
        if (ok(SE_RAW11) && ok(SE_LISTENER) && h.lenS >= 0x24)
        {
            OwnPrologue(act);
            reinterpret_cast<void(__fastcall*)(void*, void*, const float*, uint32_t, uint32_t, const float*, uint32_t)>(
                b + g_se[SE_RAW11].rva)(reinterpret_cast<void*>(act), nullptr,
                reinterpret_cast<const float*>(chr + OFF_CHR_POS), 0, 0, g_zeroVec, 0);
            OwnCopyS(act, h);
            Vcall(act, 0x60 / 4);
        }
        else
            started = false;
        break;
    case 13:
        if (ok(SE_RAW13) && ok(SE_LISTENER) && h.lenS >= 0x40)
        {
            uint32_t kind = 0;
            memcpy(&kind, h.S + 0x3C, 4);
            OwnPrologue(act);
            reinterpret_cast<tThisU>(b + g_se[SE_RAW13].rva)(reinterpret_cast<void*>(act), nullptr, kind);
            OwnCopyS(act, h);
            if (h.extLen >= 28) memcpy(reinterpret_cast<void*>(act + 0xA0), h.E, 28);
            Vcall(act, 0x60 / 4);
        }
        else
            started = false;
        break;
    case 80:
        if (ok(SE_RAW80) && ok(SE_LISTENER) && h.lenS >= 0x18)
        {
            OwnPrologue(act);
            reinterpret_cast<void(__fastcall*)(void*, void*, const float*, uint32_t, uint32_t, uint32_t)>(
                b + g_se[SE_RAW80].rva)(reinterpret_cast<void*>(act), nullptr,
                reinterpret_cast<const float*>(chr + OFF_CHR_POS), 0, 0xFFFFFFFFu, 0);
            OwnCopyS(act, h);
            Vcall(act, 0x60 / 4);
            if (h.extLen >= 4) memcpy(reinterpret_cast<void*>(act + 0x60), h.E, 4);
        }
        else
            started = false;
        break;
    case 38:
    case 39:
    case 44:
    case 45: { // cover.h: the host's cover action, at the host's point and side
        uint32_t req[5] = {0, 0, 0, 0, 0};
        int why = !g_covOn ? -10 : h.extLen >= 20 ? 1 : -2;
        if (why == 1) memcpy(req, h.E, 20);
        if (why == 1 && t == 45 && !c->covType) why = -12; // an exit only from a cover that was replayed here
        if (why == 1) why = CoverStart(chr, act, t, req);
        if (why == 1)
        {
            c->covType = t;
            c->covSideMs = 0;
            break;
        }
        if (why == -10)
        {
        }
        else if (why == -2)
            InterlockedIncrement(&g_covNoData);
        else if (why == -12)
            InterlockedIncrement(&g_covNoExit);
        else if (why == -1 || why == -3)
            InterlockedIncrement(&g_covNoPoint);
        else if (why == -4)
            InterlockedIncrement(&g_covNoState);
        else
            InterlockedIncrement(&g_covFaults);
        InterlockedIncrement(&g_rcUnsupported[t]);
        if (*reinterpret_cast<uint8_t*>(act + 0x1A) != 1 && ok(SE_IDLE_KIND))
            reinterpret_cast<tThisV>(b + g_se[SE_IDLE_KIND].rva)(reinterpret_cast<void*>(act), nullptr);
        started = false;
        break;
    }
    case 78: { // the Alien's grab
        // The victim is this machine's character for the one that the host names, and the engine itself starts the
        // victim's half (AT 79) from this grab. If it is this machine's player, that happens in first person and for
        // real (spectate.h takes over from there). S is at act+0xFC: +4 the victim, +0xE the attack's id, +0x10 the
        // flag.
        uintptr_t v = 0;
        uint16_t id = 0;
        uint8_t fl = 0;
        if (h.lenS >= 0x18)
        {
            uint64_t vh = 0;
            memcpy(&vh, h.S + 4, 8);
            v = RoleChr(vh);
            memcpy(&id, h.S + 0xE, 2);
            fl = h.S[0x10];
        }
        if (!ok(SE_78) || !v || ChrDead(v))
        {
            InterlockedIncrement(&g_grabNoVictim);
            idleNow();
            started = false;
            break;
        }
        const bool mine = v == g_localChr, pairs = MeleeOn();
        if (pairs)
        { // The pair goes into the map first: without it the victim's half ends on its first frame, and nothing kills.
            if (actNow() == 66 || actNow() == 78) idleNow(); // its last grab must end first: the end takes a pair out
            const uint8_t why = !AttackDesc(chr, id) ? 11 : !PairOpen(chr, v) ? 12 : 0;
            if (why)
            {
                InterlockedIncrement(&g_grabFailed);
                CevPut(CE_GRAB, c->idx, 78, why, (float)id, 0.0f);
                notNow();
                break;
            }
            c->grabTold = 1;
            c->grabMs = GetTickCount() | 1;
            c->grabLocal = mine ? 78 : 0;
            c->grabWait = 0; // all this before the start, which asks IsAuthority
        }
        if (h.extLen >= 8 && ChrClass(chr) == 1)
        { // the level of the host's gauge and its "should break out" flag: the grab's step reads both from this Alien
            uint32_t lvl = 0;
            memcpy(&lvl, h.E, 4);
            const uintptr_t mm = *reinterpret_cast<uintptr_t*>(chr + 0x4234);
            if (mm >= 0x10000 && lvl != 0xFFFFFFFFu) *reinterpret_cast<uint32_t*>(mm + 0x74) = lvl;
            *reinterpret_cast<uint8_t*>(chr + 0x423C + 9) = h.E[4];
        }
        // A grab of somebody else is decided on the host, and the engine has its own way for that (the start asks
        // IsAuthority): the Alien here closes in (step 3), waits (step 4), and takes its victim when the host's one has
        // it. The flags of the P block tell that; they come from the host (3b in Rc4).
        uint32_t pf = 0;
        if (h.lenP >= 8 && !(pairs && mine)) memcpy(&pf, h.P + 4, 4);
        *reinterpret_cast<uint32_t*>(act + 0x118) = pf; // its start leaves these as they were in memory
        reinterpret_cast<void(__fastcall*)(void*, void*, uintptr_t, uint32_t, uint32_t)>(b + g_se[SE_78].rva)(
            reinterpret_cast<void*>(act), nullptr, v, id, fl);
        if (pairs && !up())
        {
            c->grabLocal = 0;
            PairClose(chr);
            InterlockedIncrement(&g_grabFailed);
            CevPut(CE_GRAB, c->idx, 78, 13, (float)id, 0.0f);
            notNow();
            break;
        }
        // The pair object's "mine to close", which the start sets from IsAuthority: with it, the end of the action
        // takes the pair out of the map.
        if (pairs && !mine) *reinterpret_cast<uint8_t*>(act + 0x69) = 1;
        c->grabLocal = mine ? 78 : 0;
        c->grabMs = GetTickCount() | 1;
        InterlockedIncrement(&g_grabStarts);
        if (mine)
        {
            InterlockedIncrement(&g_grabLocal);
            CevPut(CE_GRAB, c->idx, 78, 0, 0.0f, 0.0f);
        }
        break;
    }
    case 65: { // a strike
        // S is at act+0x7C: +4 the target, +0xC two flags, +0xE the attack's id, +0x10 its part, +0x14 the time. The
        // damage is the host's: the copy's own hit is dropped where it is posted (bus.h), and the host's one reaches
        // the player it hit.
        const uintptr_t tg = RoleChr(SH(4));
        if (!can(SE_RAW65, 0x14) || !tg || ChrDead(tg) || !AttackDesc(chr, S16(0xE)) || !AttackDesc(chr, 0))
        {
            notNow();
            break;
        }
        OwnPrologue(act);
        reinterpret_cast<tThisU>(b + g_se[SE_RAW65].rva)(A0, nullptr, (uint32_t)tg);
        // The host's flags, attack and part in place of the ones that the start has drawn; the target and the time stay
        // this machine's.
        memcpy(reinterpret_cast<void*>(act + 0x88), h.S + 0xC, 6);
        Vcall(act, 0x60 / 4);
        if (up())
            InterlockedIncrement(&g_joeStrikes);
        else
            notNow();
        break;
    }
    // an android's grab (S at act+0xD4: +4 the victim, +0xC the attack's id, +0xD it starts attached, +0xE it is the
    // counter to the player's swing)
    case 66: {
        const uintptr_t v = RoleChr(SH(4));
        uint32_t id = S8(0xC);
        const int cls = ChrClass(chr);
        const bool mine = v && v == g_localChr;
        if (const uintptr_t ad = AttackDesc(chr, id))
        {
            int kind = *reinterpret_cast<const int*>(ad + 8);
            const uintptr_t at = *reinterpret_cast<const uintptr_t*>(chr + 0x1154);
            // A finisher, but this player isn't weak enough for it: a strangling grab instead, as the game's own rule
            // has it.
            if (mine && kind == 2 && at && (int)ChrHealth(v) >= *reinterpret_cast<const int16_t*>(at + 0x2B0)) kind = 1;
            id = AttackFor(chr, id, mine, kind);
        }
        bool go = can(SE_RAW66, 0xF) && ok(SE_PAIR_PUT) && ok(SE_PAIR_DEL) && ok(SE_71) && ok(SE_70) && v &&
                  !ChrDead(v) && AttackDesc(chr, id) != 0;
        if (go && mine)
        {
            const uintptr_t ma = *reinterpret_cast<uintptr_t*>(v + OFF_CHR_ACTION);
            const uint8_t mt = ma ? *reinterpret_cast<uint8_t*>(ma + 0x1A) : 0;
            go = mt != 71 && mt != 79;
        } // the player is held already
        if (go)
        {
            if (actNow() == 66 || actNow() == 78) idleNow();
            go = PairOpen(chr, v);
        } // the end of its last grab has to come first, because it takes that pair out
        if (go)
        {
            c->grabTold = 0;
            c->grabMs = GetTickCount() | 1;
            c->grabLocal = mine ? 66 : 0; // before the start, which asks IsAuthority
            OwnPrologue(act);
            reinterpret_cast<void(__fastcall*)(void*, void*, uintptr_t, uint32_t, uint32_t, uint32_t)>(
                b + g_se[SE_RAW66].rva)(A0, nullptr, v, id, S8(0xD), S8(0xE));
            Vcall(act, 0x60 / 4);
            // The end of the action writes into its victim without a check, so there has to be one even if the start
            // didn't find it.
            if (!*reinterpret_cast<const uintptr_t*>(act + 0x44)) *reinterpret_cast<uintptr_t*>(act + 0x44) = v;
            go = up();
            if (!go) PairClose(chr);
        }
        if (mine && (cls == 2 || cls == 7))
        {
            CevPut(CE_GRAB, c->idx, 66, go ? 0 : 1, 0.0f, 0.0f);
            if (!go) GrabTellHost(chr);
        } // it couldn't start: the host's android is to let go
        if (!go)
        {
            c->grabLocal = 0;
            InterlockedIncrement(v ? &g_grabFailed : &g_grabNoVictim);
            if (!mine) CevPut(CE_GRAB, c->idx, 66, 13, (float)id, 0.0f);
            notNow();
            break;
        }
        InterlockedIncrement(&g_joeGrabs);
        if (mine) InterlockedIncrement(&g_joeGrabsMine);
        break;
    }
    // a grab's break or its kill (S at act+0x68: +4 the other one, +0x10 this one is the victim, +0x11 it died, +0x14
    // the variant)
    case 70: {
        if (c->reMs && c->reType == 70 && MsAge(c->reMs, GetTickCount()) < 4000)
        { // it broke here first, by this player's own struggle: the host's record is that same break
            started = actNow() == 70 && *reinterpret_cast<uint8_t*>(act + 0x19) == c->reSeq;
            c->reMs = 0;
            InterlockedIncrement(&g_grabAdopted);
            break;
        }
        const uintptr_t o = RoleChr(SH(4));
        if (!can(SE_70, 0x18) || !o)
        {
            notNow();
            break;
        }
        const auto brk = reinterpret_cast<void(__fastcall*)(void*, void*, uintptr_t, uint32_t, uint32_t, uint32_t)>(
            b + g_se[SE_70].rva);
        const uint32_t isV = S8(0x10), died = S8(0x11), var = S32(0x14);
        RelayCtrl* const hc = &g_rc[COPY_PARTNER];
        if (!isV && o == g_copy[COPY_PARTNER].chr && hc->state == 1 && hc->chr == o)
        { // the partner's own break or death in it, on their body
            const uintptr_t ha = *reinterpret_cast<uintptr_t*>(o + OFF_CHR_ACTION);
            if (ha && *reinterpret_cast<uint8_t*>(ha + 0x1A) == 71)
            {
                brk(reinterpret_cast<void*>(ha), nullptr, chr, 1, died, var);
                hc->reType = *reinterpret_cast<uint8_t*>(ha + 0x1A);
                hc->reSeq = *reinterpret_cast<uint8_t*>(ha + 0x19);
                hc->reMs = GetTickCount() | 1;
                hc->reOn = 1;
            }
        }
        brk(A0, nullptr, o, isV, died, var);
        if (!up()) notNow();
        break;
    }
    case 71:
    case 79: // the victim of a grab: its attacker's copy starts it here (CopyReaction), this record only confirms it
        if (!MeleeOn())
            notNow();
        else
            started = actNow() == t;
        break;
    // hit in melee (S at act+0x70: +4 the attacker, +0xC a flag, +0x14, +0x20 the direction, +0x30 its strength)
    case 68: {
        const uintptr_t a = RoleChr(SH(4));
        __declspec(align(16)) float dir[4] = {0, 0, 0, 0};
        float force = 0.0f;
        if (h.lenS >= 0x34)
        {
            memcpy(dir, h.S + 0x20, 16);
            memcpy(&force, h.S + 0x30, 4);
        }
        if (!can(SE_RAW68, 0x34) || !a || !BodyFinite(dir, 3, 1e5f) || !BodyFinite(&force, 1, 1e6f))
        {
            notNow();
            break;
        }
        OwnPrologue(act);
        reinterpret_cast<void(__fastcall*)(void*, void*, uintptr_t, uint32_t, const float*, uint32_t)>(
            b + g_se[SE_RAW68].rva)(A0, nullptr, a, S32(0x14), dir, S32(0x30));
        *reinterpret_cast<uint8_t*>(act + 0x7C) = (uint8_t)S8(0xC);
        Vcall(act, 0x60 / 4);
        if (!up()) notNow();
        break;
    }
    // a glancing hit (S at act+0x40: +4 its angle, +8 the attacker; any character will do, the angle is the host's)
    case 12: {
        uintptr_t a = RoleChr(SH(8));
        if (!a) a = chr;
        float an = 0.0f;
        if (h.lenS >= 8) memcpy(&an, h.S + 4, 4);
        if (!can(SE_RAW12, 0x10) || !BodyFinite(&an, 1, 1000.0f))
        {
            notNow();
            break;
        }
        OwnPrologue(act);
        reinterpret_cast<tThisU>(b + g_se[SE_RAW12].rva)(A0, nullptr, (uint32_t)a);
        memcpy(reinterpret_cast<void*>(act + 0x44), h.S + 4, 4);
        Vcall(act, 0x60 / 4);
        if (!up()) notNow();
        break;
    }
    case 15: { // a death straight into the ragdoll (it has no tree: the type alone tells that the start took)
        const uintptr_t wm = *reinterpret_cast<const uintptr_t*>(b + RVA_AMMO_ROWS),
                        rows = wm ? *reinterpret_cast<const uintptr_t*>(wm + 0x20C) : 0;
        if (!MeleeOn())
        {
            notNow();
            break;
        }
        float dir[3] = {0, 0, 0}, yw = 0.0f;
        int32_t bone = -1;
        if (h.lenS >= 0x30)
        {
            memcpy(dir, h.S + 0x10, 12);
            memcpy(&bone, h.S + 0x20, 4);
            memcpy(&yw, h.S + 0x2C, 4);
        } // S at act+0x40: +0x10 the direction of the blow, +0x20 the bone, +0x2C the facing
        if (can(SE_RAW15, 0x30) && BodyFinite(dir, 3, 1e5f) && BodyFinite(&yw, 1, 1000.0f) && bone >= -1 &&
            bone < 256 && rows && *reinterpret_cast<const uintptr_t*>(rows))
        { // the rows are checked because the start reads ammo row 0 before the host's data goes over it
            OwnPrologue(act);
            reinterpret_cast<void(__fastcall*)(void*, void*, const float*, uint32_t, uint32_t, const float*)>(
                b + g_se[SE_RAW15].rva)(
                A0, nullptr, reinterpret_cast<const float*>(chr + OFF_CHR_POS), 0, 0, g_zeroVec);
            OwnCopyS(act, h);
            if (h.extLen >= 12)
                memcpy(reinterpret_cast<void*>(act + 0x70), h.E, 12);
            else
                *reinterpret_cast<uint8_t*>(act + 0x64) = 0;
            Vcall(act, 0x60 / 4);
        }
        if (actNow() != 15) deathStand();
        break;
    }
    case 52: { // killed in melee by a player (the attacker's handle is in the extra fields: chars.h)
        uint64_t ah = 0;
        if (h.extLen >= 8) memcpy(&ah, h.E, 8);
        const uintptr_t a = RoleChr(ah);
        if (!MeleeOn())
        {
            notNow();
            break;
        }
        if (can(SE_RAW52, 0) && a)
        {
            OwnPrologue(act);
            reinterpret_cast<tThisU>(b + g_se[SE_RAW52].rva)(A0, nullptr, (uint32_t)a);
            Vcall(act, 0x60 / 4);
        }
        if (actNow() != 52) deathStand();
        break;
    }
    case 63:
    case 64:
        if (MeleeOn())
            deathStand();
        else
            notNow();
        break; // the facehugger's and the EMP's deaths (not seen on an NPC): the engine's plain death
    case 62: { // the facehugger's leap at someone (S at act+0x68: +4 the target, +0xC the attack's id)
        const uintptr_t tg = RoleChr(SH(4));
        if (!can(SE_RAW62, 0x10) || !tg || ChrDead(tg) || !AttackDesc(chr, S16(0xC)))
        {
            notNow();
            break;
        }
        OwnPrologue(act);
        reinterpret_cast<tThisU>(b + g_se[SE_RAW62].rva)(A0, nullptr, (uint32_t)tg);
        memcpy(reinterpret_cast<void*>(act + 0x74), h.S + 0xC, 2);
        Vcall(act, 0x60 / 4);
        if (!up()) notNow();
        break;
    }
    case 86: // stunned
        // S is at act+0x40: +4 the seconds, +8 what did it (0x20000 a pipe bomb or a molotov, 0x40000 a flashbang,
        // 0x80000 an EMP). The stages run by this machine's clock over a length that the start draws (act+0x68: up to a
        // fifth more; act+0x70: a quarter of it, the end of the first stage). The host's length replaces it.
        {
            float sec = 0.0f;
            if (h.lenS >= 8) memcpy(&sec, h.S + 4, 4);
            if (!can(SE_86, 0xC) || !(sec >= 0.0f && sec < 600.0f))
            {
                notNow();
                break;
            }
        }
        reinterpret_cast<void(__fastcall*)(void*, void*, uint32_t, uint32_t)>(b + g_se[SE_86].rva)(
            A0, nullptr, S32(4), S32(8));
        if (h.extLen >= 4 && actNow() == 86)
        {
            float len;
            memcpy(&len, h.E, 4);
            if (len > 0.0f && len < 600.0f)
            {
                *reinterpret_cast<float*>(act + 0x68) = len;
                *reinterpret_cast<float*>(act + 0x70) = len * 0.25f;
            }
        }
        if (!up()) notNow();
        break;
    case 87: // in the flamethrower's fire (S at act+0x40: +4 the facing it takes)
    {
        float yw = 0.0f;
        if (h.lenS >= 8) memcpy(&yw, h.S + 4, 4);
        if (!can(SE_87, 8) || !BodyFinite(&yw, 1, 1000.0f))
        {
            notNow();
            break;
        }
    }
        reinterpret_cast<tThisU>(b + g_se[SE_87].rva)(A0, nullptr, S32(4));
        if (!up()) notNow();
        break;
    case 91: { // a single step of the Alien's (S at act+0x40: +0x10 a vector)
        __declspec(align(16)) float to[4] = {0, 0, 0, 0};
        if (h.lenS >= 0x20) memcpy(to, h.S + 0x10, 16);
        if (!can(SE_91, 0x20) || ChrClass(chr) != 1 || !BodyFinite(to, 3, 1e5f))
        {
            notNow();
            break;
        }
        reinterpret_cast<void(__fastcall*)(void*, void*, const float*)>(b + g_se[SE_91].rva)(A0, nullptr, to);
        if (!up()) notNow();
        break;
    }
    case 74: { // a suspicious item (S at act+0x40: +4 its kind, +0xC its level)
        uint32_t kind = 0, level = 0;
        if (!ok(SE_74) || h.lenS < 0x10)
        {
            idleNow();
            started = false;
            break;
        }
        memcpy(&kind, h.S + 4, 4);
        memcpy(&level, h.S + 0xC, 4);
        reinterpret_cast<void(__fastcall*)(void*, void*, uint32_t, uint32_t)>(b + g_se[SE_74].rva)(
            reinterpret_cast<void*>(act), nullptr, level, kind);
        break;
    }
    case 84:
        if (ok(SE_84))
            reinterpret_cast<tThisV>(b + g_se[SE_84].rva)(reinterpret_cast<void*>(act), nullptr);
        else
        {
            idleNow();
            started = false;
        }
        break; // the deep search
    case 88: { // aware of a threat (S at act+0x40: +4 the target)
        uintptr_t tg = 0;
        if (h.lenS >= 0xC)
        {
            uint64_t th = 0;
            memcpy(&th, h.S + 4, 8);
            tg = RoleChr(th);
        }
        if (ok(SE_88) && tg)
            reinterpret_cast<tThisU>(b + g_se[SE_88].rva)(reinterpret_cast<void*>(act), nullptr, (uint32_t)tg);
        else
        {
            idleNow();
            started = false;
        }
        break;
    }
    case 89: { // a tree played while facing the target
        // S is at act+0x40: +4 the target, +0xC the tree, +0x10 the event. A stunned Alien has no target, and tree and
        // event 0.
        uintptr_t tg = 0;
        uint32_t tree = 0, ev = 0;
        uint64_t th = 0;
        if (!ok(SE_89) || h.lenS < 0x14)
        {
            idleNow();
            started = false;
            break;
        }
        memcpy(&th, h.S + 4, 8);
        tg = RoleChr(th);
        memcpy(&tree, h.S + 0xC, 4);
        memcpy(&ev, h.S + 0x10, 4);
        if (th && !tg)
        {
            idleNow();
            started = false;
            break;
        }
        reinterpret_cast<void(__fastcall*)(void*, void*, uintptr_t, uint32_t, uint32_t)>(b + g_se[SE_89].rva)(
            reinterpret_cast<void*>(act), nullptr, tg, tree, ev);
        break;
    }
    default: // not replayed (a player's types, for instance): an idle, and the position follows the host
        InterlockedIncrement(&g_rcUnsupported[t]);
        if (*reinterpret_cast<uint8_t*>(act + 0x1A) != 1 && ok(SE_IDLE_KIND))
            reinterpret_cast<tThisV>(b + g_se[SE_IDLE_KIND].rva)(reinterpret_cast<void*>(act), nullptr);
        started = false;
        break;
    }
    t_rcSelf = 0;
    return started;
}
// ---- the clock of a scripted animation ----
// A copy starts its AT 18 from the beginning of the clip: up to 2 s late, while the clip's data streams in, or in the
// middle of the host's one (a copy made just then, a keyframe). The host's records carry the time and the speed of its
// clip. Each frame, before the class's apply, the copy's clip is compared with where the host's one is at this moment
// of the playback. More than a quarter second off, it is moved there with SetTime of the animation player. (The node's
// update takes its "time before" anew from it, so the move adds no root motion; CopiesTick corrects the place.) Less
// than that, it runs up to 20 % faster or slower: the apply hands act+0x7C, the request's speed, to the animation
// player each frame.
//
// The animation player's methods, through the table of its class, __thiscall: +0x4C GetDuration() -> float, +0x54
// SetTime(float) ret 4. AT 18's own apply (VA 0x656BE0) calls them on this thread too.
static void ClipClock(RelayCtrl* c, uintptr_t act, const HostAct& A) // slot [4], inside its __try; only for our AT 18
{
    float t0 = -1.0f, sp = 0.0f;
    double at = 0.0, tn = 0.0;
    if (A.lenS >= 48 && memcmp(A.S + 4 + 40, reinterpret_cast<const void*>(act + 0x44 + 40), 4))
    {
        InterlockedIncrement(&g_ckNoClock);
        return;
    } // word 10 of the request is the clip: this clock belongs to another one
    if (A.extLen >= 8)
    {
        memcpy(&t0, A.E, 4);
        memcpy(&sp, A.E + 4, 4);
    }
    const uintptr_t nd = ClipNode(act);
    const double on = nd && BodyMoment(A.extMs, &at, &tn) ? tn - at : -9.0;
    if (!(t0 >= 0.0f && t0 < 3600.0f) || !(sp > 0.05f && sp < 4.0f) || on < -1.0 || on > 2.0)
    {
        InterlockedIncrement(&g_ckNoClock);
        return;
    } // not known, or the host's clip stands still
    const uintptr_t pl = *reinterpret_cast<const uintptr_t*>(act + 0x14);
    void** vt = *reinterpret_cast<void***>(pl);
    const float dur =
        reinterpret_cast<float(__fastcall*)(void*, void*)>(vt[0x4C / 4])(reinterpret_cast<void*>(pl), nullptr);
    const float c0 = *reinterpret_cast<const float*>(nd + 0x7C), hi = dur - *reinterpret_cast<const float*>(nd + 0x80),
                len = hi - c0, cur = *reinterpret_cast<const float*>(nd + 8);
    if (!(len > 0.2f && len < 3600.0f) || !BodyFinite(&cur, 1, 3600.0f))
    {
        InterlockedIncrement(&g_ckNoClock);
        return;
    }
    const bool once = *reinterpret_cast<const int*>(nd + 0xCC) == 1;
    float d = t0 + sp * (float)on - cur;
    if (!once) d = remainderf(d, len); // a loop: the short way round
    const DWORD now = GetTickCount();
    c->ckMs = now | 1;
    InterlockedIncrement(&g_ckFrames);
    if (fabsf(d) > 0.25f)
    {
        *reinterpret_cast<float*>(act + 0x7C) = c->ckSpeed;
        if (c->ckLate && MsAge(c->ckLate, now) < 500) return;
        float to = cur + d;
        if (once)
        {
            if (to > hi - 0.02f) to = hi - 0.02f;
            if (cur >= hi - 0.05f && to >= cur) return;
        } // it has played out here, and nearly so on the host
        else
        {
            if (to < c0) to += len;
            if (to > hi) to -= len;
        }
        if (to < c0) to = c0;
        reinterpret_cast<void(__fastcall*)(void*, void*, float)>(vt[0x54 / 4])(
            reinterpret_cast<void*>(pl), nullptr, to);
        c->ckLate = now | 1;
        InterlockedIncrement(&g_ckSeeks);
        CevPut(CE_CLIPSEEK, c->idx, once ? 1 : 0, 0, d, to, dur);
    }
    else
    {
        float k = fabsf(d) < 0.03f ? 0.0f : d * 2.0f;
        if (k > 0.2f) k = 0.2f;
        if (k < -0.2f) k = -0.2f;
        *reinterpret_cast<float*>(act + 0x7C) = c->ckSpeed * (1.0f + k);
    }
}
// ---- the place of a scripted animation ----
// A copy's clip is laid where the host's one is. The engine lays a clip onto a marker of the script, by the marker's
// handle, and scripts move their markers in the game they run in: the one script of the hiding places, for example,
// stands at the locker that the player of that game got into. So the host's records carry the place itself. The class's
// apply has just put this machine's marker into the character, and the host's place goes in over it, each frame. Not
// while this machine's marker is moving: then it rides on something, a moment behind the host's one, and that is right.
//
// ClipPlace runs in slot [4], right after the class's apply, for our own AT 18 only.
static volatile long g_ckLaid = 0;
static void ClipPlace(RelayCtrl* c, uintptr_t chr, uintptr_t act, const HostAct& A)
{
    if (A.extLen < 44 || A.lenS < 48 || !ClipLaid(act) ||
        memcmp(A.S + 4 + 40, reinterpret_cast<const void*>(act + 0x44 + 40), 4))
        return; // word 10 is the clip: it has to be the same one
    float h[9];
    memcpy(h, A.E + 8, 36);
    if (!BodyFinite(h, 9, 1e4f)) return;
    float* const m = reinterpret_cast<float*>(chr + OFF_CHR_ALIGN);
    const DWORD now = GetTickCount();
    auto far2 = [](const float* a, const float* b) {
        const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
        return x * x + y * y + z * z;
    };
    if (c->laidFor != A.n)
    {
        c->laidFor = A.n;
        c->laidMs = 0;
    }
    else if (far2(m + 12, c->laidAt) > 1e-5f)
        c->laidMs = now | 1;
    memcpy(c->laidAt, m + 12, 12);
    const float d2 = far2(m + 12, h);
    if ((d2 < 0.0025f && m[8] * h[6] + m[9] * h[7] + m[10] * h[8] > 0.9995f) || (c->laidMs && d2 < 25.0f)) return;
    memcpy(m, h + 3, 12);
    memcpy(m + 8, h + 6, 12);
    memcpy(m + 12, h, 12);
    m[4] = h[7] * h[5] - h[8] * h[4];
    m[5] = h[8] * h[3] - h[6] * h[5];
    m[6] = h[6] * h[4] - h[7] * h[3]; // Y = Z x X
    InterlockedIncrement(&g_ckLaid);
    if (c->laidTold != A.n)
    {
        c->laidTold = A.n;
        float clip = 0.0f;
        memcpy(&clip, reinterpret_cast<const void*>(act + 0x44 + 40), 4);
        CevPut(CE_LAID, c->idx, 0, 0, sqrtf(d2), clip);
    }
}
// ---- out of the vents without an action ----
// The Alien leaves a vent with a clip (AT 18, whose second step takes the hidden mark off, VA 0x656BE0, on both
// machines). When the clips of that vent aren't loaded on the host, because nobody is near it, the engine sets the
// Alien down at the exit instead (VA 0x457EE0): the mark off, the agent back, placed, an idle. No action tells of that,
// and the copy would stay hidden: an Alien that this player can't see would walk about until its next clip out of a
// vent. So any action of the host's other than a clip or the vents' own ones means that it is out. The body stream says
// it too, after half a second, for a copy that was made when the host's one was already out. CopiesTick then sets it at
// the host's place (s_outMs).
//
// VA 0x78B140 __thiscall(chr, u8 in) ret 4: sets the mark (+0x2DA, +0x2D9) and hides or shows the meshes and weapons
#define RVA_SET_BACKSTAGE 0x38B140
// VA 0x7C0220 __thiscall(chr) plain ret: makes its agent work again (+0x260..+0x269), as the end of the clip does
#define RVA_AGENT_BACK 0x3C0220
static bool g_ventOk = false;
static volatile long g_ventSilent = 0, g_ventWatch = 0;
static inline bool VentType(uint8_t t)
{
    return t >= 75 && t <= 77;
}
static void VentsOut(uintptr_t chr) // in slot [4], inside its __try
{
    reinterpret_cast<tThisU>(g_base + RVA_SET_BACKSTAGE)(reinterpret_cast<void*>(chr), nullptr, 0);
    reinterpret_cast<tThisV>(g_base + RVA_AGENT_BACK)(reinterpret_cast<void*>(chr), nullptr);
}
static bool AgainType(uint8_t t)
{
    return t == 18 || t == 56 || t == 74 || t == 77 || t == 83 || t == 84 || t == 88 || t == 89;
} // the types that last: a lost one is started again
static void __fastcall Rc4(RelayCtrl* c, void*) // the apply: one copy's display tick, in place of NetChar::Tick
{
    InterlockedIncrement(&c->nTick);
    const uintptr_t nc = RcBelow(c);
    if (!nc || c->state != 1) return; // orphaned or detached: nothing is touched
    if (c->idx == COPY_PARTNER)
    {
        RcPartner(c);
        return;
    } // the partner's body, from the partner's own stream
    if (g_charsMode != 2)
    { // pass-through: the game's own tick
        __try
        {
            reinterpret_cast<tThisV>(g_base + RVA_NETCHAR_TICK)(reinterpret_cast<void*>(nc), nullptr);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            InterlockedIncrement(&c->nFault);
        }
        return;
    }
    static __declspec(thread) HostState h; // thread-local, to spare the callers' stacks 2 KB
    static __declspec(thread) BodyNow bn;
    const bool have = HostStateRead(c->idx, &h) && h.have;
    const bool body = BodyNowRead(c->idx, &bn) && bn.gen == c->gen; // there is a sample for the playback's moment
    const uintptr_t chr = c->chr;
    const GameBase b = g_base;
    __try
    {
        uintptr_t act = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_ACTION);
        if (ChrDead(chr))
        {
            RcDeadTick(chr, act);
            return;
        } // dead here (health.h): its own death plays out
        if (MeleeOn() && ReactPending(chr))
        {
            CopyReaction(c->idx, chr);
            act = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_ACTION);
        } // a reaction that the brain's tick (hBtTick) didn't bring
        if (c->grabLocal)
        {
            // Its grab of this machine's player plays out here. The host's changes wait until it ends if it is the
            // Alien's, but not if it is an android's.
            const uint8_t a0 = *reinterpret_cast<uint8_t*>(act + 0x1A);
            const bool on = a0 == c->grabLocal && c->startedOk && c->startedType == a0 &&
                            *reinterpret_cast<uint8_t*>(act + 0x19) == c->mySeq &&
                            !(*reinterpret_cast<uint8_t*>(act + 8) & 4);
            // A guard: no grab lasts 45 s. Without relay_melee IsAuthority is 0 here and nothing ends the Alien's grab:
            // then 12 s.
            const bool late = on && MsAge(c->grabMs, GetTickCount()) > (MeleeOn() ? 45000 : 12000);
            if (!on || late) GrabOver(c, chr);
            if (late) InterlockedIncrement(&g_grabTimeout);
            if (late && MeleeOn() && g_se[SE_IDLE_KIND].ok)
            {
                t_rcSelf = 1;
                reinterpret_cast<tThisV>(b + g_se[SE_IDLE_KIND].rva)(reinterpret_cast<void*>(act), nullptr);
                t_rcSelf = 0;
                act = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_ACTION);
            }
        }
        // A scene of this machine's own on the copy: a scripted animation that the mod didn't start, such as the
        // script's own CAGE animation, which animates the character directly and which the follow layer (follow.h)
        // starts here when the host's starts there. The scene places and moves the character as the host's does there,
        // so the mod stands back until it ends: the host's version of it is dropped, any other change of the host's
        // waits (at most 8 s), and no snap moves the copy (CopiesTick).
        const bool ownScene =
            *reinterpret_cast<uint8_t*>(act + 0x1A) == 18 &&
            !(c->startedOk && c->startedType == 18 && *reinterpret_cast<uint8_t*>(act + 0x19) == c->mySeq);
        if (ownScene != (c->sceneOn != 0))
        {
            const DWORD nowS = GetTickCount();
            if (ownScene)
            {
                InterlockedIncrement(&g_rcScenes);
                CevPut(CE_SCENE, c->idx, have ? h.cur.type : 0, 0, 0.0f, 0.0f);
            }
            else
                CevPut(CE_SCENE_END, c->idx, *reinterpret_cast<uint8_t*>(act + 0x1A), 0, (nowS - c->sceneMs) / 1000.0f,
                    0.0f);
            c->sceneOn = ownScene ? 1 : 0;
            c->sceneMs = nowS;
        }
        if (have && h.cur.n != c->chgDone && ownScene && (h.cur.type == 18 || GetTickCount() - h.cur.recvMs < 8000))
        {
            if (h.cur.type == 18)
            {
                c->chgDone = h.cur.n;
                c->startedOk = 0;
                InterlockedIncrement(&g_rcSceneLet);
            } // the host's own run of the same scene
            else
                InterlockedIncrement(&c->nScene);
        }
        else if (have && h.cur.n != c->chgDone && c->grabLocal &&
                 (!MeleeOn() || (c->grabLocal == 78 && MsAge(c->grabMs, GetTickCount()) < 12000) ||
                     (c->grabLocal == 66 && g_localChr && !ChrHealth(g_localChr) &&
                         MsAge(h.cur.recvMs, GetTickCount()) < 500)))
            // The grab of this player goes first. The Alien's for 12 s at most: the host's one lets the body go long
            // before the kill shows here. An android's only when this player has died in it, for half a second: the
            // player's half still waits for the android's one to say so.
            InterlockedIncrement(&g_grabHeld);
        else if (have && h.cur.n != c->chgDone)
        { // 1. The host's change is started here when the playback reaches the moment it began there.
            double due = 0.0, tnow = 0.0;
            const bool early =
                body && BodyMoment(h.cur.hostMs, &due, &tnow) && tnow < due && GetTickCount() - h.cur.recvMs < 600;
            const long ready = c->clipReadyFor;
            if (early)
                InterlockedIncrement(&c->nHold); // the copy plays the host's previous action until then
            else if (h.cur.type == 18 && ready == -h.cur.n)
            {
                c->chgDone = h.cur.n;
                InterlockedIncrement(&g_rcLate);
            } // its clip didn't load in time: dropped
            else if (h.cur.type == 18 && ready != h.cur.n)
                InterlockedIncrement(&c->nWait); // its clip is streaming in: the copy goes on with what it does
            else
            {
                if (c->covType && !CoverType(h.cur.type))
                { // the host's NPC has left cover: so does the copy, and its claim is given back
                    // chr+0x2C8: the locomotion's running flags
                    if (CoverType(*reinterpret_cast<uint8_t*>(act + 0x1A)))
                        memset(reinterpret_cast<void*>(chr + 0x2C8), 0, 4);
                    CoverRelease(chr);
                    c->covType = 0;
                }
                if (c->grabLocal && MeleeOn())
                {
                    // The host's next action for it (it was shot, was stunned, or let go) ends its grab of this player.
                    // The player's half sees that at its next step.
                    CevPut(CE_GRAB_END, c->idx, c->grabLocal, h.cur.type, MsAge(c->grabMs, GetTickCount()) / 1000.0f,
                        1.0f);
                    c->grabLocal = 0;
                    c->grabTold = 1;
                }
                if (g_ventOk && *reinterpret_cast<const uint8_t*>(chr + 0x2DA) && h.cur.type != 18 &&
                    !VentType(h.cur.type))
                {
                    VentsOut(chr);
                    InterlockedIncrement(&g_ventSilent);
                } // out of the vents without a clip (see above)
                const bool st = RunChange(c, chr, act, h.cur);
                c->chgDone = h.cur.n;
                act = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_ACTION);
                c->startedOk = st ? 1 : 0;
                // The type that is on now, which may differ from the host's: AT 2 can start an idle, AT 75 and 76 start
                // AT 77.
                c->startedType = st ? *reinterpret_cast<uint8_t*>(act + 0x1A) : h.cur.type;
                c->mySeq = *reinterpret_cast<uint8_t*>(act + 0x19);
                c->ckMs = 0;
                c->ckLate = 0;
                c->ckSpeed = 1.0f;
                if (st && c->startedType == 18)
                {
                    const float v = *reinterpret_cast<const float*>(act + 0x7C);
                    if (v > 0.0f && v < 20.0f) c->ckSpeed = v;
                }
                c->startedVt = (uint32_t)(*reinterpret_cast<uintptr_t*>(act) - b);
                if (st)
                {
                    InterlockedIncrement(&g_rcStarts[h.cur.type]);
                    // Refused at its start (AT 18 with its clip missing or not loaded: the start sets act+8 |= 6): the
                    // copy must not be left standing in it.
                    if (*reinterpret_cast<uint8_t*>(act + 0x1A) == 18 && (*reinterpret_cast<uint8_t*>(act + 8) & 4) &&
                        g_se[SE_IDLE_KIND].ok)
                    {
                        InterlockedIncrement(&g_rcRefused);
                        g_rcRefusedType = 18;
                        t_rcSelf = 1;
                        reinterpret_cast<tThisV>(b + g_se[SE_IDLE_KIND].rva)(reinterpret_cast<void*>(act), nullptr);
                        t_rcSelf = 0;
                        act = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_ACTION);
                        c->startedOk = 0;
                    }
                }
            }
        }
        { // hidden here although the body stream says that the host's one is out
            const uint8_t a1 = *reinterpret_cast<const uint8_t*>(act + 0x1A);
            const DWORD nv = GetTickCount();
            if (!g_ventOk || !body || !*reinterpret_cast<const uint8_t*>(chr + 0x2DA) || (bn.s.flags & BF_BACKSTAGE) ||
                bn.s.type == 18 || VentType(bn.s.type) || a1 == 18)
                c->ventMs = 0;
            else if (!c->ventMs)
                c->ventMs = nv | 1;
            else if (MsAge(c->ventMs, nv) >= 500)
            {
                c->ventMs = 0;
                VentsOut(chr);
                InterlockedIncrement(&g_ventWatch);
                if (VentType(a1) && g_se[SE_IDLE_KIND].ok)
                { // still in the idle of the vents: a normal idle instead
                    t_rcSelf = 1;
                    reinterpret_cast<tThisV>(b + g_se[SE_IDLE_KIND].rva)(reinterpret_cast<void*>(act), nullptr);
                    t_rcSelf = 0;
                    act = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_ACTION);
                    c->startedOk = 0;
                }
            }
        }
        const uintptr_t avt = *reinterpret_cast<uintptr_t*>(act);
        const uint8_t aty = *reinterpret_cast<uint8_t*>(act + 0x1A);
        if (c->covType && !CoverType(aty))
        {
            CoverRelease(chr);
            c->covType = 0;
        } // its cover has ended here: the claim is given back
        // The host's action that the copy plays: the one started last (the latest change, or the one before it while
        // the latest waits).
        const HostAct* A = !have                                  ? nullptr
                           : h.cur.n == c->chgDone                ? &h.cur
                           : (h.prev.n && h.prev.n == c->chgDone) ? &h.prev
                                                                  : nullptr;
        const bool ours =
            A && c->startedOk && aty == c->startedType && *reinterpret_cast<uint8_t*>(act + 0x19) == c->mySeq;
        // The half of a pair that the engine's own reaction started here (CopyReaction): that is no loss.
        const bool half = c->reOn && aty == c->reType && *reinterpret_cast<uint8_t*>(act + 0x19) == c->reSeq;
        if (A && c->startedOk && !ours && !half && c->lostFor != c->chgDone)
        { // the action started for the host is gone: something here replaced it
            c->lostFor = c->chgDone;
            InterlockedIncrement(&c->nLost);
            CevPut(CE_LOST, c->idx, c->startedType, aty, 0.0f, 0.0f);
        }
        // If the host is still in it (the body stream says so), it is started again: after 0.7 s, at most 3 times.
        if (A == &h.cur && c->startedOk && !ours && !half && !ownScene && !c->grabLocal && body &&
            bn.s.type == h.cur.type && bn.s.seq == h.cur.seq && AgainType(h.cur.type))
        {
            const DWORD nl = GetTickCount();
            if (c->lostTry != h.cur.n)
            {
                c->lostTry = h.cur.n;
                c->lostN = 0;
                c->lostMs = nl | 1;
            }
            else if (c->lostN < 3 && MsAge(c->lostMs, nl) >= 700)
            {
                c->lostN++;
                c->lostMs = nl | 1;
                c->chgDone = h.cur.n - 1;
                c->startedOk = 0;
                c->lostFor = 0;
                InterlockedIncrement(&g_rcAgain); // the next tick starts it
                CevPut(CE_AGAIN, c->idx, h.cur.type, aty, (float)c->lostN, 0.0f);
            }
        }
        // 2a. The facing at this moment. Not during its grab of this player: the pair turns both. In a vent CopiesTick
        // writes it. A scripted animation turns the character itself; in the host's own clip the facing is corrected
        // when it is more than 8 degrees off, or when the clip was just moved in time.
        if (body && !c->grabLocal && !(MeleeOn() && PairType(aty)) && !(bn.s.flags & BF_BACKSTAGE))
        { // a pair with somebody else in it turns its two itself too
            float& yw = *reinterpret_cast<float*>(chr + OFF_CHR_YAW);
            if (aty != 18)
            {
                yw = bn.s.yaw;
                InterlockedIncrement(&c->nFaced);
            }
            else if (ours && c->ckMs)
            {
                const float dy = remainderf(bn.s.yaw - yw, 6.2831853f);
                if (c->ckLate && MsAge(c->ckLate, GetTickCount()) < 1500)
                    yw = bn.s.yaw;
                else if (fabsf(dy) > 0.15f)
                    yw = remainderf(yw + dy * 0.2f, 6.2831853f);
            }
        }
        // 2b. The walk types: the locomotion record that their start, update and apply read. The host's present one
        // from the stream, else the one that came with the change.
        if (ours && (aty == 55 || aty == 56 || aty == 57 || aty == 59))
        {
            const uintptr_t nav = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_NAV);
            if (body && (bn.s.flags & BF_NAV) && nav >= 0x10000)
            {
                memcpy(reinterpret_cast<void*>(nav + 0x18), bn.s.nav, 12);
                memcpy(reinterpret_cast<void*>(nav + 0x184), &bn.s.nav[3], 4);
            }
            else
                FeedNav(chr, *A);
        }
        // 2c. The input of the primary action. For the walk cycle the host's P at this moment (from the stream); else
        // the host's last P where the class takes one (the human idle, the walk cycle). Any other class with a pull,
        // and any action the engine started here, uses its own pull.
        const bool cycLive = ours && avt == b + RVA_VT_LOCO_CYCLE && body && (bn.s.flags & BF_CYCLE);
        bool cycFed = false;
        const uintptr_t pull = *reinterpret_cast<uintptr_t*>(avt + 0x0C);
        if (c->covType && CoverType(aty) && pull == b + RVA_COVER_PULL)
            CoverHoldPull(chr, act); // the host's side, not one chosen from this machine's view
        else if (pull != b + RVA_PULL_NOP)
        {
            uint8_t* P = *reinterpret_cast<uint8_t**>(act + 0x10);
            if (cycLive && P && P[0] == BODY_CYCP + 4)
            {
                memcpy(P + 4, bn.s.P, BODY_CYCP);
                cycFed = true;
                InterlockedIncrement(&c->nCycLive);
            }
            else if (ours && A->type == aty && (avt == b + RVA_VT_HUMAN_IDLE || avt == b + RVA_VT_LOCO_CYCLE) && P &&
                     A->lenP > 2 && P[0] == A->lenP)
            {
                memcpy(P + 2, A->P + 2, A->lenP - 2);
                if (avt == b + RVA_VT_HUMAN_IDLE)
                { // the idle's own pull also sets "finished" (act+8 bit 2) from its stage (+0x96 = P[2])
                    uint8_t& f = *reinterpret_cast<uint8_t*>(act + 8);
                    f = (uint8_t)(P[2] != 1 ? (f | 4) : (f & ~4));
                }
            }
            else
                Vcall(act, 3);
        }
        if (c->covType && aty == 38 && A && A->type == 38 && A->extLen >= 20)
        { // 2c'. In cover: the host's side, once it has differed for 0.3 s.
            uint32_t want = 0;
            memcpy(&want, A->E + 4, 4);
            const uint32_t side = *reinterpret_cast<uint32_t*>(act + 0x50);
            const uint8_t swap = *reinterpret_cast<uint8_t*>(act + 0x54);
            const DWORD nowC = GetTickCount();
            if (side == want || swap)
                c->covSideMs = 0;
            else if (!c->covSideMs)
                c->covSideMs = nowC | 1;
            else if (MsAge(c->covSideMs, nowC) >= 300)
            {
                c->covSideMs = 0;
                CoverSwapSide(chr, act, want);
            }
        }
        // 2d. The hands, the stance and the raised weapon as the host's at this moment (hands.h); its aim point, for
        // step 3.
        const float* aimNow = HandsApply(c, chr, body ? &bn.s : nullptr);
        // 3. The secondary actions: the host's P where the category holds the same type (or another look-at, whose P is
        // the same block). Otherwise their own pull, and always for the second object of a category.
        for (int k = 0; k < 6; k++)
        {
            const uintptr_t s0 = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_SECONDARY + k * 8);
            if (!s0) continue;
            const uintptr_t s1 = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_SECONDARY + 4 + k * 8);
            const uint16_t st = *reinterpret_cast<uint16_t*>(s0 + 0x1E);
            bool wrote = false;
            if (have && h.sec[k].have &&
                (h.sec[k].type16 == st ||
                    (st >= 0x0F && st <= 0x12 && h.sec[k].type16 >= 0x0F && h.sec[k].type16 <= 0x12)))
            {
                uint8_t* sp = *reinterpret_cast<uint8_t**>(s0 + 0x10);
                const uint8_t pl = h.sec[k].data[0]; // the length of its P block (a change's record holds P, then S)
                if (sp && pl > 2 && pl <= h.sec[k].len && sp[0] == pl)
                {
                    memcpy(sp + 2, h.sec[k].data + 2, pl - 2);
                    wrote = true;
                    if (h.sec[k].type16 == 0x0B && h.sec[k].extLen >= 12)
                        memcpy(reinterpret_cast<void*>(s0 + 0x20), h.sec[k].data + h.sec[k].len, 12);
                }
            }
            if (!wrote) Vcall(s0, 3);
            // This frame's aim point, from the body stream (see 2d).
            if (k == 3 && aimNow && st == 0x0B) memcpy(reinterpret_cast<void*>(s0 + 0x20), aimNow, 12);
            if (s1) Vcall(s1, 3);
        }
        if (ours && aty == 18) ClipClock(c, act, *A); // its clip in step with the host's
        const bool grab78 = ours && aty == 78 && !(MeleeOn() && c->grabLocal);
        if (grab78 && A->lenP >= 8)
        { // 3b. The Alien's grab of somebody else: its P tells whether the host's one has its victim.
            uint8_t* P = *reinterpret_cast<uint8_t**>(act + 0x10);
            if (P && P[0] == A->lenP) memcpy(P + 2, A->P + 2, A->lenP - 2);
        }
        // 3c. The host decides which of its animations the Alien's kill uses and whether it only swipes; by itself each
        // machine would draw its own one, and the two players would see two different kills. A grab that begins right
        // at its victim, and any grab of this machine's own player, goes on to the hold by itself here, so it waits for
        // the host's choice: at most 0.4 s for this player, 1.5 s for somebody else (the host's is as far by then).
        bool waits = false;
        t_grabRow = 0;
        if (ours && aty == 78 && A && A->type == 78 && MeleeOn())
        {
            const uint32_t step = *reinterpret_cast<const uint32_t*>(act + 0xE0);
            if (A->extLen >= 12 && A->E[5])
            {
                t_grabRow = A->E[5];
                memcpy(&t_grabYaw, A->E + 8, 4);
            }
            else if (step == 1)
            {
                const DWORD now = GetTickCount();
                if (!c->grabWait) c->grabWait = now | 1;
                waits = MsAge(c->grabWait, now) < (c->grabLocal ? 400 : 1500);
                InterlockedIncrement(waits ? &g_grabRowWaits : &g_grabRowAlone);
            }
            const uintptr_t mm = *reinterpret_cast<const uintptr_t*>(chr + 0x4234),
                            d = t_grabRow ? AttackDesc(chr, t_grabRow - 1u) : 0;
            if (d && c->grabLocal && step == 1 && mm >= 0x10000)
            {
                uint32_t* const lvl = reinterpret_cast<uint32_t*>(mm + 0x74);
                const bool swipe = !*reinterpret_cast<const int*>(d + 8);
                if (swipe != (*lvl > 1)) *lvl = swipe ? 2 : 1;
            } // the start of the hold asks this level: above 1 it only swipes
        }
        // 4. The class's own apply (the walk cycle's, VA 0x66D4B0, takes its speeds from P and the heading and hands
        // them to the motion component).
        if (!waits) Vcall(act, 8);
        t_grabRow = 0;
        if (grab78 && *reinterpret_cast<const uint8_t*>(act + 0x1A) == 78 &&
            *reinterpret_cast<const uint32_t*>(act + 0xE0) == 5)
        {
            // It has its victim here too. That is step 5, which leaves the way of the two to positions from the
            // network, and a pair gets none of those. Step 2, the deciding machine's, carries the two along the clip's
            // own motion instead.
            *reinterpret_cast<uint32_t*>(act + 0xE0) = 2;
            InterlockedIncrement(&g_grabTook);
        }
        // 4b. the host's blend at this moment
        if (cycFed) memcpy(reinterpret_cast<void*>(act + 0x64), bn.s.blend, 16);
        if (ours && aty == 18 && !waits && *reinterpret_cast<const uint8_t*>(act + 0x1A) == 18 &&
            *reinterpret_cast<const uint8_t*>(act + 0x19) == c->mySeq)
            ClipPlace(c, chr, act, *A); // 4c. its clip laid where the host's is
        for (int k = 0; k < 6; k++)
        { // 5. The applies of the secondary actions.
            const uintptr_t s0 = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_SECONDARY + k * 8);
            if (!s0) continue;
            Vcall(s0, 8);
            const uintptr_t s1 = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_SECONDARY + 4 + k * 8);
            if (s1) Vcall(s1, 8);
        }
        if (g_se[SE_DISPATCH].ok) HandsDispatch(c, chr, body ? &bn.s : nullptr); // 6. the dispatcher (hands.h)
        // 7. Nothing is sent (the game's own senders are stubs).
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        t_rcSelf = 0;
        InterlockedIncrement(&c->nFault);
        InterlockedIncrement(&g_rcFaults);
    }
}
static bool RcAttach(int i, uintptr_t chr, long gen) // EngineTick only, after this frame's slots [4] and [5]
{
    RelayCtrl* c = &g_rc[i];
    if (c->state == 1) return c->chr == chr && c->gen == gen;
    if (c->state == 2) return false; // orphaned: free again only for a new occupant (CopiesTick resets it then)
    __try
    {
        if (*reinterpret_cast<uint32_t*>(chr + OFF_CTRL_COUNT) != 1) return false; // it has to hold the NetChar alone
        const uintptr_t nc = *reinterpret_cast<uintptr_t*>(chr + OFF_CTRL_SLOT0);
        if (nc < 0x10000 || *reinterpret_cast<uintptr_t*>(nc) != g_base + RVA_VT_NETCHAR ||
            *reinterpret_cast<uintptr_t*>(nc + 8) != chr)
            return false;
        c->vt = g_rcVt;
        c->pool = *reinterpret_cast<uintptr_t*>(nc + 4);
        c->chr = chr;
        memset(c->zero, 0, sizeof(c->zero));
        c->nc = nc;
        c->idx = i;
        c->gen = gen;
        c->lsn.vt = g_lsVt;
        c->lsn.owner = c;
        c->chgDone = 0;
        c->mySeq = 0xFF;
        c->startedOk = 0;
        c->clipReadyFor = 0;
        c->lostFor = 0;
        c->covType = 0;
        c->covSideMs = 0;
        c->grabLocal = 0;
        c->pMoving = 0;
        c->pCrouch = 0;
        c->pRestart = 0;
        c->pSwitchMs = 0;
        c->pClipKey = 0;
        c->pSeenKey = 0;
        c->pReadyKey = 0;
        c->pFailKey = 0;
        c->pSeenMs = 0;
        c->pClipTries = 0;
        c->pClipFlags = 0;
        c->pHold = 0;
        c->pDoneKey = 0;
        c->pHoldMs = 0;
        c->sceneOn = 0;
        c->sceneMs = 0;
        c->nScene = 0;
        c->grabTold = 0;
        c->reOn = 0;
        c->reType = 0;
        c->reSeq = 0;
        c->reMs = 0;
        c->grabMs = 0;
        c->ckSpeed = 1.0f;
        c->ckMs = 0;
        c->ckLate = 0;
        c->lostTry = 0;
        c->lostN = 0;
        c->lostMs = 0;
        c->ventMs = 0;
        c->laidMs = 0;
        c->laidFor = 0;
        c->laidTold = 0;
        // Does what the engine's push (VA 0x77A520) does, without its call on the old top (NetChar's slot [2] is a
        // plain ret). The pointer is stored before the count.
        *reinterpret_cast<uintptr_t*>(chr + OFF_CTRL_SLOT1) = reinterpret_cast<uintptr_t>(c);
        MemoryBarrier();
        *reinterpret_cast<uint32_t*>(chr + OFF_CTRL_COUNT) = 2;
        c->state = 1;
        InterlockedIncrement(&g_rcAttached);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}
static tPoolRel oNcPoolRel = nullptr;
// VA 0x7DE700: the only place where NetChars are freed, so our controller is taken off there first.
static void __fastcall hNcPoolRel(void* pool, void* edx, void* nc)
{
    __try
    {
        const uintptr_t chr = *reinterpret_cast<uintptr_t*>(reinterpret_cast<uintptr_t>(nc) + 8);
        for (int i = 0; i < COPY_MAX; i++)
            if (g_rc[i].state == 1 && g_rc[i].chr == chr)
            {
                RcDetach(&g_rc[i]);
                InterlockedIncrement(&g_rcPoolDetach);
            }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    oNcPoolRel(pool, edx, nc);
}

// ---- EngineTick's part (engine thread, every frame): attaching and detaching, the clips, the position ----
#define RVA_AGENT_ARRAY 0x1307A48 // VA 0x1707A48: 18 slots of 0xB0 bytes (+0 Character*, +0xC the agent)
#define RVA_AGENT_TELEPORT 0x3ECCA0 // VA 0x7ECCA0 __thiscall(slot, const float pos[3]) ret 4
typedef void(__fastcall* tAgentTeleport)(void* slot, void* edx, const float* pos);
// Corrections of a copy's place: snaps, snaps without a body sample, no agent slot found, writes in the vents,
// teleports of the host's followed here
static volatile long g_snapCount = 0, g_snapNoBody = 0, g_snapNoSlot = 0, g_backstageWrites = 0, g_tpApplied = 0;
static volatile long g_ventDiffer = 0; // frames in which a copy's "in the vents" byte differed from the host's
static uintptr_t AgentSlotOf(uintptr_t chr)
{
    for (int i = 0; i < 18; i++)
    {
        const uintptr_t sl = g_base + RVA_AGENT_ARRAY + i * 0xB0;
        uintptr_t c = 0;
        if (SafeRead(sl, &c) && c == chr) return sl;
    }
    return 0;
}
static bool g_teleportOk = false;
static bool ClipOwnerLive(int owner, long gen)
{
    return owner >= 0 && owner < COPY_MAX && g_copy[owner].chr && g_copy[owner].gen == gen;
}
// ---- held at the host's place ----
// While a character's nav object *(chr+0x42A8) has no polygon under it (+0x1C4 == 0, and its state, +8, isn't 5), the
// engine puts the character at that object's point (+0x138) each frame (update1, VA 0x7C67B0, after a try to find a
// polygon within 2 m, VA 0x44B350, which partner.h hooks). Neither a push of its agent nor a teleport of it holds then.
// So such a copy is led by that point: it is at the host's place, and what lies between fades out over 0.2 s. A copy
// that something blocks here (a door shut on this machine, the lid of a vent) is led in the same way. Otherwise it
// would walk against it until it is 2.5 m behind, and then jump through.
#define OFF_CHR_INSTEP 0x2FA // u8: its physics body is where the character is
// u8: outside the vents, put the body where the character is, not where it was last (the engine's own placing, VA
// 0x7C2710, sets this together with the one above)
#define OFF_CHR_PLACED 0x2FF
// The ground speed in m/s, smoothed (VA 0x78B430); a character's sounds follow it. The placing of a hidden Alien's body
// sets it to 0 each frame, which would mute the sound of its crawling; passby.h puts the host's speed (g_ventSpd) in
// right behind that.
#define OFF_CHR_SPEED 0x184
static volatile float g_ventSpd[COPY_NPCS]; // the speed of a hidden Alien on the host
#define NAV_STATE 0x08
#define NAV_POINT 0x138
#define NAV_RESCUE 0x174
#define NAV_POLY 0x1C4
// Set by CopiesTick: the nav object of a copy that is held, or was just placed, at the host's place. The hook in
// partner.h (hNavReacq) undoes a found polygon that would move it too far, or any at all with g_cpNavForce.
static volatile uintptr_t g_cpNav[COPY_MAX];
static volatile bool g_cpNavForce[COPY_MAX], g_cpNavAny = false;
static volatile long g_cpHeld = 0, g_cpGhosts = 0, g_cpStandSnaps = 0, g_cpVentOut = 0;
struct CopyHold
{
    float off[3], blockT;
    DWORD ghostMs;
    bool held;
};
static bool RideHolds(int i); // ride.h: it is kept on this player's moving floor
// For a character placed at `at`: its nav object's point goes there too, and its polygon is to be found anew. Inside
// the caller's __try.
static void NavPlace(uintptr_t nav, const float* at)
{
    if (nav < 0x10000 || *reinterpret_cast<const uint32_t*>(nav + NAV_STATE) == 5) return;
    memcpy(reinterpret_cast<void*>(nav + NAV_POINT), at, 12);
    memcpy(reinterpret_cast<void*>(nav + NAV_RESCUE), at, 12);
    *reinterpret_cast<uint32_t*>(nav + NAV_POLY) = 0;
}
// How far the copies are from the host's places, for the log line every 30 s: the sum, the worst, the count, how many
// over 1 m, and whose the worst is.
static volatile float g_cpErrSum = 0.0f, g_cpErrMax = 0.0f;
static volatile long g_cpErrN = 0, g_cpErrBig = 0;
static volatile int g_cpErrWho = -1;
static void CopiesTick() // engine thread (EngineTick)
{
    static DWORD s_snapMs[COPY_MAX], s_behindMs[COPY_MAX];
    static float s_prevPos[COPY_MAX][3];
    static double s_prevT[COPY_MAX]; // with s_prevPos: the copy's own ground speed, for the "behind" events
    static uint8_t s_tps[COPY_MAX];
    static long s_tpsGen[COPY_MAX]; // with s_tps: the host's teleports of it that were seen here
    static CopyHold s_h[COPY_MAX];
    static DWORD s_outMs[COPY_MAX];
    bool navAny = false;
    // This machine's world stands still (its menu, the window of a save or a movie, the game over): the engine moves
    // nobody, so the copies are set to the host's places in small steps. Otherwise they would fall 2.5 m behind each
    // time, and slide when the menu closes.
    const bool stands = WorldStands();
    const DWORD now = GetTickCount();
    const double tNow = NowSec();
    for (int i = 0; i < COPY_NPCS; i++)
    { // the partner's body has its own: PartnerBodyTick
        g_cpNavForce[i] = false;
        RelayCtrl& c = g_rc[i];
        const Copy& cp = g_copy[i];
        const uintptr_t chr = cp.chr;
        const long gen = cp.gen;
        // Detaches a controller whose copy was let go or whose entry has a new occupant, and frees an orphaned entry
        // for a new occupant.
        if (c.state == 1 && (!chr || c.chr != chr || c.gen != gen || !g_charsMode)) RcDetach(&c);
        if (c.state == 2 && (!chr || c.gen != gen)) c.state = 0;
        if (c.state == 1)
        {
            bool ok = false;
            __try
            {
                ok = RcBelow(&c) != 0;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
            }
            if (!ok && InterlockedCompareExchange(&c.state, 2, 1) == 1) InterlockedIncrement(&g_rcOrphaned);
        }
        if (!chr || !g_charsMode)
        {
            g_cpNav[i] = 0;
            continue;
        }
        if (c.state == 0)
        {
            s_snapMs[i] = 0;
            s_prevT[i] = 0.0;
            s_outMs[i] = 0;
            g_cpNav[i] = 0;
            memset(&s_h[i], 0, sizeof(CopyHold));
            if (!RcAttach(i, chr, gen)) continue;
        }
        if (c.state != 1) continue;
        if (ChrDead(chr))
        {
            g_cpNav[i] = 0;
            continue;
        } // dead here (health.h): the host's place isn't written, its own death plays out
        static HostState h; // only the engine thread uses it
        if (!HostStateRead(i, &h) || !h.have) continue;
        // Its clip: a change of the host's to AT 18 waits here until its clip is loaded, at most 2 s (a looping one
        // however long).
        unsigned pset = 0, pclip = 0, cset = 0, cclip = 0;
        if (h.cur.type == 18 && h.cur.lenS >= 0x60)
        {
            uint32_t req[22];
            memcpy(req, h.cur.S + 4, sizeof(req));
            pset = req[9];
            pclip = req[10];
            if (h.cur.n != c.chgDone && c.clipReadyFor != h.cur.n && c.clipReadyFor != -h.cur.n)
            {
                ClipTake(i, gen, pset, pclip);
                const int ld = AnimLoaded(pset, pclip);
                if (ld != 0)
                    c.clipReadyFor = h.cur.n; // loaded, or not known: start it
                else if (MsAge(h.cur.recvMs, now) > 2000 && (int)req[13] >= 0)
                    c.clipReadyFor = -h.cur.n; // it plays once and is 2 s late: dropped
            }
        }
        { // the clip it plays, if the change started last was a scripted animation
            const HostAct* A = c.chgDone == h.cur.n ? &h.cur : (h.prev.n && c.chgDone == h.prev.n) ? &h.prev : nullptr;
            if (c.startedOk && c.startedType == 18 && A && A->type == 18 && A->lenS >= 0x60)
            {
                memcpy(&cset, A->S + 4 + 9 * 4, 4);
                memcpy(&cclip, A->S + 4 + 10 * 4, 4);
            }
        }
        ClipKeep(i, gen, pset, pclip, cset, cclip, now);
        // Its place: the body stream's at this moment of the playback, else the one in the host's newest record. Hidden
        // in a vent, it is written. In sight, the agent's step closes small errors (body.h) and a snap closes a big
        // one.
        __try
        {
            BodyNow bn;
            const bool body = BodyNowRead(i, &bn) && bn.gen == gen;
            const float* tp = body ? bn.s.pos : h.pos;
            const float tyaw = body ? bn.s.yaw : h.yaw;
            const uint8_t bs = *reinterpret_cast<uint8_t*>(chr + 0x2DA);
            float* p3 = reinterpret_cast<float*>(chr + OFF_CHR_POS);
            {
                // The vents, as this player hears them. The sound of a copy in the vents (PLAY /
                // STOP_ALIEN_BACKSTAGE_3D, 3D at the copy) follows this byte (VA 0x784420); the host's vent actions set
                // it (AT 77's start) and its clips out of the vents clear it. Each change is logged with the distance
                // from this player, and the frames in which it differs from the host's own (the body stream's flag) are
                // counted.
                static uint8_t s_bsPrev[COPY_MAX];
                static long s_bsGen[COPY_MAX];
                const int hostBs = body ? ((bn.s.flags & BF_BACKSTAGE) ? 1 : 0) : 2;
                if (s_bsGen[i] != gen)
                {
                    s_bsGen[i] = gen;
                    s_bsPrev[i] = bs;
                }
                else if (bs != s_bsPrev[i])
                {
                    s_bsPrev[i] = bs;
                    float d = -1.0f;
                    const uintptr_t me = g_localChr;
                    if (me)
                    {
                        const float* mp = reinterpret_cast<const float*>(me + OFF_CHR_POS);
                        const float vx = mp[0] - p3[0], vy = mp[1] - p3[1], vz = mp[2] - p3[2];
                        d = sqrtf(vx * vx + vy * vy + vz * vz);
                    }
                    CevPut(CE_VENT, i, bs ? 1 : 0, (uint8_t)hostBs, d, 0.0f);
                    if (!bs)
                    {
                        s_outMs[i] = now | 1; // out of the vents: set at the host's place at once (below)
                        if (*reinterpret_cast<uint8_t*>(chr + OFF_CHR_INSTEP))
                            *reinterpret_cast<uint8_t*>(chr + OFF_CHR_PLACED) = 0;
                    } // the body is there already: no need to place it
                }
                if (hostBs != 2 && hostBs != (bs ? 1 : 0)) InterlockedIncrement(&g_ventDiffer);
            }
            const uintptr_t act = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_ACTION);
            const uint8_t aty = act ? *reinterpret_cast<uint8_t*>(act + 0x1A) : 0;
            const bool clip = aty == 18; // a scripted animation places it (root motion, alignment)
            const uintptr_t nav = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_NAV);
            const bool navOk = nav >= 0x10000 && *reinterpret_cast<const uint32_t*>(nav + NAV_STATE) != 5;
            CopyHold& H = s_h[i];
            // A grab and its end, of this player or of anyone here: the pair places its two against each other, so
            // nothing of the host's place is written then. A teleport of the host's meanwhile counts as seen; what is
            // left afterwards closes as after any clip.
            const bool pair = c.grabLocal || (MeleeOn() && !bs && PairType(aty));
            if (bs || pair || clip || !body || !navOk)
            {
                H.held = false;
                H.ghostMs = 0;
                H.blockT = 0.0f;
                g_cpNav[i] = 0;
            } // not led: in the vents, in a grab, in a clip, or its place isn't known
            if (pair)
            {
                s_prevT[i] = 0.0;
                if (body)
                {
                    s_tpsGen[i] = gen;
                    s_tps[i] = bn.s.tps;
                }
            } // the pair places it: no snap may take the Alien out of its own grab
            else if (bs)
            { // hidden in the vents
                // Its physics body has to go with it. The agent's step (VA 0x7F6CB0) sets a hidden Alien's body to
                // chr+0x70 unless chr+0x2FA says that it is there already (set after each physics step; the engine's
                // own placing, VA 0x7C2710, clears it). Without clearing it here the body would stay where the Alien
                // spawned, sink through every floor that isn't loaded and fall out of the world (worldedge.h).
                p3[0] = tp[0];
                p3[1] = tp[1];
                p3[2] = tp[2];
                *reinterpret_cast<float*>(chr + OFF_CHR_YAW) = tyaw;
                *reinterpret_cast<uint8_t*>(chr + OFF_CHR_INSTEP) = 0;
                *reinterpret_cast<uint8_t*>(chr + OFF_CHR_PLACED) = 1; // its clip out may unhide it before that step
                static double s_ventT[COPY_NPCS];
                const double vdt = tNow - s_ventT[i];
                s_ventT[i] = tNow;
                const float sp = body ? bn.s.spd : 0.0f, was = g_ventSpd[i];
                // Smoothed as the game smooths a character's own speed (OFF_CHR_SPEED).
                g_ventSpd[i] = vdt > 0.0 && vdt < 0.25 ? was + (sp - was) * (float)(vdt * 3.0) : sp;
                InterlockedIncrement(&g_backstageWrites);
            }
            else
            {
                if (!clip) *reinterpret_cast<float*>(chr + OFF_CHR_YAW) = tyaw;
                const float dx = tp[0] - p3[0], dy = tp[1] - p3[1], dz = tp[2] - p3[2], e = sqrtf(dx * dx + dz * dz);
                // Standing still, both here and on the host at this moment, a smaller error shows already, and a snap
                // shows less than a long slide. Walking, or about to (the host's walk has started while its change
                // waits for its moment), the pull and the walk close it.
                const uint8_t ht = body ? bn.s.type : 0;
                const bool standing = (aty == 1 || aty == 2 || aty == 83) && (!body || ht == 1 || ht == 2 || ht == 83);
                // In the host's clip and in time with it (ClipClock): 1.5 m. If the clip was just moved in time: 0.4 m,
                // because its root motion skipped that part. While this machine's world stands still: 0.3 m, four times
                // a second.
                const bool synced = clip && c.ckMs && MsAge(c.ckMs, now) < 1000,
                           moved = synced && c.ckLate && MsAge(c.ckLate, now) < 1500;
                const float lim = stands     ? 0.3f
                                  : moved    ? 0.4f
                                  : synced   ? 1.5f
                                  : clip     ? 4.0f
                                  : standing ? 0.75f
                                  : body     ? 2.5f
                                             : 2.0f;
                const DWORD every = stands || moved ? 250u : 1000u;
                // A copy more than 1 m behind is logged, at most once a second: how far, its own speed and the host's.
                float mySpd = 0.0f, fdt = 0.0f;
                if (s_prevT[i] > 0.0 && tNow - s_prevT[i] > 0.001)
                {
                    fdt = (float)(tNow - s_prevT[i]);
                    if (fdt > 0.1f) fdt = 0.1f;
                    const float mx = p3[0] - s_prevPos[i][0], mz = p3[2] - s_prevPos[i][2];
                    mySpd = sqrtf(mx * mx + mz * mz) / (float)(tNow - s_prevT[i]);
                }
                s_prevPos[i][0] = p3[0];
                s_prevPos[i][1] = p3[1];
                s_prevPos[i][2] = p3[2];
                s_prevT[i] = tNow;
                if (body && !stands && e < 50.0f)
                {
                    g_cpErrSum = g_cpErrSum + e;
                    InterlockedIncrement(&g_cpErrN);
                    if (e > 1.0f) InterlockedIncrement(&g_cpErrBig);
                    if (e > g_cpErrMax)
                    {
                        g_cpErrMax = e;
                        g_cpErrWho = i;
                    }
                }
                if (body && !clip && !stands && e > 1.0f && now - s_behindMs[i] >= 1000)
                {
                    s_behindMs[i] = now;
                    CevPut(CE_BEHIND, i, aty, ht, e, mySpd, bn.s.spd);
                }
                // The host teleported it (its teleport count changed at this moment of the playback): it goes there at
                // once.
                bool tele = false;
                if (body)
                {
                    if (s_tpsGen[i] != gen)
                    {
                        s_tpsGen[i] = gen;
                        s_tps[i] = bn.s.tps;
                    }
                    else if (bn.s.tps != s_tps[i])
                    {
                        s_tps[i] = bn.s.tps;
                        tele = true;
                    }
                }
                // A scene of this machine's own plays on it (see Rc4) and places it: neither the host's teleport nor a
                // snap moves it then.
                const bool ownScene = clip && !(c.startedOk && c.startedType == 18 && act &&
                                                  *reinterpret_cast<uint8_t*>(act + 0x19) == c.mySeq);
                // Out of the vents: it goes to the place in the host's first sample outside them (its body was hidden
                // far below or above).
                if (s_outMs[i] && body && !(bn.s.flags & BF_BACKSTAGE))
                {
                    s_outMs[i] = 0;
                    if (!ownScene)
                    {
                        tele = true;
                        InterlockedIncrement(&g_cpVentOut);
                    }
                }
                else if (s_outMs[i] && MsAge(s_outMs[i], now) > 3000)
                    s_outMs[i] = 0;
                // Blocked here (asked to move, at most a third of the host's speed, more than half a metre off, for
                // 0.35 s): it is led past the obstacle, for at least 0.6 s and until it is at the host's place.
                if (body && navOk && !clip && !stands && fdt > 0.0f)
                {
                    if (!H.ghostMs && bn.s.spd > 0.6f && e > 0.5f && mySpd < 0.3f * bn.s.spd)
                    {
                        H.blockT += fdt;
                        if (H.blockT > 0.35f)
                        {
                            H.blockT = 0.0f;
                            H.ghostMs = now | 1;
                            InterlockedIncrement(&g_cpGhosts);
                            CevPut(CE_GHOST, i, aty, ht, e, p3[0], p3[2]);
                        }
                    }
                    else
                        H.blockT = 0.0f;
                }
                if (H.ghostMs || (body && navOk && !clip && RideHolds(i)))
                    *reinterpret_cast<uint32_t*>(nav + NAV_POLY) = 0;
                // Held by the point of its nav object. Not while the world stands still: update1 doesn't run then, and
                // the snaps place it.
                const bool held =
                    body && navOk && !clip && !stands && *reinterpret_cast<const uint32_t*>(nav + NAV_POLY) == 0;
                if (ownScene)
                    InterlockedIncrement(&g_rcSceneFrames);
                else if (held && !(e > 3.0f && !tele && !H.held))
                { // more than 3 m off when the hold would start: the snap below takes it
                    if (!H.held)
                        for (int k = 0; k < 3; k++) H.off[k] = p3[k] - tp[k];
                    if (tele || H.off[0] * H.off[0] + H.off[1] * H.off[1] + H.off[2] * H.off[2] > 9.0f)
                    {
                        if (tele)
                        {
                            s_snapMs[i] = now;
                            CevPut(CE_TELEPORT, i, aty, ht, e, dy);
                            InterlockedIncrement(&g_tpApplied);
                        }
                        H.off[0] = H.off[1] = H.off[2] = 0.0f;
                    }
                    const float k = expf(-(fdt > 0.0f ? fdt : 0.0167f) / 0.2f);
                    float at[3];
                    for (int j = 0; j < 3; j++)
                    {
                        H.off[j] *= k;
                        at[j] = tp[j] + H.off[j];
                    }
                    memcpy(reinterpret_cast<void*>(nav + NAV_POINT), at, 12);
                    memcpy(reinterpret_cast<void*>(nav + NAV_RESCUE), at, 12);
                    H.held = true;
                    InterlockedIncrement(&g_cpHeld);
                    const float o2 = H.off[0] * H.off[0] + H.off[1] * H.off[1] + H.off[2] * H.off[2];
                    // Past the obstacle and at the host's place: the engine may find its polygon again.
                    if (H.ghostMs && MsAge(H.ghostMs, now) >= 600 && o2 < 0.01f) H.ghostMs = 0;
                }
                else if (tele && (e > 0.3f || fabsf(dy) > 0.5f) && g_teleportOk)
                {
                    s_snapMs[i] = now;
                    H.held = false;
                    CevPut(CE_TELEPORT, i, aty, ht, e, dy);
                    float to[3] = {bn.s.pos[0], bn.s.pos[1], bn.s.pos[2]};
                    if (const uintptr_t slot = AgentSlotOf(chr))
                    {
                        t_rcSelf = 1;
                        reinterpret_cast<tAgentTeleport>(g_base + RVA_AGENT_TELEPORT)(
                            reinterpret_cast<void*>(slot), nullptr, to);
                        t_rcSelf = 0;
                        if (!clip)
                        {
                            *reinterpret_cast<float*>(chr + OFF_CHR_YAW) = tyaw;
                            if (navOk) NavPlace(nav, to);
                        }
                        InterlockedIncrement(&g_tpApplied);
                    }
                    else
                        InterlockedIncrement(&g_snapNoSlot);
                }
                else if ((e > lim || fabsf(dy) > 2.0f) && now - s_snapMs[i] >= every && g_teleportOk)
                {
                    s_snapMs[i] = now;
                    H.held = false;
                    if (stands)
                        InterlockedIncrement(&g_cpStandSnaps);
                    else
                        CevPut(CE_SNAP, i, aty, body ? ht : 0xFF, e, dy);
                    float to[3] = {tp[0], tp[1], tp[2]};
                    if (const uintptr_t slot = AgentSlotOf(chr))
                    {
                        t_rcSelf = 1;
                        reinterpret_cast<tAgentTeleport>(g_base + RVA_AGENT_TELEPORT)(
                            reinterpret_cast<void*>(slot), nullptr, to);
                        t_rcSelf = 0;
                        *reinterpret_cast<float*>(chr + OFF_CHR_YAW) = tyaw;
                        if (!clip && navOk) NavPlace(nav, to);
                        InterlockedIncrement(body ? &g_snapCount : &g_snapNoBody);
                    }
                    else
                        InterlockedIncrement(&g_snapNoSlot);
                }
                else
                    H.held = false;
                // For the hook in partner.h: the engine doesn't get to move a nav object placed here back by more than
                // 0.3 m. This is set for every copy in a state in which the engine could pin it to that object's point.
                g_cpNavForce[i] = H.ghostMs != 0;
                g_cpNav[i] = body && navOk && !clip && !ownScene ? nav : 0;
                if (g_cpNav[i]) navAny = true;
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            t_rcSelf = 0;
            InterlockedIncrement(&g_rcFaults);
        }
    }
    g_cpNavAny = navAny;
}

// ---- the idle gate ----
// Every frame the character action manager brings a character's display action in line with its logic (its state-1
// handlers, VA 0x687190 and 0x687690). When the logic has no action running, a display action other than an idle
// becomes the idle (VA 0x65FC80), or the conversation idle (VA 0x65FD60) if the character is in a conversation. Nothing
// else calls these two functions (4 calls each). A copy's logic is off because its brain doesn't tick, so every action
// started for the host would become an idle a frame later. Therefore that change is skipped while the action started
// for the host is still on. An action that the engine started here (a reaction to this player's hit) still goes to the
// idle when it ends.
#define RVA_BECOME_IDLE 0x25FC80 // VA 0x65FC80 __thiscall(act, int aimCtrl) ret 4 (also the start SE_IDLE_HUMAN)
#define RVA_CONVO_IDLE 0x25FD60 // VA 0x65FD60 __thiscall(act)
typedef void(__fastcall* tBecomeIdle)(void* act, void* edx, uint32_t aimCtrl);
static tBecomeIdle oBecomeIdle = nullptr;
static tThisV oConvoIdle = nullptr;
static volatile long g_gateIdleHeld = 0, g_gateConvoHeld = 0, g_gateLetGo = 0;
// Which copy this action belongs to (-1: none), and whether it is the one started for the host. On the thread that
// makes the change.
static int GateCopy(uintptr_t act, bool* holds)
{
    *holds = false;
    if (!g_copyAny || t_rcSelf) return -1; // our own starts call the idle too
    const uintptr_t chr = *reinterpret_cast<uintptr_t*>(act + 4);
    const int i = CopyIndex(chr);
    if (i < 0) return -1;
    const RelayCtrl& c = g_rc[i];
    if (c.state != 1 || c.chr != chr) return i;
    const uint8_t ty = *reinterpret_cast<uint8_t*>(act + 0x1A), sq = *reinterpret_cast<uint8_t*>(act + 0x19);
    const bool over = (*reinterpret_cast<uint8_t*>(act + 8) & 4) != 0;
    // The action of a pair isn't held once it has ended: the character would stand in its last pose.
    *holds = c.startedOk && ty == c.startedType && sq == c.mySeq && !(over && MeleeOn() && PairType(ty));
    if (!*holds && c.reOn && ty == c.reType && sq == c.reSeq && !over) *holds = true; // a pair's half plays to its end
    return i;
}
static void __fastcall hBecomeIdle(void* act, void* edx, uint32_t aimCtrl)
{
    bool hold = false;
    int i = -1;
    uint8_t ty = 0;
    __try
    {
        i = GateCopy(reinterpret_cast<uintptr_t>(act), &hold);
        ty = *reinterpret_cast<uint8_t*>(reinterpret_cast<uintptr_t>(act) + 0x1A);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        i = -1;
        hold = false;
    }
    if (hold)
    {
        InterlockedIncrement(&g_gateIdleHeld);
        return;
    }
    if (i >= 0)
    {
        InterlockedIncrement(&g_gateLetGo);
        CevPut(CE_ENGINE_IDLE, i, ty, 0, 0.0f, 0.0f);
    }
    oBecomeIdle(act, edx, aimCtrl);
}
static void __fastcall hConvoIdle(void* act, void* edx)
{
    bool hold = false;
    int i = -1;
    uint8_t ty = 0;
    __try
    {
        i = GateCopy(reinterpret_cast<uintptr_t>(act), &hold);
        ty = *reinterpret_cast<uint8_t*>(reinterpret_cast<uintptr_t>(act) + 0x1A);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        i = -1;
        hold = false;
    }
    if (hold)
    {
        InterlockedIncrement(&g_gateConvoHeld);
        return;
    }
    if (i >= 0)
    {
        InterlockedIncrement(&g_gateLetGo);
        CevPut(CE_ENGINE_IDLE, i, ty, 1, 0.0f, 0.0f);
    }
    oConvoIdle(act, edx);
}
static int InstallGateHooks(GameBase base) // after StartEntriesCheck, which reads VA 0x65FC80's first bytes; 2: both in
{
    // Both begin with `push -1; push <SEH handler>; mov eax, fs:[0]` (the handler is relocated, so it isn't compared).
    // The idle's anchor was checked with its start entry; the conversation idle's is `sub esp,8; push esi; mov esi,ecx;
    // mov ecx,[esi+4]` at +0x15.
    static const unsigned char pSeh[] = {0x6A, 0xFF, 0x68}, pSeh7[] = {0x64, 0xA1},
                               aConvo[] = {0x83, 0xEC, 0x08, 0x56, 0x8B, 0xF1, 0x8B, 0x4E};
    int n = 0;
    const uintptr_t bi = base + RVA_BECOME_IDLE, ci = base + RVA_CONVO_IDLE;
    if (g_se[SE_IDLE_HUMAN].ok && g_se[SE_IDLE_HUMAN].rva == RVA_BECOME_IDLE &&
        MH_CreateHook(reinterpret_cast<LPVOID>(bi), reinterpret_cast<LPVOID>(&hBecomeIdle),
            reinterpret_cast<LPVOID*>(&oBecomeIdle)) == MH_OK &&
        MH_EnableHook(reinterpret_cast<LPVOID>(bi)) == MH_OK)
        n++;
    if (BytesAt(ci, pSeh, sizeof(pSeh)) && BytesAt(ci + 7, pSeh7, sizeof(pSeh7)) &&
        BytesAt(ci + 0x15, aConvo, sizeof(aConvo)) &&
        MH_CreateHook(reinterpret_cast<LPVOID>(ci), reinterpret_cast<LPVOID>(&hConvoIdle),
            reinterpret_cast<LPVOID*>(&oConvoIdle)) == MH_OK &&
        MH_EnableHook(reinterpret_cast<LPVOID>(ci)) == MH_OK)
        n++;
    return n;
}

// ---- despawning ----
// In the game despawning is the server's job: a script's Character node posts it (request 42, VA 0x491CB0) only with
// the bus's authority, and event 45 despawns the character on every machine. The client has to answer the bus "yes"
// (with "no" its script's own spawns, pickups and so on stop), so its script would despawn the host's NPCs on its own
// schedule, even before the host's one. Therefore:
// - on the host, when an NPC that it replicates is despawned (event 45's apply, VA 0x7D54F0), a CK_GONE record goes
//   out, reliably;
// - on the client, its own despawn of a copy that the host still has is held back. The host's CK_GONE despawns the
//   copy, with the held request or a new one, in the script's own context (the next dispatch of a pin), where the
//   engine runs its despawns itself.
//
// In single-player, which is what the engine sees on each machine, the request calls the apply at once. The apply's
// `this` is CharMgr+0xC. The map of ids is at this+0x4364: {u32 count; {u32 id, u32 slot}[count], sorted by id}. The
// slots are at this+0x224 (CharMgr+0x230), 36 of 0x1D0 bytes, with the Character at slot+0x160. A slot in state <= 2 is
// freed at once (VA 0x7D0860); otherwise the engine defers it (VA 0x7D3D10).
#define RVA_DESPAWN_APPLY 0x3D54F0 // VA 0x7D54F0 __thiscall(this, const u32* event) ret 4
#define RVA_DESPAWN_POST 0x091CB0 // VA 0x491CB0 __thiscall(this = CharMgr+8, const u32* id, u32) ret 8
typedef void(__fastcall* tDespawnApply)(void* self, void* edx, const uint32_t* ev);
typedef void(__fastcall* tDespawnPost)(void* self, void* edx, const uint32_t* id, uint32_t flag);
static tDespawnApply oDespawnApply = nullptr;
static bool g_despPostOk = false;
static __declspec(thread) int t_despawnOurs = 0;
static volatile long g_despHeld = 0, g_despOurs = 0, g_despMissing = 0, g_despFaults = 0, g_despQFull = 0,
                     g_despPending = 0;
static uintptr_t DespawnChr(uintptr_t self, uint32_t id) // the character with this id (0: none)
{
    const uint32_t n = *reinterpret_cast<const uint32_t*>(self + 0x4364);
    if (n > 64) return 0;
    const uint32_t* pr = reinterpret_cast<const uint32_t*>(self + 0x4368);
    for (uint32_t k = 0; k < n; k++)
        if (pr[k * 2] == id)
        {
            const uint32_t s = pr[k * 2 + 1];
            return s < 36 ? *reinterpret_cast<const uintptr_t*>(self + 0x224 + s * 0x1D0 + 0x160) : 0;
        }
    return 0;
}
static bool DespawnIdOf(uintptr_t self, uintptr_t chr, uint32_t* idOut) // a character's id; false: it has no slot
{
    int slot = -1;
    for (int s = 0; s < 36 && slot < 0; s++)
        if (*reinterpret_cast<const uintptr_t*>(self + 0x224 + s * 0x1D0 + 0x160) == chr) slot = s;
    if (slot < 0) return false;
    const uint32_t n = *reinterpret_cast<const uint32_t*>(self + 0x4364);
    if (n > 64) return false;
    const uint32_t* pr = reinterpret_cast<const uint32_t*>(self + 0x4368);
    for (uint32_t k = 0; k < n; k++)
        if (pr[k * 2 + 1] == (uint32_t)slot)
        {
            *idOut = pr[k * 2];
            return true;
        }
    return false;
}
struct DespawnReq
{
    volatile long st;
    uintptr_t chr;
    uint64_t id64;
    bool held;
}; // st: 0 free, 1 being filled, 2 ready, 3 being applied; id64: who is meant (0: whoever is at chr)
static DespawnReq g_despQ[64];
static volatile long g_despOther = 0, g_despFreed = 0;
// Before a character is despawned, whoever holds it in a grab (an android's AT 66, the Alien's AT 78) lets go. The
// holder's action keeps the victim's address (act+0x44) and finds its end by the victim's handle. Neither is left
// afterwards: the grab would never end, and the next blow the holder took would read freed memory (VA 0x65E470). Inside
// the caller's __try.
static void DespawnFreeHolders(uintptr_t cm, uintptr_t victim)
{
    if (!g_se[SE_IDLE_KIND].ok) return;
    const uintptr_t arr = *reinterpret_cast<const uintptr_t*>(cm + OFF_CHRMGR_NPCS);
    const uint32_t n = *reinterpret_cast<const uint32_t*>(cm + OFF_CHRMGR_NPCCOUNT);
    for (uint32_t k = 0; arr && k < n && k < 256; k++)
    {
        const uintptr_t c = *reinterpret_cast<const uintptr_t*>(arr + 4 * k),
                        act = c && c != victim ? *reinterpret_cast<const uintptr_t*>(c + OFF_CHR_ACTION) : 0;
        if (!act) continue;
        const uint8_t t = *reinterpret_cast<const uint8_t*>(act + 0x1A);
        if ((t != 66 && t != 78) || *reinterpret_cast<const uintptr_t*>(act + 0x44) != victim) continue;
        t_rcSelf = 1;
        reinterpret_cast<tThisV>(g_base + g_se[SE_IDLE_KIND].rva)(reinterpret_cast<void*>(act), nullptr);
        t_rcSelf = 0;
        InterlockedIncrement(&g_despFreed);
    }
}
static void DespawnQueue(uintptr_t chr, bool held, uint64_t id64) // main loop
{
    if (!chr || !oDespawnApply) return;
    for (DespawnReq& q : g_despQ)
        if (InterlockedCompareExchange(&q.st, 1, 0) == 0)
        {
            q.chr = chr;
            q.id64 = id64;
            q.held = held;
            MemoryBarrier();
            q.st = 2;
            InterlockedIncrement(&g_despPending);
            return;
        }
    InterlockedIncrement(&g_despQFull);
}
static void DespawnDrain() // in the script's context (a pin's dispatch): carries out the queued despawns
{
    uintptr_t m = 0, cm = 0;
    if (!SafeRead(g_base + RVA_MAIN, &m) || !m || !SafeRead(m + OFF_MAIN_CHRMGR, &cm) || !cm) return;
    for (DespawnReq& q : g_despQ)
    {
        if (InterlockedCompareExchange(&q.st, 3, 2) != 2) continue;
        InterlockedDecrement(&g_despPending);
        const uintptr_t chr = q.chr;
        const uint64_t whom = q.id64;
        const bool held = q.held;
        MemoryBarrier();
        q.st = 0;
        uint32_t id = 0;
        __try
        {
            if (!DespawnIdOf(cm + 0xC, chr, &id))
            {
                InterlockedIncrement(&g_despMissing);
                continue;
            } // gone here already
            if (whom && memcmp(reinterpret_cast<const void*>(chr + OFF_CHR_LEVELHANDLE), &whom, 8))
            {
                InterlockedIncrement(&g_despOther);
                continue;
            } // another NPC is at this address now (after a reload)
            DespawnFreeHolders(cm, chr);
            t_despawnOurs = 1;
            // Held: the script's own request has already run its notices, only the apply is left. New: the whole
            // request, as a script's node posts it.
            if (held || !g_despPostOk)
                oDespawnApply(reinterpret_cast<void*>(cm + 0xC), nullptr, &id);
            else
                reinterpret_cast<tDespawnPost>(g_base + RVA_DESPAWN_POST)(
                    reinterpret_cast<void*>(cm + 8), nullptr, &id, 0);
            t_despawnOurs = 0;
            InterlockedIncrement(&g_despOurs);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            t_despawnOurs = 0;
            InterlockedIncrement(&g_despFaults);
        }
    }
}
static void __fastcall hDespawnApply(void* self, void* edx, const uint32_t* ev) // event 45's apply (script context)
{
    if (!t_despawnOurs)
    {
        bool hold = false;
        __try
        {
            const uintptr_t chr = DespawnChr(reinterpret_cast<uintptr_t>(self), *ev);
            if (chr)
            {
                const int cls = ChrClass(chr);
                if (g_isHost)
                { // the host: an NPC it replicates (a NetChar is at the bottom of its stack) goes on the client too
                    if (g_capOn && cls > 0 && *reinterpret_cast<const uint32_t*>(chr + OFF_CTRL_COUNT) >= 1)
                    {
                        const uintptr_t nc = *reinterpret_cast<const uintptr_t*>(chr + OFF_CTRL_SLOT0);
                        if (nc >= 0x10000 && *reinterpret_cast<const uintptr_t*>(nc) == g_base + RVA_VT_NETCHAR)
                            CapGone(chr, (uint8_t)cls);
                    }
                }
                else if (g_copyAny)
                { // the client: its own despawn of a copy that the host still has waits for the host's one
                    const int i = CopyIndex(chr);
                    if (i >= 0 && !g_copy[i].hostGone)
                    {
                        if (!g_copy[i].despawnHeld)
                        {
                            g_copy[i].despawnHeld = true;
                            CevPut(CE_DESPAWN_HELD, i, 0, 0, 0.0f, 0.0f);
                        }
                        InterlockedIncrement(&g_despHeld);
                        hold = true;
                    }
                }
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            hold = false;
        }
        if (hold) return;
    }
    oDespawnApply(self, edx, ev);
}
static int InstallDespawnHook(GameBase base) // 1: the hook is in
{
    // VA 0x7D54F0: push ecx; mov eax,[esp+8]; push ebx; mov ebx,[eax]
    static const unsigned char pApply[] = {0x51, 0x8B, 0x44, 0x24, 0x08, 0x53, 0x8B, 0x18};
    // VA 0x491CB0: push ebp; mov ebp,esp; push ebx; push esi; push edi; mov edi,ecx
    static const unsigned char pPost[] = {0x55, 0x8B, 0xEC, 0x53, 0x56, 0x57, 0x8B, 0xF9};
    const uintptr_t ap = base + RVA_DESPAWN_APPLY;
    g_despPostOk = BytesAt(base + RVA_DESPAWN_POST, pPost, sizeof(pPost));
    if (!BytesAt(ap, pApply, sizeof(pApply))) return 0;
    if (MH_CreateHook(reinterpret_cast<LPVOID>(ap), reinterpret_cast<LPVOID>(&hDespawnApply),
            reinterpret_cast<LPVOID*>(&oDespawnApply)) != MH_OK)
        return 0;
    return MH_EnableHook(reinterpret_cast<LPVOID>(ap)) == MH_OK ? 1 : 0;
}

// ---- the client's NPCs wait for the host from their first tick ----
// An NPC becomes a copy only when a host record names it, and the host's NPCs send none while the host's level loads.
// In that time the client's NPCs would act on their own. So while the host is in this level or loading it, every NPC of
// the client's (never its player, never the partner's body) has its brain and its script commands held, as a copy's
// are. The host's records then make it a copy. When the host leaves the level, they are the client's own again.
static volatile bool g_preHold = false; // set by the main loop
static volatile long g_preHeldTicks = 0, g_preHeldCmds = 0, g_pinRuns = 0;
static inline bool PreHeldChr(uintptr_t chr)
{
    return chr && chr != g_localChr && chr != g_copy[COPY_PARTNER].chr && ChrClass(chr) > 0;
}
// ---- the brain ----
#define RVA_BT_TICK 0x32B880
typedef void(__fastcall* tBtTick)(void* bt, void* edx, bool runLeaf);
static tBtTick oBtTick = nullptr;
static volatile bool g_btReleaseOk = false;
static void __fastcall hBtTick(void* bt, void* edx, bool runLeaf) // the behaviour tree's tick, on the AI threads: hot
{
    uintptr_t chr = 0;
    if (g_copyAny || g_preHold)
    {
        __try
        {
            chr = *reinterpret_cast<uintptr_t*>(reinterpret_cast<uintptr_t>(bt) + 0xC);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            chr = 0;
        }
    }
    const int i = chr ? CopyIndex(chr) : -1;
    if (i < 0)
    {
        if (g_preHold && PreHeldChr(chr))
        {
            InterlockedIncrement(&g_preHeldTicks);
            return;
        } // not a copy yet: its brain waits for the host's records
        oBtTick(bt, edx, runLeaf);
        return;
    }
    Copy& c = g_copy[i];
    if (!c.brainOff)
    {
        // The first skipped tick: the tree's running tasks are released the way its destructor does it (VA 0x6FDF60,
        // then 0x6FE080, 0x6FE110 and 0x6FE1A0).
        c.brainOff = true;
        const uintptr_t bp = reinterpret_cast<uintptr_t>(bt);
        const GameBase base = g_base;
        if (g_btReleaseOk && base)
        {
            __try
            {
                reinterpret_cast<tThisV>(base + 0x2FDF60)(bt, nullptr);
                reinterpret_cast<tThisV>(base + 0x2FE080)(bt, nullptr);
                reinterpret_cast<tThisV>(base + 0x2FE110)(bt, nullptr);
                reinterpret_cast<tThisV>(base + 0x2FE1A0)(bt, nullptr);
                *reinterpret_cast<unsigned short*>(bp + 0x52) = 0;
                *reinterpret_cast<int*>(bp + 0x54) = 0;
                memset(reinterpret_cast<void*>(bp + 0x5C), 0, 0x47);
                InterlockedIncrement(&g_brainOffs);
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                InterlockedIncrement(&g_brainFaults);
            }
        }
    }
    InterlockedIncrement(&g_brainSkips);
    if (MeleeOn())
    {
        // A reaction may just have been posted to it (the post ticks the brain at once, on the poster's thread):
        // CopyReaction starts the halves of a pair.
        bool re = false;
        __try
        {
            re = ReactPending(chr);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            re = false;
        }
        if (re) CopyReaction(i, chr);
    }
}

// ---- the commands ----
#define RVA_PIN_DISPATCH 0x5271C0
typedef void(__fastcall* tPinDispatch)(
    void* mgr, void* edx, void* src, unsigned int* srcGuid, void* node, void* ctx, double t, void* a6);
static tPinDispatch oPinDispatch = nullptr;
static const unsigned kCmdTypes[] = {0x36679CC8, 0xA981EC51, 0xCD561E51, 0x3EDCAB12, 0x24570C7E, 0xC54AE2B3, 0x6192AF5A,
    0x2722F175, 0x4A8C8DF2, 0xCE6B6002, 0xF5A4D2C2, 0x524A6D78, 0x311DF9E8, 0x1E8363DD, 0x8724B2C4, 0x2EF5B9C5,
    0xE29B8359}; // the CMD_* node types
// The NPCs' aim and shoot requests and forced jobs (NPC_TriggerAimRequest, NPC_TriggerShootRequest, NPC_ForceNextJob)
// are held too: what comes of them is the host's to decide (follow.h).
static const unsigned kBrainReqTypes[] = {0x617EEF21, 0x250C78F6, 0xC3E77B7B};
// Is this pin a command for a copy, or for a character held for the host? trigger: the pin is `trigger`, which counts
// only for the requests.
static bool CmdForCopy(const unsigned* node, uintptr_t ctx, unsigned* typeOut, bool trigger)
{
    uintptr_t tgt = node[2], tn = 0, ty = 0;
    if (tgt < 0x10000 || !SafeRead(tgt + 0xC, &tn) || tn < 0x10000 || !SafeRead(tn + 0x10, &ty)) return false;
    bool cmd = false;
    if (!trigger)
        for (unsigned k : kCmdTypes)
            if ((unsigned)ty == k)
            {
                cmd = true;
                break;
            }
    for (unsigned k : kBrainReqTypes)
        if ((unsigned)ty == k)
        {
            cmd = true;
            break;
        }
    if (!cmd) return false;
    for (int depth = 0; ctx >= 0x10000 && ctx <= 0x7FFFFFFF && depth < 3; depth++)
    { // the context's entity, then its parent's (word 3 of an event)
        uintptr_t e = 0, up = 0;
        SafeRead(ctx + 8, &e);
        SafeRead(ctx + 12, &up);
        if (e >= 0x10000 && e <= 0x7FFFFFFF)
        {
            const unsigned long long hh = HandleObjHandle(e);
            if (hh)
                for (int i = 0; i < COPY_MAX; i++)
                    if (g_copy[i].chr && g_copy[i].id64 == hh)
                    {
                        *typeOut = (unsigned)ty;
                        return true;
                    }
            if (hh && g_preHold)
            {
                const uintptr_t pc = FindCharByHandle(hh);
                if (PreHeldChr(pc))
                {
                    *typeOut = (unsigned)ty;
                    InterlockedIncrement(&g_preHeldCmds);
                    return true;
                }
            } // not a copy yet, but held for the host
        }
        ctx = up;
    }
    return false;
}
static bool RosterDropsSpawn(const unsigned* node); // roster.h
static volatile long g_poolAsk = 0;
static void PoolAsk(); // pool.h: the partner's body needs a place
static volatile long g_partnerPending = 0; // partner.h: the partner's spawn request waits for the script's context
static void PartnerScriptDrain();
static volatile bool g_hidesHook = false;
static bool HidesOnPin(const unsigned* node, uintptr_t ctx, unsigned pin); // hides.h
static void __fastcall hPinDispatch(
    void* mgr, void* edx, void* src, unsigned int* srcGuid, void* node, void* ctx, double t, void* a6)
{
    InterlockedIncrement(&g_pinRuns); // the level's script runs (coop.cpp watches this while a level loads)
    if (g_despPending > 0) DespawnDrain(); // a despawn from the host, in the script's own context
    if (g_partnerPending > 0) PartnerScriptDrain();
    if (g_poolAsk > 0) PoolAsk();
    if (g_hidesHook && node)
    { // a step of this player's hiding place that the host's enemies are to take
        bool held = false;
        __try
        {
            held = HidesOnPin(reinterpret_cast<const unsigned*>(node), reinterpret_cast<uintptr_t>(ctx),
                *reinterpret_cast<const unsigned*>(node));
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            held = false;
        }
        if (held)
        {
            unsigned n2[4];
            memcpy(n2, node, sizeof(n2));
            n2[0] = 0xC0DE0001u;
            n2[3] = 0;
            oPinDispatch(mgr, edx, src, srcGuid, n2, ctx, t, a6);
            return;
        } // 0xC0DE0001: a pin that nothing answers to
    }
    if ((g_copyAny || g_preHold) && node)
    { // g_preHold: also before the host's records make them copies
        unsigned pin = 0;
        __try
        {
            pin = *reinterpret_cast<const unsigned*>(node);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            pin = 0;
        }
        if (pin == 0x40F9CC50u || pin == 0xD9D0CA29u || pin == 0x38BD237Au)
        { // apply_start; trigger (the input of the requests); spawn (roster.h)
            unsigned ty = 0;
            bool held = false;
            __try
            {
                held = pin == 0x38BD237Au ? RosterDropsSpawn(reinterpret_cast<const unsigned*>(node))
                                          : CmdForCopy(reinterpret_cast<const unsigned*>(node),
                                                reinterpret_cast<uintptr_t>(ctx), &ty, pin == 0xD9D0CA29u);
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                held = false;
            }
            if (held)
            {
                unsigned n2[4];
                memcpy(n2, node, sizeof(n2));
                n2[0] = 0xC0DE0001u;
                n2[3] = 0; // a pin that nothing answers to
                if (ty)
                {
                    g_cmdHeldType = ty;
                    InterlockedIncrement(&g_cmdHeld);
                }
                oPinDispatch(mgr, edx, src, srcGuid, n2, ctx, t, a6);
                return;
            }
        }
    }
    oPinDispatch(mgr, edx, src, srcGuid, node, ctx, t, a6);
}
static int InstallCopyHooks(GameBase base) // the brain, the commands, the NetChar release, the despawn; 4: all in
{
    // VA 0x72B880: sub esp,8; push ebx; push ebp; push esi; mov esi,ecx
    static const unsigned char pBt[] = {0x83, 0xEC, 0x08, 0x53, 0x55, 0x56, 0x8B, 0xF1};
    static const unsigned char pAb[] = {0x53, 0x56, 0x57, 0x8B, 0xF9, 0x8B, 0x47, 0x44}; // VA 0x6FDF60
    static const unsigned char pR1[] = {0x57, 0x8B, 0xF9, 0x8B, 0x47, 0x4C}; // VA 0x6FE080
    static const unsigned char pR2[] = {0x57, 0x8B, 0xF9, 0x8B, 0x47, 0x48}; // VA 0x6FE110
    static const unsigned char pR3[] = {0x57, 0x8B, 0xF9, 0x8B, 0x47, 0x44}; // VA 0x6FE1A0
    // VA 0x9271C0: push ebp; mov ebp,esp; push -1; push <SEH handler> (not compared)
    static const unsigned char pPin[] = {0x55, 0x8B, 0xEC, 0x6A, 0xFF, 0x68};
    // VA 0x7DE700: push esi; push edi; mov edi,ecx; mov ecx,[esp+0xc]
    static const unsigned char pPool[] = {0x56, 0x57, 0x8B, 0xF9, 0x8B, 0x4C, 0x24, 0x0C};
    // VA 0x7ECCA0, the agent's teleport (called, not hooked)
    static const unsigned char pTp[] = {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x83, 0xEC};
    int n = 0;
    CevInit();
    g_btReleaseOk = BytesAt(base + 0x2FDF60, pAb, sizeof(pAb)) && BytesAt(base + 0x2FE080, pR1, sizeof(pR1)) &&
                    BytesAt(base + 0x2FE110, pR2, sizeof(pR2)) && BytesAt(base + 0x2FE1A0, pR3, sizeof(pR3));
    g_teleportOk = BytesAt(base + RVA_AGENT_TELEPORT, pTp, sizeof(pTp));
    // VA 0x78B140: push ebx; mov ebx,[esp+8]; ..; mov [esi+2DAh],bl
    static const unsigned char pVb[] = {0x53, 0x8B, 0x5C, 0x24, 0x08, 0x56, 0x8B, 0xF1, 0x8D, 0x8E, 0xF0, 0x03, 0x00,
        0x00, 0x88, 0x9E, 0xDA, 0x02, 0x00, 0x00};
    // VA 0x7C0220: the SEH prologue; at +0x15: sub esp,1Ch; ..; cmp [esi+2F8h],bl
    static const unsigned char pVa[] = {0x64, 0xA1, 0, 0, 0, 0, 0x6A, 0xFF, 0x68},
                               pVa2[] = {0x83, 0xEC, 0x1C, 0x53, 0x56, 0x8B, 0xF1, 0x33, 0xDB, 0x38, 0x9E, 0xF8, 0x02,
                                   0x00, 0x00};
    g_ventOk = BytesAt(base + RVA_SET_BACKSTAGE, pVb, sizeof(pVb)) &&
               BytesAt(base + RVA_AGENT_BACK, pVa, sizeof(pVa)) &&
               BytesAt(base + RVA_AGENT_BACK + 0x15, pVa2, sizeof(pVa2));
    const uintptr_t bt = base + RVA_BT_TICK, pd = base + RVA_PIN_DISPATCH, pr = base + RVA_NC_POOLREL;
    if (g_btReleaseOk && BytesAt(bt, pBt, sizeof(pBt)) &&
        MH_CreateHook(reinterpret_cast<LPVOID>(bt), reinterpret_cast<LPVOID>(&hBtTick),
            reinterpret_cast<LPVOID*>(&oBtTick)) == MH_OK &&
        MH_EnableHook(reinterpret_cast<LPVOID>(bt)) == MH_OK)
        n++;
    if (BytesAt(pd, pPin, sizeof(pPin)) &&
        MH_CreateHook(reinterpret_cast<LPVOID>(pd), reinterpret_cast<LPVOID>(&hPinDispatch),
            reinterpret_cast<LPVOID*>(&oPinDispatch)) == MH_OK &&
        MH_EnableHook(reinterpret_cast<LPVOID>(pd)) == MH_OK)
        n++;
    if (BytesAt(pr, pPool, sizeof(pPool)) &&
        MH_CreateHook(reinterpret_cast<LPVOID>(pr), reinterpret_cast<LPVOID>(&hNcPoolRel),
            reinterpret_cast<LPVOID*>(&oNcPoolRel)) == MH_OK &&
        MH_EnableHook(reinterpret_cast<LPVOID>(pr)) == MH_OK)
        n++;
    n += InstallDespawnHook(base);
    return n;
}
