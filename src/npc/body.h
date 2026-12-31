#pragma once
// The body stream: the movements of the host's NPCs and Alien, played back smoothly on the client.
//
// The records of chars.h carry each action, but their continuous updates come only two to five times a second per NPC,
// too seldom to place a body by. So the host also samples each NPC every 30 ms: its place and facing; in a walk its
// locomotion record; in the walk cycle also that action's live inputs (its P block) and its blend; its hands, stance
// and head (hands.h). The client plays the samples back on the host's timeline, as far behind the newest one as the
// stream's jitter needs. What the playback gives each copy (BodyNow in copies.h) is used
// - in its apply: the facing, the locomotion record, the walk cycle's P before its update and its blend after it;
// - in the agent step: the velocity its body moves with (CopyAgentVel); only a big error is closed by a jump;
// - for the host's changes of action: each starts when the playback reaches its moment (Rc4 in copies.h).
#include "npc/copies.h"
#include "partner/ride.h"

// ---- the wire: a header with the sample's time, then whole entries (28 bytes and the blocks their flags name) ----
#pragma pack(push, 1)
struct BodyHdr
{
    NetHdr h;
    uint32_t timeMs;
    uint8_t n, pad[3];
};
// tps: the host's count of this character's teleports (from NetChar's move notice, hands.h). A change means that one
// came just before this sample.
struct BodyEntry
{
    uint64_t id64;
    float pos[3], yaw;
    uint8_t type, seq, flags, tps;
}; // id64 chr+0x54, pos chr+0x70, yaw chr+0x174, type act+0x1A, seq act+0x19
struct BodyNav
{
    float rec[3], head;
}; // rec: nav+0x18 entry velocity, +0x1C desired heading, +0x20 movement heading; head: nav+0x184
struct BodyCyc
{
    float blend[4];
    uint8_t P[BODY_CYCP];
}; // blend: act+0x64 forward, +0x68 lateral, +0x6C incline, +0x70 turn; P: the fields of the P block
// The hands, the stance and the head (hands.h). Sent when something in it changes, with the two samples after that, and
// every 250 ms.
// - hand: 0x80 = a weapon is in the hand (inventory +0x1510), plus its slot (+0x150C); slot 15 = no inventory. The
//   inventory is *(chr+0x1100).
// - w3, w3b, w0, w2: the types of the secondary actions in category 3 (the hands, objects 0 and 1), 0 (noises) and 2
//   (the head).
// - hfl: HF_RAISED the weapon is raised (chr+0x2D7), HF_AIMPT aim holds the aim point (the inventory's +0x50).
// - ctx: the hashes of the 3 animation context layers (chr+0x728), 0 = none.
struct BodyHands
{
    uint8_t hand, w3, hfl, w0, w2, w3b, pad[2];
    uint32_t ctx[3];
    float aim[3];
};
enum : uint8_t
{
    HF_RAISED = 1,
    HF_AIMPT = 2,
    HF_TORCH = 4,
    HF_FIRE = 8
}; // HF_TORCH, HF_FIRE: the partner's torch is on, the partner's flamethrower burns
#pragma pack(pop)
static_assert(sizeof(BodyEntry) == 28 && sizeof(BodyNav) == 16 && sizeof(BodyCyc) == 44 && sizeof(BodyHands) == 32,
    "the body stream's wire sizes");
static inline int BodyEntryLen(uint8_t f)
{
    return (int)sizeof(BodyEntry) + ((f & BF_NAV) ? (int)sizeof(BodyNav) : 0) +
           ((f & BF_CYCLE) ? (int)sizeof(BodyCyc) : 0) + ((f & BF_HANDS) ? (int)sizeof(BodyHands) : 0);
}
#define BODY_PERIOD_MS 30
#define BODY_MAX 64
#define BODY_ENTRY_MAX (28 + 16 + 44 + 32)
#define BODY_OUT_MAX (BODY_MAX * BODY_ENTRY_MAX)
static void RosterNamed(uint64_t id64, bool dead); // roster.h: the host's stream names one that has no copy here
static void HandsSamplePass(long pass);
static void HandsSampleEnd(); // hands.h (all three)
static bool HandsSample(uintptr_t chr, long pass, DWORD now, BodyHands* o, uint8_t* tps);
static bool BrainHunts(uintptr_t chr); // menace.h

// coop.ini relay_body on the host: 1 the stream (the default), 0 none. Without it the client places its copies from the
// records of chars.h alone, which shows what those give by themselves.
static volatile bool g_bodyOn = true;

