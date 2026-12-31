#pragma once
// Hides the partner's body while this player's camera is inside it.
//
// Both players start a mission on the same spot, and a narrow pod or a lift can put them on one again; each would then
// look through the inside of the other's head and hair. So while this machine's camera is within kOverlapIn of the
// body's axis, or in the head (which leans out of it), the body isn't drawn here; past kOverlapOut it is again. This is
// the game's own switch for a whole character's model, which its cutscenes use on the player: VA 0x698FC0 (no pass
// draws it) and VA 0x698E60. What the body holds goes with it (props.h asks g_herHidden); its torch's light, its voice
// and what the game's characters see of it stay as they are. It isn't hidden while a dead player watches through its
// eyes, because spectate.h keeps that view in front of its face. coop.ini relay_overlap = 0 turns it off.
#include "partner/props.h"
#include "partner/spectate.h"

// VA 0x698E60 __thiscall(Character + 0x3F0, bool 1 = not the player's own, u32 a part's name or 0 = all) ret 8
#define RVA_MODEL_SHOW 0x298E60
#define RVA_MODEL_HIDE 0x298FC0 // VA 0x698FC0 __thiscall(Character + 0x3F0, u32 a part's name or 0 = all) ret 4
#define OFF_CHR_MODEL 0x3F0
static const float kOverlapIn = 0.38f, kOverlapOut = 0.50f, kHeadIn = 0.30f, kHeadOut = 0.42f; // in metres
static volatile bool g_overlapOn = false; // coop.ini relay_overlap, and both functions are as disassembled
static volatile long g_olTimes = 0, g_olMs = 0, g_olFaults = 0;
typedef void(__fastcall* tModelShow)(void* model, void* edx, uint32_t notPlayer, uint32_t part);
typedef void(__fastcall* tModelHide)(void* model, void* edx, uint32_t part);

