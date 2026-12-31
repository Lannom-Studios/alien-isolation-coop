#pragma once
// Starts any mission for both players, whatever their saves contain, in a way that the developers left in the game.
//
// VA 0x8139C0(menu, level) starts a level from a clean state, as New game does after its brightness screen: it brings
// up the loading screen, sets the session and the scripts' lasting values as for a new game (VA 0x7BCD40), closes the
// menu's page and queues the level. The loader (VA 0x7DB4B0) then has the level's script begin (VA 0x9315D0) at the
// checkpoint manager's chosen checkpoint (+0x54), or else at the level's first. The manager's list +0x40 holds the
// developers' own starts, debug checkpoints with names, which are in the MISSIONS script of every level. One of them is
// chosen (VA 0x9224C0) right before that call. It sets the mission's number and the spawn place. The level's normal
// opening runs from there, and the mission's script hands out its tools, weapons, blueprints and items.
//
// Like New game, this replaces the player's own checkpoint (Continue) once the game saves. With coop.ini
// relay_mission_start = 0 the lobby lists the missions that this machine's saves have reached instead, but a mission
// that the partner chose still starts.
#include "core/base.h"

#define RVA_FE_START_LEVEL 0x4139C0 // VA 0x8139C0 __thiscall(menu, const char* level), ret 4; the game's own level name
// VA 0x1BE1C4C: a pointer to a pointer to the levels' records, 0x46 bytes each, which begin with the name
// ("Production\Tech_Hub")
#define RVA_LEVEL_TABLE 0x17E1C4C
// VA 0x9315D0 __thiscall(checkpoint manager), plain ret: begin at the chosen checkpoint, or else at the level's first
#define RVA_CP_BEGIN 0x5315D0
#define RVA_CP_DEBUG_NAME 0x5223B0 // VA 0x9223B0 __thiscall(manager, int i) -> const char*, ret 4
#define RVA_CP_DEBUG_CHOOSE 0x5224C0 // VA 0x9224C0 __thiscall(manager, int i), ret 4
#define MS_N 19
struct MissionStart
{
    const char *title, *level, *start;
}; // the title in the game's texts (AI_UI_SAVE_MISSION_n); the level's folder; the developers' name of the start
static const MissionStart kMissions[MS_N] = {
    {"Closing the Book", "BSP_Torrens", ""},
    {"Welcome to Sevastopol", "HAB_Airport", "M4Pt01_FromExterior"},
    {"Encounters", "Tech_Hub", "M06Pt02_FromTransitTunnel"},
    {"Seegson Communications", "Tech_Comms", "M07Pt01_FromTechHub"},
    {"The Quarantine", "SCI_Hub", "M09Pt01_FromTechHub"},
    {"Outbreak", "SCI_HospitalLower", "M10Pt01_FromHospitalUpper"},
    {"Seegson Synthetics", "SCI_AndroidLab", "M11_Pt01_FromHospitalLower"},
    {"Haven", "SCI_Hub", "M12Pt01_From_M11"},
    {"Beacon", "BSP_LV426_Pt01", "M13Pt01_FromHabitation"},
    {"The Trap", "HAB_ShoppingCentre", "M14Pt01_MlHQ_Surveillance"},
    {"Hazard Containment", "HAB_Airport", "M16Pt01_FromSpaceEjectLab"},
    {"A Synthetic Solution", "SCI_Hub", "M21Pt01_FromShoppingCentre"},
    {"Consultation", "Tech_MuthrCore", "M22Pt01_FromScience"},
    {"The Descent", "ENG_ReactorCore", "M25Pt01_FromReactorCore"},
    {"The Message", "SCI_Hub", "M27Pt01_FromReactor"},
    {"Transmission", "Tech_Comms", "M30_Pt01_FromAnesidora"},
    {"Desolation", "HAB_CorporatePent", "M32Pt01_FromComms"},
    {"Tomorrow, Together", "ENG_TowPlatform", "M33Pt01_FromHabAirport"},
    {"Isolation", "BSP_Torrens", "EPILOGUE_FromAirlock"},
};
// g_msCfg: coop.ini relay_mission_start. g_msHooked: the hook is in, and the game's functions look as expected.
static bool g_msCfg = true, g_msHooked = false;
static volatile long g_msWant = 0; // the mission whose start the next level is to begin at (0: none)
static volatile DWORD g_msAt = 0; // when g_msWant was set
enum MsSaid
{
    MS_NOTHING,
    MS_CHOSEN,
    MS_NO_START,
    MS_OTHER_LEVEL
};
static volatile long g_msSaid = MS_NOTHING, g_msSaidOf = 0;
static char g_msNames[900] = ""; // the starts that the level does have, for the main loop's log line