// ---- the host: sampled on the engine thread (EngineTick), sent by the main loop, a seqlock between them ----
static unsigned char g_bodyOut[BODY_OUT_MAX];
static volatile int g_bodyOutLen = 0;
static volatile uint32_t g_bodyOutMs = 0;
static volatile long g_bodyOutSeq = 0;
static volatile long g_bodySampled = 0, g_bodyEntries = 0, g_bodyFaults = 0, g_bodySentPkt = 0, g_bodySentBytes = 0;
static void BodySampleTick() // engine thread, the host while it captures
{
    static DWORD s_last = 0;
    const DWORD now = GetTickCount();
    if (now - s_last < BODY_PERIOD_MS) return;
    s_last = now;
    uintptr_t m = 0, cm = 0, arr = 0;
    uint32_t n = 0;
    if (!SafeRead(g_base + RVA_MAIN, &m) || !m || !SafeRead(m + OFF_MAIN_CHRMGR, &cm) || !cm ||
        !SafeRead(cm + OFF_CHRMGR_NPCS, &arr) || !arr || !SafeCopy(cm + OFF_CHRMGR_NPCCOUNT, &n, 4))
        return;
    if (n > 256) n = 256;
    static long s_pass = 0;
    s_pass++;
    HandsSamplePass(s_pass); // the teleports since the last pass
    InterlockedIncrement(&g_bodyOutSeq); // odd: being written
    int len = 0, k = 0;
    for (uint32_t i = 0; i < n && k < BODY_MAX && len + BODY_ENTRY_MAX <= BODY_OUT_MAX; i++)
    {
        uintptr_t chr = 0;
        if (!SafeRead(arr + i * 4, &chr) || !chr || ChrClass(chr) <= 0) continue;
        BodyEntry e;
        BodyNav nv;
        BodyCyc cy;
        BodyHands hb;
        memset(&e, 0, sizeof(e));
        __try
        {
            // Only a character that the game replicates: one with a NetChar at the bottom of its controller stack (the
            // test of CapKeyframe).
            if (*reinterpret_cast<const uint32_t*>(chr + OFF_CTRL_COUNT) < 1) continue;
            const uintptr_t nc = *reinterpret_cast<const uintptr_t*>(chr + OFF_CTRL_SLOT0);
            if (nc < 0x10000 || *reinterpret_cast<const uintptr_t*>(nc) != g_base + RVA_VT_NETCHAR ||
                *reinterpret_cast<const uintptr_t*>(nc + 8) != chr)
                continue;
            memcpy(&e.id64, reinterpret_cast<const void*>(chr + OFF_CHR_LEVELHANDLE), 8);
            memcpy(e.pos, reinterpret_cast<const void*>(chr + OFF_CHR_POS), 12);
            e.yaw = *reinterpret_cast<const float*>(chr + OFF_CHR_YAW);
            if (const uintptr_t act = *reinterpret_cast<const uintptr_t*>(chr + OFF_CHR_ACTION))
            {
                e.type = *reinterpret_cast<const uint8_t*>(act + 0x1A);
                e.seq = *reinterpret_cast<const uint8_t*>(act + 0x19);
                if (e.type == 55 || e.type == 56 || e.type == 57 || e.type == 59)
                {
                    const uintptr_t nav = *reinterpret_cast<const uintptr_t*>(chr + OFF_CHR_NAV);
                    if (nav >= 0x10000)
                    {
                        memcpy(nv.rec, reinterpret_cast<const void*>(nav + 0x18), 12);
                        nv.head = *reinterpret_cast<const float*>(nav + 0x184);
                        e.flags |= BF_NAV;
                    }
                }
                if (*reinterpret_cast<const uintptr_t*>(act) == g_base + RVA_VT_LOCO_CYCLE)
                {
                    const uint8_t* P = *reinterpret_cast<const uint8_t* const*>(act + 0x10);
                    if (P && P[0] == BODY_CYCP + 4)
                    {
                        memcpy(cy.blend, reinterpret_cast<const void*>(act + 0x64), 16);
                        memcpy(cy.P, P + 4, BODY_CYCP);
                        e.flags |= BF_CYCLE;
                    }
                }
            }
            if (*reinterpret_cast<const uint8_t*>(chr + 0x2DA)) e.flags |= BF_BACKSTAGE;
            if (ChrClass(chr) == 1 && BrainHunts(chr)) e.flags |= BF_HUNT; // the Alien is after someone (menace.h)
            if (*reinterpret_cast<const uint32_t*>(chr + 0x320 + 0xC) == 4)
                e.flags |= BF_DEAD; // the health component's state: dead
            if (HandsSample(chr, s_pass, now, &hb, &e.tps))
                e.flags |= BF_HANDS; // its hands, stance and head, and its teleports
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            InterlockedIncrement(&g_bodyFaults);
            continue;
        }
        memcpy(g_bodyOut + len, &e, sizeof(e));
        len += sizeof(e);
        if (e.flags & BF_NAV)
        {
            memcpy(g_bodyOut + len, &nv, sizeof(nv));
            len += sizeof(nv);
        }
        if (e.flags & BF_CYCLE)
        {
            memcpy(g_bodyOut + len, &cy, sizeof(cy));
            len += sizeof(cy);
        }
        if (e.flags & BF_HANDS)
        {
            memcpy(g_bodyOut + len, &hb, sizeof(hb));
            len += sizeof(hb);
        }
        k++;
    }
    HandsSampleEnd(); // publishes the weapons in their hands (weapons.h)
    g_bodyOutLen = len;
    g_bodyOutMs = NowMs();
    MemoryBarrier();
    InterlockedIncrement(&g_bodyOutSeq); // even: complete
    InterlockedIncrement(&g_bodySampled);
    InterlockedExchangeAdd(&g_bodyEntries, k);
}
static void BodySend() // main loop, host, every pass: sends the newest set of samples once, in packets of whole entries
{
    static long s_sent = 0;
    static unsigned char s[BODY_OUT_MAX];
    const long v0 = g_bodyOutSeq;
    if ((v0 & 1) || v0 == s_sent) return;
    MemoryBarrier();
    int len = g_bodyOutLen;
    const uint32_t ms = g_bodyOutMs;
    if (len < 0 || len > BODY_OUT_MAX) len = 0;
    memcpy(s, g_bodyOut, (size_t)len);
    MemoryBarrier();
    if (g_bodyOutSeq != v0) return; // written meanwhile: the next pass takes the newer one
    s_sent = v0;
    unsigned char buf[1200];
    int o = (int)sizeof(BodyHdr), cnt = 0;
    auto flush = [&]() {
        if (!cnt) return;
        BodyHdr hd;
        memset(&hd, 0, sizeof(hd));
        NetHeader(hd.h, NK_BODY);
        hd.timeMs = ms;
        hd.n = (uint8_t)cnt;
        memcpy(buf, &hd, sizeof(hd));
        if (cooplink::SendNow(buf, o))
        {
            InterlockedIncrement(&g_bodySentPkt);
            InterlockedExchangeAdd(&g_bodySentBytes, o);
        }
        o = (int)sizeof(BodyHdr);
        cnt = 0;
    };
    for (int p = 0; p + (int)sizeof(BodyEntry) <= len;)
    {
        const int el = BodyEntryLen(reinterpret_cast<const BodyEntry*>(s + p)->flags);
        if (p + el > len) break;
        if (o + el > (int)sizeof(buf) || cnt == 255) flush();
        memcpy(buf + o, s + p, (size_t)el);
        o += el;
        cnt++;
        p += el;
    }
    flush();
    if (!len)
    {
        // Nobody to report: this is sent too, five times a second. Otherwise the client couldn't tell "nobody" from "no
        // stream" (roster.h).
        static DWORD s_none = 0;
        const DWORD now = GetTickCount();
        if (now - s_none < 200) return;
        s_none = now;
        BodyHdr hd;
        memset(&hd, 0, sizeof(hd));
        NetHeader(hd.h, NK_BODY);
        hd.timeMs = ms;
        cooplink::SendNow(&hd, (int)sizeof(hd));
    }
}

