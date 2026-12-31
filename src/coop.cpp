// The main file of a mod that adds two-player co-op to Alien: Isolation. The mod is a DLL (dxgi.dll) that the game
// loads when it starts.
//
// One of the two machines is the host. Its NPCs and its Alien think for both games: what they do, the damage, and what
// they set off in the level's script goes to the other machine, the client, and is applied there through the engine's
// own functions. On each machine a character of its own shows the other player: the partner's body.
//
// This file has the settings (coop.ini), the main loop and DllMain. The main loop runs on a thread of its own. It
// installs the hooks, and then it looks after the lobby, the link to the other machine and the log. All modules are
// headers that are compiled with this file: core (the log, safe reads, the start, the tick on the engine's thread),
// net, menu, npc, partner, world and audio.
#include "core/base.h"
#include "core/proxy.h"
#include "net/link.h"
#include "core/mode.h"
#include "core/crash.h"
#include "net/session.h"
#include "npc/chars.h"
#include "npc/copies.h"
#include "npc/body.h"
#include "npc/hands.h"
#include "partner/partner.h"
#include "world/bus.h"
#include "npc/weapons.h"
#include "world/follow.h"
#include "world/waits.h"
#include "npc/senses.h"
#include "partner/prey.h"
#include "partner/kills.h"
#include "npc/noise.h"
#include "partner/health.h"
#include "partner/spectate.h"
#include "audio/voicelink.h"
#include "partner/throw.h"
#include "partner/tracker.h"
#include "audio/vox.h"
#include "world/doorprobe.h"
#include "npc/roster.h"
#include "npc/menace.h"
#include "partner/avoid.h"
#include "npc/passby.h"
#include "partner/worldedge.h"
#include "core/startline.h"
#include "core/tick.h"
#include "core/hang.h"
#include "core/telemetry.h"

static HMODULE g_dllHandle = nullptr;
static HANDLE g_singleMutex = nullptr; // One co-op DLL per process

// ---- the settings, from coop.ini (unknown keys are skipped) ----
struct Config
{
    int charsMode, bodyMode, partnerOn, echo, echoFromTest, handsOn, busBridge, ffOn, gunfire, voiceEngine, worldFollow,
        zoneShare, sensesProbe, noiseRelay, healthOn, spectateOn, coverOn, nodesOn, preyOn, worldOn, throwsOn,
        trackerOn, voxOn, scenesOn, doorProbe, doorsOn, itemsOn, spotsOn, hidesOn, deathSync, meleeOn, rosterOn,
        menaceOn, overlapOn, passbyOn, rideOn, startTogether, missionStart, propsOn, propsFlip;
    double echoDelay, ffScale, trackerVol, voxVol;
    int cloud, steamMic;
    char server[200], name[64];
};
static Config LoadConfig()
{
    Config c = {};
    c.charsMode = 2;
    c.bodyMode = 1;
    c.partnerOn = 1;
    c.handsOn = 1;
    c.busBridge = 2;
    c.ffOn = 1;
    c.gunfire = 1;
    c.voiceEngine = 1;
    c.worldFollow = 2;
    c.zoneShare = 1;
    c.sensesProbe = 1;
    c.noiseRelay = 1;
    c.healthOn = 1;
    c.coverOn = 1;
    c.nodesOn = 1;
    c.preyOn = 1;
    c.worldOn = 1;
    c.throwsOn = 1;
    c.trackerOn = 1;
    c.voxOn = 1;
    c.scenesOn = 1;
    c.doorProbe = 1;
    c.itemsOn = 1;
    c.spotsOn = 1;
    c.hidesOn = 1;
    c.doorsOn = 1;
    c.spectateOn = 0; // Off, because there is no revival yet. relay_spectate = 1 on both machines turns it on
    c.meleeOn = 1;
    c.deathSync = 1; // When one player dies, both get the game over (spectate.h)
    c.rosterOn = 1;
    c.menaceOn = 1;
    c.overlapOn = 1;
    c.passbyOn = 1;
    c.rideOn = 1;
    c.startTogether = 1;
    c.missionStart = 1;
    c.propsOn = 4; // What the partner's body holds (props.h): flashlight, guns, tracker, melee tools, ion torch
    c.ffScale = 0.25;
    c.echoDelay = 6.0;
    c.trackerVol = 1.0;
    c.voxVol = 1.0;
    wchar_t path[MAX_PATH * 2];
    c.cloud = 1;
    strcpy_s(c.server, "https://aicoop.lannomstudios.com"); // Cloudflare's relay and the mod's own server (link.h)
    if (!IniPath(path, MAX_PATH * 2)) return c;
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"r") != 0 || !f) return c;
    char line[256];
    while (fgets(line, sizeof(line), f))
    {
        char* k = line;
        while (*k == ' ' || *k == '\t') k++;
        char* eq = strchr(k, '=');
        if (!eq || *k == '#' || *k == ';') continue;
        // A key has to match as a whole, because some keys begin like others (relay_partner and relay_partner_test).
        auto key = [&](const char* name) {
            const size_t n = strlen(name);
            if (_strnicmp(k, name, n)) return false;
            const char* p = k + n;
            while (*p == ' ' || *p == '\t') p++;
            return p == eq;
        };
        auto text = [&](char* out, size_t n) {
            const char* v = eq + 1;
            while (*v == ' ' || *v == '\t' || *v == '"') v++;
            size_t len = strcspn(v, "\r\n\"");
            while (len && (v[len - 1] == ' ' || v[len - 1] == '\t')) len--;
            if (len > n - 1) len = n - 1;
            memcpy(out, v, len);
            out[len] = 0;
        };
        if (key("coop_link"))
        {
            char v[16];
            text(v, sizeof(v));
            c.cloud = _stricmp(v, "steam") ? 1 : 0;
        } // cloud or steam
        else if (key("coop_server"))
        {
            char v[200];
            text(v, sizeof(v));
            if (v[0]) strcpy_s(c.server, v);
        }
        else if (key("player_name"))
            text(c.name, sizeof(c.name)); // The name that the partner sees
        else if (!_strnicmp(k, "relay_chars", 11))
        {
            c.charsMode = atoi(eq + 1);
            if (c.charsMode < 0) c.charsMode = 0;
            if (c.charsMode > 2) c.charsMode = 2;
        }
        else if (!_strnicmp(k, "relay_body", 10))
            c.bodyMode = atoi(eq + 1) ? 1 : 0;
        else if (key("relay_partner_test"))
        {
            if (atoi(eq + 1))
            {
                c.echo = 1;
                c.echoFromTest = 1;
            }
        } // Another name for the echo test
        else if (key("relay_partner"))
            c.partnerOn = atoi(eq + 1) ? 1 : 0;
        else if (key("relay_echo"))
            c.echo = atoi(eq + 1) ? 1 : 0;
        else if (key("relay_hands"))
            c.handsOn = atoi(eq + 1) ? 1 : 0;
        else if (key("bus_bridge"))
        {
            c.busBridge = atoi(eq + 1);
            if (c.busBridge < 0) c.busBridge = 0;
            if (c.busBridge > 2) c.busBridge = 2;
        } // 0 off, 1 counting only, 2 the bridge (bus.h)
        else if (key("friendly_fire"))
            c.ffOn = atoi(eq + 1) ? 1 : 0;
        else if (key("friendly_fire_scale"))
        {
            c.ffScale = atof(eq + 1);
            if (!(c.ffScale >= 0.01)) c.ffScale = 0.01;
            if (c.ffScale > 1.0) c.ffScale = 1.0;
        }
        else if (key("relay_gunfire"))
            c.gunfire = atoi(eq + 1) ? 1 : 0;
        else if (key("voice_mic"))
        {
            char v[16];
            text(v, sizeof(v));
            c.steamMic = !_stricmp(v, "steam");
        } // windows or steam
        else if (key("voice_key"))
        {
            char v[16];
            text(v, sizeof(v));
            if (!coopvoice::SetKey(v))
                printf(
                    "[cfg] voice_key = %s is no key for the microphone (a letter, a digit, F1 to F12, or none): it stays %s\n",
                    v, coopvoice::g_keyName);
        }
        else if (key("voice_engine"))
            c.voiceEngine = atoi(eq + 1) ? 1 : 0;
        else if (key("world_follow"))
        {
            c.worldFollow = atoi(eq + 1);
            if (c.worldFollow < 0) c.worldFollow = 0;
            if (c.worldFollow > 2) c.worldFollow = 2;
        } // 0 off, 1 the client only logs what it would do, 2 live (follow.h)
        else if (key("follow_zone_share"))
            c.zoneShare = atoi(eq + 1) ? 1 : 0;
        else if (key("senses_probe"))
            c.sensesProbe = atoi(eq + 1) ? 1 : 0;
        else if (key("relay_noise"))
            c.noiseRelay = atoi(eq + 1) ? 1 : 0;
        else if (key("relay_health"))
            c.healthOn = atoi(eq + 1) ? 1 : 0;
        else if (key("relay_spectate"))
            c.spectateOn = atoi(eq + 1) ? 1 : 0;
        else if (key("relay_death_sync"))
            c.deathSync = atoi(eq + 1) ? 1 : 0;
        else if (key("relay_melee"))
            c.meleeOn = atoi(eq + 1) ? 1 : 0;
        else if (key("relay_cover"))
            c.coverOn = atoi(eq + 1) ? 1 : 0;
        else if (key("relay_nodes"))
            c.nodesOn = atoi(eq + 1) ? 1 : 0;
        else if (key("relay_prey"))
            c.preyOn = atoi(eq + 1) ? 1 : 0;
        else if (key("relay_world"))
            c.worldOn = atoi(eq + 1) ? 1 : 0;
        else if (key("relay_throws"))
            c.throwsOn = atoi(eq + 1) ? 1 : 0;
        else if (key("relay_tracker"))
            c.trackerOn = atoi(eq + 1) ? 1 : 0;
        else if (key("relay_vox"))
            c.voxOn = atoi(eq + 1) ? 1 : 0;
        else if (key("relay_scenes"))
            c.scenesOn = atoi(eq + 1) ? 1 : 0;
        else if (key("relay_props"))
        {
            c.propsOn = atoi(eq + 1);
            if (c.propsOn < 0) c.propsOn = 0;
            if (c.propsOn > 4) c.propsOn = 4;
        } // 0 to 4: how much of what the partner's body holds is shown (props.h)
        else if (key("relay_props_flip"))
            c.propsFlip = atoi(eq + 1) ? 1 : 0; // For a test: the flashlight's beam the other way round
        else if (key("door_probe"))
            c.doorProbe = atoi(eq + 1) ? 1 : 0;
        else if (key("relay_doors"))
            c.doorsOn = atoi(eq + 1) ? 1 : 0;
        else if (key("relay_spots"))
            c.spotsOn = atoi(eq + 1) ? 1 : 0;
        else if (key("relay_hides"))
            c.hidesOn = atoi(eq + 1) ? 1 : 0;
        else if (key("relay_items"))
            c.itemsOn = atoi(eq + 1) ? 1 : 0;
        else if (key("relay_roster"))
            c.rosterOn = atoi(eq + 1) ? 1 : 0;
        else if (key("relay_menace"))
            c.menaceOn = atoi(eq + 1) ? 1 : 0;
        else if (key("relay_ride"))
            c.rideOn = atoi(eq + 1) ? 1 : 0;
        else if (key("relay_overlap"))
            c.overlapOn = atoi(eq + 1) ? 1 : 0;
        else if (key("relay_passby"))
            c.passbyOn = atoi(eq + 1) ? 1 : 0;
        else if (key("relay_start_together"))
            c.startTogether = atoi(eq + 1) ? 1 : 0;
        else if (key("relay_mission_start"))
            c.missionStart = atoi(eq + 1) ? 1 : 0;
        else if (key("tracker_volume"))
        {
            c.trackerVol = atof(eq + 1);
            if (!(c.trackerVol >= 0.0)) c.trackerVol = 0.0;
            if (c.trackerVol > 4.0) c.trackerVol = 4.0;
        }
        else if (key("vox_volume"))
        {
            c.voxVol = atof(eq + 1);
            if (!(c.voxVol >= 0.0)) c.voxVol = 0.0;
            if (c.voxVol > 4.0) c.voxVol = 4.0;
        }
        else if (key("relay_echo_delay"))
        {
            c.echoDelay = atof(eq + 1);
            if (!(c.echoDelay >= 0.5)) c.echoDelay = 0.5;
            if (c.echoDelay > 30.0) c.echoDelay = 30.0;
        }
    }
    fclose(f);
    printf("[cfg] settings from %ls\n",
        !_wcsnicmp(path, g_gameDir, wcslen(g_gameDir)) ? path + wcslen(g_gameDir) : L"coop.ini");
    return c;
}

// Which build this is, as one text. It starts the log, and tools/package.py looks for it in the DLL.
#define TEXT_OF_(x) #x
#define TEXT_OF(x) TEXT_OF_(x)
#ifdef COOP_TEST
#define COOP_TEST_BUILD ", test build"
#else
#define COOP_TEST_BUILD ""
#endif
static const char* const WHICH_BUILD = "A:I Co-op build " TEXT_OF(COOP_BUILD) COOP_EDITION COOP_TEST_BUILD;

