#pragma once
// The partner's noises on the host, so that its NPCs and the Alien hear them.
//
// Every noise a character makes is an event on one global board (*(Main+0x18)): footsteps, crawling in vents, the
// tracker's beeps and the microphone (type 0, movement), weapons (1), the tracker's range (2), impacts (4). Every NPC
// and the Alien judge each one for themselves (VA 0x730C30: the length of the path, vents, backstage, a crouching
// player is silent), if they hold a record of its source (senses.h). The partner makes their noises on their own
// machine, so:
// - The client copies its own player's noises from its board and sends them.
// - The host posts them as noises of the partner's body, in its own board's tick right after that has aged the lists
//   (this is the board's own thread, and the post takes no lock). One that has waited for more than 500 ms (a pause) is
//   dropped.
// - The footsteps that the engine itself makes for the partner's body are dropped meanwhile.
// The noises of doors (type 6) stay out: the engine blames them on the_player, whoever opens the door.
// coop.ini relay_noise = 0 turns this off.
#include "core/base.h"
#include "net/session.h"
#include "npc/chars.h"
#include "partner/partner.h"

#define RVA_NOISE_TICK 0x3A5310 // VA 0x7A5310 __fastcall(board), plain ret: the board's tick, once a frame
// VA 0x4468B0, an event's constructor: __thiscall(buf, int type, const float* pos, float time, const u32* handle, float
// loud, const u8* flags6, u8 b3A) ret 0x1C
#define RVA_NOISE_CTOR 0x0468B0
// VA 0x4574D0, the board's post: __thiscall(board, event*, bool replaceAllOfType) ret 8. The flag is never set here: it
// frees every queued event of the type.
#define RVA_NOISE_POST 0x0574D0
#define RVA_STEP_POST_RET 0x3C7701 // VA 0x7C7701: where the post of the footsteps' producer (VA 0x7C71B0) returns
// VA 0x11C71B0: the vtable of a full event: 0x3C bytes, flags at +0x34, a byte at +0x3A. A base event (VA 0x11C7190,
// for example the weapons' notifier's) ends at +0x34, so it is sent without them.
#define RVA_VT_NOISE_FULL 0xDC71B0
#define OFF_MAIN_NOISE 0x18 // Main+0x18: the noise board

#pragma pack(push, 1)
struct NoiseRec
{
    uint8_t type, b3A, flags[6];
    float pos[3], loud;
}; // 24 bytes; flags and b3A: the event's +0x34 and +0x3A
struct NoiseMsg
{
    NetHdr h;
    uint8_t n, pad[3];
    NoiseRec r[16];
};
#pragma pack(pop)

static volatile bool g_noiseOn = true; // coop.ini relay_noise
static volatile bool g_noiseCap = false; // Set by the main loop: the client captures (the host is in its level)
static volatile bool g_noiseLive = false; // Set by the main loop: the host posts the partner's (who is in its level)
static volatile int g_noiseHooks = 0; // Bit 0: the tick, bit 1: the post
static volatile long g_noiseMine[8] = {}, g_noiseSent = 0, g_noiseSentPkt = 0, g_noiseRecv = 0, g_noisePosted[8] = {},
                     g_noiseStale = 0, g_noiseFaults = 0, g_noiseFull = 0, g_noiseHerSteps = 0, g_noiseHerDropped = 0;
struct NoiseQ
{
    NoiseRec r;
    DWORD ms;
};
static NoiseQ g_noiseCapQ[128];
static volatile long g_noiseCapHead = 0, g_noiseCapTail = 0; // This player's: from the board's thread to the main loop
static NoiseQ g_noiseAppQ[128];
static volatile long g_noiseAppHead = 0, g_noiseAppTail = 0; // The partner's: from the main loop to the board's thread
static __declspec(thread) bool t_noisePosting = false;
typedef void(__fastcall* tNoiseTick)(void* board, void* edx);
typedef void(__fastcall* tNoisePost)(void* board, void* edx, void* ev, int replaceAll);
typedef void*(__fastcall* tNoiseCtor)(void* buf, void* edx, int type, const float* pos, float time,
    const uint32_t* handle, float loud, const uint8_t* flags, uint32_t b3A);
static tNoiseTick oNoiseTick = nullptr;
static tNoisePost oNoisePost = nullptr;

