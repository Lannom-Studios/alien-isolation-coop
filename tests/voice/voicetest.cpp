// Tests the voice chat (audio/mic.h) without the game and without anybody's microphone. voicetest.py runs it.
//
//  voicetest chain <folder> [out]
//      takes the speech files there (<name>_<rate>.wav, made by voicetest.py) all the way: a microphone's format and
//      rate, noise, the gate, the gain, Opus, a link that loses packets, and the decoder. chain1 to chain5 are a part
//      of it each, and voicetest.py runs them side by side
//  voicetest device
//      the code for the device, on what this PC plays (loopback) with a silent sound: nothing is recorded
//  voicetest list
//      the microphones that Windows has, and which one the mod would take. None is opened for recording
//  voicetest duck
//      what makes Windows turn other sounds down, with silent sounds only
//
// It prints "ok" and "BAD" lines, and the last line says how it went.
#ifndef COOP_BUILD
#define COOP_BUILD 42
#endif
#include "core/base.h"
#include <audiopolicy.h>
#include <algorithm>
#include <io.h>
#include "audio/mic.h"
#undef printf
using namespace coopmic;
static int g_bad = 0;
#define CHECK(ok, ...)                                                                                                 \
    do                                                                                                                 \
    {                                                                                                                  \
        const bool k_ = (ok);                                                                                          \
        if (!k_) g_bad++;                                                                                              \
        printf(k_ ? "  ok   " : "  BAD  ");                                                                            \
        printf(__VA_ARGS__);                                                                                           \
        printf("\n");                                                                                                  \
    } while (0)

// ---- wav files: 16 bit, one channel ----
static std::vector<float> Wav(const std::string& p, int* rate)
{
    FILE* f = nullptr;
    std::vector<float> v;
    if (fopen_s(&f, p.c_str(), "rb") || !f) return v;
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    std::vector<unsigned char> b((size_t)n);
    fseek(f, 0, SEEK_SET);
    fread(b.data(), 1, (size_t)n, f);
    fclose(f);
    int ch = 1;
    for (long i = 12; i + 8 < n;)
    {
        uint32_t len;
        memcpy(&len, &b[i + 4], 4);
        if (!memcmp(&b[i], "fmt ", 4))
        {
            memcpy(rate, &b[i + 12], 4);
            ch = b[i + 10];
        }
        if (!memcmp(&b[i], "data", 4))
        {
            for (uint32_t k = 0; k + 1 < len && i + 8 + k + 1 < (uint32_t)n; k += 2 * ch)
                v.push_back(*(short*)&b[i + 8 + k] / 32768.0f);
            break;
        }
        i += 8 + (long)len + (len & 1);
    }
    return v;
}
static void WavOut(const std::string& p, const std::vector<short>& v, int rate)
{
    FILE* f = nullptr;
    if (fopen_s(&f, p.c_str(), "wb") || !f) return;
    const uint32_t bytes = (uint32_t)v.size() * 2,
                   h[11] = {0x46464952, 36 + bytes, 0x45564157, 0x20746D66, 16, 0x00010001, (uint32_t)rate,
                       (uint32_t)rate * 2, 0x00100002, 0x61746164, bytes};
    fwrite(h, 1, 44, f);
    fwrite(v.data(), 1, bytes, f);
    fclose(f);
}
static unsigned g_seed = 1;
static float Rnd()
{
    g_seed = g_seed * 1664525u + 1013904223u;
    return (int)g_seed / 2147483648.0f;
} // From -1 to 1
static double Db(double rms)
{
    return 20.0 * log10(rms + 1e-9);
}

// ---- noise at a level (dBFS RMS): what a microphone hears besides its player ----
struct Noise
{
    enum Kind
    {
        NONE,
        WHITE,
        PINK,
        HUM,
        FAN,
        KEYS,
        BREATH
    };
    Kind kind;
    float g;
    double t = 0;
    float a = 0, b = 0, c = 0, click = 0, y1 = 0, y2 = 0;
    int next = 4000;
    Noise(Kind k, double db) : kind(k), g(k == NONE ? 0.0f : (float)pow(10, db / 20)) {}
    float Next(int rate)
    {
        if (kind == NONE) return 0.0f;
        const float w = Rnd() * 1.732f;
        t += 1.0 / rate;
        const auto pink = [&] {
            a = 0.99765f * a + w * 0.0990460f;
            b = 0.96300f * b + w * 0.2965164f;
            c = 0.57000f * c + w * 1.0526913f;
            return (a + b + c + w * 0.1848f) * 0.35f;
        };
        if (kind == WHITE) return w * g;
        if (kind == PINK) return pink() * g;
        if (kind == HUM)
            return (float)(sin(6.28318 * 120 * t) + 0.6 * sin(6.28318 * 240 * t) + 0.4 * sin(6.28318 * 360 * t) +
                           0.25 * sin(6.28318 * 1200 * t)) *
                       0.78f * g +
                   w * 0.05f * g;
        if (kind == FAN)
            return pink() * g * (float)(1.0 + 0.25 * sin(6.28318 * 11 * t)) + (float)sin(6.28318 * 190 * t) * 0.5f * g;
        if (kind == BREATH)
        {
            const double u = fmod(t, 3.6);
            const float s = (float)(u < 1.3              ? sin(3.14159 * u / 1.3)
                                    : u > 1.6 && u < 3.2 ? 0.7 * sin(3.14159 * (u - 1.6) / 1.6)
                                                         : 0.0);
            y1 += (w - y1) * 0.35f;
            y2 += (y1 - y2) * 0.05f;
            return (y1 - y2) * 4.0f * s * g + w * 0.002f;
        } // Breathing in, and out
        if (--next <= 0)
        {
            next = (int)(rate * (0.09 + 0.12 * fabs(Rnd())));
            click = 1.0f;
        } // Keys: short knocks that ring at 2 to 3 kHz, five to ten a second
        const float x = click * Rnd() * 12.0f, y = x + 1.55f * y1 - 0.86f * y2;
        click *= 0.990f;
        y2 = y1;
        y1 = y;
        return y * 0.25f * g;
    }
};

