#pragma once
// Vanilla or co-op.
//
// The game loads this DLL at every start. It is a plain pass-through to Windows' own dxgi.dll unless the start asks for
// co-op: "-coop" on the command line, the updater's note coop\start_coop (Epic's launcher passes no words of ours on to
// the game), a Steam invite (+connect_lobby), or always_coop = 1 in coop.ini. Steam's and Epic's versions of AI.exe are
// known (base.h); with any other one the game starts without co-op, and the player is told why.
//
// In co-op mode DllMain does this, before any of the game's own code runs:
//   - the game's check of its data files is skipped, since it refuses changed ones (in memory only: AI.exe stays as it
//     is);
//   - the main menu gets its MULTIPLAYER item (menu.h);
//   - the files co-op needs are built where they aren't there yet (gamedata.h, wwbank.h), and the file calls are hooked
//     (files.h).
#include "core/files.h"
#include "core/gamedata.h"
#include "menu/menu.h"
#include "audio/wwbank.h"

static bool g_coopMode = false;
static int g_coopModeWhy = 0; // 1 the command line or a Steam invite, 2 coop.ini, 3 the updater's note
static int g_exePatchState[3] = {
    0, 0, 0}; // 1 patched in memory, 2 already patched on disk, -1 other bytes are there (left alone)
static bool g_filesOk = false; // the file calls are hooked
static bool g_iniMenuInject = true; // coop.ini menu_inject = 0: no MULTIPLAYER item
static char g_iniBody[16] = "auto"; // coop.ini partner_body: auto, ellen or taylor

// ---- what became of the files (gamedata.h) ----
static char g_filesText[2][300]; // Two of them: the menu may be reading one while the other is written
// What the lobby tells a player whose files aren't as they should be. Called by DllMain, and by the main loop when a
// level couldn't be built.
static void FilesSay()
{
    const gamedata::State& s = gamedata::g_state;
    bool game = false, mod = false, room = s.tooFull, failed = !g_filesOk;
    for (const gamedata::Group& g : s.groups)
    {
        const long now = g.Now();
        game |= now == gamedata::kGameChanged;
        mod |= now == gamedata::kModDamaged;
        room |= now == gamedata::kNoRoom;
        failed |= now == gamedata::kFailed;
    }
    if (!s.body) (s.bodies[1].sources.empty() ? mod : game) = true;
    char (&say)[300] = g_filesText[g_mpFilesSay == g_filesText[0] ? 1 : 0];
    say[0] = 0;
    if (room)
        strcpy_s(say, "The disk is too full for the co-op files. Free up 5 GB, then start the game again.");
    else if (failed)
        strcpy_s(say, "Some of the co-op files couldn't be made, so co-op won't work right. Start the game again.");
    else if (game && g_addr)
        strcpy_s(say, "Some game files were changed, so co-op won't work right. Let Epic verify the game.");
    else if (game)
        strcpy_s(say, "Some game files were changed, so co-op won't work right. Let Steam verify the game.");
    else if (mod)
        strcpy_s(say, "Part of the co-op mod is missing or damaged, so co-op won't work right. Run its setup again.");
    MemoryBarrier();
    g_mpFilesSay = say;
}
static void GenReport() // the main loop: each part's result, once
{
    const gamedata::State& s = gamedata::g_state;
    static std::vector<char> told;
    static bool started = false;
    bool again = false;
    told.resize(s.groups.size());
    for (size_t i = 0; i < s.groups.size(); i++)
    {
        const gamedata::Group& g = s.groups[i];
        if (told[i] || g.result == gamedata::kLater) continue;
        told[i] = 1;
        if (g.result == gamedata::kBuilt)
            printf(
                "[files] %s: %d of its %d files built from your game's own in %.1f s (once: later they are only checked)\n",
                g.name.c_str(), g.built, g.files, g.ms / 1000.0);
        else if (g.result == gamedata::kCurrent)
            printf("[files] %s: built and current (%d files, %lu ms)\n", g.name.c_str(), g.files, g.ms);
        else
            printf("[files] !! %s: NOT built, so the game's own is used: %s\n", g.name.c_str(), g.message.c_str());
        again |= started && !g.Good();
    }
    started = true;
    if (!again) return;
    FilesSay();
    printf("[mode] !! the player is told in the lobby: \"%s\"\n", g_mpFilesSay);
}

