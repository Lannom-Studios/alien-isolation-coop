#pragma once
// A probe for the log: do the host's NPCs notice the partner's body? It only reads: two counting hooks, and a snapshot
// every 10 s on the host. coop.ini senses_probe = 0 (the host's) turns it off.
//
// How the engine lets an NPC notice a target:
// - The record: every frame the sense system (VA 0x72AC00) goes through every player and every NPC. Each one that is
//   hostile to the owner (VA 0x77A800: the alliance matrix, one u32 for each alliance, a bit for the target's
//   chr+0x2E4) and passes the target filter (VA 0x78B380) gets a record of 0x49C bytes in the owner's list. The filter
//   wants the target's command manager (chr+0x2CD0) active (chr+0x2CF4, set by the character's activation, VA 0x7CF2E0
//   -> 0x67B680) and not in state 9 with chr+0x2F90 == 3. Sight, sound and damage all add to that record. Without it
//   the NPC doesn't react at all.
// - The rays: the visibility manager (VA 0x725330) casts rays from the owner's eye to points of the target (VA
//   0x7CAEF0: four for the class PLAYER) and answers through an object for each target (vtable VA 0x12EDA18), slot 5
//   "seen" or slot 6 "not seen". The answer sets the record's +0x474: how much was seen, or 0.
// - The sight update (VA 0x731BE0) adds the visual stimulus only while +0x474 isn't 0.
#include "core/base.h"
#include "npc/chars.h" // g_localChr, the character manager's list of NPCs
#include "partner/partner.h" // g_partnerChr: the partner's body

#define RVA_VIS_SEEN 0x31F620 // VA 0x71F620 __thiscall(vis, Character* npc, u32, u32, bool, float priority) ret 0x14
#define RVA_VIS_HIDDEN 0x31F820 // VA 0x71F820 __thiscall(vis, Character* npc, float priority) ret 8
#define OFF_MAIN_ALLIANCE 0x34 // Main+0x34: the alliance matrix
#define OFF_VIS_TARGET 0x70 // The target of a visibility object
#define OFF_CHR_SENSE 0x34D4 // *(chr+0x34D4): the sense system; +0xC its records (a node: +0 the record, +8 the next)
#define OFF_CHR_AIMS 0x34A8 // *(chr+0x34A8): the targeting (+0x10: the current target's record)
#define OFF_REC_TARGET 0x42C
#define OFF_REC_SEEN 0x474 // How much of the target the rays saw (0: not seen)

static volatile bool g_snOn = true; // coop.ini senses_probe (the host's)
static volatile int g_snHooks = 0; // Bit 0: "seen", bit 1: "not seen"
static volatile long g_snSeenHer = 0, g_snHidHer = 0, g_snSeenPl = 0, g_snHidPl = 0, g_snSeenOther = 0,
                     g_snHidOther = 0;
static volatile long g_snHerA = 0, g_snHerB = 0; // The two counts of the last "seen" answer for the partner's body
typedef void(__fastcall* tVisSeen)(
    void* vis, void* edx, uintptr_t npc, uint32_t a, uint32_t b, uint32_t flag, float pri);
