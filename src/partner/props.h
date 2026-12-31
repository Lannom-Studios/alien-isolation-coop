#pragma once
// What the partner's character holds, and what it does with its hands.
//
// The levels have nothing placed for this character. So each thing is an instance of one of the game's own archetypes,
// made at runtime the way the game makes a thrown item (VA 0x7B5050): the template by its name, an instance of it, the
// instance's activation. Every archetype used is in all 19 levels with the same contents. There are two kinds:
// - Slot items: the NPCs' shotgun, revolver, maintenance jack, flamethrower and motion tracker, the player's stun baton
//   and bolt gun. The item manager gives them to the character, put away; hands.h then draws, aims, reloads and puts
//   them away as for the copies of the host's NPCs, and the engine keeps a held one on the weapon bone. They damage
//   nobody: the partner's own hits come over the bus (bus.h).
// - Moved things: the flashlight's beam ("torch" in the names), the tracker's live screen, the flame, the ion torch
//   ("cutter"). They are placed in every frame after the character's IK, and parked far below it while not in use.
// coop.ini relay_props is how much of it this machine draws: 0 nothing, 1 the flashlight, 2 also the guns, 3 also the
// tracker, the jack and the baton, 4 also the ion torch (the default). What the two machines send doesn't depend on it.
// PropsTick makes, gives, hides and fires on the engine thread, a hook on the main thread does the placing. The table
// of the instances is guarded by the engine's script lock (recursive), which the hook only tries.
#include "partner/partner.h"
#include "npc/hands.h"
#include "npc/weapons.h"
#include "core/pins.h"
#include "core/entity.h"

// VA 0x930950 __thiscall(entity manager, holder* out, const u32* template, const float m[12]) ret 0xC: a new instance
#define RVA_INST_NEW 0x530950
// VA 0x924B60 __thiscall(entity manager, holder by value) ret 4 -> al 1: its content was built. Releases one reference
#define RVA_INST_START 0x524B60
// VA 0x9225A0 __thiscall(entity manager, holder* out, u32 id) ret 8: an instance by its id (with the script lock held)
#define RVA_INST_BYID 0x5225A0
#define RVA_INST_MOVE 0x4BC500 // VA 0x8BC500 __cdecl(holder*, const float m[12])
// VA 0x7A3040 __thiscall(item manager, Character*, const u32 handle[2], u8 put away) ret 0xC: done in the next frame
#define RVA_ITEM_GIVE 0x3A3040
// VA 0x8B4B80 __cdecl(const holder*) -> the item object of a weapon's LOGIC node, or 0 if it doesn't have one yet
#define RVA_ITEM_OF 0x4B4B80
#define RVA_ITEM_MANAGER 0x12F0DE8 // VA 0x16F0DE8: the item manager
// VA 0x6A2FB0 bool __thiscall(chr+0x3F0, int bone, 7 = the final pose, float out[16], aligned to 16) ret 0xC
#define RVA_BONE_WORLD 0x2A2FB0
#define RVA_BONE_FIND 0x2B3100 // VA 0x6B3100 int __thiscall(chr+0x3F0, const char* name, 7) ret 8
// VA 0x7C9EB0 __fastcall(inventory): updates the held items, then turns the flashlight on or off by chr+0x2BA (hooked)
#define RVA_INV_AFTER_IK 0x3C9EB0
#define RVA_ENT_SAVE 0x530A50 // VA 0x930A50 __thiscall(entity manager, save) ret 4: saves the live instances (hooked)
#define RVA_AIM_TREE 0x272B30 // VA 0x672B30 __fastcall(aim action): picks the standing or crouched aim tree (hooked)
#define OFF_CHR_TORCH 0x2BA // u8: this character's flashlight is to be on (the NPCs' sight reads it too, VA 0x785260)
#define OFF_CHR_ANIM 0x3F0
typedef void(__fastcall* tInstNew)(void* mgr, void* edx, uintptr_t* out, const uint32_t* tmpl, const float* m);
typedef uint32_t(__fastcall* tInstStart)(void* mgr, void* edx, uintptr_t holder);
typedef void(__fastcall* tInstById)(void* mgr, void* edx, uintptr_t* out, uint32_t id);
typedef void(__cdecl* tInstMove)(uintptr_t* holder, const float* m);
// An instance's vt+0x10C, which fires a pin of it
typedef void(__fastcall* tInstPin)(void* node, void* edx, uintptr_t* holder, const uint32_t* pin, uint32_t zero);
typedef void(__fastcall* tChildOf)(void* node, void* edx, uintptr_t* out, const uint32_t* id); // a node's vt+0x0C
typedef uint32_t(__fastcall* tItemGive)(void* mgr, void* edx, uintptr_t chr, const uint32_t* handle, uint32_t away);
typedef uintptr_t(__cdecl* tItemOf)(const uintptr_t* holder);
typedef bool(__fastcall* tBoneWorld)(void* anim, void* edx, int bone, uint32_t stage, float* out);
typedef int(__fastcall* tBoneFind)(void* anim, void* edx, const char* name, uint32_t stage);

// The pins' ShortGuids (their four bytes read as a little-endian number)
enum : uint32_t
{
    PP_SHOW = 0xED66A970u,
    PP_HIDE = 0x463C7758u,
    PP_SPAWN = 0x38BD237Au,
    PP_TRIGGER = 0xD9D0CA29u,
    PP_APPLY_START = 0x40F9CC50u,
    PP_LIGHT_ON = 0x3641A68Du,
    PP_FLAME_ON = 0x2DA11EA9u,
    PP_FLAME_OFF = 0xAEDF0369u,
    PP_FLAME_END = 0xB6398C3Fu,
    PP_CUT_FLAME_ON = 0xDA5542B8u,
    PP_CUT_FLAME_OFF = 0xC5F5F33Fu,
    PP_CUT_LIGHT_ON = 0x36109A01u,
    PP_CUT_LIGHT_OFF = 0x9B8FA5EAu,
    PP_CUT_LEVEL1 = 0x58A9DCE4u
};
// What is made: 0 to 6 are the items of the inventory slots with these numbers, then come the moved things
enum : int
{
    PI_TORCH = 7,
    PI_SCREEN,
    PI_FLAME,
    PI_FLAMEOUT,
    PI_CUTTER,
    PI_CUTFX,
    PI_N
};
static const struct
{
    const char* tmpl;
    const char* what;
} kProps[PI_N] = {{"Archetypes\\Weapons\\NPC_Shotgun_Standard", "the shotgun"},
    {"Archetypes\\Weapons\\NPC_Pistol_Standard", "the revolver"},
    {"Archetypes\\Weapons\\NPC_MeleeWeapon", "the maintenance jack"},
    {"Archetypes\\Weapons\\Cattleprod", "the stun baton"},
    {"Archetypes\\Weapons\\NPC_Flamethrower_Standard", "the flamethrower"},
    {"Archetypes\\Weapons\\Boltgun_Standard", "the bolt gun"},
    {"Archetypes\\Equipment\\NPC_Motion_Tracker", "the motion tracker"},
    {"Weapons\\Shotgun\\Base_TP", "the flashlight's beam"},
    {"Weapons\\Motion_Tracker\\Base", "the tracker's live screen"}, {"Flame_Thrower_VFX\\Flame_Thrower", "the flame"},
    {"Flame_Thrower_VFX\\Flame_Thrower_Finish", "the flame's end"}, {"Weapons\\Cutting_Torch\\Base", "the ion torch"},
    {"Weapons\\FX_Cutting_Tool", "the ion torch's flame"}};
// What this module knows about a slot item's archetype:
// - place, logic: its LOGIC node, as the node's placement in the archetype (0: directly in it) and its own id
// - spawnPin: the node spawns by a pin (the others spawn at their reset)
// - mPlace, models: the placement and the ids of the models, which are hidden while the item isn't in the hand
// - ctxWas, ctxNow: the item's animation context and the one that is put in its place, because the character's
//   animation set lacks the original (WEAPON_CATTLE_PROD becomes WEAPON_MELEE, WEAPON_HEAVY and WEAPON_BOLTGUN become
//   WEAPON_SHOTGUN)
// - right: the item moves to the right hand
// - belt: the models are seen outside the hand too (the revolver stays on the belt, as an NPC's does)
struct SlotDef
{
    uint32_t place, logic;
    bool spawnPin;
    uint32_t mPlace, models[8];
    uint32_t ctxWas, ctxNow;
    bool right, belt;
};
static const SlotDef kSlots[7] = {
    {0x443A00FFu, 0xBF648AFFu, true, 0x7E9B9558u, {0x125ADCEEu, 0x040B5C1Bu, 0x09C2AB2Du}, 0, 0, false},
    {0x0D866678u, 0x6C31580Cu, false, 0xEAAB24E0u, {0x8B3CC2B4u, 0x6F90EA24u}, 0, 0, false, true},
    {0, 0x4D62AF6Du, false, 0xB0FC907Bu, {0x995D189Eu, 0xDBAAE07Au}, 0, 0, false},
    {0x38D21ED2u, 0xF9962BC5u, false, 0x05EC2177u, {0x5901571Eu, 0xEE0FCC04u}, 0x4DC4A437u, 0x4D9F99D2u, false},
    {0, 0x00B2C601u, false, 0x424D2C61u, {0x37284EF6u}, 0xE391A169u, 0x744F6A70u, false},
    {0xC47C2374u, 0x035967C7u, false, 0xA794FCEBu,
        {0x023AD9AEu, 0x0ABD6421u, 0x1B380464u, 0xAAE13B3Au, 0xA0BC7D81u, 0xB98F890Eu, 0x55953724u, 0x77EDFAE3u},
        0x0B552F6Du, 0x744F6A70u, false},
    {0, 0x0BB61EC5u, false, 0x4E3E551Bu, {0x7A3A699Eu}, 0, 0, true}};
