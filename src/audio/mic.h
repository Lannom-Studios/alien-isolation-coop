#pragma once
// The microphone: this player's voice, read from Windows, so that the voice chat works in every version of the game.
//
// A thread of its own reads the device. It is open only while MicWant says so: in a lobby or with the other player, and
// switched on. The device is the microphone Windows uses for calls, or else its default one, shared with other
// programs. One that is plugged in, taken out or newly chosen in Windows is picked up within 2 s.
//
// Chain turns the sound into packets, 10 ms at a time: it is converted to 48 kHz, RNNoise takes the noise out and says
// how likely this is speech, a gate lets the speech through, a slow gain brings quiet and loud microphones to one
// level, and Opus packs each 20 ms into about 70 bytes. The packets wait in a ring for the main loop, which sends them
// (voicelink.h). VoiceIn is the other end: it turns the partner's packets back into sound.
//
// There is no echo cancellation: if this player uses loudspeakers, the partner hears themselves and this player's game.
#include "audio/voice.h"
#include "opus.h"
#include "rnnoise.h"
#pragma comment(lib, "opus32.lib")
#pragma comment(lib, "rnnoise32.lib")
#pragma comment(lib, "ole32.lib")

namespace coopmic
{
enum
{
    RATE = 48000,
    TEN = RATE / 100,
    FRAME = RATE / 50,
    DATA_MAX = 400,
    RING = 64,
    HOLES = 5
};
static constexpr float HEARD = 0.01f; // From this level on (RMS) a packet has talk in it, and not only its edges

// ---- the packets: the microphone's thread writes them, the main loop takes them ----
struct Packet
{
    DWORD at;
    float level;
    uint16_t bytes;
    bool first;
    uint8_t loud;
    uint8_t data[DATA_MAX];
}; // 20 ms of sound. first: a talk begins with it. loud: what the game's enemies hear of it (Chain::Loud), 0: nothing
static Packet g_ring[RING];
static volatile long g_w = 0, g_r = 0, g_full = 0, g_stale = 0;
// Main loop: the next packet. One that waited for more than 0.4 s, because the loop stood still, is left out: old talk
// would only hold up what comes after it.
static bool Take(Packet* p)
{
    static bool s_cut = false;
    while (g_r != g_w)
    {
        MemoryBarrier();
        *p = g_ring[g_r % RING];
        MemoryBarrier();
        g_r = g_r + 1;
        if (MsAge(p->at, GetTickCount()) > 400)
        {
            s_cut = true;
            g_stale = g_stale + 1;
            continue;
        }
        if (s_cut)
        {
            p->first = true;
            s_cut = false;
        }
        return true;
    }
    return false;
}

// ---- any rate to 48 kHz: a windowed sinc in 256 phases ----
struct Resampler
{
    enum
    {
        PH = 256
    };
    int taps = 0;
    double step = 1.0, pos = 0.0;
    std::vector<float> tab, in;
    void Begin(int rate)
    {
        step = rate / (double)RATE;
        pos = 0.0;
        in.clear();
        if (rate == RATE)
        {
            taps = 0;
            return;
        }
        const double down = step > 1.0 ? step : 1.0, cut = 0.45 / down, pi = 3.14159265358979;
        taps = ((int)(48 * down) + 1) & ~1;
        tab.assign((size_t)(PH + 1) * taps, 0.0f);
        for (int p = 0; p <= PH; p++)
        {
            double sum = 0.0;
            float* t = &tab[(size_t)p * taps];
            for (int k = 0; k < taps; k++)
            {
                const double x = k - (taps / 2 - 1) - p / (double)PH, w = x / (taps / 2), a = 2.0 * pi * cut * x;
                const double win =
                    fabs(w) >= 1.0 ? 0.0 : 0.42 + 0.5 * cos(pi * w) + 0.08 * cos(2.0 * pi * w); // Blackman window
                const double v = (fabs(x) < 1e-9 ? 1.0 : sin(a) / a) * win;
                t[k] = (float)v;
                sum += v;
            }
            for (int k = 0; k < taps; k++) t[k] = (float)(t[k] / sum);
        }
        in.assign((size_t)taps, 0.0f);
    }
    template <class F> void Push(const float* x, int n, F out)
    {
        if (!taps)
        {
            for (int i = 0; i < n; i++) out(x[i]);
            return;
        }
        in.insert(in.end(), x, x + n);
        for (; (int)pos + taps <= (int)in.size(); pos += step)
        {
            const int i = (int)pos;
            const double f = (pos - i) * PH;
            const int p = (int)f;
            const float g = (float)(f - p);
            const float *a = &tab[(size_t)p * taps], *b = a + taps, *s = &in[i];
            float y = 0.0f;
            for (int k = 0; k < taps; k++) y += s[k] * (a[k] + (b[k] - a[k]) * g);
            out(y);
        }
        const int used = (int)pos < (int)in.size() ? (int)pos : (int)in.size();
        in.erase(in.begin(), in.begin() + used);
        pos -= used;
    }
};

// ---- from sound to packets ----
// BEFORE: frames of 20 ms that are kept from before a talk. LEAST of them are always sent with it, the others only if
// something stirred in them.
// HANG: steps of 10 ms from the last sound of a talk until the gate closes.
// ROOM: steps of 10 ms in one reading of the room's noise. The noise is the lowest level of this reading and the one
// before, so of the last 4 to 8 s.
struct Chain
{
    enum
    {
        BEFORE = 10,
        LEAST = 3,
        HANG = 36,
        ROOM = 400
    };
    DenoiseState* clean = nullptr;
    OpusEncoder* enc = nullptr;
    Resampler to48;
    float ten[TEN];
    int nTen = 0;
    float frame[BEFORE + 1][FRAME];
    int half = 0, at = 0, kept = 0;
    bool frameOpen = false, stir[BEFORE + 1] = {};
    float low = 0.0f, power = 0.0f, floorNow = 1.0f, floorOld = 1.0f;
    int floorAge = 0; // power: the level above 300 Hz. floorNow, floorOld: its lowest in this reading and in the last
    bool open = false, began = true;
    int sure = 0, hang = 0; // began: the next packet begins a talk
    float slow = 0.0f, bare = 0.0f, before[TEN] = {};
    int over = 0, whisper = 0, unvoiced = 0; // For whispers, see Ten
    // talk: the level of what is sent. spoken: seconds of it so far. gainDb, gain: what brings it to TARGET, in dB and
    // as the factor in use. high: its peaks after that.
    float talk = 0.0f, spoken = 0.0f, gainDb = 0.0f, gain = 1.0f, high = 0.0f;
    // own: how loud this player usually talks, whispers aside. told: from how many seconds of talk that is known.
    // quiet: the room's noise meanwhile, 0 if there is none to hear. odd: seconds of talk far below that level since
    // the last talk near it. voice: how loud the voice is now.
    float own = 0.0f, told = 0.0f, quiet = 0.0f, odd = 0.0f, voice = 0.0f;
    float lowest = 1.0f;
    // The current second: its quietest moment (lowest), its steps of 10 ms so far (part), and those of them with talk
    // far below the usual level (faint). hushed: how many seconds with such talk had a quieter room, in a row.
    int part = 0, faint = 0, hushed = 0;
    // For Loud(). usual: like own, but it goes down ten times slower, so that soft talk doesn't soon count as usual.
    // turned: the microphone was turned down, and usual follows own for that many more steps of talk.
    // now: like talk, but it begins anew with each opening of the gate (saidN: the steps of 10 ms since then).
    float usual = 0.0f, now = 0.0f;
    int turned = 0, saidN = 0;
    // For the log, the menu's pages and the tests
    volatile float speech = 0.0f, peak = 0.0f, levelDb = -100.0f;
    volatile long talks = 0, voiced = 0, packets = 0;
    // The level that talk is brought to (RMS in dBFS), and the most it is turned up or down for that (dB)
    static constexpr float TARGET = -21.0f, UP_MAX = 30.0f, DOWN_MAX = -12.0f;
    // How sure RNNoise has to be of speech (a probability), and how far the power has to be above the room's for the
    // gate to open (6 dB) and to stay open (2 dB)
    static constexpr float SURE = 0.65f, LIKELY = 0.35f, OVER_OPEN = 4.0f, OVER_KEEP = 1.6f;
    // How loud the talk is to the game's enemies, in percent of a gunshot (npc/noise.h)
    enum
    {
        WHISPER = 25,
        TALK = 60,
        SHOUT = 100
    };

