// Tests the co-op link (net/cloud_*.h) without the game. Two of these talk through a relay, and each checks everything
// that the other one sent. run.py starts them with a local relay, a local copy of the server and a bad network in
// between.
//
//  linktest <server url> host|join <code or -> [name=value ...]
//
//  seconds        how long to send
//  loss, dup      the share of the datagrams that get lost or are sent twice (0 to 1)
//  delay, jitter  in ms
//  build          the mod's build, as the server is told
//  file           the file for the last room
//  wait           how many seconds to wait for the partner
//  uptime         for how many days this PC claims to have been on
//  age            for how many seconds the room claims to have been open, from 3 s after the link is up on
//  strict         1: every address on the relay is as if it had an IP of its own, so nothing comes from one of the
//                 partner's that this player hasn't been told of
//  mute           nothing gets out for so many seconds, beginning 2 s after the link is up
//  down           nothing gets out or in for so many seconds, beginning 4 s after the link is up
//  cut            the relay forgets this player's address on the way in use, so many seconds after the link is up; more
//                 than one time can be given, with commas. cutout, cutin: only what goes to the relay is lost, or only
//                 what comes from it. cutall: the addresses on both ways at once
//  creds          how many seconds the relay's credentials last, as far as this program knows
//  leave          how many seconds after the end it leaves the lobby (without it, it is gone without a word)
#define COOPCLOUD_TEST
#include "net/cloud_room.h"
#include <cstdlib>
#include <map>

