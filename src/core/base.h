#pragma once
// What every other module uses: the log, reads that survive a bad pointer, the clock, and the addresses of the game.
//
// Every system and SDK header is included here, because printf is redirected to the log further down: a header that
// came after that would get the macro as well.
#include <winsock2.h> // Before Windows.h, which would bring in the older winsock.h
#include <ws2tcpip.h>
#include <mswsock.h>
#include <Windows.h>
#include <bcrypt.h>
#include <winhttp.h>
#include <cstdint>
#include <cstdio>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <ctime>
#include <deque>
#include <share.h> // _SH_DENYNO: the log file can be read while the game runs
#include <intrin.h> // _ReturnAddress
#include <string>
#include <vector>
#include <unordered_set>
#include <unordered_map>
#include <mmsystem.h> // waveOut
#include <mmdeviceapi.h> // This and the next one: WASAPI, for the microphone (mic.h)
#include <audioclient.h>
#include <MinHook.h>
#include "steam/steam_api.h"

#ifndef COOP_BUILD
#define COOP_BUILD 0
#endif

// ---- the log ----
// Every line goes to the file at once and is flushed, because it has to survive a crash. The console gets it from a
// thread of its own, so that a busy log, or a click into the console window (which holds back its output), never slows
// down the thread that printed the line.
static FILE* g_teeFile = nullptr;
static wchar_t g_logPath[MAX_PATH * 2] = L""; // Set by LogOpen
static bool g_console = false; // coop.ini console = 1: the log goes to a console window too
static int g_copyNo = 1; // 2: the second copy of the game on this PC (started with -coop2)
static CRITICAL_SECTION g_logCs;
static volatile long g_logReady = 0;
static HANDLE g_logEvt = nullptr, g_logThread = nullptr;
static char g_logRing[1 << 19];
static size_t g_logW = 0, g_logR = 0; // Bytes written and bytes read so far (guarded by g_logCs). W - R are waiting
static volatile long g_logDropped = 0;
static volatile bool g_logStop = false;
// Bytes this run has written to the file, limited to LOG_RUN_MAX: a level script that runs in circles can repeat one
// line for gigabytes
static volatile long g_logBytes = 0;
#define LOG_RUN_MAX (64L * 1024 * 1024)
static volatile long g_crashing = 0; // CrashFilter is writing its record: nothing else writes to the log any more
static volatile unsigned g_tickFires = 0; // The engine's frames so far, counted in tick.h
static volatile int g_crumb = 0; // The step the engine thread's tick is in (crash.h's Crumb), for the crash record
static DWORD WINAPI LogThreadMain(LPVOID)
{
    static char chunk[32 * 1024];
    for (;;)
    {
        WaitForSingleObject(g_logEvt, 100);
        for (;;)
        {
            EnterCriticalSection(&g_logCs);
            size_t n = g_logW - g_logR;
            if (n > sizeof(chunk)) n = sizeof(chunk);
            for (size_t k = 0; k < n; k++) chunk[k] = g_logRing[(g_logR + k) & (sizeof(g_logRing) - 1)];
            g_logR += n;
            LeaveCriticalSection(&g_logCs);
            if (!n) break;
            fwrite(chunk, 1, n, stdout);
        }
        if (g_logStop) return 0;
    }
}
// The log is <game>\coop\logs\coop.log, or coop_2.log for a second copy of the game on the same PC. The logs of the
// five starts before that are kept as coop.1.log (the newest) to coop.5.log.
static void LogOpen(const wchar_t* gameDir)
{
#ifdef COOP_TEST // A test build appends every start to one file, which the tests can follow
    CreateDirectoryW(L"c:\\tmp", nullptr);
    swprintf_s(g_logPath, L"c:\\tmp\\coop_console%s.log", g_copyNo == 1 ? L"" : L"_2");
    WIN32_FILE_ATTRIBUTE_DATA fa;
    wchar_t prev[MAX_PATH];
    swprintf_s(prev, L"c:\\tmp\\coop_console%s.prev.log", g_copyNo == 1 ? L"" : L"_2");
    if (GetFileAttributesExW(g_logPath, GetFileExInfoStandard, &fa) &&
        (fa.nFileSizeHigh || fa.nFileSizeLow > 8u * 1024 * 1024))
        MoveFileExW(g_logPath, prev, MOVEFILE_REPLACE_EXISTING);
#else
    wchar_t folder[MAX_PATH + 16], older[MAX_PATH * 2], newer[MAX_PATH * 2];
    const wchar_t* copy = g_copyNo == 1 ? L"" : L"_2";
    swprintf_s(folder, L"%scoop\\logs\\", gameDir);
    CreateDirectoryW(folder, nullptr);
    swprintf_s(g_logPath, L"%scoop%s.log", folder, copy);
    for (int k = 5; k > 0; k--)
    {
        swprintf_s(older, L"%scoop%s.%d.log", folder, copy, k);
        swprintf_s(newer, L"%scoop%s.%d.log", folder, copy, k - 1);
        MoveFileExW(k > 1 ? newer : g_logPath, older, MOVEFILE_REPLACE_EXISTING);
    }
#endif
    g_teeFile = _wfsopen(g_logPath, L"a", _SH_DENYNO);
}
static void LogStart()
{
    if (g_logReady || !g_console) return;
    InitializeCriticalSection(&g_logCs);
    g_logEvt = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    g_logThread = CreateThread(nullptr, 0, LogThreadMain, nullptr, 0, nullptr);
    if (g_logThread)
    {
        SetThreadPriority(g_logThread, THREAD_PRIORITY_BELOW_NORMAL);
        MemoryBarrier();
        g_logReady = 1;
    }
}
static void LogStop() // What is waiting reaches the console first
{
    if (!g_logReady) return;
    g_logStop = true;
    SetEvent(g_logEvt);
    if (g_logThread)
    {
        WaitForSingleObject(g_logThread, 2000);
        CloseHandle(g_logThread);
        g_logThread = nullptr;
    }
    g_logReady = 0;
}
static void TeePrintf(const char* fmt, ...)
{
    if (g_crashing) return;
    char line[4096];
    va_list ap;
    va_start(ap, fmt);
    int n = _vsnprintf_s(line, sizeof(line), _TRUNCATE, fmt, ap);
    va_end(ap);
    if (n < 0) n = (int)strlen(line);
    if (g_teeFile && g_logBytes < LOG_RUN_MAX)
    {
        fwrite(line, 1, (size_t)n, g_teeFile);
        if (InterlockedExchangeAdd(&g_logBytes, n) + n >= LOG_RUN_MAX)
            fputs("\n[log] !! 64 MB in this run: no more of it goes to this file (a crash still does)\n", g_teeFile);
        fflush(g_teeFile);
    }
    if (!g_console) return;
    if (!g_logReady)
    {
        fwrite(line, 1, (size_t)n, stdout);
        return;
    }
    EnterCriticalSection(&g_logCs);
    if (g_logW - g_logR + (size_t)n > sizeof(g_logRing))
        InterlockedIncrement(&g_logDropped); // The console is too far behind: only the file has this line
    else
    {
        for (int k = 0; k < n; k++) g_logRing[(g_logW + k) & (sizeof(g_logRing) - 1)] = line[k];
        g_logW += (size_t)n;
    }
    LeaveCriticalSection(&g_logCs);
    SetEvent(g_logEvt);
}
#define printf TeePrintf // The lines of all modules go to the log
struct LogLimit
{ // Prints at most so many lines of one kind in 5 s, then how many more there were. For use by one thread
    DWORD win;
    int n;
    long more;
    bool Take(int most, const char* tag)
    {
        const DWORD now = GetTickCount();
        if (now - win >= 5000)
        {
            win = now;
            n = 0;
            if (more)
            {
                const long m = more;
                more = 0;
                printf("%s ... and %ld more like these, not listed\n", tag, m);
            }
        }
        if (n < most)
        {
            n++;
            return true;
        }
        more++;
        return false;
    }
};

