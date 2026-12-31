#pragma once
// The crash record. An unhandled exception writes into the log what happened: the exception, its address as module +
// offset, the registers, the return addresses on the stack that lie in the game's code or in this DLL, which thread it
// was, and which step the engine thread's tick was in (g_crumb).
//
// The filter calls nothing of the C runtime. It appends to the log through a handle of its own, formats with wsprintf
// and reads the stack only within its committed range.
//
// The main loop sets the filter again every 5 s. If the game has set a crash handler of its own in between, that one
// runs after this one.
#include "core/base.h"

static HANDLE g_crashLog = INVALID_HANDLE_VALUE;
static LPTOP_LEVEL_EXCEPTION_FILTER g_prevUef = nullptr;
static volatile long g_crashOnce = 0;
static volatile DWORD g_mainTid = 0, g_tickTid = 0;
static uintptr_t g_gameText0 = 0, g_gameText1 = 0, g_selfBase = 0, g_selfEnd = 0;
// The steps of the engine thread's tick (g_crumb): one for each module it calls. kCrumbNames has their names.
enum Crumb
{
    CR_NONE = 0,
    CR_TICK,
    CR_SESSION,
    CR_CHARS_CAPTURE,
    CR_CHARS_APPLY,
    CR_BODY_SAMPLE,
    CR_BODY_PLAY,
    CR_PARTNER_SAMPLE,
    CR_PARTNER_PLAY,
    CR_PARTNER_BODY,
    CR_WEAPONS,
    CR_FOLLOW,
    CR_SENSES,
    CR_HEALTH,
    CR_SPECTATE,
    CR_THROW,
    CR_ITEMS,
    CR_DOORS,
    CR_PROPS,
    CR_HIDES,
    CR_COUNT
};
static const char* const kCrumbNames[CR_COUNT] = {"-", "the relay tick", "the session",
    "capturing the characters' actions", "applying the host's actions", "sampling the NPCs' bodies",
    "playing the host's body stream back", "sampling your own player for the partner",
    "playing the partner's stream back", "placing the partner's body", "replaying the host's NPCs' weapons",
    "playing the host's NPC command results", "reading the host's NPCs' senses of her",
    "setting the health of the host's NPCs' copies or of her body",
    "the spectator mode (the partner's area, the end of the black screen)", "the partner's throw leaving her hand",
    "the shared containers and pickups", "the doors around the partner's body", "what the partner's body holds",
    "the players' hiding places"};
