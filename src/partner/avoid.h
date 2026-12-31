#pragma once
// Two characters on the same spot, without a NaN.
//
// The speed of every moving character goes through the engine's crowd avoidance (VA 0x45BD00): one constraint per
// neighbour within reach (VA 0x447640), then the nearest speed that keeps them all. For two characters that overlap,
// the constraint divides by the length of (relative speed - relative place / time). On exactly the same spot, both
// standing, that is 0 / 0. In single-player nobody ever stands inside another character, but the partner's body does at
// every start of a level and after every Continue, because both players start on the same marker. Its speed would
// become NaN and stay so, because the next answer starts from the last one. Every character within reach (16 m for a
// running one) would take the NaN over, and be frozen and not drawn for good.
//
// So a constraint that isn't made of numbers is left out: 5 is the function's own answer for "too far apart to matter".
#include "core/base.h"

// VA 0x447640 __cdecl(agent**, neighbour**, float* line, float horizon, float frame time). line receives 9 floats and a
// flag byte at +0x24. Returns 1 overlapping, 2 or 3 on their way, 5 no constraint.
#define RVA_AVOID_LINE 0x47640
typedef int(__cdecl* AvoidLineFn)(void**, void**, float*, float, float);
static AvoidLineFn oAvoidLine = nullptr;
static volatile long g_avoidDropped = 0;
static int __cdecl hAvoidLine(void** self, void** other, float* line, float horizon, float dt)
{
    const int r = oAvoidLine(self, other, line, horizon, dt);
    if (r == 5) return r;
    uint32_t w[9];
    memcpy(w, line, sizeof(w));
    for (uint32_t x : w)
        if ((x & 0x7F800000u) == 0x7F800000u)
        {
            InterlockedIncrement(&g_avoidDropped);
            return 5;
        } // NaN or infinite
    return r;
}
static bool InstallAvoid(GameBase base)
{
    static const unsigned char p[] = {0x83, 0xEC, 0x48, 0x55, 0x8B, 0x6C, 0x24, 0x54, 0x8B, 0x4D, 0x00, 0x8B, 0x51,
        0x48}; // sub esp,48h; push ebp; mov ebp,[esp+54h]; mov ecx,[ebp]; mov edx,[ecx+48h]
    const uintptr_t a = base + RVA_AVOID_LINE;
    return BytesAt(a, p, sizeof(p)) &&
           MH_CreateHook(reinterpret_cast<LPVOID>(a), reinterpret_cast<LPVOID>(&hAvoidLine),
               reinterpret_cast<LPVOID*>(&oAvoidLine)) == MH_OK &&
           MH_EnableHook(reinterpret_cast<LPVOID>(a)) == MH_OK;
}
static void AvoidStatsLine() // part of the statistics logged every 30 s
{
    if (g_avoidDropped)
        printf("[partner] two characters on one spot: %ld avoidance answers without a number left out\n",
            (long)g_avoidDropped);
}
