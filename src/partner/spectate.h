#pragma once
// What becomes of the other player when one of the two dies. There are two modes.
//
// - The death sync (the default, in the second half of this file): a death is game over for both. The survivor first
//   watches it to its end.
// - The spectator mode (coop.ini relay_spectate = 1 on both machines; off by default, because a dead player has no way
//   back into the game): a player who dies watches through the partner's camera while the partner plays on.
//
// In the spectator mode the countdown to the game over's menu is held (hGoTick). The partner sends their rendered
// camera, which is written into this game's camera in every frame (hCamPush), and the death's fade to black is taken
// back (SpecStopDeath). The partner's area stays loaded here through a viewpoint in the partner's zone. The partner's
// body plays on here, and this player's body dies on the partner's machine (health.h).
#include "partner/health.h"
#include "world/follow.h"
#include "partner/kills.h" // For its hook on the screen-effect broadcaster

// VA 0x778890 __thiscall(GF+0x34), plain ret: the countdown of a game over, called in every frame of it. GF, the game
// flow, is *(Main+0x48).
#define RVA_GO_TICK 0x378890
// VA 0x432300 __thiscall(*(Main+0x58)), plain ret: pushes the camera to the renderer (the engine's CAMERA_UPDATE)
#define RVA_CAM_PUSH 0x032300
#define RVA_FX_BCASTER 0x12ED2FC // VA 0x16ED2FC: a pointer to the screen-effect broadcaster
#define OFF_MAIN_CAMMGR 0x58
// g_specCfg (coop.ini relay_spectate) and g_partnerSpecOn (the partner's) are in session.h. Spectating runs only with
// both on.
static volatile int g_specHooks = 0; // What is hooked: bit 0 the countdown, bit 1 the camera's push
static volatile bool g_specPartnerOk = false; // Main loop: the partner is alive, connected and in this level
static volatile DWORD g_specDeadMs = 0; // Main loop: when this machine's player died (0: alive)
static volatile long g_specHeld = 0, g_specViews = 0, g_specCamFrames = 0, g_specCamStale = 0, g_specCamSent = 0,
                     g_specCamRecv = 0, g_specStopDeath = 0, g_specVp = 0, g_specFaults = 0, g_specEnded = 0,
                     g_specCamOld = 0;
static volatile long g_specStopWant = 0;
// One camera: the partner's, for the view (the main loop writes it, the camera's push reads it), or this machine's own,
// for the partner (the other way round). ver is odd while it is written. ms: when it came (this machine's clock). sms:
// when it was rendered (the partner's clock).
struct SpecCam
{
    volatile long ver;
    float xf[10];
    DWORD ms;
    uint32_t sms;
};
// The partner's newest camera and the one before it (the view is between the two), and this machine's own
static SpecCam g_specIn = {}, g_specPrev = {}, g_specMine = {};
static void SpecCamWrite(SpecCam& c, const float* xf, DWORD ms, uint32_t sms = 0)
{
    InterlockedIncrement(&c.ver);
    memcpy(c.xf, xf, 40);
    c.ms = ms;
    c.sms = sms;
    InterlockedIncrement(&c.ver);
}
static bool SpecCamRead(const SpecCam& c, float* xf, DWORD* ms, uint32_t* sms = nullptr)
{
    for (int k = 0; k < 4; k++)
    {
        const long v = c.ver;
        if (v & 1) continue;
        MemoryBarrier();
        memcpy(xf, const_cast<const float*>(c.xf), 40);
        *ms = c.ms;
        if (sms) *sms = c.sms;
        MemoryBarrier();
        if (c.ver == v) return true;
    }
    return false;
}
static volatile bool g_specGaveUp = false; // Main loop: the backslash key has ended the view
static inline bool SpecLocalDead()
{
    const uintptr_t me = g_localChr ? g_localChr : LocalPlayer();
    return me && ChrDead(me);
}
static inline bool SpecHolding()
{
    return g_specCfg && g_specPartnerOk && g_specDeadMs != 0 && !g_specGaveUp;
}
static inline bool SpecDeadFor(DWORD now, long ms)
{
    const DWORD d = g_specDeadMs;
    return d != 0 && (long)(now - d) >= ms;
} // Signed: a stamp can lie a moment in the future, which is no huge age
// The view starts this long after the death. The death's own fade to black begins 5 s after it, and an Alien's kill in
// first person runs for about 4 to 6 s. So the death plays out whole, the screen goes black, and the partner's view
// fades in (StopDeath, then ResetDeath's fade-in).
static const long kSpecViewMs = 5500;

