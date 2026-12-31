#pragma once
// Lifts and other moving floors with both players on them.
//
// Each game moves its own lift, and the two are never in step: their starts lie a message and the playback's delay
// apart, and their speeds differ by a few per cent. A body shown at the height its player has in the other game would
// float over this machine's floor or sink into it, by up to 0.6 m. So while this player rides, everyone who stood on
// the same floor stays on it: their body gets this player's height plus the difference there was before the ride.
// Across the floor they move as usual. It starts with the first of the two lifts (if theirs is first, they wait at
// their floor's height, for a second at most) and ends when both have arrived or it turns out that they aren't aboard.
//
// The engine doesn't say that someone rides, so it is seen from the movement: standing or walking, the height changes
// while the place doesn't (stairs change both), or it changes together with that of someone who rides. This goes for
// the partner's body and, on the client, for the copies of the host's people. coop.ini relay_ride = 0 turns it off.
#include "npc/copies.h"

struct Lifted
{ // how someone goes up or down, seen from their place in each frame
    bool have = false, lvOk = false, rides = false; // rides: up or down without going anywhere, for at least 60 ms
    // levelY: the height they last kept for a tenth of a second (lvOk: there is one).
    float x = 0, y = 0, z = 0, vy = 0, vh = 0, levelY = 0;
    double t = 0, levelT = 0, rideT = 0, withT = 0, since = 0; // levelT: since when level; since: when this ride began
    void Step(double now, const float* p, bool stands)
    {
        const float dt = (float)(now - t), dy = p[1] - y, dx = p[0] - x, dz = p[2] - z, h = sqrtf(dx * dx + dz * dz);
        if (have && dt < 0.0005f) return;
        if (!have || dt > 0.3f || !(fabsf(dy) < 0.6f) || !(h < 1.5f))
        { // the first sample, a gap in time or a jump: starts anew from here
            *this = Lifted();
            have = true;
            x = p[0];
            y = p[1];
            z = p[2];
            t = levelT = rideT = withT = now;
            return;
        }
        const float k = 1.0f - expf(-dt / 0.05f);
        vy += (dy / dt - vy) * k;
        vh += (h / dt - vh) * k;
        x = p[0];
        y = p[1];
        z = p[2];
        t = now;
        const float a = fabsf(vy);
        if (a >= 0.02f)
            levelT = now;
        else if (now - levelT >= 0.1)
        {
            levelY = y;
            lvOk = true;
        }
        if (!(stands && a > 0.05f && a < 8.0f && vh < 0.25f && a > 2.0f * vh)) rideT = now;
        if (!rides)
        {
            if (now - rideT >= 0.06)
            {
                rides = true;
                since = rideT;
            }
        }
        else if (now - levelT >= 0.2)
        {
            rides = false;
            rideT = now;
        }
    }
    // For someone who walks about in the lift or still has a hand on its button: they ride if they go up or down
    // together with one who rides.
    void With(const Lifted& o, double now)
    {
        if (rides) return;
        const float a = fabsf(vy), b = fabsf(o.vy), dx = x - o.x, dz = z - o.z;
        if (!(have && o.have && o.rides && a > 0.05f && (vy > 0) == (o.vy > 0) && a > 0.3f * b && a < 3.0f * b &&
                dx * dx + dz * dz < 36.0f && fabsf(y - o.y) < 3.0f))
        {
            withT = now;
            return;
        }
        if (now - withT >= 0.12)
        {
            rides = true;
            since = withT;
        }
    }
    float LevelFor(double now) const { return have ? (float)(now - levelT) : 0.0f; }
};
struct RideSelf
{ // this player
    Lifted m;
    bool on = false;
    double began = -100.0, ended = -100.0;
    float endY = 0;
    void Step(double now, const float* p, bool stands, const Lifted& partner)
    {
        m.Step(now, p, stands);
        m.With(partner, now);
        if (m.rides)
        {
            if (!on) began = now;
            on = true;
        }
        else if (on)
        {
            on = false;
            ended = now;
            endY = p[1];
        }
    }
};
enum : int
{
    RD_OWN,
    RD_WAIT,
    RD_ON
}; // at their own height; waiting for this player's ride to begin; on this player's floor
struct RideBody
{
    Lifted m;
    int st = RD_OWN;
    bool no = false, moved = false;
    long gen = -1; // no: not aboard after all, or the ride is over (not trusted again before they have stood level)
    float shown = 0, off = 0, d = 0, hold = 0, y0 = 0;
    double since = 0, at = 0;
    bool Held() const { return st != RD_OWN || off != 0.0f; }
    // Takes their place in their own game and returns the height to show them at.
    float Step(double now, const float* p, bool stands, bool partner, const RideSelf& me)
    {
        const bool first = !m.have;
        const float dt = first ? 0.0f : (float)(now - at);
        at = now;
        m.Step(now, p, stands);
        m.With(me.m, now);
        if (first)
        {
            shown = p[1];
            off = 0;
            st = RD_OWN;
        }
        const int was = st;
        const float dx = p[0] - me.m.x, dz = p[2] - me.m.z, h = sqrtf(dx * dx + dz * dz);
        const bool both = m.lvOk && me.m.lvOk;
        const float dl = both ? m.levelY - me.m.levelY : 0.0f;
        // On one floor before the ride. For someone who came in the middle of it: at about the same height.
        const bool same = both ? fabsf(dl) <= 0.6f : fabsf(p[1] - me.m.y) <= 1.0f + 0.6f * fabsf(me.m.vy);
        if (no && !me.on && m.LevelFor(now) >= 0.3f) no = false;
        if (st == RD_OWN && same)
        {
            const bool along = m.rides && (m.vy > 0) == (me.m.vy > 0); // seen to ride the same way as this player
            // The partner, close by as the ride starts, or appearing here in the middle of it.
            const bool trust =
                partner && !no && h < 3.0f && ((now - me.began < 0.3 && m.LevelFor(now) > 0.0f) || first);
            if (me.on)
            {
                if (h < 5.0f && (along || trust))
                {
                    st = RD_ON;
                    d = dl;
                }
            }
            else if (m.rides && !no && both && h < 3.0f && me.m.LevelFor(now) > 0.0f)
            {
                st = RD_WAIT;
                hold = m.levelY;
                d = dl;
            }
            if (st != RD_OWN)
            {
                since = now;
                y0 = p[1];
                moved = m.rides;
            }
        }
        else if (st == RD_WAIT)
        {
            if (me.on)
            {
                st = RD_ON;
                since = now;
            }
            else if (now - since > 1.0 || !m.rides)
            {
                st = RD_OWN;
                no = true;
            }
        }
        float want = p[1];
        if (st == RD_ON)
        {
            want = (me.on ? me.m.y : me.endY) + d;
            if (m.rides || fabsf(p[1] - y0) > 0.05f) moved = true;
            const bool out =
                h > 9.0f || (me.on ? !moved && now - since > 1.0
                                   : fabsf(p[1] - want) < 0.05f || m.LevelFor(now) >= 0.3f || now - me.ended > 5.0);
            if (out)
            {
                st = RD_OWN;
                no = true;
                want = p[1];
            }
        }
        else if (st == RD_WAIT)
            want = hold;
        if (st != was)
        {
            off = first ? 0.0f : shown - want;
            if (!(fabsf(off) < 1.5f)) off = 0.0f;
        } // a bigger difference is a jump of theirs, not the floor's
        off *= expf(-(dt > 0.0f && dt < 0.1f ? dt : 0.0167f) / 0.10f);
        if (fabsf(off) < 0.003f) off = 0.0f;
        return shown = want + off;
    }
};

