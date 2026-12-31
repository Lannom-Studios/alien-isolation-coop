#pragma once
// The host's Alien hunts the partner's body as it hunts a player.
//
// The Alien's brain runs on the host. It decides whom to hunt, and how, through code that asks "is this the player?".
// To all of it the partner's body is an NPC: its descriptor's is_player byte (desc+0x1C) is 0, and it has no player's
// controller (chr+0x31C). By itself the Alien keeps the host's player as its target and never comes out of the vents
// for the partner, and when it does target them it charges without a route and stands. Here the partner's body counts
// as a player where the brain asks, on the host only: for the target's score and its validity, for
// ConditionTargetIsPlayer in the behaviour trees, and as "the player" of the stalk. The attack from a flanked vent is
// kept off, because its planner only knows the host's player.
//
// The rest of the file answers what an enemy asks about a player before it attacks: what can't be done to them now,
// whether they aim a flamethrower at it, and which attack an android chooses. The kill is in kills.h, the menace gauge
// in menace.h. With coop.ini relay_prey = 0 on the host the Alien hunts the host's player only.
#include "npc/senses.h" // For OFF_CHR_AIMS and OFF_REC_TARGET
#include <intrin.h>
#include <math.h>
#pragma intrinsic(_ReturnAddress)

#define RVA_ALN_SCORE 0x2D7040 // VA 0x6D7040 __thiscall(the targeting, record) ret 4: a target's score
#define RVA_ALN_VALID 0x2E71E0 // VA 0x6E71E0 __thiscall(filter, record) ret 4: is a target valid
#define RVA_TGT_ISPL 0x2EFD10 // VA 0x6EFD10 __thiscall(node, Character*, task) ret 8: ConditionTargetIsPlayer
#define RVA_VENT_Q 0x012430 // VA 0x412430 __thiscall(node, Character*, task) ret 8: the two vent conditions' evaluate
#define RVA_THE_PLAYER 0x38BAF0 // VA 0x78BAF0 __cdecl(): the character manager's players[0]
#define RVA_AI_LIVE 0x12F0C8C // VA 0x16F0C8C (u8): the targets' generation check runs while it is set
#define RVA_VT_TGTISPL 0xEE7CE8 // VA 0x12E7CE8: ConditionTargetIsPlayer's vtable (+0x3E0: the evaluate)
#define RVA_VT_FLANKQ 0xEE0B38 // VA 0x12E0B38: ConditionHasFlankedVentCloseToPlayer's
#define RVA_VT_VENTQ 0xEE0F48 // VA 0x12E0F48: ConditionHasVentCloseToAlien's (the same evaluate, left alone)
static volatile bool g_preyOn = true; // coop.ini relay_prey (the host's)
// What is in, as bits: 1 the score, 2 the validity, 4 ConditionTargetIsPlayer, 8 the flanked vent, 16 the stalk's four
// calls, 32 an android's choice of an attack, 64 may hold and may strike, 128 the flamethrower's three conditions, 256
// may attack
static volatile int g_preyHooks = 0;
static volatile long g_preyScored = 0, g_preyKept = 0, g_preyIsPl = 0, g_preyFlankOff = 0, g_preyStalk = 0,
                     g_preyFaults = 0;
static volatile long g_preyLastScore = -1;

static inline bool PreyActive()
{
    return g_preyOn && g_isHost && g_partnerChr;
}
static inline int PreyClass(uintptr_t chr)
{
    const uintptr_t d = *reinterpret_cast<const uintptr_t*>(chr + 0x64);
    return d ? (int)*reinterpret_cast<const uint32_t*>(d + 4) : -1;
} // The character's class (1 an Alien, 2 and 7 androids), or -1. Only in a __try.
// The validated current target of an NPC (the engine's own check, VA 0x40A3D0), or 0. Call it only in a __try.
static inline uintptr_t PreyTargetOf(uintptr_t chr)
{
    const uintptr_t tm = *reinterpret_cast<const uintptr_t*>(chr + OFF_CHR_AIMS);
    if (!tm) return 0;
    const uintptr_t rec = *reinterpret_cast<const uintptr_t*>(tm + 0x10);
    if (!rec) return 0;
    const uintptr_t t = *reinterpret_cast<const uintptr_t*>(rec + OFF_REC_TARGET);
    if (!t) return 0;
    if (!*reinterpret_cast<const uint8_t*>(g_base + RVA_AI_LIVE)) return 0;
    return *reinterpret_cast<const uint32_t*>(rec + 0x430) == *reinterpret_cast<const uint32_t*>(t + 0x50) ? t : 0;
}
static inline void PreyRelease(uintptr_t rec) // Releases a record's reference as the engine does (VA 0x6D752C: no lock)
{
    int32_t* rc = reinterpret_cast<int32_t*>(rec + 0x14);
    if (--*rc == 0)
    {
        void* b = reinterpret_cast<void*>(rec + 0x10);
        (*reinterpret_cast<void(__fastcall**)(void*, void*)>(*reinterpret_cast<uintptr_t*>(b) + 4))(b, nullptr);
    }
}

