#pragma once
// The mod's tick on the engine's thread. This is where the mod reads and moves characters.
//
// The engine runs the work of a frame as a graph of tasks. A task that is added late never runs, so the tick rides on
// one that is there: NETZ_DISPATCH (VA 0x775140, int __cdecl(void): mov eax,[Main]; mov ecx,[eax+4]; call 0x7DDE20; xor
// eax,eax; ret). EngineTick runs every frame, right after the game's own dispatch.
//
// Everything called from here keeps to three rules: no I/O, no calls to Steam, no memory allocation. It only counts,
// and the main loop (coop.cpp) prints the counters.
#include "core/crash.h"
#include "npc/copies.h"
#include "npc/body.h"
#include "partner/partner.h"
#include "npc/weapons.h"
#include "world/follow.h"
#include "npc/senses.h"
#include "partner/health.h"
#include "partner/spectate.h"
#include "partner/throw.h"
#include "world/items.h"
#include "world/spots.h"
#include "partner/props.h"
#include "world/doors.h"
#include "partner/hides.h"
#include "npc/roster.h"
#include "npc/menace.h"
#include "partner/overlap.h"

static volatile bool g_tickOn = false;
static void EngineTick() // Engine thread, every frame
{
    g_tickFires++;
    g_tickTid = GetCurrentThreadId();
    g_crumb = CR_TICK;
    g_localChr = LocalPlayer(); // The capture hook recognises the local player's records by it
    PartnerPlaceTick(); // Puts the partner's body where the main loop asked
    // On both machines: this player's sample for the partner, whether this player rides a lift (ride.h), the partner's
    // stream at this frame's moment, and then the controller, the stance and the place of the partner's body.
    g_crumb = CR_PARTNER_SAMPLE;
    PartnerSampleTick();
    g_crumb = CR_PARTNER_PLAY;
    RideSelfTick();
    PartnerPlaybackTick();
    g_crumb = CR_PARTNER_BODY;
    PartnerBodyTick();
    HerStateTick(); // The partner's state on their body (in a vent, on a ladder, hiding), for the host's Alien
    g_crumb = CR_TICK;
    {
        // Which body templates (DisplayModel) the level has: looked up 1 s into it, and again at 5 s if the partner's
        // (kModels[0]) wasn't there yet.
        static uintptr_t s_pl = 0;
        static long s_lv = -1;
        static DWORD s_since = 0;
        static int s_done = 0;
        const DWORD now = GetTickCount();
        if (g_localChr != s_pl || g_levelVer != s_lv)
        {
            s_pl = g_localChr;
            s_lv = g_levelVer;
            s_since = now;
            s_done = 0;
            g_modelFinal = false;
        }
        if (s_pl && s_done < 2 && now - s_since > (s_done ? 5000u : 1000u))
        {
            ModelCensus();
            s_done = s_done || g_modelHave[0] == 1 ? 2 : 1;
            g_modelFinal = s_done == 2;
        }
    }
    if (g_isHost)
    { // The host: a keyframe when the capture starts or the client asks for one, and the body stream's samples
        static long s_kf = 0;
        static bool s_cap = false;
        if (g_capOn && (!s_cap || g_kfWant != s_kf))
        {
            g_crumb = CR_CHARS_CAPTURE;
            s_kf = g_kfWant;
            CapKeyframe();
        }
        if (g_capOn && g_bodyOn)
        {
            g_crumb = CR_BODY_SAMPLE;
            BodySampleTick();
        }
        s_cap = g_capOn;
        g_crumb = CR_FOLLOW;
        FollowZoneTick(); // Keeps the partner's area awake here (follow.h)
        g_crumb = CR_SENSES;
        SensesTick(); // For the log: how the host's NPCs sense the partner's body
    }
    else if (g_charsMode)
    { // The client: the body stream at this frame's moment, then the copies' controllers, clips and places
        if (g_charsMode == 2)
        {
            g_crumb = CR_BODY_PLAY;
            BodyPlaybackTick();
        }
        g_crumb = CR_CHARS_APPLY;
        CopiesTick();
        g_crumb = CR_WEAPONS;
        WevTick(); // The gunfire of the host's NPCs, on their copies
        g_crumb = CR_FOLLOW;
        FollowTick(); // The command results of the host's NPCs, for this machine's script
        RosterTick(); // Spawns an NPC that the host has and this machine lacks, by its own node
    }
    // On both machines: the clips and animation sets that nothing here uses any more are given back (anim.h).
    ClipSweep(ClipOwnerLive, GetTickCount());
    g_crumb = CR_HEALTH;
    HealthTick(); // The health of the host's NPCs on their copies, and the partner's on their body
    GrabGuardTick(); // On the host: frees the partner's body from an android's grab that nothing else would end
    g_crumb = CR_SPECTATE;
    SpectateTick(); // A dead player watches the partner, if both machines have that switched on
    DeathSyncTick(); // Otherwise the partner's death is this player's game over too (spectate.h)
    WatchGuardTick(); // Nothing harms a player who watches the partner's death (spectate.h)
    g_crumb = CR_THROW;
    ThrowTick(); // The partner's throws, from the hand of their body
    g_crumb = CR_PROPS;
    OverlapTick(); // The partner's body isn't drawn while this player's camera is inside it
    PropsTick(); // What the partner's body holds
    if (g_itemsOn)
    {
        g_crumb = CR_ITEMS;
        ItemsTick();
        if (g_spotsCfg) SpotsTick(g_itemsLink && g_partnerSpotsOn);
    } // Shared containers and placed pickups, and the random items
    if (g_herEntCfg)
    {
        g_crumb = CR_DOORS;
        DoorsTick();
    } // Doors react to the partner's body
    if (g_hidesCfg)
    {
        g_crumb = CR_HIDES;
        HidesTick();
    } // Enemies find the partner's hiding place too
    EdgeTick(); // Cuts back the contact lists of the physics world's walls when they pile up (worldedge.h)
    g_crumb = CR_NONE;
}
typedef int(__cdecl* tNetzDispatch)(void);
static tNetzDispatch oNetzDispatch = nullptr;
static int __cdecl hNetzDispatch(void)
{
    const int r = oNetzDispatch ? oNetzDispatch() : 0; // The game's own dispatch first
    EngineTick();
    return r;
}
static bool InstallTickHook(GameBase base)
{
    static const unsigned char p0[] = {0xA1}; // mov eax, [Main] (its operand is relocated: not compared)
    static const unsigned char p5[] = {0x8B, 0x48, 0x04, 0xE8}; // mov ecx, [eax+4]; call (relative)
    const uintptr_t t = base + 0x375140;
    if (!BytesAt(t, p0, sizeof(p0)) || !BytesAt(t + 5, p5, sizeof(p5))) return false;
    if (MH_CreateHook(reinterpret_cast<LPVOID>(t), reinterpret_cast<LPVOID>(&hNetzDispatch),
            reinterpret_cast<LPVOID*>(&oNetzDispatch)) != MH_OK)
        return false;
    if (MH_EnableHook(reinterpret_cast<LPVOID>(t)) != MH_OK) return false;
    g_tickOn = true;
    return true;
}