// Inside the board's tick, before it ages its lists (board+4+type*4, next at +0x14): copies out the events of this
// frame (+0x10 == board+0x20) whose source handle (+0x28, +0x2C) is this player's. No I/O.
static void NoiseCapture(uintptr_t b)
{
    const uintptr_t me = g_localChr;
    if (!me) return;
    uint32_t h0 = 0, h1 = 0, frame = 0;
    uintptr_t vtFull = g_base + RVA_VT_NOISE_FULL;
    if (!SafeCopy(me + 0x54, &h0, 4) || !SafeCopy(me + 0x58, &h1, 4) || !SafeCopy(b + 0x20, &frame, 4)) return;
    static const int kTypes[4] = {0, 1, 2, 4};
    __try
    {
        for (int k = 0; k < 4; k++)
        {
            const int t = kTypes[k];
            uintptr_t ev = *reinterpret_cast<uintptr_t*>(b + 4 + t * 4);
            for (int g = 0; ev && g < 256; g++, ev = *reinterpret_cast<uintptr_t*>(ev + 0x14))
            {
                if (*reinterpret_cast<uint32_t*>(ev + 0x10) != frame || *reinterpret_cast<uint32_t*>(ev + 0x28) != h0 ||
                    *reinterpret_cast<uint32_t*>(ev + 0x2C) != h1)
                    continue;
                const long i = g_noiseCapHead;
                if (i - g_noiseCapTail >= 128)
                {
                    InterlockedIncrement(&g_noiseFull);
                    return;
                }
                NoiseQ& q = g_noiseCapQ[i & 127];
                memset(&q, 0, sizeof(q));
                q.r.type = (uint8_t)t;
                memcpy(q.r.pos, reinterpret_cast<const void*>(ev + 0x18), 12);
                q.r.loud = *reinterpret_cast<const float*>(ev + 0x30);
                if (*reinterpret_cast<uintptr_t*>(ev) == vtFull)
                {
                    memcpy(q.r.flags, reinterpret_cast<const void*>(ev + 0x34), 6);
                    q.r.b3A = *reinterpret_cast<const uint8_t*>(ev + 0x3A);
                }
                MemoryBarrier();
                g_noiseCapHead = i + 1;
                InterlockedIncrement(&g_noiseMine[t & 7]);
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_noiseFaults);
    }
}
// Inside the board's tick, after it has aged its lists: posts the partner's noises as those of their body
static void NoiseApply(void* board)
{
    const uintptr_t her = g_partnerChr;
    const DWORD now = GetTickCount();
    while (g_noiseAppTail != g_noiseAppHead)
    {
        NoiseQ q = g_noiseAppQ[g_noiseAppTail & 127];
        MemoryBarrier();
        g_noiseAppTail++;
        if (!her || !g_noiseLive || !oNoisePost) continue;
        if (MsAge(q.ms, now) > 500)
        {
            InterlockedIncrement(&g_noiseStale);
            continue;
        } // Queued while the board stood still
        const NoiseRec& r = q.r;
        if (!(fabsf(r.pos[0]) < 1e5f && fabsf(r.pos[1]) < 1e5f && fabsf(r.pos[2]) < 1e5f && r.loud >= 0.0f &&
                r.loud <= 4.0f) ||
            (r.type != 0 && r.type != 1 && r.type != 2 && r.type != 4))
        {
            InterlockedIncrement(&g_noiseFaults);
            continue;
        }
        double gt = 0.0;
        uint32_t h[2] = {0, 0};
        if (!SafeCopy(g_base + RVA_GAME_TIME, &gt, 8) || !SafeCopy(her + 0x54, h, 8) || !(h[0] | h[1]))
        {
            InterlockedIncrement(&g_noiseFaults);
            continue;
        }
        __declspec(align(16)) uint8_t ev[0x40] = {};
        t_noisePosting = true;
        __try
        {
            reinterpret_cast<tNoiseCtor>(g_base + RVA_NOISE_CTOR)(
                ev, nullptr, r.type, r.pos, (float)gt, h, r.loud, r.flags, r.b3A);
            oNoisePost(board, nullptr, ev, 0);
            InterlockedIncrement(&g_noisePosted[r.type & 7]);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            InterlockedIncrement(&g_noiseFaults);
        }
        t_noisePosting = false;
    }
}
static void __fastcall hNoiseTick(void* board, void* edx) // The board's thread, once a frame: only counters and rings
{
    if (g_noiseCap && g_noiseOn) NoiseCapture(reinterpret_cast<uintptr_t>(board));
    oNoiseTick(board, edx);
    if (g_noiseAppTail != g_noiseAppHead) NoiseApply(board);
}
static void __fastcall hNoisePost(void* board, void* edx, void* ev, int replaceAll) // On the AI's threads: no I/O
{
    const uintptr_t her = g_partnerChr;
    if (her && !t_noisePosting && g_noiseLive &&
        reinterpret_cast<uintptr_t>(_ReturnAddress()) == g_base + RVA_STEP_POST_RET)
    { // A footstep
        uint32_t e[2] = {0, 0}, hh[2] = {0, 0};
        if (SafeCopy(reinterpret_cast<uintptr_t>(ev) + 0x28, e, 8) && SafeCopy(her + 0x54, hh, 8) && e[0] == hh[0] &&
            e[1] == hh[1])
        {
            InterlockedIncrement(&g_noiseHerSteps);
            InterlockedIncrement(&g_noiseHerDropped);
            return; // The partner's own footsteps are relayed instead
        }
    }
    oNoisePost(board, edx, ev, replaceAll);
}
static int InstallNoiseHooks(GameBase base)
{
    static const unsigned char t0[] = {
        0x83, 0xEC, 0x0C, 0xFF, 0x41, 0x20, 0x53, 0x55}; // sub esp, 0xC; inc [ecx+0x20]; push ebx; push ebp
    static const unsigned char p0[] = {0x6A, 0xFF, 0x68}; // push -1; push (the handler: relocated, not compared)
    static const unsigned char p7[] = {0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x50}; // mov eax, fs:[0]; push eax
    const uintptr_t t = base + RVA_NOISE_TICK, p = base + RVA_NOISE_POST;
    int r = 0;
    if (BytesAt(p, p0, 3) && BytesAt(p + 7, p7, 7) &&
        MH_CreateHook(reinterpret_cast<LPVOID>(p), reinterpret_cast<LPVOID>(&hNoisePost),
            reinterpret_cast<LPVOID*>(&oNoisePost)) == MH_OK &&
        MH_EnableHook(reinterpret_cast<LPVOID>(p)) == MH_OK)
        r |= 2;
    if ((r & 2) && BytesAt(t, t0, 8) &&
        MH_CreateHook(reinterpret_cast<LPVOID>(t), reinterpret_cast<LPVOID>(&hNoiseTick),
            reinterpret_cast<LPVOID*>(&oNoiseTick)) == MH_OK &&
        MH_EnableHook(reinterpret_cast<LPVOID>(t)) == MH_OK)
        r |= 1; // The tick posts through the post's trampoline, so never without that hook
    g_noiseHooks = r;
    return r;
}

// ---- the main loop ----
static void NoisePoll(bool sameLevel) // The roles: the client captures, the host posts
{
    g_noiseCap = !g_isHost && g_noiseOn && g_noiseHooks == 3 && sameLevel && cooplink::Ready();
    g_noiseLive = g_isHost && g_noiseOn && g_noiseHooks == 3 && sameLevel && g_partnerChr != 0;
    if (!g_noiseCap) g_noiseCapTail = g_noiseCapHead; // Nothing old goes out when it starts again
}
static void NoiseSend() // The client: sends this player's noises, at most 16 in a packet
{
    while (g_noiseCapTail != g_noiseCapHead)
    {
        NoiseMsg m;
        memset(&m, 0, sizeof(m));
        NetHeader(m.h, NK_NOISE);
        while (m.n < 16 && g_noiseCapTail != g_noiseCapHead)
        {
            m.r[m.n++] = g_noiseCapQ[g_noiseCapTail & 127].r;
            MemoryBarrier();
            g_noiseCapTail++;
        }
        const int len = (int)(sizeof(NetHdr) + 4 + m.n * sizeof(NoiseRec));
        if (cooplink::SendReliable(&m, len))
        {
            InterlockedIncrement(&g_noiseSentPkt);
            InterlockedExchangeAdd(&g_noiseSent, m.n);
        }
    }
}
static void NoiseOnPacket(const unsigned char* p, int n) // The host: the partner's noises, for the board's next tick
{
    if (!g_isHost || n < (int)(sizeof(NetHdr) + 4)) return;
    NoiseMsg m;
    memset(&m, 0, sizeof(m));
    memcpy(&m, p, n < (int)sizeof(m) ? n : (int)sizeof(m));
    const int k = m.n > 16 ? 16 : m.n;
    if (n < (int)(sizeof(NetHdr) + 4 + k * sizeof(NoiseRec))) return;
    const DWORD now = GetTickCount();
    for (int i = 0; i < k; i++)
    {
        InterlockedIncrement(&g_noiseRecv);
        if (!g_noiseLive) continue;
        const long h = g_noiseAppHead;
        if (h - g_noiseAppTail >= 128)
        {
            InterlockedIncrement(&g_noiseFull);
            continue;
        }
        NoiseQ& q = g_noiseAppQ[h & 127];
        q.r = m.r[i];
        q.ms = now;
        MemoryBarrier();
        g_noiseAppHead = h + 1;
    }
}
static void NoiseStatsLine() // Part of the statistics that are logged every 30 s
{
    if (!g_isHost && (g_noiseMine[0] | g_noiseMine[1] | g_noiseMine[2] | g_noiseMine[4]))
        printf(
            "[noise] client: your noises sent to the host %ld in %ld packets (taken: movement %ld, weapons %ld, the tracker's range %ld, impacts %ld) | ring full %ld, faults %ld\n",
            (long)g_noiseSent, (long)g_noiseSentPkt, (long)g_noiseMine[0], (long)g_noiseMine[1], (long)g_noiseMine[2],
            (long)g_noiseMine[4], (long)g_noiseFull, (long)g_noiseFaults);
    if (g_isHost && (g_noiseRecv || g_noiseHerSteps))
        printf(
            "[noise] host: the partner's noises %ld received, posted as hers: movement %ld, weapons %ld, the tracker's range %ld, impacts %ld | stale %ld, ring full %ld, faults %ld | her own footsteps dropped %ld\n",
            (long)g_noiseRecv, (long)g_noisePosted[0], (long)g_noisePosted[1], (long)g_noisePosted[2],
            (long)g_noisePosted[4], (long)g_noiseStale, (long)g_noiseFull, (long)g_noiseFaults,
            (long)g_noiseHerDropped);
}
