// Tests the reports of the telemetry edition (core/telemetry.h) without the game. The `reports` part of run.py starts
// it.
//
//  reporttest pack <file> <zipped file>
//      writes what the server would get of a file
//  reporttest send <server> <coop\logs\> <log>
//      sends what is new in a log, as the game does, and keeps in sent.txt how far it got
#define COOP_BUILD 45
#include "core/base.h"
#include "core/telemetry.h"

#ifdef COOP_SENDS_REPORTS
int wmain(int argc, wchar_t** argv)
{
    using namespace telemetry;
    if (argc == 4 && !wcscmp(argv[1], L"pack"))
    {
        FILE* f = nullptr;
        if (_wfopen_s(&f, argv[2], L"rb") || !f) return 2;
        std::string data;
        char b[65536];
        for (size_t n; (n = fread(b, 1, sizeof(b), f)) > 0;) data.append(b, n);
        fclose(f);
        const DWORD t = GetTickCount();
        const std::string zipped = Zip::Pack(data);
        if (_wfopen_s(&f, argv[3], L"wb") || !f) return 2;
        fwrite(zipped.data(), 1, zipped.size(), f);
        fclose(f);
        fprintf(stdout, "%zu -> %zu in %lu ms\n", data.size(), zipped.size(), GetTickCount() - t);
        return 0;
    }
    if (argc == 5 && !wcscmp(argv[1], L"send"))
    {
        WideCharToMultiByte(CP_ACP, 0, argv[2], -1, g_server, sizeof(g_server), nullptr, nullptr);
        wcscpy_s(g_folder, argv[3]);
        Session s;
        if (!s.Load())
            BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&s.id), sizeof(s.id), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
        s.Send(argv[4]);
        s.Keep();
        fprintf(stdout, "session %08x: %d part(s), %ld bytes\n", s.id, s.part, s.sent);
        return 0;
    }
    return 1;
}
#else
int main()
{
    puts("this edition sends no reports");
    return 3;
}
#endif