// The clock of a stream. Its offset is the smallest delay seen in the last 2 s, so a late packet never moves it. The
// playback delay covers the spread of the gaps between packets, the spread of their delays, and a held peak of the
// delay.
struct StreamClock
{
    double senderT = 0.0, lastRecv = 0.0, winT0 = 0.0, off = 0.0, win[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    uint32_t lastMs = 0;
    int winCur = 0;
    bool have = false;
    long resets = 0;
    float gapMs = 33.0f, gapDevMs = 10.0f, netDevMs = 5.0f, netPeakMs = 0.0f;
    double peakT = 0.0;
    int Stamp(uint32_t ms, double recv)
    { // returns -1 older than the last (dropped), 0 the same instant, 1 a new one, 2 the timeline restarts
        const int32_t dms = (int32_t)(ms - lastMs);
        const bool reset = !have || recv - lastRecv > 2.0 || dms < -2000 || dms > 2000;
        if (!reset && dms < 0) return -1;
        lastMs = ms;
        lastRecv = recv;
        if (reset)
        {
            senderT = 0.0;
            resets++;
            for (int k = 0; k < 8; k++) win[k] = recv;
            winT0 = recv;
            winCur = 0;
            off = recv;
            have = true;
            netPeakMs = 0.0f;
            peakT = recv;
            return 2;
        }
        if (dms > 0)
        {
            senderT += dms / 1000.0;
            const float d = (float)dms, dev = fabsf(d - gapMs);
            gapMs += (d - gapMs) * 0.1f;
            gapDevMs += (dev - gapDevMs) * 0.1f;
        }
        const double o = recv - senderT;
        if (dms > 0)
        {
            float nd = (float)((o - off) * 1000.0);
            if (nd < 0.0f) nd = 0.0f;
            if (nd > 500.0f) nd = 500.0f;
            netDevMs += (nd - netDevMs) * 0.1f;
            float pk = netPeakMs - (float)((recv - peakT) * 20.0);
            if (pk < 0.0f) pk = 0.0f; // a held peak, falling by 20 ms a second
            netPeakMs = nd > pk ? nd : pk;
            peakT = recv;
        }
        while (recv - winT0 >= 0.25)
        {
            winT0 += 0.25;
            winCur = (winCur + 1) & 7;
            win[winCur] = 1e9;
        }
        if (o < win[winCur]) win[winCur] = o;
        double mn = win[0];
        for (int k = 1; k < 8; k++)
            if (win[k] < mn) mn = win[k];
        off = mn;
        return dms > 0 ? 1 : 0;
    }
    float DelayTargetMs(float boostMs) const
    {
        float t = 1.2f * gapMs + 2.0f * gapDevMs + 2.0f * netDevMs + 10.0f;
        const float pk = netPeakMs + gapMs + 5.0f;
        if (pk > t) t = pk;
        t += boostMs;
        return t < 45.0f ? 45.0f : (t > 350.0f ? 350.0f : t);
    }
};
struct StreamPlayback
{ // the engine thread's side: the offset in use follows the estimate; the delay rises fast and falls slowly
    double use = 0.0, prevNow = 0.0, boostT = 0.0;
    bool have = false;
    long resetsSeen = -1;
    float boostMs = 0.0f;
    double Instant(double now, const StreamClock& c, float& delayMs, bool starvedLast)
    {
        const double fdt = now - prevNow;
        prevNow = now;
        const double d = c.off - use;
        const bool step = fdt > 0.0 && fdt <= 0.5;
        if (!have || c.resets != resetsSeen || !step || d > 1.0 || d < -1.0)
        {
            use = c.off;
            have = true;
            resetsSeen = c.resets;
        }
        else
        {
            const double lim = fdt * (fabs(d) > 0.05 ? 0.15 : 0.05);
            use += d > lim ? lim : (d < -lim ? -lim : d);
        }
        if (step)
        {
            boostMs -= (float)(fdt * 10.0);
            if (boostMs < 0.0f) boostMs = 0.0f;
        }
        if (starvedLast && now - boostT > 0.25)
        {
            boostMs += c.gapMs;
            if (boostMs > 150.0f) boostMs = 150.0f;
            boostT = now;
        } // it ran dry: a little more delay
        const float target = c.DelayTargetMs(boostMs), dl = target - delayMs;
        const float up = step ? (float)(fdt * 1000.0 * 0.20) : 0.0f, down = step ? (float)(fdt * 1000.0 * 0.05) : 0.0f;
        delayMs += dl > up ? up : (dl < -down ? -down : dl);
        return now - use - delayMs / 1000.0;
    }
};

// ---- the client: each copy's last samples (filed under g_bodyCs, which the engine thread never waits for) ----
#define BODY_RING 16
struct BodyRing
{
    BodySnap s[BODY_RING];
    int head, count;
    long gen;
};
static BodyRing g_bring[COPY_MAX];
static StreamClock g_bodyClk;
static CRITICAL_SECTION g_bodyCs;
static volatile long g_bodyCsReady = 0;
static volatile long g_bodyRecvPkt = 0, g_bodyRecvEnt = 0, g_bodyNoCopy = 0, g_bodyStale = 0, g_bodyBad = 0,
                     g_bodyBusy = 0, g_bodyStarved = 0, g_bodyResets = 0;
static volatile float g_bodyDelayMs = 0.0f;
static void BodyInit()
{
    if (!g_bodyCsReady)
    {
        InitializeCriticalSection(&g_bodyCs);
        MemoryBarrier();
        g_bodyCsReady = 1;
    }
}
static DWORD g_bodyRecvMs = 0; // when a packet of the stream last came (main loop)
static void BodyOnPacket(const unsigned char* p, int n) // main loop, client
{
    if (!g_bodyCsReady || g_isHost || !g_copiesOn || g_charsMode != 2) return;
    if (n < (int)sizeof(BodyHdr))
    {
        InterlockedIncrement(&g_bodyBad);
        return;
    }
    BodyHdr hd;
    memcpy(&hd, p, sizeof(hd));
    InterlockedIncrement(&g_bodyRecvPkt);
    g_bodyRecvMs = GetTickCount() | 1;
    EnterCriticalSection(&g_bodyCs);
    const int st = g_bodyClk.Stamp(hd.timeMs, NowSec());
    if (st == 2)
    {
        for (BodyRing& r : g_bring) r.count = 0;
        InterlockedIncrement(&g_bodyResets);
    } // a new timeline: the old samples don't belong to it
    if (st < 0)
        InterlockedIncrement(&g_bodyStale);
    else
    {
        const double t = g_bodyClk.senderT;
        const DWORD now = GetTickCount();
        int o = (int)sizeof(BodyHdr);
        for (int k = 0; k < hd.n && o + (int)sizeof(BodyEntry) <= n; k++)
        {
            BodyEntry e;
            memcpy(&e, p + o, sizeof(e));
            const int el = BodyEntryLen(e.flags);
            if (o + el > n)
            {
                InterlockedIncrement(&g_bodyBad);
                break;
            }
            BodyNav nv;
            BodyCyc cy;
            BodyHands hb;
            memset(&nv, 0, sizeof(nv));
            memset(&cy, 0, sizeof(cy));
            memset(&hb, 0, sizeof(hb));
            int q = o + (int)sizeof(e);
            if (e.flags & BF_NAV)
            {
                memcpy(&nv, p + q, sizeof(nv));
                q += (int)sizeof(nv);
            }
            if (e.flags & BF_CYCLE)
            {
                memcpy(&cy, p + q, sizeof(cy));
                q += (int)sizeof(cy);
            }
            if (e.flags & BF_HANDS) memcpy(&hb, p + q, sizeof(hb));
            o += el;
            e.flags &= (uint8_t)~(BF_SNAP | BF_DEEP); // marks that only the client sets
            if ((e.flags & BF_HANDS) && !BodyFinite(hb.aim, 3, 1e5f))
            {
                hb.hfl &= (uint8_t)~HF_AIMPT;
                memset(hb.aim, 0, sizeof(hb.aim));
            }
            if (!BodyFinite(e.pos, 3, 1e5f) || !BodyFinite(&e.yaw, 1, 1000.0f))
            {
                InterlockedIncrement(&g_bodyBad);
                continue;
            }
            if ((e.flags & BF_NAV) && !(BodyFinite(nv.rec, 3, 1e4f) && BodyFinite(&nv.head, 1, 1000.0f)))
                e.flags &= (uint8_t)~BF_NAV;
            if ((e.flags & BF_CYCLE) && !BodyFinite(cy.blend, 4, 1e4f)) e.flags &= (uint8_t)~BF_CYCLE;
            const int i = CopyByHandle(e.id64);
            if (i < 0)
            {
                InterlockedIncrement(&g_bodyNoCopy);
                RosterNamed(e.id64, (e.flags & BF_DEAD) != 0);
                continue;
            } // copies are made from the host's action records only
            g_copy[i].lastRecMs = now;
            BodyRing& r = g_bring[i];
            if (r.gen != g_copy[i].gen)
            {
                r.gen = g_copy[i].gen;
                r.head = 0;
                r.count = 0;
            }
            if (r.count && r.s[(r.head + BODY_RING - 1) % BODY_RING].t >= t) continue; // this instant is in already
            const BodySnap* pv = r.count ? &r.s[(r.head + BODY_RING - 1) % BODY_RING] : nullptr;
            BodySnap& s = r.s[r.head];
            s.t = t;
            memcpy(s.pos, e.pos, 12);
            s.yaw = e.yaw;
            memcpy(s.nav, &nv, 16);
            memcpy(s.blend, cy.blend, 16);
            memcpy(s.P, cy.P, BODY_CYCP);
            s.type = e.type;
            s.seq = e.seq;
            s.flags = e.flags;
            s.tps = e.tps; // seq: for a host action that was replaced here (Rc4 in copies.h)
            if (pv && pv->tps != e.tps) s.flags |= BF_SNAP; // the host teleported it since the last sample
            if (e.flags & BF_HANDS)
            { // its hands, stance and head, or the last sample's, carried over
                s.hand = hb.hand;
                s.w3 = hb.w3;
                s.hfl = hb.hfl;
                s.w0 = hb.w0;
                s.w2 = hb.w2;
                s.w3b = hb.w3b;
                memcpy(s.ctx, hb.ctx, 12);
                memcpy(s.aim, hb.aim, 12);
            }
            else if (pv && (pv->flags & BF_HANDS))
            {
                s.hand = pv->hand;
                s.w3 = pv->w3;
                s.hfl = pv->hfl;
                s.w0 = pv->w0;
                s.w2 = pv->w2;
                s.w3b = pv->w3b;
                memcpy(s.ctx, pv->ctx, 12);
                memcpy(s.aim, pv->aim, 12);
                s.flags |= BF_HANDS;
            }
            r.head = (r.head + 1) % BODY_RING;
            if (r.count < BODY_RING) r.count++;
            InterlockedIncrement(&g_bodyRecvEnt);
        }
    }
    LeaveCriticalSection(&g_bodyCs);
}
static inline float WrapPi(float a)
{
    return remainderf(a, 6.2831853f);
}
static inline float LerpAngle(float a, float b, float u)
{
    return WrapPi(a + remainderf(b - a, 6.2831853f) * u);
} // the short way round
// The sample at the time t on the host's timeline: interpolated between the two around it, or carried a moment past the
// newest.
static bool BodyAt(const BodySnap* s, int n, double t, BodySnap* out, bool* starved)
{
    *starved = false;
    if (n <= 0 || t - s[n - 1].t > 2.0)
        return false; // nothing for 2 s: the host has stopped sampling it, and there is no place to steer to
    const BodySnap* a = &s[0];
    const BodySnap* b = a;
    float u = 0.0f, fade = 1.0f;
    if (t >= s[n - 1].t)
    {
        b = &s[n - 1];
        a = n >= 2 ? &s[n - 2] : b;
        double ex = t - b->t;
        const double coast = (b->flags & BF_CYCLE) ? 0.25 : 0.1;
        // Past this time the place stands, so the speed fades out too, over a quarter of a second. Otherwise a body
        // that moves by it would run on ahead of the place through a hole in the stream, and then back.
        if (ex > coast)
        {
            const double over = ex - coast;
            fade = over < 0.25 ? (float)(1.0 - over / 0.25) : 0.0f;
            ex = coast;
            *starved = true;
        }
        const double seg = b->t - a->t;
        const float sdx = b->pos[0] - a->pos[0], sdz = b->pos[2] - a->pos[2], sd = sqrtf(sdx * sdx + sdz * sdz);
        if ((seg > 0.002 && sd > 10.0 * seg) || (b->flags & BF_SNAP))
            ex = 0.0; // the last step was a jump, or a teleport of the host's: it stays there
        else if (seg > 0.002 && sd > 0.001f && sd * ex > 0.5 * seg)
            ex = 0.5 * seg / sd; // at most 0.5 m past the newest
        u = seg > 0.002 ? (float)(1.0 + ex / seg) : 1.0f;
    }
    else if (t > s[0].t)
    {
        int i = n - 2;
        while (i > 0 && s[i].t > t) i--;
        a = &s[i];
        b = &s[i + 1];
        const double seg = b->t - a->t;
        u = seg > 1e-6 ? (float)((t - a->t) / seg) : 1.0f;
    }
    const float dx = b->pos[0] - a->pos[0], dy = b->pos[1] - a->pos[1], dz = b->pos[2] - a->pos[2];
    const bool warp = dx * dx + dy * dy + dz * dz > 25.0f || (b->flags & BF_SNAP);
    if (warp) u = u < 0.5f ? 0.0f : 1.0f; // more than 5 m in one step, or the host's own teleport: not a walk
    // The nearer sample's type, flags and P. A P block can't be blended, because some of its fields aren't numbers.
    *out = u < 0.5f ? *a : *b;
    out->t = t;
    { // the step's ground speed, velocity and turn rate; the partner's walk is computed from them
        const double seg = b->t - a->t;
        const bool mv = !warp && seg > 0.002;
        const float per = mv ? fade / (float)seg : 0.0f;
        out->spd = sqrtf(dx * dx + dz * dz) * per;
        out->vel[0] = dx * per;
        out->vel[1] = dz * per;
        out->vy = dy * per;
        out->yawRate = remainderf(b->yaw - a->yaw, 6.2831853f) * per;
    }
    out->pos[0] = a->pos[0] + dx * u;
    out->pos[1] = a->pos[1] + dy * u;
    out->pos[2] = a->pos[2] + dz * u;
    const float uc = u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u);
    out->yaw = LerpAngle(a->yaw, b->yaw, uc);
    if ((a->flags & BF_NAV) && (b->flags & BF_NAV))
    {
        out->nav[0] = a->nav[0] + (b->nav[0] - a->nav[0]) * uc;
        for (int k = 1; k < 4; k++) out->nav[k] = LerpAngle(a->nav[k], b->nav[k], uc);
    }
    if ((a->flags & BF_CYCLE) && (b->flags & BF_CYCLE))
        for (int k = 0; k < 4; k++) out->blend[k] = a->blend[k] + (b->blend[k] - a->blend[k]) * uc;
    if ((a->flags & b->flags & BF_HANDS) && (a->hfl & b->hfl & HF_AIMPT) && !warp) // its aim point, between the two
        for (int k = 0; k < 3; k++) out->aim[k] = a->aim[k] + (b->aim[k] - a->aim[k]) * uc;
    return true;
}
// Engine thread (EngineTick), client: each copy's sample at this frame's moment of the playback.
static void BodyPlaybackTick()
{
    if (!g_bodyCsReady) return;
    if (!TryEnterCriticalSection(&g_bodyCs))
    {
        InterlockedIncrement(&g_bodyBusy);
        return;
    } // a packet is being filed: the last frame's samples stay
    static StreamPlayback s_pb;
    static float s_delay = 100.0f;
    static bool s_starvedLast = false;
    if (g_bodyClk.have)
    {
        const double now = NowSec();
        const double tPlay = s_pb.Instant(now, g_bodyClk, s_delay, s_starvedLast);
        // The stream has run dry when the moment shown is past its newest sample. This asks about the stream, not about
        // one character: an NPC that the host has stopped sampling must not push up the delay for all. And it counts
        // only while some copy is played from it, because a host without NPCs sends no samples.
        bool anyLive = false;
        for (int i = 0; i < COPY_NPCS; i++)
        { // the partner's body has its own stream (partner.h)
            BodyNow& o = g_bnow[i];
            const BodyRing& r = g_bring[i];
            const uintptr_t chr = g_copy[i].chr;
            const long gen = g_copy[i].gen;
            const int n = r.count;
            const bool live = chr && r.gen == gen && n > 0;
            if (!live && !o.valid) continue;
            static BodySnap ord[BODY_RING];
            BodySnap cur;
            bool starved = false, ok = false;
            if (live)
            {
                for (int k = 0; k < n; k++) ord[k] = r.s[(r.head - n + k + 2 * BODY_RING) % BODY_RING];
                ok = BodyAt(ord, n, tPlay, &cur, &starved);
            }
            if (ok)
            {
                anyLive = true;
                RideBodyY(i, gen, &cur);
            } // its height, on this player's moving floor (ride.h)
            InterlockedIncrement(&o.ver); // odd
            o.valid = ok;
            o.gen = gen;
            if (ok) o.s = cur;
            MemoryBarrier();
            InterlockedIncrement(&o.ver); // even
        }
        InterlockedIncrement(&g_bclkVer);
        g_bclkHave = true;
        g_bclkLastMs = g_bodyClk.lastMs;
        g_bclkSenderT = g_bodyClk.senderT;
        g_bPlayT = tPlay;
        g_bPlayAt = now;
        MemoryBarrier();
        InterlockedIncrement(&g_bclkVer);
        g_bodyDelayMs = s_delay;
        const bool starvedNow = anyLive && tPlay > g_bodyClk.senderT + 0.005;
        if (starvedNow) InterlockedIncrement(&g_bodyStarved);
        s_starvedLast = starvedNow;
    }
    LeaveCriticalSection(&g_bodyCs);
}
// Main loop: the stream has stopped (the host or this machine left the level), and nothing of it is played on.
static void BodyClear()
{
    if (!g_bodyCsReady) return;
    EnterCriticalSection(&g_bodyCs);
    for (BodyRing& r : g_bring) r.count = 0;
    const long resets = g_bodyClk.resets;
    g_bodyClk = StreamClock();
    g_bodyClk.resets = resets; // kept, so that the playback sees the next stream as a new timeline
    InterlockedIncrement(&g_bclkVer);
    g_bclkHave = false;
    MemoryBarrier();
    InterlockedIncrement(&g_bclkVer);
    for (int i = 0; i < COPY_NPCS; i++)
    {
        BodyNow& o = g_bnow[i];
        InterlockedIncrement(&o.ver);
        o.valid = false;
        MemoryBarrier();
        InterlockedIncrement(&o.ver);
    }
    LeaveCriticalSection(&g_bodyCs);
}