// ---- the view, in the camera's push (engine thread, no I/O) ----
// The partner's camera is where their own first-person eyes are. The body here plays third-person animations, whose
// head sits a little ahead of those eyes, so from there one would see the back of her head. The view keeps the
// partner's own turn, height and field of view, and moves forward along her facing until it is in front of her face.
// Where her head is, the _HEAD object of her sound emitter tells: the engine keeps it on the head bone. The cameras
// come about 30 times a second, so each frame is between the last two, one interval behind the newest.
#define SPEC_OFF_SND_HEAD (0x11A0 + 0x180) // Her sound emitter's _HEAD object (wwvoice.h): its position is at +0x10
static const float kSpecFront = 0.22f; // In metres, from the head's centre to the camera (the face: about 0.15)
static volatile long g_specLerp = 0, g_specPushed = 0, g_specPushCm = 0, g_specAhead = 0, g_specNoHead = 0;
// From a to b: the place and the turn. The field of view, near and far are b's.
static void SpecBetween(float* xf, const float* a, const float* b, float t)
{
    for (int k = 4; k < 7; k++) xf[k] = a[k] + (b[k] - a[k]) * t;
    float d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    const float s = d < 0.0f ? -1.0f : 1.0f; // The short way round
    float q[4], n = 0.0f;
    for (int k = 0; k < 4; k++)
    {
        q[k] = a[k] * (1.0f - t) + s * b[k] * t;
        n += q[k] * q[k];
    }
    n = n > 1e-8f ? 1.0f / sqrtf(n) : 1.0f;
    for (int k = 0; k < 4; k++) xf[k] = q[k] * n;
    for (int k = 7; k < 10; k++) xf[k] = b[k];
}
static void SpecInFrontOfHer(float* xf)
{
    const uintptr_t her = g_copy[COPY_PARTNER].chr;
    if (!her) return;
    uintptr_t ho = 0;
    float hp[3], bp[3], yaw = 0.0f;
    if (!SafeRead(her + SPEC_OFF_SND_HEAD, &ho) || ho < 0x10000 || !SafeCopy(ho + 0x10, hp, 12) ||
        !SafeCopy(her + OFF_CHR_POS, bp, 12) || !SafeCopy(her + OFF_CHR_YAW, &yaw, 4))
    {
        InterlockedIncrement(&g_specNoHead);
        return;
    }
    const float dx = hp[0] - bp[0], dy = hp[1] - bp[1], dz = hp[2] - bp[2];
    if (!(dy > 0.2f) || dx * dx + dy * dy + dz * dz > 6.25f)
    {
        InterlockedIncrement(&g_specNoHead);
        return;
    } // Her head has to be on her body: more than 0.2 m above its position and within 2.5 m of it
    const float fx = sinf(yaw), fz = cosf(yaw); // Her facing: +Z at yaw 0
    const float t = (hp[0] - xf[4]) * fx + (hp[2] - xf[6]) * fz + kSpecFront;
    if (!(t > 0.0f))
    {
        InterlockedIncrement(&g_specAhead);
        return;
    } // The camera is in front of her face already
    const float m = t < 1.0f ? t : 1.0f; // Never more than a metre
    xf[4] += fx * m;
    xf[6] += fz * m;
    InterlockedIncrement(&g_specPushed);
    InterlockedExchangeAdd(&g_specPushCm, (long)(m * 100.0f + 0.5f));
}
static bool SpecView(float* xf, DWORD now) // The view of this frame. False if the partner's camera isn't fresh.
{
    float b[10], a[10];
    DWORD bms = 0, ams = 0;
    uint32_t bs = 0, as = 0;
    if (!SpecCamRead(g_specIn, b, &bms, &bs) || !bms || (long)(now - bms) >= 600) return false;
    memcpy(xf, b, 40);
    if (SpecCamRead(g_specPrev, a, &ams, &as) && ams && bs > as && bs - as < 250)
    { // One interval behind the newest: at a when b arrives, at b one interval later
        float t = (float)(long)(now - bms) / (float)(bs - as);
        if (t > 1.0f) t = 1.0f;
        if (t < 0.0f) t = 0.0f;
        SpecBetween(xf, a, b, t);
        InterlockedIncrement(&g_specLerp);
    }
    SpecInFrontOfHer(xf);
    return true;
}

