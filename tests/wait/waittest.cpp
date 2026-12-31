// Runs the rule for what waits for both players (src/world/waitrule.h) on two simulated machines, which only know of
// each other what a message has told them, some time ago. First the cases a player meets, one by one, then a great many
// random rounds. Prints what went wrong; the exit code says whether anything did.
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <vector>
#include "world/waitrule.h"

static int g_bad = 0;
static const char* g_case = "";
static void Check(bool ok, const char* what)
{
    if (ok) return;
    g_bad++;
    if (g_bad <= 20) printf("  !! %s: %s\n", g_case, what);
}

struct Mail
{
    uint32_t at;
    bool event;
    WaitSide side;
    int world;
};
struct Machine
{
    WaitGate g{};
    float pos[3] = {100, 0, 100};
    bool busy = false, running = true, linked = true;
    bool playsAlong = true; // Whether it still counts the other player in (the game: linked, in this level)
    int world = 0, runs = 0; // runs: how often what waits has happened in this world
    uint32_t runMs = 1, both = 0;
    WaitSide theirs{};
    bool heard = false;
    bool savedAsked = false, savedOpen = false; // what the script has saved
    WaitGo last = WAIT_NO;
    std::deque<Mail> in; // on its way to this machine, in order
};
struct Pair
{
    Machine m[2]; // 0 the host
    WaitRow row{};
    uint32_t now = 1000, delay = 60;
    Pair(uint8_t how)
    {
        row = {1, 2, how, {0, 0, 0}, {4, 2, 4}, 1, 0, "", ""};
        m[0].runMs = m[1].runMs = now;
    }
    void Send(int from, bool event, WaitSide s)
    {
        if (!m[from].linked) return;
        uint32_t at = now + delay;
        auto& q = m[1 - from].in;
        if (!q.empty() && (int32_t)(q.back().at - at) > 0) at = q.back().at; // In order
        q.push_back({at, event, s, m[1 - from].world});
    }
    void Opens(int i, WaitGo by)
    {
        Machine& a = m[i];
        if (!a.g.Open(by, now)) return;
        a.runs++;
        a.last = by;
        a.savedOpen = true;
        a.savedAsked = false;
        if (by == WAIT_BOTH && i == 0) Send(0, true, {});
    }
    void Ask(int i) // Its player does their part. The script asks only while the gate is still to open
    {
        if (m[i].savedOpen || !m[i].running) return;
        m[i].savedAsked = true;
        m[i].g.Ask(row, m[i].pos, now);
    }
    void Load(int i, bool asked, bool open) // From a save with this in it
    {
        Machine& a = m[i];
        a.g.Reset();
        a.world++;
        a.runs = 0;
        a.running = false;
        a.savedAsked = asked;
        a.savedOpen = open;
        a.runMs = now;
        a.last = WAIT_NO;
        Send(i, false, {});
    }
    void Runs(int i) // Its level runs again
    {
        m[i].running = true;
        m[i].runMs = now;
    }
    void Step(uint32_t ms)
    {
        now += ms;
        for (int i = 0; i < 2; i++)
        {
            Machine &a = m[i], &b = m[1 - i];
            while (!a.in.empty() && (int32_t)(now - a.in.front().at) >= 0)
            {
                const Mail x = a.in.front();
                a.in.pop_front();
                if (!x.event)
                {
                    a.theirs = x.side;
                    a.heard = true;
                }
                else if (x.world == a.world && a.running)
                    Opens(i, WAIT_BOTH);
            }
            if (!a.running)
            {
                a.both = 0;
                continue;
            }
            if (now - a.runMs >= 2000 && now - a.runMs < 2000 + ms)
            { // Two seconds in, the script says what was so in the save
                if (a.savedAsked) a.g.Ask(row, a.pos, now);
                if (a.savedOpen && !a.g.opened) a.g.Open(WAIT_NO, now);
            }
            const bool both = a.running && b.running && a.linked && b.linked;
            if (!both)
                a.both = 0;
            else if (!a.both)
                a.both = now;
            const WaitNow n{i == 0, a.playsAlong, both && a.heard, both && now - a.both >= WAIT_SETTLE_MS};
            const bool here = a.g.Here(a.g.There(row, a.pos), a.busy, a.g.asked || a.theirs.asked, now);
            const WaitGo go = a.g.Step(row, here, a.theirs, n, now);
            Send(i, false, {a.g.asked, here, a.g.opened});
            if (go) Opens(i, go);
        }
    }
    void For(uint32_t ms)
    {
        for (uint32_t t = 0; t < ms; t += 16) Step(16);
    }
    void Go(int i, float x, float z = 0)
    {
        m[i].pos[0] = x;
        m[i].pos[1] = 0;
        m[i].pos[2] = z;
    }
    bool Opened(int i) const { return m[i].g.opened; }
};

