#pragma once
// Keeps what falls out of the world from filling the physics heap.
//
// The physics world is a cube of 1,024 m whose walls are six sensors, each with a list of the bodies that touch it. The
// game stops a body there (VA 0x7EADC0: no speed, keyframed from then on). But a body that the game makes loose again
// in every frame, as it does the 20 pieces of an Alien's tail, is filed with the wall each time (the engine looks for
// doubles in ordinary sensors only, VA 0xB43AD0), and nothing ever takes it out. At 2,450 entries a second the list
// wants 16 MB in one piece after 14.5 minutes, the physics heap (32 MB) hasn't got them, and the game ends.
//
// The body of an Alien's copy that is hidden in the vents would get there if it stayed where it spawned, over a floor
// that isn't loaded; copies.h prevents that (chr+0x2FA). Should anything else get there, a wall's list is cut back to
// what belongs in it (the four walls beside it, its first entries) long before the heap is full, and the log says so.
#include "npc/passby.h" // for RVA_HKWORLD

#define OFF_WORLD_SENSORS 0x114 // the world's hkArray<hkpPhantom*>: the pointer, +4 how many
#define OFF_SENSOR_KIND 0x28 // the type byte of its broad phase handle: 3 a wall of the world
#define OFF_SENSOR_BOX 0xA0 // its box: two corners, four floats each
#define OFF_SENSOR_COUNT 0xC4 // how many bodies are on its list (+0xC0)
#define EDGE_TOO_MANY 100000

static volatile long g_edgeNow = 0, g_edgePeak = 0, g_edgeWalls = -1, g_edgeCuts = 0;
// Only a length is written, and only a smaller one, so whatever the physics does with the list meanwhile stays inside
// its room.
static void EdgeLook()
{
    uintptr_t w = 0, list = 0;
    int n = 0;
    if (!SafeRead(g_base + RVA_HKWORLD, &w) || w < 0x10000 || !SafeRead(w + OFF_WORLD_SENSORS, &list) ||
        list < 0x10000 || !SafeCopy(w + OFF_WORLD_SENSORS + 4, &n, 4) || n < 1 || n > 4096)
        return;
    long sum = 0, walls = 0;
    __try
    {
        for (int i = 0; i < n && walls < 6; i++)
        {
            const uintptr_t q = reinterpret_cast<const uintptr_t*>(list)[i];
            if (q < 0x10000 || *reinterpret_cast<const uint8_t*>(q + OFF_SENSOR_KIND) != 3) continue;
            const float* lo = reinterpret_cast<const float*>(q + OFF_SENSOR_BOX);
            const float* hi = lo + 4;
            bool flat = false;
            for (int k = 0; k < 3; k++)
                if (fabsf(hi[k] - lo[k]) < 1.0f && fabsf(lo[k]) > 500.0f) flat = true;
            if (!flat) continue;
            walls++;
            volatile int* count = reinterpret_cast<volatile int*>(q + OFF_SENSOR_COUNT);
            const int m = *count;
            if (m > 0) sum += m;
            if (m > EDGE_TOO_MANY)
            {
                *count = 4;
                InterlockedIncrement(&g_edgeCuts);
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return;
    }
    g_edgeNow = sum;
    g_edgeWalls = walls;
    if (sum > g_edgePeak) g_edgePeak = sum;
}
static void EdgeTick() // engine thread (EngineTick), once a second
{
    static DWORD s_ms = 0;
    const DWORD now = GetTickCount();
    if (s_ms && MsAge(s_ms, now) < 1000) return;
    s_ms = now | 1;
    EdgeLook();
}
// Main loop, every 30 s. Silent while nothing piles up there (24 entries at rest: each wall's four neighbours).
static void EdgeStatsLine()
{
    static long s_said = 0, s_cuts = 0;
    static bool s_none = false;
    if (g_edgeWalls >= 0 && g_edgeWalls != 6 && !s_none)
    {
        s_none = true;
        printf("[physics] !! %ld of the world's 6 walls found: bodies piling up at one won't be noticed\n",
            (long)g_edgeWalls);
    }
    if (g_edgeNow > 1000 && (g_edgeNow > 2 * s_said || g_edgeCuts != s_cuts))
    {
        s_said = g_edgeNow;
        s_cuts = g_edgeCuts;
        printf(
            "[physics] !! something keeps falling out of the world: %ld entries at its walls (24 at rest, most %ld), cut back %ld time(s)\n",
            (long)g_edgeNow, (long)g_edgePeak, (long)g_edgeCuts);
    }
}
