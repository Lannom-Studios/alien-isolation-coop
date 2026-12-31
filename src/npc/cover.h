#pragma once
// Cover: when an NPC of the host takes cover, so does its copy on the client.
//
// The cover actions (AT 44 the move to cover, 38 the idle in cover, 39 its other step, 45 the exit) use a point of the
// AI's cover table and the character's cover state there (18 places, keyed by chr+0x54; every character registers when
// it finishes spawning). The host adds to each cover record the point, the side, the arguments and a fingerprint of the
// point's level data, so that the copy finds the same point where this machine's table numbers it differently. The
// client claims the point for the copy, as the host's AI did, sets the host's side, and lets the engine's own entry
// run. The claim goes when the copy leaves cover.
//
// The idle's pull (VA 0x64FA40) would choose the side from this machine's view of the threat, so it is held for a copy;
// the host's side is set once it has differed for 0.3 s (copies.h).
#include "core/base.h"
#include "net/session.h" // for g_isHost

#define RVA_COVER_44 0x257640
#define RVA_COVER_38 0x2576D0
#define RVA_COVER_39 0x257760
#define RVA_COVER_45 0x262550
#define RVA_COVER_CLAIM 0x337060
#define RVA_COVER_FREE 0x337150
#define RVA_COVER_STATE 0x336E10
#define RVA_COVER_PULL 0x24FA40
static inline bool CoverType(unsigned t)
{
    return t == 38 || t == 39 || t == 44 || t == 45;
}
// coop.ini relay_cover on the client: 0 = its copies stand in an idle while the host's NPCs are in cover.
static volatile bool g_covOn = true;
static volatile long g_covStart[4] = {}, g_covEnded = 0, g_covSwaps = 0, g_covPulls = 0, g_covNoPoint = 0,
                     g_covNoState = 0, g_covNoExit = 0, g_covNoData = 0, g_covFaults = 0, g_covRemap = 0,
                     g_covSampled = 0;