static uint32_t Crc(const uint8_t* p, int n)
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}
#pragma pack(push, 1)
struct Head
{
    uint8_t kind;
    uint32_t who, seq, crc;
}; // kind: U unreliable, R reliable, E the end. The end says how many of each were sent.
#pragma pack(pop)
static uint32_t g_who;
static int Make(uint8_t* b, uint8_t kind, uint32_t seq, int body)
{
    Head h = {kind, g_who, seq, 0};
    for (int i = 0; i < body; i++) b[sizeof(h) + i] = (uint8_t)(rand() >> 3);
    h.crc = Crc(b + sizeof(h), body);
    memcpy(b, &h, sizeof(h));
    return (int)sizeof(h) + body;
}
int main(int argc, char** argv)
{
    using namespace coopcloud;
    if (argc < 4)
    {
        printf("linktest <server url> host|join <code or -> [name=value ...]\n");
        return 2;
    }
    setvbuf(stdout, nullptr, _IONBF, 0);
    std::map<std::string, std::string> o;
    for (int i = 4; i < argc; i++)
    {
        const char* e = strchr(argv[i], '=');
        if (e) o[std::string(argv[i], (size_t)(e - argv[i]))] = e + 1;
    }
    const auto num = [&](const char* k, double d) { return o.count(k) ? atof(o[k].c_str()) : d; };
    g_fault.loss = num("loss", 0);
    g_fault.dup = num("dup", 0);
    g_fault.delayMs = (int)num("delay", 0);
    g_fault.jitterMs = (int)num("jitter", 0);
    if (o.count("uptime")) g_msShift = (uint32_t)(int64_t)(num("uptime", 0) * 86400000.0) - Ms();
    Random(&g_who, 4);
    srand(g_who);
    const double loss = g_fault.loss;
    g_fault.strict = num("strict", 0) != 0;
    const uint32_t mute = (uint32_t)(num("mute", 0) * 1000), creds = (uint32_t)(num("creds", 0) * 1000),
                   down = (uint32_t)(num("down", 0) * 1000);
    uint32_t age = (uint32_t)(num("age", 0) * 1000);
    std::vector<std::pair<uint32_t, std::string>> cuts;
    for (const char* k : {"cut", "cutout", "cutin", "cutall"})
        for (const char* p = o[k].c_str(); *p; p += strcspn(p, ","), p += *p == ',')
            cuts.push_back({(uint32_t)(atof(p) * 1000), k});
    uint32_t firstLink = 0;
    const std::string build = o.count("build") ? o["build"] : "test";
    const std::wstring file(o["file"].begin(), o["file"].end());
    if (!Start(argv[1], build.c_str(), file.c_str()))
    {
        printf("RESULT bad: no start\n");
        return 1;
    }
    const bool host = !strcmp(argv[2], "host");
    if (host)
        HostRoom();
    else if (!JoinRoom(argv[3]))
    {
        printf("RESULT bad: not a code\n");
        return 1;
    }

    const uint32_t t0 = Ms(), wait = (uint32_t)(num("wait", 30) * 1000), span = (uint32_t)(num("seconds", 10) * 1000);
    uint32_t linkedAt = 0, nextU = 0, nextR = 0, seqU = 0, seqR = 0, gotR = 0, theirs = 0, endR = 0, endU = 0, gotU = 0,
             said = 0, doneAt = 0;
    bool ended = false, theirEnd = false;
    long session = 0, refused = 0;
    int bad = 0;
    std::vector<bool> seenU;
    static uint8_t b[REL_MAX + 64], in[REL_MAX + 64];
    char why[200] = "";
    Phase ph = PH_IDLE;
    int pa = -1;
    uint32_t silentMax = 0, lastIn = 0;
    int rejoined = 0;
    struct
    {
        uint32_t n;
        char text[32];
    } mine = {0, ""}, seen = {0, ""};
    for (;;)
    {
        Sleep(2);
        const uint32_t now = Ms();
        View v;
        Look(&v);
        if (v.phase != ph)
        {
            ph = v.phase;
            if (ph == PH_ROOM) printf("CODE %s %s\n", v.code, v.host ? "host" : "guest");
            if (ph == PH_FAILED)
            {
                printf("RESULT failed: %s\n", v.err);
                Sleep(300);
                return 3;
            }
        }
        if (v.partner != pa)
        {
            pa = v.partner;
            static const char* const n[] = {"none", "joining", "connecting", "linked", "lost"};
            printf("PARTNER %s (%.1f s)%s%s\n", n[pa], Since(t0, now) / 1000.0, v.trouble[0] ? " | " : "", v.trouble);
        }
        if (v.session != session)
        {
            if (session)
            {
                printf("NEW SESSION\n");
                rejoined++;
            }
            session = v.session;
            seqR = gotR = seqU = gotU = 0;
            theirs = 0;
            seenU.clear();
            theirEnd = ended = false;
            linkedAt = 0;
        }
        if (v.partner == PA_LINKED && !linkedAt)
        {
            linkedAt = now;
            lastIn = now;
            nextU = nextR = now;
            printf("LINKED %.1f s, %d ms\n", Since(t0, now) / 1000.0, v.pingMs);
        }
        if (linkedAt && !firstLink) firstLink = now ? now : 1;
        if (creds)
        {
            Lock k;
            if (R.credsMs) R.credsMs = creds;
        }
        for (auto& c : cuts)
        {
            if (!firstLink || c.second.empty() || Since(firstLink, now) < (int32_t)c.first) continue;
            Lock k;
            printf("CUT %s after %.1f s\n", c.second.c_str(), c.first / 1000.0);
            for (int i = 0; i < 2; i++)
            {
                if (i != S.send && c.second != "cutall") continue;
                if (c.second != "cutin") g_fault.noOut.push_back(W[i].t.s);
                if (c.second != "cutout") g_fault.noIn.push_back(W[i].t.s);
            }
            c.second.clear();
        }
        if (mute && firstLink)
        {
            const bool quiet = Since(firstLink, now) > 2000 && Since(firstLink, now) < (int32_t)(2000 + mute);
            g_fault.loss = quiet ? 1 : loss;
        }
        if (down && firstLink)
        {
            Lock k;
            g_fault.deaf = Since(firstLink, now) > 4000 && Since(firstLink, now) < (int32_t)(4000 + down);
            g_fault.loss = g_fault.deaf ? 1 : loss;
        }
        if (age && firstLink && Since(firstLink, now) > 3000)
        {
            Lock k;
            R.since -= age;
            age = 0;
        }
        if (!linkedAt)
        {
            if (Since(t0, now) > (int32_t)wait)
            {
                printf("RESULT bad: no partner in %u s\n", wait / 1000);
                return 1;
            }
            continue;
        }
        if (Since(linkedAt, now) < (int32_t)span)
        {
            // The same traffic as the mod's: about 90 packets a second and a few reliable ones, sometimes a burst or a
            // long one.
            while (Due(nextU, now))
            {
                nextU += 11;
                const int n = Make(b, 'U', ++seqU, 20 + rand() % 1160);
                if (!Send(b, n)) refused++;
            }
            while (Due(nextR, now))
            {
                nextR += 100;
                const int burst = rand() % 40 == 0 ? 200 : 1;
                for (int k = 0; k < burst; k++)
                {
                    const int n = Make(b, 'R', ++seqR, rand() % 20 == 0 ? rand() % 30000 : 10 + rand() % 1300);
                    if (!SendReliable(b, n))
                    {
                        printf("queue full\n");
                        seqR--;
                    }
                }
            }
            if (now - said > 1000)
            {
                said = now;
                mine.n++;
                sprintf_s(mine.text, "%s %u", v.host ? "host" : "guest", mine.n);
                SetState(&mine, sizeof(mine));
            }
        }
        else if (!ended)
        {
            ended = true;
            const uint32_t c[2] = {seqR, seqU};
            Head h = {'E', g_who, 0, Crc((const uint8_t*)c, 8)};
            memcpy(b, &h, sizeof(h));
            memcpy(b + sizeof(h), c, 8);
            SendReliable(b, sizeof(h) + 8);
        }
        for (int n; (n = Recv(in, sizeof(in))) > 0;)
        {
            Head h;
            if (Since(lastIn, now) > (int32_t)silentMax) silentMax = now - lastIn;
            lastIn = now;
            if (n < (int)sizeof(h))
            {
                bad++;
                sprintf_s(why, "a short message");
                continue;
            }
            memcpy(&h, in, sizeof(h));
            if (Crc(in + sizeof(h), n - (int)sizeof(h)) != h.crc)
            {
                bad++;
                sprintf_s(why, "a damaged message");
                continue;
            }
            if (!theirs) theirs = h.who;
            if (h.who != theirs)
            {
                bad++;
                sprintf_s(why, "a message from an earlier player");
                continue;
            }
            if (h.kind == 'R')
            {
                if (h.seq != gotR + 1)
                {
                    bad++;
                    sprintf_s(why, "reliable %u after %u", h.seq, gotR);
                }
                gotR = h.seq;
            }
            else if (h.kind == 'U')
            {
                if (seenU.size() <= h.seq) seenU.resize(h.seq + 256);
                if (seenU[h.seq])
                {
                    bad++;
                    sprintf_s(why, "unreliable %u twice", h.seq);
                }
                seenU[h.seq] = true;
                gotU++;
            }
            else if (h.kind == 'E')
            {
                memcpy(&endR, in + sizeof(h), 4);
                memcpy(&endU, in + sizeof(h) + 4, 4);
                theirEnd = true;
                if (gotR != endR)
                {
                    bad++;
                    sprintf_s(why, "%u reliable of %u", gotR, endR);
                }
            }
        }
        if (PartnerState(&seen, sizeof(seen)) && seen.n && strncmp(seen.text, v.host ? "guest" : "host", 4))
        {
            bad++;
            sprintf_s(why, "a wrong state: %s", seen.text);
        }
        if (ended && theirEnd && !v.queued && !doneAt) doneAt = now;
        if (doneAt && Since(doneAt, now) > (loss > 0 ? 6000 : 1500))
        { // The partner may still wait to hear that its last message has arrived, and that answer can get lost, too
            if (!seen.n)
            {
                bad++;
                sprintf_s(why, "no state came");
            }
            printf(
                "STATS reliable %u in, unreliable %u of %u in (%.1f%%), state %u, ping %d ms, loss seen %.1f%%, resent %ld, twice %ld, refused %ld, longest gap %u ms, sent %.0f KB, sessions %ld\n",
                gotR, gotU, endU, endU ? 100.0 * gotU / endU : 0.0, seen.n, v.pingMs, v.lossPct, C.resent, C.twice,
                C.refused, silentMax, C.sentBytes / 1024.0, session);
            if (o.count("leave"))
            {
                Sleep((DWORD)(num("leave", 0) * 1000));
                LeaveRoom();
                Sleep(1500);
            }
            printf(bad ? "RESULT bad: %d wrong (%s)\n" : "RESULT ok\n", bad, why);
            return bad ? 1 : 0;
        }
        if (Since(linkedAt, now) > (int32_t)(span + 60000))
        {
            printf("RESULT bad: not finished (%u of their reliable in, ended %d, theirs %d, queued %ld)\n", gotR, ended,
                theirEnd, v.queued);
            return 1;
        }
    }
}