// ---- the velocity a body moves with ----
// The agent step hands its velocity to VA 0xB85160, __thiscall(agent component = *(slot+0xC), const hkVector4*
// velocity, float dt) ret 8, in the call at VA 0x7FFB77. The body, the place chr+0x70, the collisions and the
// navigation agent all follow it. The hook changes it for that call only: the return address tells it from the agent
// teleport's call with zero velocity.
#define RVA_AGENT_VEL 0x785160
#define RVA_AGENT_VEL_RET 0x3FFB7C // VA 0x7FFB7C: the agent step's call returns here
typedef void(__fastcall* tAgentVel)(void* comp, void* edx, const float* vel, float dt);
static tAgentVel oAgentVel = nullptr;
static volatile long g_steerCalls = 0;
// The partner's body moves at the partner's own velocity (partner.h), in place of the engine's, which is the root
// motion of its walk.
static bool PartnerAgentVel(uintptr_t chr, const float* bodyPos, const float* vel, float* out);
static volatile uintptr_t g_herDead = 0;
static volatile bool g_herDeadHid = false;
// g_herDead: the partner's body that died (HerDeathStep in health.h). g_herDeadHid: it died in a hiding place.
// g_herDeaths: a number for each death. g_herKept: bodies held in place.
static volatile long g_herDeaths = 0, g_herKept = 0;
static bool HerCorpseVel(uintptr_t chr, const float* bodyPos, float* out);
// The velocity of a copy. A walking one moves at the host's own velocity plus a correction, in place of its walk's root
// motion across the ground (its legs run on the host's inputs, so they still fit); on its own walk it would fall 1.0 to
// 2.5 m behind a running one. A standing copy gets a small pull towards the host's place, and so does one in the host's
// clip that the clip has left off its place. Nothing is changed for what the engine places here: its grab of this
// player, a scene, a death.
static volatile long g_cpVelRepl = 0, g_cpVelPull = 0;
static bool CopyAgentVel(const RelayCtrl& rc, uintptr_t chr, const BodySnap& s, const float* p, const float* vel,
    float* out) // every copy and frame, inside hAgentVel's __try
{
    const uintptr_t act = *reinterpret_cast<const uintptr_t*>(chr + OFF_CHR_ACTION);
    if (!act || rc.grabLocal || ChrDead(chr) || *reinterpret_cast<const uint8_t*>(chr + 0x2DA)) return false;
    const uint8_t aty = *reinterpret_cast<const uint8_t*>(act + 0x1A);
    if (MeleeOn() && PairType(aty)) return false; // a grab of someone else here: the pair places its two
    const float ex = s.pos[0] - p[0], ez = s.pos[2] - p[2], e = sqrtf(ex * ex + ez * ez);
    if (!(e < 50.0f)) return false;
    const bool ours =
        rc.startedOk && aty == rc.startedType && *reinterpret_cast<const uint8_t*>(act + 0x19) == rc.mySeq;
    float gain, cap, vx = vel[0], vz = vel[2];
    if (aty == 18)
    {
        if (!ours || e < 0.10f) return false;
        gain = 1.5f;
        cap = 0.8f;
    } // a scene of this machine's own places the character itself
    else if ((s.flags & BF_CYCLE) || s.spd > 0.25f || (ours && (aty == 55 || aty == 56 || aty == 59 || aty == 39)))
    { // walking, on the host or here
        vx = s.vel[0];
        vz = s.vel[1];
        gain = 3.0f;
        cap = 2.5f;
        InterlockedIncrement(&g_cpVelRepl);
    }
    else
    {
        if (e < 0.04f) return false;
        gain = 2.5f;
        cap = 0.5f;
    } // standing
    float cx = ex * gain, cz = ez * gain;
    const float cl = sqrtf(cx * cx + cz * cz);
    if (cl > cap)
    {
        cx *= cap / cl;
        cz *= cap / cl;
    }
    out[0] = vx + cx;
    out[1] = vel[1];
    out[2] = vz + cz;
    out[3] = vel[3];
    InterlockedIncrement(&g_cpVelPull);
    return true;
}
// The agent step's thread, every character and frame: reads and a few floats only.
static void __fastcall hAgentVel(void* comp, void* edx, const float* vel, float dt)
{
    __declspec(align(16)) float v2[4];
    bool use = false;
    if ((g_copyAny || g_herDead) && g_base &&
        reinterpret_cast<uintptr_t>(_ReturnAddress()) == g_base + RVA_AGENT_VEL_RET)
    {
        __try
        {
            const uintptr_t c = reinterpret_cast<uintptr_t>(comp);
            uintptr_t chr = 0;
            for (int s = 0; s < 18 && !chr; s++)
            {
                const uintptr_t sl = g_base + RVA_AGENT_ARRAY + s * 0xB0;
                if (*reinterpret_cast<uintptr_t*>(sl + 0xC) == c) chr = *reinterpret_cast<uintptr_t*>(sl);
            }
            const int i = chr ? CopyIndex(chr) : -1;
            BodyNow bn;
            if (chr && chr == g_herDead &&
                HerCorpseVel(chr, reinterpret_cast<const float*>(*reinterpret_cast<uintptr_t*>(c + 0x10) + 0x120), v2))
                use = true; // the partner's dead body is held where it lies
            else if (i == COPY_PARTNER)
                use = PartnerAgentVel(
                    chr, reinterpret_cast<const float*>(*reinterpret_cast<uintptr_t*>(c + 0x10) + 0x120), vel, v2);
            else if (i >= 0 && g_rc[i].state == 1 && BodyNowRead(i, &bn) && bn.gen == g_copy[i].gen &&
                     !(bn.s.flags & BF_BACKSTAGE))
                use = CopyAgentVel(g_rc[i], chr, bn.s,
                    reinterpret_cast<const float*>(*reinterpret_cast<uintptr_t*>(c + 0x10) + 0x120), vel, v2);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            use = false;
        }
    }
    if (use)
    {
        InterlockedIncrement(&g_steerCalls);
        oAgentVel(comp, edx, v2, dt);
    }
    else
        oAgentVel(comp, edx, vel, dt);
}
// The hook on the agent step's velocity, which steers the copies and the partner's body.
static bool InstallBodyHooks(GameBase base)
{
    static const unsigned char pVel[] = {
        0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0xF3, 0x0F}; // push ebp; mov ebp,esp; and esp,-16; movss ...
    unsigned char site[5] = {0xE8, 0, 0, 0, 0}; // the agent step's call, E8 rel32: relative, so the same at any base
    const int32_t rel = (int32_t)((base + RVA_AGENT_VEL) - (base + RVA_AGENT_VEL_RET));
    memcpy(site + 1, &rel, 4);
    const uintptr_t av = base + RVA_AGENT_VEL;
    BodyInit();
    if (!BytesAt(base + RVA_AGENT_VEL_RET - 5, site, 5) || !BytesAt(av, pVel, sizeof(pVel))) return false;
    if (MH_CreateHook(reinterpret_cast<LPVOID>(av), reinterpret_cast<LPVOID>(&hAgentVel),
            reinterpret_cast<LPVOID*>(&oAgentVel)) != MH_OK)
        return false;
    return MH_EnableHook(reinterpret_cast<LPVOID>(av)) == MH_OK;
}
