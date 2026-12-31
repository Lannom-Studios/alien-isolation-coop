#pragma once
// The co-op link through Cloudflare's relay, part 3: the room, and what the rest of the mod calls.
//
// Two players meet in a room on the mod's server (server/). The host gets a code of six characters, and the other
// player enters it. The server gives each of them credentials for the relay, and passes on the other one's address
// there and public key. From then on the two talk through the relay. The server is asked again only when they lose each
// other (a crash, a new address).
//
// WebMain does the asking on a thread of its own, because a request can take seconds.
#include "net/cloud_link.h"
#include <winhttp.h>
#include <ctime>
#pragma comment(lib, "winhttp.lib")

namespace coopcloud
{
enum Phase
{
    PH_IDLE,
    PH_OPENING,
    PH_ROOM,
    PH_FAILED
};
// The server says that the partner is here, but nothing has come from them for this long: they aren't here. That
// happens when their game was closed before this host came back.
static const int UNHEARD_MS = 30000;
enum Partner
{
    PA_NONE,
    PA_JOINING,
    PA_CONNECTING,
    PA_LINKED,
    PA_LOST
};
struct RoomState
{
    Phase ph = PH_IDLE;
    bool host = false;
    char token[33] = "", err[220] = "";
    // gen: the number of this visit, to tell late answers apart. since: when the wait for the partner began.
    uint32_t gen = 0, since = 0;
    int peer = PA_NONE;
    uint32_t pollAt = 0, credsAt = 0, credsMs = 0;
    Addr posted;
    int webFails = 0;
    bool linkedOnce = false, ghost = false; // ghost: the partner has left, but still has the seat on the server
};
static RoomState R;
static uint32_t g_gen = 0;
struct Left
{
    std::string code, token, pub;
    int tries = 0;
};
// Visits that have ended. The server is told, so that the seat and the credentials are free. pub: the key of that
// visit, so that a message that comes late doesn't end the next one.
static std::vector<Left>& g_left = *new std::vector<Left>;
static std::string g_build;
// The file with the last room and this player's token, to come back after a crash.
static wchar_t g_roomFile[MAX_PATH] = L"";

// ---- the server ----
static std::string Hex(const uint8_t* p, int n)
{
    static const char d[] = "0123456789abcdef";
    std::string t;
    for (int i = 0; i < n; i++)
    {
        t += d[p[i] >> 4];
        t += d[p[i] & 15];
    }
    return t;
}
static bool UnHex(const std::string& t, uint8_t* out, int n)
{
    if ((int)t.size() != 2 * n) return false;
    for (int i = 0; i < 2 * n; i++)
    {
        const char c = t[i];
        const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (v < 0) return false;
        out[i / 2] = (uint8_t)(i & 1 ? out[i / 2] | v : v << 4);
    }
    return true;
}
static std::string Escape(const std::string& t)
{
    std::string o;
    char b[4];
    for (unsigned char c : t)
    {
        if (isalnum(c) || c == '-' || c == '.' || c == '_')
            o += (char)c;
        else
        {
            sprintf_s(b, "%%%02X", c);
            o += b;
        }
    }
    return o;
}
static std::string Field(const std::string& body, const char* name) // The value of a `name=value` line in an answer
{
    const std::string want = std::string(name) + "=";
    for (size_t at = 0; at < body.size();)
    {
        size_t end = body.find('\n', at);
        if (end == std::string::npos) end = body.size();
        if (!body.compare(at, want.size(), want)) return body.substr(at + want.size(), end - at - want.size());
        at = end + 1;
    }
    return "";
}
static HINTERNET g_webSession = nullptr, g_webHost = nullptr;
static bool g_webTls = true;
static std::string g_serverUrl;
static bool WebOpen()
{
    if (g_webHost) return true;
    std::wstring url(g_serverUrl.begin(), g_serverUrl.end());
    wchar_t host[256] = L"";
    URL_COMPONENTS u = {sizeof(u)};
    u.lpszHostName = host;
    u.dwHostNameLength = 256;
    if (url.empty() || !WinHttpCrackUrl(url.c_str(), 0, 0, &u)) return false;
    g_webSession =
        WinHttpOpen(L"AICoop", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!g_webSession)
        g_webSession = WinHttpOpen(L"AICoop", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
            WINHTTP_NO_PROXY_BYPASS, 0); // Windows before 8.1 doesn't know the automatic proxy setting
    if (!g_webSession) return false;
    WinHttpSetTimeouts(g_webSession, 5000, 5000, 5000, 10000);
    g_webTls = u.nScheme == INTERNET_SCHEME_HTTPS;
    g_webHost = WinHttpConnect(g_webSession, host, u.nPort, 0);
    return g_webHost != nullptr;
}
// Sends a form. Returns the status of the answer and its text in body, or 0 if no answer came or only a part of it.
static int Post(const std::string& path, const std::string& form, std::string* body)
{
    body->clear();
    if (!WebOpen()) return 0;
    HINTERNET q = WinHttpOpenRequest(g_webHost, L"POST", std::wstring(path.begin(), path.end()).c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, g_webTls ? WINHTTP_FLAG_SECURE : 0);
    if (!q) return 0;
    DWORD st = 0, sl = sizeof(st), n = 0;
    bool ok = WinHttpSendRequest(q, L"Content-Type: application/x-www-form-urlencoded\r\n", (DWORD)-1,
                  (void*)form.data(), (DWORD)form.size(), (DWORD)form.size(), 0) &&
              WinHttpReceiveResponse(q, nullptr) &&
              WinHttpQueryHeaders(q, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                  WINHTTP_HEADER_NAME_BY_INDEX, &st, &sl, WINHTTP_NO_HEADER_INDEX);
    char b[2048];
    while (ok && body->size() < 16384 && (ok = WinHttpReadData(q, b, sizeof(b), &n) != FALSE) && n) body->append(b, n);
    if (!ok) printf("[room] the co-op server didn't answer (Windows error %lu)\n", GetLastError());
    WinHttpCloseHandle(q);
    return ok ? (int)st : 0;
}
// Reads the relay's address and the credentials from an answer. ms: how long they last. The relay's name is looked up
// here, because this thread may wait.
static bool TakeCreds(const std::string& body, TurnCreds* c, uint32_t* ms)
{
    const std::string at = Field(body, "turn");
    const size_t colon = at.rfind(':');
    if (colon == std::string::npos) return false;
    c->user = Field(body, "user");
    c->pass = Field(body, "pass");
    c->altPort = (uint16_t)atoi(Field(body, "turn_alt").c_str());
    *ms = (uint32_t)atoi(Field(body, "ttl").c_str()) * 1000u;
    addrinfo want = {}, *got = nullptr;
    want.ai_family = AF_INET;
    want.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(at.substr(0, colon).c_str(), at.substr(colon + 1).c_str(), &want, &got) || !got)
    {
        printf("[room] the relay's name was not found (%s)\n", at.c_str());
        return false;
    }
    const sockaddr_in* a = (const sockaddr_in*)got->ai_addr;
    c->server.ip = ntohl(a->sin_addr.s_addr);
    c->server.port = ntohs(a->sin_port);
    freeaddrinfo(got);
    return !c->user.empty() && !c->pass.empty() && c->server.Set();
}

