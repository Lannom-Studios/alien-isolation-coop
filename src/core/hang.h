#pragma once
// The hang record. A game that stops answering leaves no crash record: Windows reports it as "not responding" and the
// player closes it. So a watchdog thread asks the game's window once a second whether it still answers. When it hasn't
// for 10 s, the log gets where these threads are: the window's (the game's main thread), the one that opened a file
// last, the one that ran the engine thread's tick last, and the mod's main loop. This is repeated every 30 s while the
// hang lasts.
//
// A thread is suspended only for the moment it takes to copy its registers and its stack. Listed are the instruction it
// is at and the return addresses on its stack that lie in executable code: the game's as AI+RVA, this DLL's as
// relay+offset, any other module's as base+offset. The last files the game opened follow.
#include "core/crash.h"

static HWND g_gameWnd = nullptr;
static BOOL CALLBACK HangFindWnd(HWND h, LPARAM)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid == GetCurrentProcessId() && IsWindowVisible(h) && !GetWindow(h, GW_OWNER) && h != GetConsoleWindow())
    {
        g_gameWnd = h;
        return FALSE;
    }
    return TRUE;
}
// An address as text: in the game's code, in this DLL, or in another module. Another module is given by its base
// address, because asking for its name would take the loader's lock.
static void HangAddr(uintptr_t v, char* out, int n)
{
    if (v >= g_gameText0 && v < g_gameText1)
    {
        sprintf_s(out, n, "AI+%X", (unsigned)(v - (g_gameText0 - 0x1000)));
        return;
    }
    if (v >= g_selfBase && v < g_selfEnd)
    {
        sprintf_s(out, n, "relay+%X", (unsigned)(v - g_selfBase));
        return;
    }
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(reinterpret_cast<void*>(v), &mbi, sizeof(mbi)) && mbi.AllocationBase)
        sprintf_s(
            out, n, "%08X+%X", (unsigned)(uintptr_t)mbi.AllocationBase, (unsigned)(v - (uintptr_t)mbi.AllocationBase));
    else
        sprintf_s(out, n, "%08X", (unsigned)v);
}
static bool HangIsCode(uintptr_t v)
{
    if (v < 0x10000) return false;
    if ((v >= g_gameText0 && v < g_gameText1) || (v >= g_selfBase && v < g_selfEnd)) return true;
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery(reinterpret_cast<void*>(v), &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT ||
        mbi.Type != MEM_IMAGE)
        return false;
    return (mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
}
static void HangSample(DWORD tid, const char* who) // Watchdog thread: logs where one thread is
{
    if (!tid || tid == GetCurrentThreadId()) return;
    HANDLE th = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, tid);
    if (!th)
    {
        printf("[hang]   %s (thread %u): could not be opened (%u)\n", who, (unsigned)tid, (unsigned)GetLastError());
        return;
    }
    static uint32_t stk[0x1000];
    int n = 0;
    CONTEXT c;
    memset(&c, 0, sizeof(c));
    c.ContextFlags = CONTEXT_FULL;
    bool ok = false;
    if (SuspendThread(th) != (DWORD)-1)
    { // Until it is resumed only copies are made: no printf, no heap, no loader, whose locks the thread may hold
        if (GetThreadContext(th, &c))
        {
            ok = true;
            MEMORY_BASIC_INFORMATION mbi;
            if (VirtualQuery(reinterpret_cast<void*>(c.Esp), &mbi, sizeof(mbi)))
            {
                size_t len = (uintptr_t)mbi.BaseAddress + mbi.RegionSize - c.Esp;
                if (len > sizeof(stk)) len = sizeof(stk);
                if (SafeCopy(c.Esp, stk, (int)len)) n = (int)(len / 4);
            }
        }
        ResumeThread(th);
    }
    CloseHandle(th);
    if (!ok)
    {
        printf("[hang]   %s (thread %u): no context\n", who, (unsigned)tid);
        return;
    }
    char eip[48];
    HangAddr(c.Eip, eip, sizeof(eip));
    printf("[hang]   %s (thread %u) at %s | EAX=%08X EBX=%08X ECX=%08X EDX=%08X ESI=%08X EDI=%08X EBP=%08X ESP=%08X\n",
        who, (unsigned)tid, eip, (unsigned)c.Eax, (unsigned)c.Ebx, (unsigned)c.Ecx, (unsigned)c.Edx, (unsigned)c.Esi,
        (unsigned)c.Edi, (unsigned)c.Ebp, (unsigned)c.Esp);
    char line[700];
    int o = sprintf_s(line, "[hang]     stack:");
    int found = 0;
    for (int k = 0; k < n && found < 40; k++)
    {
        if (!HangIsCode(stk[k])) continue;
        char a[48];
        HangAddr(stk[k], a, sizeof(a));
        o += sprintf_s(line + o, sizeof(line) - o, " %s", a);
        found++;
        if (o > 600)
        {
            printf("%s\n", line);
            o = sprintf_s(line, "[hang]          ");
        }
    }
    printf("%s\n", line);
}
static void HangPoll() // Watchdog thread, once a second
{
    static DWORD s_check = 0, s_since = 0, s_dump = 0;
    const DWORD now = GetTickCount();
    if (now - s_check < 1000) return;
    s_check = now;
    if (!g_gameWnd || !IsWindow(g_gameWnd))
    {
        g_gameWnd = nullptr;
        EnumWindows(HangFindWnd, 0);
        if (!g_gameWnd) return;
    }
    DWORD_PTR r = 0;
    if (SendMessageTimeoutW(g_gameWnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 1500, &r))
    {
        if (s_since && s_dump)
            printf("[hang] the game answers again, after %lu s\n", (unsigned long)((now - s_since) / 1000));
        s_since = 0;
        s_dump = 0;
        return;
    }
    if (!s_since) s_since = now;
    if (now - s_since < 10000 || (s_dump && now - s_dump < 30000)) return;
    s_dump = now;
    const DWORD wt = GetWindowThreadProcessId(g_gameWnd, nullptr);
    printf("[hang] !! THE GAME HAS NOT ANSWERED FOR %lu s -- where its threads are:\n",
        (unsigned long)((now - s_since) / 1000));
    HangSample(wt, "its window's thread (the game's main thread)");
    const DWORD ft = g_lastOpenTid;
    if (ft && ft != wt) HangSample(ft, "the thread that opened a file last");
    if (g_tickTid && g_tickTid != wt && g_tickTid != ft)
        HangSample(g_tickTid, "the thread that ran the relay tick last");
    if (g_mainTid && g_mainTid != wt && g_mainTid != ft) HangSample(g_mainTid, "the relay's own main loop");
    printf("[hang]   the last files the game opened (newest first):\n");
    const long h = g_openHead;
    for (int k = 0; k < OPEN_RING; k++)
    {
        const OpenRec& o = g_openRing[(h - k) & (OPEN_RING - 1)];
        if (!o.ms) continue;
        printf("[hang]     %lu s ago, thread %u: %ls\n", (unsigned long)((now - o.ms) / 1000), (unsigned)o.tid,
            PathForLog(o.path));
    }
}
// The watchdog has a thread of its own, so that the record is written even if the main loop is stuck behind the game
// (in a call to Steam, or in the menu).
static volatile bool g_hangStop = false;
static DWORD WINAPI HangThread(LPVOID)
{
    while (!g_hangStop)
    {
        Sleep(1000);
        __try
        {
            HangPoll();
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }
    return 0;
}
static void HangStart()
{
    static bool s_on = false;
    if (!s_on)
    {
        s_on = true;
        if (HANDLE h = CreateThread(nullptr, 0, HangThread, nullptr, 0, nullptr)) CloseHandle(h);
    }
}
