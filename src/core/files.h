#pragma once
// The game's folder, and the files the co-op mode puts in place of the game's own.
//
// In co-op mode the game's file calls go through here. A file that gamedata.h or wwbank.h built in coop\gen\ is opened
// instead of the game's own; every other path stays as it is. On the way the hooks note which level the game loads and
// the last files it opened (hang.h prints those).
#include "core/base.h"

static wchar_t g_gameDir[MAX_PATH]; // the folder AI.exe is in, with its closing backslash
static size_t g_gameDirLen = 0;

// ---- what coop\gen\ has ----
// what is built before the game opens its files: lowercase, below the game's folder (never destroyed: the hooks outlive
// this DLL's end)
static std::unordered_set<std::wstring>& g_genFiles = *new std::unordered_set<std::wstring>;
static bool (*g_genLevel)(
    const std::wstring& file) = nullptr; // a level's file: built when the level is loaded (gamedata.h)
static wchar_t g_genFirst[24][96]; // The first files that were opened, each once, for the log
static volatile long g_genFirstN = 0;
static SRWLOCK g_genFirstLock = SRWLOCK_INIT;
static void NoteServed(const wchar_t* file)
{
    AcquireSRWLockExclusive(&g_genFirstLock);
    long i = 0;
    while (i < g_genFirstN && wcsncmp(g_genFirst[i], file, 95) != 0) i++;
    if (i == g_genFirstN && i < static_cast<long>(_countof(g_genFirst)))
    {
        wcsncpy_s(g_genFirst[i], file, _TRUNCATE);
        MemoryBarrier();
        g_genFirstN = i + 1;
    }
    ReleaseSRWLockExclusive(&g_genFirstLock);
}

// A path the game asked for -> our file, if there is one. (No file is read here: GetFullPathNameW only looks at the
// current folder.)
static bool MapPath(const wchar_t* path, wchar_t* out, int outLen)
{
    if (!path || !*path || wcschr(path, L'*') || wcschr(path, L'?')) return false; // a search pattern
    wchar_t full[MAX_PATH * 2];
    const DWORD n = GetFullPathNameW(path, MAX_PATH * 2, full, nullptr);
    if (!n || n >= MAX_PATH * 2 || n <= g_gameDirLen || _wcsnicmp(full, g_gameDir, g_gameDirLen) != 0) return false;
    const wchar_t* rel = full + g_gameDirLen;
    std::wstring key(rel);
    for (wchar_t& c : key) c = static_cast<wchar_t>(towlower(c));
    if (!key.compare(0, 9, L"coop\\gen\\")) return false;
    if (!g_genFiles.count(key) && !(g_genLevel && g_genLevel(key))) return false;
    if (swprintf(out, outLen, L"%scoop\\gen\\%s", g_gameDir, rel) < 0) return false;
    NoteServed(rel);
    return true;
}
static bool MapPathA(const char* path, wchar_t* out, int outLen)
{
    wchar_t w[MAX_PATH * 2];
    return path && *path && MultiByteToWideChar(CP_ACP, 0, path, -1, w, MAX_PATH * 2) && MapPath(w, out, outLen);
}

// ---- the level the game is loading, from its script's path: ...\ENV\PRODUCTION\<LEVEL>\WORLD\COMMANDS.PAK ----
static char g_levelName[64] = "";
static volatile long g_levelVer = 0;
static void NoteLevelW(const wchar_t* path)
{
    if (!path) return;
    wchar_t q[MAX_PATH];
    int len = 0;
    for (; path[len] && len < MAX_PATH - 1; len++)
    {
        const wchar_t c = static_cast<wchar_t>(towlower(path[len]));
        q[len] = c == L'/' ? L'\\' : c;
    }
    q[len] = 0;
    if (!wcsstr(q, L"commands.pak")) return;
    const wchar_t* a = wcsstr(q, L"production\\");
    const wchar_t* b = a ? wcsstr(a, L"\\world\\") : nullptr;
    if (!a || !b) return;
    a += 11;
    const int n = static_cast<int>(b - a);
    if (n <= 0 || n >= 63) return;
    char name[64];
    for (int i = 0; i < n; i++) name[i] = static_cast<char>(towupper(a[i]));
    name[n] = 0;
    if (!strcmp(name, g_levelName)) return;
    strcpy_s(g_levelName, name);
    InterlockedIncrement(&g_levelVer);
}