// was: the body is hidden already. It comes back only a little farther out, so it doesn't flicker at the limit.
static bool CameraInHer(uintptr_t chr, bool was)
{
    uintptr_t m = 0, cm = 0, cam = 0, ho = 0;
    uint8_t fr = 0;
    float c[3], b[3], h[3];
    if (!SafeRead(g_base + RVA_MAIN, &m) || m < 0x10000 || !SafeRead(m + 0x58, &cm) || cm < 0x10000 ||
        !SafeCopy(cm + 0x221, &fr, 1) || !SafeRead(cm + (fr ? 0x1F0 : 0x1D8), &cam) || cam < 0x10000 ||
        !SafeCopy(cam + 0x3C, c, 12) || !SafeCopy(chr + OFF_CHR_POS, b, 12))
        return false;
    const float dx = c[0] - b[0], dy = c[1] - b[1], dz = c[2] - b[2], r = was ? kOverlapOut : kOverlapIn;
    if (dy > -0.2f && dy < 2.1f && dx * dx + dz * dz < r * r) return true;
    if (!SafeRead(chr + SPEC_OFF_SND_HEAD, &ho) || ho < 0x10000 || !SafeCopy(ho + 0x10, h, 12)) return false;
    const float ex = c[0] - h[0], ey = c[1] - h[1], ez = c[2] - h[2], q = was ? kHeadOut : kHeadIn;
    return ex * ex + ey * ey + ez * ez < q * q;
}
// A scene of the game (such as Mission 16's start, where the player wakes on a bench) runs in both games at once, with
// both players on the one spot it was made for and their cameras off their bodies. The other one would stand in the
// middle of it. So the body is also hidden while both are in the same scripted animation, at the same time and place.
struct OlClip
{
    uint32_t clip;
    DWORD ms;
};
static void OlSaw(OlClip* a, uint32_t clip, DWORD now)
{
    int o = 0;
    for (int i = 0; i < 4; i++)
    {
        if (a[i].ms && a[i].clip == clip)
        {
            a[i].ms = now | 1;
            return;
        }
        if (!a[i].ms || (a[o].ms && (long)(a[i].ms - a[o].ms) < 0)) o = i;
    }
    a[o].clip = clip;
    a[o].ms = now | 1;
}
// The steps of a scene come a little apart in the two games, so all clips of the last 1.5 s count.
static bool SameScene(DWORD now)
{
    static OlClip my[4], her[4];
    BodyNow bn;
    const uintptr_t pl = g_localChr;
    float a[3];
    const bool mine = pl && g_pSampleOn && g_pOut.type == 18 && g_pOut.clip,
               hers =
                   BodyNowRead(COPY_PARTNER, &bn) && bn.gen == g_copy[COPY_PARTNER].gen && bn.s.type == 18 && bn.s.clip;
    if (mine) OlSaw(my, g_pOut.clip, now);
    if (hers) OlSaw(her, bn.s.clip, now);
    if (!mine || !hers || !SafeCopy(pl + OFF_CHR_POS, a, 12)) return false;
    const float dx = a[0] - bn.s.pos[0], dy = a[1] - bn.s.pos[1], dz = a[2] - bn.s.pos[2];
    if (dx * dx + dy * dy + dz * dz > 0.6f * 0.6f) return false;
    for (const OlClip& x : my)
        for (const OlClip& y : her)
            if (x.ms && y.ms && x.clip == y.clip && MsAge(x.ms, now) < 1500 && MsAge(y.ms, now) < 1500) return true;
    return false;
}
static void HerModelDrawn(uintptr_t chr, bool on)
{
    void* const mo = reinterpret_cast<void*>(chr + OFF_CHR_MODEL);
    __try
    {
        if (on)
            reinterpret_cast<tModelShow>(g_base + RVA_MODEL_SHOW)(mo, nullptr, 1, 0);
        else
            reinterpret_cast<tModelHide>(g_base + RVA_MODEL_HIDE)(mo, nullptr, 0);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        if (InterlockedIncrement(&g_olFaults) >= 5) g_overlapOn = false;
    }
}
static void OverlapTick() // engine thread, every frame, before PropsTick, which asks g_herHidden
{
    static uintptr_t s_chr = 0;
    static DWORD s_since = 0, s_again = 0; // whose model isn't drawn; since when; when the game was last told
    const uintptr_t chr = g_copy[COPY_PARTNER].chr;
    const DWORD now = GetTickCount();
    const bool scene = g_overlapOn && chr && SameScene(now);
    const bool in = g_overlapOn && chr && !ChrDead(chr) && !(SpecHolding() && SpecLocalDead()) &&
                    (scene || CameraInHer(chr, s_chr == chr));
    if (s_chr && (s_chr != chr || !in))
    { // it is over: shown again, unless the body is another one or gone (it went with its level, or was taken away)
        if (s_chr == chr) HerModelDrawn(chr, true);
        InterlockedExchangeAdd(&g_olMs, (long)(now - s_since));
        s_chr = 0;
    }
    if (in && !s_chr)
    {
        s_chr = chr;
        s_since = s_again = now;
        InterlockedIncrement(&g_olTimes);
        HerModelDrawn(chr, false);
    }
    else if (in && now - s_again >= 500)
    {
        s_again = now;
        HerModelDrawn(chr, false);
    } // in case the game has drawn the body again meanwhile
    g_herHidden = s_chr != 0;
}
static int InstallOverlap(GameBase base, bool want) // no hook here; 1 = both functions are as disassembled
{
    static const unsigned char p[] = {0x83, 0xEC, 0x08, 0x53, 0x55, 0x56, 0x8B, 0xF1, 0x80, 0xBE, 0xCD, 0x03, 0x00,
        0x00, 0x00, 0x57, 0x89, 0x74, 0x24, 0x14, 0x0F, 0x84}; // sub esp,8 .. cmp byte [esi+3CDh],0 .. je
    const uintptr_t s = base + RVA_MODEL_SHOW, h = base + RVA_MODEL_HIDE;
    const bool ok = BytesAt(s, p, sizeof(p)) && BytesAt(h, p, sizeof(p)) &&
                    *reinterpret_cast<const uint8_t*>(s + 22) == 0xB2 &&
                    *reinterpret_cast<const uint8_t*>(h + 22) == 0x93;
    g_overlapOn = ok && want;
    return ok;
}
static void OverlapStatsLine() // part of the statistics logged every 30 s
{
    if (g_olTimes)
        printf(
            "[partner] your camera was inside her body, or both played one scene on one spot, %ld times: not drawn for %.1f s in all (faults %ld)\n",
            (long)g_olTimes, g_olMs / 1000.0f, (long)g_olFaults);
}
