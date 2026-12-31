#pragma once
// The Alien's menace gauge while it hunts the client's player.
//
// In single-player an Alien that is near the player and in view fills a gauge, and at level 3 it withdraws into the
// vents. The function that fills it (VA 0x6FBEB0) wants a target with a player controller (+0x31C) in this machine's
// camera. On the host the partner's body has none, so an Alien that hunts the client's player would never leave them.
//
// On the client the Alien's copy has such a target in such a camera. Only the brain's "after someone" bytes (+0x63,
// +0x64 and +0x85 of the behaviour tree), which the function asks first, are 0 on a copy. So the host marks an Alien
// that has one of them set (BF_HUNT in the body stream), and the client sets +0x63 for the length of the call. What the
// function would add to the copy's gauge goes to the host instead and is added to the Alien's own gauge there, while
// its target is the partner's body. The level, the withdrawal and the time to its return stay the engine's own.
// coop.ini relay_menace = 0 on the host turns it off.
#include "partner/prey.h"
#include "npc/body.h"

#define RVA_MENACE_UPD 0x2FBEB0 // VA 0x6FBEB0 __fastcall(MM), plain ret; its one caller VA 0x73445F (the AI's thread)
// VA 0x6F4720 __thiscall(MM, float) ret 4: adds to the gauge; its one caller is VA 0x6FC039, in the function above. MM,
// the menace manager, is *(chr+0x34D0), the gauge *(MM+0x1E0): +0x6C what was added in this frame, +0x68 the sum, +0x74
// the level, 0 to 5.
#define RVA_MENACE_ADD 0x2F4720
#define OFF_MM_CHR 0x1D0
#define OFF_CHR_BT 0x34D8
static volatile bool g_menaceOn = true; // coop.ini relay_menace
static volatile int g_menaceHooks = 0;
static volatile long g_mnRuns = 0, g_mnSent = 0, g_mnGot = 0, g_mnAdded = 0, g_mnAddedN = 0, g_mnOther = 0;
#pragma pack(push, 1)
struct MenaceMsg
{
    NetHdr h;
    uint64_t id64;
    float add;
};
#pragma pack(pop)
typedef void(__fastcall* tMenaceUpd)(void* mm, void* edx);
typedef void(__fastcall* tMenaceAdd)(void* mm, void* edx, float v);
static tMenaceUpd oMenaceUpd = nullptr;
static tMenaceAdd oMenaceAdd = nullptr;
static __declspec(thread) int t_mnCopy = -1;
static volatile long g_mnOut[COPY_MAX]; // on the client: what is to be sent for each copy, in hundred-thousandths
struct MenaceIn
{
    volatile uint64_t id64;
    volatile long milli;
    volatile DWORD ms;
    DWORD at;
}; // milli: what is left to add, in hundred-thousandths as in g_mnOut; at: when the last part was added
static MenaceIn g_mnIn[8]; // on the host: what came, for each Alien
// The bytes that the gauge's function asks first, for the sample of body.h. Only inside a __try.
static bool BrainHunts(uintptr_t chr)
{
    const uintptr_t bt = *reinterpret_cast<const uintptr_t*>(chr + OFF_CHR_BT);
    if (bt < 0x10000) return false;
    const uint8_t* b = reinterpret_cast<const uint8_t*>(bt);
    return b[0x85] || b[0x63] || b[0x64];
}
static void __fastcall hMenaceAdd(void* mm, void* edx, float v)
{
    const int i = t_mnCopy;
    if (i < 0)
    {
        oMenaceAdd(mm, edx, v);
        return;
    }
    if (v > 0.0f && v < 100.0f)
    {
        InterlockedExchangeAdd(&g_mnOut[i], (long)(v * 100000.0f));
    } // hundred-thousandths, because a frame adds little
}
// The AI's thread, for every character's menace manager: no I/O. On the host a sum from the client is handed out over
// 0.3 s, a part at every tick: the gauge sinks in a frame that adds nothing (VA 0x6D98E0), and the Alien withdraws only
// from an add at level 3 (in VA 0x6F4720), so five lumps a second would never get there.
static void __fastcall hMenaceUpd(void* mm, void* edx)
{
    uintptr_t chr = 0, bt = 0;
    if (g_menaceOn) SafeRead(reinterpret_cast<uintptr_t>(mm) + OFF_MM_CHR, &chr);
    if (chr && !g_isHost && g_copyAny)
    {
        const int i = CopyIndex(chr);
        BodyNow bn;
        if (i >= 0 && i < COPY_NPCS && g_copy[i].cls == 1 && BodyNowRead(i, &bn) && (bn.s.flags & BF_HUNT) &&
            SafeRead(chr + OFF_CHR_BT, &bt) && bt >= 0x10000)
        {
            uint8_t& hunts = *reinterpret_cast<uint8_t*>(bt + 0x63);
            const uint8_t was = hunts; // a copy's brain doesn't tick, so nothing else writes it
            hunts = 1;
            t_mnCopy = i;
            oMenaceUpd(mm, edx);
            t_mnCopy = -1;
            hunts = was;
            InterlockedIncrement(&g_mnRuns);
            return;
        }
    }
    else if (chr && g_isHost && g_partnerChr)
    {
        for (MenaceIn& e : g_mnIn)
        {
            if (e.milli <= 0) continue;
            uint64_t id = 0;
            if (!SafeCopy(chr + OFF_CHR_LEVELHANDLE, &id, 8) || id != e.id64) continue;
            uintptr_t tg = 0;
            const DWORD now = GetTickCount();
            const long age = MsAge(e.ms, now);
            __try
            {
                tg = PreyTargetOf(chr);
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                tg = 0;
            }
            if (age >= 1500 || tg != g_partnerChr)
            {
                InterlockedExchange(&e.milli, 0);
                InterlockedIncrement(&g_mnOther);
                continue;
            }
            const long all = e.milli, left = 300 - (age > 0 ? age : 0);
            long dt = e.at ? MsAge(e.at, now) : 16;
            if (dt < 1) dt = 1;
            if (dt > 100) dt = 16;
            long m = left <= dt ? all : (long)((double)all * dt / left);
            if (m < 1) m = 1;
            if (m > all) m = all;
            e.at = now | 1;
            InterlockedExchangeAdd(&e.milli, -m);
            oMenaceAdd(mm, nullptr, m / 100000.0f);
            InterlockedExchangeAdd(&g_mnAddedN, 1);
            InterlockedExchangeAdd(&g_mnAdded, m / 100);
        }
    }
    oMenaceUpd(mm, edx);
}
static void MenacePoll(bool live) // main loop, client: 5 times a second
{
    static DWORD s_t = 0;
    const DWORD now = GetTickCount();
    if (now - s_t < 200) return;
    s_t = now;
    for (int i = 0; i < COPY_NPCS; i++)
    {
        if (!g_mnOut[i]) continue;
        const long v = InterlockedExchange(&g_mnOut[i], 0);
        if (!live || v <= 0 || !g_copy[i].chr) continue;
        MenaceMsg m;
        NetHeader(m.h, NK_MENACE);
        m.id64 = g_copy[i].id64;
        m.add = v / 100000.0f;
        if (cooplink::SendReliable(&m, sizeof(m))) InterlockedIncrement(&g_mnSent);
    }
}
static void MenaceOnPacket(const unsigned char* p, int n) // main loop, host
{
    if (!g_isHost || !g_menaceOn || n < (int)sizeof(MenaceMsg)) return;
    MenaceMsg m;
    memcpy(&m, p, sizeof(m));
    if (!(m.add > 0.0f && m.add < 1000.0f) || !m.id64) return;
    const DWORD now = GetTickCount();
    MenaceIn* at = nullptr;
    for (MenaceIn& e : g_mnIn)
        if (e.id64 == m.id64) at = &e;
    if (!at)
        for (MenaceIn& e : g_mnIn)
            if (e.milli <= 0)
            {
                e.id64 = m.id64;
                at = &e;
                break;
            }
    if (!at) return;
    if (MsAge(at->ms, now) > 1500) InterlockedExchange(&at->milli, 0);
    at->ms = now;
    MemoryBarrier();
    InterlockedExchangeAdd(&at->milli, (long)(m.add * 100000.0f));
    InterlockedIncrement(&g_mnGot);
}
static int InstallMenaceHooks(GameBase base) // returns how many hooks are in: 2 = both; one alone does nothing
{
    static const unsigned char pU[] = {0x83, 0xEC, 0x1C, 0x53, 0x56, 0x8B, 0xF1, 0x8B, 0x8E, 0xD0, 0x01, 0x00,
        0x00}; // sub esp,1Ch; push ebx; push esi; mov esi,ecx; mov ecx,[esi+1D0h]
    static const unsigned char pA[] = {0x51, 0x56, 0x8B, 0xF1, 0x8B, 0x86, 0xE0, 0x01, 0x00,
        0x00}; // push ecx; push esi; mov esi,ecx; mov eax,[esi+1E0h]
    const uintptr_t u = base + RVA_MENACE_UPD, a = base + RVA_MENACE_ADD;
    int r = 0;
    if (!BytesAt(u, pU, sizeof(pU)) || !BytesAt(a, pA, sizeof(pA))) return 0;
    if (MH_CreateHook(reinterpret_cast<LPVOID>(a), reinterpret_cast<LPVOID>(&hMenaceAdd),
            reinterpret_cast<LPVOID*>(&oMenaceAdd)) == MH_OK &&
        MH_EnableHook(reinterpret_cast<LPVOID>(a)) == MH_OK)
        r++;
    if (r &&
        MH_CreateHook(reinterpret_cast<LPVOID>(u), reinterpret_cast<LPVOID>(&hMenaceUpd),
            reinterpret_cast<LPVOID*>(&oMenaceUpd)) == MH_OK &&
        MH_EnableHook(reinterpret_cast<LPVOID>(u)) == MH_OK)
        r++;
    g_menaceHooks = r;
    return r;
}
static void MenaceStatsLine() // part of the statistics logged every 30 s
{
    if (!(g_mnRuns | g_mnGot)) return;
    if (g_isHost)
        printf(
            "[prey] the menace the partner's screen gives your Alien: %ld packets, %.2f added to its gauge in %ld parts, %ld let go (its target wasn't their body)\n",
            (long)g_mnGot, g_mnAdded / 1000.0, (long)g_mnAddedN, (long)g_mnOther);
    else
        printf("[prey] the host's Alien after you: %ld gauge ticks here, %ld packets to the host\n", (long)g_mnRuns,
            (long)g_mnSent);
}