// ---- the last room, on disk (never under the link's lock, because a disk can take its time) ----
static CRITICAL_SECTION g_fileCs;
struct FileLock
{
    FileLock() { EnterCriticalSection(&g_fileCs); }
    ~FileLock() { LeaveCriticalSection(&g_fileCs); }
};
// True: there is one from the last 12 hours. The server forgets a room by then.
static bool LastRoom(char code[8], char token[33], bool* host)
{
    FILE* f = nullptr;
    code[0] = token[0] = 0;
    if (!g_roomFile[0]) return false;
    FileLock l;
    if (_wfopen_s(&f, g_roomFile, L"r") || !f) return false;
    char seat[8] = "";
    long long at = 0;
    const int n = fscanf_s(f, "%7s %32s %7s %lld", code, 8, token, 33, seat, 8, &at);
    fclose(f);
    if (host) *host = !strcmp(seat, "host");
    return n == 4 && _time64(nullptr) - at < 12 * 3600 && _time64(nullptr) >= at;
}
static void KeepRoom(uint32_t gen) // Writes the file, unless the player has left the room in the meantime
{
    if (!g_roomFile[0]) return;
    FileLock l;
    char t[100] = "";
    {
        Lock k;
        if (R.gen == gen && R.ph == PH_ROOM)
            sprintf_s(t, "%s %s %s %lld\n", g_code, R.token, R.host ? "host" : "guest", (long long)_time64(nullptr));
    }
    FILE* f = nullptr;
    if (t[0] && !_wfopen_s(&f, g_roomFile, L"w") && f)
    {
        fputs(t, f);
        fclose(f);
    }
}
static void ForgetRoom()
{
    if (g_roomFile[0])
    {
        FileLock l;
        DeleteFileW(g_roomFile);
    }
}