static bool MissionStarts()
{
    return g_msCfg && g_msHooked;
} // true: the lobby offers every mission (false: those that this machine's saves have reached)
static int MissionOf(const char* mode) // the mission in the lobby's "ms:<n>" (2 to 19), or 0
{
    if (strncmp(mode, "ms:", 3)) return 0;
    const char* p = mode + 3;
    int n = 0;
    if (!*p || strlen(p) > 2) return 0;
    for (; *p; p++)
    {
        if (*p < '0' || *p > '9') return 0;
        n = n * 10 + (*p - '0');
    }
    return n >= 2 && n <= MS_N ? n : 0;
}
// The address of a level's own name, such as "Production\Tech_Hub", from its entry in the level list (0: none).
static uintptr_t LevelNameAt(GameBase base, uintptr_t entry)
{
    uintptr_t p = 0, tab = 0;
    uint32_t ix = 0;
    if (!entry || !SafeCopy(entry + 4, &ix, 4) || ix > 255 || !SafeRead(base + RVA_LEVEL_TABLE, &p) || !p ||
        !SafeRead(p, &tab) || !tab)
        return 0;
    return tab + ix * 0x46;
}
static bool LevelIs(uintptr_t name, const char* folder) // whether the name's last part is this folder
{
    char nm[0x47] = "";
    if (!name || !SafeCopy(name, nm, 0x46)) return false;
    nm[0x46] = 0;
    const char* b = strrchr(nm, '\\');
    return !_stricmp(b ? b + 1 : nm, folder);
}
static uintptr_t LevelList(GameBase base)
{
    uintptr_t m = 0, l = 0;
    return SafeRead(base + RVA_MAIN, &m) && m && SafeRead(m + 0x3C, &l) ? l : 0;
}
static uintptr_t LevelNamed(GameBase base, const char* folder)
{
    const uintptr_t l = LevelList(base);
    uint32_t n = 0;
    if (!l || !SafeCopy(l + 0x2D0, &n, 4)) return 0;
    for (uint32_t k = 0; k < n && k < 128; k++)
    {
        uintptr_t e = 0;
        if (SafeRead(l + 0x50 + 4 * k, &e) && LevelIs(LevelNameAt(base, e), folder)) return LevelNameAt(base, e);
    }
    return 0;
}
// Queues a mission's level (UI thread, the difficulty is already set). Returns false if the game has no such level.
// Mission 1 is a new game: the first checkpoint of the first level, started the same way. The menu's own New game would
// show its brightness screen to each player first, and each would begin when through with it.
static bool MissionLaunch(void* menu, int mission)
{
    const GameBase base = GameHere();
    if (mission < 1 || mission > MS_N || !g_msHooked) return false;
    const uintptr_t lv = LevelNamed(base, kMissions[mission - 1].level);
    if (!lv) return false;
    g_msAt = GetTickCount();
    InterlockedExchange(&g_msWant, mission > 1 ? mission : 0); // Mission 1 begins at the level's first checkpoint
    reinterpret_cast<void(__fastcall*)(void*, void*, const char*)>(base + RVA_FE_START_LEVEL)(
        menu, nullptr, reinterpret_cast<const char*>(lv));
    return true;
}