// ---- the game's check of its data files ----
#define RVA_DATA_CHECK 0x374CA0 // VA 0x774CA0: the check
#define RVA_DATA_FINE 0x62E810 // VA 0xA2E810: what its two callers call instead
#define RVA_STR_TEXT 0xE035BC // "TEXT_%s": the names of the text files
static const uint32_t kCheckCalls[2] = {0x3DBFA5, 0x5E8BA6}; // the operands of the two calls
static int PatchBytes(uintptr_t at, const void* from, const void* to, size_t n) // the values of g_exePatchState
{
    void* p = reinterpret_cast<void*>(at);
    DWORD old = 0;
    if (!memcmp(p, to, n)) return 2;
    if (memcmp(p, from, n) || !VirtualProtect(p, n, PAGE_EXECUTE_READWRITE, &old)) return -1;
    memcpy(p, to, n);
    VirtualProtect(p, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, n);
    return 1;
}
static void ApplyExePatches()
{
    const GameBase base = GameHere();
    for (int i = 0; i < 2; i++)
    {
        const uintptr_t at = base + kCheckCalls[i], next = at + 4;
        const uint32_t from = static_cast<uint32_t>((base + RVA_DATA_CHECK) - next),
                       to = static_cast<uint32_t>((base + RVA_DATA_FINE) - next);
        g_exePatchState[i] = PatchBytes(at, &from, &to, 4);
    }
    g_exePatchState[2] = PatchBytes(base + RVA_STR_TEXT, "TEXT_%s", "%s\0\0\0\0", 7);
}

// ---- the command line ----
static bool CmdLineHas(const wchar_t* word)
{
    const wchar_t* cl = GetCommandLineW();
    const size_t n = wcslen(word);
    for (const wchar_t* p = cl; (p = wcsstr(p, word)) != nullptr; p += n)
    {
        const wchar_t before = p > cl ? p[-1] : L' ', after = p[n];
        if ((before == L' ' || before == L'\t' || before == L'"') &&
            (after == 0 || after == L' ' || after == L'\t' || after == L'"'))
            return true;
    }
    return false;
}
// what follows `name` on the command line, or "" (a value with spaces is quoted, or the whole argument is)
static bool CmdLineValue(const wchar_t* name, char* out, int n)
{
    const wchar_t *cl = GetCommandLineW(), *p = wcsstr(cl, name);
    out[0] = 0;
    if (!p) return false;
    wchar_t end = p > cl && p[-1] == L'"' ? L'"' : L' ', value[128];
    int k = 0;
    p += wcslen(name);
    if (*p == L'"')
    {
        end = L'"';
        p++;
    }
    while (p[k] && p[k] != end && k < 127)
    {
        value[k] = p[k];
        k++;
    }
    value[k] = 0;
    if (!k || !WideCharToMultiByte(CP_UTF8, 0, value, -1, out, n, nullptr, nullptr)) out[0] = 0;
    return out[0] != 0;
}

// ---- the updater's note, coop\start_coop ----
// Written just before a launcher is asked for the game, and read as more command line. It stays until the game is up,
// since a game that was started without its launcher ends and comes back through it. After ten minutes it is void.
static char g_startNote[300] = "";
static void StartNotePath(wchar_t* out, size_t n)
{
    swprintf(out, n, L"%scoop\\start_coop", g_gameDir);
}
static void StartNoteRead() // DllMain
{
    wchar_t path[MAX_PATH * 2];
    StartNotePath(path, MAX_PATH * 2);
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &fa)) return;
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    const auto seconds = [](const FILETIME& t) {
        return static_cast<int64_t>((static_cast<uint64_t>(t.dwHighDateTime) << 32 | t.dwLowDateTime) / 10000000u);
    };
    const int64_t age = seconds(now) - seconds(fa.ftLastWriteTime);
    if (age > -60 && age < 600)
    {
        FILE* f = nullptr;
        if (_wfopen_s(&f, path, L"r") != 0 || !f)
            return; // another program holds it: left for the start that comes through the launcher
        if (!fgets(g_startNote, sizeof(g_startNote), f)) g_startNote[0] = 0;
        fclose(f);
    }
    if (!g_startNote[0]) DeleteFileW(path);
}
static void StartNoteWrite(const char*
        words) // Epic's game started with -coop, but not by its launcher: the launcher will start it again without
{
    wchar_t path[MAX_PATH * 2];
    StartNotePath(path, MAX_PATH * 2);
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"w") != 0 || !f) return;
    strcpy_s(g_startNote, words);
    fprintf(f, "%s\n", words);
    fclose(f);
}
static void StartNoteDone() // the game is up
{
    if (!g_startNote[0]) return;
    wchar_t path[MAX_PATH * 2];
    StartNotePath(path, MAX_PATH * 2);
    DeleteFileW(path);
}

