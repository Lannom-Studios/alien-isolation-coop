#pragma once
// The Alien's kills, seen by both players as the same one.
//
// A player's kill is a pair of animations made for the two of them: from the front or from behind, low ones for a
// player crouched under something, ones in a vent and on a ladder, and the swipe that lets its victim live. The engine
// draws it from the rows of the Alien's attack list (DATA\ALIEN_ATTACK_DATA.TXT) that are meant for a player. By itself
// it takes the partner's body for a person: the host's Alien would draw a person's row, for which the partner's own
// first person has no clip, and from outside a kill would be a body standing frozen in its step beside the Alien.
//
// With the hooks here (coop.ini relay_melee, on both machines) the partner's body is a player to the Alien: in its
// choice of an attack, in both halves of the grab, and for the swipe. The animation that the host's Alien draws goes
// with its record (CapExt in chars.h), and the copy takes the same one. Both halves end alike: "Start_Death", 0.3 s
// before the clip's end, lets the body go. The partner's death waits for that (HerDeathStep in health.h).
#include "npc/copies.h"

// VA 0x6E3960 __thiscall(the melee component, Character* victim, u32, const float* from, float* yaw, u8 a strike) ret
// 0x14: which attack fits this victim now
#define RVA_ATK_FIT 0x2E3960
// VA 0x6F3A30 __thiscall(the melee component, Character* victim, float* yaw) ret 8: is one in reach
#define RVA_ATK_REACH 0x2F3A30
// VA 0x717D90 __thiscall(the trees' melee node, Character* npc, its result: +4 = 8 "failed", .., .., ..) ret 0x14
#define RVA_MELEE_NODE 0x317D90
// VA 0x6D5DC0 __thiscall(the melee component, u8 quadrant, int kind, int whom) ret 0xC: marks the rows that fit. whom:
// 1 a player, 4 an android, 5 a person, 8 an Alien
#define RVA_ATK_MARK 0x2D5DC0
#define RVA_GRAB_BEGIN 0x26BDE0 // VA 0x66BDE0 __thiscall(AT 78): the start of the Alien's half (its slot 24)
// VA 0x710CA0 __thiscall(the melee component, a row, float* yaw, Character* victim, float* from) ret 0x10: draws the
// row for the hold
#define RVA_GRAB_PICK 0x310CA0
// VA 0x6FB3D0 __thiscall(the melee component, the row, Character* victim, const float* its place, float* from) ret
// 0x10: a strike's row, or 0
#define RVA_GRAB_SWIPE 0x2FB3D0
#define RVA_GRAB_STEP 0x263E00 // VA 0x663E00 __thiscall(AT 78): its tick (slot 8)
#define RVA_FX_BCAST 0x346900 // VA 0x746900 __thiscall(the screen-effect broadcaster, an event's number) ret 4
#define RVA_TREE_NPC 0x003DC0 // VA 0x403DC0 __thiscall(name*, const char*) ret 4: hashes a 46-letter name into name+8
#define RVA_TREE_PL 0x003BE0 // VA 0x403BE0 __cdecl(const char*): the hash of a 38-letter name
static volatile long g_killAsPlayer = 0, g_killHalf = 0, g_killTree = 0, g_killGoesOn = 0, g_killRows = 0,
                     g_killSwipes = 0, g_killFaults = 0;
static __declspec(thread) uintptr_t t_atkAbout = 0; // The victim that the choice of an attack is about

typedef uint32_t(__fastcall* tAtkFit)(
    void* mm, void* edx, uintptr_t victim, uint32_t a, const float* from, float* yaw, uint32_t strike);
