#pragma once
// The lobby behind the Multiplayer pages: who is in it, what will be played, who is ready, and the start. The owner is
// the host, and the first other member is the partner. Runs on the main loop's thread.
//
// By default the lobby is a room on the mod's server (link.h, cloud_room.h) with two seats and a six-character code,
// which the friend types or pastes. What the players set travels in the link's own state (RoomSay), so the server knows
// none of it. The clipboard is only read when the player asks for that.
//
// With coop.ini coop_link = steam it is a friends-only Steam lobby. The friend joins it from the Join game page, which
// lists the friends who are in a lobby of the game (GetFriendGamePlayed), or through "+connect_lobby <id>", when Steam
// starts the game from an accepted invite. Everything is polled there (API results through ISteamUtils, the members at
// each pass), because the game's steam_api.dll from 2014 dispatches callbacks with a vtable layout of its own. So an
// invite that is accepted while the game is running (GameLobbyJoinRequested_t, a callback) goes unnoticed.
#include "net/link.h"
#include <vector>
#include <cstring>

namespace cooplobby
{
enum class St
{
    None,
    Creating,
    Joining,
    In,
    Failed
};
struct Member
{
    unsigned long long id;
    char name[64];
    bool owner, me, ready;
    char mic[8];
    int save;
    bool away;
    uint32_t game;
}; // save: 1 has a game to continue, 0 has none, -1 unknown; away: not heard at the moment; game: g_game over there
struct Joinable
{
    unsigned long long friendId, lobbyId;
    char name[64];
}; // a Steam friend's lobby
static const unsigned kAppId = 214490; // Alien: Isolation

inline St g_st = St::None;
inline CSteamID g_lobby;
inline SteamAPICall_t g_call = 0;
inline char g_err[240] = "";
inline char g_joiningName[64] = "";
inline std::vector<Member> g_members;
inline std::vector<Joinable> g_joinable;
inline unsigned long long g_ownerId = 0, g_wantJoin = 0;
inline char g_hostBuild[16] = ""; // the host's build (the lobby's coop_build)
inline volatile long g_ver = 0; // goes up whenever something that the pages show changes
// What will be played, and this player's own data. In a Steam lobby the owner writes the lobby data, everyone reads it,
// and each member writes its own member data. In a room the same goes into RoomSay.
// coop_mode   "new", "cont", "ms:<mission>" (missions.h) or "cp:<checkpoint name>": what the start launches everywhere
// coop_diff   "0" to "4": the difficulty of a new game or a mission (easy, medium, hard, nightmare, novice)
// coop_start  "<tick>": a new value means that everyone launches coop_mode
// coop_hear   "1" or "0": the enemies hear the voice chat (the host's switch; the guest's page only says so)
// coop_build  the host's build, so that a different one shows up
// ready       member data: "1" or "0"
// mic         member data: the state of the microphone, such as "ok" or "silent" (MicCode in voice.h)
// save        member data: "1" has a game to continue, "0" has none, "" unknown
// game        member data: the number of the last game that this player played with somebody (g_game)
inline char g_mode[112] = "new"; // coop_mode as last read
inline int g_diff = 1; // coop_diff as last read
inline bool g_hear = true, g_myHear = true; // coop_hear: as the lobby's host has it; this player's own switch
inline char g_start[24] = ""; // coop_start as last read
inline char g_startSeen[24] = ""; // the coop_start that this machine has acted on, or found when it joined
inline bool g_meReady = false;
inline char g_myMic[8] = "";
inline int g_mySave = -1; // 1: this machine has a game to continue (the menu's CONTINUE item is on), -1: unknown
// The last game that this player played with somebody: a random number, the same for both of them, kept in a file. 0:
// none yet.
inline uint32_t g_game = 0;
inline wchar_t g_gameFile[MAX_PATH] = L"";
inline bool g_chosen = false; // the host has picked the campaign choice, and the two haven't played since

// ---- the room: its two players are number 1 (the host) and 2 (the guest) here ----
#pragma pack(push, 1)
struct RoomSay
{
    uint8_t ver, ready, diff;
    int8_t save;
    uint32_t start;
    char mic[8];
    char name[64];
    char mode[112];
    uint8_t hear;
    uint32_t game;
}; // what each player tells the other; diff, start, mode and hear are the host's
#pragma pack(pop)
static_assert(sizeof(RoomSay) <= coopcloud::STATE_MAX, "it goes out in one keepalive");
inline coopcloud::View g_room = {}; // the room as last looked at
inline char g_myName[64] = ""; // coop.ini player_name, or else the Steam name; if empty, "Host" or "Guest" is shown
inline uint32_t g_roomStart = 0; // on the host: this room's last start, as the guest gets it (0: none)
inline DWORD g_copiedAt = 0;
inline bool g_copied = false; // g_copiedAt: when the code's row was last pressed; g_copied: the clipboard took it
inline char g_lastCode[8] = ""; // the last room this player was a guest in, if it may still be open (for Join game)
inline void CutWhole(char* t) // removes a character that was cut in half at the end of a buffer (UTF-8)
{
    size_t n = strlen(t);
    int back = 0;
    while (n && back < 3 && ((unsigned char)t[n - 1] & 0xC0) == 0x80)
    {
        n--;
        back++;
    }
    const unsigned char c = n ? (unsigned char)t[n - 1] : 0;
    if (c >= 0xC0 && back < (c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1)) t[n - 1] = 0;
}
// Makes a name from the other player fit for a menu row: one line of valid UTF-8 without markup.
inline void CleanName(char* t)
{
    CutWhole(t);
    const bool utf8 = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, t, -1, nullptr, 0) > 0;
    for (char* p = t; *p; p++)
        if ((unsigned char)*p < 32 || *p == 127 || *p == '<' || *p == '>' || *p == '&' ||
            (!utf8 && (unsigned char)*p > 126))
            *p = '_';
}
inline void SetMyName(const char* t)
{
    strncpy_s(g_myName, t ? t : "", _TRUNCATE);
    CleanName(g_myName);
}
// Whether this build can start that choice: "new", "cont", "ms:<2 to 19>" or "cp:<name>|<title>". A checkpoint's name
// is checked because it goes into the game's own load call.
inline bool ModeOk(const char* m)
{
    if (!strcmp(m, "new") || !strcmp(m, "cont")) return true;
    if (!strncmp(m, "ms:", 3))
    {
        const char* p = m + 3;
        const size_t n = strspn(p, "0123456789");
        const int v = n == 1 || n == 2 ? atoi(p) : 0;
        return !p[n] && v >= 2 && v <= 19;
    }
    if (strncmp(m, "cp:", 3)) return false;
    const char* p = m + 3;
    while (*p && *p != '|' && (isalnum((unsigned char)*p) || strchr("_-. ", *p))) p++;
    return p > m + 3 && (*p == '|' || !*p);
}
inline bool ToClipboard(const char* text)
{
    // The clipboard belongs to a window of the mod, and only while it is written: Windows sends messages to the owner,
    // and this thread answers none.
    const size_t n = strlen(text) + 1;
    HWND w = CreateWindowExA(0, "STATIC", "", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    bool ok = false;
    for (int k = 0; k < 5 && !ok; k++)
    {
        if (!OpenClipboard(w))
        {
            Sleep(10);
            continue;
        } // another program has it open for a moment
        EmptyClipboard();
        HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, n);
        void* p = g ? GlobalLock(g) : nullptr;
        if (p)
        {
            memcpy(p, text, n);
            GlobalUnlock(g);
            ok = SetClipboardData(CF_TEXT, g) != nullptr;
        }
        if (g && !ok) GlobalFree(g);
        CloseClipboard();
        if (!ok) break;
    }
    if (w) DestroyWindow(w);
    return ok;
}
// Takes a lobby code from the clipboard: 1 a code, 0 there is none, -1 the clipboard didn't open. It is only called
// when the player asks for it, and nothing but a code is kept.
inline int PasteCode(char code[8])
{
    char t[2000] = "";
    bool open = false;
    code[0] = 0;
    for (int k = 0; k < 5 && !(open = OpenClipboard(nullptr) != FALSE); k++) Sleep(10); // another program has it open
    if (!open) return -1;
    HANDLE h = IsClipboardFormatAvailable(CF_TEXT) ? GetClipboardData(CF_TEXT) : nullptr;
    if (const char* p = h ? (const char*)GlobalLock(h) : nullptr)
    {
        size_t n = GlobalSize(h);
        if (n > sizeof(t) - 1) n = sizeof(t) - 1;
        strncpy_s(t, p, n);
        GlobalUnlock(h);
    }
    CloseClipboard();
    return coopcloud::CleanCode(t, code) ? 1 : 0;
}