    bool Begin()
    {
        int e = 0;
        clean = rnnoise_create(nullptr);
        enc = opus_encoder_create(RATE, 1, OPUS_APPLICATION_VOIP, &e);
        if (!clean || !enc) return false;
        opus_encoder_ctl(enc, OPUS_SET_BITRATE(28000));
        opus_encoder_ctl(enc, OPUS_SET_COMPLEXITY(5));
        opus_encoder_ctl(enc, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE));
        opus_encoder_ctl(enc, OPUS_SET_INBAND_FEC(1));
        opus_encoder_ctl(enc, OPUS_SET_PACKET_LOSS_PERC(10));
        return true;
    }
    void End()
    {
        if (clean) rnnoise_destroy(clean);
        if (enc) opus_encoder_destroy(enc);
        clean = nullptr;
        enc = nullptr;
    }
    void Forget() { spoken = talk = own = told = quiet = odd = 0.0f; } // This player's level is learned anew
    // A whisper has no voice in it and is quieter than talk: RNNoise doesn't take every scream for a voice either.
    // Anything else is compared with how loud this player usually talks, because what a microphone gives says nothing
    // by itself: up to 4 dB below that and 5 dB above it is talk, 12 dB below it is as quiet as a whisper, and 12 dB
    // above it is a shout.
    int Loud() const
    {
        if (unvoiced > 30 && (told < 2.0f || now < usual)) return WHISPER;
        if (told < 2.0f || usual <= 0.0f) return TALK;
        const float db = 10.0f * log10f(now / usual + 1e-6f);
        if (db < -4.0f) return db < -12.0f ? WHISPER : TALK + (int)((db + 4.0f) * (TALK - WHISPER) / 8.0f);
        if (db > 5.0f) return db > 12.0f ? SHOUT : TALK + (int)((db - 5.0f) * (SHOUT - TALK) / 7.0f);
        return TALK;
    }
    // Begins with a device that has just been opened. If it is the same one again, what is known of the player's level
    // stays. But if the last talk was far below that level, and the room is quieter too or has no sound to judge by
    // (-73 dBFS), it may have been the player's own talk: then the level is learned anew.
    bool Device(int rate, bool same)
    {
        const bool theirs =
            odd > 1.0f && (quiet < 5e-8f || (floorNow < floorOld ? floorNow : floorOld) < quiet * 0.25f);
        to48.Begin(rate);
        nTen = half = kept = 0;
        open = frameOpen = false;
        began = true;
        sure = hang = over = whisper = unvoiced = 0;
        slow = bare = 0.0f;
        memset(before, 0, sizeof(before));
        power = low = voice = 0.0f;
        floorNow = floorOld = lowest = 1.0f;
        floorAge = part = faint = hushed = 0;
        if (!same || theirs) Forget();
        rnnoise_destroy(clean);
        clean = rnnoise_create(nullptr);
        return clean != nullptr;
    }
    void Push(const float* x, int n)
    {
        to48.Push(x, n, [this](float v) {
            ten[nTen++] = v;
            if (nTen == TEN)
            {
                nTen = 0;
                Ten();
            }
        });
    }