// ---- entering and leaving (under the lock) ----
static void End(bool tell)
{
    if (R.ph == PH_ROOM && tell)
    {
        SendBye();
        g_left.push_back({g_code, R.token, Hex(g_pk, 32)});
    }
    for (int i = 0; i < 2; i++)
    {
        W[i].t.Close(true);
        W[i] = Way();
    }
    DropSession();
    g_want = g_haveCreds = g_credsBad = g_byeSeen = false;
    g_relayTrouble.clear();
    g_creds = TurnCreds();
    const uint32_t gen = ++g_gen;
    R = RoomState();
    R.gen = gen;
    g_code[0] = 0;
    g_leftSet = false;
}
static void Enter(bool host, const char* code)
{
    End(true);
    Random(g_sk, 32);
    crypto_x25519_public_key(g_pk, g_sk); // A new key pair for every visit: the link's keys are never used twice
    R.ph = PH_OPENING;
    R.host = host;
    R.pollAt = Ms();
    strncpy_s(g_code, code, _TRUNCATE);
    memset(&C, 0, sizeof(C));
    SetEvent(g_webWake);
}
static void Fail(const std::string& why)
{
    End(false);
    R.ph = PH_FAILED;
    strncpy_s(R.err, why.c_str(), _TRUNCATE);
    Say("[room] %s\n", R.err);
}

