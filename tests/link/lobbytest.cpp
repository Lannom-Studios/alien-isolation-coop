// Tests the mod's lobby, menu pages and link (net/lobby.h, menu/menu.h, net/link.h) without the game. The `lobby` part
// of run.py drives two of these.
//
//  lobbytest <server> <player name> <room file>
//
// It reads one command from each line. What a player does:
//
//  open host | open join   goes to that page of the Multiplayer menu (Host game opens a lobby)
//  type <keys>             on the Join page; "<" is Backspace, "~" is Delete
//  paste                   Ctrl+V there
//  press <row>             presses the button with that text ("Join", "Lobby code", "Leave lobby" ...) on the open page
//  ready <0|1>             the Ready row
//
// What the game would do, or what nobody can see here:
//
//  clip <text> | mic <state> | mode <text> | diff <n> | save <0|1> | say <text> | playing [level] | together <0|1>
//
// It prints both pages whenever they change ("PAGE host <title> | <row> | ...", with "> text  value" for a button and
// "text < option >" for a choice), START <mode> <difficulty> when the game would start, and HEARD <text>.
//
// The clipboard is a file beside the room file, shared by all of these programs that were started there. The PC's own
// clipboard is never touched, and Windows gives nobody access to it while the screen is locked.
#ifndef COOP_BUILD
#define COOP_BUILD 42
#endif
#include "core/base.h"
#include <string>

static std::string g_clip; // The file that stands in for the clipboard
static DWORD ClipNumber()
{
    WIN32_FILE_ATTRIBUTE_DATA d;
    return GetFileAttributesExA(g_clip.c_str(), GetFileExInfoStandard, &d) ? d.ftLastWriteTime.dwLowDateTime | 1 : 1;
}
static HANDLE ClipGet()
{
    static HGLOBAL s_g = nullptr;
    char t[4096] = "";
    DWORD n = 0;
    if (s_g) GlobalFree(s_g);
    HANDLE f = CreateFileA(g_clip.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, 0, nullptr);
    if (f != INVALID_HANDLE_VALUE)
    {
        ReadFile(f, t, sizeof(t) - 1, &n, nullptr);
        CloseHandle(f);
    }
    s_g = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, n + 1);
    memcpy(GlobalLock(s_g), t, n);
    GlobalUnlock(s_g);
    return s_g;
}
// The file is replaced in one step, because another one of these programs may be reading it.
static HANDLE ClipSet(HANDLE g)
{
    const std::string part = g_clip + "." + std::to_string(GetCurrentProcessId());
    FILE* f = nullptr;
    if (fopen_s(&f, part.c_str(), "wb") || !f) return nullptr;
    fputs((const char*)GlobalLock(g), f);
    GlobalUnlock(g);
    fclose(f);
    return MoveFileExA(part.c_str(), g_clip.c_str(), MOVEFILE_REPLACE_EXISTING) ? g : nullptr;
}
#define OpenClipboard(w) true
#define CloseClipboard() true
#define EmptyClipboard() true
#define IsClipboardFormatAvailable(f) true
#define GetClipboardSequenceNumber ClipNumber
#define GetClipboardData(f) ClipGet()
#define SetClipboardData(f, g) ClipSet(g)
#include "net/link.h"
#include "menu/menu.h"