// ---- one run: speech and noise in, sound out ----
struct Result
{
    std::vector<short> out;
    std::vector<bool> sent;
    int packets = 0, talks = 0, burst = 0;
    size_t bytes = 0;
    long lost = 0, rebuilt = 0;
    double cpu = 0, gain = 0, level = 0, loud = 0; // loud: how loud the talk is to the game's enemies, on average
    bool order = true;
};
// The work of this thread alone, in processor cycles, and how many cycles make a second. Other programs that run beside
// the test don't count this way.
static double Cycles()
{
    ULONG64 c = 0;
    QueryThreadCycleTime(GetCurrentThread(), &c);
    return (double)c;
}
static double CyclesPerSecond()
{
    static const long long t0 = (long long)__rdtsc();
    static LARGE_INTEGER q0 = {};
    LARGE_INTEGER q, f;
    if (!q0.QuadPart) QueryPerformanceCounter(&q0);
    QueryPerformanceFrequency(&f);
    do QueryPerformanceCounter(&q);
    while (q.QuadPart - q0.QuadPart < f.QuadPart / 5); // Over 0.2 s at least
    return (double)((long long)__rdtsc() - t0) / ((double)(q.QuadPart - q0.QuadPart) / f.QuadPart);
}
static Result Go(const std::vector<float>& sp, int rate, double gainDb, Noise noise, double loss, bool full = true,
    Chain* use = nullptr)
{
    Result r;
    static Chain* own = nullptr;
    if (!own)
    {
        own = new Chain;
        own->Begin();
    }
    Chain& c = use ? *use : *own;
    if (!use)
    {
        c.gainDb = 0;
        c.gain = 1;
        c.talk = 0;
        c.talks = c.voiced = c.packets = 0;
        c.Device(rate, false);
        opus_encoder_ctl(c.enc, OPUS_RESET_STATE);
    }
    VoiceIn in;
    const float g = (float)pow(10, gainDb / 20);
    const int fr = full ? FRAME : FRAME / 2;
    const size_t frames = (size_t)(sp.size() * 50.0 / rate) + 2;
    r.out.assign(frames * fr, 0);
    r.sent.assign(frames, false);
    g_r = g_w;
    uint16_t seq = 65500; // It wraps around on the way
    std::vector<float> block;
    size_t at = 0;
    double ticks = 0;
    int louds = 0;
    static short pcm[VoiceIn::MOST];
    int dropRun = 0;
    while (at < sp.size())
    {
        const size_t n = (std::min)(sp.size() - at, (size_t)(rate / 100 + (g_seed % 7)));
        block.resize(n);
        for (size_t i = 0; i < n; i++) block[i] = sp[at + i] * g + noise.Next(rate);
        at += n;
        const double f0 = Cycles();
        c.Push(block.data(), (int)n);
        ticks += Cycles() - f0;
        Packet p[RING];
        int k = 0;
        while (k < RING && Take(&p[k])) k++;
        if (k > r.burst) r.burst = k;
        const long done = (long)(at * 50.0 / rate) - 1; // The last 20 ms that are complete
        for (int i = 0; i < k; i++)
        {
            const long where = done - (k - 1 - i);
            r.packets++;
            r.bytes += p[i].bytes;
            r.loud += p[i].loud;
            louds += p[i].loud > 0;
            seq++;
            const auto came = [&](long w) {
                if (w >= 0 && w < (long)frames) r.sent[w] = true;
            };
            if (p[i].first) r.talks++;
            if (loss > 0 && (dropRun > 0 || (Rnd() + 1) * 0.5 < loss))
            {
                dropRun = dropRun > 0 ? dropRun - 1 : (g_seed >> 8) % 3 == 0 ? 1 : 0;
                continue;
            } // A third of the holes are two packets long
            const long copies = in.rebuilt;
            const int m = in.Packet(full, seq, p[i].first, p[i].data, p[i].bytes, pcm);
            if (m % fr || !m) r.order = false;
            came(where);
            if (in.rebuilt != copies) came(where - 1);
            const long from = where - (m / fr - 1);
            for (int s = 0; s < m; s++)
            {
                const long long o = (long long)from * fr + s;
                if (o >= 0 && o < (long long)r.out.size()) r.out[(size_t)o] = pcm[s];
            }
        }
    }
    r.cpu = ticks / CyclesPerSecond() / (sp.size() / (double)rate);
    r.lost = in.lost;
    r.rebuilt = in.rebuilt;
    r.gain = c.gainDb;
    r.level = c.levelDb;
    if (louds) r.loud /= louds;
    for (auto* d : in.dec)
        if (d) opus_decoder_destroy(d);
    return r;
}
struct Said
{
    std::vector<bool> loud, near_;
    double rms = 0;
    int n = 0;
};
// Finds which 20 ms of the clean speech are talk, and which are near some. under: how many dB the noise is under the
// talk. What lies below the noise can't be heard, so it doesn't count as talk.
static Said Look(const std::vector<float>& sp, int rate, double under = 99)
{
    Said s;
    const size_t fr = rate / 50, n = sp.size() / fr;
    std::vector<double> e(n);
    double top = 0;
    for (size_t i = 0; i < n; i++)
    {
        for (size_t k = 0; k < fr; k++) e[i] += sp[i * fr + k] * sp[i * fr + k];
        e[i] = sqrt(e[i] / fr);
        top = (std::max)(top, e[i]);
    }
    s.loud.assign(n, false);
    s.near_.assign(n, false);
    double q = 0, a = 0;
    int k0 = 0;
    for (double x : e)
        if (x > top * 0.03)
        {
            a += x * x;
            k0++;
        }
    const double floor_ = (std::max)(top * 0.03, sqrt(a / (k0 ? k0 : 1)) * pow(10, (3 - under) / 20));
    for (size_t i = 0; i < n; i++)
        if (e[i] > floor_)
        {
            s.loud[i] = true;
            s.n++;
            q += e[i] * e[i];
            for (long k = -6; k <= 24; k++)
                if ((long)i + k >= 0 && i + k < n) s.near_[i + k] = true;
        }
    s.rms = Db(sqrt(q / (s.n ? s.n : 1)));
    return s;
}
struct Score
{
    double heard, first, extra, level, peak;
};
// heard: how much of the talk got through, in %. first: the most that was lost at the start of a talk, in ms. extra:
// what was sent without talk, in s. level: the talk's level after the first 3 s, in dBFS. peak: the highest sample.
static Score Mark(const Result& r, const Said& s, int fr)
{
    Score m = {};
    int got = 0, extra = 0, ln = 0;
    double q = 0;
    const size_t n = (std::min)(s.loud.size(), r.sent.size());
    int miss = 0;
    bool in = false;
    int worst = 0, quiet = 100;
    for (size_t i = 0; i < n; i++)
    {
        if (s.loud[i])
        {
            if (r.sent[i]) got++;
            if (quiet >= 25)
            {
                in = true;
                miss = 0;
            }
            if (in)
            {
                if (r.sent[i])
                {
                    in = false;
                    worst = (std::max)(worst, miss);
                }
                else
                    miss++;
            }
            quiet = 0;
        }
        else
            quiet++;
        if (r.sent[i] && !s.near_[i]) extra++;
        if (s.loud[i] && i > 150)
        {
            double e = 0;
            for (int k = 0; k < fr; k++)
            {
                const double v = r.out[i * fr + k] / 32768.0;
                e += v * v;
            }
            q += e / fr;
            ln++;
        }
    }
    for (short v : r.out) m.peak = (std::max)(m.peak, fabs(v / 32768.0));
    m.heard = s.n ? 100.0 * got / s.n : 100.0;
    m.first = worst * 20.0;
    m.extra = extra * 0.02;
    m.level = Db(sqrt(q / (ln ? ln : 1)));
    return m;
}