typedef void(__fastcall* tVisHidden)(void* vis, void* edx, uintptr_t npc, float pri);
static tVisSeen oVisSeen = nullptr;
static tVisHidden oVisHidden = nullptr;
static inline uintptr_t VisTarget(void* vis)
{
    uintptr_t t = 0;
    return SafeRead(reinterpret_cast<uintptr_t>(vis) + OFF_VIS_TARGET, &t) ? t : 0;
}
// The AI's thread: only counters
static void __fastcall hVisSeen(void* vis, void* edx, uintptr_t npc, uint32_t a, uint32_t b, uint32_t flag, float pri)
{
    const uintptr_t t = VisTarget(vis);
    oVisSeen(vis, edx, npc, a, b, flag, pri);
    if (!t) return;
    if (t == g_partnerChr)
    {
        InterlockedIncrement(&g_snSeenHer);
        InterlockedExchange(&g_snHerA, (long)a);
        InterlockedExchange(&g_snHerB, (long)b);
    }
    else if (t == g_localChr)
        InterlockedIncrement(&g_snSeenPl);
    else
        InterlockedIncrement(&g_snSeenOther);
}
static void __fastcall hVisHidden(void* vis, void* edx, uintptr_t npc, float pri)
{
    const uintptr_t t = VisTarget(vis);
    oVisHidden(vis, edx, npc, pri);
    if (!t) return;
    if (t == g_partnerChr)
        InterlockedIncrement(&g_snHidHer);
    else if (t == g_localChr)
        InterlockedIncrement(&g_snHidPl);
    else
        InterlockedIncrement(&g_snHidOther);
}
static int InstallSensesHooks(GameBase base)
{
    static const unsigned char s0[] = {0x6A, 0xFF, 0x64, 0xA1, 0x00, 0x00, 0x00, 0x00}; // push -1; mov eax, fs:[0]
    static const unsigned char h0[] = {0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x6A, 0xFF}; // mov eax, fs:[0]; push -1
    const uintptr_t s = base + RVA_VIS_SEEN, h = base + RVA_VIS_HIDDEN;
    int r = 0;
    if (BytesAt(s, s0, 8) &&
        MH_CreateHook(reinterpret_cast<LPVOID>(s), reinterpret_cast<LPVOID>(&hVisSeen),
            reinterpret_cast<LPVOID*>(&oVisSeen)) == MH_OK &&
        MH_EnableHook(reinterpret_cast<LPVOID>(s)) == MH_OK)
        r |= 1;
    if (BytesAt(h, h0, 8) &&
        MH_CreateHook(reinterpret_cast<LPVOID>(h), reinterpret_cast<LPVOID>(&hVisHidden),
            reinterpret_cast<LPVOID*>(&oVisHidden)) == MH_OK &&
        MH_EnableHook(reinterpret_cast<LPVOID>(h)) == MH_OK)
        r |= 2;
    g_snHooks = r;
    return r;
}