static std::deque<std::string> g_cmd;
static CRITICAL_SECTION g_cmdCs;
static DWORD WINAPI ReadCommands(LPVOID)
{
    char line[400];
    while (fgets(line, sizeof(line), stdin))
    {
        line[strcspn(line, "\r\n")] = 0;
        EnterCriticalSection(&g_cmdCs);
        g_cmd.push_back(line);
        LeaveCriticalSection(&g_cmdCs);
    }
    ExitProcess(0);
}
static std::string PageText(const char* name, const MpPageSpec& p)
{
    std::string t = std::string("PAGE ") + name + " " + p.title;
    bool said = false;
    for (int i = 0; i < p.n; i++)
    {
        const MpRowSpec& r = p.rows[i];
        const std::string v = r.value[0] && strcmp(r.value, " ") ? std::string("  ") + r.value : "";
        if (r.kind == MP_TEXT)
        {
            if (strcmp(r.text, " "))
            {
                t += said ? " " : " | ";
                t += r.text;
                said = true;
            }
            continue;
        } // A message can take more than one row
        t += " | ";
        if (r.kind == MP_BUTTON) t += "> ";
        t += r.text + v;
        if (r.kind == MP_STEPPER)
            t += std::string(" < ") + g_mpOpts[r.set].label[r.sel] + " >";
        else if (r.kind == MP_CHECK)
            t += r.sel ? " < On >" : " < Off >";
    }
    return t;
}
static void Press(const std::string& row) // Presses the button with that text on the open page
{
    const MpPageSpec& p = g_mpPages[g_menuPage == MP_PAGE_JOIN];
    for (int i = 0; i < p.n; i++)
        if (p.rows[i].kind == MP_BUTTON && row == p.rows[i].text)
        {
            InterlockedExchange(&g_mpPress, p.rows[i].act);
            printf("PRESSED %s\n", row.c_str());
            return;
        }
    printf("NO ROW %s\n", row.c_str());
}
int main(int argc, char** argv)
{
    if (argc < 4)
    {
        puts("lobbytest <server> <player name> <room file>");
        return 2;
    }
    setvbuf(stdout, nullptr, _IONBF, 0);
    g_console = true; // printf goes to the mod's log. With this, the log's lines are printed here.
    g_clip = argv[3];
    g_clip = g_clip.substr(0, g_clip.find_last_of("\\/") + 1) + "clipboard.txt";
    InitializeCriticalSection(&g_cmdCs);
    InitializeCriticalSection(&g_mpCs);
    CloseHandle(CreateThread(nullptr, 0, ReadCommands, nullptr, 0, nullptr));
    cooplobby::SetMyName(argv[2]);
    wchar_t room[MAX_PATH];
    MultiByteToWideChar(CP_ACP, 0, argv[3], -1, room, MAX_PATH);
    cooplobby::GameFile((std::wstring(room) + L".game").c_str());
    if (!cooplink::OpenCloud(argv[1], room))
    {
        printf("NO LINK\n");
        return 3;
    }
    bool sent = false, hear = true, together = false;
    long ver = -1;
    DWORD pumped = 0, looked = 0, described = 0;
    std::string host, join;
    g_keysOk = true;
    coopvoice::g_mic = coopvoice::MIC_WORKS;
    for (;; Sleep(15))
    {
        const DWORD now = GetTickCount();
        std::string c;
        EnterCriticalSection(&g_cmdCs);
        if (!g_cmd.empty())
        {
            c = g_cmd.front();
            g_cmd.pop_front();
        }
        LeaveCriticalSection(&g_cmdCs);
        const std::string word = c.substr(0, c.find(' ')),
                          rest = c.find(' ') == std::string::npos ? "" : c.substr(c.find(' ') + 1);
        if (word == "open")
        {
            g_menuPage = rest == "host" ? MP_PAGE_HOST : MP_PAGE_JOIN;
            InterlockedExchange(rest == "host" ? &g_mpWantCreate : &g_mpWantPrompt, 1);
            looked = 0;
        }
        else if (word == "type")
            for (char k : rest) KeyPut(k == '<' ? KEY_BACK : k == '~' ? KEY_CLEAR : toupper((unsigned char)k));
        else if (word == "paste")
            KeyPut(KEY_PASTE);
        else if (word == "press")
            Press(rest);
        else if (word == "ready")
        {
            EnterCriticalSection(&g_mpCs);
            g_mpWant[SET_READY] = rest == "1";
            LeaveCriticalSection(&g_mpCs);
        }
        else if (word == "mic")
        {
            static const char* const n[] = {"wait", "ok", "silent", "none", "blocked", "broken"};
            coopvoice::g_micOn = rest != "off";
            for (int i = 0; i < 6; i++)
                if (rest == n[i]) coopvoice::g_mic = i;
        }
        else if (word == "mode")
            cooplobby::Choose(rest.c_str());
        else if (word == "together")
            together = rest == "1";
        else if (word == "diff")
            cooplobby::SetDiff(atoi(rest.c_str()));
        else if (word == "save")
            cooplobby::SetSave(atoi(rest.c_str()));
        else if (word == "hear")
            coopvoice::g_hear = rest == "1";
        else if (word == "playing")
        {
            g_mpPartnerPlaying = !rest.empty();
            strcpy_s(g_mpPartnerLevel, rest.c_str());
        }
        else if (word == "clip")
            cooplobby::ToClipboard(rest.c_str());
        else if (word == "say")
            printf("SENT %d\n", cooplink::SendReliable(rest.c_str(), (int)rest.size()) ? 1 : 0);
        cooplink::Pump();
        char b[4096];
        int n;
        while ((n = cooplink::Recv(b, sizeof(b) - 1)) > 0)
        {
            b[n] = 0;
            printf("HEARD %s\n", b);
        }
        MpHandle(); // As the main loop does it (coop.cpp)
        if (cooplobby::g_hear != hear)
        {
            hear = cooplobby::g_hear;
            printf("HEAR %d\n", hear);
        }
        if (now - pumped > 250)
        {
            pumped = now;
            if (g_menuPage == MP_PAGE_JOIN && now - looked > 2000)
            {
                looked = now;
                cooplobby::RefreshJoinable();
            }
            cooplobby::Pump(COOP_BUILD);
            cooplobby::Together(together);
            if (cooplobby::g_st == cooplobby::St::In) cooplobby::SetMic(coopvoice::MicCode());
            if (cooplobby::IsOwner() && cooplobby::CanStart() && !sent)
            {
                sent = true;
                cooplobby::Start();
            }
            if (!cooplobby::AllReady()) sent = false;
            if (cooplobby::g_st == cooplobby::St::In && cooplobby::TakeStart())
            {
                printf("START %s %d\n", cooplobby::g_mode, cooplobby::g_diff);
                cooplobby::SetReady(false);
            }
        }
        if (cooplobby::g_ver != ver || now - described > 100)
        {
            ver = cooplobby::g_ver;
            described = now;
            MpDescribe();
            const std::string h = PageText("host", g_mpPages[0]), j = PageText("join", g_mpPages[1]);
            if (h != host)
            {
                host = h;
                printf("%s\n", h.c_str());
            }
            if (j != join)
            {
                join = j;
                printf("%s\n", j.c_str());
            }
            if (g_mpCuts)
            {
                printf("!!CUT %s\n", g_mpCutLast);
                g_mpCuts = 0;
            }
        }
    }
}