typedef uint32_t(__fastcall* tAtkReach)(void* mm, void* edx, uintptr_t victim, float* yaw);
typedef uint32_t(__fastcall* tAtkMark)(void* mm, void* edx, uint32_t quadrant, int kind, int whom);
static tAtkFit oAtkFit = nullptr;
static tAtkReach oAtkReach = nullptr;
static tAtkMark oAtkMark = nullptr;
// A player who watches the other one's death is nobody's prey. Their mark "no target" (chr+0x2EB: spectate.h's bit
// 0x40, and 0x20 in tests) keeps them out of the next choice of a target, but an Alien beside them would keep the
// target it has and grab at the air. So no attack reaches them, and the behaviour trees' "attack your target", of every
// kind of NPC, fails as it does without a target: the NPC goes on with its search. The same goes for the partner's body
// while it is taken in its hiding place (HerTaken in copies.h).
static volatile long g_killSpared = 0;
static inline bool Watches(uintptr_t chr)
{
    uint8_t b = 0;
    return chr && SafeCopy(chr + 0x2EB, &b, 1) && (b & 0x60);
}
static inline bool Watched(uintptr_t victim)
{
    if (!Watches(victim) && !(HerTaken() && victim && victim == g_partnerChr)) return false;
    InterlockedIncrement(&g_killSpared);
    return true;
}
// On the AI's threads. t_atkAbout tells hAtkMark, which is called from in here, whom the choice is about.
static uint32_t __fastcall hAtkFit(
    void* mm, void* edx, uintptr_t victim, uint32_t a, const float* from, float* yaw, uint32_t strike)
{
    const uintptr_t was = t_atkAbout;
    t_atkAbout = victim;
    const uint32_t r = oAtkFit(mm, edx, victim, a, from, yaw, strike);
    t_atkAbout = was;
    return r;
}
static uint32_t __fastcall hAtkReach(void* mm, void* edx, uintptr_t victim, float* yaw)
{
    if (Watched(victim)) return 0;
    const uintptr_t was = t_atkAbout;
    t_atkAbout = victim;
    const uint32_t r = oAtkReach(mm, edx, victim, yaw);
    t_atkAbout = was;
    return r;
}
typedef void(__fastcall* tMeleeNode)(
    uintptr_t node, void* edx, uintptr_t npc, uintptr_t result, uint32_t c, uint32_t d, uint32_t e);
