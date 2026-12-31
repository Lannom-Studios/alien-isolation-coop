#pragma once
// Keeps the game within the 18 characters it has room for.
//
// Character objects come from a ring of 18 (VA 0x16F334C: the array, +4 its size, +8 how many were taken, +0xC how many
// were given back). The players, the NPCs and the corpses that still lie about take one each. A Character node asks for
// one only while a place is free (VA 0x78A730, called from VA 0x491D6D only). If none is, the corpse least in view is
// asked to go, and the node tries again. But a request takes its place only a frame or two later (request 41, event 44,
// the maker VA 0x7D0470), so several nodes can pass the check in one frame. The maker then finds the ring empty and
// writes to a character that isn't there, which ends the game. With two players and a wave of NPCs that can happen. So:
// * the check also counts the places granted but not taken yet, and one for the partner's body until it is made;
// * with no place left, the event's handler makes nobody. The node goes back to waiting (its state 0), as if the check
//   had said no. The partner's body is asked for again (partner.h), and a corpse is asked to make room for it.
#include "npc/copies.h"

#define RVA_POOL_CHECK 0x38A730 // VA 0x78A730 __thiscall(character manager, u32 n) -> bool, ret 4: n places are free
#define RVA_POOL_CORPSE 0x399350 // VA 0x799350 __fastcall(character manager) -> bool: the corpse least in view goes
#define RVA_POOL_SIZE 0x12F3350
#define RVA_POOL_TAKEN 0x12F3354
#define RVA_POOL_BACK 0x12F3358
// VA 0x7D3B50 __thiscall(character manager + 4, event*) ret 4: the handler of event 44.
// In the event: +0 the id, +0x28 the character's level handle.
#define RVA_CHR_EVENT 0x3D3B50

