#pragma once
// The telemetry edition: sends the mod's log to its developers, if the player said yes when installing it.
//
// This is the only file that differs from the branch "main", which sends nothing. The two editions play together.
//
// - The answer is in coop\reports.txt: "yes" sends, anything else doesn't, and neither does it without that file. It
//   can be changed at any time; the next start of the game goes by it.
// - What is sent is coop\logs\coop.log as it is, so anybody can read what that is: the build, the levels, what the
//   players and the characters did and where, errors and crashes. No names, no Steam or Epic accounts, no lobby codes,
//   no voice.
// - It goes to the co-op server while the game runs, every ten minutes what is new; the rest, and so a crash, at the
//   next start. The server keeps it for 60 days (server/README.md).
#include "core/base.h"

#define COOP_EDITION ", telemetry edition"
#define COOP_SENDS_REPORTS // for tests/link/reporttest.cpp

namespace telemetry
{
// ---- gzip: matches found through a hash of three bytes, written with deflate's fixed codes ----
class Zip
{
  public:
    static std::string Pack(const std::string& data)
    {
        Zip z;
        z.m_out.append("\x1f\x8b\x08\0\0\0\0\0\0\xff", 10);
        z.Bits(1, 1); // the only block
        z.Bits(1, 2); // of the kind with fixed codes
        z.Deflate(data);
        z.Symbol(256);
        z.Bits(0, 7); // to the end of the byte
        uint32_t crc = 0xFFFFFFFFu;
        for (const char c : data)
        {
            crc ^= static_cast<uint8_t>(c);
            for (int k = 0; k < 8; k++) crc = crc >> 1 ^ (crc & 1 ? 0xEDB88320u : 0);
        }
        for (const uint32_t v : {~crc, static_cast<uint32_t>(data.size())})
            for (int k = 0; k < 32; k += 8) z.m_out += static_cast<char>(v >> k);
        return std::move(z.m_out);
    }

  private:
    static constexpr int WINDOW = 1 << 15, TRIES = 24, LONGEST = 258;
    std::string m_out;
    uint32_t m_bits = 0;
    int m_count = 0;

    void Bits(uint32_t value, int n)
    {
        m_bits |= value << m_count;
        for (m_count += n; m_count >= 8; m_count -= 8, m_bits >>= 8) m_out += static_cast<char>(m_bits);
    }
    void Code(uint32_t code, int n) // a code goes out from its highest bit on
    {
        uint32_t turned = 0;
        for (int k = 0; k < n; k++) turned |= (code >> k & 1) << (n - 1 - k);
        Bits(turned, n);
    }
    void Symbol(int s)
    {
        if (s < 144)
            Code(0x30 + s, 8);
        else if (s < 256)
            Code(0x190 + s - 144, 9);
        else if (s < 280)
            Code(s - 256, 7);
        else
            Code(0xC0 + s - 280, 8);
    }
    void Match(int length, int distance)
    {
        static const int lengths[] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83,
            99, 115, 131, 163, 195, 227, 258};
        int k = _countof(lengths) - 1;
        while (lengths[k] > length) k--;
        Symbol(257 + k);
        Bits(length - lengths[k], k < 8 || k == 28 ? 0 : k / 4 - 1);
        int extra = 0, base = distance - 1; // a distance's code: how long it is, its second bit, the rest as it is
        while (base >> (extra + 2)) extra++;
        const int code = base < 4 ? base : 2 * extra + 2 + (base >> extra & 1);
        if (base < 4) extra = 0;
        Code(code, 5);
        Bits(base & ((1 << extra) - 1), extra);
    }
    void Deflate(const std::string& data)
    {
        const int size = static_cast<int>(data.size());
        std::vector<int> newest(1 << 15, -1), before(WINDOW, -1);
        const auto note = [&](int at) {
            if (at + 3 > size) return;
            int& slot = newest[(static_cast<uint8_t>(data[at]) << 10 ^ static_cast<uint8_t>(data[at + 1]) << 5 ^
                                   static_cast<uint8_t>(data[at + 2])) &
                               0x7FFF];
            before[at & (WINDOW - 1)] = slot;
            slot = at;
        };
        for (int at = 0; at < size;)
        {
            int best = 0, from = 0;
            note(at);
            for (int k = before[at & (WINDOW - 1)], tries = TRIES;
                at + 3 <= size && k >= 0 && at - k < WINDOW && tries > 0; k = before[k & (WINDOW - 1)], tries--)
            {
                int n = 0;
                while (n < LONGEST && at + n < size && data[k + n] == data[at + n]) n++;
                if (n > best) best = n, from = k;
            }
            if (best < 3)
            {
                Symbol(static_cast<uint8_t>(data[at++]));
                continue;
            }
            Match(best, at - from);
            for (int k = 1; k < best; k++) note(at + k);
            at += best;
        }
    }
};

// ---- the sending ----
static const DWORD EVERY_MS = 10 * 60 * 1000;
static const long PIECE = 4 * 1024 * 1024; // of the log in one report
static const size_t LARGEST = 1800000; // zipped: the server takes a little more
static wchar_t g_folder[MAX_PATH * 2]; // coop\logs\, with its closing backslash
static char g_server[200];