static tMeleeNode oMeleeNode = nullptr;
static void __fastcall hMeleeNode(uintptr_t node, void* edx, uintptr_t npc, uintptr_t result, uint32_t c, uint32_t d,
    uint32_t e) // On the AI's threads, for the host's NPCs
{
    uintptr_t tg = 0, rec = 0, who = 0; // The NPC's targeting, the record of its target, and the character in that
    if (SafeRead(npc + 0x34A8, &tg) && tg && SafeRead(tg + 0x10, &rec) && rec && SafeRead(rec + 0x42C, &who) &&
        Watched(who))
    {
        *reinterpret_cast<uint32_t*>(result + 4) = 8;
        return;
    }
    oMeleeNode(node, edx, npc, result, c, d, e);
}
static uint32_t __fastcall hAtkMark(void* mm, void* edx, uint32_t quadrant, int kind, int whom)
{
    if (whom == 5 && t_atkAbout && t_atkAbout == g_partnerChr && (g_killHooks & 7) == 7 && MeleeOn())
    {
        whom = 1;
        InterlockedIncrement(&g_killAsPlayer);
    }
    return oAtkMark(mm, edx, quadrant, kind, whom);
}
typedef void(__fastcall* tGrabBegin)(uintptr_t act, void* edx);
static tGrabBegin oGrabBegin = nullptr;
// On both machines: the start by the host's Alien itself, or a copy's replay of it (RunChange). Which tree the half
// plays, the one for a player or the one for an NPC, is act+0xB0, read once it holds its victim. For the partner's body
// it is the player's (0) if the row is a player's.
static void __fastcall hGrabBegin(uintptr_t act, void* edx)
{
    oGrabBegin(act, edx);
    if ((g_killHooks & 7) != 7 || !MeleeOn()) return;
    __try
    {
        const uintptr_t v = *reinterpret_cast<const uintptr_t*>(act + 0x44),
                        row = *reinterpret_cast<const uintptr_t*>(act + 0x4C);
        if (!v || v != g_partnerChr || (*reinterpret_cast<const uint8_t*>(act + 8) & 4) || row < 0x10000 ||
            *reinterpret_cast<const uint32_t*>(row + 0xC) != 1)
            return; // row+0xC, whom the row is for: 1 a player, 4 an android, 5 a person
        *reinterpret_cast<uint32_t*>(act + 0xB0) = 0;
        InterlockedIncrement(&g_killHalf);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_killFaults);
    }
}
typedef void(__fastcall* tGrabStep)(uintptr_t act, void* edx);
static tGrabStep oGrabStep = nullptr;
static __declspec(thread) uintptr_t t_grabAct = 0; // The grab whose tick runs on this thread
#ifdef COOP_TEST
// Test builds: makes the next hold a swipe, as if the Alien was burned (its gauge is worked out anew in each frame)
extern "C" __declspec(dllexport) volatile long g_coopTestSwipe = 0;
static void TestSwipe(uintptr_t act)
{
    __try
    {
        const uintptr_t g = *reinterpret_cast<const uintptr_t*>(*reinterpret_cast<const uintptr_t*>(act + 4) + 0x4234);
        if (g_coopTestSwipe && g_isHost && g >= 0x10000) *reinterpret_cast<uint32_t*>(g + 0x74) = 2;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}
#endif
static void __fastcall hGrabStep(uintptr_t act, void* edx) // The tick of the Alien's half
{
    const uintptr_t was = t_grabAct;
    t_grabAct = act;
#ifdef COOP_TEST
    TestSwipe(act);
#endif
    oGrabStep(act, edx);
    t_grabAct = was;
    // Only while the partner watches this player's death. That death stops the half 0.3 s before the clip's end and
    // leaves it there (VA 0x6559A0: state 6, no "End_Action"), because the game over normally comes first. The partner
    // would see the Alien stand in its last pose, so the half is ended here.
    if (!g_dsHold) return;
    __try
    {
        static uintptr_t s_act = 0;
        static DWORD s_ms = 0;
        static uint8_t s_seq = 0; // Only one Alien holds this player, so one set is enough
        const uintptr_t v = *reinterpret_cast<const uintptr_t*>(act + 0x44);
        if (!v || v != g_localChr || !ChrDead(v) || *reinterpret_cast<const uint32_t*>(act + 0xE0) != 6 ||
            (*reinterpret_cast<const uint8_t*>(act + 8) & 4))
            return;
        const DWORD now = GetTickCount();
        const uint8_t sq = *reinterpret_cast<const uint8_t*>(act + 0x19);
        if (s_act != act || s_seq != sq)
        {
            s_act = act;
            s_seq = sq;
            s_ms = now;
        }
        if (MsAge(s_ms, now) < 300) return;
        *reinterpret_cast<uint8_t*>(act + 8) |= 6;
        s_act = 0;
        InterlockedIncrement(&g_killGoesOn);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_killFaults);
    }
}
typedef uintptr_t(__fastcall* tGrabPick)(
    uintptr_t mm, void* edx, uintptr_t row, float* yaw, uintptr_t victim, float* from);
typedef uintptr_t(__fastcall* tGrabSwipe)(
    uintptr_t mm, void* edx, uintptr_t row, uintptr_t victim, const float* at, float* from);