inline unsigned long long MyId()
{
    if (cooplink::g_cloud) return g_room.phase != coopcloud::PH_ROOM ? 0 : g_room.host ? 1 : 2;
    return coopsteam::g_user ? coopsteam::g_user->GetSteamID().ConvertToUint64() : 0;
}
inline bool IsOwner()
{
    return g_st == St::In && g_ownerId && g_ownerId == MyId();
}
inline const char* Name(unsigned long long id)
{
    if (cooplink::g_cloud)
    {
        for (auto& m : g_members)
            if (m.id == id) return m.name;
        return "?";
    }
    if (!coopsteam::g_friends) return "?";
    if (id == MyId()) return coopsteam::g_friends->GetPersonaName();
    const char* n = coopsteam::g_friends->GetFriendPersonaName(CSteamID((uint64)id));
    return (n && *n) ? n : "?";
}
inline unsigned long long ConnectLobbyArg() // "+connect_lobby <id>": Steam started the game from an accepted invite
{
    const char* cl = GetCommandLineA();
    const char* p = cl ? strstr(cl, "+connect_lobby") : nullptr;
    if (!p) return 0;
    p += 14;
    while (*p == ' ' || *p == '"') p++;
    return _strtoui64(p, nullptr, 10);
}
inline void PublishMe() // sends this player's own data, on entering and whenever it changes
{
    if (cooplink::g_cloud)
    { // the host's setup goes with it; the link repeats it until it has arrived
        RoomSay s;
        memset(&s, 0, sizeof(s));
        if (g_st != St::In)
        {
            coopcloud::SetState(&s, 0);
            return;
        }
        s.ver = 1;
        s.ready = g_meReady ? 1 : 0;
        s.save = (int8_t)g_mySave;
        s.game = g_game;
        strcpy_s(s.mic, g_myMic[0] ? g_myMic : "wait");
        strcpy_s(s.name, g_myName);
        if (g_room.host)
        {
            s.diff = (uint8_t)g_diff;
            s.start = g_roomStart;
            strcpy_s(s.mode, g_mode);
            s.hear = g_myHear;
        }
        coopcloud::SetState(&s, sizeof(s));
        return;
    }
    if (g_st != St::In || !coopsteam::g_mm) return;
    coopsteam::g_mm->SetLobbyMemberData(g_lobby, "ready", g_meReady ? "1" : "0");
    coopsteam::g_mm->SetLobbyMemberData(g_lobby, "mic", g_myMic[0] ? g_myMic : "wait");
    coopsteam::g_mm->SetLobbyMemberData(g_lobby, "save", g_mySave < 0 ? "" : g_mySave ? "1" : "0");
    char g[16];
    sprintf_s(g, "%u", g_game);
    coopsteam::g_mm->SetLobbyMemberData(g_lobby, "game", g);
}

