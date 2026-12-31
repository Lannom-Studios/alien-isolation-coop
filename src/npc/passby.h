#pragma once
// The two players walk through each other.
//
// The partner's body follows the partner a moment late. If it were solid for this machine's player, two players who set
// off together from one spot would each be pushed ahead by the late body behind them, in both games, and each push
// would move the other game's body again: they would run away together until a wall stops them. One player could also
// shut the other in a vent or a doorway.
//
// So the two are made a pair that Havok's group filter lets pass. The game writes a body's plain layer whenever a
// character's stance or layer changes (VA 0x7ECB80, once per character and frame, from the agent step). The hook adds
// the pair's bits after that call and takes them off a body that isn't one of the two. Collisions with everything else
// go by the layers alone. coop.ini relay_passby = 0 turns it off. The same hook also gives a hidden Alien its speed
// back (VentSpeedBack).
#include "npc/copies.h"

// VA 0x7ECB80 __thiscall(slot, a, b) ret 8: sets the body's layer, and its shape for the stance
#define RVA_AGENT_LAYER 0x3ECB80
#define RVA_HKWORLD 0x130791C // VA 0x170791C: hkpWorld*
// VA 0xB43AD0 hkpWorld::updateCollisionFilterOnEntity, __thiscall(world, entity, u32 0, u32 1) ret 0xC, as the function
// above calls it
#define RVA_FILTER_UPDATE 0x743AD0
static const uint32_t kPassGroup = 0xC0DE0000u; // the pair's own group (see PassWords); the game itself gives out none
static const uint32_t kPassMine = kPassGroup | (1u << 5) | (2u << 10), kPassHers = kPassGroup | (2u << 5) | (1u << 10);
typedef void(__fastcall* AgentLayerFn)(uintptr_t slot, void* edx, void* a, void* b);
typedef void(__fastcall* FilterUpdateFn)(void* world, void* edx, uintptr_t body, uint32_t mode, uint32_t shapes);
static AgentLayerFn oAgentLayer = nullptr;
static volatile bool g_passOn = false;
static volatile long g_passSet = 0, g_passOff = 0, g_passFaults = 0;