static bool g_rideOn = false; // coop.ini relay_ride
static RideSelf g_rdMe;
static RideBody g_rd[COPY_MAX]; // only the engine thread uses these
static volatile long g_rdRides = 0, g_rdKept = 0, g_rdMs = 0, g_rdFaults = 0;
static volatile float g_rdWorst = 0.0f;
static void RideSelfTick() // engine thread (EngineTick), before the playbacks of the partner and of the copies
{
    static uintptr_t s_pl = 0;
    static long s_lv = -1;
    const uintptr_t pl = g_localChr;
    if (!g_rideOn) return;
    if (!pl || pl != s_pl || g_levelVer != s_lv)
    {
        s_pl = pl;
        s_lv = g_levelVer;
        g_rdMe = RideSelf();
        if (!pl) return;
    }
    __try
    {
        const uintptr_t act = *reinterpret_cast<const uintptr_t*>(pl + OFF_CHR_ACTION);
        const uint8_t ty = act ? *reinterpret_cast<const uint8_t*>(act + 0x1A) : 0;
        float p[3];
        memcpy(p, reinterpret_cast<const void*>(pl + OFF_CHR_POS), 12);
        const bool was = g_rdMe.on;
        // AT 16 and 46: a player's standing and walking.
        g_rdMe.Step(NowSec(), p, ty == 16 || ty == 46, g_rd[COPY_PARTNER].m);
        if (g_rdMe.on && !was) InterlockedIncrement(&g_rdRides);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        if (InterlockedIncrement(&g_rdFaults) >= 5) g_rideOn = false;
    }
}
// Engine thread, called by the playbacks: sets the height this character is shown at.
static void RideBodyY(int i, long gen, BodySnap* s)
{
    if (!g_rideOn || !g_rdMe.m.have) return;
    const bool partner = i == COPY_PARTNER;
    const int cls = g_copy[i].cls;
    const uint8_t t = s->type;
    RideBody& b = g_rd[i];
    if (!partner && (cls == 1 || cls == 5 || (s->flags & BF_BACKSTAGE)))
    {
        if (b.gen != -1) b = RideBody();
        return;
    } // the Alien, the facehuggers and whoever is in the vents climb and drop as they please
    if (b.gen != gen)
    {
        b = RideBody();
        b.gen = gen;
    }
    const bool stands =
        partner ? t == 16 || t == 46 : t == 1 || t == 2 || t == 83 || t == 39 || t == 55 || t == 56 || t == 59;
    const int was = b.st;
    const double at = b.at, now = NowSec();
    const float own = s->pos[1];
    s->pos[1] = b.Step(now, s->pos, stands, partner, g_rdMe);
    if (b.st != RD_ON) return;
    if (was != RD_ON)
        InterlockedIncrement(&g_rdKept);
    else if (now - at < 0.3)
        InterlockedExchangeAdd(&g_rdMs, (long)((now - at) * 1000.0 + 0.5));
    const float e = fabsf(own - s->pos[1]);
    if (e > g_rdWorst) g_rdWorst = e;
}
static bool RideHolds(int i)
{
    return g_rideOn && g_rd[i].Held();
} // engine thread: kept off the navmesh while true (its polygon stays behind on the old floor)
static void RideStatsLine() // part of the statistics logged every 30 s
{
    static long s_n = 0;
    const long n = g_rdRides;
    if (n == s_n) return;
    s_n = n;
    printf(
        "[ride] this player's rides on a moving floor so far: %ld; others kept on that floor %ld times, %.1f s in all (their own game had them up to %.2f m off it); faults %ld\n",
        n, g_rdKept, g_rdMs / 1000.0, g_rdWorst, g_rdFaults);
}