inline void Create()
{
    if (cooplink::g_cloud)
    {
        if (!cooplink::Ready() || g_st == St::Creating || g_st == St::Joining || g_st == St::In) return;
        coopcloud::HostRoom();
        g_st = St::Creating;
        InterlockedIncrement(&g_ver);
        return;
    }
    if (!coopsteam::g_mm || g_st == St::Creating || g_st == St::Joining || g_st == St::In) return;
    g_call = coopsteam::g_mm->CreateLobby(k_ELobbyTypeFriendsOnly, 2); // for two players
    if (g_call)
        g_st = St::Creating;
    else
    {
        g_st = St::Failed;
        strcpy_s(g_err, "Steam would not start a lobby.");
    }
    InterlockedIncrement(&g_ver);
}
inline void Join(unsigned long long lobbyId, const char* who)
{
    if (!coopsteam::g_mm || !lobbyId || g_st == St::Creating || g_st == St::Joining) return;
    if (g_st == St::In)
    {
        coopsteam::g_mm->LeaveLobby(g_lobby);
        g_members.clear();
    }
    strcpy_s(g_joiningName, who ? who : "a friend");
    g_call = coopsteam::g_mm->JoinLobby(CSteamID((uint64)lobbyId));
    if (g_call)
        g_st = St::Joining;
    else
    {
        g_st = St::Failed;
        strcpy_s(g_err, "Steam would not join that lobby.");
    }
    InterlockedIncrement(&g_ver);
}
inline void JoinRoom(const char* code) // also from a lobby of this player's own, which is closed then
{
    if (!cooplink::g_cloud || !cooplink::Ready() || g_st == St::Joining || (g_st == St::In && !g_room.host) ||
        !coopcloud::JoinRoom(code))
        return;
    sprintf_s(g_joiningName, "%.3s-%s", code, code + 3);
    g_st = St::Joining;
    g_err[0] = 0;
    InterlockedIncrement(&g_ver);
}
inline void JoinListed(size_t i) // Steam: a friend's lobby from the Join game page
{
    if (i >= g_joinable.size()) return;
    const Joinable j = g_joinable[i];
    Join(j.lobbyId, j.name);
}
inline void Dismiss() // the player has read what went wrong
{
    if (g_st != St::Failed || !cooplink::Ready()) return;
    if (cooplink::g_cloud) coopcloud::LeaveRoom();
    g_st = St::None;
    g_err[0] = 0;
    InterlockedIncrement(&g_ver);
}
inline void Leave()
{
    if (cooplink::g_cloud)
    {
        if (cooplink::Ready()) coopcloud::LeaveRoom();
        g_room = {};
        coopcloud::SetState("", 0);
    }
    else if (g_st == St::In && coopsteam::g_mm)
        coopsteam::g_mm->LeaveLobby(g_lobby);
    g_st = St::None;
    g_members.clear();
    g_ownerId = 0;
    g_hostBuild[0] = 0;
    g_err[0] = 0;
    g_meReady = false;
    g_start[0] = g_startSeen[0] = 0;
    strcpy_s(g_mode, "new");
    g_chosen = false;
    g_diff = 1;
    InterlockedIncrement(&g_ver);
}
inline bool Invite() // puts the room's code on the clipboard, to send to a friend; Steam: opens the invite dialog
{
    if (g_st != St::In) return false;
    if (cooplink::g_cloud)
    {
        char t[16];
        sprintf_s(t, "%.3s-%s", g_room.code, g_room.code + 3);
        g_copied = ToClipboard(t);
        g_copiedAt = GetTickCount() | 1;
        InterlockedIncrement(&g_ver);
        return g_copied;
    }
    if (coopsteam::g_friends) coopsteam::g_friends->ActivateGameOverlayInviteDialog(g_lobby);
    return true;
}
// ---- the setup (the owner's alone), the ready flag and the launch ----
inline void SetMode(const char* mode)
{
    if (!IsOwner() || !mode || !*mode) return;
    strncpy_s(g_mode, mode, _TRUNCATE);
    if (cooplink::g_cloud)
        PublishMe();
    else
        coopsteam::g_mm->SetLobbyData(g_lobby, "coop_mode", mode);
    InterlockedIncrement(&g_ver);
}
inline void Choose(const char* mode) // the host's own pick
{
    g_chosen = true;
    if (!IsOwner() || !strcmp(mode, g_mode)) return;
    SetMode(mode);
    printf("[lobby] campaign choice: %s\n", mode);
}
inline void SetReady(bool r);
// Until the host picks something: Continue, if these two have played together before and both have a saved game. A new
// game would replace it. A host who is ready has said so to the other choice, and so isn't any more.
inline void Suggest()
{
    if (g_chosen || !IsOwner()) return;
    bool cont = g_game && g_mySave == 1;
    for (auto& m : g_members)
        if (!m.me && (m.save == 0 || m.game != g_game)) cont = false;
    const char* mode = cont ? "cont" : "new";
    if (!strcmp(mode, g_mode)) return;
    SetReady(false);
    SetMode(mode);
    printf("[lobby] campaign choice: %s (until the host picks one)\n", mode);
}
inline void GameFile(const wchar_t* path)
{
    wcscpy_s(g_gameFile, path);
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"r") || !f) return;
    if (fscanf_s(f, "%x", &g_game) != 1) g_game = 0;
    fclose(f);
}
inline void KeepGame(uint32_t game)
{
    g_game = game;
    PublishMe();
    FILE* f = nullptr;
    if (!g_gameFile[0] || _wfopen_s(&f, g_gameFile, L"w") || !f) return;
    fprintf(f, "%08X\n", game);
    fclose(f);
}
// yes: the two have been in a level together for a while. Asked in every pass of the main loop.
inline void Together(bool yes)
{
    static bool s_were = false;
    const Member* other = nullptr;
    for (auto& m : g_members)
        if (!m.me && !other) other = &m;
    if (!yes || g_st != St::In || !other)
    {
        s_were = false;
        return;
    }
    if (!IsOwner())
    {
        if (other->game && other->game != g_game) KeepGame(other->game);
        return;
    }
    if (s_were) return;
    s_were = true;
    g_chosen = false; // what they'll want next is to go on
    uint32_t n = 0;
    if (g_game && other->game == g_game) return;
    if (coopcloud::Random(&n, 4)) KeepGame(n | 1);
}
inline void SetDiff(int d)
{
    if (!IsOwner() || d < 0 || d > 4) return;
    char b[4];
    sprintf_s(b, "%d", d);
    g_diff = d;
    if (cooplink::g_cloud)
        PublishMe();
    else
        coopsteam::g_mm->SetLobbyData(g_lobby, "coop_diff", b);
    InterlockedIncrement(&g_ver);
}
inline void SetHear(bool v) // this player's own switch, in every pass. In a lobby it counts while they are its host
{
    g_myHear = v;
    if (g_hear == v || (g_st == St::In && !IsOwner())) return;
    g_hear = v;
    if (IsOwner())
    {
        if (cooplink::g_cloud)
            PublishMe();
        else
            coopsteam::g_mm->SetLobbyData(g_lobby, "coop_hear", v ? "1" : "0");
    }
    InterlockedIncrement(&g_ver);
}
inline void SetReady(bool r)
{
    if (g_meReady != r)
    {
        g_meReady = r;
        PublishMe();
        InterlockedIncrement(&g_ver);
    }
}
inline void SetMic(const char* m)
{
    if (m && strcmp(m, g_myMic))
    {
        strncpy_s(g_myMic, m, _TRUNCATE);
        PublishMe();
    }
}
inline void SetSave(int v)
{
    if (v != g_mySave)
    {
        g_mySave = v;
        PublishMe();
    }
}
inline bool AllReady() // everyone in the lobby is ready, this player too
{
    if (g_st != St::In || g_members.empty() || (cooplink::g_cloud && g_members.size() < 2))
        return false; // a host who sets Ready first still waits for the friend
    for (auto& m : g_members)
        if (!m.ready) return false;
    return true;
}
inline bool CanStart() // everyone is ready, and what was chosen can start on every machine
{
    if (!AllReady()) return false;
    if (!strcmp(g_mode, "cont"))
        for (auto& m : g_members)
            if (m.save == 0) return false; // no game to continue there, which the page says
    return true;
}
inline void Start() // the owner: a new coop_start, at which every machine launches coop_mode
{
    if (!IsOwner()) return;
    char b[24];
    sprintf_s(b, "%lu", (unsigned long)GetTickCount() | 1);
    if (cooplink::g_cloud)
    {
        g_roomStart = strtoul(b, nullptr, 10);
        strcpy_s(g_start, b);
        PublishMe();
        return;
    }
    coopsteam::g_mm->SetLobbyData(g_lobby, "coop_start", b);
}
inline bool TakeStart() // true once for each new coop_start; a value that was there on joining doesn't count
{
    if (!g_start[0] || !strcmp(g_start, g_startSeen)) return false;
    strcpy_s(g_startSeen, g_start);
    return true;
}