static void Cases()
{
    {
        g_case = "near: one asks, the other comes a minute later";
        for (int first = 0; first < 2; first++)
        {
            Pair p(WAIT_NEAR | WAIT_SPOT);
            p.For(6000);
            p.Go(first, 1);
            p.Ask(first);
            p.For(60000);
            Check(!p.Opened(0) && !p.Opened(1), "it opened before both were there");
            p.Go(1 - first, 3, 3);
            p.For(500);
            Check(p.m[0].runs == 1 && p.m[1].runs == 1, "it didn't open once in each game");
            Check(p.m[0].last == WAIT_BOTH && p.m[1].last == WAIT_BOTH, "it didn't open for both");
        }
    }
    {
        g_case = "near: who asked has gone away again";
        Pair p(WAIT_NEAR | WAIT_SPOT);
        p.For(6000);
        p.Go(0, 0);
        p.Ask(0);
        p.For(2000);
        p.Go(0, 30);
        p.Go(1, 0);
        p.For(5000);
        Check(!p.Opened(0) && !p.Opened(1), "it opened with one of them far away");
        p.Go(0, 2);
        p.For(300);
        Check(p.Opened(0) && p.Opened(1), "it didn't open once both were there");
    }
    {
        g_case = "near: asked from a little outside the zone";
        Pair p(WAIT_NEAR | WAIT_SPOT);
        p.For(6000);
        p.Go(1, 9);
        p.Ask(1);
        p.Go(0, 0);
        p.For(300);
        Check(p.Opened(0) && p.Opened(1), "where they asked didn't count");
    }
    {
        g_case = "near, by a rule: asked from outside the zone";
        Pair p(WAIT_NEAR);
        p.For(6000);
        p.Go(1, 9);
        p.Ask(1);
        p.Ask(0);
        p.Go(0, 0);
        p.For(3000);
        Check(!p.Opened(0) && !p.Opened(1), "it opened without the second one in the zone");
        p.Go(1, 3);
        p.For(300);
        Check(p.Opened(0) && p.Opened(1), "it didn't open");
    }
    {
        g_case = "each: both have to do it, wherever they are";
        Pair p(WAIT_EACH);
        p.For(6000);
        p.Ask(1);
        p.For(20000);
        Check(!p.Opened(0) && !p.Opened(1), "it opened with one of them");
        p.Ask(0);
        p.For(300);
        Check(p.m[0].runs == 1 && p.m[1].runs == 1, "it didn't open once in each game");
    }
    {
        g_case = "each, in a place";
        Pair p(WAIT_EACH | WAIT_ZONE);
        p.For(6000);
        p.Ask(0);
        p.Ask(1);
        p.Go(0, 1);
        p.For(3000);
        Check(!p.Opened(0) && !p.Opened(1), "it opened with one of them outside");
        p.Go(1, -1);
        p.For(300);
        Check(p.Opened(0) && p.Opened(1), "it didn't open");
    }
    {
        g_case = "alone";
        for (int i = 0; i < 2; i++)
        {
            Pair p(WAIT_EACH | WAIT_ZONE);
            p.m[i].playsAlong = false;
            p.m[i].linked = p.m[1 - i].linked = false;
            p.Go(i, 0);
            p.For(100);
            Check(!p.Opened(i), "it opened before anybody asked");
            p.Ask(i);
            p.For(50);
            Check(p.m[i].runs == 1 && p.m[i].last == WAIT_ALONE, "it didn't open at once for a player who is alone");
        }
    }
    {
        g_case = "each, in a place: alone, or behind the partner, it waits for them to be there";
        for (int i = 0; i < 2; i++)
        {
            Pair p(WAIT_EACH | WAIT_ZONE);
            p.For(6000);
            p.Go(i, 12);
            p.Ask(i);
            p.For(1000);
            p.m[i].playsAlong = p.m[i].linked = p.m[1 - i].linked = false;
            p.For(30000);
            Check(!p.Opened(i), "it opened with its player outside");
            p.Go(i, 1);
            p.For(50);
            Check(p.m[i].runs == 1 && p.m[i].last == WAIT_ALONE, "it didn't open once they were in");
            Pair q(WAIT_EACH | WAIT_ZONE);
            q.For(6000);
            q.Load(i, false, true);
            q.Load(1 - i, true, false);
            q.Go(1 - i, 12);
            q.Runs(0);
            q.Runs(1);
            q.For(20000);
            Check(!q.Opened(1 - i), "it opened behind the partner with its player outside");
            q.Go(1 - i, 0);
            q.For(2500);
            Check(q.m[1 - i].runs == 1 && q.m[1 - i].last == WAIT_BEHIND, "it didn't open behind the partner");
        }
    }
    {
        g_case = "the partner leaves while the other waits, and comes back";
        Pair p(WAIT_NEAR);
        p.For(6000);
        p.Go(0, 0);
        p.Ask(0);
        p.For(5000);
        p.m[0].linked = p.m[1].linked = false;
        p.For(5000);
        Check(!p.Opened(0), "it opened while the partner was only silent");
        p.m[0].playsAlong = false;
        p.For(50);
        Check(p.Opened(0) && !p.Opened(1), "it didn't open for the one who is left");
        p.m[0].linked = p.m[1].linked = p.m[0].playsAlong = true;
        p.For(8000);
        Check(!p.Opened(1), "it opened for a player who has not been there");
        p.Go(1, 0);
        p.Ask(1);
        p.For(1000);
        Check(!p.Opened(1), "it didn't give the partner's event its time");
        p.For(1500);
        Check(p.m[1].runs == 1 && p.m[1].last == WAIT_BEHIND, "who came later is held up");
        Check(p.m[0].runs == 1, "it opened a second time");
    }
    {
        g_case = "a load while one waits: both saves have the ask";
        Pair p(WAIT_NEAR);
        p.For(6000);
        p.Go(1, 0);
        p.Ask(1);
        p.For(3000);
        p.Load(0, false, false);
        p.Load(1, true, false);
        p.Go(0, 1);
        p.For(20000);
        p.Runs(1);
        p.For(3000);
        p.Runs(0);
        p.For(WAIT_SETTLE_MS - 200);
        Check(!p.Opened(0) && !p.Opened(1), "it opened before the loads had settled");
        p.For(1000);
        Check(p.m[0].runs == 1 && p.m[1].runs == 1, "the ask of the save was lost");
    }
    {
        g_case = "a load: one save is behind the gate, the other before it";
        for (int i = 0; i < 2; i++)
        {
            Pair p(WAIT_NEAR);
            p.For(6000);
            p.Load(i, false, true);
            p.Load(1 - i, true, false);
            p.Go(0, 0);
            p.Go(1, 0);
            p.For(10000);
            p.Runs(0);
            p.Runs(1);
            p.For(8000);
            Check(p.m[i].runs == 0, "it opened again in the game whose save was behind it");
            Check(p.m[1 - i].runs == 1 && p.m[1 - i].last == WAIT_BEHIND, "the other game is stuck in front of it");
        }
    }
    {
        g_case = "a partner who is busy there";
        Pair p(WAIT_NEAR | WAIT_SPOT);
        p.For(6000);
        p.Go(1, 1);
        p.m[1].busy = true;
        p.For(40000);
        p.Go(0, 0);
        p.Ask(0);
        p.For(10000);
        Check(!p.Opened(0), "it tore them out of it at once");
        p.m[1].busy = false;
        p.For(300);
        Check(p.Opened(0) && p.Opened(1), "it didn't open once they were free");
        Pair q(WAIT_NEAR | WAIT_SPOT);
        q.For(6000);
        q.Go(1, 1);
        q.m[1].busy = true;
        q.Go(0, 0);
        q.Ask(0);
        q.For(WAIT_BUSY_MS + 500);
        Check(q.Opened(0) && q.Opened(1), "somebody busy can hold it up for ever");
    }
    {
        g_case = "the one who asks is still in the middle of it";
        Pair p(WAIT_NEAR | WAIT_SPOT);
        p.For(6000);
        p.Go(0, 0);
        p.Go(1, 1);
        p.m[0].busy = true;
        p.Ask(0);
        p.For(200);
        Check(p.Opened(0) && p.Opened(1), "their own action held it up");
    }
    {
        g_case = "a link that is slow for a second";
        Pair p(WAIT_EACH);
        p.For(6000);
        p.delay = 1200;
        p.Ask(0);
        p.Ask(1);
        p.For(4000);
        Check(p.m[0].runs == 1 && p.m[1].runs == 1, "it didn't open exactly once in each game");
    }
}