    void Ten() // Handles 10 ms of sound (samples from -1 to 1)
    {
        float s[TEN], top = 0.0f, band = 1e-7f;
        for (int i = 0; i < TEN; i++)
        {
            const float v = ten[i];
            if (fabsf(v) > top) top = fabsf(v);
            low += (v - low) * 0.0385f;
            const float h = v - low;
            band += h * h; // Above 300 Hz: a rumble is no voice
            s[i] = v * 32768.0f;
        }
        if (top > peak) peak = top;
        const float p = rnnoise_process_frame(clean, s, s);
        speech = p;
        float left = 0.0f;
        for (float v : s) left += v * v;
        voice += (left / (TEN * 32768.0f * 32768.0f) - voice) * 0.4f;
        // Steady noise (a fan, a hum) can look like speech to RNNoise. Talk comes and goes, so it also has to stand out
        // from the lowest level of the last seconds.
        band /= TEN;
        power += (band - power) * 0.4f;
        if (++floorAge >= ROOM)
        {
            floorAge = 0;
            floorOld = floorNow;
            floorNow = power;
        }
        else if (power < floorNow && floorAge > 5)
            floorNow = power;
        const float room = floorNow < floorOld ? floorNow : floorOld;
        sure = p > SURE && power > room * OVER_OPEN ? sure + 1 : 0;
        unvoiced = p > SURE ? 0 : unvoiced + 1;
        // A whisper has no voice in it: RNNoise is hardly ever sure of one, and takes half of it away as noise. But it
        // lasts (a key's click doesn't), it is 10 dB above the room, and it looks a little like speech (breathing
        // doesn't). After one whisper the next is let through sooner. What is sent of it is mostly the sound that came
        // in, not what RNNoise left.
        slow += (p - slow) * 0.08f;
        over = band > room * 10.0f ? (over < 30 ? over + 1 : 30) : over > 3 ? over - 3 : 0;
        const bool soft = slow > (whisper ? 0.07f : 0.10f) && over >= (whisper ? 4 : 7);
        if (whisper) whisper--;
        if (soft && unvoiced > 30) whisper = 1000;
        // Somebody else in the room, or a TV, is a voice too, but far quieter here than this player. A voice 28 dB
        // below the player's usual talk (known from 10 s of it) isn't sent, as long as the room sounds as it did then.
        // Whispers are not held back by this.
        //
        // In a room that is 6 dB quieter, or without a sound, it may be the player with the microphone turned down.
        // Then it is sent, only quieter (below), and the usual level follows: for each second of such talk by a quarter
        // of what the room is quieter in that very second (7 dB if that is 28). This begins with the second such
        // second, since a mute button may have ended within the first.
        //
        // In a room as before, the usual level goes down by only 0.1 dB a second. After 6 s of such speech (10 to 15 s
        // with its pauses) it is sent all the same, just as quiet: nobody is held back for longer.
        const bool under = told > 10.0f && unvoiced <= 30 && voice < own * 0.03f,
                   aside = under && voice < own * 0.0016f && quiet > 0.0f && room > quiet * 0.25f,
                   other = aside && odd < 6.0f;
        if (under && p > SURE)
        {
            odd += 0.01f;
            faint++;
            if (aside) own *= 0.99977f;
        }
        if (power < lowest) lowest = power;
        if (++part >= 100)
        {
            if (faint > 9)
            {
                hushed = lowest < quiet * 0.25f ? hushed + 1 : 0;
                if (hushed > 1)
                {
                    own *= powf(lowest / quiet, faint * 0.0025f);
                    turned = 8000;
                }
            }
            part = faint = 0;
            lowest = 1.0f;
        }
        if (!open && !other && (sure >= 2 || soft))
        {
            open = true;
            hang = HANG;
            saidN = 0;
            talks = talks + 1;
        }
        else if (open)
        {
            if (!other && (p > LIKELY || (slow > 0.05f && over >= 4)) && power > room * OVER_KEEP)
                hang = HANG;
            else if (--hang <= 0)
                open = false;
        }
        bare += ((unvoiced > 30 && over >= 4 ? 0.8f : 0.0f) - bare) * 0.2f;
        float e = 0.0f;
        for (int i = 0; i < TEN; i++)
        {
            s[i] *= 1.0f / 32768.0f;
            s[i] += (before[i] - s[i]) * bare;
            e += s[i] * s[i];
        }
        e /= TEN;
        // RNNoise gives back what came in 10 ms ago, so the sound to mix it with is the one of the step before
        memcpy(before, ten, sizeof(before));
        if (open && !other && (p > SURE || (soft && unvoiced > 30)) && e > 1e-9f)
        {
            voiced = voiced + 1;
            spoken += 0.01f;
            // An average at first, then that of about the last half second
            talk += (e - talk) * (spoken < 0.5f ? 0.01f / spoken : 0.02f);
            saidN++;
            now += (e - now) * (saidN < 50 ? 1.0f / saidN : 0.02f);
            const bool said = unvoiced <= 30;
            if (said)
            {
                if (told <= 0.0f) own = talk;
                told += 0.01f;
                // The usual level goes up by 0.5 dB a second while the talk is louder, and down by 0.2 dB while it is
                // quieter. So it settles where three tenths of the talk are above it, and neither a scream nor a TV
                // that talks more than the player moves it much. The steps are bigger in the first 40 s, and in the
                // first 2 s it is the average. Below -40 dBFS it goes up by 2.5 dB a second, since somebody else may
                // have talked first.
                const float step = told < 40.0f ? 20.0f / told : 0.5f;
                if (!aside)
                    own *= told <= 2.0f ? powf(talk / own, 0.01f / told)
                                        : powf(10.0f, 0.001f * (talk < own                      ? -0.4f * step
                                                                   : own < 1e-4f && step < 2.5f ? 2.5f
                                                                                                : step));
                if (!under)
                {
                    odd = 0.0f;
                    if (room > 1e-9f) quiet = quiet > 0.0f && quiet < room ? quiet * 1.0023f : room;
                } // The room's lowest, 1 dB a second up. Zeros aren't the room: a device's start, or its own gate
                if (turned) turned--;
                usual = told < 40.0f || turned || own > usual ? own : usual * 0.99995f;
            }
            levelDb = 10.0f * log10f(talk + 1e-10f);
            // Talk that is more than 10 dB below the player's usual level gets the gain of talk 10 dB below it, and so
            // stays quieter
            float want = TARGET - (said && told > 2.0f && talk < own * 0.1f ? 10.0f * log10f(own * 0.1f) : levelDb);
            want = want > UP_MAX ? UP_MAX : want < DOWN_MAX ? DOWN_MAX : want;
            const float up = spoken < 2.0f ? 0.4f : 0.03f, by = want - gainDb;
            // In dB per 10 ms: up by 3 dB a second (40 in the first 2 s of a new talker), down by 12
            gainDb += by > up ? up : by < -0.12f ? -0.12f : by;
        }
        memcpy(frame[at] + half * TEN, s, sizeof(s));
        if (open) frameOpen = true;
        // Something stirred: above the room's noise, and no more than 35 dB below this player's talk
        stir[at] = (half && stir[at]) || (power > room * OVER_KEEP && e > talk * 3e-4f);
        if (half ^= 1) return;
        if (frameOpen)
        {
            int back = kept < LEAST ? kept : LEAST;
            for (int k = 1, gap = 0; k <= kept && gap < 2; k++)
                if (stir[(at + BEFORE + 1 - k) % (BEFORE + 1)])
                {
                    gap = 0;
                    if (k + 1 > back) back = k + 1 < kept ? k + 1 : kept;
                }
                else
                    gap++;
            for (int k = back; k >= 0; k--) Pack(frame[(at + BEFORE + 1 - k) % (BEFORE + 1)], k == back && began);
            kept = 0;
            began = false;
        }
        else
        {
            began = true;
            if (kept < BEFORE) kept++;
        }
        at = (at + 1) % (BEFORE + 1);
        frameOpen = false;
    }
    // 20 ms of sound: applies the gain and the limit, encodes it and puts it into the ring
    void Pack(const float* x, bool first)
    {
        const float to = powf(10.0f, gainDb / 20.0f), d = (to - gain) / FRAME;
        float y[FRAME], e = 0.0f;
        for (int i = 0; i < FRAME; i++)
        {
            gain += d;
            float v = x[i] * gain, a = fabsf(v);
            high += (a - high) * (a > high ? 0.02f : 0.00014f); // 1 ms up, 150 ms down
            if (high > 0.5f)
            {
                v *= 0.5f / high;
                a *= 0.5f / high;
            } // A scream after whispering: louder than talk, but no more than that
            if (a > 0.5f)
            {
                const float lim = 0.5f + 0.25f * tanhf((a - 0.5f) / 0.25f);
                v = v < 0.0f ? -lim : lim;
            } // The first millisecond of such a scream
            y[i] = v;
            e += v * v;
        }
        gain = to;
        if (g_w - g_r >= RING)
        {
            g_full = g_full + 1;
            return;
        }
        Packet& p = g_ring[g_w % RING];
        const int n = opus_encode_float(enc, y, FRAME, p.data, DATA_MAX);
        if (n <= 0) return;
        p.at = GetTickCount();
        p.level = sqrtf(e / FRAME);
        p.loud = p.level > HEARD ? (uint8_t)Loud() : 0;
        p.bytes = (uint16_t)n;
        p.first = first;
        packets = packets + 1;
        MemoryBarrier();
        g_w = g_w + 1;
    }
};