// ---- the snapshot: from the engine thread to the main loop ----
struct SnNpc
{
    uint32_t h0;
    uint8_t cls, al, hostHer, hostPl, recHer, recPl, tgt, pad;
    float dHer, dPl, seenHer, seenPl; // tgt: 0 nobody, 1 the partner's body, 2 this player, 3 somebody else
    int32_t rtHer, rtPl;
    float scHer, scPl;
    uint8_t back, wd, pad2[2];
}; // rt: a record's route (+0x444: 0 a route, 1 none or backstage, 2 partial); sc: its last score (+0x44C)
struct SnShot
{
    uint32_t herCls, herAl, stA, stB, st2F90;
    uint8_t inList, active, back0, back1, crouch, pad[3];
    float pos[3];
    int nNpc, nHostHer, nRecHer, nRecPl, nTgtHer, nTgtPl, nShown;
    SnNpc npc[12];
    long seenHer, hidHer, seenPl, hidPl, herA, herB;
};
static SnShot g_sn;
static volatile long g_snReady = 0;
static uint32_t SnClass(uintptr_t c)
{
    uintptr_t ci = 0;
    uint32_t k = 0xFF;
    if (SafeRead(c + 0x64, &ci) && ci) SafeCopy(ci + 4, &k, 4);
    return k;
}
static float SnDist(const float* a, const float* b)
{
    const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return sqrtf(x * x + y * y + z * z);
}
// An NPC's records of the partner's body and of this player, and whom it targets
static void SnRecords(uintptr_t npc, uintptr_t her, uintptr_t pl, SnNpc& o)
{
    uintptr_t ss = 0, node = 0;
    if (SafeRead(npc + OFF_CHR_SENSE, &ss) && ss && SafeRead(ss + 0xC, &node))
        for (int g = 0; node && g < 64; g++)
        {
            uintptr_t rec = 0, t = 0, nx = 0;
            if (!SafeRead(node, &rec) || !SafeRead(node + 8, &nx)) break;
            if (rec && SafeRead(rec + OFF_REC_TARGET, &t))
            {
                if (t == her)
                {
                    o.recHer = 1;
                    SafeCopy(rec + OFF_REC_SEEN, &o.seenHer, 4);
                    SafeCopy(rec + 0x444, &o.rtHer, 4);
                    SafeCopy(rec + 0x44C, &o.scHer, 4);
                }
                else if (t == pl)
                {
                    o.recPl = 1;
                    SafeCopy(rec + OFF_REC_SEEN, &o.seenPl, 4);
                    SafeCopy(rec + 0x444, &o.rtPl, 4);
                    SafeCopy(rec + 0x44C, &o.scPl, 4);
                }
            }
            node = nx;
        }
    if (o.cls == 1)
    {
        // The Alien's backstage byte (chr+0x2DA), and its withdrawal, *(*(chr+0x34F0)+0x18): 0 no, 1 needs to, 2
        // withdrawing (3: unknown)
        SafeCopy(npc + 0x2DA, &o.back, 1);
        uintptr_t ad = 0, wm = 0;
        uint32_t w = 0xFF;
        if (SafeRead(npc + 0x34F0, &ad) && ad && SafeRead(ad + 0x18, &wm) && wm && SafeCopy(wm, &w, 4))
            o.wd = (uint8_t)(w < 3 ? w : 3);
        else
            o.wd = 3;
    }
    uintptr_t aims = 0, cur = 0, tt = 0;
    if (SafeRead(npc + OFF_CHR_AIMS, &aims) && aims && SafeRead(aims + 0x10, &cur) && cur &&
        SafeRead(cur + OFF_REC_TARGET, &tt) && tt)
        o.tgt = tt == her ? 1 : (tt == pl ? 2 : 3);
}
static void SensesTick() // The engine thread, on the host: every 10 s while the partner's body is here; only reads
{
    static DWORD s_ms = 0;
    const DWORD now = GetTickCount();
    const uintptr_t her = g_partnerChr, pl = g_localChr;
    if (!g_snOn || !her || !pl || g_snReady || now - s_ms < 10000) return;
    s_ms = now;
    SnShot& s = g_sn;
    memset(&s, 0, sizeof(s));
    uintptr_t m = 0, cm = 0, arr = 0, mtx = 0;
    uint32_t n = 0;
    if (!SafeRead(g_base + RVA_MAIN, &m) || !m || !SafeRead(m + OFF_MAIN_CHRMGR, &cm) || !cm ||
        !SafeRead(cm + OFF_CHRMGR_NPCS, &arr) || !arr || !SafeCopy(cm + OFF_CHRMGR_NPCCOUNT, &n, 4))
        return;
    SafeRead(m + OFF_MAIN_ALLIANCE, &mtx);
    s.herCls = SnClass(her);
    SafeCopy(her + 0x2E4, &s.herAl, 4);
    SafeCopy(her + 0x2CF4, &s.active, 1);
    SafeCopy(her + 0x2CF0, &s.stA, 4);
    SafeCopy(her + 0x2DB4, &s.stB, 4);
    SafeCopy(her + 0x2F90, &s.st2F90, 4);
    SafeCopy(her + 0x2DA, &s.back0, 1);
    SafeCopy(her + 0x2DB, &s.back1, 1);
    SafeCopy(her + 0x2AF, &s.crouch, 1);
    SafeCopy(her + 0x70, s.pos, 12);
    float pp[3] = {};
    uint32_t plAl = 0;
    SafeCopy(pl + 0x70, pp, 12);
    SafeCopy(pl + 0x2E4, &plAl, 4);
    if (n > 64) n = 64;
    for (uint32_t i = 0; i < n; i++)
    {
        uintptr_t c = 0;
        if (!SafeRead(arr + i * 4, &c) || !c) continue;
        if (c == her)
        {
            s.inList = 1;
            continue;
        }
        s.nNpc++;
        uint32_t al = 0, row = 0;
        SafeCopy(c + 0x2E4, &al, 4);
        if (mtx && al < 32) SafeCopy(mtx + al * 4, &row, 4);
        const bool hHer = s.herAl < 32 && ((row >> s.herAl) & 1), hPl = plAl < 32 && ((row >> plAl) & 1);
        if (!hHer && !hPl) continue;
        SnNpc o = {};
        o.cls = (uint8_t)SnClass(c);
        o.al = (uint8_t)al;
        o.hostHer = hHer;
        o.hostPl = hPl;
        SafeCopy(c + 0x54, &o.h0, 4);
        float cp[3] = {};
        SafeCopy(c + 0x70, cp, 12);
        o.dHer = SnDist(cp, s.pos);
        o.dPl = SnDist(cp, pp);
        SnRecords(c, her, pl, o);
        if (hHer) s.nHostHer++;
        if (o.recHer) s.nRecHer++;
        if (o.recPl) s.nRecPl++;
        if (o.tgt == 1) s.nTgtHer++;
        if (o.tgt == 2) s.nTgtPl++;
        if (s.nShown < 12) s.npc[s.nShown++] = o;
    }
    s.seenHer = g_snSeenHer;
    s.hidHer = g_snHidHer;
    s.seenPl = g_snSeenPl;
    s.hidPl = g_snHidPl;
    s.herA = g_snHerA;
    s.herB = g_snHerB;
    InterlockedExchange(&g_snReady, 1);
}
static void SensesLogPump() // The main loop: logs the snapshots (a level's first 30, then one a minute)
{
    if (!g_snReady) return;
    static long s_lv = -1;
    static int s_n = 0;
    static DWORD s_last = 0;
    SnShot s;
    memcpy(&s, &g_sn, sizeof(s));
    InterlockedExchange(&g_snReady, 0);
    const DWORD now = GetTickCount();
    if (g_levelVer != s_lv)
    {
        s_lv = g_levelVer;
        s_n = 0;
    }
    if (s_n >= 30 && now - s_last < 60000) return;
    s_n++;
    s_last = now;
    const bool out = !s.active || ((s.stA == 9 || s.stB == 9) && s.st2F90 == 3);
    printf(
        "[senses] her body: class %u, alliance %u, %s the character manager's NPCs | her command manager %s (states %u/%u, +2F90 %u): the targets' filter %s | backstage %u/%u, crouched %u\n",
        s.herCls, s.herAl, s.inList ? "in" : "!! NOT in", s.active ? "active" : "NOT active", s.stA, s.stB, s.st2F90,
        out ? "!! leaves her out" : "lets her in", s.back0, s.back1, s.crouch);
    printf(
        "[senses]   the rays' answers so far: her seen %ld, not seen %ld (her last: %ld, %ld) | your player seen %ld, not seen %ld | NPCs here %d, hostile to her %d: %d hold a record of her, %d of you; %d target her, %d you\n",
        s.seenHer, s.hidHer, s.herA, s.herB, s.seenPl, s.hidPl, s.nNpc, s.nHostHer, s.nRecHer, s.nRecPl, s.nTgtHer,
        s.nTgtPl);
    static const char* const tg[4] = {"no one", "HER", "you", "someone else"};
    for (int i = 0; i < s.nShown; i++)
    {
        const SnNpc& o = s.npc[i];
        char rh[32], rp[32];
        static const char* const rtn[4] = {"a route", "no route / backstage", "a partial route", "?"};
        if (o.recHer)
            sprintf_s(
                rh, "seen %.2f, %s, score %.0f", o.seenHer, rtn[o.rtHer >= 0 && o.rtHer < 3 ? o.rtHer : 3], o.scHer);
        else
            strcpy_s(rh, "none");
        if (o.recPl)
            sprintf_s(rp, "seen %.2f, %s, score %.0f", o.seenPl, rtn[o.rtPl >= 0 && o.rtPl < 3 ? o.rtPl : 3], o.scPl);
        else
            strcpy_s(rp, "none");
        char al[64] = "";
        if (o.cls == 1)
        {
            static const char* const wdn[4] = {"not withdrawing", "needs to withdraw", "withdrawing", "?"};
            sprintf_s(al, " | %s, %s", o.back ? "in the vents" : "out", wdn[o.wd & 3]);
        }
        printf(
            "[senses]   %08X (class %u, alliance %u): %.1f m from her, %.1f m from you | hostile to her %s, to you %s | its record of her: %s, of you: %s | it targets %s%s\n",
            o.h0, o.cls, o.al, o.dHer, o.dPl, o.hostHer ? "yes" : "no", o.hostPl ? "yes" : "no", rh, rp, tg[o.tgt & 3],
            al);
    }
}
