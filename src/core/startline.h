#pragma once
// Both machines start a level at the same time. By itself each one would start once its own load is done: the first one
// in would play the opening alone, and the scripted scenes at the level's start would run up to a minute apart.
//
// There are two places where a machine waits for its partner, the start lines: one in the game's own level start
// (hLevelStart), and one inside the loader (LoaderLine). How far each machine is goes out with its status, at once when
// it changes.
//
// The limits are 60 s for a load, and 20 s in all for the Continue after a game over. There is no wait without a
// partner, for one in another level, or for one who is already playing (a late joiner goes straight in). With coop.ini
// relay_start_together = 0 this machine doesn't wait, but the other one still does unless it is set the same way.
#include "net/session.h"
#include <intrin.h>

// VA 0x822550 __cdecl(): takes the loading screen away and waits for its thread. It is called from six places: at the
// loader's end (VA 0x7DCC44), and for loads that are called off.
#define RVA_SCREEN_END 0x422550
#define RVA_LOADER_ENDS 0x3DCC49 // VA 0x7DCC49: where the loader's own call of it, five bytes before, returns to
#define RVA_PUMP 0x612FB0 // VA 0xA12FB0 __cdecl(): answers the window's messages, as the loader does between its steps
#define RVA_QUITTING 0x17DA920 // VA 0x1BDA920: the game is to end (the loader's steps read it too, VA 0xA147B0)
#define RVA_LEVEL_START 0x3B52E0 // VA 0x7B52E0 __thiscall(game flow), plain ret; one caller, VA 0x7CADA8 (main update)
static volatile bool g_startTogether = true; // coop.ini relay_start_together
static volatile long g_slWaits = 0, g_slLate = 0;
static volatile DWORD g_slSince = 0, g_slTook = 0, g_slBefore = 0, g_slPlayMs = 0;
// g_slSince: when the wait at this line began. g_slTook: how long the last wait took. g_slBefore: the time waited at
// this load's earlier lines. g_slPlayMs: when the last start ended in play. g_slEvent, for the main loop's log: 1 a
// wait has begun, 2 that is logged, 3 it is over.
static volatile int g_slEvent = 0;
typedef void(__fastcall* tLevelStart)(void* flow, void* edx);
static tLevelStart oLevelStart = nullptr;
// Whether the partner is on the way to the same start line, so that this machine has to wait (the engine's thread).
// `since`: when this wait began.
// A load has up to three lines, 0.1 s apart: the loader's, the level start's and its checkpoint's. So each machine also
// sends how many it has passed in this load. A machine doesn't wait for a partner who is a line ahead, but it does for
// one who is a line behind, even if the packet that said "at the line" was lost.
static bool StartWaits(DWORD now, DWORD since)
{
    if (!g_partner.seen || MsAge(g_partner.lastMs, now) > 5000 || !g_levelName[0] ||
        _stricmp(g_partner.level, g_levelName))
        return false;
    const uint8_t st = g_partner.stage;
    const long w = MsAge(since, now);
    // How many lines the partner is ahead (positive) or behind (negative). The counts run modulo 32.
    const int lead = (int)((g_partner.lines - g_startLines + 48) & 31) - 16;
    if (st == STAGE_OVER) return w + (long)g_slBefore < 20000;
    // The two can't both wait: a machine waits only for a partner who is behind it or still loading.
    return w + (long)g_slBefore < 60000 && ((st == STAGE_LOADING && lead <= 0) || (st == STAGE_LINE && lead < 0));
}
// The game's level start, each frame while the game flow *(Main+0x48) is in state 6, "starting" (the engine's thread).
// It goes through five phases (+0xC), and in the one numbered 3 it waits until every participant of the session has
// come that far. In single-player that is only one, so it never waits. Here it waits for the partner too: the phase
// isn't let through while they are still loading the same level, or have a game over on the screen (they will
// Continue). The load's pause (reason 8) stays on meanwhile.
// This covers a Continue, a saved game and a checkpoint after a death (the flow's requests 1 to 3, VA 0x7BC8F0).
static void __fastcall hLevelStart(void* flow, void* edx)
{
    static bool s_through = false;
    uint32_t ph = 0;
    const uintptr_t f = reinterpret_cast<uintptr_t>(flow);
    const bool ok = SafeCopy(f + 0xC, &ph, 4);
    if (ok && ph < 3)
    {
        s_through = false;
        g_slSince = 0;
        StageIs(STAGE_LOADING, true);
    }
    else if (ok)
    {
        StageIs(STAGE_LINE, true);
        if (ph == 3 && !s_through)
        {
            const DWORD now = GetTickCount();
            if (!g_slSince) g_slSince = now | 1;
            if (g_startTogether && StartWaits(now, g_slSince))
            {
                if (!g_slEvent) g_slEvent = 1;
                return;
            }
            s_through = true;
            const long took = MsAge(g_slSince, now);
            g_slTook = took > 0 ? took : 0;
            g_slBefore = g_slBefore + g_slTook;
            g_startLines = (uint8_t)((g_startLines + 1) & 31);
            if (g_slEvent == 1 || g_slEvent == 2) g_slEvent = 3;
        }
    }
    oLevelStart(flow, edx);
    uint32_t st = 0;
    if (SafeCopy(f + 8, &st, 4) && st == 4)
    {
        g_slPlayMs = GetTickCount() | 1;
        StageIs(STAGE_PLAYING);
    }
}
typedef void(__cdecl* tVoidFn)();
static tVoidFn oScreenEnd = nullptr;
// The start line inside the loader (VA 0x7DB4B0), right before it takes the loading screen away (the engine's thread).
// A new game, a mission from the lobby (missions.h) and the next mission don't go through the level start above: the
// loader's last call sets them playing at once (VA 0x7BCB00, mode 1). The level is loaded by then. The loading screen's
// own thread goes on drawing, and the window's messages are answered as between the loader's steps. Closing the window
// ends the wait.
static void LoaderLine()
{
    if (!g_levelName[0] || !_stricmp(g_levelName, "FRONTEND")) return;
    const DWORD t0 = GetTickCount() | 1;
    g_slSince = t0;
    for (;;)
    {
        StageIs(STAGE_LINE, true);
        uint8_t quits = 0;
        SafeCopy(g_base + RVA_QUITTING, &quits, 1);
        if (quits || !g_startTogether || !StartWaits(GetTickCount(), t0)) break;
        if (!g_slEvent) g_slEvent = 1;
        reinterpret_cast<tVoidFn>(g_base + RVA_PUMP)();
        SleepEx(10, TRUE);
    }
    const long took = MsAge(t0, GetTickCount());
    g_slTook = took > 0 ? took : 0;
    g_slBefore = g_slBefore + g_slTook;
    g_startLines = (uint8_t)((g_startLines + 1) & 31);
    if (g_slEvent == 1 || g_slEvent == 2) g_slEvent = 3;
    g_worldMs = GetTickCount();
    InterlockedIncrement(&g_worldSeq);
    MemoryBarrier();
    g_worldUp = true; // what the script does from its first frame on belongs to this world (follow.h)
}
static void __cdecl hScreenEnd()
{
    if (reinterpret_cast<uintptr_t>(_ReturnAddress()) == g_base + RVA_LOADER_ENDS) LoaderLine();
    oScreenEnd();
}
static bool InstallScreenHook(GameBase base)
{
    static const unsigned char pPump[] = {0x83, 0xEC, 0x1C, 0x53, 0x55, 0x56},
                               pCall[] = {0xE8}; // pPump, at +6 behind mov ecx,[..]: sub esp,1Ch; push ebx, ebp, esi
    const uintptr_t t = base + RVA_SCREEN_END, r = base + RVA_LOADER_ENDS;
    int32_t rel = 0;
    return BytesAt(base + RVA_PUMP + 6, pPump, sizeof(pPump)) && BytesAt(r - 5, pCall, 1) && SafeCopy(r - 4, &rel, 4) &&
           r + rel == t &&
           MH_CreateHook(reinterpret_cast<LPVOID>(t), reinterpret_cast<LPVOID>(&hScreenEnd),
               reinterpret_cast<LPVOID*>(&oScreenEnd)) == MH_OK &&
           MH_EnableHook(reinterpret_cast<LPVOID>(t)) == MH_OK;
}
static bool InstallStartHook(GameBase base)
{
    // sub esp,18h; push esi; mov esi,ecx; mov ecx,[Main]. The last one's operand is relocated, so it isn't compared.
    static const unsigned char p0[] = {0x83, 0xEC, 0x18, 0x56, 0x8B, 0xF1, 0x8B, 0x0D};
    // mov eax,[ecx+0Ch]; movzx edx,[eax+4]: the code right behind that operand
    static const unsigned char p12[] = {0x8B, 0x41, 0x0C, 0x0F, 0xB6, 0x50, 0x04};
    const uintptr_t t = base + RVA_LEVEL_START;
    return BytesAt(t, p0, sizeof(p0)) && BytesAt(t + 12, p12, sizeof(p12)) &&
           MH_CreateHook(reinterpret_cast<LPVOID>(t), reinterpret_cast<LPVOID>(&hLevelStart),
               reinterpret_cast<LPVOID*>(&oLevelStart)) == MH_OK &&
           MH_EnableHook(reinterpret_cast<LPVOID>(t)) == MH_OK;
}
static void StartPoll() // main loop, before the status goes out: the stages that the hooks don't see, and the log lines
{
    static DWORD s_play = 0;
    const DWORD now = GetTickCount();
    uintptr_t m = 0, f = 0, p = 0;
    uint32_t st = 0, why = PAUSE_LOAD;
    if (!g_levelName[0] || !_stricmp(g_levelName, "FRONTEND"))
        StageIs(STAGE_NONE);
    else if (SafeRead(g_base + RVA_MAIN, &m) && m && SafeRead(m + 0x48, &f) && f && SafeCopy(f + 8, &st, 4))
    {
        if (st == 5)
            StageIs(STAGE_OVER);
        else if (st == 4 && LocalPlayer() && g_levelRunning)
            StageIs(STAGE_PLAYING);
        else if (st == 4 && g_myStage == STAGE_PLAYING &&
                 (MsAge(g_slPlayMs, now) < 10000 ||
                     (SafeRead(g_base + RVA_PAUSE, &p) && p && SafeCopy(p + 4, &why, 4) && !(why & PAUSE_LOAD))))
        {
        } // Its start has just ended, or the script builds the player anew in another suit: the level plays on
        else if (g_myStage != STAGE_LINE)
            StageIs(STAGE_LOADING); // no player yet: the loader or the level's start; only the hooks see the lines
    }
    SelfOverPoll(); // whether this player is dead or at a game over (session.h)
    // The count of lines starts again after 3 s of play or at the menu, so that each load counts its own.
    if (g_myStage == STAGE_LOADING || g_myStage == STAGE_LINE)
        s_play = 0;
    else if (!s_play)
        s_play = now | 1;
    else if (g_startLines && (g_myStage == STAGE_NONE || MsAge(s_play, now) > 3000))
    {
        g_startLines = 0;
        g_slBefore = 0;
    }
    if (g_slEvent == 1)
    {
        g_slEvent = 2;
        InterlockedIncrement(&g_slWaits);
        printf(
            g_partner.stage == STAGE_OVER
                ? "[level] your level is ready and waits for the partner's Continue (at most 20 s)\n"
                : "[level] your level is ready and waits for the partner's, still loading (at most 60 s): both start together\n");
    }
    else if (g_slEvent == 3)
    {
        g_slEvent = 0;
        const bool late = g_partner.seen && (g_partner.stage == STAGE_LOADING || g_partner.stage == STAGE_OVER) &&
                          g_partner.lines < g_startLines;
        if (late) InterlockedIncrement(&g_slLate);
        printf("[level] your level starts after a wait of %.1f s: %s\n", g_slTook / 1000.0,
            late ? "the partner's isn't ready yet, no longer waited for" : "the partner's is ready too");
    }
}