static volatile int g_poolIn = 0; // Bits: 1 the check hooked, 2 the event's handler hooked, 4 the corpse call's bytes
static volatile long g_poolGranted = 0; // What the taken count will be once every granted request is made
static volatile DWORD g_poolGrantMs = 0;
static volatile bool g_poolKeep = false; // Set by partner.h: the partner is in this level and has no body yet
static volatile long g_poolWaits = 0, g_poolFull = 0, g_poolHerAgain = 0, g_poolCorpses = 0;
static volatile LONG64 g_poolLast = 0;
static inline int PoolFree() // How many places are free: 18 at most, never below 0
{
    uint32_t took = 0, back = 0;
    if (!SafeCopy(g_base + RVA_POOL_TAKEN, &took, 4) || !SafeCopy(g_base + RVA_POOL_BACK, &back, 4)) return 0;
    const int f = (int)(back - took);
    return f > 0 ? f : 0;
}
static int PoolOnTheWay(uint32_t took, DWORD now) // Places granted and not taken yet
{
    if (!g_poolGrantMs || MsAge(g_poolGrantMs, now) > 2000) return 0; // None granted, or it came to nothing
    const long p = g_poolGranted - (long)took;
    return p > 0 && p <= 18 ? (int)p : 0;
}
typedef bool(__fastcall* tPoolCheck)(void* cm, void* edx, uint32_t n);
static tPoolCheck oPoolCheck = nullptr;
// Called from the update of a Character node, which posts its request right after a yes.
static bool __fastcall hPoolCheck(void* cm, void* edx, uint32_t n)
{
    if (!oPoolCheck(cm, edx, n))
    {
        InterlockedIncrement(&g_poolWaits);
        return false;
    }
    uint32_t took = 0;
    if (!SafeCopy(g_base + RVA_POOL_TAKEN, &took, 4)) return true;
    const DWORD now = GetTickCount() | 1;
    const int way = PoolOnTheWay(took, now);
    if (PoolFree() - way - (g_poolKeep ? 1 : 0) < (int)n)
    {
        InterlockedIncrement(&g_poolWaits);
        return false;
    }
    if (!way) g_poolGranted = (long)took;
    InterlockedExchangeAdd(&g_poolGranted, (long)n);
    g_poolGrantMs = now;
    return true;
}
static void PoolNodeWaits(uint64_t id); // In roster.h: puts the character's node back to waiting for a place
typedef void(__fastcall* tChrEvent)(void* self, void* edx, const uint8_t* ev);
static tChrEvent oChrEvent = nullptr;
static void __fastcall hChrEvent(void* self, void* edx, const uint8_t* ev) // Main thread, while the events are flushed
{
    if (ev && PoolFree() < 1)
    {
        uint64_t id = 0;
        SafeCopy(reinterpret_cast<uintptr_t>(ev) + 0x28, &id, 8);
        InterlockedIncrement(&g_poolFull);
        InterlockedExchange64(&g_poolLast, (LONG64)id);
        if (id == kPartnerHandle)
            InterlockedExchange(&g_poolHerAgain, 1);
        else
            PoolNodeWaits(id);
        return;
    }
    oChrEvent(self, edx, ev);
}
// Called in the script's context (the pin dispatch in copies.h): makes room for the partner's body.
static void PoolAsk()
{
    static DWORD s_t = 0;
    const DWORD now = GetTickCount() | 1;
    if (s_t && MsAge(s_t, now) < 100) return; // The engine's own nodes ask every third frame
    s_t = now;
    InterlockedExchange(&g_poolAsk, 0);
    uintptr_t m = 0, cm = 0;
    if (!(g_poolIn & 4) || !LocalPlayer() || PoolFree() > 0 || !SafeRead(g_base + RVA_MAIN, &m) || !m ||
        !SafeRead(m + OFF_MAIN_CHRMGR, &cm) || !cm)
        return;
    __try
    {
        if (reinterpret_cast<bool(__fastcall*)(void*, void*)>(g_base + RVA_POOL_CORPSE)(
                reinterpret_cast<void*>(cm), nullptr))
            InterlockedIncrement(&g_poolCorpses);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}
static int InstallPool(GameBase base) // Returns the bits of g_poolIn, 7 if everything is in place
{
    // +0xB: cmp eax,[esp+4]; sbb eax,eax; inc eax; ret 4.
    // The code before it reads two absolute addresses, which can't be compared: the game is relocated at every launch.
    static const unsigned char pC[] = {0x3B, 0x44, 0x24, 0x04, 0x1B, 0xC0, 0x40, 0xC2, 0x04, 0x00};
    // +0: push ecx; push ebx; push ebp; push esi; push edi; mov edi,[esp+0x18]; lea eax,[edi+0x28]; mov ebx,ecx
    static const unsigned char pE[] = {
        0x51, 0x53, 0x55, 0x56, 0x57, 0x8B, 0x7C, 0x24, 0x18, 0x8D, 0x47, 0x28, 0x8B, 0xD9};
    static const unsigned char pG[] = {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x83, 0xEC, 0x44, 0x53, 0x56, 0x8B, 0xD9,
        0x8B, 0x83, 0x24, 0x01, 0x00, 0x00};
    const uintptr_t c = base + RVA_POOL_CHECK, e = base + RVA_CHR_EVENT;
    int r = 0;
    uint32_t size = 0;
    if (!SafeCopy(base + RVA_POOL_SIZE, &size, 4)) return 0;
    if (BytesAt(c + 0xB, pC, sizeof(pC)) &&
        MH_CreateHook(reinterpret_cast<LPVOID>(c), reinterpret_cast<LPVOID>(&hPoolCheck),
            reinterpret_cast<LPVOID*>(&oPoolCheck)) == MH_OK &&
        MH_EnableHook(reinterpret_cast<LPVOID>(c)) == MH_OK)
        r |= 1;
    if (BytesAt(e, pE, sizeof(pE)) &&
        MH_CreateHook(reinterpret_cast<LPVOID>(e), reinterpret_cast<LPVOID>(&hChrEvent),
            reinterpret_cast<LPVOID*>(&oChrEvent)) == MH_OK &&
        MH_EnableHook(reinterpret_cast<LPVOID>(e)) == MH_OK)
        r |= 2;
    if (BytesAt(base + RVA_POOL_CORPSE, pG, sizeof(pG))) r |= 4;
    g_poolIn = r;
    return r;
}
static void PoolPoll() // Main loop: the log lines
{
    static long s_full = 0;
    if (g_poolFull == s_full) return;
    static LogLimit s_l;
    if (s_l.Take(8, "[chars]"))
        printf("[chars] !! %ld character(s) had no place among the engine's 18 and wait for one (the last: %016llX)\n",
            g_poolFull - s_full, (unsigned long long)g_poolLast);
    s_full = g_poolFull;
}