// ---- the score ----
// Only the update of the Alien's targeting (VA 0x71E220) calls VA 0x6D7040. The score is a bitmask: a route, seen
// recently and close, damage, a gunshot, the senses, the route's length, the current target, a player. The highest
// differing bit wins: in order of distance, the first better record replaces the current one. A player always scores
// (bit 0x1), is never rejected early (an NPC that was only heard is, while the Alien is backstage) and gets the route
// bits. PreyScoreAsPlayer is the same calculation with "the target is a player" true.
typedef uint32_t(__fastcall* tAlnScore)(void* tm, void* edx, uintptr_t rec);
static tAlnScore oAlnScore = nullptr;
static uint32_t PreyScoreAsPlayer(uintptr_t T, uintptr_t rec)
{
    const float now = (float)*reinterpret_cast<const double*>(g_base + RVA_GAME_TIME), INF = INFINITY;
    auto F = [&](int o) { return *reinterpret_cast<const float*>(rec + o); };
    auto age = [&](int o) {
        const float t = F(o);
        return t < 0.f ? INF : now - t;
    };
    const bool cur = rec == *reinterpret_cast<const uintptr_t*>(T + 0x10),
               route = *reinterpret_cast<const int32_t*>(rec + 0x444) == 0;
    const int32_t k = *reinterpret_cast<const int32_t*>(rec + 0x438);
    // How long ago the target was seen (tV), a gunshot (tW), damage (tD), the combined sense at threshold 2 (tC)
    const float tV = age(0x54), tW = age(0xC8), tD = age(0x1B0), tC = age(0x380);
    // tR: how long ago the most recent sense was. d2: the route's length, squared.
    const float tR = k == -1 ? INF : now - F(0x54 + k * 0x74), d2 = F(0x460) * F(0x460);
    auto in = [&](float v, float a, float b) { return v < a || (cur && v < b); };
    uint32_t s = 1u | (cur ? 2u : 0u); // A player: the bit 0x1, and no early reject
    if (route)
    {
        if (in(d2, 49.f, 144.f)) s |= 0x4;
        if (in(tR, 20.f, 30.f)) s |= 0x8;
        if (in(d2, 225.f, 400.f)) s |= 0x10;
        if (in(tV, 10.f, 20.f)) s |= 0x20;
        if (in(tC, 10.f, 20.f)) s |= 0x40;
        if (in(tW, 10.f, 20.f)) s |= 0x80;
        if (in(tD, 15.f, 25.f)) s |= 0x100;
        if (in(tV, 3.f, 5.f) && in(d2, 64.f, 121.f)) s |= 0x200;
        if (in(tV, 1.f, 3.f) && in(d2, 9.f, 25.f)) s |= 0x400;
        s |= 0x800;
    }
    *reinterpret_cast<float*>(rec + 0x44C) = (float)s; // The last score, as the original keeps it
    return s;
}
static uint32_t __fastcall hAlnScore(void* tm, void* edx, uintptr_t rec) // On the AI's thread: no I/O
{
    if (PreyActive() && rec)
    {
        uint32_t s = 0;
        bool mine = false;
        __try
        {
            if (*reinterpret_cast<const uintptr_t*>(rec + OFF_REC_TARGET) == g_partnerChr)
            {
                const uintptr_t T = reinterpret_cast<uintptr_t>(tm), bm = *reinterpret_cast<const uintptr_t*>(T + 4);
                const uintptr_t owner = bm ? *reinterpret_cast<const uintptr_t*>(bm + 0x128) : 0;
                if (owner && PreyClass(owner) == 1)
                {
                    s = PreyScoreAsPlayer(T, rec);
                    mine = true;
                }
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            mine = false;
            InterlockedIncrement(&g_preyFaults);
        }
        if (mine)
        {
            InterlockedIncrement(&g_preyScored);
            InterlockedExchange(&g_preyLastScore, (long)s);
            __try
            {
                PreyRelease(rec);
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                InterlockedIncrement(&g_preyFaults);
            } // The original releases it for its caller
            return s;
        }
    }
    return oAlnScore(tm, edx, rec);
}
// ---- the validity ----
// An Alien drops an NPC to which it has no route (the record's +0x444 == 1, which also means "the target is
// backstage"), but a player stays. The partner's record is judged as a player's.
typedef uint32_t(__fastcall* tAlnValid)(void* flt, void* edx, uintptr_t rec);
static tAlnValid oAlnValid = nullptr;
// On the AI's thread. Every NPC's targeting comes through here, from ten callers.
static uint32_t __fastcall hAlnValid(void* flt, void* edx, uintptr_t rec)
{
    bool asPl = false;
    if (PreyActive() && rec && flt)
    {
        __try
        {
            if (*reinterpret_cast<const uintptr_t*>(rec + OFF_REC_TARGET) == g_partnerChr &&
                *reinterpret_cast<const int32_t*>(rec + 0x444) == 1)
            {
                const uintptr_t owner = *reinterpret_cast<const uintptr_t*>(reinterpret_cast<uintptr_t>(flt) + 4);
                asPl = owner && PreyClass(owner) == 1;
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            asPl = false;
        }
    }
    if (!asPl) return oAlnValid(flt, edx, rec);
    int32_t* rc = reinterpret_cast<int32_t*>(rec + 0x14);
    int32_t* rt = reinterpret_cast<int32_t*>(rec + 0x444);
    ++*rc;
    *rt = 0; // 0: it has a route. ++*rc is a reference of our own across the call, because the original releases one.
    const uint32_t r = oAlnValid(flt, edx, rec);
    *rt = 1;
    __try
    {
        PreyRelease(rec);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_preyFaults);
    }
    InterlockedIncrement(&g_preyKept);
    return r;
}
// ---- ConditionTargetIsPlayer ----
// The Alien's trees ask it in five places. For an NPC they take TARGET_IS_NPC_BRANCH (NOT_WITHDRAWING each time, an
// idle when there is no route). With true the vents, the ambush, the threat-aware behaviour, the attack, the search,
// the backstage stalk and its sweep run for the partner too. The way out of the vents follows the target by itself.
typedef uint32_t(__fastcall* tCond)(void* node, void* edx, uintptr_t chr, void* task);
static tCond oTgtIsPl = nullptr, oVentQ = nullptr;
static bool HerHides(); // In hides.h: the partner is in a hiding place, and this game knows where
// Every character's trees ask this (21 uses). True for an Alien that hunts the partner, and for any NPC that does so
// while the partner hides.
static uint32_t __fastcall hTgtIsPl(void* node, void* edx, uintptr_t chr, void* task)
{
    const uint32_t r = oTgtIsPl(node, edx, chr, task);
    if (r || !PreyActive() || !chr) return r;
    __try
    {
        if ((PreyClass(chr) == 1 || HerHides()) && PreyTargetOf(chr) == g_partnerChr)
        {
            InterlockedIncrement(&g_preyIsPl);
            return 1;
        }
    } // Exactly 1: it is a connector's index
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_preyFaults);
    }
    return r;
}
// ---- the flanked-vent attack, off while the Alien hunts the partner ----
// Its vent planner reads the host's player by itself (VA 0x414200, 0x413F80, 0x414440, 0x4134A0), so the Alien would
// come out flanking the host. ConditionHasFlankedVentCloseToPlayer shares its evaluate with
// ConditionHasVentCloseToAlien: the vtable tells them apart.
static uint32_t __fastcall hVentQ(void* cond, void* edx, uintptr_t chr, void* task)
{
    if (PreyActive() && cond && chr)
    {
        __try
        {
            if (*reinterpret_cast<const uintptr_t*>(cond) == g_base + RVA_VT_FLANKQ &&
                PreyTargetOf(chr) == g_partnerChr)
            {
                InterlockedIncrement(&g_preyFlankOff);
                return 0;
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            InterlockedIncrement(&g_preyFaults);
        }
    }
    return oVentQ(cond, edx, chr, task);
}
// ---- the stalk's "the player" ----
// With no sensed target the tree runs the frontstage stalk, around the_player (VA 0x78BAF0). Four of the role's calls
// of that function go to a stub each, which finds its Alien in the caller's registers and gives the partner's body
// while that Alien hunts it: the role's centre (VA 0x757273: esi = the role, its +0x10 the Alien), the stalk box (VA
// 0x7586AC: [ebp+8] = the Alien, a cdecl argument), the role driver's 9 m check (VA 0x758AF7: esi = the driver,
// [[esi+4]+0x10]) and its look-at (VA 0x757326: ecx = the driver). The role's other three calls only ask whether there
// is a player. Every register but eax comes back as it was, because the original call leaves edx alone and the caller
// may count on that.
static uintptr_t __cdecl PreyHunted(uintptr_t alien) // The player this Alien hunts: the partner's body, or the_player
{
    if (PreyActive() && alien)
    {
        __try
        {
            if (PreyClass(alien) == 1 && PreyTargetOf(alien) == g_partnerChr)
            {
                InterlockedIncrement(&g_preyStalk);
                return g_partnerChr;
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            InterlockedIncrement(&g_preyFaults);
        }
    }
    return reinterpret_cast<uintptr_t(__cdecl*)()>(g_base + RVA_THE_PLAYER)();
}
static __declspec(naked) void PreyStubRoleCentre() // VA 0x757273
{
    __asm {
        push ecx
        push edx
        push dword ptr [esi + 0x10]
        call PreyHunted
        add esp, 4
        pop edx
        pop ecx
        ret
    }
}
static __declspec(naked) void PreyStubBox() // VA 0x7586AC
{
    __asm {
        push ecx
        push edx
        push dword ptr [ebp + 8]
        call PreyHunted
        add esp, 4
        pop edx
        pop ecx
        ret
    }
}
static __declspec(naked) void PreyStubDriverNear() // VA 0x758AF7
{
    __asm {
        push ecx
        push edx
        mov eax, dword ptr [esi + 4]
        push dword ptr [eax + 0x10]
        call PreyHunted
        add esp, 4
        pop edx
        pop ecx
        ret
    }
}
static __declspec(naked) void PreyStubDriverLook() // VA 0x757326
{
    __asm {
        push ecx
        push edx
        mov eax, dword ptr [ecx + 4]
        push dword ptr [eax + 0x10]
        call PreyHunted
        add esp, 4
        pop edx
        pop ecx
        ret
    }
}
static const uintptr_t kStalkCall[4] = {0x357273, 0x3586AC, 0x358AF7, 0x357326}; // The calls (E8 rel32), as RVAs
static bool PreyRetarget(GameBase base, uintptr_t rva, void* stub) // Points one call at a stub (before any level runs)
{
    const uintptr_t c = base + rva;
    uint8_t op = 0;
    int32_t rel = 0;
    if (!SafeCopy(c, &op, 1) || op != 0xE8 || !SafeCopy(c + 1, &rel, 4) || c + 5 + rel != base + RVA_THE_PLAYER)
        return false; // It is relative, so this holds at any load address
    const int32_t nrel = (int32_t)(reinterpret_cast<uintptr_t>(stub) - (c + 5));
    DWORD old = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(c + 1), 4, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(reinterpret_cast<void*>(c + 1), &nrel, 4);
    VirtualProtect(reinterpret_cast<void*>(c + 1), 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(c), 5);
    return true;
}

// ---- what can't be done to the partner now (relay_melee), and the flamethrower ----
// An android asks two questions, before its hold and at its strike's contact: VA 0x64EFB0 __thiscall(its AT 66,
// Character* victim, u8 the hold has begun) ret 8 and VA 0x64F060 __thiscall(its strike, Character* target) ret 4, both
// with the answer in al. They refuse a player whom a script protects, who is in a scripted animation, in a locker or a
// vent, or crouched deep. For anyone else they say yes. For the partner's body the answer is the partner's word
// (HerWord in copies.h).
//
// The Alien's stand-off before a flamethrower (AT 88) asks whether its target's weapon is one it is wary of, has ammo,
// and is aimed at it (within the node's angle, in radians at +0x14; +0x18: only while the aim is held): VA 0x6D3A30,
// 0x6D3980 and 0x6D34D0, each __thiscall(node, Character*, task) ret 8. To the engine the hands of the partner's body
// are empty, so without the partner's word the Alien comes at them through a raised flamethrower.
#define RVA_MAY_HOLD 0x24EFB0
#define RVA_MAY_STRIKE 0x24F060
// VA 0x6F5770 __thiscall(node, Character*, task) ret 8: the trees' "allowed to attack the target". It asks for the mark
// "not to be touched" only with a player's descriptor: without the hook the Alien takes the partner out of a locker
// that they are climbing into.
#define RVA_MAY_ATTACK 0x2F5770
#define RVA_VT_MAYATK 0xEE84F0 // VA 0x12E84F0: its vtable
#define RVA_WEP_PROP 0x2D3A30
#define RVA_WEP_AMMO 0x2D3980
#define RVA_AIM_LESS 0x2D34D0
// VA 0x12D3228, 0x12D2E20, 0x12CE958: the vtables of the flamethrower's three conditions (+0x3E0: the evaluate)
#define RVA_VT_WEPPROP 0xED3228
#define RVA_VT_WEPAMMO 0xED2E20
#define RVA_VT_AIMLESS 0xECE958
typedef uint32_t(__fastcall* tMayHold)(uintptr_t act, void* edx, uintptr_t victim, uint32_t begun);
typedef uint32_t(__fastcall* tMayStrike)(uintptr_t act, void* edx, uintptr_t victim);
static tMayHold oMayHold = nullptr;
static tMayStrike oMayStrike = nullptr;
static tCond oWepProp = nullptr, oWepAmmo = nullptr, oAimLess = nullptr;
static volatile long g_herSpared = 0, g_preyFlame = 0;
// On the display thread and the main thread, so it only reads
static uint32_t __fastcall hMayHold(uintptr_t act, void* edx, uintptr_t victim, uint32_t begun)
{
    const uint32_t r = oMayHold(act, edx, victim, begun);
    if (!(r & 0xFF) || !victim || victim != g_partnerChr || !g_isHost || !MeleeOn()) return r;
    const int w = HerWord();
    if (w <= 0) return r;
    if (!(w & (HW_HIDDEN | HW_DEEP)) && ((begun & 0xFF) || !(w & (HW_NOGRAB | HW_NOHIT)))) return r;
    InterlockedIncrement(&g_herSpared);
    return 0;
}
static uint32_t __fastcall hMayStrike(uintptr_t act, void* edx, uintptr_t victim)
{
    const uint32_t r = oMayStrike(act, edx, victim);
    if (!(r & 0xFF) || !victim || victim != g_partnerChr || !g_isHost || !MeleeOn()) return r;
    const int w = HerWord();
    if (w <= 0 || !(w & (HW_NOHIT | HW_HIDDEN))) return r;
    InterlockedIncrement(&g_herSpared);
    return 0;
}
static tCond oMayAttack = nullptr;
static uint32_t __fastcall hMayAttack(void* node, void* edx, uintptr_t chr, void* task) // On the AI's threads
{
    const uint32_t r = oMayAttack(node, edx, chr, task);
    if (!(r & 0xFF) || !chr || !g_isHost || !g_partnerChr || !(PreyActive() || MeleeOn())) return r;
    bool hers = false;
    __try
    {
        hers = PreyTargetOf(chr) == g_partnerChr;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_preyFaults);
    }
    if (!hers) return r;
    const int w = HerWord();
    if (w <= 0 || !(w & HW_NOHIT)) return r;
    InterlockedIncrement(&g_herSpared);
    return 0;
}
static inline bool PreyOnHer(uintptr_t chr)
{
    return chr && PreyClass(chr) == 1 && PreyTargetOf(chr) == g_partnerChr;
} // An Alien that hunts the partner. Only in a __try.
static uint32_t __fastcall hWepProp(void* node, void* edx, uintptr_t chr, void* task) // On the AI's threads
{
    if (PreyActive())
    {
        __try
        {
            if (PreyOnHer(chr) && *reinterpret_cast<const int*>(reinterpret_cast<uintptr_t>(node) + 0x14) == 0)
            {
                const int w = HerWord();
                if (w > 0 && (w & HW_FLAME))
                {
                    InterlockedIncrement(&g_preyFlame);
                    return 1;
                }
                return 0;
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            InterlockedIncrement(&g_preyFaults);
        }
    }
    return oWepProp(node, edx, chr, task);
}
static uint32_t __fastcall hWepAmmo(void* node, void* edx, uintptr_t chr, void* task)
{
    if (PreyActive())
    {
        __try
        {
            if (PreyOnHer(chr))
            {
                const int w = HerWord();
                return w > 0 && (w & HW_FLAME) ? 1u : 0u;
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            InterlockedIncrement(&g_preyFaults);
        }
    }
    return oWepAmmo(node, edx, chr, task);
}
static uint32_t __fastcall hAimLess(void* node, void* edx, uintptr_t chr, void* task)
{
    if (PreyActive())
    {
        __try
        {
            if (PreyOnHer(chr))
            {
                float yaw = 0.0f;
                const int w = HerWord(&yaw);
                const uintptr_t n = reinterpret_cast<uintptr_t>(node);
                if (w < 0 || (*reinterpret_cast<const uint8_t*>(n + 0x18) && !(w & HW_AIM))) return 0;
                const float* a = reinterpret_cast<const float*>(chr + OFF_CHR_POS);
                const float* p = reinterpret_cast<const float*>(g_partnerChr + OFF_CHR_POS);
                const float dx = a[0] - p[0], dy = a[1] - p[1], dz = a[2] - p[2],
                            l = sqrtf(dx * dx + dy * dy + dz * dz);
                if (!(l > 0.01f)) return 1;
                float c = (dx * sinf(yaw) + dz * cosf(yaw)) / l;
                if (c > 1.0f) c = 1.0f;
                if (c < -1.0f) c = -1.0f;
                return acosf(c) < *reinterpret_cast<const float*>(n + 0x14) ? 1u : 0u;
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            InterlockedIncrement(&g_preyFaults);
        }
    }
    return oAimLess(node, edx, chr, task);
}

// ---- an android's attack on the partner is chosen as on a player (relay_melee) ----
// VA 0x6F3CA0 __thiscall(the melee component, Character* target) ret 4 picks the kind from what is in reach (+8 and on,
// a byte each: 0 a strike, 1 a grab, 2 a finisher). It leaves the kind at +0x10, and at +0x81C (1, 2, 3) as the mode by
// which the attack is then drawn. For a target without a player's descriptor it takes the finisher whenever one is in
// reach, else a strike, and never the strangling grab.
//
// Its rules for a player, from the same code: the finisher once the player's health is below a strike's damage
// (attributes +0x2B0), unless they are crouched deep. No strangling for +0x2B8 seconds after the last one's end (10 for
// a Working Joe; 5, +0x2BC, after a block), and never of a player crouched deep. Strikes otherwise. hMeleePick applies
// them and writes its choice over the original's. The game notes the end of a strangling for a player's descriptor only
// (VA 0x6F2AC0), so for the partner's body there is g_herGrabAt.
#define RVA_MELEE_PICK 0x2F3CA0 // VA 0x6F3CA0
typedef void(__fastcall* tMeleePick)(void* mm, void* edx, uintptr_t target);
static tMeleePick oMeleePick = nullptr;
static volatile long g_joePick[3] = {0, 0, 0};
// On the AI's threads: it reads, and writes a few fields of the melee component. No I/O.
static void __fastcall hMeleePick(void* mm, void* edx, uintptr_t target)
{
    const bool hers = target && g_isHost && target == g_partnerChr && MeleeOn();
    int was = 0, wasKind = 0;
    if (hers)
    {
        __try
        {
            was = *reinterpret_cast<const int*>(reinterpret_cast<uintptr_t>(mm) + 0x81C);
            wasKind = *reinterpret_cast<const int*>(reinterpret_cast<uintptr_t>(mm) + 0x10);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            was = 0;
        }
    }
    oMeleePick(mm, edx, target);
    if (!hers) return;
    __try
    {
        const uintptr_t M = reinterpret_cast<uintptr_t>(mm), comp = *reinterpret_cast<const uintptr_t*>(M + 4),
                        own = comp ? *reinterpret_cast<const uintptr_t*>(comp + 0x128) : 0;
        const int cls = own ? PreyClass(own) : -1;
        if (cls != 2 && cls != 7) return;
        const uint8_t* reach = reinterpret_cast<const uint8_t*>(M + 8);
        if (!(reach[0] | reach[1] | reach[2] | reach[3] | reach[4]))
            return; // Nothing in reach: the original left it all as it was
        const uintptr_t at = *reinterpret_cast<const uintptr_t*>(own + 0x1154);
        if (!at) return;
        // The partner's health on the player's own scale, which ends at 1000
        const int most = ChrMaxHealth(target), hp = most > 0 ? (int)ChrHealth(target) * 1000 / most : 1000;
        const int strike = *reinterpret_cast<const int16_t*>(at + 0x2B0), w = HerWord();
        const bool deep = w >= 0 ? (w & HW_DEEP) != 0 : *reinterpret_cast<const uint8_t*>(target + 0x2B0) != 0;
        int kind = was == 2 ? 1 : was == 3 ? 2 : 0;
        if (kind == 2 && hp >= strike)
            kind = 1; // A finisher chosen while they were weaker: VA 0x710DE0 takes it back the same way
        if (w > 0 && (w & HW_NOGRAB))
            kind = 0; // Kept from grabs, or in a scripted animation: a strike at most, as for the player
        else if (hp < strike && !deep)
            kind = 2;
        else
        {
            // The time since the last strangling's end. Below 0 it is from another level's clock.
            const double since = *reinterpret_cast<const double*>(g_base + RVA_GAME_TIME) - g_herGrabAt;
            if ((since >= 0.0 && since < *reinterpret_cast<const float*>(at + 0x2B8)) || deep)
                kind = 0;
            else if (kind == 0)
                kind = 1;
        }
        *reinterpret_cast<int*>(M + 0x81C) = kind + 1;
        if (reach[kind])
        {
            *reinterpret_cast<uint8_t*>(M + 0xD) = 1;
            *reinterpret_cast<int*>(M + 0x10) = kind;
            InterlockedIncrement(&g_joePick[kind]);
        }
        else
        {
            *reinterpret_cast<uint8_t*>(M + 0xD) = 0;
            *reinterpret_cast<int*>(M + 0x10) = wasKind;
        } // That kind isn't in reach yet: it closes in, as on the player
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_preyFaults);
    }
}

static int InstallPreyHooks(GameBase base)
{
    static const unsigned char pM[] = {
        0x83, 0xEC, 0x38, 0x33, 0xC0, 0x89, 0x44, 0x24}; // sub esp,0x38; xor eax,eax; mov [esp+..],eax
    static const unsigned char pS[] = {
        0x53, 0x8B, 0xDC, 0x83, 0xEC, 0x08, 0x83, 0xE4}; // push ebx; mov ebx,esp; sub esp,8; and esp,..
    static const unsigned char pV[] = {0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x6A, 0xFF}; // mov eax,fs:[0]; push -1
    static const unsigned char pI[] = {
        0x8B, 0x44, 0x24, 0x04, 0x56, 0x57, 0x8B, 0xB8}; // mov eax,[esp+4]; push esi; push edi; mov edi,[eax+..
    static const unsigned char pI8[] = {
        0xA8, 0x34, 0x00, 0x00, 0x8B, 0x77, 0x10, 0x85}; // ..0x34A8]; mov esi,[edi+0x10]; test
    static const unsigned char pQ[] = {
        0x8B, 0x41, 0x14, 0x8B, 0x4C, 0x24, 0x04, 0x8B}; // mov eax,[ecx+0x14]; mov ecx,[esp+4]; mov edx,..
    static const unsigned char pQ8[] = {
        0x91, 0xF0, 0x34, 0x00, 0x00, 0x8B, 0x4A, 0x24}; // ..[ecx+0x34F0]; mov ecx,[edx+0x24]
    // The stalk's four calls, with a check of the code around each that sets the registers its stub reads
    static const unsigned char pC1[] = {0x56, 0x8B, 0xF1}; // VA 0x757270: push esi; mov esi,ecx (then the call)
    static const unsigned char pC2[] = {
        0x8B, 0x75, 0x08, 0x8B, 0x8E, 0x9C, 0x34, 0x00}; // after VA 0x7586AC: mov esi,[ebp+8]; mov ecx,[esi+0x349C]
    static const unsigned char pC3[] = {0x56, 0x8B, 0xF1, 0x8B, 0x46, 0x04, 0x8B,
        0x48}; // VA 0x758AA9: push esi; mov esi,ecx; mov eax,[esi+4]; mov ecx,[eax+0x10]
    static const unsigned char pC4[] = {
        0x80, 0x79, 0x28, 0x00, 0x74, 0x2F}; // VA 0x757320: cmp byte [ecx+0x28],0; je (then the call)
    auto hook = [&](uintptr_t at, void* fn, void* orig) {
        return MH_CreateHook(reinterpret_cast<LPVOID>(at), fn, reinterpret_cast<LPVOID*>(orig)) == MH_OK &&
               MH_EnableHook(reinterpret_cast<LPVOID>(at)) == MH_OK;
    };
    auto slotIs = [&](uintptr_t vt, uintptr_t fn) {
        uintptr_t v = 0;
        return SafeRead(base + vt + 0x3E0, &v) && v == base + fn;
    };
    int r = 0;
    const uintptr_t s = base + RVA_ALN_SCORE, v = base + RVA_ALN_VALID, i = base + RVA_TGT_ISPL, q = base + RVA_VENT_Q;
    if (BytesAt(s, pS, 8) && hook(s, reinterpret_cast<void*>(&hAlnScore), &oAlnScore)) r |= 1;
    if (BytesAt(v, pV, 8) && hook(v, reinterpret_cast<void*>(&hAlnValid), &oAlnValid)) r |= 2;
    if (BytesAt(i, pI, 8) && BytesAt(i + 8, pI8, 8) && slotIs(RVA_VT_TGTISPL, RVA_TGT_ISPL) &&
        hook(i, reinterpret_cast<void*>(&hTgtIsPl), &oTgtIsPl))
        r |= 4;
    if (BytesAt(q, pQ, 8) && BytesAt(q + 8, pQ8, 8) && slotIs(RVA_VT_FLANKQ, RVA_VENT_Q) &&
        slotIs(RVA_VT_VENTQ, RVA_VENT_Q) && hook(q, reinterpret_cast<void*>(&hVentQ), &oVentQ))
        r |= 8;
    // The stalk's four calls, all or none: the role's centre and box would otherwise disagree
    if (BytesAt(base + 0x357270, pC1, 3) && BytesAt(base + 0x3586B1, pC2, 8) && BytesAt(base + 0x358AA9, pC3, 8) &&
        BytesAt(base + 0x357320, pC4, 6))
    {
        bool calls = true;
        for (int k = 0; k < 4 && calls; k++)
        { // Each is an E8 rel32 to the_player. All are checked before any is changed.
            const uintptr_t c = base + kStalkCall[k];
            uint8_t op = 0;
            int32_t rel = 0;
            calls =
                SafeCopy(c, &op, 1) && op == 0xE8 && SafeCopy(c + 1, &rel, 4) && c + 5 + rel == base + RVA_THE_PLAYER;
        }
        if (calls && PreyRetarget(base, kStalkCall[0], reinterpret_cast<void*>(&PreyStubRoleCentre)) &&
            PreyRetarget(base, kStalkCall[1], reinterpret_cast<void*>(&PreyStubBox)) &&
            PreyRetarget(base, kStalkCall[2], reinterpret_cast<void*>(&PreyStubDriverNear)) &&
            PreyRetarget(base, kStalkCall[3], reinterpret_cast<void*>(&PreyStubDriverLook)))
            r |= 16;
    }
    const uintptr_t mp = base + RVA_MELEE_PICK;
    if (BytesAt(mp, pM, 8) && hook(mp, reinterpret_cast<void*>(&hMeleePick), &oMeleePick)) r |= 32;
    { // What can't be done to the partner now, and the flamethrower
        static const unsigned char pH[] = {
            0x8B, 0x41, 0x04, 0x83, 0xB8, 0x2C, 0x03, 0x00}; // mov eax,[ecx+4]; cmp dword [eax+0x32C],4
        static const unsigned char pK[] = {
            0x8B, 0x49, 0x04, 0x8B, 0x41, 0x64, 0x8B, 0x40}; // mov ecx,[ecx+4]; mov eax,[ecx+0x64]; mov eax,[eax+4]
        static const unsigned char pP[] = {0x8B, 0x44, 0x24, 0x04, 0x53, 0x56, 0x57, 0x8B},
                                   pP8[] = {0xB8, 0xA8, 0x34, 0x00, 0x00, 0x8B, 0x77, 0x10};
        static const unsigned char pL[] = {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x8B, 0x45},
                                   pL8[] = {0x08, 0x83, 0xEC, 0x34, 0x53, 0x56, 0x57, 0x8B};
        static const unsigned char
            pA[] = {0x83, 0xEC, 0x08, 0x53, 0x8B, 0x5C, 0x24, 0x10},
            pA8[] = {0x55, 0x8B, 0xAB, 0x00, 0x32, 0x00, 0x00,
                0x56}; // sub esp,8; push ebx; mov ebx,[esp+0x10]; push ebp; mov ebp,[ebx+0x3200]; push esi
        const uintptr_t ma = base + RVA_MAY_ATTACK;
        if (BytesAt(ma, pA, 8) && BytesAt(ma + 8, pA8, 8) && slotIs(RVA_VT_MAYATK, RVA_MAY_ATTACK) &&
            hook(ma, reinterpret_cast<void*>(&hMayAttack), &oMayAttack))
            r |= 256;
        const uintptr_t h1 = base + RVA_MAY_HOLD, h2 = base + RVA_MAY_STRIKE, c1 = base + RVA_WEP_PROP,
                        c2 = base + RVA_WEP_AMMO, c3 = base + RVA_AIM_LESS;
        if (BytesAt(h1, pH, 8) && BytesAt(h2, pK, 8) && hook(h1, reinterpret_cast<void*>(&hMayHold), &oMayHold) &&
            hook(h2, reinterpret_cast<void*>(&hMayStrike), &oMayStrike))
            r |= 64;
        if (BytesAt(c1, pP, 8) && BytesAt(c1 + 8, pP8, 8) && slotIs(RVA_VT_WEPPROP, RVA_WEP_PROP) &&
            BytesAt(c2, pI, 8) && BytesAt(c2 + 8, pI8, 8) && slotIs(RVA_VT_WEPAMMO, RVA_WEP_AMMO) &&
            BytesAt(c3, pL, 8) && BytesAt(c3 + 8, pL8, 8) && slotIs(RVA_VT_AIMLESS, RVA_AIM_LESS) &&
            hook(c1, reinterpret_cast<void*>(&hWepProp), &oWepProp) &&
            hook(c2, reinterpret_cast<void*>(&hWepAmmo), &oWepAmmo) &&
            hook(c3, reinterpret_cast<void*>(&hAimLess), &oAimLess))
            r |= 128;
    }
    g_preyHooks = r;
    return r;
}
static void PreyStatsLine() // Part of the statistics logged every 30 s (on the host)
{
    if (g_isHost && (g_herSpared | g_preyFlame))
        printf(
            "[prey] her word: an attack on her refused %ld time(s) (hidden, crouched deep, in a scene, protected), the Alien wary of the partner's flamethrower %ld\n",
            (long)g_herSpared, (long)g_preyFlame);
    if (g_isHost && (g_joePick[0] | g_joePick[1] | g_joePick[2]))
        printf(
            "[grab] host: the androids' choices on her body, as on a player: a strike %ld time(s), a strangle %ld, a finisher %ld\n",
            (long)g_joePick[0], (long)g_joePick[1], (long)g_joePick[2]);
    if (!g_isHost || !(g_preyScored | g_preyKept | g_preyIsPl | g_preyFlankOff | g_preyStalk | g_preyFaults)) return;
    printf(
        "[prey] the host's Alien and her body: her record scored as a player's %ld time(s) (the last %ld), kept as a player's with no route %ld, \"the target is a player\" for her %ld, the flanked-vent attack held back %ld, the stalk on her %ld | faults %ld\n",
        (long)g_preyScored, (long)g_preyLastScore, (long)g_preyKept, (long)g_preyIsPl, (long)g_preyFlankOff,
        (long)g_preyStalk, (long)g_preyFaults);
}