static bool Post(const std::string& path, const std::string& body) // whether the server has it
{
    const std::wstring url(g_server, g_server + strlen(g_server)), rest(path.begin(), path.end());
    wchar_t host[256] = L"";
    URL_COMPONENTS u = {sizeof(u)};
    u.lpszHostName = host;
    u.dwHostNameLength = 256;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &u)) return false;
    DWORD status = 0, size = sizeof(status);
    const HINTERNET session =
        WinHttpOpen(L"AICoop", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    const HINTERNET server = session ? WinHttpConnect(session, host, u.nPort, 0) : nullptr;
    const HINTERNET q =
        server ? WinHttpOpenRequest(server, L"POST", rest.c_str(), nullptr, WINHTTP_NO_REFERER,
                     WINHTTP_DEFAULT_ACCEPT_TYPES, u.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
               : nullptr;
    const bool ok =
        q &&
        WinHttpSendRequest(q, L"Content-Type: application/gzip\r\n", static_cast<DWORD>(-1),
            const_cast<char*>(body.data()), static_cast<DWORD>(body.size()), static_cast<DWORD>(body.size()), 0) &&
        WinHttpReceiveResponse(q, nullptr) &&
        WinHttpQueryHeaders(q, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
            &status, &size, WINHTTP_NO_HEADER_INDEX);
    if (q) WinHttpCloseHandle(q);
    if (server) WinHttpCloseHandle(server);
    if (session) WinHttpCloseHandle(session);
    return ok && status == 200;
}
static std::string ReadFrom(const wchar_t* name, long from, long most)
{
    std::string text;
    FILE* f = _wfsopen((std::wstring(g_folder) + name).c_str(), L"rb", _SH_DENYNO);
    if (!f) return text;
    if (!fseek(f, from, SEEK_SET))
    {
        text.resize(most);
        text.resize(fread(&text[0], 1, most, f));
    }
    fclose(f);
    return text;
}

// One session's log, and which part of it the server has. sent.txt keeps that for the next start. The log names its
// session, so that the next start knows whether sent.txt is about the log it finds.
struct Session
{
    unsigned id = 0;
    int part = 0;
    long sent = 0;

    void Keep() const
    {
        FILE* f = nullptr;
        if (_wfopen_s(&f, (std::wstring(g_folder) + L"sent.txt").c_str(), L"w") || !f) return;
        fprintf(f, "%08x %d %ld\n", id, part, sent);
        fclose(f);
    }
    bool Load()
    {
        const std::string text = ReadFrom(L"sent.txt", 0, 64);
        return sscanf_s(text.c_str(), "%x %d %ld", &id, &part, &sent) == 3 && sent >= 0;
    }
    std::string Name() const
    {
        char t[24];
        sprintf_s(t, "session %08x", id);
        return t;
    }
    bool Send(const wchar_t* log) // what is new in it, up to its last whole line; whether the server has it all
    {
        for (;;)
        {
            std::string text, zipped;
            for (long most = PIECE; zipped.empty() || zipped.size() > LARGEST; most /= 2)
            {
                text = ReadFrom(log, sent, most);
                text.resize(text.rfind('\n') + 1); // (npos + 1 = 0)
                if (text.empty()) return true;
                zipped = Zip::Pack(text);
            }
            char path[120];
            sprintf_s(
                path, "/v1/report?session=%08x&part=%d&build=%u", id, part + 1, static_cast<unsigned>(COOP_BUILD));
            if (!Post(path, zipped)) return false; // (the next time goes on from here)
            part++;
            sent += static_cast<long>(text.size());
        }
    }
};

static Session g_now;

static DWORD WINAPI Reports(LPVOID)
{
    Session last;
    const bool rest = last.Load() && ReadFrom(L"coop.1.log", 0, 16 * 1024).find(last.Name()) != std::string::npos;
    g_now.Keep(); // (coop.log is this session's from here on)
    const auto send = [](Session& s, const wchar_t* log) {
        try
        {
            return s.Send(log);
        }
        catch (const std::exception&) // no memory for it now
        {
            return false;
        }
    };
    for (int tries = 0; rest && tries < 5; tries++)
    {
        Sleep(30 * 1000); // (the game is still starting)
        if (send(last, L"coop.1.log")) break;
    }
    for (;;)
    {
        Sleep(EVERY_MS);
        send(g_now, L"coop.log");
        g_now.Keep();
    }
}

static void Start(const wchar_t* gameDir, const char* server)
{
    char answer[8] = "";
    FILE* f = nullptr;
    if (!_wfopen_s(&f, (std::wstring(gameDir) + L"coop\\reports.txt").c_str(), L"r") && f)
    {
        fread(answer, 1, sizeof(answer) - 1, f);
        fclose(f);
    }
    if (_strnicmp(answer, "yes", 3) || g_copyNo != 1)
    {
        printf(
            "[reports] this is the telemetry edition, but nobody agreed to send this log (coop\\reports.txt): it stays here\n");
        return;
    }
    BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&g_now.id), sizeof(g_now.id), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    printf(
        "[reports] this is the telemetry edition: this log goes to the mod's developers, as agreed in coop\\reports.txt, under the name \"%s\"\n",
        g_now.Name().c_str());
    swprintf_s(g_folder, L"%scoop\\logs\\", gameDir);
    strcpy_s(g_server, server);
    if (const HANDLE thread = CreateThread(nullptr, 0, Reports, nullptr, 0, nullptr))
    {
        SetThreadPriority(thread, THREAD_PRIORITY_LOWEST);
        CloseHandle(thread);
    }
}
} // namespace telemetry