static void AskOpen(const RoomState& r, const std::string& code) // Asks for a new room, or for a seat in one
{
    char last[8], token[33];
    bool mine = false, ask = true;
    const std::string pub = Hex(g_pk, 32);
    std::string form = "v=1&build=" + g_build + "&pub=" + pub, body;
    int st = 0;
    const bool was = LastRoom(last, token, &mine);
    if (r.host && was && mine)
    {
        // This player's own lobby is still open if the game crashed or was closed inside it. They get that one again,
        // and a partner who is still in it needs no new code. A new one is asked for only if the server says that the
        // old one is gone. Without an answer the partner may still be in it.
        st = Post(std::string("/v1/rooms/") + last + "/join", form + "&token=" + token, &body);
        if (st == 200 && Field(body, "seat") == "host")
        {
            ask = false;
            printf("[room] your lobby from before is still open: back in it\n");
        }
        else if (st == 200)
        {
            Lock l;
            g_left.push_back({Field(body, "code"), Field(body, "token"), pub});
        } // The code belongs to someone else by now: leave again
        else if (st == 409)
        {
            Lock l;
            g_left.push_back({last, token, ""});
        } // It is for another build. A partner who is still in it hears that it is over.
        else
            ask = st == 404 && Field(body, "error") == "none";
    }
    // A guest chooses their own token, so that asking again after a lost answer gives them the same seat as before.
    static std::string s_code, s_token;
    if (!r.host)
    {
        if (was && code == last)
        {
            s_code = code;
            s_token = token;
        } // This player was in that room: the same seat again
        else if (code != s_code)
        {
            uint8_t b[16];
            Random(b, 16);
            s_code = code;
            s_token = Hex(b, 16);
        }
        form += "&token=" + s_token;
    }
    if (ask) st = Post(r.host ? "/v1/rooms" : "/v1/rooms/" + code + "/join", form, &body);
    TurnCreds c;
    uint32_t ms = 0;
    const bool good = st == 200 && TakeCreds(body, &c, &ms);
    if (st == 404 && !r.host && was && code == last && Field(body, "error") == "none") ForgetRoom();
    {
        Lock l;
        // The player left while the server was answering, or it is a new room without a way to the relay.
        if (st == 200 && (R.gen != r.gen || (!good && r.host && ask)))
            g_left.push_back({Field(body, "code"), Field(body, "token"), pub});
        if (R.gen != r.gen) return;
        if (!good)
        {
            const std::string t = Field(body, "text");
            Fail(!t.empty()  ? t
                 : st == 429 ? "The co-op server has too many visitors right now. Try again later."
                 : st >= 500 ? "The co-op server is having trouble. Try again later."
                 : st        ? "The co-op server gave no usable answer. Try again."
                             : "Could not reach the co-op server. Check your internet connection.");
            return;
        }
        strncpy_s(g_code, Field(body, "code").c_str(), _TRUNCATE);
        strncpy_s(R.token, Field(body, "token").c_str(), _TRUNCATE);
        R.host = Field(body, "seat") == "host";
        R.ph = PH_ROOM;
        R.since = R.credsAt = Ms();
        R.credsMs = ms;
        g_iHost = R.host;
        g_creds = c;
        g_haveCreds = g_want = true;
        W[0].openAt = W[1].openAt = Ms();
        SetEvent(g_netWake);
        uint32_t session = 2166136261u;
        // The same number in both players' logs. Only 16 bits of it are written: all 32 would give the code away.
        for (const char* c = g_code; *c; c++) session = (session ^ (uint8_t)*c) * 16777619u;
        Say("[room] %s room (session %04X)\n", R.host ? "you host" : "you are in", (session ^ session >> 16) & 0xFFFF);
    }
    KeepRoom(r.gen);
}
// Works on the answer to AskHere: what it says about the partner, the credentials and the room. False: the room is
// over.
static bool TakeHere(const RoomState& r, int st, const std::string& body, const std::string& peer, const Addr& relay,
    bool renew, const TurnCreds* fresh, uint32_t ms)
{
    Lock l;
    const uint32_t now = Ms();
    if (R.gen != r.gen) return true;
    const int32_t waited = Since(R.since, now);
    const bool linked = LinkedAt(now);
    // A partner who has just gone silent may have a new address in a moment, however old the room is
    const bool hurry = waited < 120000 || (linked && Since(S.lastHeard, now) > 1000);
    R.pollAt = now + (hurry ? 2000 : waited < 600000 ? 5000 : waited < 3600000 ? 15000 : 30000);
    if (st == 410 || st == 403 || st == 404)
    {
        if (linked)
        {
            R.posted = relay;
            R.pollAt = now + 60000;
            return true;
        }
        Fail(R.host ? "The lobby has expired. Open a new one." : "The host closed the lobby.");
        return false;
    }
    if (st != 200)
    {
        R.webFails++;
        const int wait = R.webFails < 5 ? 1500 << R.webFails : 30000;
        R.pollAt = now + (uint32_t)wait;
        return true;
    }
    R.webFails = 0;
    if (relay.Set()) R.posted = relay;
    if (fresh)
    {
        g_creds = *fresh;
        R.credsAt = now;
        R.credsMs = ms;
        g_credsBad = false;
        g_credsNo++;
        g_credsAt = now;
        for (int i = 0; i < 2; i++)
            if (W[i].t.st != Turn::UP) W[i].openAt = now;
    }
    else if (renew)
    { // Refused: asked again in a minute, or in ten seconds if there is no address without new credentials
        R.credsAt = now - R.credsMs / 4 * 3 + 60000;
        if (g_credsBad) R.pollAt = now + 10000;
        const std::string t = Field(body, "renew_error");
        if (g_credsBad && !t.empty()) g_relayTrouble = t;
    }
    uint8_t pub[32];
    const Addr at = Addr::Parse(Field(body, "peer_relay").c_str());
    const bool here = peer == "here" && UnHex(Field(body, "peer_pub"), pub, 32) && at.Set();
    R.ghost = here && HasLeft(pub);
    if (R.ghost)
        R.peer = PA_NONE; // They said goodbye. Their game's message to the server is still on its way, or got lost.
    else if (here)
    {
        const bool moved = S.on && W[0].peer != at;
        if (SetPartner(pub, at))
            Say("[room] the other player is in the room: connecting\n");
        else if (moved)
            Say("[room] the other player has a new address on the relay\n");
        R.peer = PA_CONNECTING;
    }
    else if (linked)
        return true;
    else if (peer == "joining")
        R.peer = PA_JOINING;
    else
    {
        if (S.on)
        {
            Say("[room] the other player left the room\n");
            PartnerLeft();
            R.since = now;
        }
        R.peer = PA_NONE;
    }
    return true;
}
// Tells the server where this player is on the relay, and asks where the partner is. gone: the partner has left or gone
// silent, so their seat can be freed. renew: newer credentials are wanted, too.
static void AskHere(const RoomState& r, const std::string& code, const Addr& relay, bool gone, bool renew)
{
    std::string body, form = std::string("v=1&token=") + r.token;
    if (relay.Set()) form += "&relay=" + Escape(relay.Text());
    if (gone) form += "&gone=1";
    if (renew) form += "&renew=1";
    int st = Post("/v1/rooms/" + code + "/here", form, &body);
    // Something on the way to the server can answer too. An answer that isn't the co-op server's own, or isn't
    // complete, counts as none.
    const std::string peer = Field(body, "peer");
    if (st == 200 ? Field(body, "state") != "ok" || (peer != "none" && peer != "joining" && peer != "here")
                  : Field(body, "error").empty())
        st = 0;
    TurnCreds c;
    uint32_t ms = 0;
    const bool fresh = st == 200 && renew && TakeCreds(body, &c, &ms);
    if (!TakeHere(r, st, body, peer, relay, renew, fresh ? &c : nullptr, ms)) ForgetRoom();
}
static DWORD WINAPI WebMain(LPVOID)
{
    bool wasLinked = false;
    for (;;)
    {
        WaitForSingleObject(g_webWake, 200);
        {
            std::vector<std::string> say;
            {
                Lock l;
                say.swap(g_say);
            }
            for (const std::string& t : say) printf("%s", t.c_str());
        }
        for (;;)
        {
            Left x;
            {
                Lock l;
                if (g_left.empty()) break;
                x = g_left.front();
                g_left.erase(g_left.begin());
            }
            std::string b;
            const int st = Post("/v1/rooms/" + x.code + "/leave", "v=1&token=" + x.token + "&pub=" + x.pub, &b);
            if (!st && ++x.tries < 4)
            {
                Lock l;
                g_left.push_back(x);
                break;
            }
        } // Without an answer it is tried again, after the other work
        RoomState r;
        std::string code;
        Addr relay;
        bool ask = false, gone = false, renew = false, keep = false, forget = false;
        {
            Lock l;
            const uint32_t now = Ms();
            const bool linked = LinkedAt(now);
            if (g_byeSeen && R.ph == PH_ROOM)
            {
                g_byeSeen = false;
                if (R.host)
                {
                    Say("[room] the other player left the room\n");
                    PartnerLeft();
                    R.peer = PA_NONE;
                    R.since = R.pollAt = now;
                }
                else
                {
                    forget = true;
                    Fail("The host closed the lobby.");
                }
            }
            if (linked != wasLinked)
            {
                wasLinked = linked;
                if (linked)
                {
                    R.linkedOnce = keep = true;
                    Say("[room] connected to the other player through Cloudflare's relay\n");
                }
                else if (R.ph == PH_ROOM && S.on)
                {
                    Say("[room] !! the other player has gone silent: looking for them\n");
                    R.since = now;
                    R.pollAt = now;
                }
            }
            r = R;
            code = g_code;
            relay = W[0].t.st == Turn::UP ? W[0].t.relayed : Addr();
            if (R.ph == PH_ROOM)
            {
                const bool silent = !linked || S.deaf || Since(S.lastHeard, now) > 2000;
                gone = R.host && (R.ghost || (S.on && (S.heard ? Since(S.lastHeard, now) > 10000
                                                               : Since(S.startedMs, now) > UNHEARD_MS)));
                renew = Due(R.pollAt, now) &&
                        (g_credsBad || (R.credsMs && Since(R.credsAt, now) > (int32_t)(R.credsMs / 4 * 3)));
                ask = renew || (relay.Set() && ((relay != R.posted && !R.webFails) || (silent && Due(R.pollAt, now))));
            }
        }
        if (keep) KeepRoom(r.gen);
        if (forget) ForgetRoom();
        if (r.ph == PH_OPENING)
            AskOpen(r, code);
        else if (ask)
            AskHere(r, code, relay, gone, renew);
    }
}