static void MainLoop()
{
    {
        char mn[48];
        sprintf_s(mn, "Local\\AICoopOnce_%lu", GetCurrentProcessId());
        g_singleMutex = CreateMutexA(nullptr, FALSE, mn);
    } // Named after the process, because two copies of the game may run on one PC
    if (g_singleMutex && GetLastError() == ERROR_ALREADY_EXISTS)
    {
        CloseHandle(g_singleMutex);
        g_singleMutex = nullptr;
        return;
    }
    if (g_console)
    {
        AllocConsole();
        FILE* f = nullptr;
        freopen_s(&f, "CONOUT$", "w", stdout);
        setvbuf(stdout, nullptr, _IONBF, 0);
    }
    LogOpen(g_gameDir);
    LogStart();
    g_mainTid = GetCurrentThreadId();
    CrashLogInit();
    HangStart();
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL); // This thread sends and reads the network
    {
        SYSTEMTIME lt;
        GetLocalTime(&lt);
        printf("\n=== %s -- started %04u-%02u-%02u %02u:%02u:%02u ===\n", WHICH_BUILD, lt.wYear, lt.wMonth, lt.wDay,
            lt.wHour, lt.wMinute, lt.wSecond);
    }
    {
        // The DLL is loaded when the process starts, so wait for the engine's Main object. Once it is there, the game
        // is past its launcher's own check, and the updater's note (mode.h) has done its job.
        const GameBase b = GameHere();
        uintptr_t m = 0;
        SafeRead(b + RVA_MAIN, &m);
        if (!m)
        {
            printf("[startup] waiting for the engine to start ...\n");
            while (!m)
            {
                Sleep(100);
                SafeRead(b + RVA_MAIN, &m);
            }
            printf("[startup] engine up\n");
        }
        StartNoteDone();
    }
    { // For the log: how co-op mode was chosen, the patch of the exe in memory, the files and the menu
        static const char* const why[] = {
            "?", "-coop on the command line (or a Steam invite)", "coop.ini always_coop = 1", "the co-op shortcut"};
        static const char* const ps[] = {
            "not applied", "applied in memory", "already patched on disk", "UNEXPECTED BYTES, left alone"};
        auto pst = [](int s) { return ps[s == -1 ? 3 : s]; };
        printf("[mode] co-op (%s) | AI.exe data-integrity check: %s / %s, text names: %s\n", why[g_coopModeWhy],
            pst(g_exePatchState[0]), pst(g_exePatchState[1]), pst(g_exePatchState[2]));
        if (const gamedata::Body* body = gamedata::g_state.body)
            printf(
                "[files] the partner's body: %s (coop.ini partner_body = %s); recipes for %d levels, each built the first time the game loads it (looked at in %lu ms)\n",
                body->folder, g_iniBody, (int)gamedata::g_state.groups.size() - gamedata::g_state.level,
                gamedata::g_state.ms);
        else
            printf(
                "[files] !! no body for the partner: the files it is made from aren't in this copy of the game (coop.ini partner_body = %s)\n",
                g_iniBody);
        if (!g_filesOk) printf("[files] !! the file calls are NOT hooked: nothing of coop\\gen\\ is used\n");
        for (size_t k = gamedata::g_state.level; k < gamedata::g_state.groups.size(); k++)
            if (!gamedata::g_state.groups[k].aheadMessage.empty())
                printf("[files] !! %s will load without the partner's body: %s\n",
                    gamedata::g_state.groups[k].name.c_str(), gamedata::g_state.groups[k].aheadMessage.c_str());
        if (!gamedata::g_state.passedOver.empty())
            printf("[files] !! not taken for the partner's body --%s\n", gamedata::g_state.passedOver.c_str());
        if (gamedata::g_state.tooFull)
            printf("[files] !! this disk has too little room for the levels still to be built\n");
        GenReport();
        if (g_mpFilesSay[0]) printf("[mode] !! the player is told in the lobby: \"%s\"\n", g_mpFilesSay);
        printf(
            "[menu] front-end hooks %d/3 (the movie's calls into the game; the MULTIPLAYER item on each front-end load; its pages each tick) | the code prompt's keyboard %s\n",
            g_menuHooks,
            g_keysOk ? "hooked"
                     : "NOT hooked (the window procedure is not as disassembled): codes can be pasted, not typed");
    }
    Config cfg = LoadConfig();
    {
        char v[200];
        const DWORD n = GetEnvironmentVariableA("COOP_SERVER", v, sizeof(v));
        // For tests, another server (one on this PC, for example). It is named in the environment, or in the start note
        // if a launcher starts the game.
        if (n && n < sizeof(v)) strcpy_s(cfg.server, v);
        if (const char* s = strstr(g_startNote, "server="))
            sscanf_s(s + 7, "%127s", cfg.server, (unsigned)sizeof(cfg.server));
    }
    telemetry::Start(g_gameDir, cfg.server);
    if (g_copyPatch)
        printf(
            "[start] player %d of two on this PC (-coop%d): it has a log of its own | the game's one-copy check %s\n",
            g_copyNo, g_copyNo, g_copyPatch > 0 ? "is off here" : "is NOT as disassembled: !! left alone");
    const bool steam = !g_addr && GetModuleHandleA("steam_api.dll") != nullptr;
    if (steam)
    {
        // Steam gives the player's name, and with coop_link = steam the link. The engine makes its Main object just
        // before it starts Steam, so Steam may not be ready yet. Once it has started, the game stores the address of a
        // callback (at VA 0x7DAD94, and nowhere else): wait for that.
        const uintptr_t mark = GameHere() + RVA_STEAM_MARK, up = GameHere() + RVA_STEAM_CB;
        uintptr_t v = 0;
        const DWORD t0 = GetTickCount();
        while (SafeRead(mark, &v) && v != up && GetTickCount() - t0 < 60000) Sleep(50);
        if (v == up)
        {
            printf("[steam] the game has started Steam (waited %lu ms for it)\n", GetTickCount() - t0);
            for (int i = 0; i < 40 && !coopsteam::Bind(); i++) Sleep(100);
            coopsteam::ReportStatus();
        }
        else
            printf(
                "[steam] !! the game's own start of Steam isn't through after a minute: the mod goes on without it\n");
    }
    else
        printf("[steam] this copy of the game has no Steam\n");
    {
        wchar_t game[MAX_PATH];
        swprintf(game, MAX_PATH, L"%scoop\\coop_game%s.txt", g_gameDir, g_copyNo == 1 ? L"" : L"_2");
        cooplobby::GameFile(game);
    }
    cooplink::g_cloud = cfg.cloud != 0 || !coopsteam::g_ok;
    if (!cfg.cloud && !coopsteam::g_ok)
        printf(
            "[cfg] coop_link = steam needs Steam running, and its version of the game: the link goes through Cloudflare's relay\n");
    if (cooplink::g_cloud)
    { // The link through Cloudflare's relay (link.h)
        wchar_t room[MAX_PATH * 2];
        swprintf(room, MAX_PATH * 2, L"%scoop\\coop_room%s.txt", g_gameDir, g_copyNo == 1 ? L"" : L"_2");
        const bool up = cooplink::OpenCloud(cfg.server, room);
        char epic[128];
        // The player's name, as Epic's launcher gives it to the game
        CmdLineValue(L"-epicusername=", epic, sizeof(epic));
        cooplobby::SetMyName(cfg.name[0]            ? cfg.name
                             : coopsteam::g_friends ? coopsteam::g_friends->GetPersonaName()
                                                    : epic);
        printf(up ? "[link] the co-op link: Cloudflare's relay (coop.ini coop_link = cloud), lobbies on %s\n"
                  : "[link] !! the co-op link could not start (%s): no lobbies\n",
            cfg.server);
    }
    else
        printf("[link] the co-op link: Steam's P2P (coop.ini coop_link = steam)\n");
    {
        // The microphone (mic.h). It is opened only in a lobby or when the other player is there. Two copies of the
        // game on one PC share one microphone and one pair of ears, so it is off at first in the second copy.
        wchar_t mic[MAX_PATH * 2];
        swprintf(mic, MAX_PATH * 2, L"%scoop\\coop_mic%s.txt", g_gameDir, g_copyNo == 1 ? L"" : L"_2");
        coopvoice::MicFile(mic, g_copyNo == 1);
        g_voiceSteam = cfg.steamMic && coopsteam::g_ok;
        if (cfg.steamMic && !g_voiceSteam)
            printf("[cfg] voice_mic = steam needs Steam's version of the game: Windows' microphone is used\n");
        printf("[voice] your voice: %s, switched %s (the Microphone row in a lobby)\n",
            g_voiceSteam ? "Steam's recording (coop.ini voice_mic = steam)" : "the microphone Windows uses for calls",
            coopvoice::MicOn() ? "on" : "off");
        if (coopvoice::g_key)
            printf("[voice] the %s key switches it, in the lobby and in the game\n", coopvoice::g_keyName);
        printf("[voice] in the games you host, the enemies %s your voices (the switch on the Multiplayer page)\n",
            coopvoice::g_hear ? "hear" : "don't hear");
    }
    const GameBase base = GameHere();
    g_base = base;
    printf("[i] AI.exe is %s, base 0x%08X%s\n", g_addr ? "the Epic Games version" : "the Steam version",
        (unsigned)base.at,
        g_addr ? " (crash and hang records below give its own addresses: they differ from the Steam version's)" : "");
    {
        MH_STATUS ms = MH_Initialize();
        (void)ms;
    }
    printf(
        InstallTickHook(base)
            ? "[tick] the relay tick rides NETZ_DISPATCH: it runs on the engine thread every frame\n"
            : "[tick] !! the NETZ_DISPATCH hook did NOT go in (unexpected bytes) -- nothing will run on the engine thread\n");
    printf(InstallCaptureHook(base)
               ? "[chars] the characters' net tick is hooked: the host captures what its NPCs and the Alien do\n"
               : "[chars] !! the NetChar tick hook did NOT go in (unexpected bytes) -- nothing is captured\n");
    g_charsMode = cfg.charsMode;
    { // The client's copies: the hooks (brain, commands, NetChar release, despawn) and the entry points of the actions
        const int hk = InstallCopyHooks(base), se = StartEntriesCheck();
        static const char* const mn[] = {"OFF (coop.ini relay_chars = 0): the client's NPCs keep their own brains",
            "the controller only (relay_chars = 1): copies run CA's own tick, their brains off -- a probe",
            "the relay (relay_chars = 2): the host's actions drive the client's copies"};
        printf(
            "[copy] %s | hooks %d/4 (brain, commands, NetChar release, despawn), action starts %d/%d as disassembled, the agent teleport %s, the way out of the vents %s\n",
            mn[g_charsMode], hk, se, (int)SE_N, g_teleportOk ? "ok" : "NOT as expected (no snaps)",
            g_ventOk ? "ok" : "NOT as disassembled");
        for (int k = 0; k < SE_N; k++)
            if (!g_se[k].ok)
                printf("[copy] !! action start entry %d (VA 0x%X) is not as disassembled: its type goes to idle\n", k,
                    g_se[k].rva + 0x400000);
        printf(
            InstallAnimHook(base)
                ? "[anim] the level's end is hooked: our clips and animation sets go back before the game empties its tables\n"
                : "[anim] !! the level's end is NOT as disassembled: no clip is asked for, copies play what this machine has loaded\n");
        const int gt = InstallGateHooks(base); // After StartEntriesCheck, which reads the bytes that this one hooks
        printf(
            gt == 2
                ? "[copy] the idle gate: the engine's re-sync can't idle a copy out of the host's action (2/2)\n"
                : "[copy] !! the idle gate is %d/2: the engine idles copies out of the host's actions a frame after they start\n",
            gt);
        printf(
            InstallBodyHooks(base)
                ? "[body] the body stream: the host samples its NPCs every %d ms; the client plays them back on the host's timeline and steers its copies through the agent step\n"
                : "[body] !! the agent step's velocity hook did NOT go in (unexpected bytes): the client's copies get no soft correction, only snaps (stream every %d ms)\n",
            BODY_PERIOD_MS);
        g_bodyOn = cfg.bodyMode != 0;
        if (!g_bodyOn)
            printf(
                "[body] coop.ini relay_body = 0: as the host, this machine sends no body stream -- the partner places its copies from CA's own records alone\n");
        { // The hands, stance and head of the host's NPCs on their copies, and the host's teleports
            const int hh = InstallHandsHooks(base);
            g_handsOn = cfg.handsOn != 0;
            printf(
                "[hands] the hands, stance and head: the hands' calls %s, the contexts %s, the dispatcher hold %s | the weapon raised %s, the host's teleports %s%s\n",
                g_handsOk ? "as disassembled" : "NOT as disassembled (the copies' hands are their own)",
                g_ctxOk ? "as disassembled" : "NOT as disassembled (no aware stance)",
                g_holdOk ? "as disassembled" : "NOT as disassembled (the copies' noises and head are their own)",
                (hh & 1) ? "hooked" : "NOT hooked", (hh & 2) ? "hooked" : "NOT hooked (the client blends across them)",
                g_handsOn ? "" : " | coop.ini relay_hands = 0: OFF here (as the client)");
        }
        { // The game's request and event bus between the machines (the damage), and the gunfire of the host's NPCs
            const int bh = InstallBusHooks(base);
            g_busCfg = cfg.busBridge;
            // With a hook missing, the bridge (2) falls back to counting (1), which needs only the hooks on the two
            // posters.
            if ((bh & 15) != 15 && g_busCfg > 1) g_busCfg = (bh & 3) == 3 ? 1 : 0;
            g_ffOn = cfg.ffOn != 0;
            g_ffScale = (float)cfg.ffScale;
            static const char* const bm[3] = {
                "off", "counting only", "the bridge (the host's damage to you, your hits on the host's characters)"};
            printf(
                "[bus] CA's bus: hooks %d/5 (the request poster %s, the event poster %s, the replay gate %s, the flush %s, ApplyDamage %s) | bus_bridge %d: %s | friendly fire %s\n",
                ((bh & 1) != 0) + ((bh & 2) != 0) + ((bh & 4) != 0) + ((bh & 8) != 0) + ((bh & 16) != 0),
                (bh & 1) ? "in" : "NOT in", (bh & 2) ? "in" : "NOT in", (bh & 4) ? "in" : "NOT in",
                (bh & 8) ? "in" : "NOT in", (bh & 16) ? "in" : "NOT in (the partner's hits on you land whole)",
                g_busCfg, bm[g_busCfg],
                !g_ffOn ? "OFF (coop.ini friendly_fire = 0: the partner's hits on you are dropped)" : "on");
            if (g_ffOn)
                printf(
                    "[bus] the partner's hits on you land at %.0f%% of the game's damage (coop.ini friendly_fire_scale)\n",
                    g_ffScale * 100.0f);
            printf(
                InstallGunHerHook(base)
                    ? "[bus] a gun's hit on her that doesn't resolve is priced as a hit on a player\n"
                    : "[bus] !! the guns' unresolved branch is NOT as disassembled: a hit on her that doesn't resolve stays priced as an object's\n");
            { // The game's multiplayer nodes between the machines (nodes.h; the kinds of their messages are in bus.h)
                const bool na = InstallNodeHooks(base);
                g_nodesOn = cfg.nodesOn != 0;
                g_worldOn = cfg.worldOn != 0 && g_nodesOn;
                const bool pa = InstallParticipantHook(base);
                printf(
                    "[nodes] CA's multiplayer nodes: BroadcastTrigger, SyncOnFirstPlayer, SyncOnAllPlayers and NetPlayerCounter bridged (the client's requests to the host, the host's events to the client), the client's \"not host\" %s, the partner in the participant tables %s%s\n",
                    na ? "hooked" : "NOT as disassembled (HostOnlyTrigger and the _host outputs pass on both)",
                    pa ? "hooked"
                       : "NOT as disassembled (SyncOnAllPlayers and NetPlayerCounter count this machine's player alone)",
                    g_nodesOn ? "" : " | coop.ini relay_nodes = 0: off (each machine's own)");
                printf(
                    "[world] the shared world: %d nodes the levels' scripts carry for what one player does to the world (world_beats.h)%s\n",
                    kWorldBeatN,
                    g_worldOn ? "" : " | coop.ini relay_world = 0 (or relay_nodes = 0): OFF, each game's own world");
            }
            {
                // Damage to the partner's body: the engine's raw lookup finds its handle (partner.h), and a hit is
                // priced as one on a player, at the real distance.
                const int rh = InstallHerRawHooks(base), dh = InstallDmgForHooks(base);
                printf(
                    "[bus] her handle in the raw lookup: the lookup %s, the guns' cast %s, the other cast %s | her price: the band's price %s, the guns' fire routine %s\n",
                    (rh & 1) ? "hooked" : "NOT as disassembled", (rh & 2) ? "hooked" : "NOT as disassembled",
                    (rh & 4) ? "hooked" : "NOT as disassembled",
                    (dh & 1) ? "hooked" : "NOT as disassembled (her hits priced as a person's)",
                    (dh & 2) ? "hooked" : "NOT as disassembled (friendly fire priced as a player's)");
            }
            const int wh = InstallWevHooks(base);
            g_wevOn = cfg.gunfire != 0;
            printf(
                wh && g_wevOk
                    ? "[weapons] the host's NPCs' gunfire on their copies: the weapons' events are taken on the host and played on the copies' weapons%s\n"
                    : "[weapons] !! the weapons' event hook is NOT in (unexpected bytes): the copies' weapons stay silent%s\n",
                g_wevOn ? "" : " | coop.ini relay_gunfire = 0: OFF here");
            {
                // The follow layer: what the host's NPCs do to the level's script happens in the client's script too
                // (follow.h).
                const int fb = InstallFollowHooks(base);
                g_followCfg = (wh && (fb & 1)) ? cfg.worldFollow : 0; // Needs the send_message and post_callback hooks
                g_fZoneShare = cfg.zoneShare != 0;
                static const char* const fm[3] = {"off",
                    "shadow (the host sends; the client only logs what it would do)",
                    "live (the host's NPCs move the client's script on)"};
                printf(
                    "[follow] the follow layer: the send_message hook %s, post_callback %s, call_triggers %s (%d rows: start_applied, success, brain nodes), the zone share %s | world_follow %d: %s%s\n",
                    wh ? "in" : "NOT in", (fb & 1) ? "hooked" : "NOT as disassembled",
                    (fb & 2) ? "hooked" : "NOT as disassembled (the command results only)", F_ROWS,
                    (fb & 4) ? "in" : "NOT as disassembled", (int)g_followCfg,
                    fm[g_followCfg < 0 || g_followCfg > 2 ? 0 : g_followCfg],
                    g_fZoneShare ? ""
                                 : " | coop.ini follow_zone_share = 0: the host doesn't keep the partner's area awake");
            }
            { // For the log: whether the host's NPCs can see the partner's body (senses.h)
                const int sh = InstallSensesHooks(base);
                g_snOn = cfg.sensesProbe != 0;
                printf("[senses] the probe of her body in the host's NPCs' senses: the rays' answers %s/%s | %s\n",
                    (sh & 1) ? "seen hooked" : "seen NOT as disassembled",
                    (sh & 2) ? "not seen hooked" : "not seen NOT as disassembled",
                    g_snOn ? "a snapshot every 10 s while she is here (as the host)"
                           : "coop.ini senses_probe = 0: off");
            }
            { // The Alien's kills, the same on both screens (kills.h)
                const int kh = InstallKillHooks(base);
                printf(
                    "[kill] the Alien and her body, as with a player: its choice of an attack %s, its half of the grab %s, hers %s; its step %s, its draw of an animation %s, a swipe's screen %s; attacks at the one who watches %s%s\n",
                    (kh & 1) ? "hooked" : "NOT as disassembled", (kh & 2) ? "hooked" : "NOT as disassembled",
                    (kh & 4) ? "hooked" : "NOT as disassembled", (kh & 8) ? "hooked" : "NOT as disassembled",
                    (kh & 16) ? "the host's" : "NOT as disassembled",
                    (kh & 32) ? "only its victim's" : "NOT as disassembled",
                    (kh & 64) ? "not made" : "NOT as disassembled",
                    (kh & 7) == 7 ? "" : " -- off: she stays a person to it");
            }
            { // The host's Alien hunts the partner's body as it hunts the player (prey.h)
                const int ph = InstallPreyHooks(base);
                g_preyOn = cfg.preyOn != 0;
                auto hk = [&](int bit) { return (ph & bit) ? "hooked" : "NOT as disassembled"; };
                printf(
                    "[prey] the host's Alien and her body: the target's score %s, its validity %s, \"the target is a player\" %s, the flanked-vent attack %s, the androids' choice of an attack %s, what can't be done to her now %s, the flamethrower %s, the stalk's four calls %s%s\n",
                    hk(1), hk(2), hk(4), hk(8), hk(32), (ph & 320) == 320 ? "hooked" : "NOT as disassembled", hk(128),
                    (ph & 16) ? "retargeted" : "NOT as disassembled (the stalk stays on the host's player)",
                    g_preyOn ? "" : " | coop.ini relay_prey = 0: off (the Alien hunts the host's player only)");
            }
            {
                // The Alien's menace gauge (menace.h), the same NPCs on both machines (roster.h), lifts (ride.h), the
                // room for characters (pool.h), bodies that meet (avoid.h, passby.h, overlap.h), and the start of a
                // level or a mission (startline.h, missions.h).
                const int mh = InstallMenaceHooks(base);
                g_menaceOn = cfg.menaceOn != 0 && mh == 2;
                g_rosterOn = cfg.rosterOn != 0;
                printf(
                    "[prey] the menace the client's player gives the host's Alien (it withdraws when it had enough): %s\n",
                    !cfg.menaceOn ? "coop.ini relay_menace = 0: off"
                    : mh == 2     ? "measured on the client, added on the host"
                                  : "!! off: the gauge's functions are NOT as disassembled");
                printf(
                    "[roster] the client's NPCs made the host's (one only here goes, one only the host has is spawned): %s\n",
                    g_rosterOn ? "on" : "coop.ini relay_roster = 0: off");
                g_rideOn = cfg.rideOn != 0;
                if (!g_rideOn)
                    printf("[ride] coop.ini relay_ride = 0: a lift's floor doesn't hold the others' bodies\n");
                {
                    const int pl = InstallPool(base);
                    if (pl != 7)
                        printf(
                            "[chars] !! the engine's 18 places are NOT as disassembled (%d of 7): more characters at once than that end the game\n",
                            pl);
                }
                if (!InstallAvoid(base))
                    printf(
                        "[partner] !! the crowd avoidance is NOT as disassembled: characters near two players on one spot can freeze\n");
                const int pb = InstallPassBy(base, cfg.passbyOn != 0);
                printf("[partner] the two players' bodies: %s\n",
                    !pb            ? "!! solid for each other (a body's layer is NOT as disassembled)"
                    : cfg.passbyOn ? "they pass through each other"
                                   : "coop.ini relay_passby = 0: solid for each other");
                const int ov = InstallOverlap(base, cfg.overlapOn != 0);
                printf("[partner] her body while your camera is inside it: %s\n",
                    !ov             ? "!! drawn (the model's switch is NOT as disassembled)"
                    : cfg.overlapOn ? "not drawn"
                                    : "coop.ini relay_overlap = 0: drawn");
                const bool sl = InstallStartHook(base), bl = InstallScreenHook(base);
                g_linesIn = sl && bl;
                g_startTogether = cfg.startTogether != 0;
                printf("[level] both start a level, and a Continue, together: %s\n",
                    !sl               ? "!! off: the level start is NOT as disassembled"
                    : g_startTogether ? "on (at most 60 s, 20 s for a Continue)"
                                      : "coop.ini relay_start_together = 0: this machine doesn't wait");
                if (!bl)
                    printf(
                        "[level] !! the loader's end is NOT as disassembled: a new game, a mission from the lobby and the next mission start when each machine is ready\n");
                InstallMissionHook(base);
                g_msCfg = cfg.missionStart != 0;
                printf("[mission] any mission can be started from the lobby, without a save: %s\n",
                    !g_msHooked
                        ? "!! off: the level start or the checkpoints are NOT as disassembled (the lobby lists the saves' missions)"
                    : g_msCfg
                        ? "on"
                        : "coop.ini relay_mission_start = 0: the lobby lists the missions of this machine's saves");
            }
            { // The noises of the client's player, made on the host by the partner's body (noise.h)
                const int nh = InstallNoiseHooks(base);
                g_noiseOn = cfg.noiseRelay != 0;
                printf("[noise] the partner's noises for the host's AI: the board's tick %s, its post %s | %s\n",
                    (nh & 1) ? "hooked" : "NOT as disassembled", (nh & 2) ? "hooked" : "NOT as disassembled",
                    !g_noiseOn ? "coop.ini relay_noise = 0: off"
                    : nh == 3  ? "the client sends its player's noises, the host posts them as hers"
                               : "!! off: the hooks aren't both in");
            }
            {
                // Health (of the host's NPCs on their copies, of each player on the body that shows them), spectating,
                // the shared game over, the androids' grabs, and the NPCs' cover.
                const int hh = InstallHealthHook(base);
                g_hpOn = cfg.healthOn != 0 && (hh & 1);
                printf(
                    "[health] health on the other machine (the host's NPCs on their copies, each player on her body): SetHealth %s, Character::Kill %s%s\n",
                    (hh & 1) ? "hooked" : "NOT as disassembled (off)",
                    (hh & 2) ? "hooked (her body dies only with her player)"
                             : "NOT as disassembled (a grab can kill her body here)",
                    cfg.healthOn ? "" : " | coop.ini relay_health = 0: off");
                const int sh = InstallSpectateHooks(base);
                g_specCfg = cfg.spectateOn != 0 && (sh & 1) && g_hpOn;
                printf("[spectate] the spectator mode: the game over's countdown %s, the camera's push %s | %s\n",
                    (sh & 1) ? "hooked" : "NOT as disassembled", (sh & 2) ? "hooked" : "NOT as disassembled",
                    !cfg.spectateOn
                        ? "off (the default until the revival; coop.ini relay_spectate = 1 on both machines turns it on)"
                    : g_specCfg
                        ? "a dead player watches the partner when both machines have it on (the backslash key: stop watching)"
                        : "!! off (the countdown or the health isn't hooked)");
                const bool dw = InstallDeathWatch(base);
                if (!g_dsSaveHook)
                    printf(
                        "[spectate] !! the checkpoints' question isn't as expected: one of your own can still save while you watch your partner die\n");
                // The partner's death is this player's game over too (spectate.h), as soon as this player has seen it
                // to its end.
                g_dsCfg = cfg.deathSync != 0 && (dw || (hh & 2) == 2);
                printf("[death] the death sync: %s\n",
                    !cfg.deathSync ? "coop.ini relay_death_sync = 0: off (a death is each player's own game over)"
                    : !g_dsCfg
                        ? "!! off: neither the game over's call nor Character::Kill is as disassembled (a death is each player's own game over)"
                    : dw
                        ? "when either player dies, the other one sees it to its end, then both get the game over (unless both machines spectate)"
                        : "when either player dies, both get the game over at once (!! the game over's call is NOT as disassembled: the other one can't watch it)");
                {
                    // The androids' strikes and grabs, and the types of action that only this setting adds (copies.h).
                    // All of it or nothing: with a piece missing, a grab would hang or kill.
                    bool se = true;
                    for (const int k : {(int)SE_LISTENER, (int)SE_RAW65, (int)SE_RAW66, (int)SE_70, (int)SE_71,
                             (int)SE_79, (int)SE_PAIR_PUT, (int)SE_PAIR_DEL, (int)SE_PAIR_HAS})
                        se = se && g_se[k].ok;
                    const char* no = !cfg.meleeOn ? "coop.ini relay_melee = 0"
                                     : !se        ? "!! a start of theirs is NOT as disassembled"
                                     : !(g_preyHooks & 32)
                                         ? "!! the androids' choice of an attack is NOT as disassembled"
                                     : !g_hpOn || !(hh & 2) ? "!! it needs relay_health and Character::Kill hooked"
                                     : g_busCfg < 2         ? "it needs bus_bridge = 2"
                                     : cfg.charsMode != 2   ? "it needs relay_chars = 2"
                                                            : nullptr;
                    g_meleeCfg = !no;
                    printf("[grab] the androids' strikes and grabs between the two games (relay_melee): %s%s\n",
                        no ? "off -- " : "on when the partner's is too", no ? no : "");
                }
                g_covOn = cfg.coverOn != 0;
                printf("[cover] the host's NPCs' cover on their copies: the engine's calls %s%s\n",
                    CoverFnsOk() ? "as disassembled" : "!! NOT as disassembled (the copies idle instead)",
                    g_covOn ? "" : " | coop.ini relay_cover = 0: off");
            }
        }
        { // The partner's voice in the game's own sound engine (wwvoice.h)
            const bool wv = InstallWwVoice(base);
            g_wvMode = cfg.voiceEngine;
            printf(
                "[voice] her voice through the game's sound engine: the Audio Input plugin's callbacks %s (the game's own kept behind ours: %s), the bank %s: %s | the game's own post %s%s\n",
                wv ? "hooked" : "NOT hooked (unexpected bytes: our own mixer only)",
                g_gameFill ? "yes" : "not registered yet", wwbank::g_playEvt ? "built" : "NOT built",
                wwbank::g_msg[0] ? wwbank::g_msg : "-",
                g_wvGameOk ? "as disassembled" : "NOT as disassembled (Wwise's post alone)",
                g_wvMode ? "" : " | coop.ini voice_engine = 0: our own mixer only");
        }
        printf(
            InstallHerHandleHook(base)
                ? "[partner] her handle resolves to her body (the senses, the noises, the damage, the actions' targets)\n"
                : "[partner] !! the handle resolver is NOT as disassembled: the game's AI can't see, hear or target her body\n");
        const int ph = InstallPartnerHooks(base);
        printf(
            "[partner] the partner's body: hooks %d/6 (CA's spawn requests logged, the level's body templates, her walk's speeds %s, the crouch entry and exit %s, the nav re-acquire %s)\n",
            ph, g_localVelOk ? "in" : "NOT in (unexpected bytes: her walk crawls)",
            g_crouchOk ? "as disassembled" : "NOT as disassembled (she won't crouch)",
            g_reacqOk ? "in" : "NOT in (unexpected bytes: near the navmesh's edges she is put on it)");
        g_partnerOn = cfg.partnerOn != 0;
        g_echoOn = cfg.echo != 0;
        g_echoDelayMs = (DWORD)(cfg.echoDelay * 1000.0 + 0.5);
        if (!g_partnerOn)
            printf(
                "[partner] coop.ini relay_partner = 0: the partner's body isn't shown here (your own samples still go to them)\n");
        if (g_echoOn)
            printf(
                "[partner] THE ECHO TEST (coop.ini %s): 6 s into a level that has her data, Ellen appears in front of you and then walks your own path %.1f s behind you; the partner's stream is not shown\n",
                cfg.echoFromTest ? "relay_partner_test = 1, now the echo test" : "relay_echo = 1",
                g_echoDelayMs / 1000.0);
        {
            // What comes from the partner's body (throws, the sounds of the tracker, vocal sounds, what it holds) and
            // its story scenes, and then the parts of the level that both players use: doors, hiding places, containers
            // and pickups.
            const int th = InstallThrowHooks(base);
            g_throwOn = cfg.throwsOn != 0 && th == 3; // The partner's throws make both of the hooked calls
            printf("[throw] the partner's throws from her hand: the throw's spawn %s, the place / drop %s%s\n",
                (th & 1) ? "hooked" : "NOT as disassembled (your throws stay yours)",
                (th & 2) ? "hooked" : "NOT as disassembled (your mines and dropped flares stay yours)",
                !cfg.throwsOn ? " | coop.ini relay_throws = 0: off"
                : th != 3     ? " | !! off: both are needed"
                              : "");
            const bool tk = InstallTrackerHook(base, (float)cfg.trackerVol);
            g_trkOn = cfg.trackerOn != 0 && tk;
            if (tk)
                printf(
                    "[trk] the partner's motion tracker from her body: the UI sound helper hooked, %d/%d takes from the game's sounds, volume x%.2f (coop.ini tracker_volume)%s\n",
                    coopsfx::g_loaded, (int)coopsfx::TAKES, cfg.trackerVol,
                    cfg.trackerOn ? "" : " | coop.ini relay_tracker = 0: off");
            else
                printf(
                    "[trk] !! the UI sound helper or the tracker's names are NOT as disassembled: your tracker doesn't reach the partner, theirs is silent here\n");
            const int vh = InstallVoxHooks(base, (float)cfg.voxVol);
            g_voxOn = cfg.voxOn != 0 && vh == 3;
            if (vh == 3)
                printf(
                    "[vox] the partner's vocal sounds from her body: Wwise's post, the duration notification and the end check hooked, volume x%.2f (coop.ini vox_volume)%s\n",
                    cfg.voxVol, cfg.voxOn ? "" : " | coop.ini relay_vox = 0: off");
            else
                printf(
                    "[vox] !! Wwise's post / duration notification / end check are NOT as disassembled (%d/3 in): your pain, grunts and screams don't reach the partner, hers are silent here\n",
                    vh);
            g_scenesOn = cfg.scenesOn != 0;
            printf(
                "[partner] her scene recipes (a story scene the partner plays in first person, drawn on her with her own clips): %d%s\n",
                N_SCENES, g_scenesOn ? "" : " | coop.ini relay_scenes = 0: off (she walks on through a scene)");
            // What the partner's body holds. This comes after the hands, the weapons, the pins and the lookup of the
            // body templates, because it uses them.
            InstallPropsHooks(base, cfg.propsOn, cfg.propsFlip != 0);
            if (cfg.doorProbe)
            { // For the log only
                const int dp = InstallDoorProbe(base);
                g_dpOn = dp > 0;
                printf(
                    dp == 4
                        ? "[doorprobe] the door probe (why doors don't open for her body): a door volume's enter and exit, the sensor's event and the door's evaluation hooked (4/4)\n"
                        : "[doorprobe] !! the door probe: only %d/4 hooks as disassembled\n",
                    dp);
            }
            else
                printf("[doorprobe] coop.ini door_probe = 0: the door probe is off\n");
            { // The doors around the partner's body (doors.h), without a hook of their own
                const int dr = InstallDoors(base, cfg.doorsOn != 0);
                if (!cfg.doorsOn)
                    printf("[doors] coop.ini relay_doors = 0: doors don't know her\n");
                else
                    printf(
                        "[doors] automatic doors, vents' irises, floor vents and lockers around the partner's body: her stand-in %s, the partner's doors %s\n",
                        (dr & 1) ? "ready to be made" : "NOT as disassembled (doors don't open for her body)",
                        dr == 3 ? "on" : "!! off (call_triggers or the pin dispatcher isn't hooked)");
            }
            if (cfg.hidesOn)
            {
                // A hiding place hides either player (hides.h). This comes after the pins, the follow layer, the prey's
                // hooks and the doors, because it needs them.
                const int hd = FollowOutOk() && oPinDispatch && (g_preyHooks & 4) ? InstallHides(base) : 0;
                g_hidesCfg = hd == 31;
                g_hidesHook = g_hidesCfg;
                if (hd == 31)
                    printf(
                        "[hide] hiding places: the host's enemies search, open and attack the partner's as they do your own: on\n");
                else
                    printf(
                        "[hide] !! hiding places: not as disassembled (%d of 31): the enemies search and open only the host's own\n",
                        hd);
            }
            else
                printf(
                    "[hide] coop.ini relay_hides = 0: the enemies search and open only the host's own hiding place\n");
            {
                // Shared containers and placed pickups (items.h). They build on follow.h's hook on call_triggers and on
                // the pins' hook. Their own hook, on the tick of the loot menu, goes in only if those two are there and
                // the containers are switched on.
                const bool ov = cfg.itemsOn && FollowOutOk() && oPinDispatch && InstallItemsHook(base);
                g_itemsCfg = cfg.itemsOn != 0 && FollowOutOk() && oPinDispatch;
                g_itemsOn = g_itemsCfg;
                if (!cfg.itemsOn)
                    printf("[loot] coop.ini relay_items = 0: containers and pickups are each game's own\n");
                else if (!FollowOutOk())
                    printf("[loot] !! call_triggers isn't hooked: containers and pickups are each game's own\n");
                else if (!oPinDispatch)
                    printf(
                        "[loot] !! the pin dispatcher isn't hooked (not as disassembled): containers and pickups are each game's own\n");
                else
                    printf(
                        "[loot] shared containers (whoever opens first draws, takes empty both, one player at a time) and placed pickups (%d kinds, keycards with them): on%s\n",
                        (int)(sizeof(kPickupTypes) / sizeof(kPickupTypes[0])),
                        ov ? ""
                           : " | !! the loot menu's tick is NOT as disassembled: no live takes in an open menu, no lock");
                // The random item spots (spots.h), which build on the containers.
                g_spotsCfg = g_itemsCfg && cfg.spotsOn && InstallSpots(base);
                if (g_itemsCfg)
                    printf(
                        g_spotsCfg
                            ? "[spot] the random items (what a spot draws when its area says so): the same in both games, and gone for both once taken\n"
                        : cfg.spotsOn ? "[spot] !! the random items: not as disassembled -- each game draws its own\n"
                                      : "[spot] coop.ini relay_spots = 0: the random items are each game's own\n");
            }
        }
    }

    while (true)
    {
        while (g_menuTail != g_menuHead)
        { // For the log: the calls that the main menu's movie has made into the game
            const MenuCall& c = g_menuRing[g_menuTail & 63];
            int t = c.type & ~0x40;
            int pg = (t == 5) ? (int)c.d : c.i; // The mod's own pages are shown by name
            const char* ours = !strcmp(c.name, "fe_on_page_changed")
                                   ? (pg == MP_PAGE           ? "  = MULTIPLAYER"
                                         : pg == MP_PAGE_HOST ? "  = MULTIPLAYER > Host game"
                                         : pg == MP_PAGE_JOIN ? "  = MULTIPLAYER > Join game"
                                                              : "")
                                   : "";
            if (!c.argc)
                printf("[menu] %s()\n", c.name);
            else if (t == 3 || t == 2)
                printf("[menu] %s(%d)%s%s\n", c.name, c.i, c.argc > 1 ? " ..." : "", ours);
            else if (t == 5)
                printf("[menu] %s(%g)%s%s\n", c.name, c.d, c.argc > 1 ? " ..." : "", ours);
            else if (t == 6)
                printf("[menu] %s(\"%s\")%s\n", c.name, c.s, c.argc > 1 ? " ..." : "");
            else
                printf("[menu] %s(<type %d>)%s\n", c.name, c.type, c.argc > 1 ? " ..." : "");
            MemoryBarrier();
            g_menuTail++;
        }
        {
            static long s_fl = 0;
            if (g_feLoads != s_fl)
            {
                s_fl = g_feLoads;
                if (g_menuInject)
                    printf(
                        "[menu] front end loaded (%ld) -- MULTIPLAYER item: %s (step %ld; %ld injected, %ld failed%s)\n",
                        g_feLoads,
                        g_mpInjectStep == 1   ? "added"
                        : g_mpInjectStep == 2 ? "already there"
                                              : "FAILED -- HELP shown instead",
                        g_mpInjectStep, g_mpInjected, g_mpInjectFail,
                        g_mpInjectStep <= -100 ? ", a fault: the step x100" : "");
                else
                    printf(
                        "[menu] front end loaded (%ld) -- coop.ini menu_inject = 0: HELP item shown %ld time(s), %ld fault(s)\n",
                        g_feLoads, g_feHelpShown, g_feHelpFaults);
                printf("[menu]   %ld frequent calls (sounds, button names) not listed, %ld dropped\n", g_menuQuiet,
                    g_menuDropped);
            }
        }
        {
            static long s_as = 0;
            if (g_mpAttractSwallowed != s_as)
            {
                s_as = g_mpAttractSwallowed;
                printf("[menu] attract video held off on a multiplayer page (%ld)\n", s_as);
            }
        }
        if (cooplink::g_cloud && !cooplink::Ready())
        { // There is no link this time, and the pages say so
            static bool s_said = false;
            if (!s_said)
            {
                s_said = true;
                cooplobby::g_st = cooplobby::St::Failed;
                strcpy_s(cooplobby::g_err, "The co-op link could not start. Close the game and start it again.");
                MpDescribe();
            }
        }
        if (cooplink::Ready())
        { // The lobby: the actions on its pages, polling, what the pages show, the partner and the role
            static DWORD s_lt = 0, s_jt = 0, s_dt = 0;
            static long s_lv = -1, s_af = 0, s_cuts = 0;
            static bool s_auto = false;
            DWORD now = GetTickCount();
            MpHandle(); // In every pass, so that what is typed shows at once
            if (now - s_lt > 250)
            {
                s_lt = now;
                if (!s_auto)
                {
                    s_auto = true;
                    unsigned long long cl = cooplobby::ConnectLobbyArg();
                    if (cl && cooplink::g_cloud)
                        printf(
                            "[lobby] the game was started from a Steam invite: not used, lobbies have codes now (Multiplayer > Join game)\n");
                    else if (cl)
                    {
                        printf("[lobby] the game was started from a Steam invite: joining that lobby\n");
                        cooplobby::Join(cl, "your friend");
                    }
                }
                if (g_menuPage == MP_PAGE_JOIN && now - s_jt > 2000 && !LocalPlayer())
                {
                    s_jt = now;
                    cooplobby::RefreshJoinable();
                } // The last lobby, or with Steam the friends' lobbies
                cooplobby::Pump(COOP_BUILD);
                {
                    static DWORD s_since = 0; // since when the two have been in this level together
                    if (!LocalPlayer() || !g_levelRunning || !g_partner.seen || !g_partner.inLevel ||
                        MsAge(g_partner.lastMs, now) > 5000 || _stricmp(g_partner.level, g_levelName))
                        s_since = 0;
                    else if (!s_since)
                        s_since = now | 1;
                    cooplobby::Together(s_since && MsAge(s_since, now) > 60000);
                }
                if (cooplobby::g_st == cooplobby::St::In)
                {
                    cooplobby::SetMic(coopvoice::MicCode());
                    if (g_mpHasSave >= 0) cooplobby::SetSave((int)g_mpHasSave);
                } // What the other player's page says about this one
                {
                    // The game's own list of missions, for the host to choose from. It is read once for each load of
                    // the main menu, as soon as MULTIPLAYER is open, so that it is there when the lobby is. It isn't
                    // needed if the mod can start any mission itself (missions.h).
                    static DWORD s_mq = 0;
                    static int s_mtries = 0;
                    static long s_mLoads = -1, s_mver = 0;
                    if (g_mpInjected != s_mLoads)
                    {
                        s_mLoads = g_mpInjected;
                        s_mtries = 0;
                    }
                    if (!MissionStarts() && g_menuPage >= MP_PAGE && !g_mpMissionsMovie && !g_mpWantMissions &&
                        s_mtries < 6 && now - s_mq > 1500)
                    {
                        s_mq = now;
                        s_mtries++;
                        InterlockedExchange(&g_mpWantMissions, 1);
                    }
                    if (g_mpMissionVer != s_mver)
                    {
                        s_mver = g_mpMissionVer;
                        EnterCriticalSection(&g_mpCs);
                        const int mn = g_mpMissionsMovie ? g_mpMissionN : 0;
                        static MpMission ms[MP_MISSIONS];
                        memcpy(ms, g_mpMissions, sizeof(ms));
                        LeaveCriticalSection(&g_mpCs);
                        printf("[lobby] the game lists %d mission checkpoint(s)%s\n", mn,
                            mn             ? ":"
                            : s_mtries < 6 ? " -- asking again"
                                           : "");
                        for (int k = 0; k < mn; k++)
                            printf("[lobby]   %2d. %s  = %s  (%s)\n", k + 1, ms[k].name, ms[k].data, ms[k].desc);
                        MpDescribe();
                    }
                }
                if (cooplobby::g_st == cooplobby::St::In)
                { // The start of the game
                    static bool s_startSent = false;
                    static DWORD s_launchAt = 0;
                    if (cooplobby::IsOwner() && cooplobby::CanStart() && !s_startSent)
                    {
                        s_startSent = true;
                        cooplobby::Start();
                        printf("[lobby] everyone is ready -- starting the game on every machine\n");
                    }
                    if (!cooplobby::AllReady()) s_startSent = false;
                    if (cooplobby::TakeStart())
                    {
                        if (LocalPlayer())
                            printf("[lobby] the host started the game, but you are in a level -- ignored\n");
                        else if (s_launchAt && now - s_launchAt < 20000)
                            printf(
                                "[lobby] the host started the game again within 20 s of the last start -- ignored (a level is loading)\n");
                        else if (!strcmp(cooplobby::g_mode, "cont") && g_mpHasSave == 0)
                        {
                            printf(
                                "[lobby] !! the host chose Continue but this machine has no saved game to continue from -- not started here\n");
                            cooplobby::SetReady(false);
                        }
                        else
                        {
                            s_launchAt = now;
                            const char* md = cooplobby::g_mode;
                            if (!strncmp(md, "cp:", 3))
                            {
                                const char* bar = strchr(md, '|');
                                size_t n = bar ? (size_t)(bar - md - 3) : strlen(md + 3);
                                if (n >= sizeof(g_mpLaunchCp)) n = sizeof(g_mpLaunchCp) - 1;
                                memcpy(g_mpLaunchCp, md + 3, n);
                                g_mpLaunchCp[n] = 0;
                                InterlockedExchange(&g_mpLaunch, 3);
                            }
                            else if (!strcmp(md, "cont"))
                                InterlockedExchange(&g_mpLaunch, 2);
                            else
                            {
                                g_mpLaunchDiff = cooplobby::g_diff;
                                g_mpLaunchMs = MissionOf(md);
                                InterlockedExchange(&g_mpLaunch, g_mpLaunchMs ? 4 : 1);
                            } // g_mpLaunch: 1 a new game, 2 Continue, 3 a checkpoint, 4 a mission from its start
                            printf("[lobby] >>> STARTING: %s%s%s <<<\n", MpModeText(), MpFresh(md) ? " on " : "",
                                MpFresh(md) ? kDiffNames[g_mpLaunchDiff] : "");
                            cooplobby::SetReady(false);
                        }
                    }
                    {
                        static long s_ln = 0, s_lf = 0;
                        if (g_mpLaunched != s_ln)
                        {
                            s_ln = g_mpLaunched;
                            printf("[lobby] the game start went in (%ld)\n", s_ln);
                        }
                        if (g_mpLaunchFaults != s_lf)
                        {
                            s_lf = g_mpLaunchFaults;
                            printf("[lobby] !! the game start FAILED (%ld)%s\n", s_lf,
                                g_mpLaunchMs && !g_msHooked
                                    ? ": this machine can't start missions directly (see [mission] above)"
                                    : "");
                        }
                    }
                }
                // The partner is in the game already: this player came late, or came back after a crash. The main
                // menu's own items take them there.
                g_mpPartnerPlaying = cooplobby::g_st == cooplobby::St::In && !LocalPlayer() && g_partner.seen &&
                                     g_partner.inLevel && now - g_partner.lastMs < 5000;
                if (g_mpPartnerPlaying) strcpy_s(g_mpPartnerLevel, g_partner.level);
                {
                    long want = cooplobby::g_st != cooplobby::St::In ? CAMP_FREE
                                : g_mpPartnerPlaying                 ? CAMP_LOOK
                                                                     : CAMP_OFF;
                    if (g_mpLockWant != want)
                    {
                        g_mpLockWant = want; // Nobody starts alone from a lobby
                        printf("[lobby] the main menu's NEW GAME / CONTINUE / LOAD GAME are %s\n",
                            want == CAMP_OFF    ? "off while you are in the lobby"
                            : want == CAMP_LOOK ? "the game's own: your partner is in the game already"
                                                : "the game's own again");
                    }
                }
                if (cooplobby::g_ver != s_lv)
                {
                    s_lv = cooplobby::g_ver;
                    MpDescribe();
                    static const char* const sn[] = {"none", "creating", "joining", "in a lobby", "failed"};
                    printf("[lobby] %s%s%s | %zu member(s)", sn[(int)cooplobby::g_st],
                        cooplobby::g_st == cooplobby::St::Failed ? ": " : "",
                        cooplobby::g_st == cooplobby::St::Failed ? cooplobby::g_err : "", cooplobby::g_members.size());
                    printf(
                        cooplink::g_cloud ? "\n" : ", %zu friend lobby(ies) to join\n", cooplobby::g_joinable.size());
                    for (auto& m : cooplobby::g_members)
                        printf("[lobby]   %s%s%s  mic %s\n", m.me ? "you" : "the other player",
                            m.owner ? " (host)" : "", m.ready ? "  READY" : "", m.mic[0] ? m.mic : "?");
                    if (cooplobby::g_st == cooplobby::St::In)
                    {
                        printf("[lobby]   setup: %s%s%s\n", MpModeText(), MpFresh(cooplobby::g_mode) ? ", " : "",
                            MpFresh(cooplobby::g_mode) ? kDiffNames[cooplobby::g_diff] : "");
                    }
                    {
                        char mb[16];
                        sprintf_s(mb, "%u", (unsigned)COOP_BUILD);
                        if (cooplobby::g_hostBuild[0] && strcmp(cooplobby::g_hostBuild, mb))
                            printf(
                                "[lobby] !! BUILD MISMATCH: the host runs build %s, you run build %s -- both need the same build\n",
                                cooplobby::g_hostBuild, mb);
                    }
                }
                if (cooplink::g_cloud)
                { // The lobby's host is the host. Outside a lobby each game is its own
                    const bool host = cooplobby::g_st != cooplobby::St::In || cooplobby::IsOwner();
                    if (host != g_isHost)
                    {
                        g_isHost = host;
                        printf("[lobby] role: %s\n", !host ? "CLIENT (the lobby's host hosts)"
                                                     : cooplobby::g_st == cooplobby::St::In ? "HOST"
                                                                                            : "your own game");
                    }
                }
                else if (cooplobby::g_st == cooplobby::St::In)
                {
                    unsigned long long pid = cooplobby::PartnerId();
                    if (pid && (!coopsteam::g_peerSet || coopsteam::g_peer.ConvertToUint64() != pid))
                    {
                        coopsteam::SetPeer(pid);
                        // No names or account numbers go into the log.
                        printf("[lobby] the co-op link now talks to the other player\n");
                    }
                    bool host = cooplobby::g_ownerId == cooplobby::MyId();
                    // A guest who gets the lobby from Steam in the middle of a level hosts from the menu on, because
                    // only a client lets go of the host's copies.
                    if (host != g_isHost && !(host && LocalPlayer()))
                    {
                        g_isHost = host;
                        printf("[lobby] role: %s (the lobby owner hosts)\n", host ? "HOST" : "CLIENT");
                    }
                }
                if (g_mpApplyFails != s_af)
                {
                    s_af = g_mpApplyFails;
                    printf("[menu] !! building a multiplayer page stopped at step %ld (%ld so far)\n", g_mpApplyStep,
                        s_af);
                }
            }
            if (g_menuPage >= MP_PAGE && now - s_dt >= 100)
            {
                s_dt = now;
                MpDescribe();
            } // Shows who is talking, that the code was copied, and what the partner does
            if (g_mpCuts != s_cuts)
            {
                s_cuts = g_mpCuts;
                static char s_said[sizeof(g_mpCutLast)] = "";
                if (strcmp(s_said, g_mpCutLast))
                {
                    strcpy_s(s_said, g_mpCutLast);
                    printf("[menu] !! a text was cut to fit its row: \"%s\"\n", s_said);
                }
            }
            {
                static long s_lw = 0;
                static DWORD s_lwt = 0;
                if (g_mpWrites != s_lw && now - s_lwt > 30000)
                {
                    s_lwt = now;
                    s_lw = g_mpWrites;
                    printf("[menu] the multiplayer pages: %ld built, %ld rows written in place, %ld polls so far\n",
                        g_mpBuilds, s_lw, g_mpPolls);
                }
            }
        }

        { // For the log: the files served from coop\gen as the game opens them, the first ones by name
            static long s_served = 0;
            for (; s_served < g_genFirstN; s_served++)
                printf("[files] served from coop\\gen\\ %ls%s\n", g_genFirst[s_served],
                    s_served + 1 == _countof(g_genFirst) ? " (any more aren't listed)" : "");
        }
        {
            static long s_lv = 0;
            if (g_levelVer != s_lv)
            {
                s_lv = g_levelVer;
                printf("[level] loading %s\n", g_levelName);
            }
        }
        GenReport();
        {
            static long s_am = 0;
            if (g_addrMissing != s_am)
            {
                s_am = g_addrMissing;
                printf(
                    "[i] !! no address for Steam's RVA 0x%X in this version of the game (the table in addr_epic.h lacks it)\n",
                    (unsigned)s_am);
            }
        }
        {
            // For the log: the engine's spawn requests (the first 3 of a level in full), the level's body templates,
            // and the character slots.
            static long s_lvS = -1;
            static int s_full = 0;
            SpawnSample s;
            if (g_levelVer != s_lvS)
            {
                s_lvS = g_levelVer;
                s_full = 0;
            }
            while (SpawnTake(&s))
            {
                SpawnPrint(s, s_full < 3);
                s_full++;
            }
            static long s_mv = 0;
            if (g_modelVer != s_mv)
            {
                s_mv = g_modelVer;
                char line[700];
                int o = sprintf_s(line, "[partner] body templates in %s:", g_levelName);
                for (int k = 0; k < N_MODELS && o < 640; k++)
                    o += sprintf_s(line + o, sizeof(line) - o, " %s %s;", kModels[k] + 13,
                        g_modelHave[k] > 0    ? "yes"
                        : g_modelHave[k] == 0 ? "no"
                                              : "(fault)");
                printf("%s\n", line);
            }
            static DWORD s_slT = 0;
            static char s_slLast[200] = "";
            const DWORD nowS = GetTickCount();
            if (LocalPlayer() && nowS - s_slT >= 10000)
            {
                s_slT = nowS;
                char sl[200];
                SlotCensus(sl, sizeof(sl));
                if (sl[0] && strcmp(sl, s_slLast))
                {
                    strcpy_s(s_slLast, sl);
                    printf("[partner] characters: %s\n", sl);
                }
            }
        }
        MissionPoll();
        StartPoll(); // How far this machine's start of a level is (startline.h), for the status message
        if (cooplink::Ready())
        {
            cooplink::Pump();
            SessionPoll();
        }
        { // The host captures while the partner is in the same level as the host's own player
            // To begin, it takes a status from the last 5 s. Once it runs, it goes on through 15 s without one:
            // otherwise a short gap would let go of every copy, and the NPCs' own brains would take over.
            const bool on = g_isHost && cooplink::HasPeer() && g_partner.seen && g_partner.inLevel &&
                            GetTickCount() - g_partner.lastMs < (g_capOn ? 15000u : 5000u) && LocalPlayer() &&
                            !_stricmp(g_partner.level, g_levelName);
            if (on != g_capOn)
            {
                g_capOn = on;
                printf(on ? "[chars] capturing: your NPCs' and the Alien's actions go to the partner\n"
                          : "[chars] not capturing (the partner isn't in your level)\n");
            }
            { // Both machines send the actions of their own player while the partner is in the same level
                const bool self = cooplink::HasPeer() && g_partner.seen && g_partner.inLevel &&
                                  GetTickCount() - g_partner.lastMs < (g_capSelf ? 15000u : 5000u) && LocalPlayer() &&
                                  !_stricmp(g_partner.level, g_levelName);
                if (self != g_capSelf)
                {
                    g_capSelf = self;
                    printf(self ? "[partner] sending your own player's actions to the partner\n"
                                : "[partner] not sending your player's actions (the partner isn't in your level)\n");
                }
            }
            // The partner's body (its spawn, its stream, its despawn), and this player's samples for the partner's
            // machine.
            PartnerBodyPoll(g_capSelf);
            PartnerSend(cooplink::Ready() && g_capSelf);
            if (g_echoOn) PartnerEchoPump();
            PartnerStatsLine();
            if (cooplink::Ready())
            {
                CharsSend();
                BodySend();
            }
            BusPump();
            BusLogPump(); // The bus: its mode, the ids, what is to be sent, its log lines
            NodesLogPump(); // The multiplayer nodes: their self-test and the list of participants
            WaitsPump(cooplink::Ready() && cooplink::HasPeer()); // What waits for both players
            if (g_isHost) WevSend(); // What the weapons of the host's NPCs do
            FollowPoll(); // The follow layer: its mode, what the host captures, what the client holds back
            if (g_isHost) FollowHostPump(g_fCapOn);
            FollowLogPump();
            SensesLogPump(); // How the host's NPCs sense the partner's body
            NoisePoll(g_capSelf);
            if (!g_isHost) NoiseSend(); // The noises of the client's player, for the host's NPCs
            HealthSend();
            SpectatePoll();
            DeathSyncPoll();
            {
                const bool lk = cooplink::Ready() && g_capSelf;
                ThrowPump(lk);
                PropsPump(lk);
                TrackerPump(lk);
                VoxPump(lk);
            } // Throws, what the hands hold, the sounds of the tracker, vocal sounds
            if (g_dpOn) DoorProbeTick(); // The lines of the door probe
            if (g_itemsOn)
            {
                ItemsPump(cooplink::Ready() && g_capSelf && ItemsOn());
                SpotsPump(g_itemsLink);
            } // Containers, placed pickups and random items
            if (g_herEntCfg) DoorsPump(cooplink::Ready() && g_capSelf && DoorsOn()); // Doors, floor vents, lockers
            if (g_hidesCfg) HidesPump(cooplink::Ready() && g_capSelf && HidesOn()); // The players' hiding places
            {
                // The client's NPCs wait for the host from their first tick on, also while the host's level is still
                // loading.
                const bool ph = !g_isHost && g_charsMode == 2 && cooplink::HasPeer() && g_partner.seen &&
                                g_partner.host && GetTickCount() - g_partner.lastMs < (g_preHold ? 15000u : 5000u) &&
                                g_levelName[0] && _stricmp(g_levelName, "FRONTEND") &&
                                !_stricmp(g_partner.level, g_levelName);
                if (ph != g_preHold)
                {
                    g_preHold = ph;
                    printf(
                        ph ? "[copy] the host is in or loading your level: your NPCs wait for it (their brains and script commands held until the host's actions drive them)\n"
                           : "[copy] your NPCs are your own again (the host isn't in or loading your level)\n");
                }
            }
            { // How long this machine's level takes to load, and from when on its script runs (g_levelRunning)
                static long s_lv = -1;
                static DWORD s_t0 = 0, s_tPl = 0;
                static long s_pins0 = 0;
                static bool s_said = false;
                static uint32_t s_gf = 0xFFFFFFFFu, s_pz = 0xFFFFFFFFu;
                static int s_phaseLines = 0;
                const DWORD nowL = GetTickCount();
                if (g_levelVer != s_lv)
                {
                    s_lv = g_levelVer;
                    s_t0 = nowL;
                    s_tPl = 0;
                    s_said = false;
                    g_levelRunning = false;
                    s_gf = s_pz = 0xFFFFFFFFu;
                    s_phaseLines = 0;
                }
                if (!s_tPl && LocalPlayer())
                {
                    s_tPl = nowL | 1;
                    s_pins0 = g_pinRuns;
                }
                const bool inLevel = g_levelName[0] && _stricmp(g_levelName, "FRONTEND");
                if (s_tPl && !s_said && g_pinRuns - s_pins0 >= 100 && inLevel)
                {
                    s_said = true;
                    g_levelRunning = true;
                    uintptr_t m = 0, dd = 0;
                    uint32_t diff = 0xFFFFFFFFu; // The difficulty: *(*(Main+0x88)+0x28)
                    if (SafeRead(g_base + RVA_MAIN, &m) && m && SafeRead(m + 0x88, &dd) && dd)
                        SafeCopy(dd + 0x28, &diff, 4);
                    printf(
                        "[level] %s: your player %.1f s into the load; the level's script running (100 dispatches) %.1f s in%s | difficulty %d\n",
                        g_levelName, (s_tPl - s_t0) / 1000.0, (nowL - s_t0) / 1000.0,
                        g_partner.seen && !_stricmp(g_partner.level, g_levelName)
                            ? (g_partner.inLevel ? " | the partner: in it" : " | the partner: loading it")
                            : "",
                        (int)diff);
                }
                if (inLevel && nowL - s_t0 < 300000 && s_phaseLines < 40)
                {
                    // For the log, the phases of a load (at most 40 lines): the state of the game flow, at
                    // *(Main+0x48)+8, and the reasons of the pause, at *(0x16F194C).
                    uintptr_t m = 0, gf = 0, ps = 0;
                    uint32_t st = 0xFFFFFFFEu, pw[2] = {0xFFFFFFFEu, 0xFFFFFFFEu};
                    if (SafeRead(g_base + RVA_MAIN, &m) && m && SafeRead(m + 0x48, &gf) && gf) SafeCopy(gf + 8, &st, 4);
                    if (SafeRead(g_base + RVA_PAUSE, &ps) && ps) SafeCopy(ps, pw, 8);
                    const uint32_t pz = pw[1];
                    char ask[32] = "";
                    // Only the reasons in force count (WorldStands in base.h). Those asked for are added to the line if
                    // they differ.
                    if (pw[0] != pz) sprintf_s(ask, " (asked for: %08X)", pw[0]);
                    if (st != s_gf || pz != s_pz)
                    {
                        printf("[level] %.1f s into the load: the game flow's state %d, the pause's reasons %08X%s%s\n",
                            (nowL - s_t0) / 1000.0, (int)st, pz, ask, LocalPlayer() ? " (your player is in)" : "");
                        s_gf = st;
                        s_pz = pz;
                        s_phaseLines++;
                    }
                }
            }
            // This player can press Continue before the host does. This level is then back at its checkpoint while the
            // host's still shows its game over, and the host's NPCs, which stand where they stood at the death, don't
            // belong to it. So there are no copies of them until the host is back in play. This level's own NPCs wait
            // meanwhile.
            static bool s_wasDead = false, s_ahead = false;
            {
                const uintptr_t me = LocalPlayer();
                // Both also hold for a player who is at the game over without being dead.
                const bool dead = g_selfOver,
                           there = g_partner.seen && PartnerOver() && GetTickCount() - g_partner.lastMs < 15000;
                if (dead)
                    s_wasDead = true;
                else if (me && s_wasDead)
                {
                    s_wasDead = false;
                    if (there && !g_isHost)
                    {
                        s_ahead = true;
                        printf("[copy] you're back before the host: your NPCs wait until the host is back too\n");
                    }
                }
                if (s_ahead && (!me || dead || !there))
                {
                    s_ahead = false;
                    printf("[copy] no longer ahead of the host\n");
                }
            }
            // The client: the host's NPCs and Alien have copies here while the host is in the same level.
            const bool cp = !s_ahead && !g_isHost && g_charsMode && cooplink::HasPeer() && g_partner.seen &&
                            g_partner.host && g_partner.inLevel &&
                            GetTickCount() - g_partner.lastMs < (g_copiesOn ? 15000u : 5000u) && LocalPlayer() &&
                            !_stricmp(g_partner.level, g_levelName);
            if (cp != g_copiesOn)
            {
                g_copiesOn = cp;
                if (!cp) BodyClear();
                printf(
                    cp ? "[copy] the host is in your level: its NPCs and the Alien become copies as their actions arrive\n"
                       : "[copy] no copies (the host isn't in your level)\n");
            }
            CopiesPoll(cp);
            PoolPoll();
            SpawnWatch(GetTickCount()); // Logs a character that never gets made, with the reason
            if (!g_isHost)
            {
                RosterPoll(cp);
                MenacePoll(cp);
            } // The same NPCs as the host's, and the menace that this player's view gives the host's Alien
            { // For the log: what happened to the copies, at most 12 lines in 5 s
                static DWORD s_win = 0;
                static int s_lines = 0;
                static long s_over = 0;
                CopyEvent e;
                const DWORD nowE = GetTickCount();
                while (CevTake(&e))
                {
                    if (nowE - s_win >= 5000)
                    {
                        if (s_over) printf("[copy]   (%ld more events not shown)\n", s_over);
                        s_win = nowE;
                        s_lines = 0;
                        s_over = 0;
                    }
                    if (s_lines >= 12)
                    {
                        s_over++;
                        continue;
                    }
                    s_lines++;
                    const char* nm = e.idx < COPY_MAX && g_copy[e.idx].name[0] ? g_copy[e.idx].name : "?";
                    const bool her = e.idx == COPY_PARTNER; // The partner's body
                    if (e.kind == CE_SNAP)
                    {
                        if (e.b == 0xFF)
                            printf(
                                "[copy] snap: %s was %.2f m off (%.2f m up or down) in type %u -- no body sample, the host's last record\n",
                                nm, e.f0, e.f1, e.a);
                        else
                            printf(
                                "%s snap: %s was %.2f m off (%.2f m up or down) in type %u; the %s at this moment: type %u\n",
                                her ? "[partner]" : "[copy]", nm, e.f0, e.f1, e.a, her ? "partner's player" : "host's",
                                e.b);
                    }
                    else if (e.kind == CE_ENGINE_IDLE)
                        printf("%s the engine %s %s out of type %u (not an action the relay started)\n",
                            her ? "[partner]" : "[copy]", e.b ? "put into its conversation idle" : "idled", nm, e.a);
                    else if (e.kind == CE_UNREACHABLE)
                        printf(
                            "[partner] %s didn't stay where the partner is (%.2f m off, %.2f m up or down, after a snap from %.2f m; the partner's type %u): it's off her navmesh -- she waits for them\n",
                            nm, e.f0, e.f1, e.f2, e.b);
                    else if (e.kind == CE_HITCH)
                    {
                        static const char* const md[4] = {"standing up, on her navmesh", "crouched, on her navmesh",
                            "standing up, held off her navmesh", "crouched, held off her navmesh"};
                        printf(
                            "[partner] jolt: %s moved %.2f m in a frame, the partner %.2f m (%.2f m apart) -- her type %u, %s\n",
                            nm, e.f1, e.f2, e.f0, e.a, md[e.b & 3]);
                    }
                    else if (e.kind == CE_STUCK)
                        printf(
                            "[partner] blocked: %s barely moves though asked for %.2f m/s (%s, her type %u) at %.2f, %.2f -- a door shut on her, or a corner?\n",
                            nm, e.f0, e.b ? "crouched" : "standing up", e.a, e.f1, e.f2);
                    else if (e.kind == CE_PCLIP)
                    {
                        const char* from = e.b < N_HERCLIPS ? kHerClips[e.b].from : "?";
                        const char* to = e.b < N_HERCLIPS ? kHerClips[e.b].to : "?";
                        if (e.a == 1)
                            printf(
                                "[partner] %s plays %s for the partner's %s (x%.2f speed, %.0f ms after the partner's)\n",
                                nm, to, from, e.f0, e.f1);
                        else if (e.a == 2)
                            printf(
                                "[partner] !! %s's %s (for the partner's %s) was refused at its start -- its data may not be in yet (tried again up to 3 times)\n",
                                nm, to, from);
                        else
                            printf(
                                "[partner] !! %s has no %s in her animation set (for the partner's %s): she walks or stands instead\n",
                                nm, to, from);
                    }
                    else if (e.kind == CE_PCLIPMOVE)
                    {
                        const char* to = e.b < N_HERCLIPS ? kHerClips[e.b].to : "?";
                        printf(
                            "[partner] %s's %s took her %.2f m across and %.2f m up/down by its own motion%s; then %.2f m from the partner, joined smoothly\n",
                            nm, to, e.f0, e.f1, e.a >= 50 ? " (!! most of its frames had no root motion to add)" : "",
                            e.f2);
                    }
                    else if (e.kind == CE_HANDS)
                    {
                        const unsigned hs = e.b & 0x0F;
                        if (e.a == 1)
                            printf(
                                "[hands] %s: the host's has a weapon in slot %u (%s), but nothing is in that slot here -- it can't draw it\n",
                                nm, hs, (e.b & 0x80) ? "in hand" : "put away");
                        else if (e.a == 3)
                            printf(
                                "[hands] !! %s: 12 draws / holsters didn't take (the host's: slot %u %s; here: slot %.0f, %s, its hands' action type %.0f)\n",
                                nm, hs, (e.b & 0x80) ? "in hand" : "put away", e.f0,
                                e.f1 != 0.0f ? "in hand" : "put away", e.f2);
                        else
                        {
                            uint32_t mine = 0, hers = 0;
                            memcpy(&mine, &e.f0, 4);
                            memcpy(&hers, &e.f1, 4);
                            printf(
                                "[hands] %s: its weapon context has differed from the host's for 2 s (here %08X, the host's %08X)\n",
                                nm, mine, hers);
                        }
                    }
                    else if (e.kind == CE_TELEPORT)
                        printf(
                            "[copy] teleport: the host moved %s %.2f m at once (%.2f m up or down; its type here %u, the host's %u) -- so did this machine\n",
                            nm, e.f0, e.f1, e.a, e.b);
                    else if (e.kind == CE_SCENE)
                        printf(
                            "[copy] %s plays this machine's own scene (a scripted animation the relay didn't start; the host's type %u): the relay stands back until it ends\n",
                            nm, e.a);
                    else if (e.kind == CE_SCENE_END)
                        printf(
                            "[copy] %s: this machine's own scene ended after %.1f s (now type %u): the host's actions drive it again\n",
                            nm, e.f0, e.a);
                    else if (e.kind == CE_VENT)
                        printf("[copy] %s %s the vents %.1f m from you (the host's: %s) -- its vent sound %s here\n",
                            nm, e.a ? "went into" : "came out of", e.f0,
                            e.b == 2 ? "no body sample yet"
                            : e.b    ? "in the vents"
                                     : "out",
                            e.a ? "starts" : "stops");
                    else if (e.kind == CE_GHOST)
                        printf(
                            "[copy] blocked: %s barely moves here though the host's walks (%.2f m off, its type %u, the host's %u, at %.2f, %.2f) -- led past it\n",
                            nm, e.f0, e.a, e.b, e.f1, e.f2);
                    else if (e.kind == CE_PROP)
                        PropsEventLine(e);
                    else if (e.kind == CE_AGAIN)
                        printf(
                            "[copy] %s: the host's type %u was gone here (type %u) while the host's goes on: started again (%.0f)\n",
                            nm, e.a, e.b, e.f0);
                    else if (e.kind == CE_LAID)
                    {
                        unsigned clip = 0;
                        memcpy(&clip, &e.f1, 4);
                        printf(
                            "[copy] %s: its scripted animation %08X is laid where the host's is, %.2f m from this game's own marker for it\n",
                            nm, clip, e.f0);
                    }
                    else if (e.kind == CE_CLIPSEEK)
                        printf("[copy] %s: its %s moved %+.2f s to the host's moment (now at %.2f of %.2f s)\n", nm,
                            e.a ? "scripted animation" : "looped animation", e.f0, e.f1, e.f2);
                    else if (e.kind == CE_GRAB && e.b >= 11)
                        printf("[grab] !! %s's attack %.0f couldn't start here: %s\n", nm, e.f0,
                            e.b == 11   ? "no such attack in its table"
                            : e.b == 12 ? "the pair isn't free"
                                        : "the engine's start refused it");
                    else if (e.kind == CE_GRAB)
                        printf(e.b ? "[grab] !! %s's grab of you couldn't start here: the host's lets you go\n"
                                   : "[grab] %s has you\n",
                            nm);
                    else if (e.kind == CE_GRAB_END)
                        printf("[grab] %s's grab of you is over after %.1f s%s\n", nm, e.f0,
                            e.f1 != 0.0f ? " (the host's own next action for it)" : "");
                    else if (e.kind == CE_REACT)
                        printf("[grab] %s: %s (its action type here %u)\n", nm,
                            e.a == 0x18   ? "held by an android"
                            : e.a == 0x17 ? "held by the Alien"
                            : e.a == 2    ? "out of the grab"
                                          : "its grab ended",
                            e.b);
                    else if (e.kind == CE_LOST)
                        printf("[copy] %s: the host's type %u that the relay started was replaced here (now type %u)\n",
                            nm, e.a, e.b);
                    else if (e.kind == CE_BEHIND)
                        printf(
                            "[copy] behind: %s is %.2f m from the host's place (type %u, the host's %u) | its speed %.2f m/s, the host's %.2f m/s\n",
                            nm, e.f0, e.a, e.b, e.f1, e.f2);
                    else if (e.kind == CE_DESPAWN_HELD)
                        printf(
                            "[copy] this machine's script despawned %s -- held: it is the host's while the host has it\n",
                            nm);
                    else if (e.kind == CE_DESPAWNED)
                        printf("[copy] the host despawned %s: so does this machine (%s)\n", nm,
                            e.a ? "the despawn this machine's script asked for, held until now"
                                : "a despawn of its own");
                }
            }
            {
                static long s_ask = 0;
                static DWORD s_askMs = 0; // For a copy without a change yet: the host's keyframe, at most every 2 s
                if (g_kfAsk != s_ask && GetTickCount() - s_askMs >= 2000)
                {
                    s_ask = g_kfAsk;
                    s_askMs = GetTickCount();
                    NetHdr hk;
                    NetHeader(hk, NK_KEYFRAME);
                    cooplink::SendReliable(&hk, sizeof(hk));
                }
            }
        }
        // This player's microphone to the partner, the partner's voice from their body, and the lobby's check of the
        // microphone.
        VoiceLinkPump(cooplink::Ready() && g_capSelf);
        { // Every 5 s: whether the engine's tick is alive, the mod's crash handler put first again, the link's counters
            static DWORD s_t = 0;
            const DWORD now = GetTickCount();
            if (now - s_t >= 5000)
            {
                s_t = now;
                static unsigned s_f = 0;
                const unsigned fires = g_tickFires;
                if (fires == s_f && g_tickOn && LocalPlayer()) printf("[tick] !! the relay tick has not run for 5 s\n");
                s_f = fires;
                CrashFilterKeep();
                static DWORD s_wl = 0; // The counters that also move when no records go back and forth
                if (now - s_wl >= 30000 && !(g_capChg || g_crRecv))
                {
                    s_wl = now;
                    WorldStatsLine();
                    ThrowStatsLine();
                    PropsStatsLine();
                    TrackerStatsLine();
                    VoxStatsLine();
                    DoorProbeStatsLine();
                    ItemsStatsLine();
                    SpotsStatsLine();
                    DoorsStatsLine();
                    HidesStatsLine();
                    DeathSyncStatsLine();
                }
                static DWORD s_vl = 0;
                if (now - s_vl >= 30000)
                {
                    s_vl = now;
                    VoiceStatsLine();
                } // The voice chat works in the lobby too, so this one has no other condition
                static DWORD s_cl = 0;
                if (now - s_cl >= 30000 && (g_capChg || g_crRecv))
                {
                    s_cl = now;
                    if (g_isHost)
                        printf(
                            "[chars] host: captured %ld changes, %ld continuous, %ld + %ld secondary, %ld infrequent | sent %ld records in %ld packets (%.1f KB) | ring full %ld, faults %ld, not a NetChar %ld\n",
                            (long)g_capChg, (long)g_capCont, (long)g_capSecChg, (long)g_capSecCont, (long)g_capInfreq,
                            (long)g_crSentRec, (long)g_crSentPkt, g_crSentBytes / 1024.0, (long)g_capFull,
                            (long)g_capFaults, (long)g_capBadVt);
                    else
                        printf(
                            "[chars] client: %ld records (%ld changes, %ld continuous, %ld secondary, %ld infrequent) | changes for a character not found here %ld | bad %ld\n",
                            (long)g_crRecv, (long)g_crRecvChg, (long)g_crRecvCont, (long)g_crRecvSec, (long)g_crRecvInf,
                            (long)g_crNoChar, (long)g_crBad);
                    if (g_isHost && g_kfDone)
                        printf(
                            "[chars] host: %ld keyframe(s) (the last for %ld NPCs) | NPCs despawned here, \"gone\" sent: %ld\n",
                            (long)g_kfDone, (long)g_kfChars, (long)g_capGone);
                    if (g_ptRecv)
                    { // The partner's player, as their machine sends it
                        char ty[400];
                        int o = 0;
                        ty[0] = 0;
                        for (int t = 0; t < 256 && o < 360; t++)
                            if (g_ptTypeN[t])
                                o += sprintf_s(
                                    ty + o, sizeof(ty) - o, "%s%d x%ld", o ? ", " : "", t, (long)g_ptTypeN[t]);
                        printf(
                            "[partner] the partner's player: %ld records (%ld changes, %ld continuous, %ld secondary, %ld infrequent) | their action types: %s | spawn requests seen here %ld (%ld not logged)\n",
                            (long)g_ptRecv, (long)g_ptChg, (long)g_ptCont, (long)g_ptSec, (long)g_ptInf,
                            o ? ty : "none", (long)g_spawnSeen, (long)g_spawnDropped);
                    }
                    if (g_isHost && g_bodySampled)
                        printf(
                            "[body] host: %ld sample sets (%.1f NPCs each), %ld packets sent (%.1f KB), faults %ld\n",
                            (long)g_bodySampled, (double)g_bodyEntries / (double)g_bodySampled, (long)g_bodySentPkt,
                            g_bodySentBytes / 1024.0, (long)g_bodyFaults);
                    if (g_isHost && g_bodySampled)
                        printf("[hands] host: hands blocks sent %ld | teleports counted %ld (%ld missed)\n",
                            (long)g_hsHandsSent, (long)g_hsTeleports, (long)g_hsTpMissed);
                    { // The game's bus
                        char rq[300], ev[300];
                        int ro = 0, eo = 0;
                        rq[0] = ev[0] = 0;
                        for (int i = 0; i < 64 && ro < 260; i++)
                            if (g_busReqN[i])
                                ro += sprintf_s(
                                    rq + ro, sizeof(rq) - ro, "%s%d x%ld", ro ? ", " : "", i, (long)g_busReqN[i]);
                        for (int i = 0; i < 64 && eo < 260; i++)
                            if (g_busEvtN[i])
                                eo += sprintf_s(
                                    ev + eo, sizeof(ev) - eo, "%s%d x%ld", eo ? ", " : "", i, (long)g_busEvtN[i]);
                        long fw = 0, tk = 0, ap = 0, ij = 0, dr = 0;
                        for (int k = 0; k < BK_N; k++)
                        {
                            fw += g_busFwd[k];
                            tk += g_busTaken[k];
                            ap += g_busApplied[k];
                            ij += g_busInjected[k];
                            dr += g_busDrop[k];
                        }
                        printf(
                            "[bus] bridge %d (this machine's %d, the host's %d), the ids %s | posted here: requests %s | events %s\n",
                            g_busMode, g_busCfg, g_busHostMode, g_busReady ? "read" : "not numbered yet",
                            ro ? rq : "none", eo ? ev : "none");
                        printf(
                            "[bus]   %s %ld, %s %ld | dropped here %ld | friendly fire scaled %ld, dropped %ld | packets %ld out, %ld in | bad %ld, stale %ld, no player %ld, a kind not routed here %ld, faults %ld, ring full %ld\n",
                            g_isHost ? "the damage to her sent to the partner" : "your hits sent to the host",
                            g_isHost ? tk : fw,
                            g_isHost ? "the partner's hits posted here" : "the host's damage applied to you",
                            g_isHost ? ij : ap, dr, (long)g_ffScaled, (long)g_ffDropped, (long)g_busSentPkt,
                            (long)g_busRecvPkt, (long)g_busBadSize, (long)g_busLate, (long)g_busNotMe,
                            (long)g_busNoKind, (long)g_busFaults, (long)g_busRingFull);
                        if (g_gunHer | g_gunHerFF | g_gunHerOdd | g_dmgHer | g_dmgHerFF | g_herRawA | g_herRawB)
                            printf(
                                "[bus]   her hits priced as a player's %ld, your friendly fire's as a person's %ld | her handle resolved in the raw lookup %ld + %ld times | unresolved: %ld as a player's, %ld friendly fire, %ld left to the game\n",
                                (long)g_dmgHer, (long)g_dmgHerFF, (long)g_herRawA, (long)g_herRawB, (long)g_gunHer,
                                (long)g_gunHerFF, (long)g_gunHerOdd);
                    }
                    if (g_isHost && g_wevCap)
                        printf(
                            "[weapons] host: %ld of its NPCs' weapons' events taken, %ld sent | fired without a hit record %ld\n",
                            (long)g_wevCap, (long)g_wevSent, (long)g_wevNoRec);
                    if (!g_isHost && g_wevRecv)
                        printf(
                            "[weapons] client: %ld received, %ld played on the copies' weapons (recoils %ld) | no weapon in hand %ld, no copy %ld, stale %ld, not a weapon's %ld, faults %ld\n",
                            (long)g_wevRecv, (long)g_wevPlayed, (long)g_wevRecoils, (long)g_wevNoWeapon,
                            (long)g_wevNoCopy, (long)g_wevLate, (long)g_wevBad, (long)g_wevFaults);
                    if (g_isHost && (g_fCap || g_fSentRec || g_zoneCalls)) // The follow layer
                        printf(
                            "[follow] host (world_follow %d): %ld NPC command results taken (%s %ld, %s %ld, %s %ld, %s %ld, %s %ld, %s %ld); fires taken: %s %ld, %s %ld, %s %ld (%ld of them inside another's cascade), %ld results of jobs | %ld repeats folded, %ld records sent in %ld packets | ring full %ld, with data %ld\n",
                            g_followMode, (long)g_fCap, kFollowKind[2], (long)g_fCapKind[2], kFollowKind[0],
                            (long)g_fCapKind[0], kFollowKind[1], (long)g_fCapKind[1], kFollowKind[3],
                            (long)g_fCapKind[3], kFollowKind[4], (long)g_fCapKind[4], kFollowKind[5],
                            (long)g_fCapKind[5], kFollowGroup[FG_R], (long)g_fCapOut[FG_R], kFollowGroup[FG_B],
                            (long)g_fCapOut[FG_B], kFollowGroup[FG_C], (long)g_fCapOut[FG_C], (long)g_fCapInner,
                            (long)g_fCapTask, (long)g_fCoalesced, (long)g_fSentRec, (long)g_fSentPkt, (long)g_fCapFull,
                            (long)g_fCapData);
                    if (g_isHost && g_zoneCalls)
                        printf(
                            "[follow]   the partner's area kept awake here: zone %08X, %ld viewpoint calls, %ld priority clamps\n",
                            (unsigned)g_fZoneNow, (long)g_zoneCalls, (long)g_zoneClamps);
                    NoiseStatsLine();
                    HealthStatsLine();
                    SpectateStatsLine();
                    DeathSyncStatsLine();
                    CoverStatsLine();
                    NodesStatsLine();
                    WorldStatsLine();
                    PreyStatsLine();
                    KillStatsLine();
                    ThrowStatsLine();
                    PropsStatsLine();
                    TrackerStatsLine();
                    VoxStatsLine();
                    DoorProbeStatsLine();
                    ItemsStatsLine();
                    SpotsStatsLine();
                    DoorsStatsLine();
                    HidesStatsLine();
                    if (g_herResolved)
                        printf(
                            "[partner] her handle resolved to her body %ld times (the game's AI and actions asking who she is)\n",
                            (long)g_herResolved);
                    if (g_isHost && (g_snSeenHer | g_snHidHer | g_snSeenPl | g_snHidPl))
                        printf(
                            "[senses] the host's NPCs' rays: her seen %ld, not seen %ld | you seen %ld, not seen %ld | others seen %ld, not seen %ld\n",
                            (long)g_snSeenHer, (long)g_snHidHer, (long)g_snSeenPl, (long)g_snHidPl, (long)g_snSeenOther,
                            (long)g_snHidOther);
                    if (!g_isHost && (g_fRecvRec || g_fLocalHeld || g_fLocalPassed))
                    {
                        printf(
                            "[follow] client (world_follow %d): %ld records came in %ld packets | command results played %ld (%s %ld, %s %ld, %s %ld, %s %ld, %s %ld, %s %ld); fires played: %s %ld, %s %ld, %s %ld | in shadow %ld\n",
                            g_followMode, (long)g_fRecvRec, (long)g_fRecvPkt, (long)g_fPlayed, kFollowKind[2],
                            (long)g_fPlayedKind[2], kFollowKind[0], (long)g_fPlayedKind[0], kFollowKind[1],
                            (long)g_fPlayedKind[1], kFollowKind[3], (long)g_fPlayedKind[3], kFollowKind[4],
                            (long)g_fPlayedKind[4], kFollowKind[5], (long)g_fPlayedKind[5], kFollowGroup[FG_R],
                            (long)g_fFired[FG_R], kFollowGroup[FG_B], (long)g_fFired[FG_B], kFollowGroup[FG_C],
                            (long)g_fFired[FG_C], (long)g_fShadow);
                        printf(
                            "[follow]   waited for their copy %ld frames, no copy %ld (%ld played of NPCs the host had sent away meanwhile), not loaded here %ld, instigator not ready %ld (gave up %ld), stream-gated %ld frames (%ld past it), stale %ld, faults %ld, bad %ld, queue full %ld\n",
                            (long)g_fWaitCopy, (long)g_fNoCopy, (long)g_fOfGone, (long)g_fUnres, (long)g_fNotReady,
                            (long)g_fNotReadyLost, (long)g_fGatedFrames, (long)g_fGatedLate, (long)g_fStale,
                            (long)g_fFaults, (long)g_fBad, (long)g_fInFull);
                        printf(
                            "[follow]   this machine's own held %ld: the host's came for %ld, doubles dropped %ld, fired late %ld (the host never sent them), brain nodes dropped %ld, in the replays' cascades dropped %ld, let through %ld (table full) | events dropped %ld\n",
                            (long)g_fLocalHeld, (long)g_fLocalDropped, (long)g_fLocalDouble, (long)g_fLocalLate,
                            (long)g_fLocalBrainDrop, (long)g_fInnerDrop, (long)g_fLocalPassed, (long)g_fevDropped);
                    }
                    if (!g_isHost && g_bodyRecvPkt)
                    {
                        long hold = 0, cyc = 0, faced = 0;
                        for (const RelayCtrl& c : g_rc)
                        {
                            hold += c.nHold;
                            cyc += c.nCycLive;
                            faced += c.nFaced;
                        }
                        printf(
                            "[body] client: %ld packets (%ld samples) | not a copy here %ld, late %ld, bad %ld, new timelines %ld | playback %.0f ms behind, ran dry %ld frames, busy %ld\n",
                            (long)g_bodyRecvPkt, (long)g_bodyRecvEnt, (long)g_bodyNoCopy, (long)g_bodyStale,
                            (long)g_bodyBad, (long)g_bodyResets, (double)g_bodyDelayMs, (long)g_bodyStarved,
                            (long)g_bodyBusy);
                        printf(
                            "[body]   steered %ld agent steps | changes held for their moment %ld frames | the walk on the stream's inputs %ld frames, facing %ld\n",
                            (long)g_steerCalls, hold, cyc, faced);
                    }
                    if (!g_isHost && g_copyMade)
                    { // The hands, stance and head of the copies
                        printf(
                            "[hands] client: drawn %ld, holstered %ld (put down first %ld), aimed %ld (aim points %ld frames), gun held %ld, put down %ld, reloads %ld | weapon raised set %ld\n",
                            (long)g_hdDraws, (long)g_hdHolsters, (long)g_hdUnready, (long)g_hdAims, (long)g_hdAimPts,
                            (long)g_hdHeld, (long)g_hdNone, (long)g_hdReloads, (long)g_hdRaised);
                        printf(
                            "[hands]   stance: crouch %ld, injury %ld, aware pushed %ld / popped %ld, another layer-0 context %ld frames | the dispatcher held to the host's: noises %ld, head %ld, hands %ld frames | the host's teleports followed %ld\n",
                            (long)g_hdCrouch, (long)g_hdInjury, (long)g_hdAwareOn, (long)g_hdAwareOff,
                            (long)g_hdCtx0Other, (long)g_hdForced[0], (long)g_hdForced[2], (long)g_hdForced[3],
                            (long)g_tpApplied);
                    }
                    if (!g_isHost && g_copyMade)
                    { // With or without the body stream
                        long lost = 0;
                        for (const RelayCtrl& c : g_rc) lost += c.nLost;
                        printf(
                            "[copy]   snaps %ld (%ld without the stream) | the idle gate: the engine's re-sync held off %ld idles + %ld conversation idles, let %ld through (not ours) | host actions lost on copies %ld | events dropped %ld\n",
                            (long)g_snapCount, (long)g_snapNoBody, (long)g_gateIdleHeld, (long)g_gateConvoHeld,
                            (long)g_gateLetGo, lost, (long)g_cevDropped);
                        printf(
                            "[copy]   despawns: %ld of this machine's own held (the host's NPC still there), %ld done for the host (%ld gone already, %ld faults, queue full %ld) | the host's \"gone\" records %ld\n",
                            (long)g_despHeld, (long)g_despOurs, (long)g_despMissing, (long)g_despFaults,
                            (long)g_despQFull, (long)g_crRecvGone);
                    }
                    if (!g_isHost && g_copyMade)
                    {
                        // How well the copies follow: their places over the last 30 s (these sums start again), the
                        // rest in all.
                        const long en = InterlockedExchange(&g_cpErrN, 0), eb = InterlockedExchange(&g_cpErrBig, 0);
                        const float es = g_cpErrSum, em = g_cpErrMax;
                        const int ew = g_cpErrWho;
                        g_cpErrSum = 0.0f;
                        g_cpErrMax = 0.0f;
                        g_cpErrWho = -1;
                        printf(
                            "[copy]   places: %.2f m off on average, worst %.2f m (%s), over 1 m in %ld of %ld frames | moved at the host's speed %ld steps, corrected %ld | held at the host's place %ld frames (led past something %ld times), set down out of the vents %ld, set while your world stood %ld\n",
                            en ? es / en : 0.0f, em,
                            ew >= 0 && ew < COPY_MAX && g_copy[ew].name[0] ? g_copy[ew].name : "-", eb, en,
                            (long)g_cpVelRepl, (long)g_cpVelPull, (long)g_cpHeld, (long)g_cpGhosts, (long)g_cpVentOut,
                            (long)g_cpStandSnaps);
                        printf(
                            "[copy]   clips: in step %ld frames, no clock %ld, moved to the host's moment %ld | laid where the host's is %ld | started again %ld, a keyframe's repeats let go %ld, a grab let go after 12 s %ld | her: led past something %ld times\n",
                            (long)g_ckFrames, (long)g_ckNoClock, (long)g_ckSeeks, (long)g_ckLaid, (long)g_rcAgain,
                            (long)g_hsSame, (long)g_grabTimeout, (long)g_pGhosts);
                    }
                    RosterStatsLine();
                    MenaceStatsLine();
                    OverlapStatsLine();
                    RideStatsLine();
                    AvoidStatsLine();
                    PassByStatsLine();
                    EdgeStatsLine();
                    if (g_isHost && g_pGhosts)
                        printf("[partner] led past something in her way here: %ld times\n", (long)g_pGhosts);
                    if (!g_isHost && g_copyMade)
                    {
                        long tk = 0, au = 0, own = 0, loc = 0, wt = 0, ft = 0, mv = 0, sn = 0;
                        for (const RelayCtrl& c : g_rc)
                        {
                            tk += c.nTick;
                            au += c.nAuth;
                            own += c.nOwnBecome;
                            loc += c.nLocalBecome;
                            wt += c.nWait;
                            ft += c.nFault;
                            mv += c.nMove;
                            sn += c.nSnapL;
                        }
                        char st[600];
                        int o = 0;
                        st[0] = 0;
                        for (int t = 0; t < 256 && o < 560; t++)
                            if (g_rcStarts[t])
                                o += sprintf_s(
                                    st + o, sizeof(st) - o, "%s%d x%ld", o ? ", " : "", t, (long)g_rcStarts[t]);
                        char un[400];
                        int u = 0;
                        un[0] = 0;
                        for (int t = 0; t < 256 && u < 360; t++)
                            if (g_rcUnsupported[t])
                                u += sprintf_s(
                                    un + u, sizeof(un) - u, "%s%d x%ld", u ? ", " : "", t, (long)g_rcUnsupported[t]);
                        printf(
                            "[copy] %ld made, %ld let go | controllers: %ld on, %ld off (%ld by the NetChar's release), %ld orphaned | brains off %ld (skipped %ld ticks), commands held %ld | before the host's records: %ld brain ticks and %ld commands held\n",
                            (long)g_copyMade, (long)g_copyGone, (long)g_rcAttached, (long)g_rcDetached,
                            (long)g_rcPoolDetach, (long)g_rcOrphaned, (long)g_brainOffs, (long)g_brainSkips,
                            (long)g_cmdHeld, (long)g_preHeldTicks, (long)g_preHeldCmds);
                        printf(
                            "[copy]   the apply: %ld ticks, IsAuthority asked %ld, becomes ours %ld / the engine's own %ld, moves %ld (%ld teleports we didn't make), faults %ld | started: %s\n",
                            tk, au, own, loc, mv, sn, ft, o ? st : "none");
                        printf(
                            "[copy]   not replayed yet (an idle instead): %s | scripted animations: waited for their clip %ld frames, let go late %ld, refused %ld | clips held %ld (peak %ld), taken %ld, given back %ld, sets held %ld of %ld | vent writes %ld, frames in or out of the vents unlike the host's %ld, out of them without a clip %ld (%ld more by the stream's word)\n",
                            u ? un : "none", wt, (long)g_rcLate, (long)g_rcRefused, (long)g_anHeld, (long)g_anPeak,
                            (long)g_anTaken, (long)g_anGiven, (long)g_anSets, (long)g_anSetsTaken,
                            (long)g_backstageWrites, (long)g_ventDiffer, (long)g_ventSilent, (long)g_ventWatch);
                        if (g_rcScenes)
                        {
                            long sc = 0;
                            for (const RelayCtrl& c : g_rc) sc += c.nScene;
                            printf(
                                "[copy]   this machine's own scenes on copies: %ld | the host's run of them let go %ld, the host's other changes waiting for one %ld frames, frames free of snaps %ld\n",
                                (long)g_rcScenes, (long)g_rcSceneLet, sc, (long)g_rcSceneFrames);
                        }
                    }
                }
                static long s_r = 0, s_s = 0;
                if (g_netRecv != s_r || g_netSent != s_s)
                {
                    s_r = g_netRecv;
                    s_s = g_netSent;
                    if (now % 60000 < 5000)
                        printf(
                            "[link] %ld packets in, %ld out | dropped: %ld another build's, %ld not ours, %ld short%s\n",
                            (long)g_netRecv, (long)g_netSent, (long)g_netBadBuild, (long)g_netUnknown, (long)g_netShort,
                            coopsteam::g_foreignPackets ? " (+ from someone else)" : "");
                }
            }
        }
        Sleep(15);
    }
}

static DWORD WINAPI ThreadMain(LPVOID)
{
    MainLoop();
    return 0;
} // The DLL stays loaded as long as the process, so there is no FreeLibrary

// With this handler, an invalid parameter in the C runtime of this module (a sprintf_s whose text doesn't fit) gives -1
// and an empty buffer instead of ending the game.
static void __cdecl IgnoreInvalidParameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned int, uintptr_t) {}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        _set_invalid_parameter_handler(IgnoreInvalidParameter);
        g_dllHandle = h;
        DisableThreadLibraryCalls(h);
        // Decides between the plain game, for which this DLL only passes calls on to dxgi.dll, and co-op: the exe is
        // then patched in memory, the files and the menu are set up, and the thread below starts.
        ModeInit(h);
        if (g_coopMode) CreateThread(nullptr, 0, ThreadMain, nullptr, 0, nullptr);
    }
    return TRUE;
}