// ---- the last files the game opened, by any thread ----
#define OPEN_RING 8
static const wchar_t* PathForLog(
    const wchar_t* path) // below the game's folder; any other file only by its name, as its path can hold the player's
{
    if (g_gameDirLen && !_wcsnicmp(path, g_gameDir, g_gameDirLen)) return path + g_gameDirLen;
    const wchar_t* slash = wcsrchr(path, L'\\');
    return slash ? slash + 1 : path;
}
struct OpenRec
{
    wchar_t path[160];
    DWORD ms, tid;
};
static OpenRec g_openRing[OPEN_RING];
static volatile long g_openHead = 0;
static volatile DWORD g_lastOpenMs = 0, g_lastOpenTid = 0;
static void NoteOpenW(const wchar_t* path)
{
    if (!path) return;
    OpenRec& o = g_openRing[InterlockedIncrement(&g_openHead) & (OPEN_RING - 1)];
    wcsncpy_s(o.path, path, _TRUNCATE);
    o.ms = GetTickCount();
    o.tid = GetCurrentThreadId();
    g_lastOpenMs = o.ms;
    g_lastOpenTid = o.tid;
}
static void NoteOpenA(const char* path)
{
    if (!path) return;
    wchar_t w[160];
    if (MultiByteToWideChar(CP_ACP, 0, path, -1, w, 160) <= 0) w[0] = 0;
    w[159] = 0;
    NoteOpenW(w);
}

// ---- the hooks ----
typedef HANDLE(WINAPI* tCreateFileW)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
typedef HANDLE(WINAPI* tCreateFileA)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
typedef DWORD(WINAPI* tGetFileAttributesW)(LPCWSTR);
typedef HANDLE(WINAPI* tFindFirstFileW)(LPCWSTR, LPWIN32_FIND_DATAW);
typedef HANDLE(WINAPI* tFindFirstFileExW)(LPCWSTR, FINDEX_INFO_LEVELS, LPVOID, FINDEX_SEARCH_OPS, LPVOID, DWORD);
typedef HANDLE(WINAPI* tFindFirstFileExA)(LPCSTR, FINDEX_INFO_LEVELS, LPVOID, FINDEX_SEARCH_OPS, LPVOID, DWORD);
static tCreateFileW oCreateFileW = nullptr;
static tCreateFileA oCreateFileA = nullptr;
static tGetFileAttributesW oGetFileAttributesW = nullptr;
static tFindFirstFileW oFindFirstFileW = nullptr;
static tFindFirstFileExW oFindFirstFileExW = nullptr;
static tFindFirstFileExA oFindFirstFileExA = nullptr;