static tGrabPick oGrabPick = nullptr;
// On the host, inside a __try: the row of a swipe that lets the partner live, or 0. There is one if the Alien was
// burned (its gauge is above 1). The start of a hold (VA 0x662720) asks for it only when the victim is the machine's
// own player.
static uintptr_t GrabSwipeOfHer(uintptr_t mm, uintptr_t row, uintptr_t victim, float* from)
{
    const uintptr_t act = t_grabAct, chr = act ? *reinterpret_cast<const uintptr_t*>(act + 4) : 0,
                    mainp = *reinterpret_cast<const uintptr_t*>(g_base + RVA_MAIN);
    const uintptr_t gauge = chr ? *reinterpret_cast<const uintptr_t*>(chr + 0x4234) : 0,
                    lv = mainp ? *reinterpret_cast<const uintptr_t*>(mainp + 0x88) : 0;
    if (gauge < 0x10000 || lv < 0x10000 || *reinterpret_cast<const uint32_t*>(gauge + 0x74) <= 1 ||
        *reinterpret_cast<const uint32_t*>(lv + 0x28) == 3)
        return 0; // 3: the difficulty that has no swipe
    return reinterpret_cast<tGrabSwipe>(g_base + RVA_GRAB_SWIPE)(
        mm, nullptr, row, victim, reinterpret_cast<const float*>(victim + OFF_CHR_POS), from);
}
// The start of a hold, on either machine. The engine draws one of the animations that fit by chance, those it used
// lately less often. If each machine drew its own, the two players would see different kills.
static uintptr_t __fastcall hGrabPick(uintptr_t mm, void* edx, uintptr_t row, float* yaw, uintptr_t victim, float* from)
{
    if (MeleeOn() && (g_killHooks & 7) == 7)
    {
        __try
        {
            if (t_grabRow)
            {
                // A copy: the row that the host's Alien drew (t_grabRow is its number + 1). Not a swipe at a victim
                // with no health left: by the engine's own rule that is a kill.
                const uintptr_t arr = *reinterpret_cast<const uintptr_t*>(mm + 0x1C0),
                                d = arr && t_grabRow - 1u < *reinterpret_cast<const uint32_t*>(arr + 8)
                                        ? *reinterpret_cast<const uintptr_t*>(arr + 4) + (t_grabRow - 1u) * 0x84
                                        : 0;
                if (d >= 0x10000 && (*reinterpret_cast<const int*>(d + 8) || ChrHealth(victim)))
                {
                    *yaw = t_grabYaw;
                    InterlockedIncrement(&g_killRows);
                    return d;
                }
            }
            else if (g_isHost && victim && victim == g_partnerChr)
            {
                if (const uintptr_t d = GrabSwipeOfHer(mm, row, victim, from))
                {
                    InterlockedIncrement(&g_killSwipes);
                    return d;
                }
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            InterlockedIncrement(&g_killFaults);
        }
    }
    return oGrabPick(mm, edx, row, yaw, victim, from);
}
typedef uint32_t(__fastcall* tFxBcast)(void* self, void* edx, uint32_t n);
static tFxBcast oFxBcast = nullptr;
static volatile long g_killFxHeld = 0;
// The player's screen effects, by number. A swipe's start raises "you were hit" (11) on this machine, whoever the
// victim is. It is dropped inside the start of the partner's half (t_herPlayerHalf, on CopyReaction's thread).
static uint32_t __fastcall hFxBcast(void* self, void* edx, uint32_t n)
{
    if (n == 11 && t_herPlayerHalf)
    {
        InterlockedIncrement(&g_killFxHeld);
        return 0;
    }
    return oFxBcast(self, edx, n);
}
typedef void*(__fastcall* tTreeNpc)(uintptr_t name, void* edx, const char* s);
static tTreeNpc oTreeNpc = nullptr;
static void* __fastcall hTreeNpc(uintptr_t name, void* edx, const char* s)
{
    void* const r = oTreeNpc(name, edx, s);
    if (t_herPlayerHalf)
    {
        // Inside the start of the partner's half (AT 79, called by CopyReaction), which asks here for the hash of its
        // tree's name: the player's tree instead of a person's. The partner's skeleton has the player's clips under
        // their own names (ANIMATION.PAK, the set E_RIPLEY).
        *reinterpret_cast<uint32_t*>(name + 8) = reinterpret_cast<uint32_t(__cdecl*)(const char*)>(
            g_base + RVA_TREE_PL)("ACT_MELEE_GRAB_MATCHED_PAIR_WITH_ALIEN");
        InterlockedIncrement(&g_killTree);
    }
    return r;
}
// Returns the hooks that are in, as bits: 1 the choice, 2 the Alien's half, 4 the victim's, 8 the Alien's tick, 16 the
// draw, 32 the screen effects, 64 the melee node. Without 1, 2 and 4 the partner's body stays a person to the Alien on
// this machine.
static int InstallKillHooks(GameBase base)
{
    static const unsigned char pF[] = {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x83, 0xEC, 0x14, 0x53, 0x56, 0x8B, 0x75,
        0x08}; // push ebp; mov ebp,esp; and esp,-10h; sub esp,14h; push ebx; push esi; mov esi,[ebp+8]
    static const unsigned char pR[] = {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x6A, 0xFF,
        0x68}; // push ebp; mov ebp,esp; and esp,-10h; push -1; push <handler>
    static const unsigned char pM[] = {0x55, 0x8B, 0xE9, 0x8B, 0x95, 0xC0, 0x01, 0x00, 0x00, 0x56, 0x33,
        0xF6}; // push ebp; mov ebp,ecx; mov edx,[ebp+1C0h]; push esi; xor esi,esi
    static const unsigned char pG[] = {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x81, 0xEC, 0xE4, 0x00, 0x00, 0x00, 0x53,
        0x56, 0x8B, 0xF1}; // push ebp; mov ebp,esp; and esp,-10h; sub esp,0E4h; push ebx; push esi; mov esi,ecx
    static const unsigned char pN[] = {0x8B, 0x44, 0x24, 0x04, 0x53, 0x8A, 0x58, 0x2C, 0x56, 0x8B, 0xF1, 0x8A, 0x48,
        0x2D}; // mov eax,[esp+4]; push ebx; mov bl,[eax+2Ch]; push esi; mov esi,ecx; mov cl,[eax+2Dh]
    static const unsigned char pP[] = {0x8B, 0x44, 0x24, 0x04, 0x8A, 0x48, 0x25, 0x53, 0x8A, 0x58,
        0x24}; // mov eax,[esp+4]; mov cl,[eax+25h]; push ebx; mov bl,[eax+24h]
    static const unsigned char pW[] = {0x56, 0x8B, 0xF1, 0x8B, 0x46, 0x44, 0x85, 0xC0, 0x74, 0x27, 0x80,
        0x3D}; // push esi; mov esi,ecx; mov eax,[esi+44h]; test eax,eax; je; cmp byte [the level runs],0
    // push esi; mov esi,ecx; mov ecx,[esp+8]; mov eax,[ecx]; mov edx,[eax+4]; push edi; call edx; mov edx,[esp+14h]
    static const unsigned char pK[] = {0x56, 0x8B, 0xF1, 0x8B, 0x4C, 0x24, 0x08, 0x8B, 0x01, 0x8B, 0x50, 0x04, 0x57,
        0xFF, 0xD2, 0x8B, 0x54, 0x24, 0x14};
    static const unsigned char pS[] = {0x51, 0x8B, 0x54, 0x24, 0x10, 0x0F, 0x57, 0xC0, 0x56, 0x57, 0x8B, 0x7C, 0x24,
        0x14, 0x6A,
        0x01}; // push ecx; mov edx,[esp+10h]; xorps xmm0,xmm0; push esi; push edi; mov edi,[esp+14h]; push 1
    static const unsigned char pX[] = {
        0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xC0, 0x83, 0xEC, 0x34}; // push ebp; mov ebp,esp; and esp,-64; sub esp,34h
    // sub esp,2Ch; push ebx; push ebp; push esi; mov esi,[esp+3Ch]; mov ebx,[esi+34A8h]; push edi; mov edi,[ebx+10h]
    static const unsigned char pE[] = {0x83, 0xEC, 0x2C, 0x53, 0x55, 0x56, 0x8B, 0x74, 0x24, 0x3C, 0x8B, 0x9E, 0xA8,
        0x34, 0x00, 0x00, 0x57, 0x8B, 0x7B, 0x10};
    auto hook = [&](uintptr_t at, void* fn, void* orig) {
        return MH_CreateHook(reinterpret_cast<LPVOID>(at), fn, reinterpret_cast<LPVOID*>(orig)) == MH_OK &&
               MH_EnableHook(reinterpret_cast<LPVOID>(at)) == MH_OK;
    };
    const uintptr_t f = base + RVA_ATK_FIT, r = base + RVA_ATK_REACH, m = base + RVA_ATK_MARK,
                    g = base + RVA_GRAB_BEGIN, n = base + RVA_TREE_NPC, w = base + RVA_GRAB_STEP,
                    p = base + RVA_GRAB_PICK;
    int k = 0;
    if (BytesAt(f, pF, sizeof(pF)) && BytesAt(r, pR, sizeof(pR)) && BytesAt(m, pM, sizeof(pM)) &&
        hook(f, reinterpret_cast<void*>(&hAtkFit), &oAtkFit) &&
        hook(r, reinterpret_cast<void*>(&hAtkReach), &oAtkReach) &&
        hook(m, reinterpret_cast<void*>(&hAtkMark), &oAtkMark))
        k |= 1;
    if (BytesAt(g, pG, sizeof(pG)) && hook(g, reinterpret_cast<void*>(&hGrabBegin), &oGrabBegin)) k |= 2;
    if (BytesAt(n, pN, sizeof(pN)) && BytesAt(base + RVA_TREE_PL, pP, sizeof(pP)) &&
        hook(n, reinterpret_cast<void*>(&hTreeNpc), &oTreeNpc))
        k |= 4;
    if (BytesAt(w, pW, sizeof(pW)) && hook(w, reinterpret_cast<void*>(&hGrabStep), &oGrabStep)) k |= 8;
    if (BytesAt(p, pK, sizeof(pK)) && BytesAt(base + RVA_GRAB_SWIPE, pS, sizeof(pS)) &&
        hook(p, reinterpret_cast<void*>(&hGrabPick), &oGrabPick))
        k |= 16;
    if (BytesAt(base + RVA_FX_BCAST, pX, sizeof(pX)) &&
        hook(base + RVA_FX_BCAST, reinterpret_cast<void*>(&hFxBcast), &oFxBcast))
        k |= 32;
    if (BytesAt(base + RVA_MELEE_NODE, pE, sizeof(pE)) &&
        hook(base + RVA_MELEE_NODE, reinterpret_cast<void*>(&hMeleeNode), &oMeleeNode))
        k |= 64;
    g_killHooks = k;
    return k;
}
static void KillStatsLine() // Part of the statistics logged every 30 s
{
    if (g_killAsPlayer | g_killHalf | g_killTree | g_killGoesOn | g_killRows | g_killSwipes | g_grabRowAlone |
        g_killSpared | g_herKept | g_killFaults)
        printf(
            "[kill] the Alien and her body, as with a player: attacks looked for %ld time(s), its halves %ld, hers %ld, swipes at her %ld (the red screen of one kept off this screen %ld) | the host's own animation taken %ld (waited for %ld frame(s), too late %ld) | went on after your death %ld | attacks at the one who watches or is taken already, not made %ld | her dead body kept from falling through the floor %ld | faults %ld\n",
            (long)g_killAsPlayer, (long)g_killHalf, (long)g_killTree, (long)g_killSwipes, (long)g_killFxHeld,
            (long)g_killRows, (long)g_grabRowWaits, (long)g_grabRowAlone, (long)g_killGoesOn, (long)g_killSpared,
            (long)g_herKept, (long)g_killFaults);
}