// ---- what the rest of the mod calls, from any thread ----
static bool g_started = false;
static bool Start(const char* serverUrl, const char* build, const wchar_t* roomFile) // Starts the two threads, once
{
    if (g_started) return true;
    WSADATA w;
    if (WSAStartup(MAKEWORD(2, 2), &w)) return false;
    InitializeCriticalSection(&g_cs);
    InitializeCriticalSection(&g_fileCs);
    g_netWake = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    g_webWake = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    g_serverUrl = serverUrl;
    g_build = build;
    if (roomFile) wcsncpy_s(g_roomFile, roomFile, _TRUNCATE);
    HANDLE a = CreateThread(nullptr, 0, NetMain, nullptr, 0, nullptr),
           b = CreateThread(nullptr, 0, WebMain, nullptr, 0, nullptr);
    if (a)
    {
        SetThreadPriority(a, THREAD_PRIORITY_ABOVE_NORMAL);
        CloseHandle(a);
    }
    if (b) CloseHandle(b);
    return g_started = a && b;
}
// The characters of a code. Those that look like another one are left out: 0, 1, I, L, O.
static const char* const kCodeLetters = "ABCDEFGHJKMNPQRSTUVWXYZ23456789";
// Finds a room code in a text. It looks for these, in this order: ABC-DEF; ABCDEF or abcdef as the whole text; abc-def;
// ABCDEF as a word.
static bool CleanCode(const char* text, char out[8])
{
    out[0] = 0;
    if (!text) return false;
    std::string t(text, strnlen(text, 2000)), up = t;
    for (char& c : up) c = (char)toupper((unsigned char)c);
    // Is there a code at i, as a word of its own? hyphen: written with one. large: written in capital letters.
    const auto six = [&](size_t i, bool hyphen, bool large) {
        const size_t n = hyphen ? 7 : 6;
        if (i + n > t.size() || (i && isalnum((unsigned char)t[i - 1])) ||
            (i + n < t.size() && isalnum((unsigned char)t[i + n])))
            return false;
        std::string c;
        for (size_t k = 0; k < n; k++)
        {
            if (hyphen && k == 3)
            {
                if (t[i + 3] != '-') return false;
                continue;
            }
            if (!strchr(kCodeLetters, up[i + k]) || (large && t[i + k] != up[i + k])) return false;
            c += up[i + k];
        }
        strcpy_s(out, 8, c.c_str());
        return true;
    };
    for (size_t i = 0; i < t.size(); i++)
        if (six(i, true, true)) return true;
    size_t a = 0, z = t.size();
    while (a < z && isspace((unsigned char)t[a])) a++;
    while (z > a && isspace((unsigned char)t[z - 1])) z--;
    if (z - a == 6 && six(a, false, false)) return true;
    for (size_t i = 0; i < t.size(); i++)
        if (six(i, true, false)) return true;
    for (size_t i = 0; i < t.size(); i++)
        if (six(i, false, true)) return true;
    return false;
}
static void HostRoom()
{
    Lock l;
    if (R.ph != PH_OPENING && R.ph != PH_ROOM) Enter(true, "");
}
// Finds the code in the text and enters that room. This also works from inside a room: that one is left first, and its
// file is deleted before the new one can write its own.
static bool JoinRoom(const char* text)
{
    char c[8];
    if (!CleanCode(text, c)) return false;
    bool in;
    {
        Lock l;
        in = R.ph == PH_ROOM;
        if (in) End(true);
    }
    if (in) ForgetRoom();
    Lock l;
    Enter(false, c);
    return true;
}
static void LeaveRoom()
{
    bool in;
    {
        Lock l;
        in = R.ph == PH_ROOM;
        End(true);
    }
    if (in) ForgetRoom();
    SetEvent(g_webWake);
}