static HANDLE WINAPI hCreateFileW(LPCWSTR p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t)
{
    wchar_t m[MAX_PATH * 2];
    const bool mapped = MapPath(p, m, MAX_PATH * 2);
    NoteLevelW(p);
    NoteOpenW(p);
    return oCreateFileW(mapped ? m : p, a, s, sa, c, f, t);
}
static HANDLE WINAPI hCreateFileA(LPCSTR p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t)
{
    wchar_t m[MAX_PATH * 2];
    const bool mapped = MapPathA(p, m, MAX_PATH * 2);
    NoteOpenA(p);
    if (p && (strstr(p, "COMMANDS.PAK") || strstr(p, "commands.pak")))
    {
        wchar_t w[MAX_PATH * 2];
        if (MultiByteToWideChar(CP_ACP, 0, p, -1, w, MAX_PATH * 2)) NoteLevelW(w);
    }
    return mapped ? oCreateFileW(m, a, s, sa, c, f, t) : oCreateFileA(p, a, s, sa, c, f, t);
}
static DWORD WINAPI hGetFileAttributesW(LPCWSTR p)
{
    wchar_t m[MAX_PATH * 2];
    return oGetFileAttributesW(MapPath(p, m, MAX_PATH * 2) ? m : p);
}
static HANDLE WINAPI hFindFirstFileW(LPCWSTR p, LPWIN32_FIND_DATAW d)
{
    wchar_t m[MAX_PATH * 2];
    return oFindFirstFileW(MapPath(p, m, MAX_PATH * 2) ? m : p, d);
}
static HANDLE WINAPI hFindFirstFileExW(
    LPCWSTR p, FINDEX_INFO_LEVELS l, LPVOID d, FINDEX_SEARCH_OPS o, LPVOID f, DWORD fl)
{
    wchar_t m[MAX_PATH * 2];
    return oFindFirstFileExW(MapPath(p, m, MAX_PATH * 2) ? m : p, l, d, o, f, fl);
}
static HANDLE WINAPI hFindFirstFileExA(
    LPCSTR p, FINDEX_INFO_LEVELS l, LPVOID d, FINDEX_SEARCH_OPS o, LPVOID f, DWORD fl)
{
    wchar_t m[MAX_PATH * 2];
    if (l != FindExInfoStandard || !MapPathA(p, m, MAX_PATH * 2)) return oFindFirstFileExA(p, l, d, o, f, fl);
    WIN32_FIND_DATAW w; // the same call with the wide path, and its answer turned back
    const HANDLE h = oFindFirstFileExW(m, l, &w, o, f, fl);
    if (h != INVALID_HANDLE_VALUE && d)
    {
        WIN32_FIND_DATAA* a = static_cast<WIN32_FIND_DATAA*>(d);
        memcpy(a, &w, offsetof(WIN32_FIND_DATAA, cFileName));
        WideCharToMultiByte(CP_ACP, 0, w.cFileName, -1, a->cFileName, MAX_PATH, nullptr, nullptr);
        WideCharToMultiByte(CP_ACP, 0, w.cAlternateFileName, -1, a->cAlternateFileName, 14, nullptr, nullptr);
    }
    return h;
}

static bool FilesInit() // DllMain, co-op mode, before the game opens a file
{
    const MH_STATUS ms = MH_Initialize();
    if (ms != MH_OK && ms != MH_ERROR_ALREADY_INITIALIZED) return false;
    static const struct
    {
        const char* call;
        void *ours, *original;
    } hooks[] = {
        {"CreateFileW", (void*)&hCreateFileW, (void*)&oCreateFileW},
        {"CreateFileA", (void*)&hCreateFileA, (void*)&oCreateFileA},
        {"GetFileAttributesW", (void*)&hGetFileAttributesW, (void*)&oGetFileAttributesW},
        {"FindFirstFileW", (void*)&hFindFirstFileW, (void*)&oFindFirstFileW},
        {"FindFirstFileExW", (void*)&hFindFirstFileExW, (void*)&oFindFirstFileExW},
        {"FindFirstFileExA", (void*)&hFindFirstFileExA, (void*)&oFindFirstFileExA},
    };
    void* at[_countof(hooks)] = {};
    bool all = true; // All of them or none, because they call each other's originals
    for (size_t i = 0; i < _countof(hooks) && all; i++)
        all = MH_CreateHookApiEx(
                  L"kernel32", hooks[i].call, hooks[i].ours, static_cast<void**>(hooks[i].original), &at[i]) == MH_OK;
    if (all) return MH_EnableHook(MH_ALL_HOOKS) == MH_OK;
    for (void* p : at)
        if (p) MH_RemoveHook(p);
    return false;
}