// Shotgun\Base_TP, the flashlight's beam: the ids of its Torch node and of its models
static const uint32_t kTorchLight = 0x5D859A3Bu, kTorchModels[3] = {0x125ADCEEu, 0x040B5C1Bu, 0x09C2AB2Du};
// The bolt gun's shot: the ids of the flash, the trail and the smoke in Boltgun_SharedScript, and of the recoil
static const uint32_t kBoltFx[3] = {0xE43D3549u, 0xB7874E83u, 0x315AA929u}, kBoltRecoil = 0xA788CBB1u;
static const float kMovedAt[PI_N - PI_SCREEN][12] =
    { // Where the moved things sit in the weapon bone's frame (+X: along the barrel, +Z: the gun's up)
        {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}, {0, 0, 1, 0.67951f, 1, 0, 0, 0, 0, 1, 0, 0.07248f},
        {0, 0, 1, 0.57929f, 0, 1, 0, 0, -1, 0, 0, 0.06721f}, {0, 1, 0, 0, 1, 0, 0, 0, 0, 0, -1, 0},
        {0, 1, 0, 0, 0, 0, 1, 0.08f, 1, 0, 0, -0.141f}};
static const char* const kPropWhy[9] = {"", "this level has no such archetype", "the engine made no instance of it",
    "its content wasn't built", "no item came of it in 5 s", "her slot already holds something",
    "the give didn't land in 3 s", "a fault", "a part of it isn't there"};

struct PropInst
{
    volatile uint32_t T;
    uint32_t tmpl;
    uintptr_t node;
}; // T: the instance's id, 0 = none. Under the script lock
static PropInst g_pi[PI_N];
enum : uint8_t
{
    PS_NONE,
    PS_MADE,
    PS_GIVEN,
    PS_READY,
    PS_FAILED
};
struct PropState
{
    uint8_t st, tries, ticks, again;
    bool in, shown;
    DWORD ms, t0;
    uintptr_t item;
}; // Engine thread only
static PropState g_ps[PI_N];
static volatile bool g_ppFlip = false, g_ppCalls = false, g_ppGiveOk = false, g_ppIkHook = false, g_ppSaveHook = false,
                     g_ppAimHook = false;
static volatile bool g_ppTorch = false; // The partner's flashlight is on at this moment of their stream (PropsTick)
static unsigned g_ppPlace = 0;
static float g_ppAim[3] = {0, 0, 0}; // Where the partner looks; g_ppPlace: the things in use, as bits (script lock)
static volatile long g_ppMade = 0, g_ppGiven = 0, g_ppLost = 0, g_ppFailed = 0, g_ppMoves = 0, g_ppBusy = 0,
                     g_ppNoBone = 0, g_ppFaults = 0, g_ppSaves = 0, g_ppTrees = 0, g_ppFlames = 0, g_ppCtxOdd = 0;
static inline LPCRITICAL_SECTION ScriptLock()
{
    return reinterpret_cast<LPCRITICAL_SECTION>(g_base + RVA_SCRIPT_LOCK);
}