inline void RoomPump(unsigned build) // brings in the room's state and what the other player says
{
    static long s_session = 0;
    static bool s_first = false; // nothing has been read from this partner yet
    RoomSay said;
    // This is read before Look, so that it never comes from a later partner than the one that Look names.
    const bool heard = coopcloud::PartnerState(&said, sizeof(said)) == (int)sizeof(said) && said.ver == 1;
    coopcloud::View v;
    coopcloud::Look(&v);
    const St st = v.phase == coopcloud::PH_ROOM      ? St::In
                  : v.phase == coopcloud::PH_OPENING ? (v.host ? St::Creating : St::Joining)
                  : v.phase == coopcloud::PH_FAILED  ? St::Failed
                                                     : St::None;
    bool changed = st != g_st || v.partner != g_room.partner || v.host != g_room.host || strcmp(v.code, g_room.code) ||
                   strcmp(v.trouble, g_room.trouble);
    const bool entered = st == St::In && g_st != St::In;
    g_room = v;
    g_st = st;
    if (st == St::Failed && strcmp(g_err, v.err))
    {
        strcpy_s(g_err, v.err);
        changed = true;
    }
    if (entered)
    {
        g_meReady = false;
        g_roomStart = 0;
        g_start[0] = g_startSeen[0] = 0;
        strcpy_s(g_mode, "new");
        g_chosen = false;
        g_diff = 1;
        sprintf_s(g_hostBuild, "%u", build);
        g_copiedAt = 0;
    } // g_hostBuild is this build, because the server lets in no other
    if (st != St::In)
    {
        if (!g_members.empty())
        {
            g_members.clear();
            changed = true;
        }
        g_ownerId = 0;
        PublishMe();
        if (changed) InterlockedIncrement(&g_ver);
        return;
    }
    const bool same = v.session == s_session;
    if (!same)
    {
        s_session = v.session;
        s_first = true;
    }
    std::vector<Member> now;
    g_ownerId = 1;
    Member me{};
    me.id = v.host ? 1 : 2;
    me.owner = v.host;
    me.me = true;
    me.ready = g_meReady;
    me.save = g_mySave;
    strcpy_s(me.name, g_myName[0] ? g_myName : v.host ? "Host" : "Guest");
    strcpy_s(me.mic, g_myMic[0] ? g_myMic : "wait");
    now.push_back(me);
    if (v.partner == coopcloud::PA_LINKED || v.partner == coopcloud::PA_LOST)
    {
        Member p{};
        p.id = v.host ? 2 : 1;
        p.owner = !v.host;
        p.save = -1;
        p.away = v.partner == coopcloud::PA_LOST;
        strcpy_s(p.name, v.host ? "Guest" : "Host");
        strcpy_s(p.mic, "wait");
        if (same && heard)
        {
            said.name[sizeof(said.name) - 1] = said.mic[sizeof(said.mic) - 1] = said.mode[sizeof(said.mode) - 1] = 0;
            CleanName(said.name);
            CleanName(said.mic);
            CleanName(said.mode);
            if (said.name[0]) strcpy_s(p.name, said.name);
            strcpy_s(p.mic, said.mic);
            p.ready = said.ready && !p.away;
            p.save = said.save;
            p.game = said.game;
            if (!v.host)
            {
                char st2[24] = "";
                if (said.start) sprintf_s(st2, "%lu", (unsigned long)said.start);
                const bool ok = said.diff <= 4 && ModeOk(said.mode);
                static bool s_bad = false;
                if (!ok && !s_bad)
                    printf(
                        "[lobby] !! the host's choice is not one this build can start (%s): their start will not start this game\n",
                        said.mode);
                s_bad = !ok;
                if (s_first || !ok) strcpy_s(g_startSeen, st2); // a start from before this player came doesn't count
                if (ok)
                {
                    if (strcmp(said.mode, g_mode) || said.diff != g_diff || (said.hear != 0) != g_hear) changed = true;
                    strcpy_s(g_mode, said.mode);
                    g_diff = said.diff;
                    g_hear = said.hear != 0;
                }
                if (strcmp(st2, g_start))
                {
                    strcpy_s(g_start, st2);
                    changed = true;
                }
            }
            s_first = false;
        }
        now.insert(p.owner ? now.begin() : now.end(), p);
    }
    changed = changed || now.size() != g_members.size();
    for (size_t i = 0; !changed && i < now.size(); i++)
    {
        const Member &a = now[i], &b = g_members[i];
        changed = a.id != b.id || strcmp(a.name, b.name) || a.ready != b.ready || a.away != b.away ||
                  strcmp(a.mic, b.mic) || a.save != b.save || a.game != b.game;
    }
    g_members = now;
    PublishMe();
    if (g_copiedAt && coopcloud::Since(g_copiedAt, GetTickCount()) > 6000)
    {
        g_copiedAt = 0;
        changed = true;
    } // signed (Since), because the stamp can be one tick ahead
    if (changed) InterlockedIncrement(&g_ver);
}
inline void Pump(unsigned build) // called a few times a second
{
    if (cooplink::g_cloud)
    {
        RoomPump(build);
        Suggest();
        return;
    }
    bool failed = false;
    if ((g_st == St::Creating || g_st == St::Joining) && coopsteam::g_utils &&
        coopsteam::g_utils->IsAPICallCompleted(g_call, &failed))
    {
        if (g_st == St::Creating)
        {
            LobbyCreated_t r{};
            bool ok =
                coopsteam::g_utils->GetAPICallResult(g_call, &r, sizeof(r), LobbyCreated_t::k_iCallback, &failed) &&
                !failed && r.m_eResult == k_EResultOK;
            if (ok)
            {
                g_lobby = CSteamID((uint64)r.m_ulSteamIDLobby);
                g_st = St::In;
                char b[16];
                sprintf_s(b, "%u", build);
                coopsteam::g_mm->SetLobbyData(g_lobby, "coop_build", b);
                coopsteam::g_mm->SetLobbyData(g_lobby, "coop", "1");
                coopsteam::g_mm->SetLobbyData(g_lobby, "coop_mode", "new");
                coopsteam::g_mm->SetLobbyData(g_lobby, "coop_diff", "1");
                coopsteam::g_mm->SetLobbyData(g_lobby, "coop_hear", g_myHear ? "1" : "0");
                g_meReady = g_chosen = false;
                g_startSeen[0] = 0;
                PublishMe();
            }
            else
            {
                g_st = St::Failed;
                sprintf_s(g_err, "Steam could not create the lobby (result %d).", (int)r.m_eResult);
            }
        }
        else
        {
            LobbyEnter_t r{};
            bool ok = coopsteam::g_utils->GetAPICallResult(g_call, &r, sizeof(r), LobbyEnter_t::k_iCallback, &failed) &&
                      !failed && r.m_EChatRoomEnterResponse == (uint32)k_EChatRoomEnterResponseSuccess;
            if (ok)
            {
                g_lobby = CSteamID((uint64)r.m_ulSteamIDLobby);
                g_st = St::In;
                const char* st = coopsteam::g_mm->GetLobbyData(g_lobby, "coop_start"); // an earlier start doesn't count
                strncpy_s(g_startSeen, st ? st : "", _TRUNCATE);
                g_meReady = false;
                PublishMe();
            }
            else
            {
                g_st = St::Failed;
                sprintf_s(g_err, "Steam did not let you into that lobby (response %u).",
                    (unsigned)r.m_EChatRoomEnterResponse);
            }
        }
        InterlockedIncrement(&g_ver);
    }
    if (g_st != St::In || !coopsteam::g_mm) return;
    std::vector<Member> now;
    unsigned long long me = MyId(), owner = coopsteam::g_mm->GetLobbyOwner(g_lobby).ConvertToUint64();
    int n = coopsteam::g_mm->GetNumLobbyMembers(g_lobby);
    for (int i = 0; i < n && i < 8; i++)
    {
        Member m{};
        CSteamID sid = coopsteam::g_mm->GetLobbyMemberByIndex(g_lobby, i);
        m.id = sid.ConvertToUint64();
        strncpy_s(m.name, Name(m.id), _TRUNCATE);
        CleanName(m.name);
        m.owner = m.id == owner;
        m.me = m.id == me;
        const char* rd = coopsteam::g_mm->GetLobbyMemberData(g_lobby, sid, "ready");
        m.ready = rd && rd[0] == '1';
        const char* mc = coopsteam::g_mm->GetLobbyMemberData(g_lobby, sid, "mic");
        strncpy_s(m.mic, mc ? mc : "", _TRUNCATE);
        const char* sv = coopsteam::g_mm->GetLobbyMemberData(g_lobby, sid, "save");
        m.save = (sv && *sv) ? (sv[0] == '1') : -1;
        const char* gm = coopsteam::g_mm->GetLobbyMemberData(g_lobby, sid, "game");
        m.game = gm ? strtoul(gm, nullptr, 10) : 0;
        now.push_back(m);
    }
    const char* hb = coopsteam::g_mm->GetLobbyData(g_lobby, "coop_build");
    const char* md = coopsteam::g_mm->GetLobbyData(g_lobby, "coop_mode");
    if (!md || !*md) md = "new";
    const char* df = coopsteam::g_mm->GetLobbyData(g_lobby, "coop_diff");
    int d = (df && *df) ? atoi(df) : 1;
    if (d < 0 || d > 4) d = 1;
    const char* st = coopsteam::g_mm->GetLobbyData(g_lobby, "coop_start");
    if (!st) st = "";
    const char* hr = coopsteam::g_mm->GetLobbyData(g_lobby, "coop_hear");
    const bool hear = !hr || hr[0] != '0';
    bool changed = now.size() != g_members.size() || owner != g_ownerId || strcmp(hb ? hb : "", g_hostBuild) != 0 ||
                   strcmp(md, g_mode) != 0 || d != g_diff || strcmp(st, g_start) != 0 || hear != g_hear;
    for (size_t i = 0; !changed && i < now.size(); i++)
        changed = now[i].id != g_members[i].id || strcmp(now[i].name, g_members[i].name) != 0 ||
                  now[i].ready != g_members[i].ready || strcmp(now[i].mic, g_members[i].mic) != 0 ||
                  now[i].save != g_members[i].save || now[i].game != g_members[i].game;
    if (changed)
    {
        g_members = now;
        g_ownerId = owner;
        strncpy_s(g_hostBuild, hb ? hb : "", _TRUNCATE);
        strncpy_s(g_mode, md, _TRUNCATE);
        g_diff = d;
        g_hear = hear;
        strncpy_s(g_start, st, _TRUNCATE);
        InterlockedIncrement(&g_ver);
    }
    if (IsOwner() && (!coopsteam::g_mm->GetLobbyData(g_lobby, "coop_mode")[0]))
    { // the host has left and this player owns the lobby: an empty setup starts over
        coopsteam::g_mm->SetLobbyData(g_lobby, "coop_mode", "new");
        coopsteam::g_mm->SetLobbyData(g_lobby, "coop_diff", "1");
    }
    Suggest();
}
inline void RefreshJoinable() // Steam: the friends who are in a lobby; a room: the last one this player was a guest in
{
    if (cooplink::g_cloud)
    {
        char last[8] = "", token[33];
        bool host = false;
        if (g_st == St::In || g_st == St::Joining || !coopcloud::LastRoom(last, token, &host) || host)
            last[0] = 0; // a room of this player's own comes back under Host game
        if (strcmp(last, g_lastCode))
        {
            strcpy_s(g_lastCode, last);
            InterlockedIncrement(&g_ver);
        }
        return;
    }
    if (!coopsteam::g_friends) return;
    std::vector<Joinable> now;
    int n = coopsteam::g_friends->GetFriendCount(k_EFriendFlagImmediate);
    for (int i = 0; i < n && now.size() < 12; i++)
    {
        CSteamID f = coopsteam::g_friends->GetFriendByIndex(i, k_EFriendFlagImmediate);
        FriendGameInfo_t gi{};
        if (!coopsteam::g_friends->GetFriendGamePlayed(f, &gi) || gi.m_gameID.AppID() != kAppId ||
            !gi.m_steamIDLobby.IsValid())
            continue;
        Joinable j{};
        j.friendId = f.ConvertToUint64();
        j.lobbyId = gi.m_steamIDLobby.ConvertToUint64();
        strncpy_s(j.name, Name(j.friendId), _TRUNCATE);
        CleanName(j.name);
        now.push_back(j);
    }
    bool changed = now.size() != g_joinable.size();
    for (size_t i = 0; !changed && i < now.size(); i++)
        changed = now[i].lobbyId != g_joinable[i].lobbyId || strcmp(now[i].name, g_joinable[i].name) != 0;
    if (changed)
    {
        g_joinable = now;
        InterlockedIncrement(&g_ver);
    }
}
inline unsigned long long PartnerId() // the first other member, whom the link talks to
{
    for (auto& m : g_members)
        if (!m.me) return m.id;
    return 0;
}
} // namespace cooplobby
