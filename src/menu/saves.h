#pragma once
// When one player saves, the other player's game saves too.
//
// A save holds the whole state of one game with its player's place in it, so each game makes its own. The level scripts
// ask the partner's game for it with a BroadcastTrigger that has WB_SAVE in the table of world_beats.h. At a save
// station a second Checkpoint of the station goes off in the partner's game once a save is made here, without the
// game's question and without the terminal's own animation. The mission checkpoints that only one player's step reaches
// ask in the same way.
//
// A Checkpoint that goes off at a bad moment fires its "saved" outputs but saves nothing (VA 0x5D8C10, 0x5A24A0): while
// its player is in the Alien's hands, protected by a script or dead, or while a save is still running. And a player
// saved inside a locker, on a ladder or on a lift would be put back there. So the partner's save waits here until this
// player has stood or walked freely for half a second, however long that takes. A newer one takes its place, this
// player's own save makes it needless, and a level change drops it.
//
// This only reads memory, on the main thread in the frame's event flush. SaveStep in bus.h applies the save.
#include "npc/chars.h"
#include "partner/ride.h"

#define RVA_SAVING 0x12AEA40 // VA 0x16AEA40: a Checkpoint of the script is saving
#define OFF_MAIN_SAVES 0x78 // Main+0x78: the save manager; +0xAC0 and +0x820 are its state, as VA 0x77B720 reads it
#define SAVE_FREE_MS 500
#define SAVE_ALIEN_MS 120000
#define SAVE_ALIEN_M 12.0f
enum
{
    SV_FREE = 0,
    SV_LOAD,
    SV_STANDS,
    SV_DEAD,
    SV_SAVING,
    SV_SCENE,
    SV_HIDES,
    SV_LOW,
    SV_BUSY,
    SV_RIDES,
    SV_ALIEN,
    SV_N
};
static const char* const kSaveBusy[SV_N] = {"free", "loading", "your game is paused", "you are dead",
    "your game is saving", "you are in a scene or a hiding place", "you are hiding", "you are in a low space",
    "you are in the middle of something", "you are on a lift", "the Alien is right here"};

struct SaveWait // the partner's save, which waits until this player is free
{
    bool on, told;
    uint8_t w[0x14];
    DWORD since, came, freeAt;
    long lv;
    int why; // since: when the waiting began; came: when the newest save came
    void Come(const uint8_t* b, DWORD now, long level)
    {
        if (!on || lv != level)
        {
            since = now;
            told = false;
            why = SV_FREE;
            freeAt = 0;
        }
        memcpy(w, b, sizeof(w));
        came = now;
        lv = level;
        on = true;
    }
    // Returns true when the save can be made. An Alien out of the vents within 12 m holds it up too, but for two
    // minutes at most: after a game over both players start again from these saves, and one made right in front of the
    // Alien could end the same way every time.
    bool Step(DWORD now, int busy)
    {
        if (busy == SV_ALIEN && MsAge(since, now) >= SAVE_ALIEN_MS) busy = SV_FREE;
        if (busy)
        {
            why = busy;
            freeAt = 0;
            return false;
        }
        if (!freeAt) freeAt = now;
        return MsAge(freeAt, now) >= SAVE_FREE_MS;
    }
};

static volatile DWORD g_svGoMs = 0; // When a waiting save of the partner's was last made here (bus.h)

// Whether an Alien that is out of the vents is within m metres of p (its own body on the host, its copy on the client).
// The caller needs a __try around it.
static bool AlienNear(uintptr_t mainObj, const float* p, float m)
{
    const uintptr_t cm = *reinterpret_cast<const uintptr_t*>(mainObj + OFF_MAIN_CHRMGR);
    if (cm < 0x10000) return false;
    const uintptr_t arr = *reinterpret_cast<const uintptr_t*>(cm + OFF_CHRMGR_NPCS);
    const uint32_t n = *reinterpret_cast<const uint32_t*>(cm + OFF_CHRMGR_NPCCOUNT);
    for (uint32_t i = 0; arr >= 0x10000 && i < n && i < 512; i++)
    {
        const uintptr_t c = *reinterpret_cast<const uintptr_t*>(arr + i * 4);
        if (c < 0x10000 || ChrClass(c) != 1 || ChrDead(c) || *reinterpret_cast<const uint8_t*>(c + 0x2DA)) continue;
        const float* q = reinterpret_cast<const float*>(c + OFF_CHR_POS);
        const float dx = q[0] - p[0], dy = q[1] - p[1], dz = q[2] - p[2];
        if (dx * dx + dy * dy + dz * dz < m * m) return true;
    }
    return false;
}
static int SaveBusy() // main thread: why this player can't be saved where they are (SV_FREE: they can)
{
    const uintptr_t me = g_localChr ? g_localChr : LocalPlayer();
    if (!me || !g_levelRunning) return SV_LOAD;
    if (WorldStands()) return SV_STANDS;
    if (ChrDead(me)) return SV_DEAD;
    __try
    {
        const auto at = [&](unsigned o) { return *reinterpret_cast<const uint8_t*>(me + o) != 0; };
        const uintptr_t m = *reinterpret_cast<const uintptr_t*>(g_base + RVA_MAIN);
        if (m < 0x10000) return SV_LOAD;
        const uintptr_t sm = *reinterpret_cast<const uintptr_t*>(m + OFF_MAIN_SAVES);
        const uint32_t st = sm >= 0x10000 ? *reinterpret_cast<const uint32_t*>(sm + 0x820) : 0;
        if (*reinterpret_cast<const uint8_t*>(g_base + RVA_SAVING) ||
            (sm >= 0x10000 && *reinterpret_cast<const uint8_t*>(sm + 0xAC0)) || st == 0x11 || st == 0x22)
            return SV_SAVING;
        // The camera manager: +0x1D8 the camera in use, +0x1DC the player's own, +0x221 whether the free camera is on.
        const uintptr_t cam = *reinterpret_cast<const uintptr_t*>(m + 0x58);
        if (at(0x423C + 0x1E) ||
            (cam >= 0x10000 && !*reinterpret_cast<const uint8_t*>(cam + 0x221) &&
                *reinterpret_cast<const uintptr_t*>(cam + 0x1D8) != *reinterpret_cast<const uintptr_t*>(cam + 0x1DC)))
            return SV_SCENE;
        if (at(0x2B3) || at(0x2B4)) return SV_HIDES;
        if (at(0x2AF) && at(0x2B2)) return SV_LOW; // crouched where there is no room to stand: a vent, a crawl space
        const uintptr_t act = *reinterpret_cast<const uintptr_t*>(me + OFF_CHR_ACTION);
        const uint8_t ty = act >= 0x10000 ? *reinterpret_cast<const uint8_t*>(act + 0x1A) : 0;
        if (ty == 18) return SV_SCENE;
        if (ty != 16 && ty != 46) return SV_BUSY; // a player's actions for standing and walking
        if (g_rideOn && g_rdMe.on) return SV_RIDES;
        if (AlienNear(m, reinterpret_cast<const float*>(me + OFF_CHR_POS), SAVE_ALIEN_M)) return SV_ALIEN;
        return SV_FREE;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return SV_LOAD;
    }
}