// ---- which AI.exe this is: its build stamp and size ----
static const char* g_exeStore = nullptr; // one we don't know: whose it is
static bool ExeKnown() // picks its addresses too, before anything uses one
{
    const char* base = reinterpret_cast<const char*>(GetModuleHandleW(nullptr));
    const IMAGE_NT_HEADERS32* nh =
        reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const DWORD stamp = nh->FileHeader.TimeDateStamp, size = nh->OptionalHeader.SizeOfImage;
    if (stamp == 0x54E3199D && size == 0x01F81000) return true; // Steam's: the addresses in this source are its own
    if (stamp == 0x5FD25676 && size == 0x01F9F000) // Epic's
    {
        g_addrN = static_cast<int>(_countof(kEpicAddr));
        g_addr = kEpicAddr;
        return true;
    }
    g_exeStore = stamp == 0x62952F34 && size == 0x01F9D000 ? "GOG's version" : "a version of the game";
    return false;
}
static DWORD WINAPI ExeUnknownThread(LPVOID) // (a thread of its own: DllMain can't show a window)
{
    char t[400];
    sprintf_s(t,
        "This is %s that the co-op mod doesn't know yet. It works with the Steam and Epic Games versions of Alien: Isolation for now, so the game starts without co-op.",
        g_exeStore);
    MessageBoxA(nullptr, t, "A:I Co-op", MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
    return 0;
}

// ---- two copies of the game on one PC, to test with both players ----
// The game allows one (a named semaphore, looked at in VA 0xA540D0). "-coop1" or "-coop2" lets this one start beside
// another, as the first or the second player here.
static int g_copyPatch = 0; // 1 the game's check is skipped, -1 other bytes are there
static void CopiesInit()
{
    if (CmdLineHas(L"-coop2") || strstr(g_startNote, "-coop2"))
        g_copyNo = 2;
    else if (!CmdLineHas(L"-coop1") && !strstr(g_startNote, "-coop1"))
        return;
    static const unsigned char want[7] = {0x3D, 0xB7, 0, 0, 0, 0x75, 0x18},
                               jump = 0xEB; // cmp eax, ERROR_ALREADY_EXISTS; jne +18
    const uintptr_t at = GameHere() + 0x654116;
    g_copyPatch = !memcmp(reinterpret_cast<void*>(at), want, 7) && PatchBytes(at + 5, want + 5, &jump, 1) == 1 ? 1 : -1;
}

// ---- coop.ini: coop\coop.ini, or else the one in the game's folder ----
static bool IniPath(wchar_t* out, size_t n)
{
    for (const wchar_t* name : {L"coop\\coop.ini", L"coop.ini"})
    {
        swprintf(out, n, L"%s%s", g_gameDir, name);
        if (GetFileAttributesW(out) != INVALID_FILE_ATTRIBUTES) return true;
    }
    return false;
}
static bool IniAlwaysCoop() // also reads the other keys that are needed this early
{
    wchar_t path[MAX_PATH * 2];
    FILE* f = nullptr;
    if (!IniPath(path, MAX_PATH * 2) || _wfopen_s(&f, path, L"r") != 0 || !f) return false;
    char line[256];
    bool on = false;
    while (fgets(line, sizeof(line), f))
    {
        char* key = line;
        while (*key == ' ' || *key == '\t') key++;
        const char* eq = strchr(key, '=');
        if (!eq) continue;
        if (!_strnicmp(key, "always_coop", 11))
            on = atoi(eq + 1) != 0;
        else if (!_strnicmp(key, "menu_inject", 11))
            g_iniMenuInject = atoi(eq + 1) != 0;
        else if (!_strnicmp(key, "voice_engine", 12))
            wwbank::g_npcBus = atoi(eq + 1) == 2;
        else if (!_strnicmp(key, "console", 7))
            g_console = atoi(eq + 1) != 0;
        else if (!_strnicmp(key, "partner_body", 12))
            sscanf_s(eq + 1, " %15s", g_iniBody, static_cast<unsigned>(sizeof(g_iniBody)));
    }
    fclose(f);
    return on;
}

static void ModeInit(HINSTANCE) // DllMain
{
    GetModuleFileNameW(nullptr, g_gameDir, MAX_PATH);
    if (wchar_t* s = wcsrchr(g_gameDir, L'\\')) s[1] = 0;
    g_gameDirLen = wcslen(g_gameDir);
    const bool iniOn = IniAlwaysCoop();
    StartNoteRead();
    const char* cl = GetCommandLineA();
    if (CmdLineHas(L"-coop") || CmdLineHas(L"-coop1") || CmdLineHas(L"-coop2") || (cl && strstr(cl, "+connect_lobby")))
        g_coopModeWhy = 1;
    else if (strstr(g_startNote, "-coop"))
        g_coopModeWhy = 3;
    else if (iniOn)
        g_coopModeWhy = 2;
    g_coopMode = g_coopModeWhy != 0;
    if (!g_coopMode) return;
    if (!ExeKnown())
    {
        g_coopMode = false;
        CloseHandle(CreateThread(nullptr, 0, ExeUnknownThread, nullptr, 0, nullptr));
        return;
    }
    CopiesInit();
    if (g_addr && g_coopModeWhy == 1 && !g_startNote[0])
        StartNoteWrite(CmdLineHas(L"-coop2") ? "-coop2" : CmdLineHas(L"-coop1") ? "-coop1" : "-coop");
    g_menuInject = g_iniMenuInject;
    ApplyExePatches();
    g_menuHooks = InstallMenuHooks(GameHere());
    gamedata::Start(g_gameDir, g_iniBody, g_genFiles);
    wwbank::EnsureAll(g_gameDir, &g_genFiles);
    g_genLevel = gamedata::LevelServed;
    g_filesOk = FilesInit();
    FilesSay();
}
