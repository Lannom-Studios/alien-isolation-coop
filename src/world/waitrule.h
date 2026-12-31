#pragma once
// The rule for what waits for both players: when does a gate open, and for whom. Only the rule, without the game
// (waits.h connects it; tests/wait/waittest.cpp runs it on two simulated machines).
//
// Each machine has its own side of a gate: whether its player has asked (done their part, or walked in), whether they
// are there, and whether the gate has opened in this world already. It tells the partner's machine all three. A gate
// opens once in a world; a load begins a new one.
#include <cmath>
#include <cstdint>
#include "world/world_beats.h"

enum : uint8_t
{
    WAIT_NEAR = 1, // One of them has asked and both are there
    WAIT_EACH = 2, // Both have asked
    WAIT_ZONE = 4, // With WAIT_EACH: and both are there. Alone, too: a door shuts behind this player, not in front
    WAIT_SPOT = 8 // Where a player asked counts as "there" as well as the zone
};
#define WAIT_SPOT_M 4.0f // So close to where they asked
#define WAIT_FAR_M 25.0f // An ask from further away than this (said again after a load) has no spot
#define WAIT_SLACK_M 0.5f // Who is in the zone stays in it this far beyond its edge
#define WAIT_ASKED_MS 3000 // The action that asked still runs so long, and doesn't count as busy
#define WAIT_BUSY_MS 20000 // A busy player is waited for no longer than this
#define WAIT_BEHIND_MS 1500 // The partner's game has it open: its event is given this long to come
#define WAIT_POST_MS 2000 // An opening whose event hasn't come by then is posted again
#define WAIT_SETTLE_MS 5000 // Both levels have to run so long first: a loaded game says after 2 s what was over in it

struct WaitSide
{
    bool asked, here, opened;
};
struct WaitNow
{
    bool host; // Only the host opens a gate in both games
    bool partner; // The partner plays along: linked, and in this level or on the way into it
    bool known; // Their side of the gate is known, and both levels run
    bool settled; // ... and have for WAIT_SETTLE_MS
};
enum WaitGo : uint8_t
{
    WAIT_NO,
    WAIT_BOTH,
    WAIT_ALONE, // Here only: there is no partner to wait for
    WAIT_BEHIND // Here only: the partner has been through already
};

static inline uint32_t WaitAge(uint32_t since, uint32_t now) // Never negative: a stamp may be a tick ahead (now | 1)
{
    const int32_t a = (int32_t)(now - since);
    return a > 0 ? (uint32_t)a : 0;
}

struct WaitGate
{
    bool asked, opened, in, spot;
    WaitGo going, how; // going: posted, its event hasn't come yet; how: how it opened
    uint32_t askMs, goMs, busyMs, behindMs, openMs;
    float at[3];

    void Reset() { *this = WaitGate{}; }
    void Ask(const WaitRow& r, const float* p, uint32_t now)
    {
        if (opened) return;
        if (!asked) askMs = now;
        asked = true;
        const float dx = p[0] - r.at[0], dy = p[1] - r.at[1], dz = p[2] - r.at[2];
        spot = (r.how & WAIT_SPOT) && dx * dx + dy * dy + dz * dz < WAIT_FAR_M * WAIT_FAR_M;
        for (int i = 0; i < 3; i++) at[i] = p[i];
    }
    bool There(const WaitRow& r, const float* p) // Whether this player is in the gate's place
    {
        if (!(r.how & (WAIT_NEAR | WAIT_ZONE))) return true;
        const float s = in ? WAIT_SLACK_M : 0.0f;
        const float dx = p[0] - r.at[0], dy = p[1] - r.at[1], dz = p[2] - r.at[2];
        in = fabsf(dx * r.cs - dz * r.sn) <= r.half[0] + s && fabsf(dy) <= r.half[1] + s &&
             fabsf(dx * r.sn + dz * r.cs) <= r.half[2] + s;
        if (in || !asked || !spot) return in;
        const float ex = p[0] - at[0], ey = p[1] - at[1], ez = p[2] - at[2];
        return ex * ex + ey * ey + ez * ez < WAIT_SPOT_M * WAIT_SPOT_M;
    }
    // Whether they are free for what the gate does, too. busy: in the middle of something that it would tear them out
    // of; wanted: one of the two has asked, from when on a busy player is given WAIT_BUSY_MS
    bool Here(bool there, bool busy, bool wanted, uint32_t now)
    {
        if (!there || !busy || (asked && WaitAge(askMs, now) < WAIT_ASKED_MS))
        {
            busyMs = 0;
            return there;
        }
        if (!wanted)
        {
            busyMs = 0;
            return false;
        }
        if (!busyMs) busyMs = now | 1;
        return WaitAge(busyMs, now) >= WAIT_BUSY_MS;
    }
    // One look at the gate. Anything but WAIT_NO is to be posted now
    WaitGo Step(const WaitRow& r, bool here, const WaitSide& theirs, const WaitNow& n, uint32_t now)
    {
        if (opened) return WAIT_NO;
        if (going)
        {
            if (WaitAge(goMs, now) < WAIT_POST_MS) return WAIT_NO;
            going = WAIT_NO;
        }
        WaitGo go = WAIT_NO;
        const bool mine = asked && (here || !(r.how & WAIT_ZONE)); // This player has done all that is theirs to do
        const bool behind = n.partner && n.known && theirs.opened && mine;
        if (!behind)
            behindMs = 0;
        else if (!behindMs)
            behindMs = now | 1;
        if (!n.partner)
            go = mine ? WAIT_ALONE : WAIT_NO;
        else if (behind)
            go = WaitAge(behindMs, now) >= WAIT_BEHIND_MS ? WAIT_BEHIND : WAIT_NO;
        else if (n.host && n.known && n.settled && !theirs.opened)
        {
            const bool ask = r.how & WAIT_EACH ? asked && theirs.asked : asked || theirs.asked;
            const bool place = !(r.how & (WAIT_NEAR | WAIT_ZONE)) || (here && theirs.here);
            if (ask && place) go = WAIT_BOTH;
        }
        if (go)
        {
            going = go;
            goMs = now;
        }
        return go;
    }
    // Its event is about to happen here. False: it has opened already, and the event has to be dropped
    bool Open(WaitGo by, uint32_t now)
    {
        if (opened) return false;
        opened = true;
        how = by;
        openMs = now | 1;
        going = WAIT_NO;
        return true;
    }
};