// A time stamp is GetTickCount() | 1, so that 0 can mean "never". It can therefore lie 1 ms in the future, and an age
// has to be signed: as an unsigned number it would then be 0xFFFFFFFF.
static inline bool MsFresh(unsigned long stamp, unsigned long now, long within)
{
    return stamp != 0 && (long)(now - stamp) < within;
}
static inline bool BodyFinite(const float* v, int n, float lim)
{
    for (int k = 0; k < n; k++)
        if (!(fabsf(v[k]) < lim)) return false;
    return true;
} // Whether numbers that came over the network can be a place or an angle (NaN can't)
static inline long MsAge(unsigned long stamp, unsigned long now)
{
    return (long)(now - stamp);
} // -1 is possible, within the stamp's own millisecond

// ---- fault-guarded memory ----
static bool SafeRead(uintptr_t addr, uintptr_t* out)
{
    __try
    {
        *out = *reinterpret_cast<uintptr_t*>(addr);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}
static bool SafeCopy(uintptr_t addr, void* out, int n)
{
    __try
    {
        memcpy(out, reinterpret_cast<const void*>(addr), (size_t)n);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}
// Whether the code at an address is what this source was written for. Checked before a function is hooked or called.
// The callers compare at most 8 bytes at a time and never an absolute operand, because the game is relocated at every
// launch.
static bool BytesAt(uintptr_t addr, const unsigned char* want, int n)
{
    unsigned char got[32];
    if (n > (int)sizeof(got) || !SafeCopy(addr, got, n)) return false;
    return memcmp(got, want, (size_t)n) == 0;
}
// Whether the call (E8) at `at` goes to `to`. The operand of a call is relative and so differs between the versions of
// the game: it can't be compared as bytes.
static bool CallsTo(uintptr_t at, uintptr_t to)
{
    unsigned char op = 0;
    int32_t rel = 0;
    return SafeCopy(at, &op, 1) && op == 0xE8 && SafeCopy(at + 1, &rel, 4) && at + 5 + rel == to;
}

// ---- the clock ----
static double NowSec()
{
    static LARGE_INTEGER f = {};
    LARGE_INTEGER c;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}
static uint32_t NowMs()
{
    return (uint32_t)(uint64_t)(NowSec() * 1000.0);
}

// ---- the game ----
// An address in the game is its base plus an RVA, because the game is relocated at every launch. The comments give VAs:
// RVA = VA - 0x400000.
//
// All RVAs in this source are those of the Steam version. The Epic Games version is the same code linked again, with
// everything in another place: the table in addr_epic.h says where, and GameBase translates. No other module needs to
// know which version it runs in. What the two machines send each other is always in the Steam version's numbers, so a
// Steam player and an Epic player can play together.
struct AddrPair
{
    uint32_t steam, here;
};
#include "core/addr_epic.h"
static const AddrPair* g_addr = nullptr;
static int g_addrN = 0; // g_addr is null in the Steam version. Set in DllMain, before any address is used (mode.h)
static volatile long g_addrMissing = 0; // The last address that was asked for and isn't in the table
static uint32_t AddrHere(uint32_t rva) // The Steam version's RVA -> this version's
{
    if (!g_addr) return rva;
    for (int lo = 0, hi = g_addrN - 1; lo <= hi;)
    {
        const int k = (lo + hi) / 2;
        if (g_addr[k].steam == rva) return g_addr[k].here;
        if (g_addr[k].steam < rva)
            lo = k + 1;
        else
            hi = k - 1;
    }
    InterlockedExchange(&g_addrMissing, (long)rva);
    return 0; // The image's header, where no byte check passes
}
// This version's RVA -> the Steam version's. One that isn't in the table gets the top bit
static uint32_t AddrSteam(uint32_t here)
{
    if (!g_addr) return here;
    for (int k = 0; k < g_addrN; k++)
        if (g_addr[k].here == here) return g_addr[k].steam;
    return here | 0x80000000u;
}
struct GameBase
{ // AI.exe's base in this run. Only adding one of the Steam version's RVAs to it gives an address
    volatile uintptr_t at;
    uintptr_t operator+(uint32_t rva) const { return at + AddrHere(rva); }
    explicit operator bool() const { return at != 0; }
};
static uint32_t operator-(uintptr_t a, const GameBase& b)
{
    return AddrSteam((uint32_t)(a - b.at));
}
static GameBase GameHere()
{
    return GameBase{reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr))};
}