static void CrashWrite(const char* s, int n)
{
    DWORD w = 0;
    if (g_crashLog != INVALID_HANDLE_VALUE && n > 0) WriteFile(g_crashLog, s, (DWORD)n, &w, nullptr);
}
// The name of the module an address lies in, and the offset in that module
static void CrashModName(uintptr_t addr, char* out, int n, uintptr_t* rel)
{
    HMODULE m = nullptr;
    *rel = addr;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCSTR>(addr), &m) &&
        m)
    {
        char path[MAX_PATH];
        DWORD k = GetModuleFileNameA(m, path, MAX_PATH);
        const char* b = path;
        for (DWORD i = 0; i < k; i++)
            if (path[i] == '\\' || path[i] == '/') b = path + i + 1;
        lstrcpynA(out, k ? b : "?", n);
        *rel = addr - reinterpret_cast<uintptr_t>(m);
    }
    else
        lstrcpynA(out, "?", n);
}
static LONG WINAPI CrashFilter(EXCEPTION_POINTERS* ep)
{
    if (ep && ep->ExceptionRecord && ep->ContextRecord && InterlockedExchange(&g_crashOnce, 1) == 0)
    {
        // TeePrintf writes nothing from here on, so no other thread's line lands in the middle of this record
        g_crashing = 1;
        const EXCEPTION_RECORD* er = ep->ExceptionRecord;
        const CONTEXT* c = ep->ContextRecord;
        char buf[600];
        char mod[64];
        uintptr_t rel = 0;
        int n;
        CrashModName(reinterpret_cast<uintptr_t>(er->ExceptionAddress), mod, sizeof(mod), &rel);
        DWORD tid = GetCurrentThreadId();
        int crumb = g_crumb;
        const char* who = tid == g_tickTid   ? "the ENGINE thread, in the relay tick"
                          : tid == g_mainTid ? "our main loop"
                                             : "another thread";
        n = wsprintfA(buf, "\r\n[crash] CRASHED: exception %08X at %s+0x%X on %s (tid %u) | our step: %s\r\n",
            (unsigned)er->ExceptionCode, mod, (unsigned)rel, who, (unsigned)tid,
            (tid == g_tickTid && crumb > 0 && crumb < CR_COUNT) ? kCrumbNames[crumb] : "- (none of ours)");
        CrashWrite(buf, n);
        if (er->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && er->NumberParameters >= 2)
        {
            n = wsprintfA(buf, "[crash]   a %s of address %08X\r\n",
                er->ExceptionInformation[0] == 1   ? "WRITE"
                : er->ExceptionInformation[0] == 8 ? "EXECUTE"
                                                   : "READ",
                (unsigned)er->ExceptionInformation[1]);
            CrashWrite(buf, n);
        }
        n = wsprintfA(buf,
            "[crash]   EAX=%08X EBX=%08X ECX=%08X EDX=%08X ESI=%08X EDI=%08X EBP=%08X ESP=%08X EIP=%08X\r\n",
            (unsigned)c->Eax, (unsigned)c->Ebx, (unsigned)c->Ecx, (unsigned)c->Edx, (unsigned)c->Esi, (unsigned)c->Edi,
            (unsigned)c->Ebp, (unsigned)c->Esp, (unsigned)c->Eip);
        CrashWrite(buf, n);
        // The stack: the return addresses in the game's code and in this DLL's, beginning with the one of the innermost
        // call
        NT_TIB* tib = reinterpret_cast<NT_TIB*>(NtCurrentTeb());
        uintptr_t sp = c->Esp, top = reinterpret_cast<uintptr_t>(tib->StackBase),
                  lim = reinterpret_cast<uintptr_t>(tib->StackLimit);
        if (sp < lim || sp >= top || (sp & 3)) top = sp; // ESP points outside this thread's stack: nothing is read
        if (top - sp > 0x3000) top = sp + 0x3000;
        n = wsprintfA(buf, "[crash]   stack:");
        int found = 0;
        for (uintptr_t p = sp; p + 4 <= top && found < 32; p += 4)
        {
            uintptr_t v = *reinterpret_cast<const uintptr_t*>(p);
            bool game = v >= g_gameText0 && v < g_gameText1, self = v >= g_selfBase && v < g_selfEnd;
            if (!game && !self) continue;
            n += wsprintfA(
                buf + n, " %s+%X", game ? "AI" : "relay", (unsigned)(v - (game ? g_gameText0 - 0x1000 : g_selfBase)));
            found++;
            if (n > 520)
            {
                buf[n++] = '\r';
                buf[n++] = '\n';
                CrashWrite(buf, n);
                n = wsprintfA(buf, "[crash]         ");
            }
        }
        buf[n++] = '\r';
        buf[n++] = '\n';
        CrashWrite(buf, n);
        if (g_crashLog != INVALID_HANDLE_VALUE) FlushFileBuffers(g_crashLog);
    }
    return g_prevUef ? g_prevUef(ep) : EXCEPTION_CONTINUE_SEARCH;
}
static void CrashLogInit() // Main loop, once the log file is open
{
    g_crashLog = CreateFileW(g_logPath, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    HMODULE game = GetModuleHandleW(nullptr), self = nullptr;
    __try
    { // The range of the game's code and that of this DLL, from their PE headers
        const IMAGE_DOS_HEADER* dh = reinterpret_cast<const IMAGE_DOS_HEADER*>(game);
        const IMAGE_NT_HEADERS32* nh =
            reinterpret_cast<const IMAGE_NT_HEADERS32*>(reinterpret_cast<const char*>(game) + dh->e_lfanew);
        g_gameText0 = reinterpret_cast<uintptr_t>(game) + nh->OptionalHeader.BaseOfCode;
        g_gameText1 = g_gameText0 + nh->OptionalHeader.SizeOfCode;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCSTR>(&CrashFilter), &self) &&
            self)
        {
            const IMAGE_DOS_HEADER* sd = reinterpret_cast<const IMAGE_DOS_HEADER*>(self);
            const IMAGE_NT_HEADERS32* sn =
                reinterpret_cast<const IMAGE_NT_HEADERS32*>(reinterpret_cast<const char*>(self) + sd->e_lfanew);
            g_selfBase = reinterpret_cast<uintptr_t>(self);
            g_selfEnd = g_selfBase + sn->OptionalHeader.SizeOfImage;
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    g_prevUef = SetUnhandledExceptionFilter(CrashFilter);
    if (g_prevUef == CrashFilter) g_prevUef = nullptr;
    printf("[crash] crash record armed: a crash writes where it happened into this log (%s)\n",
        g_crashLog != INVALID_HANDLE_VALUE ? "ok" : "the log file could not be opened a second time -- NOT armed");
}
static void CrashFilterKeep() // Main loop, every 5 s: keeps this filter the first one
{
    LPTOP_LEVEL_EXCEPTION_FILTER cur = SetUnhandledExceptionFilter(CrashFilter);
    if (cur && cur != CrashFilter)
    {
        g_prevUef = cur;
        static int s_said = 0;
        if (!s_said++)
            printf("[crash] the game set a crash handler of its own -- the crash record runs first, then it\n");
    }
}