typedef void(__fastcall* tCpBegin)(void* mgr, void* edx);
static tCpBegin oCpBegin = nullptr;
// Chooses a mission's start, right before the loader asks where to begin (the engine's thread). Returns an MsSaid.
static long MissionChoose(void* mgr, int mission)
{
    const MissionStart& ms = kMissions[mission - 1];
    const GameBase base = GameHere();
    const uintptr_t at = reinterpret_cast<uintptr_t>(mgr), l = LevelList(base);
    uintptr_t cur = 0, list = 0;
    uint32_t n = 0;
    size_t o = 0;
    g_msNames[0] = 0;
    if (!l || !SafeRead(l + 0x40, &cur) || !LevelIs(LevelNameAt(base, cur), ms.level)) return MS_OTHER_LEVEL;
    if (!SafeRead(at + 0x40, &list) || !list || !SafeCopy(list + 8, &n, 4)) return MS_NO_START;
    __try
    {
        for (uint32_t i = 0; i < n && i < 256; i++)
        {
            const char* nm = reinterpret_cast<const char*(__fastcall*)(void*, void*, int)>(base + RVA_CP_DEBUG_NAME)(
                mgr, nullptr, (int)i);
            char t[64] = "";
            if (!nm || !SafeCopy(reinterpret_cast<uintptr_t>(nm), t, sizeof(t) - 1)) continue;
            if (!_stricmp(t, ms.start))
            {
                reinterpret_cast<void(__fastcall*)(void*, void*, int)>(base + RVA_CP_DEBUG_CHOOSE)(
                    mgr, nullptr, (int)i);
                return MS_CHOSEN;
            }
            if (o + strlen(t) + 3 < sizeof(g_msNames))
                o += sprintf_s(g_msNames + o, sizeof(g_msNames) - o, "%s%s", o ? ", " : "", t);
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    return MS_NO_START;
}
static void __fastcall hCpBegin(void* mgr, void* edx)
{
    const long want = InterlockedExchange(&g_msWant, 0);
    if (want >= 2 && want <= MS_N)
    {
        const long said = MissionChoose(mgr, (int)want);
        g_msSaidOf = want;
        MemoryBarrier();
        InterlockedExchange(&g_msSaid, said);
    }
    oCpBegin(mgr, edx);
}
static bool InstallMissionHook(GameBase base)
{
    static const unsigned char
        pB[] = {0x55, 0x8B, 0xEC, 0x6A, 0xFF, 0x68},
        pB2[] = {0x8B, 0xF1, 0x83, 0x7E, 0x54,
            0x00}; // push ebp; mov ebp,esp; push -1; push .. ; [+28h] mov esi,ecx; cmp [esi+54h],0
    static const unsigned char pN[] = {0x55, 0x8B, 0xEC, 0x6A, 0xFF, 0x68};
    static const unsigned char pC[] = {0x55, 0x8B, 0xEC, 0x56, 0x57, 0x8B, 0xF9, 0x8B, 0x47,
        0x40}; // push ebp; mov ebp,esp; push esi; push edi; mov edi,ecx; mov eax,[edi+40h]
    static const unsigned char pS[] = {0x56, 0x8B, 0xF1, 0x8B, 0x0D}; // push esi; mov esi,ecx; mov ecx,[loading screen]
    const uintptr_t b = base + RVA_CP_BEGIN;
    if (!BytesAt(b, pB, sizeof(pB)) || !BytesAt(b + 0x28, pB2, sizeof(pB2)) ||
        !BytesAt(base + RVA_CP_DEBUG_NAME, pN, sizeof(pN)) || !BytesAt(base + RVA_CP_DEBUG_CHOOSE, pC, sizeof(pC)) ||
        !BytesAt(base + RVA_FE_START_LEVEL, pS, sizeof(pS)))
        return false;
    g_msHooked = MH_CreateHook(reinterpret_cast<LPVOID>(b), reinterpret_cast<LPVOID>(&hCpBegin),
                     reinterpret_cast<LPVOID*>(&oCpBegin)) == MH_OK &&
                 MH_EnableHook(reinterpret_cast<LPVOID>(b)) == MH_OK;
    return g_msHooked;
}
static void MissionPoll() // the main loop: logs what the loader's call found, and forgets a start that never came
{
    if (const long said = InterlockedExchange(&g_msSaid, MS_NOTHING))
    {
        const long m = g_msSaidOf;
        const MissionStart& ms = kMissions[m - 1];
        if (said == MS_CHOSEN)
            printf("[mission] Mission %ld - %s begins at the developers' start %s\n", m, ms.title, ms.start);
        else if (said == MS_NO_START)
            printf(
                "[mission] !! %s has no start called %s: the level begins at its first checkpoint, maybe another mission's. What it has: %s\n",
                ms.level, ms.start, g_msNames[0] ? g_msNames : "none");
        else
            printf(
                "[mission] !! Mission %ld was to start in %s, but another level was loaded: it begins as it always does\n",
                m, ms.level);
    }
    if (g_msWant && MsAge(g_msAt, GetTickCount()) > 600000) InterlockedExchange(&g_msWant, 0);
}