typedef void(__fastcall* tThis0)(void* self, void* edx);
static tThis0 oGoTick = nullptr, oCamPush = nullptr;
// The countdown to the game over's menu, called in every frame of it. The player's OnDead (VA 0x7B88F0) arms it (the
// game flow's state, GF+8 = 5): 2 s, or 6 s after a facehugger. At its end it pauses the world (pause reason 2) and
// opens the menu. It is held only while this machine's player is dead (their health component's state 4), never for a
// mission that a script failed. When the partner dies too or is gone, it goes on, and the game's own menu comes.
static void __fastcall hGoTick(void* go, void* edx)
{
    if ((SpecHolding() || g_dsHold) && SpecLocalDead())
    {
        InterlockedIncrement(&g_specHeld);
        return;
    } // The countdown waits, the world runs on: this player spectates, or the partner watches this death
    oGoTick(go, edx);
}
// Test builds only: a camera set by the test program, {on, quat, pos, half the field of view or 0}. The player's own is
// put back after each frame's push.
#ifdef COOP_TEST
extern "C" __declspec(dllexport) volatile float g_coopTestCam[9] = {};
static bool TestCamPush(void* cm, void* edx, uintptr_t cam)
{
    if (!(g_coopTestCam[0] > 0.5f)) return false;
    __try
    {
        float keep[10], xf[10];
        memcpy(keep, reinterpret_cast<const void*>(cam + 0x2C), 40);
        memcpy(xf, keep, 40);
        for (int k = 0; k < 7; k++) xf[k] = g_coopTestCam[1 + k];
        if (g_coopTestCam[8] > 0.0f) xf[7] = g_coopTestCam[8];
        const uint8_t a = *reinterpret_cast<uint8_t*>(cam + 0x155), b = *reinterpret_cast<uint8_t*>(cam + 0x156);
        memcpy(reinterpret_cast<void*>(cam + 0x2C), xf, 40);
        *reinterpret_cast<uint8_t*>(cam + 0x155) = 0;
        *reinterpret_cast<uint8_t*>(cam + 0x156) = 0;
        oCamPush(cm, edx);
        memcpy(reinterpret_cast<void*>(cam + 0x2C), keep, 40);
        *reinterpret_cast<uint8_t*>(cam + 0x155) = a;
        *reinterpret_cast<uint8_t*>(cam + 0x156) = b;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
    return true;
}
#endif
static void __fastcall hCamPush(void* cm, void* edx) // CAMERA_UPDATE, called in every frame: no I/O
{
    const uintptr_t m = reinterpret_cast<uintptr_t>(cm);
    uintptr_t cam = 0;
    __try
    {
        cam = *reinterpret_cast<uint8_t*>(m + 0x221) ? *reinterpret_cast<uintptr_t*>(m + 0x1F0)
                                                     : *reinterpret_cast<uintptr_t*>(m + 0x1D8);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        cam = 0;
    }
    if (cam < 0x10000)
    {
        oCamPush(cm, edx);
        return;
    }
#ifdef COOP_TEST
    if (TestCamPush(cm, edx, cam)) return;
#endif
    const DWORD now = GetTickCount();
    if (g_specViews && SpecHolding() && SpecDeadFor(now, kSpecViewMs))
    {
        // Spectating: the partner's camera ({quat, pos, fov, near, far}, 10 floats at cam+0x2C), if it is fresh, is
        // written into the rendered one: cm+0x1D8, or cm+0x1F0 with the free camera on. The camera's corpse-zone flags
        // (+0x155, +0x156) are cleared for the call, so that the renderer culls from where the camera is. The audio
        // listener follows the rendered camera by itself.
        float xf[10];
        if (SpecView(xf, now))
        {
            uint8_t f155 = 0, f156 = 0;
            bool wrote = false;
            __try
            {
                f155 = *reinterpret_cast<uint8_t*>(cam + 0x155);
                f156 = *reinterpret_cast<uint8_t*>(cam + 0x156);
                memcpy(reinterpret_cast<void*>(cam + 0x2C), xf, 40);
                *reinterpret_cast<uint8_t*>(cam + 0x155) = 0;
                *reinterpret_cast<uint8_t*>(cam + 0x156) = 0;
                wrote = true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                InterlockedIncrement(&g_specFaults);
            }
            oCamPush(cm, edx);
            if (wrote)
            {
                __try
                {
                    *reinterpret_cast<uint8_t*>(cam + 0x155) = f155;
                    *reinterpret_cast<uint8_t*>(cam + 0x156) = f156;
                }
                __except (EXCEPTION_EXECUTE_HANDLER)
                {
                }
                InterlockedIncrement(&g_specCamFrames);
            }
            return;
        }
        InterlockedIncrement(&g_specCamStale);
    }
    else if (g_partner.spect)
    { // The partner spectates: this machine's own rendered camera, for them (its behaviours have written it by now)
        float xf[10];
        bool ok = false;
        __try
        {
            memcpy(xf, reinterpret_cast<const void*>(cam + 0x2C), 40);
            ok = true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
        if (ok) SpecCamWrite(g_specMine, xf, now);
    }
    oCamPush(cm, edx);
}
static int InstallSpectateHooks(GameBase base)
{
    static const unsigned char pGo[] = {
        0x56, 0x8B, 0xF1, 0x8B, 0x46, 0x04, 0x85, 0xC0}; // push esi; mov esi,ecx; mov eax,[esi+4]; test eax,eax
    static const unsigned char pCam[] = {
        0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x81, 0xEC}; // push ebp; mov ebp,esp; and esp,-16; sub esp,0x174
    static const unsigned char pFx[] = {
        0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xC0, 0x83, 0xEC}; // push ebp; mov ebp,esp; and esp,-64; sub esp,0x34
    int r = 0;
    const uintptr_t g = base + RVA_GO_TICK, c = base + RVA_CAM_PUSH;
    if (!oFxBcast && !BytesAt(base + RVA_FX_BCAST, pFx, 8))
        return 0; // The view needs it to end the black screen. If kills.h has hooked it, its bytes were checked there.
    if (BytesAt(g, pGo, 8) &&
        MH_CreateHook(reinterpret_cast<LPVOID>(g), reinterpret_cast<LPVOID>(&hGoTick),
            reinterpret_cast<LPVOID*>(&oGoTick)) == MH_OK &&
        MH_EnableHook(reinterpret_cast<LPVOID>(g)) == MH_OK)
        r |= 1;
    if (BytesAt(c, pCam, 8) &&
        MH_CreateHook(reinterpret_cast<LPVOID>(c), reinterpret_cast<LPVOID>(&hCamPush),
            reinterpret_cast<LPVOID*>(&oCamPush)) == MH_OK &&
        MH_EnableHook(reinterpret_cast<LPVOID>(c)) == MH_OK)
        r |= 2;
    g_specHooks = r;
    return r;
}

// ---- the end of the black screen, and the partner's zone in every frame (engine thread, EngineTick) ----
// A death's own fade to black comes 5 s after StartDeath (Health_Damage_Death.TriggerDeath: a LogicDelay of 5 s, then
// ScreenFadeOutToBlackTimed). "StopDeath" (number 5 to the screen-effect broadcaster, under the script lock) ends it:
// ResetDeath fades the screen back in (after 1 s, over 1.5 s). The broadcaster takes one StopDeath for each StartDeath
// (its +0x42, cleared by the first). The view sends one as it starts, 5.5 s after the death. It sends two more, 7.5 s
// and 10 s after the death, with +0x42 set again, in case the fade came after the first.
static volatile long g_specStopForced = 0;
static void SpecStopDeath(bool again)
{
    uintptr_t fx = 0;
    if (!SafeRead(g_base + RVA_FX_BCASTER, &fx) || !fx) return;
    LPCRITICAL_SECTION cs = reinterpret_cast<LPCRITICAL_SECTION>(g_base + RVA_SCRIPT_LOCK);
    EnterCriticalSection(cs);
    __try
    {
        if (again && !*reinterpret_cast<uint8_t*>(fx + 0x42))
        {
            *reinterpret_cast<uint8_t*>(fx + 0x42) = 1;
            InterlockedIncrement(&g_specStopForced);
        } // +0x42: the broadcaster's "death on"
        reinterpret_cast<tThisU>(g_base + RVA_FX_BCAST)(reinterpret_cast<void*>(fx), nullptr, 5);
        InterlockedIncrement(&g_specStopDeath);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_specFaults);
    }
    LeaveCriticalSection(cs);
}
static void SpectateTick()
{
    if (!SpecHolding()) return;
    if (g_specStopWant)
    {
        InterlockedExchange(&g_specStopWant, 0);
        SpecStopDeath(false);
    }
    { // Again, after the death's own fade
        static DWORD s_for = 0;
        static int s_again = 0;
        const DWORD d = g_specDeadMs;
        if (d != s_for)
        {
            s_for = d;
            s_again = 0;
        }
        const long age = (long)(GetTickCount() - d);
        if (g_specViews && ((s_again == 0 && age >= 7500) || (s_again == 1 && age >= 10000)))
        {
            s_again++;
            SpecStopDeath(true);
        }
    }
    const uint32_t pz = g_partner.zone;
    uint32_t mine = 0;
    if (g_localChr) SafeCopy(g_localChr + 0x1B0, &mine, 4);
    if (pz && pz != 0xFFFFFFFFu && pz != mine)
    {
        uintptr_t zm = 0;
        if (SafeRead(g_base + RVA_ZONE_MGR, &zm) && zm)
        {
            __try
            {
                reinterpret_cast<tSetVpZone>(g_base + RVA_SET_VP_ZONE)(reinterpret_cast<void*>(zm), nullptr, 0, pz);
                InterlockedIncrement(&g_specVp);
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                InterlockedIncrement(&g_specFaults);
            }
        }
    }
}

// ---- the main loop: the state, the camera out and in, the log ----
#pragma pack(push, 1)
struct SpecCamMsg
{
    NetHdr h;
    float xf[10];
    uint32_t ms;
};
#pragma pack(pop)
static void SpectatePoll()
{
    const DWORD now = GetTickCount();
    const bool partnerHere = g_partner.seen && now - g_partner.lastMs < 5000 && g_partner.inLevel && g_levelName[0] &&
                             !_stricmp(g_partner.level, g_levelName);
    g_specPartnerOk = SpectateBoth() && (g_specHooks & 1) && cooplink::HasPeer() && partnerHere && !g_partner.dead;
    const bool dead = SpecLocalDead();
    if (dead && !g_specDeadMs)
        g_specDeadMs = now ? now : 1; // 0 means alive, and `now | 1` could lie a millisecond in the future
    if (!dead)
    {
        g_specDeadMs = 0;
        g_specGaveUp = false;
    }
    { // The backslash key while watching, with the game in front: stop watching. This player's own game over goes on.
        static bool s_was = false;
        const bool down = (GetAsyncKeyState(VK_OEM_5) & 0x8000) != 0;
        DWORD pid = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        if (down && !s_was && g_specViews && pid == GetCurrentProcessId() && !g_specGaveUp)
        {
            g_specGaveUp = true;
            printf("[spectate] you stopped watching (the backslash key): your game over goes on\n");
        }
        s_was = down;
    }
    const bool view = SpecHolding() && dead && SpecDeadFor(now, kSpecViewMs);
    if (view != (g_specViews != 0))
    {
        if (view)
        {
            InterlockedExchange(&g_specViews, 1);
            InterlockedExchange(&g_specStopWant, 1);
            printf(
                "[spectate] you died: you watch your partner until they die too (no game over while they play on)\n");
        }
        else
        {
            InterlockedExchange(&g_specViews, 0);
            InterlockedIncrement(&g_specEnded);
            if (!dead)
                printf("[spectate] you are alive again\n");
            else if (!g_specGaveUp)
                printf("[spectate] %s: your game over goes on\n",
                    !partnerHere ? "the partner left your level" : "the partner died too");
        }
    }
    g_specOn = g_specViews != 0; // The status tells the partner, who then sends their camera
    if (g_partner.spect && (g_specHooks & 2) && cooplink::Ready())
    { // The partner watches: this machine's camera, about 30 times a second
        static DWORD s_last = 0;
        float xf[10];
        DWORD ms = 0;
        if (now - s_last >= 33 && SpecCamRead(g_specMine, xf, &ms) && ms && MsAge(ms, now) < 200)
        {
            s_last = now;
            SpecCamMsg m;
            NetHeader(m.h, NK_SPECCAM);
            memcpy(m.xf, xf, 40);
            m.ms = NowMs();
            if (cooplink::SendNow(&m, (int)sizeof(m))) InterlockedIncrement(&g_specCamSent);
        }
    }
}
static void SpectateOnPacket(const unsigned char* p, int n) // Main loop: the partner's camera
{
    if (n < (int)sizeof(SpecCamMsg)) return;
    SpecCamMsg m;
    memcpy(&m, p, sizeof(m));
    for (int k = 0; k < 10; k++)
        if (!(m.xf[k] == m.xf[k]) || fabsf(m.xf[k]) > 1e6f) return; // No NaN, nothing absurd
    float last[10];
    DWORD lms = 0;
    uint32_t ls = 0;
    const bool had = SpecCamRead(g_specIn, last, &lms, &ls) && lms && (long)(GetTickCount() - lms) < 2000;
    if (had && (int32_t)(m.ms - ls) <= 0)
    {
        InterlockedIncrement(&g_specCamOld);
        return;
    } // Out of order: older than the newest
    if (had) SpecCamWrite(g_specPrev, last, lms, ls);
    SpecCamWrite(g_specIn, m.xf, GetTickCount(), m.ms);
    InterlockedIncrement(&g_specCamRecv);
}
static void SpectateStatsLine() // Part of the statistics logged every 30 s
{
    if (!(g_specHeld | g_specCamSent | g_specCamRecv | g_specEnded)) return;
    printf(
        "[spectate] the game over held %ld frames | the partner's view: %ld frames shown (%ld without a fresh camera), %ld cameras in (%ld out of order), %ld of yours sent | black screen ended %ld (%ld of them re-armed after the death's own fade), the partner's area kept %ld frames | faults %ld\n",
        (long)g_specHeld, (long)g_specCamFrames, (long)g_specCamStale, (long)g_specCamRecv, (long)g_specCamOld,
        (long)g_specCamSent, (long)g_specStopDeath, (long)g_specStopForced, (long)g_specVp, (long)g_specFaults);
    if (g_specCamFrames)
        printf(
            "[spectate]   the view: %ld frames between the partner's last two cameras | in front of her face: moved %ld frames (%.2f m on average), already in front %ld, her head not found %ld\n",
            (long)g_specLerp, (long)g_specPushed,
            g_specPushed ? (double)g_specPushCm / 100.0 / (double)g_specPushed : 0.0, (long)g_specAhead,
            (long)g_specNoHead);
}

// ---- the death sync: a death is game over for both ----
// Unless both machines spectate, a partner's death is this player's game over too, and each machine reloads its own
// save. The survivor lives on and sees the death to its end. Then the game is over for them as well, alive, by the
// game's own call for a failed mission: VA 0x7A1460 __thiscall(game flow, u8 level tips, u8 default tips) ret 8, which
// the script node GameOver calls (StartDeath to the screen effects, the countdown, the menu).
//
// - The survivor (main loop): what counts is the change, the partner's status turning dead after it was seen alive in a
//   level, while this player is alive in a running level. So a partner who is still dead after this player's own
//   reload, or was dead when the link came up, ends nobody's game. The survivor watches for kWatchMinMs at least, until
//   the kill has been over here for kWatchAfterMs (KillPlays), and for kWatchMaxMs at most. Only time in which the
//   world runs counts. Then the engine thread makes the game over. It also comes when the partner is back already: they
//   continued first, and this world has to go back with theirs. It doesn't come when this player died meanwhile or
//   loaded something, or the partner left for the menu. Until then no checkpoint of this player's own is saved
//   (hSaveNotNow): the partner goes back to the last one that both have.
// - The dead player: their countdown waits (hGoTick) while the partner watches, which the status says, for kHoldMaxMs
//   at most. At its end their machine's world would stand still, and the host's NPCs with it, in the middle of the kill
//   that the other one looks at.
// - If the game's call isn't as disassembled, the survivor is killed at once instead: Character::Kill (VA 0x7D0C10),
//   then SetHealth 0.
//
// coop.ini relay_death_sync = 0 on either machine turns it off for both: each player's own game over. g_dsCfg,
// g_partnerDsOn, g_dsWatch, g_selfOver and PartnerOver are in session.h.
#define RVA_GAME_OVER 0x3A1460 // VA 0x7A1460
static const long kWatchMinMs = 6000, kWatchAfterMs = 2500, kWatchMaxMs = 16000, kHoldAskMs = 4000, kHoldMaxMs = 22000;
typedef void(__fastcall* tGameOver)(void* flow, void* edx, uint32_t levelTips, uint32_t defaultTips);
// The survivor can get the game over without dying: the game's call is as disassembled, and the countdown is hooked
static volatile bool g_dsAlive = false;
static volatile long g_dsWant = 0;
static volatile uintptr_t g_dsWantChr = 0;
static volatile long g_dsWantLv = 0; // The main loop's request to the engine thread, for this player in this level
static volatile long g_dsEdges = 0, g_dsAsked = 0, g_dsOver = 0, g_dsKilled = 0, g_dsForced = 0, g_dsMissed = 0,
                     g_dsAlready = 0, g_dsStale = 0, g_dsFaults = 0, g_dsWatched = 0, g_dsWatchLeft = 0,
                     g_dsWatchMs = 0, g_dsKillMs = 0, g_dsHolds = 0, g_dsHeldOut = 0;
static inline bool DeathSyncOn()
{
    return g_dsCfg && g_partnerDsOn && !SpectateBoth();
}
// Before a checkpoint of the script saves, it asks whether it may (VA 0x5A24A0: the player isn't in the Alien's hands
// or protected by a script, and so on). If not, the script goes on as if it had saved. The last checkpoint of a level
// doesn't ask. A save that the partner made while they lived may still wait here for its moment (bus.h): that one
// goes through.
#define RVA_SAVE_NOT_NOW 0x1A24A0 // VA 0x5A24A0 __thiscall(checkpoint, its handle) ret 4 -> bool: not now
typedef uint8_t(__fastcall* tSaveNotNow)(void* cp, void* edx, uint32_t handle);
static tSaveNotNow oSaveNotNow = nullptr;
static bool g_dsSaveHook = false;
static volatile long g_dsNotSaved = 0;
// Before a lift or a train changes the level, the script keeps the state of the one they leave, for the way back: a
// checkpoint too, but of the type MISSION_TEMP_STATE (3) and only in memory. That one isn't left out, or the level
// would start anew when they come back.
#define RVA_SAVE_TYPE 0x4EAA20 // VA 0x8EAA20 __thiscall(checkpoint + 14h, its handle) ret 4 -> its type
typedef uint32_t(__fastcall* tSaveType)(void* cp14, void* edx, uint32_t handle);
static bool KeepsLevel(void* cp, uint32_t handle)
{
    __try
    {
        const auto type = reinterpret_cast<tSaveType>(g_base + RVA_SAVE_TYPE);
        return type(static_cast<uint8_t*>(cp) + 0x14, nullptr, handle) == 3;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_dsFaults);
        return false;
    }
}
static uint8_t __fastcall hSaveNotNow(void* cp, void* edx, uint32_t handle) // Engine thread
{
    const DWORD go = g_svGoMs;
    if ((g_dsWatch || g_dsWant || g_myStage == STAGE_OVER) && !(go && MsAge(go, GetTickCount()) < 1500) &&
        !KeepsLevel(cp, handle))
    {
        InterlockedIncrement(&g_dsNotSaved);
        return 1;
    }
    return oSaveNotNow(cp, edx, handle);
}
static bool InstallDeathWatch(GameBase base) // After InstallSpectateHooks, whose hGoTick holds the dead one's countdown
{
    static const unsigned char p0[] = {0x6A, 0xFF, 0x68}, p24[] = {0x8B, 0xF1, 0x8D, 0xBE, 0xDC, 0x01, 0x00, 0x00},
                               p43[] = {0x83, 0x7E, 0x08, 0x05}, pE[] = {0xC2, 0x08, 0x00};
    // push -1; push <handler> | mov esi,ecx; lea edi,[esi+1DCh] (the flow's lock) | cmp dword [esi+8],5 | ret 8
    const uintptr_t t = base + RVA_GAME_OVER;
    { // push esi; call the_player; mov esi,eax; test esi,esi; je | [+82h] xor al,al; pop esi; ret 4
        static const unsigned char s0[] = {0x56, 0xE8}, s6[] = {0x8B, 0xF0, 0x85, 0xF6, 0x74, 0x76},
                                   sE[] = {0x32, 0xC0, 0x5E, 0xC2, 0x04, 0x00};
        // The type's: push ebp; mov ebp,esp; sub esp,8 | mov eax,[ebp-4]; mov esp,ebp; pop ebp; ret 4
        static const unsigned char t0[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08},
                                   t27[] = {0x8B, 0x45, 0xFC, 0x8B, 0xE5, 0x5D, 0xC2, 0x04, 0x00};
        const uintptr_t s = base + RVA_SAVE_NOT_NOW, k = base + RVA_SAVE_TYPE;
        LPVOID at = reinterpret_cast<LPVOID>(s);
        g_dsSaveHook =
            BytesAt(s, s0, sizeof(s0)) && BytesAt(s + 6, s6, sizeof(s6)) && BytesAt(s + 0x82, sE, sizeof(sE)) &&
            BytesAt(k, t0, sizeof(t0)) && BytesAt(k + 0x27, t27, sizeof(t27)) &&
            MH_CreateHook(at, reinterpret_cast<LPVOID>(&hSaveNotNow), reinterpret_cast<LPVOID*>(&oSaveNotNow)) ==
                MH_OK &&
            MH_EnableHook(at) == MH_OK;
    }
    g_dsAlive = (g_specHooks & 1) && BytesAt(t, p0, sizeof(p0)) && BytesAt(t + 0x18, p24, sizeof(p24)) &&
                BytesAt(t + 0x2B, p43, sizeof(p43)) && BytesAt(t + 0x79, pE, sizeof(pE));
    return g_dsAlive;
}
// Test builds only, set by the test program: a game over here as the partner's death brings it, and this player's death
// with nobody at them
#ifdef COOP_TEST
extern "C" __declspec(dllexport) volatile long g_coopTestOver = 0;
extern "C" __declspec(dllexport) volatile long g_coopTestDie = 0;
static void TestSwitches()
{
    const uintptr_t me = g_localChr;
    if (!me || WorldStands()) return;
    if (InterlockedExchange(&g_coopTestOver, 0))
    {
        g_dsWantChr = me;
        g_dsWantLv = WorldVer();
        MemoryBarrier();
        InterlockedExchange(&g_dsWant, 1);
    }
    if (InterlockedExchange(&g_coopTestDie, 0))
    {
        __try
        {
            reinterpret_cast<tSetHealth>(g_base + RVA_SET_HEALTH)(
                reinterpret_cast<void*>(me + OFF_CHR_HC), nullptr, 0, nullptr);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }
}
#endif
static void DeathSyncTick() // Engine thread (EngineTick): no I/O
{
#ifdef COOP_TEST
    TestSwitches();
#endif
    if (!g_dsWant || WorldStands()) return; // In a menu or a movie: once the world runs on
    const uintptr_t me = g_localChr;
    if (g_dsWantChr != me || g_dsWantLv != WorldVer())
        InterlockedIncrement(&g_dsStale); // Another player or level by now, or they loaded a save
    else if (!me || ChrDead(me) || !ChrHealth(me))
        InterlockedIncrement(&g_dsAlready);
    else if (g_dsAlive)
    {
        uintptr_t m = 0, f = 0;
        uint32_t st = 0;
        if (SafeRead(g_base + RVA_MAIN, &m) && m && SafeRead(m + 0x48, &f) && f)
        {
            LPCRITICAL_SECTION cs = reinterpret_cast<LPCRITICAL_SECTION>(g_base + RVA_SCRIPT_LOCK);
            EnterCriticalSection(cs); // Its StartDeath goes to the script
            __try
            {
                reinterpret_cast<tGameOver>(g_base + RVA_GAME_OVER)(reinterpret_cast<void*>(f), nullptr, 1, 1);
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                InterlockedIncrement(&g_dsFaults);
            }
            LeaveCriticalSection(cs);
            SafeCopy(f + 8, &st, 4);
        }
        InterlockedIncrement(st == 5 ? &g_dsOver : &g_dsMissed);
    }
    else
    { // Without the game's call: this player is killed
        __try
        {
            (oChrKill ? oChrKill : reinterpret_cast<tChrKill>(g_base + RVA_CHR_KILL))(
                reinterpret_cast<void*>(me), nullptr, nullptr);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            InterlockedIncrement(&g_dsFaults);
        }
        if (ChrDead(me) || !ChrHealth(me))
            InterlockedIncrement(&g_dsKilled);
        else
        {
            __try
            {
                reinterpret_cast<tSetHealth>(g_base + RVA_SET_HEALTH)(
                    reinterpret_cast<void*>(me + OFF_CHR_HC), nullptr, 0, nullptr);
            } // Through the hook on it, so that the partner is told (health.h)
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                InterlockedIncrement(&g_dsFaults);
            }
            InterlockedIncrement(ChrDead(me) || !ChrHealth(me) ? &g_dsForced : &g_dsMissed);
        }
    }
    MemoryBarrier();
    InterlockedExchange(&g_dsWant, 0);
}
// The player who watches is out of harm for those seconds. Nothing hurts them (chr+0x2E8, a bit for each reason: with
// any of them set the damage call returns at once) and, on the host, no NPC has them for a target (chr+0x2EB: the
// targets' validity test, VA 0x6E732F, drops them). The game itself gives these marks to a player who broke free of an
// android's hold (bit 0x10 of both). Bit 0x40 is used by nobody else.
static volatile long g_dsGuards = 0;
static void WatchGuardTick() // Engine thread (EngineTick)
{
    static uintptr_t s_me = 0, s_her = 0; // The characters that carry the mark
    const auto mark = [](uintptr_t chr, unsigned at, bool on) {
        uint8_t* const b = reinterpret_cast<uint8_t*>(chr + at);
        *b = (uint8_t)(on ? *b | 0x40 : *b & ~0x40);
    };
    __try
    {
        const uintptr_t pl = g_localChr, me = g_dsWatch ? pl : 0, her = g_isHost && g_partner.watch ? g_partnerChr : 0;
        if (pl && me != s_me)
        {
            if (s_me == pl)
            {
                mark(s_me, 0x2E8, false);
                mark(s_me, 0x2EB, false);
            }
            if (me)
            {
                mark(me, 0x2E8, true);
                mark(me, 0x2EB, true);
                InterlockedIncrement(&g_dsGuards);
            }
            s_me = me;
        }
        if (her != s_her)
        {
            if (s_her && s_her == g_partnerChr) mark(s_her, 0x2EB, false);
            if (her)
            {
                mark(her, 0x2EB, true);
                InterlockedIncrement(&g_dsGuards);
            }
            s_her = her;
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        s_me = 0;
        s_her = 0;
        InterlockedIncrement(&g_dsFaults);
    }
}
// Main loop, only reads: is the partner's death still played here? By their body (actions 71, 79, 70 and 63) or by
// whoever holds it (66 and 78). her: the body at the start of the watch, since a dead one leaves the list of NPCs.
static bool KillPlays(uintptr_t her)
{
    if (!her) return false;
    const auto runs = [](uintptr_t chr, uintptr_t* act) -> int {
        uint8_t t = 0, f = 0;
        return SafeRead(chr + OFF_CHR_ACTION, act) && *act >= 0x10000 && SafeCopy(*act + 0x1A, &t, 1) &&
                       SafeCopy(*act + 8, &f, 1) && !(f & 4)
                   ? t
                   : 0;
    };
    uintptr_t act = 0;
    const int t = runs(her, &act);
    // In the Alien's hands: the half's own "Start_Death" came (act+0xD8). One in a vent or on a ladder never finishes
    // after it.
    uint8_t done = 0;
    if (t == 63 || t == 70 || t == 71 || (t == 79 && SafeCopy(act + 0xD8, &done, 1) && !done)) return true;
    uintptr_t m = 0, cm = 0, arr = 0;
    uint32_t n = 0;
    if (!SafeRead(g_base + RVA_MAIN, &m) || !m || !SafeRead(m + OFF_MAIN_CHRMGR, &cm) || !cm ||
        !SafeRead(cm + OFF_CHRMGR_NPCS, &arr) || !arr || !SafeCopy(cm + OFF_CHRMGR_NPCCOUNT, &n, 4))
        return false;
    for (uint32_t i = 0; i < n && i < 64; i++)
    {
        uintptr_t c = 0, v = 0;
        if (!SafeRead(arr + 4 * i, &c) || !c || c == her) continue;
        const int k = runs(c, &act);
        if ((k == 66 || k == 78) && SafeRead(act + 0x44, &v) && v == her) return true;
    }
    return false;
}
static void DeathWatchPoll(DWORD now, bool linked) // Main loop: this player is alive, and their partner just died
{
    static uintptr_t s_chr = 0, s_her = 0;
    static long s_lv = 0, s_ran = 0, s_over = 0;
    static DWORD s_since = 0, s_last = 0;
    static bool s_asked = false, s_held = false;
    if (!g_dsWatch)
    {
        s_since = 0;
        return;
    }
    const uintptr_t me = LocalPlayer();
    if (g_dsWatch != s_since)
    {
        s_since = g_dsWatch;
        s_chr = me;
        s_her = g_copy[COPY_PARTNER].chr;
        s_lv = WorldVer();
        s_ran = 0;
        s_over = 0;
        s_last = now;
        s_asked = false;
        s_held = false;
        g_dsKillMs = 0;
    }
    if (s_asked)
    { // The engine thread is at it: the watch ends with it, so that both countdowns start together
        if (g_dsWant && me == s_chr && WorldVer() == s_lv && linked) return;
        g_dsWatch = 0;
        return;
    }
    const char* left = me != s_chr || WorldVer() != s_lv ? "your player or level changed"
                       : ChrDead(me)                     ? "you died too"
                       : !linked                         ? "nothing comes from your partner any more"
                       : !g_partner.inLevel && !g_partner.over
                           ? "your partner left the level"
                           : nullptr; // A partner without a player who is still at their game over will continue
    if (left)
    {
        g_dsWatch = 0;
        InterlockedIncrement(&g_dsWatchLeft);
        printf("[death]   %s: no game over from your partner's death\n", left);
        return;
    }
    const long dt = MsAge(s_last, now);
    if (dt < 30) return;
    s_last = now;
    if (!WorldStands())
    {
        s_ran += dt < 250 ? dt : 250;
        if (KillPlays(s_her))
        {
            s_held = true;
            s_over = 0;
            g_dsKillMs = s_ran;
        }
        else
            s_over += dt < 250 ? dt : 250;
    }
    const bool back = !PartnerOver();
    if (!back && !(s_ran >= kWatchMinMs && s_over >= kWatchAfterMs) && s_ran < kWatchMaxMs) return;
    s_asked = true;
    g_dsWatchMs = s_ran;
    InterlockedIncrement(&g_dsWatched);
    InterlockedIncrement(&g_dsAsked);
    g_dsWantChr = me;
    g_dsWantLv = WorldVer();
    MemoryBarrier();
    InterlockedExchange(&g_dsWant, 1);
    char how[64];
    if (s_held)
        sprintf_s(how, "their death played for %.1f s", g_dsKillMs / 1000.0);
    else
        strcpy_s(how, "nobody held them");
    printf("[death]   you saw %.1f s of it (%s%s): game over for you too\n", s_ran / 1000.0, how,
        back                   ? "; they are back already"
        : s_ran >= kWatchMaxMs ? "; it takes no longer than this"
                               : "");
}
static void DeathSyncPoll() // Main loop
{
    const DWORD now = GetTickCount();
    // A few seconds without a word from the partner are no end yet.
    const bool linked = g_partner.seen && cooplink::HasPeer() && MsAge(g_partner.lastMs, now) < 15000;
    static bool s_seenAlive = false, s_mine = false, s_watched = false;
    if (!linked)
        s_seenAlive = false;
    else if (g_partner.inLevel && !PartnerOver())
        s_seenAlive = true;
    else if (g_partner.dead && s_seenAlive)
    { // The partner's death
        s_seenAlive = false;
        InterlockedIncrement(&g_dsEdges);
        const uintptr_t me = LocalPlayer();
        if (SpectateBoth())
            printf("[death] your partner died: they watch you (the spectator mode)\n");
        else if (!g_dsCfg)
            printf("[death] your partner died: your game goes on (your coop.ini relay_death_sync = 0)\n");
        else if (!g_partnerDsOn)
            printf("[death] your partner died: your game goes on (their coop.ini relay_death_sync = 0)\n");
        else if (!me || !g_levelRunning)
            printf("[death] your partner died while you were loading: your game goes on\n");
        else if (g_selfOver)
            printf("[death] your partner died too\n");
        else if (g_dsAlive)
        {
            g_dsWatch = now ? now : 1;
            printf("[death] your partner died: you see it to its end, then the game is over for both\n");
        }
        else
        {
            g_dsWantChr = me;
            g_dsWantLv = WorldVer();
            MemoryBarrier();
            InterlockedExchange(&g_dsWant, 1);
            InterlockedIncrement(&g_dsAsked);
            printf("[death] your partner died: game over for you too (the death sync)\n");
        }
    }
    DeathWatchPoll(now, linked);
    { // This player's own death: their game over waits until the partner has seen it
        const uintptr_t me = LocalPlayer();
        const bool dead = me && ChrDead(me);
        const bool there = linked && g_partner.inLevel && g_partner.running && !PartnerOver() &&
                           !_stricmp(g_partner.level, g_levelName);
        if (dead && !s_mine && there && DeathSyncOn())
        {
            if (g_dsAlive)
            {
                g_dsHold = now ? now : 1;
                s_watched = false;
                InterlockedIncrement(&g_dsHolds);
            }
            printf("[death] you died: %s\n", g_dsAlive
                                                 ? "your partner sees it to its end, then the game is over for both"
                                                 : "game over for your partner too (the death sync)");
        }
        s_mine = dead;
        if (g_dsHold)
        {
            const long age = MsAge(g_dsHold, now);
            if (g_partner.watch) s_watched = true;
            const bool out = age > kHoldMaxMs;
            if (!dead || !there || out || (s_watched ? !g_partner.watch : age > kHoldAskMs))
            {
                g_dsHold = 0;
                if (out) InterlockedIncrement(&g_dsHeldOut);
                if (dead)
                    printf("[death]   your game over goes on after %.1f s: %s\n", age / 1000.0,
                        !there      ? "your partner's is up, or they left"
                        : out       ? "!! your partner watched too long"
                        : s_watched ? "your partner has seen it"
                                    : "!! your partner didn't say they watch");
            }
        }
    }
    { // What the engine thread did
        static long s_o = 0, s_k = 0, s_f = 0, s_m = 0, s_a = 0, s_s = 0, s_x = 0, s_n = 0;
        if (g_dsNotSaved != s_n)
        {
            s_n = g_dsNotSaved;
            printf(
                "[death]   a checkpoint of yours was left out: you both go back to the last one from before your partner's death\n");
        }
        if (g_dsOver != s_o)
        {
            s_o = g_dsOver;
            printf("[death]   the game is over for you too (the game's own call, your player alive)\n");
        }
        if (g_dsKilled != s_k)
        {
            s_k = g_dsKilled;
            printf("[death]   your player died (the game's own kill)\n");
        }
        if (g_dsForced != s_f)
        {
            s_f = g_dsForced;
            printf(
                "[death]   your player was out of the kill's reach (a script's invincibility or the difficulty): died by health 0\n");
        }
        if (g_dsMissed != s_m)
        {
            s_m = g_dsMissed;
            printf("[death]   !! the game over didn't take: your game goes on\n");
        }
        if (g_dsAlready != s_a)
        {
            s_a = g_dsAlready;
            printf("[death]   your player was dead or gone already\n");
        }
        if (g_dsStale != s_s)
        {
            s_s = g_dsStale;
            printf("[death]   the game over was dropped (your player or level changed): your game goes on\n");
        }
        if (g_dsFaults != s_x)
        {
            s_x = g_dsFaults;
            printf("[death]   !! the game over faulted (%ld)\n", (long)g_dsFaults);
        }
    }
}
static void DeathSyncStatsLine() // Part of the statistics logged every 30 s
{
    if (!(g_dsEdges | g_dsAsked | g_dsHolds)) return;
    printf(
        "[death] the death sync: the partner's deaths %ld, seen to their end %ld (the last: %.1f s, played for %.1f s; ended otherwise %ld), game over asked here %ld: over %ld, killed %ld (by health 0 %ld), not taken %ld, dead already %ld, dropped %ld | your own game over waited %ld times (too long %ld) | faults %ld\n",
        (long)g_dsEdges, (long)g_dsWatched, g_dsWatchMs / 1000.0, g_dsKillMs / 1000.0, (long)g_dsWatchLeft,
        (long)g_dsAsked, (long)g_dsOver, (long)(g_dsKilled + g_dsForced), (long)g_dsForced, (long)g_dsMissed,
        (long)g_dsAlready, (long)g_dsStale, (long)g_dsHolds, (long)g_dsHeldOut, (long)g_dsFaults);
}