// ---- the player, and other voices in the room ----
struct Person
{
    std::vector<float> x;
    std::vector<bool> loud;
    double rms = 0;
    size_t pos = 0;
    const char* name = "";
}; // 48 kHz. loud: which 10 ms are talk
static void Measure(Person& w)
{
    std::vector<double> e(w.x.size() / 480, 0.0);
    double top = 0, q = 0;
    int n = 0;
    for (size_t i = 0; i < e.size(); i++)
    {
        for (int k = 0; k < 480; k++) e[i] += w.x[i * 480 + k] * w.x[i * 480 + k];
        e[i] = sqrt(e[i] / 480);
        top = (std::max)(top, e[i]);
    }
    for (double x : e)
        if (x > top * 0.03)
        {
            q += x * x;
            n++;
        }
    w.rms = Db(sqrt(q / (n ? n : 1)));
    w.loud.clear();
    for (double x : e) w.loud.push_back(Db(x) > w.rms - 20);
}
static Person Load(const std::string& dir, const char* files, const char* name)
{
    Person w;
    w.name = name;
    std::vector<std::string> names;
    _finddata_t fd;
    const intptr_t h = _findfirst((dir + "\\" + files).c_str(), &fd);
    if (h == -1) return w;
    do names.push_back(fd.name);
    while (!_findnext(h, &fd));
    _findclose(h);
    std::sort(names.begin(), names.end());
    int k = 0;
    for (auto& f : names)
    {
        int r = 0;
        auto v = Wav(dir + "\\" + f, &r);
        v.resize(v.size() / 480 * 480);
        w.x.insert(w.x.end(), v.begin(), v.end());
        w.x.insert(w.x.end(), (size_t)(480 * (k++ % 2 ? 100 : 50)), 0.0f);
    }
    Measure(w);
    return w;
}
// The same, with a deep voice close to the microphone: 9 dB louder under 250 Hz, 4 dB softer above.
static Person Deep(const Person& v)
{
    Person w;
    w.name = "a deep voice";
    w.x.resize(v.x.size());
    float l = 0;
    for (size_t i = 0; i < v.x.size(); i++)
    {
        l += (v.x[i] - l) * 0.0322f;
        w.x[i] = l * 2.8f + (v.x[i] - l) * 0.63f;
    }
    Measure(w);
    return w;
}
// Screams of 1.5 s: high, rough and without words, so that RNNoise isn't sure of a voice in all of them. rough: how much
// of it is noise.
static Person Scream(float rough)
{
    Person w;
    w.name = "a scream";
    double turn[10] = {};
    for (int i = 0; i < 48000 * 2; i++)
    {
        const double t = i / 48000.0, f = 700 + 500 * (std::min)(t / 0.3, 1.0) + 60 * sin(44 * t);
        double v = 0;
        for (int h = 1; h <= 10; h++) v += sin(turn[h - 1] += 6.2832 * f * h / 48000) / h;
        w.x.push_back(t < 1.5 ? (float)(v * (1 - rough)) + Rnd() * 1.7f * rough : 0.0f);
    }
    Measure(w);
    return w;
}
struct Room
{
    Chain c;
    Room()
    {
        c.Begin();
        Fresh();
    }
    ~Room() { c.End(); }
    void Fresh()
    {
        c.Device(48000, false);
        c.gainDb = 0;
        c.gain = 1;
        c.high = 0;
        g_seed = 1;
        g_r = g_w;
    }
    void Nothing(double secs)
    {
        const float z[480] = {};
        for (int k = 0; k < (int)(secs * 100); k++) c.Push(z, 480);
        g_r = g_w;
    }
    struct Out
    {
        double part = 100, gap = 0, first = -99, last = -99, loud = 0;
    };
    // The person talks for secs seconds at db dBFS. part: how much of the talk goes out, in %. gap: the longest piece
    // of it that doesn't, in s. first, last: how loud it goes out in the first and in the last 5 s, in dBFS.
    // loud: how loud it is to the game's enemies, on average (Chain::Loud).
    // cut: a microphone with a gate of its own, which leaves zeros between the words. It says how slowly that gate
    // shuts.
    Out Talk(Person& w, double db, double secs, double noise = -87, float cut = 0)
    {
        const float g = (float)pow(10, (db - w.rms) / 20), room = (float)pow(10, noise / 20) * 1.732f;
        const int n = (int)(secs * 100);
        std::vector<bool> loud(n), sent(n, false);
        double lev[2] = {}, said = 0;
        int ln[2] = {}, louds = 0;
        float x[480], env = 0;
        Packet p;
        for (int k = 0; k < n; k++)
        {
            if (w.pos + 480 > w.x.size()) w.pos = 0;
            loud[k] = w.loud[w.pos / 480];
            for (float& v : x)
            {
                const float u = w.x[w.pos++] * g;
                env = (std::max)(fabsf(u), env * cut);
                v = cut == 0 || env > 0.006f ? u + Rnd() * room : 0.0f;
            }
            c.Push(x, 480);
            int m = 0;
            while (Take(&p))
            {
                m++;
                said += p.loud;
                louds += p.loud > 0;
                const int f = k < 500 ? 0 : k >= n - 500 ? 1 : -1;
                if (loud[k] && f >= 0)
                {
                    lev[f] += p.level * p.level;
                    ln[f]++;
                }
            }
            for (int i = 0; i < m * 2; i++)
                if (k - i >= 0) sent[k - i] = true;
        }
        Out o;
        int all = 0, got = 0, run = 0;
        for (int k = 0; k < n; k++)
            if (loud[k])
            {
                all++;
                if (sent[k])
                {
                    got++;
                    run = 0;
                }
                else
                    o.gap = (std::max)(o.gap, ++run * 0.01);
            }
        o.part = all ? 100.0 * got / all : 100.0;
        o.loud = louds ? said / louds : 0;
        if (ln[0]) o.first = Db(sqrt(lev[0] / ln[0]));
        if (ln[1]) o.last = Db(sqrt(lev[1] / ln[1]));
        return o;
    }
};
static size_t Place(const Person& w, int i)
{
    return (size_t)(i * 410) * 480 % (w.x.size() / 480 * 480);
} // The i-th place in what they say, 4.1 s apart