// ---- the other end: packets to sound (main loop) ----
// A lost packet is restored from the one after it, which carries a small copy of it. Without that one Opus bridges the
// gap.
struct VoiceIn
{
    enum
    {
        MOST = (HOLES + 1) * FRAME
    }; // The most samples one packet gives: its own, and what is missing before it
    OpusDecoder* dec[2] = {};
    uint16_t next = 0;
    bool on = false;
    long got = 0, lost = 0, rebuilt = 0, late = 0;
    // Decodes one packet into out, at 48 kHz (full) or 24 kHz, behind what can be restored of the packets missing
    // before it. Returns the number of samples.
    int Packet(bool full, uint16_t seq, bool first, const uint8_t* data, int bytes, short* out)
    {
        const int rate = full ? RATE : RATE / 2, fr = rate / 50;
        int e = 0, n = 0;
        OpusDecoder*& d = dec[full];
        if (!d) d = opus_decoder_create(rate, 1, &e);
        if (!d || bytes <= 0 || bytes > DATA_MAX) return 0;
        int hole = on ? (int16_t)(uint16_t)(seq - next) : 0;
        if (hole < 0 && hole > -50)
        {
            late++;
            return 0;
        } // Too late: its place has been filled already
        if (hole > 0 && hole < 50) lost += hole;
        if (hole < 0 || hole > HOLES || first)
            hole = 0; // A long gap, another player, or a pause before this one: nothing is filled in
        on = true;
        next = (uint16_t)(seq + 1);
        got++;
        for (; hole > 1; hole--)
        {
            const int k = opus_decode(d, nullptr, 0, out + n, fr, 0);
            if (k > 0) n += k;
        }
        if (hole == 1)
        {
            const int k = opus_decode(d, data, bytes, out + n, fr, 1);
            if (k > 0)
            {
                n += k;
                if (opus_packet_has_lbrr(data, bytes) > 0) rebuilt++;
            }
        }
        const int k = opus_decode(d, data, bytes, out + n, fr, 0);
        return k > 0 ? n + k : n;
    }
};