#define RVA_MAIN 0x12F0C88 // VA 0x16F0C88: Main*, the game's root object
#define RVA_SCRIPT_LOCK 0x134EF48 // VA 0x174EF48: the engine's script lock (a recursive CRITICAL_SECTION)
// VA 0x16F194C: points to two sets of bits, the reasons to pause that were asked for and those in force (0: the game
// runs, 0x10: a movie, 0x401: a menu or a load)
#define RVA_PAUSE 0x12F194C
#define PAUSE_WORLD 0x179FF // The reasons that stop the world, as the engine itself tests them (VA 0x78CC90 and others)
#define PAUSE_LOAD 0x400 // The one that a menu and a load have in common, and nothing in play
// VA 0x1827A3C, Steam version only: the game puts the address of RVA_STEAM_CB here as soon as its own SteamAPI_Init is
// through (coop.cpp waits for that)
#define RVA_STEAM_MARK 0x1427A3C
#define RVA_STEAM_CB 0x654320 // VA 0xA54320: one of the game's Steam callbacks
#define OFF_MAIN_CHRMGR 0x08 // Main+8: the character manager
#define OFF_CHRMGR_PLAYERS 0x80 // The character manager's array of players
#define OFF_CHRMGR_PLAYERCOUNT 0x84
static GameBase g_base = {}; // Set by the main loop before the engine thread's tick is hooked
static uintptr_t LocalPlayer() // The local player's Character (players[0]), or 0. Any thread; it only reads
{
    uintptr_t m = 0, cm = 0, arr = 0, pl = 0;
    uint32_t n = 0;
    if (!g_base || !SafeRead(g_base + RVA_MAIN, &m) || !m || !SafeRead(m + OFF_MAIN_CHRMGR, &cm) || !cm) return 0;
    if (!SafeCopy(cm + OFF_CHRMGR_PLAYERCOUNT, &n, 4) || !n || !SafeRead(cm + OFF_CHRMGR_PLAYERS, &arr) || !arr ||
        !SafeRead(arr, &pl))
        return 0;
    return pl;
}
// Whether this machine's world stands still: a movie, a menu, a load. Any thread; it only reads
static bool WorldStands()
{
    uintptr_t p = 0;
    uint32_t why = 0;
    return SafeRead(g_base + RVA_PAUSE, &p) && p && SafeCopy(p + 4, &why, 4) && (why & PAUSE_WORLD);
}