// part: 1 microphones, levels and noise; 2 nobody talks, and whispering; 3 the link and the rest; 4 other voices in the
// room; 5 the player at other levels; 0 all of them.
static int ChainTest(const std::string& dir, const std::string& outDir, int part)
{
    std::vector<std::pair<int, std::vector<float>>> sp;
    for (int rate : {8000, 16000, 44100, 48000, 96000})
    { // All files with this rate, one after another, with pauses
        std::vector<float> all((size_t)rate, 0.0f);
        _finddata_t fd;
        const intptr_t h = _findfirst((dir + "\\*_" + std::to_string(rate) + ".wav").c_str(), &fd);
        if (h == -1) continue;
        std::vector<std::string> names;
        do names.push_back(fd.name);
        while (!_findnext(h, &fd));
        _findclose(h);
        std::sort(names.begin(), names.end());
        int k = 0;
        for (auto& f : names)
        {
            int rr = 0;
            auto v = Wav(dir + "\\" + f, &rr);
            if (rr != rate)
            {
                CHECK(false, "%s is at %d Hz", f.c_str(), rr);
                continue;
            }
            all.insert(all.end(), v.begin(), v.end());
            all.insert(all.end(), (size_t)(rate * (k++ % 2 ? 1.5 : 0.7)), 0.0f);
        }
        sp.push_back({rate, all});
    }
    CHECK(sp.size() == 5, "speech at %d rates", (int)sp.size());
    const std::vector<float>* at48 = nullptr;
    for (auto& x : sp)
        if (x.first == 48000) at48 = &x.second;
    if (!at48) return 1;
    const Said s48 = Look(*at48, 48000);
    printf("       %.0f s of it, %.0f s talk, %.1f dBFS\n", at48->size() / 48000.0, s48.n * 0.02, s48.rms);
    double cpu = 0;
    const auto say = [&](const char* what, const Result& r, const Score& m, bool ok, const char* save = nullptr,
                         int rate = 48000) {
        cpu = (std::max)(cpu, r.cpu);
        CHECK(ok && r.order,
            "%-46s heard %5.1f%%, a start late %3.0f ms, without talk %4.1f s, %5.1f dBFS (gain %+5.1f), peak %.2f, %d talks, %.0f bytes each",
            what, m.heard, m.first, m.extra, m.level, r.gain, m.peak, r.talks,
            r.packets ? (double)r.bytes / r.packets : 0.0);
        if (save) WavOut(outDir + "\\" + save + ".wav", r.out, rate);
    };
    const auto good = [](const Score& m, double heard = 97.0, double extra = 1.0) {
        return m.heard >= heard && m.first <= 40.0 && m.extra <= extra && m.level > -25.0 && m.level < -17.0 &&
               m.peak < 0.99;
    };
    char t[100];
    struct
    {
        Noise::Kind k;
        const char* n;
    } kinds[] = {{Noise::WHITE, "hiss"}, {Noise::PINK, "a rush"}, {Noise::HUM, "a hum"}, {Noise::FAN, "a fan"},
        {Noise::KEYS, "keys"}, {Noise::BREATH, "breathing"}};
    if (part == 0 || part == 1)
    {
        {
            std::vector<short> v;
            for (float x : *at48) v.push_back((short)(x * 32000.0f + Rnd() * 8.0f));
            WavOut(outDir + "\\speech48.wav", v, 48000);
        } // The `words` part of voicetest.py compares with this
        for (auto& x : sp)
        {
            const Said s = Look(x.second, x.first);
            const Result r = Go(x.second, x.first, 0, Noise(Noise::WHITE, -70), 0);
            const Score m = Mark(r, s, FRAME);
            sprintf_s(t, "a microphone at %d Hz", x.first);
            say(t, r, m, good(m), ("rate" + std::to_string(x.first)).c_str());
        }
        for (double lv : {6.0, -10.0, -20.0, -30.0, -40.0})
        {
            const Result r = Go(*at48, 48000, lv, Noise(Noise::PINK, lv + s48.rms - 30), 0);
            const Score m = Mark(r, Look(*at48, 48000, 30), FRAME);
            sprintf_s(t, "talk at %.0f dBFS, noise 30 dB under it", lv + s48.rms);
            const bool low = lv + s48.rms < -52;
            say(t, r, m, low ? m.heard >= 96 : good(m, 96), lv == -30.0 ? "quiet" : nullptr);
        }
        for (auto& k : kinds)
            for (double under : {25.0, 12.0})
            {
                const Result r = Go(*at48, 48000, 0, Noise(k.k, s48.rms - under), 0);
                const Score m = Mark(r, Look(*at48, 48000, under), FRAME);
                sprintf_s(t, "%s %.0f dB under the talk", k.n, under);
                say(t, r, m, good(m, under > 20 ? 95 : 88, k.k == Noise::BREATH ? 7.0 : 2.5),
                    under < 20 ? (std::string("with_") + (strchr(k.n, ' ') ? strrchr(k.n, ' ') + 1 : k.n)).c_str()
                               : nullptr);
            }
    }
    if (part == 0 || part == 2)
    {
        {
            const std::vector<float> none(48000 * 30, 0.0f);
            const Said s0 = Look(none, 48000);
            for (auto& k : kinds)
                for (double lv : {k.k >= Noise::KEYS ? -30.0 : -20.0, -40.0, -60.0})
                {
                    const Result r = Go(none, 48000, 0, Noise(k.k, lv), 0);
                    const Score m = Mark(r, s0, FRAME);
                    CHECK(m.extra <= (k.k == Noise::BREATH ? 3.0 : 0.6),
                        "nobody talks: %s at %.0f dBFS for 30 s: %.1f s sent", k.n, lv, m.extra);
                }
        }
        { // Whispering, which voicetest.py makes from the speech: in a quiet room, and with a computer's fan
            int rate = 0;
            const std::vector<float> w = Wav(dir + "\\whisper.wav", &rate);
            CHECK(rate == 16000, "whispered speech");
            if (rate == 16000)
            {
                for (double under : {40.0, 25.0, 15.0})
                {
                    const Said s = Look(w, rate, under);
                    const Result r = Go(w, rate, 0, Noise(Noise::FAN, s.rms - under), 0);
                    const Score m = Mark(r, s, FRAME);
                    sprintf_s(t, "a whisper at %.0f dBFS, a fan %.0f dB under it", s.rms, under);
                    say(t, r, m, m.heard > 90 && m.level > -30, under == 40.0 ? "whisper" : nullptr);
                    CHECK(r.loud >= Chain::WHISPER && r.loud < 35, "%-46s the enemies hear it at %.0f%%", "", r.loud);
                }
            }
        }
    }
    if (part == 0 || part == 4 || part == 5)
    {
        Person who[3] = {Load(dir, "voice1_*_48000.wav", "voice 1"), Load(dir, "voice2_*_48000.wav", "voice 2")};
        who[2] = Deep(who[1]);
        CHECK(who[0].x.size() > 480000 && who[1].x.size() > 480000, "two voices");
        static Room r;
        struct Step
        {
            double db, secs, noise;
        };
        const auto out = [](const Room::Out& o, bool atAll = false) {
            return o.part <= 10 || (!atAll && (std::max)(o.first, o.last) <= -38);
        }; // Somebody else goes out hardly at all, or 17 dB softer than the player
        if (part != 5)
        { // The others: a TV, or somebody else in the room
            struct
            {
                const char* what;
                Step me, them;
            } others[] = {{"a TV 29 dB under the player", {-25, 25, -65}, {-54, 15, -65}},
                {"32 dB under", {-25, 25, -65}, {-57, 20, -65}}, {"35 dB under", {-25, 25, -65}, {-60, 8, -65}},
                {"32 dB under, a quiet room", {-25, 25, -80}, {-57, 20, -80}},
                {"35 dB under, a fan slows down by 5 dB", {-25, 25, -62}, {-60, 8, -67}}};
            for (auto& q : others)
                for (int i = 0; i < 2; i++)
                {
                    r.Fresh();
                    Person &a = who[i ? 2 : 0], &b = who[1 - i];
                    a.pos = Place(a, 1 + i * 3);
                    b.pos = Place(b, i * 2);
                    r.Talk(a, q.me.db, q.me.secs, q.me.noise);
                    const Room::Out o = r.Talk(b, q.them.db, q.them.secs, q.them.noise),
                                    d = r.Talk(a, q.me.db, 6, q.me.noise);
                    CHECK(out(o, q.them.db <= -60) && d.part > 97 && d.first > -27,
                        "%s: %.0f%% of it goes out, at %.0f and %.0f dBFS; then the player: %.0f%% at %.0f", q.what,
                        o.part, o.first, o.last, d.part, d.first);
                }
            Person &me = who[0], &tv = who[1];
            const auto start = [&](int i) {
                r.Fresh();
                me.pos = Place(me, i);
                tv.pos = Place(tv, i + 1);
            };
            {
                start(1);
                r.Talk(me, -25, 25, -65);
                r.Talk(tv, -60, 20, -65);
                const Room::Out a = r.Talk(tv, -60, 40, -65), b = r.Talk(me, -25, 6, -65), d = r.Talk(tv, -60, 8, -65);
                CHECK((std::max)(a.first, a.last) <= -42 && b.part > 97 && out(d, true),
                    "35 dB under, a minute of it: at %.0f and %.0f dBFS, then the player: %.0f%%, then the TV: %.0f%%",
                    a.first, a.last, b.part, d.part);
            }
            {
                start(2);
                const Room::Out x = r.Talk(tv, -55, 12), a = r.Talk(me, -25, 60), b = r.Talk(tv, -60, 8);
                CHECK(a.part > 97 && a.last > -25 && out(b, true),
                    "somebody else first (%.0f%%), then the player: %.0f%% at %.0f dBFS, then the other one: %.0f%%",
                    x.part, a.part, a.last, b.part);
            }
            {
                start(0);
                r.Talk(me, -25, 7, -65);
                const Room::Out a = r.Talk(tv, -57, 16, -65), b = r.Talk(me, -25, 20, -65), d = r.Talk(tv, -60, 8, -65);
                CHECK(b.part > 97 && out(d, true),
                    "a TV that talks twice as much as the player from the start (%.0f%%), then the player: %.0f%%, then the TV: %.0f%%",
                    a.part, b.part, d.part);
            }
            {
                start(3);
                r.Talk(me, -25, 25, -65);
                r.Talk(me, -300, 18.3, -95);
                const Room::Out a = r.Talk(tv, -58, 25, -65);
                const double own = Db(sqrt(r.c.own));
                const Room::Out b = r.Talk(me, -25, 8, -65);
                CHECK(out(a) && b.part > 97 && own > -28,
                    "a mute button for 18.3 s, then a TV: %.0f%% at %.0f and %.0f dBFS, then the player: %.0f%%; their usual level was still known (%.1f dBFS)",
                    a.part, a.first, a.last, b.part, own);
            }
            {
                start(1);
                r.Talk(me, -25, 30);
                r.c.Device(48000, true);
                const Room::Out a = r.Talk(tv, -64, 8);
                CHECK(out(a, true), "switched off and on after the player's own talk, then somebody else: %.0f%%",
                    a.part);
            }
            {
                start(4);
                r.Talk(me, -25, 25, -68);
                const Room::Out a = r.Talk(tv, -58, 10, -68);
                r.c.Device(48000, true);
                const Room::Out b = r.Talk(tv, -58, 15, -68), d = r.Talk(me, -25, 8, -68);
                CHECK(out(a) && out(b) && d.part > 97,
                    "somebody else talks, before and after the player switched off and on: %.0f%%, %.0f%%, then the player: %.0f%%",
                    a.part, b.part, d.part);
            }
        }
        if (part != 4)
        { // The player, louder and softer than before: always heard, and never at a whisper for long
            struct
            {
                const char* what;
                Step was, is;
                bool offOn;
            } mine[] = {{"the microphone turned down by 28 dB, its noise with it", {-22, 25, -60}, {-50, 25, -88}},
                {"by 30 dB", {-22, 25, -60}, {-52, 25, -90}}, {"by 32 dB", {-22, 25, -60}, {-54, 25, -92}},
                {"by 38 dB", {-22, 25, -60}, {-60, 25, -98}},
                {"Microphone Boost taken off", {-15, 40, -50}, {-45, 25, -79.4}},
                {"36 dB softer, the noise only 8", {-22, 25, -70}, {-58, 25, -78}},
                {"26 dB softer, the same noise", {-22, 25, -70}, {-48, 25, -70}},
                {"15 s of shouting first, then 28 dB softer", {-8, 15, -75}, {-36, 25, -75}},
                {"30 dB softer, a noise that tells nothing, then off and on", {-22, 25, -87}, {-52, 15, -87}, true}};
            for (auto& q : mine)
            {
                Room::Out w;
                w.first = w.last = 0;
                for (int i = 0; i < 3; i++)
                {
                    Person& me = who[i];
                    r.Fresh();
                    me.pos = Place(me, 1 + i * 3);
                    r.Talk(me, q.was.db, q.was.secs, q.was.noise);
                    if (q.offOn)
                    {
                        r.Talk(me, q.is.db, 6, q.is.noise);
                        r.c.Device(48000, true);
                    }
                    const Room::Out o = r.Talk(me, q.is.db, q.is.secs, q.is.noise);
                    w.part = (std::min)(w.part, o.part);
                    w.gap = (std::max)(w.gap, o.gap);
                    w.first = (std::min)(w.first, o.first);
                    w.last = (std::min)(w.last, o.last);
                }
                CHECK(w.part >= 95 && w.gap <= 1.0 && w.first > -58 && w.last > -38,
                    "%s: heard %.0f%%, the longest gap %.1f s, %.0f dBFS at first, %.0f after 20 s", q.what, w.part,
                    w.gap, w.first, w.last);
            }
            for (int i = 0; i < 3; i++)
            { // What the enemies hear of it: talk, soft talk, a shout, and a microphone that is turned down
                Person& me = who[i];
                r.Fresh();
                me.pos = Place(me, 2 + i);
                const double a = r.Talk(me, -27, 25, -80).loud, b = r.Talk(me, -41, 8, -80).loud,
                             c = r.Talk(me, -27, 8, -80).loud, d = r.Talk(me, -13, 6, -80).loud;
                r.Talk(me, -27, 20, -80);
                const double e = r.Talk(me, -37, 120, -80).loud;
                r.Talk(me, -27, 20, -80);
                r.Talk(me, -55, 100, -108);
                const double f = r.Talk(me, -55, 10, -108).loud;
                for (const float rough : {0.1f, 0.5f, 0.8f})
                { // Whatever RNNoise takes a scream for: it isn't a whisper
                    Person s = Scream(rough);
                    r.Fresh();
                    r.Talk(me, -27, 25, -80);
                    const auto o = r.Talk(s, -13, 4, -80);
                    CHECK(!(o.loud < 55),
                        "%s screams (%.0f%% noise): %.0f%% of it goes out, to the enemies %.0f%%, without a voice for %d ms",
                        me.name, rough * 100, o.part, o.loud, r.c.unvoiced * 10);
                }
                CHECK(a > 50 && a < 70 && b < 40 && c > 50 && c < 70 && d > 80 && e < 48 && f > 50 && f < 70,
                    "%s to the enemies: talk %.0f%%, 14 dB softer %.0f%%, talk %.0f%%, 14 dB louder %.0f%%, two minutes 10 dB softer %.0f%%, the microphone turned down %.0f%%",
                    me.name, a, b, c, d, e, f);
            }
            Person& me = who[1];
            const auto start = [&](int i) {
                r.Fresh();
                me.pos = Place(me, i);
            };
            {
                start(2);
                r.Talk(me, -22, 25, -79);
                for (int i = 1; i <= 6; i++) r.Talk(me, -22 - i * 6, 3, -79 - i * 1.5);
                const Room::Out a = r.Talk(me, -58, 15, -88), b = r.Talk(me, -58, 15, -88);
                CHECK(b.part > 95 && b.last > -52,
                    "slid down by 36 dB while they talk, the noise by 9: %.0f%% in 15 s, then %.0f%% at %.0f dBFS",
                    a.part, b.part, b.last);
            }
            {
                start(4);
                r.Talk(me, -22, 25, -75);
                const Room::Out a = r.Talk(me, -56, 15, -75), b = r.Talk(me, -56, 15, -75);
                CHECK(b.part > 95 && b.last > -52,
                    "34 dB softer, the same noise: %.0f%% in 15 s, then %.0f%% at %.0f dBFS", a.part, b.part, b.last);
            }
            {
                start(2);
                const Room::Out a = r.Talk(me, -30, 20), b = r.Talk(me, -4, 3), d = r.Talk(me, -48, 15),
                                e = r.Talk(me, -30, 5);
                CHECK(a.part > 97 && b.part > 97 && d.part > 95 && e.part > 97,
                    "talk, a scream, soft talk after it, talk: %.0f%%, %.0f%%, %.0f%%, %.0f%%", a.part, b.part, d.part,
                    e.part);
            }
            {
                start(0);
                const Room::Out a = r.Talk(me, -6, 2), b = r.Talk(me, -42, 15), d = r.Talk(me, -42, 40);
                CHECK(a.part > 97 && b.part > 95 && d.part > 97 && d.last > -27,
                    "a shout first, then soft talk: %.0f%%, %.0f%%, %.0f%% at %.0f dBFS", a.part, b.part, d.part,
                    d.last);
            }
            {
                start(5);
                r.Nothing(0.6);
                r.Talk(me, -22, 25, -60);
                const Room::Out a = r.Talk(me, -60, 25, -98);
                CHECK(a.part > 95 && a.last > -38,
                    "0.6 s of zeros at the start, and later turned down by 38 dB: %.0f%%, %.0f dBFS after 20 s", a.part,
                    a.last);
            }
            {
                start(1);
                r.Talk(me, -8, 20, -60);
                r.c.Forget();
                const bool none = r.c.talk == 0 && r.c.own == 0 && r.c.told == 0;
                r.Talk(me, -84, 8, -110);
                const bool sound = r.c.own == r.c.own && r.c.talk == r.c.talk && r.c.gainDb == r.c.gainDb;
                const Room::Out a = r.Talk(me, -25, 10);
                CHECK(none && sound && a.part > 97, "next to nothing after a loud talk: %s, then talk: %.0f%%",
                    !none   ? "NOT FORGOTTEN"
                    : sound ? "its level is a number"
                            : "ITS LEVEL IS NOT A NUMBER",
                    a.part);
            }
            for (float cut : {0.99985f, 0.995f})
            {
                start(3);
                const Room::Out a = r.Talk(me, -28, 30, -61, cut);
                CHECK(a.part > 97, "a microphone with a gate of its own, shut %s: %.0f%%",
                    cut > 0.999f ? "after a moment" : "at once", a.part);
            }
        }
    }
    if (part == 0 || part == 3)
    {
        for (int full = 1; full >= 0; full--)
            for (double loss : {0.0, 0.05, 0.15})
            { // Lost packets: compared with the same talk without a loss
                static std::vector<short> clean;
                g_seed = 5;
                const Result r = Go(*at48, 48000, 0, Noise(Noise::NONE, 0), loss, full != 0);
                const int fr = full ? FRAME : FRAME / 2;
                const Score m = Mark(r, s48, fr);
                if (loss == 0.0) clean = r.out;
                double off = 0, all = 0;
                int dead = 0;
                for (size_t i = 0; i < s48.loud.size() && (i + 1) * fr <= clean.size(); i++)
                    if (s48.loud[i])
                    {
                        double a = 0, b = 0;
                        for (int k = 0; k < fr; k++)
                        {
                            const double u = clean[i * fr + k], v = r.out[i * fr + k];
                            a += u * u;
                            b += v * v;
                        }
                        const double d = 10 * log10((b + 1e3) / (a + 1e3));
                        off += d * d;
                        all++;
                        if (d < -15) dead++;
                    }
                sprintf_s(t, "%s, %.0f%% of the packets lost", full ? "in the level" : "in the lobby", loss * 100);
                say(t, r, m,
                    m.heard > (loss == 0       ? 97
                                  : loss < 0.1 ? 96
                                               : 89) &&
                        (loss == 0 || (r.lost > 10 && r.rebuilt > r.lost * 0.4)),
                    full ? ("loss" + std::to_string((int)(loss * 100))).c_str()
                         : ("lobby" + std::to_string((int)(loss * 100))).c_str(),
                    full ? 48000 : 24000);
                if (loss > 0)
                    CHECK(sqrt(off / all) < 6 && dead <= all * 0.02,
                        "    %ld lost, %ld of them from the next packet; the loudness is off by %.1f dB, %d of %.0f pieces dead",
                        r.lost, r.rebuilt, sqrt(off / all), dead, all);
            }
        { // Soft talk, a shout, normal talk: the gain changes slowly enough, and the shout isn't cut to pieces
            std::vector<float> v;
            const float parts[] = {-30, 12, 0};
            for (float db : parts)
            {
                const float g = (float)pow(10, db / 20);
                for (size_t i = 0; i < at48->size() / 2; i++)
                    v.push_back((std::max)(-1.0f, (std::min)(1.0f, (*at48)[i] * g)));
            }
            const Said s = Look(v, 48000);
            const Result r = Go(v, 48000, 0, Noise(Noise::WHITE, -75), 0);
            const Score m = Mark(r, s, FRAME);
            int top = 0;
            for (short x : r.out) top += x > 32440 || x < -32440;
            CHECK(top < 50 && m.level > -27 && m.level < -16,
                "soft, then shouted, then normal talk: %.1f dBFS, %d samples at the top", m.level, top);
            WavOut(outDir + "\\shout.wav", r.out, 48000);
        }
        { // What a driver may hand over: every sample format, and a value that is not a number
            BYTE b[8];
            const float v = -0.25f, nan = nanf("");
            const short s16 = -8192;
            const int s32 = -536870912;
            memcpy(b, &v, 4);
            bool ok = Sample(b, K_F32) == v;
            memcpy(b, &nan, 4);
            ok = ok && Sample(b, K_F32) == 0;
            memcpy(b, &s16, 2);
            ok = ok && Sample(b, K_S16) == v;
            memcpy(b, &s32, 4);
            ok = ok && Sample(b, K_S32) == v;
            memcpy(b, reinterpret_cast<const BYTE*>(&s32) + 1, 3);
            ok = ok && Sample(b, K_S24) == v;
            CHECK(ok, "the sample formats");
        }
        for (int on = 0; on < 2; on++)
        {
            // The notes for the microphone's key are a sound file that Windows can play. They aren't too loud, and
            // begin and end softly.
            const coopvoice::Tone& w = coopvoice::KeyTone(on != 0);
            const std::string f = outDir + (on ? "\\key_on.wav" : "\\key_off.wav");
            FILE* o = nullptr;
            if (!fopen_s(&o, f.c_str(), "wb") && o)
            {
                fwrite(&w, 1, w.size + 8, o);
                fclose(o);
            }
            int rate = 0;
            const std::vector<float> v = Wav(f, &rate);
            float top = 0;
            for (float x : v) top = (std::max)(top, fabsf(x));
            CHECK(sizeof(coopvoice::Tone) == 44 + 3360 * 2 && rate == coopvoice::MIX_RATE && v.size() == 3360 &&
                      top > 0.05f && top < 0.15f && fabsf(v[0]) < 0.01f && fabsf(v[3359]) < 0.01f,
                "the key's notes, %s: %d samples, peak %.2f", on ? "on" : "off", (int)v.size(), top);
        }
        { // Packets of junk: the decoder refuses them and goes on
            VoiceIn in;
            static short pcm[VoiceIn::MOST];
            uint8_t junk[DATA_MAX];
            int most = 0;
            for (int i = 0; i < 20000; i++)
            {
                const int n = (int)(g_seed >> 5) % DATA_MAX + 1;
                for (int k = 0; k < n; k++)
                {
                    Rnd();
                    junk[k] = (uint8_t)(g_seed >> 11);
                }
                most =
                    (std::max)(most, in.Packet(i & 1, (uint16_t)(g_seed >> 3), (g_seed >> 20 & 7) == 0, junk, n, pcm));
            }
            CHECK(most <= VoiceIn::MOST, "20000 packets of junk: at most %d samples from one", most);
        }
        {
            // The main loop stands still for a while: the old talk is dropped, and the next packet says that a talk
            // begins.
            static Chain c;
            c.Begin();
            c.Device(48000, false);
            g_r = g_w;
            const long full0 = g_full;
            std::vector<float> v(at48->begin() + 48000, at48->begin() + 48000 * 4);
            c.Push(v.data(), (int)v.size());
            const long waiting = g_w - g_r;
            Sleep(450);
            Packet p;
            const bool none = !Take(&p);
            c.Push(v.data(), (int)v.size());
            const bool again = Take(&p) && p.first;
            CHECK(waiting > 20 && waiting <= RING && none && again,
                "a main loop that stood still: %ld packets waited (%ld didn't fit), none of them is sent late, a talk begins anew",
                waiting, (long)g_full - full0);
            g_r = g_w;
            c.End();
        }
    }
    if (cpu > 0) CHECK(cpu < 0.06, "the work: at most %.1f%% of one processor core", cpu * 100);
    return 0;
}