// ---- the instances (with the script lock held, inside the caller's __try) ----
// Instance k while it is still the one made here: its node, with its holder in *h (the caller releases it). 0: it is
// gone, and forgotten here. A holder is the engine's handle object for a node: its references at +4, the node at +0xC.
// A load restores the game's id counter, so an old id can come to name something else. That is why every use compares
// the node and its template, and why an instance that wasn't made here is never deleted.
static uintptr_t PropRef(int k, uintptr_t* h)
{
    PropInst& p = g_pi[k];
    *h = 0;
    const uintptr_t mgr = *reinterpret_cast<const uintptr_t*>(g_base + RVA_ENTITY_MGR);
    if (!p.T || !mgr) return 0;
    reinterpret_cast<tInstById>(g_base + RVA_INST_BYID)(reinterpret_cast<void*>(mgr), nullptr, h, p.T);
    const uintptr_t n = *h ? *reinterpret_cast<const uintptr_t*>(*h + 0xC) : 0;
    if (n && n == p.node && *reinterpret_cast<const uint32_t*>(n + 0x10) == p.tmpl &&
        !(*reinterpret_cast<const uint8_t*>(n + 0x2D) & 1) && *reinterpret_cast<const uintptr_t*>(n + 0x24))
        return n;
    HolderRelease(h);
    p.T = 0;
    return 0;
}
// Deletes instance k the engine's own way (VA 0x79C7F0): marked here, destroyed in the engine's next pass. An item
// leaves the slot and the hand by itself (VA 0x7D2910).
static void PropDelete(int k)
{
    uintptr_t h = 0;
    if (const uintptr_t n = PropRef(k, &h))
    {
        *reinterpret_cast<uint8_t*>(n + 0x2D) |= 1;
        HolderRelease(&h);
    }
    g_pi[k].T = 0;
}
// A node inside instance k, with its holder in *ref (the caller releases it). It is found by walking the instance (its
// content at node+0x24, then each child through vt+0x0C), because the ids inside a runtime instance aren't the level's.
static uintptr_t PropChildRef(int k, uint32_t place, uint32_t id, uintptr_t* ref)
{
    uintptr_t h = 0;
    *ref = 0;
    const uintptr_t n = PropRef(k, &h);
    if (!n) return 0;
    const uintptr_t co = *reinterpret_cast<const uintptr_t*>(n + 0x24);
    uintptr_t cn = co ? *reinterpret_cast<const uintptr_t*>(co + 0xC) : 0;
    const uint32_t step[2] = {place, id};
    for (int i = place ? 0 : 1; i < 2 && cn; i++)
    {
        HolderRelease(ref); // The node stays: its parent's array holds it
        (*reinterpret_cast<tChildOf**>(cn))[3](reinterpret_cast<void*>(cn), nullptr, ref, &step[i]);
        const uintptr_t nn = *ref ? *reinterpret_cast<const uintptr_t*>(*ref + 0xC) : 0;
        cn = nn && *reinterpret_cast<const uint32_t*>(nn + 0xC) == step[i] ? nn : 0;
    }
    HolderRelease(&h);
    if (!cn) HolderRelease(ref);
    return cn;
}
// ---- these take the lock themselves (engine thread) ----
static int PropMake(int k, const float at[3]) // 0 = made, else the reason (an index of kPropWhy)
{
    const uintptr_t mgr = PinMgr();
    if (!mgr) return 2;
    const float m[12] = {1, 0, 0, at[0], 0, 1, 0, at[1] - 50.0f, 0, 0, 1, at[2]}; // 50 m below, so nobody sees it yet
    uint32_t none = 0, tpl = 0;
    SafeCopy(g_base + RVA_TEMPLATE_NONE, &none, 4);
    tpl = none;
    uintptr_t h = 0, n = 0;
    int rc = 7;
    LPCRITICAL_SECTION cs = ScriptLock();
    // Held from the start, so that a save on another thread never meets an instance g_pi doesn't know yet. The engine's
    // two calls hold it throughout as well.
    EnterCriticalSection(cs);
    __try
    {
        reinterpret_cast<tTemplateFind>(g_base + RVA_TEMPLATE_FIND)(
            reinterpret_cast<void*>(mgr), nullptr, &tpl, kProps[k].tmpl);
        if (!tpl || tpl == none)
            rc = 1;
        else
        {
            reinterpret_cast<tInstNew>(g_base + RVA_INST_NEW)(reinterpret_cast<void*>(mgr), nullptr, &h, &tpl, m);
            n = h ? *reinterpret_cast<const uintptr_t*>(h + 0xC) : 0;
            // The instance's physics bit (node+0x2D & 4) stays clear, so the character pushes nothing with it.
            if (!n)
                rc = 2;
            else
            {
                InterlockedIncrement(reinterpret_cast<volatile long*>(h + 4)); // The start releases one reference
                rc = (reinterpret_cast<tInstStart>(g_base + RVA_INST_START)(reinterpret_cast<void*>(mgr), nullptr, h) &
                         0xFF)
                         ? 0
                         : 3;
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        rc = 7;
        InterlockedIncrement(&g_ppFaults);
    }
    __try
    {
        if (n && rc == 0)
        {
            g_pi[k].tmpl = tpl;
            g_pi[k].node = n;
            g_pi[k].T = *reinterpret_cast<const uint32_t*>(n + 0xC);
            InterlockedIncrement(&g_ppMade);
        }
        else if (n)
            *reinterpret_cast<uint8_t*>(n + 0x2D) |= 1; // Half made: deleted again
        HolderRelease(&h);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        rc = 7;
        InterlockedIncrement(&g_ppFaults);
    }
    LeaveCriticalSection(cs);
    return rc;
}
// Fires a pin of a node inside instance k: PinDeliver (pins.h), but with the holder the walk gives instead of a lookup
// by handle.
static bool PropPart(int k, uint32_t place, uint32_t id, uint32_t pin)
{
    const uintptr_t mgr = PinMgr();
    const tPinDispatch disp = oPinDispatch;
    if (!mgr || !disp) return false;
    uintptr_t ref = 0, ch = 0;
    bool ok = false;
    LPCRITICAL_SECTION cs = ScriptLock();
    EnterCriticalSection(cs);
    __try
    {
        if (PropChildRef(k, place, id, &ref))
        {
            struct LinkNode
            {
                uint32_t pin;
                float delay;
                uintptr_t target;
                uintptr_t next;
            } node = {pin, 0.0f, ref, 0};
            unsigned int srcGuid = 0;
            reinterpret_cast<tBuildCtx>(g_base + RVA_BUILD_CTX)(
                reinterpret_cast<void*>(mgr), nullptr, &ch, &ref, 0x80000000u, 0, nullptr);
            if (ch)
            {
                disp(reinterpret_cast<void*>(mgr), nullptr, reinterpret_cast<void*>(ref), &srcGuid, &node,
                    reinterpret_cast<void*>(ch), 0.0, nullptr);
                ok = true;
            } // The event releases ch
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_ppFaults);
    }
    __try
    {
        HolderRelease(&ref);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_ppFaults);
    }
    LeaveCriticalSection(cs);
    return ok;
}
// Fires a pin of instance k itself, as the game fires "spawn_explosive" on a thrown item (VA 0x7ADE20)
static void PropPin(int k, uint32_t pin)
{
    uintptr_t h = 0;
    LPCRITICAL_SECTION cs = ScriptLock();
    EnterCriticalSection(cs);
    __try
    {
        if (const uintptr_t n = PropRef(k, &h))
        {
            (*reinterpret_cast<tInstPin**>(n))[0x10C / 4](reinterpret_cast<void*>(n), nullptr, &h, &pin, 0);
            HolderRelease(&h);
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_ppFaults);
    }
    LeaveCriticalSection(cs);
}
static uintptr_t PropItem(int k) // The item object of slot item k, 0 while its LOGIC node has none
{
    uintptr_t it = 0, ref = 0;
    LPCRITICAL_SECTION cs = ScriptLock();
    EnterCriticalSection(cs);
    __try
    {
        if (const uintptr_t n = PropChildRef(k, kSlots[k].place, kSlots[k].logic, &ref))
        {
            it = reinterpret_cast<tItemOf>(g_base + RVA_ITEM_OF)(&ref);
            // The item's handle {the id of the LOGIC node, the id of its instance}, which is what the give takes
            const uint32_t* ih = reinterpret_cast<const uint32_t*>(it + 0x14);
            if (it && (ih[0] != *reinterpret_cast<const uint32_t*>(n + 0xC) || !ih[1] ||
                          *reinterpret_cast<const uint32_t*>(it + 0x48) != (uint32_t)k))
                it = 0; // Not spawned yet
        }
        HolderRelease(&ref);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        it = 0;
        InterlockedIncrement(&g_ppFaults);
    }
    LeaveCriticalSection(cs);
    return it;
}

// ---- placing the moved things ----
// A bone as the engine's 3x4 matrix: its axes in the columns, its position in the last one
static bool PropBone(uintptr_t chr, int bone, float* m)
{
    __declspec(align(16)) float o[16];
    if (bone < 0 || !reinterpret_cast<tBoneWorld>(g_base + RVA_BONE_WORLD)(
                        reinterpret_cast<void*>(chr + OFF_CHR_ANIM), nullptr, bone, 7, o))
        return false;
    for (int c = 0; c < 3; c++)
    {
        const float l = sqrtf(o[c * 4] * o[c * 4] + o[c * 4 + 1] * o[c * 4 + 1] + o[c * 4 + 2] * o[c * 4 + 2]);
        if (!(l > 1e-6f)) return false;
        for (int r = 0; r < 3; r++) m[r * 4 + c] = o[c * 4 + r] / l;
    }
    for (int r = 0; r < 3; r++) m[r * 4 + 3] = o[12 + r];
    return BodyFinite(m, 12, 1e5f);
}
static void PropMul(const float* a, const float* b, float* out) // out = a x b
{
    for (int r = 0; r < 3; r++)
    {
        for (int c = 0; c < 4; c++)
            out[r * 4 + c] = a[r * 4] * b[c] + a[r * 4 + 1] * b[4 + c] + a[r * 4 + 2] * b[8 + c];
        out[r * 4 + 3] += a[r * 4 + 3];
    }
}
// The flashlight's beam: from beside the head (14 cm ahead, 2 cm up) to where the partner looks. The light sits at
// (-0.126, 0.046, 0.048) in its composite and shines against the composite's X axis (its rotation is (0, -90, -90)).
static void TorchMatrix(const float* head, const float* aim, float* m)
{
    float p[3] = {head[3], head[7], head[11]}, f[3], r[3], u[3];
    for (int pass = 0; pass < 2; pass++)
    {
        float l = 0.0f;
        for (int k = 0; k < 3; k++)
        {
            f[k] = aim[k] - p[k];
            l += f[k] * f[k];
        }
        l = sqrtf(l);
        if (!(l > 0.5f))
        {
            f[0] = 0.0f;
            f[1] = 0.0f;
            f[2] = 1.0f;
            l = 1.0f;
        }
        for (int k = 0; k < 3; k++) f[k] /= l;
        const float h = sqrtf(f[0] * f[0] + f[2] * f[2]);
        r[0] = h > 1e-3f ? f[2] / h : 1.0f;
        r[1] = 0.0f;
        r[2] = h > 1e-3f ? -f[0] / h : 0.0f;
        u[0] = f[1] * r[2] - f[2] * r[1];
        u[1] = f[2] * r[0] - f[0] * r[2];
        u[2] = f[0] * r[1] - f[1] * r[0];
        if (!pass)
            for (int k = 0; k < 3; k++) p[k] += 0.14f * f[k] + 0.02f * u[k];
    }
    const float s = g_ppFlip ? 1.0f : -1.0f;
    for (int k = 0; k < 3; k++)
    {
        const float x = s * f[k], y = s * r[k], z = u[k];
        m[k * 4] = x;
        m[k * 4 + 1] = y;
        m[k * 4 + 2] = z;
        m[k * 4 + 3] = p[k] + 0.126f * x - 0.046f * y - 0.048f * z;
    }
}
static void PropMove(int k, const float* m) // With the script lock held
{
    uintptr_t h = 0;
    if (!PropRef(k, &h)) return;
    reinterpret_cast<tInstMove>(g_base + RVA_INST_MOVE)(&h, m);
    HolderRelease(&h);
    InterlockedIncrement(&g_ppMoves);
}
// Runs in every frame, on the main thread after the character's IK (without that hook in EngineTick, a frame late):
// tries the lock, never waits for it
static void PropsPlace(uintptr_t chr)
{
    if (!g_ppPlace) return;
    LPCRITICAL_SECTION cs = ScriptLock();
    if (!TryEnterCriticalSection(cs))
    {
        InterlockedIncrement(&g_ppBusy);
        return;
    }
    __try
    {
        static uintptr_t s_chr = 0;
        static int s_head = -1, s_weap = -1;
        if (chr != s_chr)
        {
            s_chr = chr;
            void* an = reinterpret_cast<void*>(chr + OFF_CHR_ANIM);
            const tBoneFind find = reinterpret_cast<tBoneFind>(g_base + RVA_BONE_FIND);
            s_head = find(an, nullptr, "head", 7);
            s_weap = find(an, nullptr, "rightweaponbone", 7);
        }
        const unsigned use = g_ppPlace;
        float b[12], m[12];
        if (use & (1u << PI_TORCH))
        {
            if (PropBone(chr, s_head, b))
            {
                TorchMatrix(b, g_ppAim, m);
                PropMove(PI_TORCH, m);
            }
            else
                InterlockedIncrement(&g_ppNoBone);
        }
        if (use & ~(1u << PI_TORCH))
        {
            if (PropBone(chr, s_weap, b))
            {
                for (int k = PI_SCREEN; k < PI_N; k++)
                    if (use & (1u << k))
                    {
                        PropMul(b, kMovedAt[k - PI_SCREEN], m);
                        PropMove(k, m);
                    }
            }
            else
                InterlockedIncrement(&g_ppNoBone);
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_ppFaults);
    }
    LeaveCriticalSection(cs);
}
typedef uintptr_t(__fastcall* tInvAfterIk)(void* inv, void* edx);
static tInvAfterIk oInvAfterIk = nullptr;
// Main thread, for every character in every frame: only one comparison unless the character is the partner's
static uintptr_t __fastcall hInvAfterIk(void* inv, void* edx)
{
    const uintptr_t her = g_partnerChr;
    bool mine = false;
    if (her && g_propLevel > 0)
    {
        __try
        {
            mine = *reinterpret_cast<const uintptr_t*>(reinterpret_cast<uintptr_t>(inv) + 0x1528) == her;
            if (mine) *reinterpret_cast<uint8_t*>(her + OFF_CHR_TORCH) = g_ppTorch ? 1 : 0;
        } // OFF_CHR_TORCH: the host's NPCs see the partner sooner with the flashlight on, as they do the local player
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            mine = false;
        }
    }
    const uintptr_t r = oInvAfterIk(inv, edx);
    if (mine) PropsPlace(her);
    return r;
}
// ---- a save ----
// A save writes every live runtime instance. The ones made here don't belong to the level, so they are marked as
// deleted (node+0x2D bit 0) while the entity manager saves (VA 0x930A50).
typedef uintptr_t(__fastcall* tEntSave)(void* mgr, void* edx, uintptr_t save);
static tEntSave oEntSave = nullptr;
// Set by doors.h, to keep out of the save what that module changes in the level (called before the save and after it)
static void (*volatile g_saveDoors)(bool before) = nullptr;
static uintptr_t __fastcall hEntSave(void* mgr, void* edx, uintptr_t save)
{
    uintptr_t set[PI_N];
    int n = 0;
    LPCRITICAL_SECTION cs = ScriptLock();
    EnterCriticalSection(cs); // The original holds it for its whole run too
    __try
    {
        for (int k = 0; k < PI_N; k++)
        {
            uintptr_t h = 0;
            if (const uintptr_t nd = PropRef(k, &h))
            {
                *reinterpret_cast<uint8_t*>(nd + 0x2D) |= 1;
                set[n++] = nd;
                HolderRelease(&h);
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_ppFaults);
    }
    void (*const doors)(bool) = g_saveDoors;
    if (doors)
    {
        __try
        {
            doors(true);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            InterlockedIncrement(&g_ppFaults);
        }
    }
    const uintptr_t r = oEntSave(mgr, edx, save);
    if (doors)
    {
        __try
        {
            doors(false);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            InterlockedIncrement(&g_ppFaults);
        }
    }
    __try
    {
        for (int k = 0; k < n; k++) *reinterpret_cast<uint8_t*>(set[k] + 0x2D) &= (uint8_t)~1;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_ppFaults);
    }
    LeaveCriticalSection(cs);
    if (n) InterlockedIncrement(&g_ppSaves);
    return r;
}
// ---- aiming while crouched ----
// The crouched aim tree plays the player's offsets as they are on this character's arms: that gives its bind pose, and
// the aim never gets ready. So the character always gets the standing tree (inventory+0x3C is 0 during the call), with
// the movement's mask at full (act+0x1D0), which keeps its legs in the crouch.
typedef uintptr_t(__fastcall* tAimTree)(void* act, void* edx);
static tAimTree oAimTree = nullptr;
static uintptr_t __fastcall hAimTree(void* act, void* edx)
{
    int* st = nullptr;
    int was = 0;
    const uintptr_t her = g_partnerChr;
    if (her && g_propLevel >= 2)
    {
        __try
        {
            if (*reinterpret_cast<const uintptr_t*>(reinterpret_cast<uintptr_t>(act) + 4) == her)
            {
                const uintptr_t inv = *reinterpret_cast<const uintptr_t*>(her + OFF_CHR_INV);
                int* p = reinterpret_cast<int*>(inv + 0x3C);
                if (inv >= 0x10000 && (*p == 1 || *p == 5))
                {
                    was = *p;
                    *p = 0;
                    st = p;
                    InterlockedIncrement(&g_ppTrees);
                }
                if (*reinterpret_cast<const uint8_t*>(her + OFF_CHR_CROUCHED))
                    *reinterpret_cast<float*>(reinterpret_cast<uintptr_t>(act) + 0x1D0) = 1.0f;
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            st = nullptr;
        }
    }
    const uintptr_t r = oAimTree(act, edx);
    if (st)
    {
        __try
        {
            *st = was;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }
    return r;
}

// ---- the sender ----
// This player's hands for the body sample (called by PartnerSampleTick in partner.h, inside its __try), and the events
// of this player's own weapon.
static volatile bool g_myFiring = false;
static volatile int g_mySlot = -1;
static volatile DWORD g_myShotMs = 0;
static volatile long g_myWevCap = 0, g_myWevSent = 0, g_myWevFull = 0;
static void PartnerSampleHands(uintptr_t pl, PBodyMsg* m) // Engine thread
{
    m->hand = 0x0F;
    uintptr_t w = 0;
    int slot = -1;
    const uintptr_t inv = *reinterpret_cast<const uintptr_t*>(pl + OFF_CHR_INV);
    if (inv >= 0x10000)
    {
        const uint8_t ih = *reinterpret_cast<const uint8_t*>(inv + 0x1510);
        const uint32_t cur = *reinterpret_cast<const uint32_t*>(inv + 0x150C);
        m->hand = (uint8_t)((cur < 11 ? cur : 10) | (ih ? 0x80 : 0));
        if (*reinterpret_cast<const uint8_t*>(inv + 0x1574)) m->hfl |= HF_TORCH;
        if (ih && cur < 7)
        {
            slot = (int)cur;
            if (cur < 6 && g_wevOk)
                w = reinterpret_cast<uintptr_t(__fastcall*)(void*, void*)>(g_base + RVA_CUR_WEAPON)(
                    reinterpret_cast<void*>(inv), nullptr);
        }
    }
    const uintptr_t wh = w >= 0x10000 ? w + 0x14 : 0;
    if (g_myWeapH != wh || slot != g_mySlot)
    {
        g_myWeapH = 0;
        g_mySlot = slot;
        g_myFiring = false;
        g_myShotMs = 0;
        MemoryBarrier();
        g_myWeapH = wh;
    }
    // The flamethrower burns from its start event to a stop event, and for 250 ms after each of its shots
    if (slot == 4 && (g_myFiring || (g_myShotMs && MsAge(g_myShotMs, GetTickCount()) < 250))) m->hfl |= HF_FIRE;
    const uintptr_t a3 = *reinterpret_cast<const uintptr_t*>(pl + OFF_CHR_SECONDARY + 3 * 8);
    if (a3 >= 0x10000) m->w3 = (uint8_t)*reinterpret_cast<const uint16_t*>(a3 + 0x1E);
    // Where this player looks: the rotation of the follow camera, a quaternion at +0x2C
    const uintptr_t main = *reinterpret_cast<const uintptr_t*>(g_base + RVA_MAIN),
                    cm = main ? *reinterpret_cast<const uintptr_t*>(main + 0x58) : 0;
    const uintptr_t cam = cm ? *reinterpret_cast<const uintptr_t*>(cm + 0x1DC) : 0;
    float q[4], vy = m->yaw, vp = 0.0f;
    if (cam && SafeCopy(cam + 0x2C, q, 16) && BodyFinite(q, 4, 1.01f) &&
        q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3] > 0.9f)
    {
        const float fx = 2.0f * (q[0] * q[2] + q[3] * q[1]), fy = 2.0f * (q[1] * q[2] - q[3] * q[0]),
                    fz = 1.0f - 2.0f * (q[0] * q[0] + q[1] * q[1]);
        vy = atan2f(fx, fz);
        vp = asinf(fy < -1.0f ? -1.0f : fy > 1.0f ? 1.0f : fy);
    }
    if (vp > 1.45f) vp = 1.45f;
    if (vp < -1.45f) vp = -1.45f;
    m->vyaw = (int16_t)(remainderf(vy, 6.2831853f) * (32767.0f / 3.1415927f));
    m->vpitch = (int16_t)(vp * (32767.0f / 3.1415927f));
}
// Main loop (PartnerFile): puts the partner's hands into a received sample. The aim point is 15 m ahead of the eyes.
static void HerHandsFile(const PBodyMsg& m, BodySnap* s)
{
    const float vy = m.vyaw * (3.1415927f / 32767.0f), vp = m.vpitch * (3.1415927f / 32767.0f), c = cosf(vp);
    s->hand = m.hand;
    s->w3 = m.w3;
    s->hfl = (uint8_t)((m.hfl & (HF_TORCH | HF_FIRE)) | HF_AIMPT);
    s->flags |= BF_HANDS;
    s->aim[0] = m.pos[0] + 15.0f * sinf(vy) * c;
    s->aim[1] = m.pos[1] + ((m.flags & BF_CROUCH) ? 1.0f : 1.5f) + 15.0f * sinf(vp);
    s->aim[2] = m.pos[2] + 15.0f * cosf(vy) * c;
}
static inline bool MyWevSent(int slot, unsigned t)
{
    bool d = false;
    return slot == 0 || slot == 1 ? WevReplayable(t, &d) : (slot == 3 || slot == 5) && t == 0x14;
} // Whether event t of the weapon in this slot is sent: of the baton (3) and the bolt gun (5) only the shot (0x14)
static WevMsg g_myWev[32];
static volatile long g_myWevHead = 0, g_myWevTail = 0, g_myWevLock = 0;
// Any thread (called by hSendMsg in weapons.h): an event of this player's own weapon
static void MyWevCapture(uint32_t id, uint32_t size, const void* data)
{
    const unsigned t = id & 0xFF;
    const int slot = g_mySlot;
    bool withData = false;
    if (slot == 4)
    {
        if (t == 0x29)
            g_myFiring = true;
        else if (t == 0x2A || t == 0x13 || t == 0x19)
            g_myFiring = false;
        else if (t == 0x14)
            g_myShotMs = GetTickCount() | 1;
        return;
    }
    if (!MyWevSent(slot, t)) return;
    WevReplayable(t, &withData);
    WevMsg m;
    memset(&m, 0, sizeof(m));
    m.id64 = kPartnerHandle;
    m.ms = NowMs();
    m.type = (uint8_t)t;
    m.pad[0] = (uint8_t)slot;
    __try
    {
        if (slot >= 2)
        {
        } // The baton, the bolt gun: that it fired is all the other machine needs
        else if (t == 0x14)
        {
            if (!data || size < 0x60 || *static_cast<const uint32_t*>(data) != WEV_HITD) return;
            memcpy(m.data, data, 0x60);
            m.size = 0x60;
        }
        else if (withData)
        {
            if (!data || !size || size > 8) return;
            memcpy(m.data, data, size);
            m.size = (uint8_t)size;
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_ppFaults);
        return;
    }
    while (InterlockedExchange(&g_myWevLock, 1)) YieldProcessor();
    const long h = g_myWevHead;
    const bool room = h - g_myWevTail < 32;
    if (room)
    {
        g_myWev[h & 31] = m;
        MemoryBarrier();
        g_myWevHead = h + 1;
    }
    InterlockedExchange(&g_myWevLock, 0);
    InterlockedIncrement(room ? &g_myWevCap : &g_myWevFull);
}

// ---- the partner's weapon events ----
// Played on the character's weapon at their moment of the partner's stream (main loop -> engine thread).
static WevItem g_herIn[32];
static volatile long g_herInHead = 0;
static long g_herInTail = 0;
static WevItem g_herPend[24];
static int g_herPendN = 0;
static volatile long g_herRecv = 0, g_herPlayed = 0, g_herNoWeapon = 0, g_herStale = 0, g_herBad = 0, g_herFull = 0;
struct WevEcho
{
    DWORD due;
    WevMsg m;
};
static WevEcho g_herEcho[64];
static unsigned g_herEchoHead = 0, g_herEchoTail = 0; // Main loop only
static void HerWevFile(const WevMsg& m) // Main loop: checks an event of the partner's weapon and queues it
{
    InterlockedIncrement(&g_herRecv);
    bool withData = false;
    float hit[6], h3[3];
    memcpy(hit, m.data + 4, sizeof(hit));
    memcpy(h3, m.data + 0x54, sizeof(h3));
    const bool known = WevReplayable(m.type, &withData);
    if (!known || !MyWevSent(m.pad[0], m.type) ||
        !(m.pad[0] >= 2      ? m.size == 0
            : m.type == 0x14 ? m.size == 0x60 && BodyFinite(hit, 3, 1e5f) && BodyFinite(hit + 3, 3, 100.0f) &&
                                   BodyFinite(h3, 3, 1e5f)
            : withData       ? m.size >= 1 && m.size <= 8
                             : m.size == 0))
    {
        InterlockedIncrement(&g_herBad);
        return;
    }
    if (g_propLevel < 2) return; // This machine doesn't draw the partner's guns
    const long h = g_herInHead;
    if (h - g_herInTail >= 32)
    {
        InterlockedIncrement(&g_herFull);
        return;
    }
    WevItem& e = g_herIn[h & 31];
    e.m = m;
    e.lv = g_levelVer;
    e.firstMs = 0;
    MemoryBarrier();
    g_herInHead = h + 1;
}
static void HerWevOnPacket(const unsigned char* p, int n) // Main loop (WevOnPacket): an event of the partner's weapon
{
    if (g_echoOn || n < (int)sizeof(WevMsg)) return;
    WevMsg m;
    memcpy(&m, p, sizeof(m));
    HerWevFile(m);
}
// Engine thread, like the playback. *due: the moment ms of the partner's clock. *now: the moment that is shown now.
// False: nothing has been played back yet.
static bool HerMoment(uint32_t ms, double* due, double* now)
{
    if (g_pMomAt <= 0.0) return false;
    *due = g_pMomSender + (int32_t)(ms - g_pMomMs) / 1000.0;
    *now = g_pMomPlay + (NowSec() - g_pMomAt);
    return true;
}
// The recoil of the character's body, over the aim or the held layer (the second object of the hands' slot)
static void HerRecoil(uintptr_t chr)
{
    const uintptr_t a1 = *reinterpret_cast<const uintptr_t*>(chr + OFF_CHR_SECONDARY + 3 * 8 + 4);
    if (a1 >= 0x10000 &&
        (*reinterpret_cast<const uint16_t*>(a1 + 0x1E) == 4 || (*reinterpret_cast<const uint8_t*>(a1 + 8) & 2)))
    {
        t_rcSelf = 1;
        reinterpret_cast<tThisV>(g_base + RVA_SEC_RECOIL)(reinterpret_cast<void*>(a1), nullptr);
        t_rcSelf = 0;
        InterlockedIncrement(&g_wevRecoils);
    }
}
static void HerWevTick(uintptr_t chr, uintptr_t inv, int inHand, DWORD now) // Engine thread
{
    while (g_herInTail != g_herInHead && g_herPendN < 24)
    {
        g_herPend[g_herPendN++] = g_herIn[g_herInTail & 31];
        MemoryBarrier();
        g_herInTail++;
    }
    for (int k = 0; k < g_herPendN;)
    {
        WevItem& e = g_herPend[k];
        const int slot = e.m.pad[0];
        bool done = true;
        double due = 0.0, tn = 0.0;
        const bool tm = HerMoment(e.m.ms, &due, &tn);
        if (e.lv != g_levelVer || !g_wevOk || (tm && !e.firstMs && tn - due > 1.0))
            InterlockedIncrement(&g_herStale); // More than a second late: from before a stall or a load
        else if (tm && tn < due && due - tn < 2.0)
            done = false; // Its moment hasn't come yet
        else if (inHand != slot || !((g_propReady >> slot) & 1))
        { // Her weapon isn't up yet (the first one of the level is being made, or the draw plays): up to 1.5 s
            if (!e.firstMs) e.firstMs = now | 1;
            if (MsAge(e.firstMs, now) < 1500)
                done = false;
            else
                InterlockedIncrement(&g_herNoWeapon);
        }
        else if (slot <= 1)
        {
            const uintptr_t w = reinterpret_cast<uintptr_t(__fastcall*)(void*, void*)>(g_base + RVA_CUR_WEAPON)(
                reinterpret_cast<void*>(inv), nullptr);
            if (w >= 0x10000)
            {
                WevPlay(chr, w, e.m);
                InterlockedIncrement(&g_herPlayed);
            }
        }
        else
        {
            // The baton and the bolt gun get no message to their scripts, which are the player's own (achievements).
            // Only the shot's effects and the body's recoil are played.
            if (slot == 5)
            {
                for (const uint32_t fx : kBoltFx) PropPart(5, kSlots[5].place, fx, PP_TRIGGER);
                PropPart(5, 0, kBoltRecoil, PP_APPLY_START);
            }
            HerRecoil(chr);
            InterlockedIncrement(&g_herPlayed);
        }
        if (done)
        {
            memmove(&g_herPend[k], &g_herPend[k + 1], (size_t)(g_herPendN - k - 1) * sizeof(WevItem));
            g_herPendN--;
        }
        else
            k++;
    }
}

// ---- the sounds of taking and drawing an item ----
// The scripts of the given items (the bolt gun, the baton and others) play the player's own 2D sounds for it. This
// player mustn't hear them for the partner's character.
static volatile DWORD g_herSndMs = 0;
static volatile int g_herSndSlot = -1; // The slot whose item the character takes or draws now (set by PropsTick)
static bool HerDrawMute(unsigned ev) // Any thread (called by the Wwise post in vox.h): true = not played
{
    static const struct
    {
        unsigned ev;
        int slot;
    } k[] = {{0x78209EFCu, 5}, {0x55AEB421u, 5}, {0xE62F3259u, 5}, {0x06F765D1u, 3}, {0x2944620Eu, 3}, {0xFE4F9181u, 1},
        {0xBC03B6BAu, 0}, {0xF65CA3EEu, 4}};
    const DWORD t = g_herSndMs;
    if (!t || MsAge(t, GetTickCount()) > 500) return false;
    for (const auto& e : k)
        if (e.ev == ev) return e.slot == g_herSndSlot && g_mySlot != e.slot;
    return false;
}

// ---- the partner's hands in a form hands.h can use (for RcPartner) ----
// On the thread of the character's apply. clip: it plays one of the partner's scripted animations (a swing, a ladder)
static void HerHandsSnap(BodySnap* s, bool clip)
{
    const unsigned slot = s->hand & 0x0F;
    if (!(s->hand & 0x80))
    {
        s->w3 = 1;
        return;
    }
    // 0x33: the slots of the shotgun, the revolver, the flamethrower and the bolt gun, which need only level 2
    const bool can = g_propLevel >= 2 && slot < 7 && (((0x33 >> slot) & 1) || g_propLevel >= 3);
    if (can) InterlockedOr(&g_propWant, 1L << slot); // The item is made at its first use
    if (!can || !((g_propReady >> slot) & 1))
    {
        s->hand &= 0x7F;
        s->w3 = 1;
        s->hfl &= (uint8_t)~HF_FIRE;
        return;
    }
    if (clip)
        s->w3 = 1; // The item stays in the hand; the clip has the arms
    else if (slot == 2 || slot == 3 || !HandsAimFamily(s->w3))
        s->w3 = 0x1F; // The jack and the baton are carried, never aimed
}
static bool HerAimUp(uintptr_t chr) // For PartnerBodyTick: the character's gun is up
{
    uintptr_t inv = 0, a3 = 0;
    uint8_t ih = 0;
    uint16_t ty = 0;
    return g_propLevel >= 2 && g_ctxOk && SafeRead(chr + OFF_CHR_INV, &inv) && inv >= 0x10000 &&
           SafeCopy(inv + 0x1510, &ih, 1) && ih && SafeRead(chr + OFF_CHR_SECONDARY + 3 * 8, &a3) && a3 >= 0x10000 &&
           SafeCopy(a3 + 0x1E, &ty, 2) && (ty == 0xB || ty == 4 || ty == 6);
}

// ---- the tick (engine thread, in EngineTick after the throws) ----
static void PropFail(int k, int why, DWORD now) // The character goes without item k until the next level
{
    LPCRITICAL_SECTION cs = ScriptLock();
    EnterCriticalSection(cs);
    __try
    {
        PropDelete(k);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_ppFaults);
    }
    LeaveCriticalSection(cs);
    g_ps[k].st = PS_FAILED;
    g_ps[k].item = 0;
    if (k < 7) InterlockedAnd(&g_propReady, ~(1L << k));
    InterlockedIncrement(&g_ppFailed);
    CevPut(CE_PROP, COPY_PARTNER, (uint8_t)k, (uint8_t)why, (float)(now - g_ps[k].t0), 0.0f);
}
// A load or the level's own clean-up took item k. Made again, but not a fourth time in a row if each went within 20 s
static void PropLost(int k, DWORD now)
{
    PropState& s = g_ps[k];
    const uint8_t n = now - s.t0 < 20000 ? (uint8_t)(s.tries + 1) : 1;
    {
        LPCRITICAL_SECTION cs = ScriptLock();
        EnterCriticalSection(cs);
        __try
        {
            PropDelete(k);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            InterlockedIncrement(&g_ppFaults);
        }
        LeaveCriticalSection(cs);
    } // Deletes what is left of it: never a second one beside it
    if (k < 7) InterlockedAnd(&g_propReady, ~(1L << k));
    InterlockedIncrement(&g_ppLost);
    CevPut(CE_PROP, COPY_PARTNER, (uint8_t)k, 0xFF, (float)(now - s.t0), (float)n);
    memset(&s, 0, sizeof(s));
    s.tries = n;
    if (n > 3) s.st = PS_FAILED;
}
// The partner's body goes, or the level went (del false: the instances went with the level)
static void PropsDrop(bool del)
{
    LPCRITICAL_SECTION cs = ScriptLock();
    EnterCriticalSection(cs);
    __try
    {
        g_ppPlace = 0;
        for (int k = 0; k < PI_N; k++)
        {
            if (del) PropDelete(k);
            g_pi[k].T = 0;
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_ppFaults);
    }
    LeaveCriticalSection(cs);
    memset(g_ps, 0, sizeof(g_ps));
    InterlockedExchange(&g_propWant, 0);
    InterlockedExchange(&g_propReady, 0);
    g_ppTorch = false;
    g_herPendN = 0;
    g_herInTail = g_herInHead;
}
static void PropModels(int k, bool on)
{
    for (const uint32_t id : kSlots[k].models)
        if (id) PropPart(k, kSlots[k].mPlace, id, on ? PP_SHOW : PP_HIDE);
}
// A moved thing: made when it is first wanted (*job: only one thing is made in a frame). True = it can be placed
static bool PropMoved(int k, bool want, const float at[3], DWORD now, bool* job)
{
    PropState& s = g_ps[k];
    if (s.st == PS_READY)
    {
        if (g_pi[k].T)
        {
            if (s.ticks < 4)
            {
                s.ticks++;
                return false;
            }
            return true;
        }
        PropLost(k, now);
    } // ticks: it isn't placed in its first 4 frames, until its first pins have run
    if (!want || s.st == PS_FAILED || *job) return false;
    *job = true;
    s.t0 = now;
    if (const int why = PropMake(k, at))
    {
        PropFail(k, why, now);
        return false;
    }
    s.st = PS_READY;
    s.ticks = 0;
    if (k == PI_TORCH)
    {
        for (const uint32_t id : kTorchModels) PropPart(k, 0, id, PP_HIDE);
        if (!PropPart(k, 0, kTorchLight, PP_SHOW))
        {
            PropFail(k, 8, now);
            return false;
        }
        PropPart(k, 0, kTorchLight, PP_LIGHT_ON);
    }
    else if (k == PI_CUTTER)
        PropPin(k, PP_CUT_LEVEL1);
    CevPut(CE_PROP, COPY_PARTNER, (uint8_t)k, 0, (float)(GetTickCount() - now), 0.0f);
    return false;
}
// Set by overlap.h: this player's camera is inside the partner's body, so neither it nor what it holds is drawn
static volatile bool g_herHidden = false;
// A slot's item: made when it is first wanted, given to the character, and then shown while it is in the hand
static void PropSlot(int k, uintptr_t chr, uintptr_t inv, int inHand, const float at[3], DWORD now, bool* job)
{
    PropState& s = g_ps[k];
    const SlotDef& d = kSlots[k];
    const uintptr_t held = *reinterpret_cast<const uintptr_t*>(inv + k * 4);
    if (s.st == PS_NONE)
    {
        if (!((g_propWant >> k) & 1) || *job) return;
        *job = true;
        s.t0 = now;
        s.ms = now | 1;
        if (held)
        {
            PropFail(k, 5, now);
            return;
        } // held: never a second one. The give would merge its ammunition through a part that only the player has
        if (const int why = PropMake(k, at))
        {
            PropFail(k, why, now);
            return;
        }
        if (d.spawnPin && !PropPart(k, d.place, d.logic, PP_SPAWN))
        {
            PropFail(k, 8, now);
            return;
        }
        s.st = PS_MADE;
    }
    else if (s.st == PS_MADE)
    {
        const uintptr_t it = PropItem(k);
        if (!it)
        {
            if (!g_pi[k].T)
                PropLost(k, now);
            else if (MsAge(s.ms, now) > 5000)
                PropFail(k, 4, now);
            return;
        } // T 0: a load took it in the meantime
        if (held)
        {
            PropFail(k, 5, now);
            return;
        }
        uintptr_t im = 0;
        if (!SafeRead(g_base + RVA_ITEM_MANAGER, &im) || im < 0x10000)
        {
            PropFail(k, 6, now);
            return;
        }
        if (d.ctxNow)
        {
            uint32_t* c = reinterpret_cast<uint32_t*>(it + 0x38);
            if (*c == d.ctxWas)
                *c = d.ctxNow;
            else if (*c != d.ctxNow)
                InterlockedIncrement(&g_ppCtxOdd);
        } // it+0x38: the context is pushed at each draw and popped at each put-away
        if (d.right) *reinterpret_cast<uint8_t*>(it + 0x58) = 0;
        uint32_t h[2];
        memcpy(h, reinterpret_cast<const void*>(it + 0x14), 8);
        g_herSndSlot = k;
        g_herSndMs = now | 1;
        reinterpret_cast<tItemGive>(g_base + RVA_ITEM_GIVE)(reinterpret_cast<void*>(im), nullptr, chr, h, 1);
        s.item = it;
        s.st = PS_GIVEN;
        s.ms = now | 1;
    }
    else if (s.st == PS_GIVEN)
    {
        if (held == s.item)
        {
            s.st = PS_READY;
            s.shown = true;
            s.in = false;
            s.again = 6;
            InterlockedIncrement(&g_ppGiven);
            InterlockedOr(&g_propReady, 1L << k);
            CevPut(CE_PROP, COPY_PARTNER, (uint8_t)k, 0, (float)(now - s.t0), 0.0f);
        }
        else if (MsAge(s.ms, now) > 3000)
        {
            PropItem(k);
            if (g_pi[k].T)
                PropFail(k, 6, now);
            else
                PropLost(k, now);
        } // PropItem clears T if the instance is gone
    }
    else if (s.st == PS_READY)
    {
        if (held != s.item)
        {
            PropLost(k, now);
            return;
        }
        // The archetypes show their models at every draw but hide them only for the player ("unequipped" is sent to
        // nobody else, VA 0x7CE7B0), so it is done here.
        const bool in = inHand == k;
        if (in != s.in)
        {
            s.in = in;
            s.again = 10;
        }
        // The given tracker (slot 6) isn't shown while the live screen stands in for it
        const bool show = (in || d.belt) && !g_herHidden && !(k == 6 && (g_ppPlace & (1u << PI_SCREEN)));
        if (d.mPlace && (show != s.shown || s.again == 7 || s.again == 1))
        {
            PropModels(k, show);
            s.shown = show;
        } // again: shown or hidden once more, after the archetype's own script
        if (s.again) s.again--;
    }
}
static void PropsTickIn()
{
    static uintptr_t s_chr = 0;
    static long s_gen = -1, s_lv = -1;
    static DWORD s_since = 0;
    static bool s_fire = false, s_cut = false;
    static DWORD s_fireOff = 0, s_cutMs = 0;
    const Copy& cp = g_copy[COPY_PARTNER];
    const DWORD now = GetTickCount();
    const long lv = g_levelVer;
    const uintptr_t chr =
        cp.chr && g_rc[COPY_PARTNER].state == 1 && g_rc[COPY_PARTNER].chr == cp.chr && !ChrDead(cp.chr) ? cp.chr : 0;
    const long gen = cp.gen;
    if (chr != s_chr || gen != s_gen || lv != s_lv)
    {
        if (s_chr || lv != s_lv) PropsDrop(lv == s_lv);
        s_chr = chr;
        s_gen = gen;
        s_lv = lv;
        s_since = now;
        s_fire = s_cut = false;
        s_fireOff = s_cutMs = 0;
    }
    if (!chr || now - s_since < 1000 || WorldStands()) return;
    static BodyNow bn;
    const bool body = BodyNowRead(COPY_PARTNER, &bn) && bn.gen == gen && (bn.s.flags & BF_HANDS);
    const uintptr_t inv = *reinterpret_cast<const uintptr_t*>(chr + OFF_CHR_INV);
    if (inv < 0x10000) return;
    const float* at = reinterpret_cast<const float*>(chr + OFF_CHR_POS);
    const int level = g_propLevel;
    bool job = false;
    const uint32_t cur = *reinterpret_cast<const uint32_t*>(inv + 0x150C);
    const int inHand = *reinterpret_cast<const uint8_t*>(inv + 0x1510) && cur < 7 ? (int)cur : -1;
    unsigned use = 0;
    // 1. The flashlight
    g_ppTorch = body && (bn.s.hfl & HF_TORCH);
    if (PropMoved(PI_TORCH, g_ppTorch, at, now, &job) && g_ppTorch) use |= 1u << PI_TORCH;
    // 2. The slot items: what the partner has had in hand since the character came (g_propWant)
    if (level >= 2 && g_ppGiveOk)
    {
        const uintptr_t a3 = *reinterpret_cast<const uintptr_t*>(chr + OFF_CHR_SECONDARY + 3 * 8);
        if (cur < 7 && a3 >= 0x10000 && *reinterpret_cast<const uint16_t*>(a3 + 0x1E) == 7)
        {
            g_herSndSlot = (int)cur;
            g_herSndMs = now | 1;
        } // 7: a draw plays
        if (level >= 3 && ((g_propReady >> 6) & 1) && PropMoved(PI_SCREEN, true, at, now, &job) && inHand == 6)
            use |= 1u << PI_SCREEN;
        for (int k = 0; k < 7; k++) PropSlot(k, chr, inv, inHand, at, now, &job);
        // 3. The flamethrower's flame while the partner's burns, and the effect of its end after it
        const bool f1 = ((g_propReady >> 4) & 1) && PropMoved(PI_FLAME, true, at, now, &job),
                   f2 = ((g_propReady >> 4) & 1) && PropMoved(PI_FLAMEOUT, true, at, now, &job);
        const bool fire = f1 && body && inHand == 4 && (bn.s.hfl & HF_FIRE);
        if (fire != s_fire)
        {
            s_fire = fire;
            PropPin(PI_FLAME, fire ? PP_FLAME_ON : PP_FLAME_OFF);
            if (fire)
                InterlockedIncrement(&g_ppFlames);
            else
            {
                s_fireOff = now | 1;
                if (f2 && inHand == 4) PropPin(PI_FLAMEOUT, PP_FLAME_END);
            }
        }
        if (f1 && (fire || (s_fireOff && MsAge(s_fireOff, now) < 1500)))
            use |= (1u << PI_FLAME) | (f2 ? 1u << PI_FLAMEOUT : 0);
        if (g_herPendN || g_herInTail != g_herInHead) HerWevTick(chr, inv, inHand, now);
    }
    // 4. The ion torch, in the partner's cutting animations (known by the names of their clips)
    if (level >= 4)
    {
        static uint32_t s_h[6];
        static bool s_init = false;
        if (!s_init)
        {
            static const char* const n[6] = {"cut_panel_fp_cut", "cut_vent_panel", "cut_panel_fp_enter",
                "cut_panel_fp_enter_02_short", "cut_panel_fp_put_cutter_away", "cut_panel_fp_put_cutter_away_fast"};
            for (int i = 0; i < 6; i++) s_h[i] = Fnv1a(n[i]);
            s_init = true;
        }
        int c = -1;
        if (body && bn.s.type == 18)
            for (int i = 0; i < 6; i++)
                if (bn.s.clip == s_h[i]) c = i;
        if (c >= 0) s_cutMs = now | 1;
        const bool held = s_cutMs && MsAge(s_cutMs, now) < 300, cut = c == 0 || c == 1;
        const bool t1 = PropMoved(PI_CUTTER, held, at, now, &job), t2 = PropMoved(PI_CUTFX, held, at, now, &job);
        if (held) use |= (t1 ? 1u << PI_CUTTER : 0) | (t2 ? 1u << PI_CUTFX : 0);
        if (t2 && cut != s_cut)
        {
            s_cut = cut;
            PropPin(PI_CUTFX, cut ? PP_CUT_FLAME_ON : PP_CUT_FLAME_OFF);
            PropPin(PI_CUTFX, cut ? PP_CUT_LIGHT_ON : PP_CUT_LIGHT_OFF);
        }
    }
    if (g_herHidden) use &= ~((1u << PI_SCREEN) | (1u << PI_CUTTER)); // The flashlight's light and a flame stay
    // The hook places the things in use. One that has gone out of use is parked far below the character.
    LPCRITICAL_SECTION cs = ScriptLock();
    EnterCriticalSection(cs);
    __try
    {
        const float park[12] = {1, 0, 0, at[0], 0, 1, 0, at[1] - 100.0f, 0, 0, 1, at[2]};
        for (int k = PI_TORCH; k < PI_N; k++)
            if ((g_ppPlace & ~use) & (1u << k)) PropMove(k, park);
        g_ppPlace = use;
        if (body) memcpy(g_ppAim, bn.s.aim, 12);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_ppFaults);
    }
    LeaveCriticalSection(cs);
    if (use && !g_ppIkHook) PropsPlace(chr);
}
static volatile bool g_ppOff = false;
static void PropsTick() // Engine thread
{
    if (g_propLevel <= 0) return;
    __try
    {
        PropsTickIn();
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        t_rcSelf = 0;
        InterlockedIncrement(&g_ppFaults);
    }
    if (g_ppFaults >= 20)
    { // Something isn't as disassembled: her hands stay empty from here on, and her torch is off for the NPCs' eyes too
        PropsDrop(true);
        g_propLevel = 0;
        g_ppOff = true;
        __try
        {
            if (const uintptr_t her = g_partnerChr) *reinterpret_cast<volatile uint8_t*>(her + OFF_CHR_TORCH) = 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }
}

// ---- the main loop ----
// This player's weapon events go out (in the echo test they come back to this machine, later), and the log lines.
static void PropsPump(bool link)
{
    if (g_ppOff)
    {
        g_ppOff = false;
        printf("[props] !! %ld faults: the partner's body holds nothing from now on (this start of the game)\n",
            (long)g_ppFaults);
    }
    while (g_myWevTail != g_myWevHead)
    {
        WevMsg m = g_myWev[g_myWevTail & 31];
        MemoryBarrier();
        g_myWevTail++;
        NetHeader(m.h, NK_WEV);
        if (g_echoOn)
        {
            if (g_herEchoHead - g_herEchoTail < 64)
            {
                WevEcho& e = g_herEcho[g_herEchoHead++ % 64];
                e.due = GetTickCount() + g_echoDelayMs;
                e.m = m;
            }
        }
        else if (link && cooplink::SendReliable(&m, (int)sizeof(m)))
            InterlockedIncrement(&g_myWevSent);
    }
    const DWORD now = GetTickCount();
    while (g_herEchoTail != g_herEchoHead && (int32_t)(now - g_herEcho[g_herEchoTail % 64].due) >= 0)
    {
        HerWevFile(g_herEcho[g_herEchoTail % 64].m);
        g_herEchoTail++;
    }
}
static void PropsEventLine(const CopyEvent& e) // Main loop: CE_PROP
{
    const char* w = e.a < PI_N ? kProps[e.a].what : "?";
    if (e.b == 0)
        printf("[props] %s is hers: %s in %.0f ms\n", w, e.a < 7 ? "made and given" : "made", e.f0);
    else if (e.b == 0xFF)
        printf("[props] %s went (a load, or the level's own clean-up) after %.1f s%s\n", w, e.f0 / 1000.0f,
            e.f1 > 3.0f ? " -- not made again" : ": made again at its next use");
    else
        printf("[props] !! %s: %s (%.0f ms) -- she goes without it in this level\n", w, e.b < 9 ? kPropWhy[e.b] : "?",
            e.f0);
}
static void PropsStatsLine() // Part of the statistics logged every 30 s
{
    if (!(g_ppMade | g_ppFailed | g_ppFaults | g_myWevCap | g_herRecv)) return;
    printf(
        "[props] made %ld, given %ld, lost %ld, failed %ld | placed %ld times (the lock busy %ld, no bone %ld) | kept out of %ld save(s) | crouched aims set upright %ld | flames %ld | contexts not as expected %ld | faults %ld\n",
        (long)g_ppMade, (long)g_ppGiven, (long)g_ppLost, (long)g_ppFailed, (long)g_ppMoves, (long)g_ppBusy,
        (long)g_ppNoBone, (long)g_ppSaves, (long)g_ppTrees, (long)g_ppFlames, (long)g_ppCtxOdd, (long)g_ppFaults);
    if (g_myWevCap | g_herRecv)
        printf(
            "[props]   weapon events: yours %ld (sent %ld, ring full %ld) | the partner's %ld: on her weapon %ld, no weapon up %ld, stale %ld, bad %ld, ring full %ld\n",
            (long)g_myWevCap, (long)g_myWevSent, (long)g_myWevFull, (long)g_herRecv, (long)g_herPlayed,
            (long)g_herNoWeapon, (long)g_herStale, (long)g_herBad, (long)g_herFull);
}
static bool InstallSaveHook(GameBase base) // Once, for this module and for doors.h; true = in
{
    static const unsigned char pSeh[] = {0x55, 0x8B, 0xEC, 0x6A, 0xFF, 0x68},
                               aSave[] = {0x50, 0x81, 0xEC, 0xDC, 0x00, 0x00, 0x00, 0x53}; // at 0, +0x10
    const uintptr_t es = base + RVA_ENT_SAVE;
    if (!g_ppSaveHook && BytesAt(es, pSeh, 6) && BytesAt(es + 0x10, aSave, 8))
        g_ppSaveHook = MH_CreateHook(reinterpret_cast<LPVOID>(es), reinterpret_cast<LPVOID>(&hEntSave),
                           reinterpret_cast<LPVOID*>(&oEntSave)) == MH_OK &&
                       MH_EnableHook(reinterpret_cast<LPVOID>(es)) == MH_OK;
    return g_ppSaveHook;
}
// Called at the start, after the hands, the weapons, the pins and the template lookup are installed; prints its own
// line. Returns bits: 1 the instance calls, 2 the save's hook, 4 the hook after the IK, 8 the give, 16 the aim tree.
static int InstallPropsHooks(GameBase base, int want, bool flip)
{
    // The bytes by which the game's functions are recognized, and their offsets.
    // pSeh: push ebp; mov ebp,esp; push -1; push <SEH handler, relocated>
    static const unsigned char pSeh[] = {0x55, 0x8B, 0xEC, 0x6A, 0xFF, 0x68};
    static const unsigned char aNew1[] = {0x50, 0x83, 0xEC, 0x08, 0x56, 0x57, 0xA1},
                               aNew2[] = {0x33, 0xC5, 0x50, 0x8D, 0x45, 0xF4, 0x64, 0xA3}; // at +0x10, +0x1B
    static const unsigned char aStart[] = {0x50, 0x83, 0xEC, 0x1C, 0x53, 0x56, 0x57, 0xA1}; // at +0x10
    static const unsigned char aById1[] = {0x50, 0x83, 0xEC, 0x10, 0x53, 0x56, 0x57, 0xA1},
                               aById2[] = {0x8B, 0x41, 0x28, 0x85, 0xC0, 0x0F, 0x84, 0x45}; // at +0x10, +0x30
    static const unsigned char aMove1[] = {0x50, 0x51, 0x56, 0xA1},
                               aMove2[] = {0x8B, 0x01, 0x8B, 0x50, 0x70, 0xFF, 0xD2, 0x8B}; // at +0x10, +0x51
    static const unsigned char pGive[] = {0x83, 0xEC, 0x10, 0x8B, 0x44, 0x24, 0x18, 0x8B},
                               aGive1[] = {0x50, 0x83, 0xC1, 0x20, 0x88, 0x54, 0x24, 0x14},
                               aGive2[] = {0x83, 0xC4, 0x10, 0xC2, 0x0C, 0x00}; // at 0, +0x28, +0x35
    static const unsigned char aOf1[] = {0x50, 0x51, 0x56, 0xA1},
                               aOf2[] = {0x33, 0xC9, 0x89, 0x4D, 0xFC, 0x38, 0x4D, 0xF0}; // at +0x10, +0x37
    static const unsigned char pBone[] = {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x83, 0xEC},
                               aBone[] = {0x54, 0x53, 0x56, 0x8B, 0xF1, 0x8A, 0x86, 0xCC}; // at 0, +8
    static const unsigned char pFind[] = {0x83, 0xEC, 0x40, 0x56, 0x6A, 0x40, 0x8D, 0x44},
                               aFind[] = {0x24, 0x08, 0x6A, 0x00, 0x50, 0x8B, 0xF1, 0xE8}; // at 0, +8
    static const unsigned char pIk[] = {0x56, 0x8B, 0xF1, 0x83, 0xBE, 0x28, 0x15, 0x00},
                               aIk[] = {0x74, 0x6E, 0x57, 0x33, 0xFF, 0x90, 0x8B, 0x0C}; // at 0, +0xA
    static const unsigned char pTree[] = {0x81, 0xEC, 0x24, 0x02, 0x00, 0x00, 0x53, 0x55},
                               aTree[] = {0x8B, 0x6E, 0x04, 0x8B, 0xF8, 0x8B, 0x45, 0x64}; // at 0, +0x16
    if (want <= 0)
    {
        printf(
            "[props] coop.ini relay_props = 0: the partner's body holds nothing here (your own hands still go to them)\n");
        return 0;
    }
    g_ppFlip = flip;
    g_ppCalls = g_templateOk && oPinDispatch && BytesAt(base + RVA_INST_NEW, pSeh, 6) &&
                BytesAt(base + RVA_INST_NEW + 0x10, aNew1, 7) && BytesAt(base + RVA_INST_NEW + 0x1B, aNew2, 8) &&
                BytesAt(base + RVA_INST_START, pSeh, 6) && BytesAt(base + RVA_INST_START + 0x10, aStart, 8) &&
                BytesAt(base + RVA_INST_BYID, pSeh, 6) && BytesAt(base + RVA_INST_BYID + 0x10, aById1, 8) &&
                BytesAt(base + RVA_INST_BYID + 0x30, aById2, 8) && BytesAt(base + RVA_INST_MOVE, pSeh, 6) &&
                BytesAt(base + RVA_INST_MOVE + 0x10, aMove1, 4) && BytesAt(base + RVA_INST_MOVE + 0x51, aMove2, 8) &&
                BytesAt(base + RVA_BONE_WORLD, pBone, 8) && BytesAt(base + RVA_BONE_WORLD + 8, aBone, 8) &&
                BytesAt(base + RVA_BONE_FIND, pFind, 8) && BytesAt(base + RVA_BONE_FIND + 8, aFind, 8);
    auto hook = [&](uintptr_t at, void* fn, void* orig) {
        return MH_CreateHook(reinterpret_cast<LPVOID>(at), fn, reinterpret_cast<LPVOID*>(orig)) == MH_OK &&
               MH_EnableHook(reinterpret_cast<LPVOID>(at)) == MH_OK;
    };
    const uintptr_t ik = base + RVA_INV_AFTER_IK, tr = base + RVA_AIM_TREE;
    if (!g_ppCalls || !InstallSaveHook(base))
    { // Without the save's hook a checkpoint would keep a copy of each instance: then nothing is made
        printf("[props] !! %s NOT as disassembled: the partner's body holds nothing\n",
            !g_ppCalls ? "the engine's instance calls are" : "the entity manager's save is");
        return g_ppCalls ? 1 : 0;
    }
    if (BytesAt(ik, pIk, 8) && BytesAt(ik + 0xA, aIk, 8))
        g_ppIkHook = hook(ik, reinterpret_cast<void*>(&hInvAfterIk), &oInvAfterIk);
    g_ppGiveOk = g_handsOk && g_ctxOk && g_holdOk && g_wevOk && BytesAt(base + RVA_ITEM_GIVE, pGive, 8) &&
                 BytesAt(base + RVA_ITEM_GIVE + 0x28, aGive1, 8) && BytesAt(base + RVA_ITEM_GIVE + 0x35, aGive2, 6) &&
                 BytesAt(base + RVA_ITEM_OF, pSeh, 6) && BytesAt(base + RVA_ITEM_OF + 0x10, aOf1, 4) &&
                 BytesAt(base + RVA_ITEM_OF + 0x37, aOf2, 8);
    if (want >= 2 && g_ppGiveOk && BytesAt(tr, pTree, 8) && BytesAt(tr + 0x16, aTree, 8))
        g_ppAimHook = hook(tr, reinterpret_cast<void*>(&hAimTree), &oAimTree);
    MemoryBarrier();
    g_propLevel = g_ppGiveOk ? want : 1;
    printf("[props] the partner's body holds: the flashlight%s%s%s (coop.ini relay_props = %d) | placed %s%s\n",
        g_propLevel >= 2 ? ", the guns" : "", g_propLevel >= 3 ? ", the tracker, the jack, the stun baton" : "",
        g_propLevel >= 4 ? ", the ion torch" : "", want,
        g_ppIkHook ? "after her IK" : "a frame late (!! the inventory's update is NOT as disassembled)",
        want >= 2 && !g_ppGiveOk
            ? " | !! the give, the hands' calls or the weapon's are NOT as disassembled: no weapons"
        : want >= 2 && !g_ppAimHook ? " | !! the aim tree's choice is NOT as disassembled: crouched, she aims badly"
                                    : "");
    return 3 | (g_ppIkHook ? 4 : 0) | (g_ppGiveOk ? 8 : 0) | (g_ppAimHook ? 16 : 0);
}