// ---- the device ----
// g_loop: the voice test listens to what the PC plays instead of a microphone, so that nobody is recorded
static volatile bool g_want = false, g_loop = false;
static volatile bool g_isOpen = false;
static Chain* g_chain = nullptr;
static HANDLE g_thread = nullptr;
struct Device
{
    IAudioClient* client = nullptr;
    IAudioCaptureClient* cap = nullptr;
    wchar_t id[300] = L"";
    int rate = 0, ch = 0, bytes = 0, kind = 0;
};
enum
{
    K_F32 = 1,
    K_S16,
    K_S24,
    K_S32
};
static Device g_dev;
static void Close(Device& d)
{
    if (d.client) d.client->Stop();
    if (d.cap) d.cap->Release();
    if (d.client) d.client->Release();
    d.cap = nullptr;
    d.client = nullptr;
    g_isOpen = false;
}
// The ID of the microphone to use: the one Windows uses for calls, or else the default one. The role for calls is asked
// only for the ID. A device that is opened through that role counts as a phone call, and Windows turns every other
// sound down during one.
static HRESULT WhichId(IMMDeviceEnumerator* en, wchar_t* id, size_t n)
{
    IMMDevice* d = nullptr;
    HRESULT h = E_NOTFOUND;
    LPWSTR s = nullptr;
    if (!g_loop) h = en->GetDefaultAudioEndpoint(eCapture, eCommunications, &d);
    if (FAILED(h)) h = en->GetDefaultAudioEndpoint(g_loop ? eRender : eCapture, eConsole, &d);
    if (FAILED(h)) return h;
    h = d->GetId(&s);
    if (SUCCEEDED(h))
    {
        wcsncpy_s(id, n, s, _TRUNCATE);
        CoTaskMemFree(s);
    }
    d->Release();
    return h;
}
// The device's name for the menu's Microphone row, and its kind for the log. The name isn't logged, because it can hold
// a person's name ("Anna's headset").
static const char* About(IMMDevice* d)
{
    static const PROPERTYKEY kName = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}},
                                 14},
                             kForm = {
                                 {0x1da5d803, 0xd492, 0x4edd, {0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e}}, 0};
    static const char* const kinds[] = {"a network device", "loudspeakers", "a line input", "headphones",
        "a microphone", "a headset", "a handset", "a digital input", "a digital input", "a screen"};
    IPropertyStore* st = nullptr;
    const char* kind = "a device";
    PROPVARIANT v;
    if (FAILED(d->OpenPropertyStore(STGM_READ, &st))) return kind;
    PropVariantInit(&v);
    if (SUCCEEDED(st->GetValue(kName, &v)) && v.vt == VT_LPWSTR) coopvoice::SetMicName(v.pwszVal);
    PropVariantClear(&v);
    PropVariantInit(&v);
    if (SUCCEEDED(st->GetValue(kForm, &v)) && v.vt == VT_UI4 && v.ulVal < sizeof(kinds) / sizeof(kinds[0]))
        kind = kinds[v.ulVal];
    PropVariantClear(&v);
    st->Release();
    return kind;
}
static HRESULT Open(IMMDeviceEnumerator* en, Device& d, const char** kind)
{
    IMMDevice* m = nullptr;
    WAVEFORMATEX* f = nullptr;
    HRESULT h = WhichId(en, d.id, sizeof(d.id) / sizeof(d.id[0]));
    if (FAILED(h)) return h;
    h = en->GetDevice(d.id, &m);
    if (FAILED(h)) return h;
    *kind = About(m);
    h = m->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&d.client));
    m->Release();
    if (SUCCEEDED(h)) h = d.client->GetMixFormat(&f);
    if (SUCCEEDED(h))
    {
        DWORD tag = f->wFormatTag;
        if (tag == WAVE_FORMAT_EXTENSIBLE && f->cbSize >= 22)
            tag = reinterpret_cast<WAVEFORMATEXTENSIBLE*>(f)->SubFormat.Data1;
        d.rate = (int)f->nSamplesPerSec;
        d.ch = f->nChannels;
        d.bytes = f->nBlockAlign;
        const int bits = f->nChannels ? f->nBlockAlign * 8 / f->nChannels : 0;
        d.kind = tag == 3 && bits == 32   ? K_F32
                 : tag == 1 && bits == 16 ? K_S16
                 : tag == 1 && bits == 24 ? K_S24
                 : tag == 1 && bits == 32 ? K_S32
                                          : 0;
        h = !d.kind || d.rate < 8000 || d.rate > 384000
                ? AUDCLNT_E_UNSUPPORTED_FORMAT
                : d.client->Initialize(AUDCLNT_SHAREMODE_SHARED, g_loop ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0,
                      2000000 /* 200 ms */, 0, f, nullptr);
    }
    if (SUCCEEDED(h)) h = d.client->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(&d.cap));
    if (SUCCEEDED(h)) h = d.client->Start();
    CoTaskMemFree(f);
    if (FAILED(h))
        Close(d);
    else
        g_isOpen = true;
    return h;
}
static float Sample(const BYTE* b, int kind)
{
    float v = 0.0f;
    int32_t i = 0;
    if (kind == K_F32)
    {
        memcpy(&v, b, 4);
        return fabsf(v) < 8.0f ? v : 0.0f;
    } // Not a number, or no sound level: silence
    if (kind == K_S16)
    {
        int16_t s;
        memcpy(&s, b, 2);
        return s / 32768.0f;
    }
    if (kind == K_S24)
        memcpy(reinterpret_cast<BYTE*>(&i) + 1, b, 3);
    else
        memcpy(&i, b, 4);
    return i / 2147483648.0f;
}
static HRESULT Read(Device& d, Chain& c, bool* any) // Passes on what has come in since the last call
{
    UINT32 n = 0;
    HRESULT h;
    float x[480];
    const int two = d.ch > 1 ? 2 : 1, each = d.bytes / d.ch;
    while (SUCCEEDED(h = d.cap->GetNextPacketSize(&n)) && n)
    {
        BYTE* b = nullptr;
        DWORD fl = 0;
        h = d.cap->GetBuffer(&b, &n, &fl, nullptr, nullptr);
        if (FAILED(h) || h == AUDCLNT_S_BUFFER_EMPTY) break;
        const bool quiet = (fl & AUDCLNT_BUFFERFLAGS_SILENT) != 0;
        *any = true;
        for (UINT32 i = 0; i < n;)
        {
            int k = 0;
            for (; k < 480 && i < n; k++, i++)
            {
                const BYTE* s = b + (size_t)i * d.bytes;
                x[k] = quiet      ? 0.0f
                       : two == 2 ? (Sample(s, d.kind) + Sample(s + each, d.kind)) * 0.5f
                                  : Sample(s, d.kind);
            } // The first two channels together: some microphones are on one of them only
            c.Push(x, k);
        }
        h = d.cap->ReleaseBuffer(n);
        if (FAILED(h)) break;
    }
    return h;
}
static const char* Why(HRESULT h)
{
    return h == E_NOTFOUND                      ? "there is none"
           : h == E_ACCESSDENIED                ? "Windows' privacy settings block it"
           : h == AUDCLNT_E_DEVICE_IN_USE       ? "another program has it to itself"
           : h == AUDCLNT_E_DEVICE_INVALIDATED  ? "it is gone, or was set up anew"
           : h == AUDCLNT_E_SERVICE_NOT_RUNNING ? "Windows' audio service doesn't run"
           : h == AUDCLNT_E_UNSUPPORTED_FORMAT  ? "its format is unknown here"
                                                : "see the code";
}
static void Run() // The microphone's thread
{
    using namespace coopvoice;
    IMMDeviceEnumerator* en = nullptr;
    static Chain chain;
    Device& d = g_dev;
    HRESULT said = S_OK;
    wchar_t worked[300] = L"", last[300] = L"";
    DWORD tryAt = GetTickCount(), openAt = 0, lookAt = 0, dataAt = 0, soundAt = 0;
    long voicedAt = 0;
    bool dry = false; // The device opened but gave nothing (logged once)
    HRESULT h = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (SUCCEEDED(h))
        h = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
            reinterpret_cast<void**>(&en));
    if (FAILED(h) || !chain.Begin())
    {
        g_mic = MIC_BROKEN;
        printf("[voice] !! the microphone's code didn't start (0x%08lX): this player isn't heard\n", (unsigned long)h);
        return;
    }
    g_chain = &chain;
    for (;;)
    {
        Sleep(d.cap ? 10 : 50);
        const DWORD now = GetTickCount();
        if (!g_want)
        {
            if (d.cap)
            {
                Close(d);
                printf("[voice] the microphone is closed\n");
            }
            tryAt = now;
            continue;
        }
        if (!d.cap)
        {
            if (MsAge(tryAt, now) < 0) continue;
            const char* kind = "a device";
            tryAt = now + 2000;
            h = Open(en, d, &kind);
            if (FAILED(h))
            {
                dry = false;
                g_mic = h == E_NOTFOUND ? MIC_MISSING : h == E_ACCESSDENIED ? MIC_BLOCKED : MIC_BROKEN;
                if (h == E_NOTFOUND) SetMicName(L"");
                if (h != said)
                {
                    said = h;
                    printf("[voice] the microphone doesn't open (0x%08lX): %s. Tried again every 2 s\n",
                        (unsigned long)h, Why(h));
                }
                continue;
            }
            said = S_OK;
            if (!chain.Device(d.rate, !wcscmp(last, d.id)))
            {
                g_mic = MIC_BROKEN;
                Close(d);
                return;
            }
            wcscpy_s(last, d.id);
            if (!dry) g_mic = wcscmp(worked, d.id) ? MIC_WAIT : MIC_WORKS;
            voicedAt = chain.voiced;
            openAt = lookAt = dataAt = soundAt = GetTickCount();
            if (!dry)
                printf("[voice] the microphone is open: %s, %d Hz, %d channel%s, %s\n", kind, d.rate, d.ch,
                    d.ch == 1 ? "" : "s",
                    d.kind == K_F32   ? "float"
                    : d.kind == K_S16 ? "16 bit"
                    : d.kind == K_S24 ? "24 bit"
                                      : "32 bit");
            continue;
        }
        if (now - lookAt >= 2000)
        {
            wchar_t id[300] = L"";
            lookAt = now;
            h = WhichId(en, id, 300);
            if (SUCCEEDED(h) && wcscmp(id, d.id))
            {
                Close(d);
                tryAt = now;
                dry = false;
                printf("[voice] Windows uses another microphone now\n");
                continue;
            }
        }
        bool any = false;
        h = Read(d, chain, &any);
        if (any)
        {
            dataAt = now;
            dry = false;
        }
        if (FAILED(h) || now - dataAt > 3000)
        { // Unplugged, or it gives nothing any more
            Close(d);
            tryAt = now + (now - openAt < 5000 ? 2000 : 100);
            if (FAILED(h))
            {
                dry = false;
                printf("[voice] the microphone stopped (0x%08lX): %s\n", (unsigned long)h, Why(h));
                continue;
            }
            if (dry || g_mic != MIC_WORKS)
            {
                g_mic = MIC_SILENT;
                worked[0] = 0;
            }
            if (!dry) printf("[voice] the microphone gives nothing any more: opened again\n");
            dry = true;
            continue;
        }
        if (chain.peak > 4.5e-5f) soundAt = now;
        chain.peak = 0.0f; // A working microphone always has some noise. One that is muted gives zeros
        if (g_mic == MIC_WORKS && now - soundAt >= 60000)
        {
            g_mic = MIC_SILENT;
            worked[0] = 0;
            voicedAt = chain.voiced;
            printf("[voice] nothing but zeros from the microphone for a minute: it may be muted\n");
        }
        if (chain.voiced - voicedAt >= 10)
        {
            if (g_mic != MIC_WORKS)
            {
                g_mic = MIC_WORKS;
                wcscpy_s(worked, d.id);
                printf("[voice] the microphone works: somebody talks into it (%.0f dBFS, brought up by %.0f dB)\n",
                    chain.levelDb, chain.gainDb);
            }
        }
        else if (g_mic != MIC_WORKS && !dry)
            g_mic = now - soundAt >= 6000 ? MIC_SILENT : MIC_WAIT;
    }
}
static DWORD WINAPI ThreadMain(LPVOID)
{
    _mm_setcsr(_mm_getcsr() | 0x8040); // Denormal numbers count as zero: they would make RNNoise crawl in silence
    __try
    {
        Run();
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        coopvoice::g_mic = coopvoice::MIC_BROKEN;
        __try
        {
            Close(g_dev);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
        g_isOpen = false;
        printf("[voice] !! the microphone's thread failed: this player isn't heard until the next start\n");
    }
    return 0;
}
static void MicWant(bool on) // Main loop, every pass: whether the microphone is to be open
{
#ifdef COOP_TEST // A test build, which a script drives, never opens this computer's microphone
    on = false;
#endif
    g_want = on;
    if (!on || g_thread) return;
    g_thread = CreateThread(nullptr, 512 * 1024, ThreadMain, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (g_thread)
        SetThreadPriority(g_thread, THREAD_PRIORITY_ABOVE_NORMAL);
    else
    {
        static bool s_said = false;
        if (!s_said)
        {
            s_said = true;
            coopvoice::g_mic = coopvoice::MIC_BROKEN;
            printf("[voice] !! no thread for the microphone (error %lu)\n", GetLastError());
        }
    }
}
} // namespace coopmic