// ---- Windows' devices ----
static IMMDeviceEnumerator* Enum()
{
    IMMDeviceEnumerator* e = nullptr;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&e);
    return e;
}
static int List()
{
    IMMDeviceEnumerator* e = Enum();
    IMMDeviceCollection* all = nullptr;
    UINT n = 0;
    wchar_t use[300] = L"";
    if (!e || FAILED(e->EnumAudioEndpoints(eCapture, DEVICE_STATEMASK_ALL, &all)))
    {
        puts("no list");
        return 1;
    }
    const HRESULT h = WhichId(e, use, 300);
    all->GetCount(&n);
    if (FAILED(h)) printf("the mod finds no microphone (0x%08lX): %s\n", (unsigned long)h, Why(h));
    for (UINT i = 0; i < n; i++)
    {
        IMMDevice* d = nullptr;
        LPWSTR id = nullptr;
        DWORD st = 0;
        all->Item(i, &d);
        d->GetId(&id);
        d->GetState(&st);
        const char* kind = About(d);
        if (st == DEVICE_STATE_NOTPRESENT)
        {
            d->Release();
            continue;
        }
        WAVEFORMATEX* f = nullptr;
        IAudioClient* c = nullptr;
        if (st == DEVICE_STATE_ACTIVE &&
            SUCCEEDED(d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&c)))
            c->GetMixFormat(&f);
        printf("%s %s, %s: \"%s\", %lu Hz, %d channels\n", !wcscmp(id, use) ? "->" : "  ", kind,
            st == DEVICE_STATE_ACTIVE     ? "on"
            : st == DEVICE_STATE_DISABLED ? "switched off in Windows"
                                          : "unplugged",
            coopvoice::MicName(), f ? f->nSamplesPerSec : 0, f ? f->nChannels : 0);
        CoTaskMemFree(f);
        if (c) c->Release();
        CoTaskMemFree(id);
        d->Release();
    }
    return 0;
}
struct Silent // A sound that is all zeros. It keeps the output running.
{
    IAudioClient* c = nullptr;
    IAudioRenderClient* r = nullptr;
    UINT32 n = 0;
    HRESULT h = E_FAIL;
    void Start(IMMDevice* d)
    {
        WAVEFORMATEX* f = nullptr;
        h = d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&c);
        if (SUCCEEDED(h)) h = c->GetMixFormat(&f);
        if (SUCCEEDED(h)) h = c->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 2000000, 0, f, nullptr);
        if (SUCCEEDED(h)) h = c->GetService(__uuidof(IAudioRenderClient), (void**)&r);
        if (SUCCEEDED(h))
        {
            c->GetBufferSize(&n);
            Feed();
            h = c->Start();
        }
        CoTaskMemFree(f);
    }
    void Feed()
    {
        UINT32 q = 0;
        BYTE* b = nullptr;
        if (r && SUCCEEDED(c->GetCurrentPadding(&q)) && n > q && SUCCEEDED(r->GetBuffer(n - q, &b)))
            r->ReleaseBuffer(n - q, AUDCLNT_BUFFERFLAGS_SILENT);
    }
    void Stop()
    {
        if (c) c->Stop();
        if (r) r->Release();
        if (c) c->Release();
        c = nullptr;
        r = nullptr;
    }
};
static int DeviceTest() // The microphone's thread, on the loopback of the default output. What it hears is thrown away.
{
    using namespace coopvoice;
    IMMDeviceEnumerator* e = Enum();
    IMMDevice* d = nullptr;
    if (!e || FAILED(e->GetDefaultAudioEndpoint(eRender, eConsole, &d)))
    {
        puts("  ok   no sound output here: not tested");
        return 0;
    }
    Silent s;
    s.Start(d);
    CHECK(SUCCEEDED(s.h), "a silent sound plays (0x%08lX)", (unsigned long)s.h);
    g_loop = true;
    Packet p;
    long got = 0;
    const DWORD t0 = GetTickCount();
    DWORD openAt = 0, silentAt = 0;
    MicWant(false);
    CHECK(!g_thread, "no thread before it is wanted");
    while (GetTickCount() - t0 < 9000)
    {
        MicWant(true);
        s.Feed();
        while (Take(&p)) got++;
        const DWORD ms = GetTickCount() - t0;
        if (g_isOpen && !openAt) openAt = ms;
        if (g_mic == MIC_SILENT && !silentAt) silentAt = ms;
        Sleep(15);
    }
    CHECK(
        openAt && openAt < 1500, "it opens (after %lu ms), the name: %s", openAt, MicName()[0] ? "known" : "NOT known");
    if (got) printf("       (something with a voice in it plays on this PC: %ld packets, thrown away)\n", got);
    CHECK(silentAt ? silentAt > 5500 : g_chain && g_mic != MIC_BROKEN,
        silentAt ? "zeros for six seconds: \"silent\" (after %lu ms)" : "not all zeros: something plays on this PC",
        silentAt);
    MicWant(false);
    Sleep(300);
    CHECK(!g_isOpen, "it closes when nobody wants it");
    MicWant(true);
    Sleep(700);
    CHECK(g_isOpen, "and opens again");
    s.Stop();
    d->Release();
    const DWORD t1 = GetTickCount();
    long stops = 0;
    bool was = true;
    while (GetTickCount() - t1 < 6000)
    {
        if (was && !g_isOpen) stops++;
        was = g_isOpen;
        Sleep(15);
    }
    printf("       with nothing playing Windows gives no data: closed and opened again %ld times in 6 s\n", stops);
    MicWant(false);
    Sleep(300);
    return 0;
}