static inline uint32_t PassWant(uintptr_t chr)
{
    return !chr ? 0 : chr == g_localChr ? kPassMine : chr == g_copy[COPY_PARTNER].chr ? kPassHers : 0;
}
// Writes want into the filter words of the character's body, which Havok's group filter (VA 0xACE6E0) reads. Bits 0 to
// 4 are the layer (5 an NPC's or the partner's body, 25 the player, 23 in the Alien's hands, 18 no collision). Two
// bodies of the same group (bits 16 to 31, never 0) don't collide if the number of one (bits 5 to 9) is the number the
// other one leaves out (bits 10 to 14). Another layer alone wouldn't do: with 18 the partner's body would fall through
// the floor, with 23 every character would walk through it. The game's own readers mask the word with 0x1F. Returns
// true if the words were changed, so the world has to look at the body again.
static bool PassWords(uintptr_t slot, uint32_t want, uintptr_t* body)
{
    const uintptr_t agent = *reinterpret_cast<uintptr_t*>(slot + 0xC);
    if (agent < 0x10000) return false;
    const uintptr_t b = *reinterpret_cast<uintptr_t*>(agent + 0x10);
    if (b < 0x10000) return false;
    uint32_t& w = *reinterpret_cast<uint32_t*>(b + 0x2C);
    const uint32_t has = w & ~0x1Fu;
    if (has == want || (!want && has != kPassMine && has != kPassHers))
        return false; // a word that the game itself has put in a group is left alone
    w = (w & 0x1Fu) | want;
    *body = b;
    const uintptr_t shape = *reinterpret_cast<uintptr_t*>(b + 0x10),
                    kids = shape < 0x10000 ? 0 : *reinterpret_cast<uintptr_t*>(shape + 0x18);
    if (kids >= 0x10000)
        for (int i = 0; i < 9; i++)
        {
            uint32_t& k = *reinterpret_cast<uint32_t*>(kids + 4 + i * 0x10);
            k = (k & 0x1Fu) | want;
        } // one shape per stance; all but the one in use are on layer 18
    return true;
}
// The step that puts a hidden Alien's body in its place (CopiesTick in copies.h) sets the character's speed to 0, and
// the sound of its crawling in the vents takes its volume from the speed (VA 0x784420, "VELOCITY": silent at 0). The
// hooked call comes right after that step, so the host's speed is written again here, for a copy that is hidden and
// just placed (OFF_CHR_INSTEP isn't set yet).
static void VentSpeedBack(uintptr_t chr)
{
    if (chr < 0x10000 || !*reinterpret_cast<const uint8_t*>(chr + 0x2DA) ||
        *reinterpret_cast<const uint8_t*>(chr + OFF_CHR_INSTEP))
        return;
    const int i = CopyIndex(chr);
    if (i >= 0 && i < COPY_NPCS) *reinterpret_cast<float*>(chr + OFF_CHR_SPEED) = g_ventSpd[i];
}
// The agent step's thread, every character and frame: only reads, and the filter's update on a change.
static void __fastcall hAgentLayer(uintptr_t slot, void* edx, void* a, void* b)
{
    oAgentLayer(slot, edx, a, b);
    __try
    {
        VentSpeedBack(*reinterpret_cast<uintptr_t*>(slot));
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    if (!g_passOn) return;
    __try
    {
        uintptr_t body = 0;
        const uint32_t want = PassWant(*reinterpret_cast<uintptr_t*>(slot));
        if (!PassWords(slot, want, &body)) return;
        void* const world = *reinterpret_cast<void**>(g_base + RVA_HKWORLD);
        if (world) reinterpret_cast<FilterUpdateFn>(g_base + RVA_FILTER_UPDATE)(world, nullptr, body, 0, 1);
        InterlockedIncrement(want ? &g_passSet : &g_passOff);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        if (InterlockedIncrement(&g_passFaults) >= 5) g_passOn = false;
    }
}
static int InstallPassBy(GameBase base, bool want) // 1 = all three places are as disassembled and the hook is in
{
    static const unsigned char p[] = {
        0x51, 0x55, 0x56, 0x57, 0x8B, 0xF1, 0xE8}; // push ecx, ebp, esi, edi; mov esi,ecx; call
    static const unsigned char q[] = {
        0x8B, 0x0E, 0x8B, 0xF8, 0x81, 0xC1, 0x80, 0x02, 0x00, 0x00}; // +0xB: mov ecx,[esi]; mov edi,eax; add ecx,280h
    static const unsigned char s[] = {
        0x8B, 0x4E, 0x0C, 0x6A, 0x01, 0x6A, 0x00, 0xE8}; // +0xF0: mov ecx,[esi+0Ch]; push 1; push 0; call (the body)
    static const unsigned char u[] = {0x81, 0xEC, 0x34, 0x08, 0x00, 0x00, 0x56, 0x8B, 0xF1, 0x83, 0xBE, 0x8C, 0x00,
        0x00, 0x00, 0x00}; // sub esp,834h; push esi; mov esi,ecx; cmp dword [esi+8Ch],0
    const uintptr_t f = base + RVA_AGENT_LAYER, up = base + RVA_FILTER_UPDATE;
    int32_t rel = 0;
    if (!BytesAt(f, p, sizeof(p)) || !BytesAt(f + 0xB, q, sizeof(q)) || !BytesAt(f + 0xF0, s, sizeof(s)) ||
        !BytesAt(up, u, sizeof(u)))
        return 0;
    memcpy(&rel, reinterpret_cast<const void*>(f + 0x104), 4); // +0x103: the call, which is the filter update itself
    if (*reinterpret_cast<const uint8_t*>(f + 0x103) != 0xE8 || f + 0x108 + rel != up) return 0;
    uint32_t w = 0;
    memcpy(&w, reinterpret_cast<const void*>(f + 0xFE), 4);
    if (w != (uint32_t)(base + RVA_HKWORLD)) return 0; // +0xFC: mov ecx,[the world]
    if (MH_CreateHook(reinterpret_cast<LPVOID>(f), reinterpret_cast<LPVOID>(&hAgentLayer),
            reinterpret_cast<LPVOID*>(&oAgentLayer)) != MH_OK ||
        MH_EnableHook(reinterpret_cast<LPVOID>(f)) != MH_OK)
        return 0;
    g_passOn = want;
    return 1;
}
static void PassByStatsLine() // part of the statistics logged every 30 s
{
    if (g_passSet || g_passFaults)
        printf(
            "[partner] the two players pass through each other: bodies told %ld times, taken back %ld (faults %ld)%s\n",
            (long)g_passSet, (long)g_passOff, (long)g_passFaults, g_passOn ? "" : " !! OFF");
}