static uintptr_t CoverMgr()
{
    uintptr_t m = 0, c = 0;
    return (SafeRead(g_base + RVA_MAIN, &m) && m >= 0x10000 && SafeRead(m + 0x20, &c) && c >= 0x10000 &&
               c <= 0x7FFFFFFF)
               ? c
               : 0;
}
// The level's cover point number id and its segment; 0 = there is none. In the cover table, *(Main+0x20): +0x23D8 the
// points (0x24 bytes each), +0x23DC how many; a point's +0x18 is its segment, 1-based into +0x23E4 (0x60 bytes each),
// +0x23E8 how many. A segment's start, end and facing are at +0x00, +0x10 and +0x20.
static uintptr_t CoverPoint(uintptr_t mgr, uint32_t id, uintptr_t* seg)
{
    uintptr_t pts = 0, segs = 0;
    uint32_t n = 0, ns = 0;
    uint16_t si = 0;
    if (!SafeRead(mgr + 0x23D8, &pts) || pts < 0x10000 || !SafeCopy(mgr + 0x23DC, &n, 4) || id >= n || n > 0x100000)
        return 0;
    const uintptr_t cp = pts + id * 0x24;
    if (!SafeCopy(cp + 0x18, &si, 2) || !si || !SafeRead(mgr + 0x23E4, &segs) || segs < 0x10000 ||
        !SafeCopy(mgr + 0x23E8, &ns, 4) || si > ns)
        return 0;
    if (seg) *seg = segs + (uintptr_t)(si - 1) * 0x60;
    return cp;
}
// A fingerprint: the point's place on its segment and the segment's number, start, end and facing, hashed. The caller
// has a __try.
static uint32_t CoverPrintRaw(uintptr_t cp, uintptr_t seg)
{
    uint8_t b[42];
    memcpy(b, reinterpret_cast<const void*>(cp), 4);
    memcpy(b + 4, reinterpret_cast<const void*>(cp + 0x18), 2);
    memcpy(b + 6, reinterpret_cast<const void*>(seg), 12);
    memcpy(b + 18, reinterpret_cast<const void*>(seg + 0x10), 12);
    memcpy(b + 30, reinterpret_cast<const void*>(seg + 0x20), 12);
    uint32_t h = 0x811C9DC5u;
    for (int k = 0; k < 42; k++)
    {
        h ^= b[k];
        h *= 0x01000193u;
    }
    return h | 1;
}
static uint32_t CoverPrint(uintptr_t cp, uintptr_t seg)
{
    uint32_t h = 0;
    __try
    {
        h = CoverPrintRaw(cp, seg);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        h = 0;
    }
    return h;
}
// The host's point in this machine's table: by its number, else by its fingerprint; -1 = none.
static int CoverFind(uintptr_t mgr, uint32_t id, uint32_t print)
{
    uintptr_t seg = 0;
    const uintptr_t cp = CoverPoint(mgr, id, &seg);
    if (cp && CoverPrint(cp, seg) == print) return (int)id;
    int found = -1;
    __try
    {
        const uintptr_t pts = *reinterpret_cast<const uintptr_t*>(mgr + 0x23D8),
                        segs = *reinterpret_cast<const uintptr_t*>(mgr + 0x23E4);
        const uint32_t n = *reinterpret_cast<const uint32_t*>(mgr + 0x23DC),
                       ns = *reinterpret_cast<const uint32_t*>(mgr + 0x23E8);
        if (pts >= 0x10000 && segs >= 0x10000 && n <= 0x100000)
            for (uint32_t k = 0; k < n && found < 0; k++)
            {
                const uint16_t si = *reinterpret_cast<const uint16_t*>(pts + k * 0x24 + 0x18);
                if (si && si <= ns && CoverPrintRaw(pts + k * 0x24, segs + (uintptr_t)(si - 1) * 0x60) == print)
                    found = (int)k;
            }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        found = -1;
    }
    if (found >= 0) InterlockedIncrement(&g_covRemap);
    return found;
}
// The engine's functions are as disassembled. Checked once, without the bytes that relocation changes.
static bool CoverFnsOk()
{
    static volatile int s_ok = -1;
    if (s_ok < 0)
    {
        static const unsigned char pSeh0[] = {0x6A, 0xFF, 0x68}; // push -1; push <SEH handler, relocated>
        static const unsigned char pSeh7[] = {0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x50}; // mov eax, fs:[0]; push eax
        static const unsigned char p39[] = {0x56, 0x8B, 0xF1, 0x8A, 0x46, 0x1A, 0x8B,
            0x4E}; // push esi; mov esi,ecx; mov al,[esi+0x1A]; mov ecx,[esi+4]
        static const unsigned char pClaim[] = {
            0x83, 0xEC, 0x28, 0x53, 0x55, 0x57}; // sub esp,0x28; push ebx; push ebp; push edi
        static const unsigned char pFree[] = {
            0x83, 0xEC, 0x28, 0x8B, 0x44, 0x24, 0x2C, 0x8B}; // sub esp,0x28; mov eax,[esp+0x2C]; mov ..
        static const unsigned char pState[] = {
            0x83, 0xEC, 0x28, 0x56, 0x33, 0xC0, 0x8B, 0xF1}; // sub esp,0x28; push esi; xor eax,eax; mov esi,ecx
        static const unsigned char pPull[] = {
            0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x83, 0xEC}; // push ebp; mov ebp,esp; and esp,-16; sub esp,..
        const GameBase b = g_base;
        auto seh = [&](uint32_t rva) { return BytesAt(b + rva, pSeh0, 3) && BytesAt(b + rva + 7, pSeh7, 7); };
        s_ok = (seh(RVA_COVER_44) && seh(RVA_COVER_38) && seh(RVA_COVER_45) && BytesAt(b + RVA_COVER_39, p39, 8) &&
                   BytesAt(b + RVA_COVER_CLAIM, pClaim, 6) && BytesAt(b + RVA_COVER_FREE, pFree, 8) &&
                   BytesAt(b + RVA_COVER_STATE, pState, 8) && BytesAt(b + RVA_COVER_PULL, pPull, 8))
                   ? 1
                   : 0;
    }
    return s_ok == 1;
}
static uintptr_t CoverState(uintptr_t mgr, uintptr_t chr) // the character's cover state, VA 0x736E10; 0 = it has none
{
    uintptr_t st = 0;
    __try
    {
        st = reinterpret_cast<uintptr_t(__fastcall*)(void*, void*, void*)>(g_base + RVA_COVER_STATE)(
            reinterpret_cast<void*>(mgr), nullptr, reinterpret_cast<void*>(chr));
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        st = 0;
    }
    return (st >= 0x10000 && st <= 0x7FFFFFFF) ? st : 0;
}
// The host, on the capture's thread and inside its __try: the extra fields of a cover record. Returns 20 bytes (the
// point, the side, the idle's argument act+0x58, the argument of AT 39 or AT 45, the fingerprint), or 0 if there is no
// such point.
static uint32_t s_covRight = 0;
static unsigned CoverSampleExt(uintptr_t act, uint8_t type, uint8_t* out)
{
    if (!s_covRight)
    {
        uint32_t h = 0x811C9DC5u;
        for (const char* s = "right"; *s; ++s)
        {
            h ^= (unsigned char)*s;
            h *= 0x01000193u;
        }
        s_covRight = h;
    }
    uint32_t id = 0xFFFFFFFFu, side = 0, b58 = 1, arg = 0;
    if (type == 45)
    {
        uint32_t hs = 0;
        memcpy(&id, reinterpret_cast<const void*>(act + 0x5C), 4);
        memcpy(&arg, reinterpret_cast<const void*>(act + 0x64), 4);
        memcpy(&hs, reinterpret_cast<const void*>(act + 0x50), 4);
        memcpy(&b58, reinterpret_cast<const void*>(act + 0x58), 4);
        side = hs == s_covRight ? 1 : 0;
    }
    else
    {
        memcpy(&id, reinterpret_cast<const void*>(act + 0x48), 4);
        if (type == 38)
        {
            memcpy(&side, reinterpret_cast<const void*>(act + 0x50), 4);
            memcpy(&b58, reinterpret_cast<const void*>(act + 0x58), 4);
        }
        else if (type == 44)
            side = *reinterpret_cast<const uint8_t*>(act + 0x4F);
        else
            arg = *reinterpret_cast<const uint8_t*>(act + 0x4C); // AT 39: its own flag
    }
    const uintptr_t mgr = CoverMgr();
    uintptr_t seg = 0;
    const uintptr_t cp = mgr ? CoverPoint(mgr, id, &seg) : 0;
    const uint32_t pr = cp ? CoverPrint(cp, seg) : 0;
    if (!pr) return 0;
    const uint32_t w[5] = {id, side ? 1u : 0u, b58, arg, pr};
    memcpy(out, w, 20);
    InterlockedIncrement(&g_covSampled);
    return 20;
}
// The client, in the copy's apply (slot [4]): claims the point (VA 0x737060) and runs the engine's own entry for the
// host's cover action, at the host's point and side:
// - AT 44: VA 0x657640 (act, point, side) ret 8
// - AT 38: VA 0x6576D0 (act, point) ret 4
// - AT 39: VA 0x657760 (act, point, flag) ret 8
// - AT 45: VA 0x662550 (act, arg) ret 4
// Returns 1 = it runs, -1 no cover table, -3 no such point, -4 no cover state, -5 an engine function isn't as
// disassembled, -9 a fault.
static int CoverStart(uintptr_t chr, uintptr_t act, uint8_t type, const uint32_t* req)
{
    if (!CoverFnsOk()) return -5;
    const uintptr_t mgr = CoverMgr();
    if (!mgr) return -1;
    const int id = type == 45 ? 0 : CoverFind(mgr, req[0], req[4]);
    if (id < 0) return -3;
    const uintptr_t st = CoverState(mgr, chr);
    if (!st) return -4;
    uint32_t claim[3] = {(uint32_t)id, 0, 0};
    if (!SafeCopy(chr + 0x54, &claim[1], 8)) return -9;
    const GameBase b = g_base;
    __try
    {
        // The copy claims the point, as the host's NPC did. The exit leaves the one it sits at.
        if (type != 45)
            reinterpret_cast<int(__fastcall*)(void*, void*, uint32_t*)>(b + RVA_COVER_CLAIM)(
                reinterpret_cast<void*>(mgr), nullptr, claim);
        *reinterpret_cast<uint32_t*>(st + 0x20) = req[1] ? 1u : 0u; // the host's side, in the cover state
        if (type == 38) *reinterpret_cast<uint32_t*>(st + 0x1C) = req[2];
        switch (type)
        {
        case 44:
            reinterpret_cast<void(__fastcall*)(void*, void*, uint32_t, uint32_t)>(b + RVA_COVER_44)(
                reinterpret_cast<void*>(act), nullptr, (uint32_t)id, req[1] ? 1u : 0u);
            break;
        case 38:
            reinterpret_cast<void(__fastcall*)(void*, void*, uint32_t)>(b + RVA_COVER_38)(
                reinterpret_cast<void*>(act), nullptr, (uint32_t)id);
            break;
        case 39:
            reinterpret_cast<void(__fastcall*)(void*, void*, uint32_t, uint32_t)>(b + RVA_COVER_39)(
                reinterpret_cast<void*>(act), nullptr, (uint32_t)id, req[3] & 0xFFu);
            break;
        default:
            reinterpret_cast<void(__fastcall*)(void*, void*, uint32_t)>(b + RVA_COVER_45)(
                reinterpret_cast<void*>(act), nullptr, req[3]);
            break;
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return -9;
    }
    InterlockedIncrement(&g_covStart[type == 44 ? 0 : type == 38 ? 1 : type == 39 ? 2 : 3]);
    return 1;
}
static void CoverRelease(uintptr_t chr) // gives up the copy's claim (VA 0x737150), as when an NPC leaves cover
{
    const uintptr_t mgr = CoverMgr();
    if (!mgr || !CoverFnsOk()) return;
    uint32_t rq[3] = {0, 0, 0};
    if (!SafeCopy(chr + 0x54, &rq[1], 8)) return;
    __try
    {
        reinterpret_cast<int(__fastcall*)(void*, void*, uint32_t*)>(g_base + RVA_COVER_FREE)(
            reinterpret_cast<void*>(mgr), nullptr, rq);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_covFaults);
    }
    InterlockedIncrement(&g_covEnded);
}
static bool CoverSwapSide(uintptr_t chr, uintptr_t act, uint32_t side) // what the pull does when the side changes
{
    const uintptr_t mgr = CoverMgr(), st = (mgr && CoverFnsOk()) ? CoverState(mgr, chr) : 0;
    if (!st) return false;
    __try
    {
        *reinterpret_cast<uint32_t*>(st + 0x20) = side;
        *reinterpret_cast<uint32_t*>(act + 0x50) = side;
        *reinterpret_cast<uint8_t*>(act + 8) &= 0xF9;
        *reinterpret_cast<uint8_t*>(act + 0x54) = 1;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
    InterlockedIncrement(&g_covSwaps);
    return true;
}
// For a copy in cover, in place of the pull: its argument comes from the cover state, and no side is chosen.
static void CoverHoldPull(uintptr_t chr, uintptr_t act)
{
    const uintptr_t mgr = CoverMgr(), st = (mgr && CoverFnsOk()) ? CoverState(mgr, chr) : 0;
    __try
    {
        if (st && !*reinterpret_cast<uint8_t*>(act + 0x54))
            *reinterpret_cast<uint32_t*>(act + 0x58) = *reinterpret_cast<uint32_t*>(st + 0x1C);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    InterlockedIncrement(&g_covPulls);
}
static void CoverStatsLine() // part of the statistics logged every 30 s
{
    if (g_isHost ? !g_covSampled
                 : !(g_covStart[0] | g_covStart[1] | g_covStart[2] | g_covStart[3] | g_covNoPoint | g_covNoState |
                       g_covNoData))
        return;
    if (g_isHost)
    {
        printf("[cover] host: %ld cover records with their point\n", (long)g_covSampled);
        return;
    }
    printf(
        "[cover] client: the host's cover on its copies -- move in %ld, idle %ld, step %ld, exit %ld | left cover %ld, sides set %ld, pulls held %ld | not found here %ld (%ld by fingerprint), no cover state %ld, no exit to take %ld, no data %ld, faults %ld%s\n",
        (long)g_covStart[0], (long)g_covStart[1], (long)g_covStart[2], (long)g_covStart[3], (long)g_covEnded,
        (long)g_covSwaps, (long)g_covPulls, (long)g_covNoPoint, (long)g_covRemap, (long)g_covNoState, (long)g_covNoExit,
        (long)g_covNoData, (long)g_covFaults, CoverFnsOk() ? "" : " | !! the cover calls are NOT as disassembled");
}