static volatile long g_duck = 0;
struct Note : IAudioVolumeDuckNotification
{
    long r = 1;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID i, void** o) override
    {
        if (i == __uuidof(IUnknown) || i == __uuidof(IAudioVolumeDuckNotification))
        {
            *o = this;
            AddRef();
            return S_OK;
        }
        *o = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&r); }
    ULONG STDMETHODCALLTYPE Release() override { return InterlockedDecrement(&r); }
    HRESULT STDMETHODCALLTYPE OnVolumeDuckNotification(LPCWSTR, UINT32) override
    {
        InterlockedIncrement(&g_duck);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnVolumeUnduckNotification(LPCWSTR) override { return S_OK; }
};
static bool Playing(IMMDevice* d)
{
    IAudioSessionManager2* m = nullptr;
    IAudioSessionEnumerator* e = nullptr;
    int n = 0;
    bool any = false;
    if (FAILED(d->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, (void**)&m)) ||
        FAILED(m->GetSessionEnumerator(&e)))
        return true;
    e->GetCount(&n);
    for (int i = 0; i < n; i++)
    {
        IAudioSessionControl* c = nullptr;
        AudioSessionState s;
        if (SUCCEEDED(e->GetSession(i, &c)) && SUCCEEDED(c->GetState(&s)) && s == AudioSessionStateActive) any = true;
        if (c) c->Release();
    }
    e->Release();
    m->Release();
    return any;
}
static int Duck()
{
    IMMDeviceEnumerator* e = Enum();
    IMMDevice *con = nullptr, *com = nullptr, *byId = nullptr;
    LPWSTR id = nullptr;
    if (!e || FAILED(e->GetDefaultAudioEndpoint(eRender, eConsole, &con)) ||
        FAILED(e->GetDefaultAudioEndpoint(eRender, eCommunications, &com)))
    {
        puts("no sound output here");
        return 0;
    }
    com->GetId(&id);
    e->GetDevice(id, &byId);
    if (Playing(con) || Playing(com))
    {
        puts("something plays on this PC right now: not tested");
        return 0;
    }
    IAudioSessionManager2* m = nullptr;
    IAudioSessionEnumerator* se = nullptr;
    Note note;
    con->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, (void**)&m);
    m->GetSessionEnumerator(&se);
    m->RegisterDuckNotification(nullptr, &note);
    const auto open = [&](IMMDevice* d) {
        const long was = g_duck;
        Silent s;
        s.Start(d);
        Sleep(700);
        s.Stop();
        Sleep(700);
        return g_duck != was;
    };
    CHECK(!open(con), "the usual device: Windows leaves other sounds alone");
    CHECK(!open(byId), "the calls' device, by its ID (as mic.h opens it): the same");
    printf("       the calls' device, through its role: %s\n",
        open(com) ? "Windows turns other sounds down" : "nothing happens on this PC (Windows' setting may be off)");
    m->UnregisterDuckNotification(&note);
    return 0;
}

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    const std::string what = argc > 1 ? argv[1] : "";
    if (!what.compare(0, 5, "chain") && argc > 2)
        ChainTest(argv[2], argc > 3 ? argv[3] : argv[2], atoi(what.c_str() + 5));
    else if (what == "device")
        DeviceTest();
    else if (what == "list")
        return List();
    else if (what == "duck")
        Duck();
    else
    {
        puts("voicetest chain <folder> [out] | device | list | duck");
        return 2;
    }
    printf(g_bad ? "%d BAD\n" : "all good\n", g_bad);
    return g_bad ? 1 : 0;
}