struct View
{
    Phase phase;
    bool host;
    char code[8], err[220], trouble[120];
    int partner;
    int pingMs;
    double lossPct;
    long queued, session, resent, dropped;
    double outMB, inMB;
}; // session: goes up when a partner comes in, and when the same one has started again
static void Look(View* v)
{
    Lock l;
    const uint32_t now = Ms();
    const bool linked = LinkedAt(now);
    memset(v, 0, sizeof(*v));
    v->phase = R.ph;
    v->host = R.host;
    v->session = g_sessions;
    strcpy_s(v->code, g_code);
    strcpy_s(v->err, R.err);
    v->partner = linked                    ? PA_LINKED
                 : S.on && S.heard         ? PA_LOST
                 : S.on                    ? (Since(S.startedMs, now) > UNHEARD_MS ? PA_NONE : PA_CONNECTING)
                 : R.peer == PA_CONNECTING ? PA_NONE
                                           : R.peer;
    v->pingMs = S.rttSet ? (int)(S.srtt + 0.5f) : -1;
    v->lossPct = S.Loss();
    v->queued = (long)S.txBytes;
    v->resent = C.resent;
    v->dropped = C.inboxFull + C.queueFull + C.tooLong;
    v->outMB = C.sentBytes / 1048576.0;
    v->inMB = C.recvBytes / 1048576.0;
    if (g_relayTrouble.size() && !linked)
        strncpy_s(v->trouble, g_relayTrouble.c_str(), _TRUNCATE);
    else if (R.webFails > 1 && !linked)
        strcpy_s(v->trouble, "the co-op server doesn't answer");
}
static bool Linked()
{
    if (!g_started) return false;
    Lock l;
    return LinkedAt(Ms());
}
static bool Send(const void* p, int n) // Unreliable: sent at once or not at all
{
    if (!g_started || n <= 0 || n > MSG_MAX) return false;
    Lock l;
    if (!S.heard || !Reachable()) return false;
    uint8_t b[PACKET_MAX];
    const int h = Begin(b, P_MSG);
    memcpy(b + h, p, (size_t)n);
    return Seal(b, h + n);
}
static bool SendReliable(const void* p, int n)
{
    if (!g_started) return false;
    Lock l;
    return QueueReliable((const uint8_t*)p, n, Ms());
}
static int Recv(void* buf, int max) // Returns the length of the next message, or 0 if there is none
{
    if (!g_started) return 0;
    Lock l;
    while (!g_inbox.empty())
    {
        Message m = std::move(g_inbox.front());
        g_inbox.pop_front();
        if (!m.reliable) g_inboxLoose--;
        if (m.d.empty()) continue;
        if ((int)m.d.size() > max)
        {
            C.tooLong++;
            continue;
        }
        memcpy(buf, m.d.data(), m.d.size());
        return (int)m.d.size();
    }
    return 0;
}
static void SetState(const void* p, int n)
{
    if (!g_started || n > STATE_MAX) return;
    Lock l;
    if (n == g_myStateN && !memcmp(g_myState, p, (size_t)n)) return;
    memcpy(g_myState, p, (size_t)n);
    g_myStateN = n;
    g_stateNews = true;
}
static int PartnerState(void* p, int max)
{
    if (!g_started) return 0;
    Lock l;
    if (!S.on || !S.heard || g_peerStateN > max) return 0;
    memcpy(p, g_peerState, (size_t)g_peerStateN);
    return g_peerStateN;
}
} // namespace coopcloud