static float Rnd(float a, float b)
{
    return a + (b - a) * rand() / (float)RAND_MAX;
}
// Both do whatever they like for a while: walk in and out, ask, reload, lose the link. Then both stand there and have
// asked, with the link up: the gate has to be open in both games soon, and never twice in one world.
static void Rounds(int count)
{
    g_case = "random rounds";
    for (int r = 0; r < count; r++)
    {
        srand(r);
        static const uint8_t kHow[] = {WAIT_NEAR, WAIT_NEAR | WAIT_SPOT, WAIT_EACH, WAIT_EACH | WAIT_ZONE};
        const uint8_t how = kHow[rand() % 4];
        Pair p(how);
        const int steps = 20 + rand() % 60;
        for (int s = 0; s < steps; s++)
        {
            const int i = rand() & 1;
            p.delay = (uint32_t)Rnd(5, 400);
            switch (rand() % 12)
            {
            case 0:
            case 1:
            case 2: p.Go(i, Rnd(-3, 3), Rnd(-3, 3)); break;
            case 3:
            case 4: p.Go(i, Rnd(10, 60)); break;
            case 5:
            case 6: p.Ask(i); break;
            case 7: p.m[i].busy = !p.m[i].busy; break;
            case 8:
                p.Load(i, p.m[i].savedAsked && rand() % 2, p.m[i].savedOpen && rand() % 2);
                p.For((uint32_t)Rnd(100, 9000));
                p.Runs(i);
                break;
            case 9:
                p.m[0].linked = p.m[1].linked = false;
                p.For((uint32_t)Rnd(100, 14000));
                if (rand() % 2)
                {
                    p.m[0].playsAlong = p.m[1].playsAlong = false;
                    p.For((uint32_t)Rnd(100, 5000));
                }
                p.m[0].linked = p.m[1].linked = p.m[0].playsAlong = p.m[1].playsAlong = true;
                break;
            default: break;
            }
            const bool before[2] = {p.Opened(0), p.Opened(1)};
            p.For((uint32_t)Rnd(16, 4000));
            for (int k = 0; k < 2; k++)
            {
                Check(p.m[k].runs <= 1, "it opened twice in one world");
                if (!before[k] && p.Opened(k) && p.m[k].last == WAIT_BOTH && (how & WAIT_EACH) && !(how & WAIT_ZONE))
                    Check(p.m[k].savedOpen, "open, but not saved so");
            }
        }
        p.delay = 80;
        for (int i = 0; i < 2; i++)
        {
            p.m[i].busy = false;
            p.Go(i, (float)i);
            p.Ask(i);
        }
        p.For(WAIT_SETTLE_MS + 5000);
        if (!p.Opened(0) || !p.Opened(1))
        {
            Check(false, "both are there and have asked, and it stays shut");
            if (g_bad <= 20) printf("     round %d, how %u: open %d %d\n", r, how, p.Opened(0), p.Opened(1));
        }
    }
}

int main(int argc, char** argv)
{
    const int rounds = argc > 1 ? atoi(argv[1]) : 20000;
    Cases();
    Rounds(rounds);
    if (g_bad)
        printf("waittest: %d thing(s) wrong\n", g_bad);
    else
        printf("waittest: all right (14 cases, %d random rounds)\n", rounds);
    return g_bad ? 1 : 0;
}
