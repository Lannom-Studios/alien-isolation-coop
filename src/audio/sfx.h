#pragma once
// The sounds of the partner's motion tracker, from where the partner stands. tracker.h says when.
//
// The game plays the tracker's blip and its "object in range" alert as flat UI sounds: both are under actor mixer
// 0x10066F2D in DATA\SOUND\MOTIONTRACKER.BNK, which is authored in 2D, so Wwise ignores any position. Here they are put
// together again from the game's own takes (wem.h), with the layers, volumes, pitches and random choices of the bank,
// and played through waveOut with distance, direction and a low-pass.
//
// Each sound has a waveOut stream of its own. So sounds that overlap are mixed by Windows and don't queue up behind
// each other. Main loop only.
#include <windows.h>
#include <mmsystem.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "audio/wem.h"

namespace coopsfx
{
enum Take
{
    MAIN,
    CLICK,
    TEX_A,
    TEX_B,
    TEX_C,
    CHIRP_A,
    CHIRP_B,
    CHIRP_C,
    TAIL_A,
    TAIL_B,
    TAIL_C,
    TAIL_D,
    TAIL_E,
    TAKES
};
inline const unsigned kSource[TAKES] = {148916750, 157014828, 760588585, 613936908, 303619563, 87004476, 636363624,
    87554966, 427528541, 19588575, 400236917, 339980101, 543468819}; // Wwise source ids (48 kHz mono)
inline std::vector<int16_t> g_pcm[TAKES];
inline int g_loaded = 0;

#define SFX_RATE 48000
#define SFX_MAX (SFX_RATE * 2) // The longest sound: 2 s (the tails of "object in range" last up to 1.9 s)
#define SFX_VOICES 4
inline float g_mix[SFX_MAX];
inline int g_mixLen = 0;
inline HWAVEOUT g_wo[SFX_VOICES];
inline WAVEHDR g_hdr[SFX_VOICES];
inline short g_out[SFX_VOICES][SFX_MAX * 2];
inline int g_voices = 0;
inline float g_volume = 1.0f; // coop.ini tracker_volume
inline float g_gameSfx = 1.0f; // The game's volume for sound effects (0 to 1). Nothing sets it: it stays 1

// Adds one take to the mix. db: its gain. cents: its pitch, which in Wwise is the speed of playback, so the take is
// resampled.
inline void Add(int t, float db, float cents)
{
    const int len = (int)g_pcm[t].size();
    if (len < 2) return;
    const float g = powf(10.0f, db / 20.0f), r = powf(2.0f, cents / 1200.0f);
    int n = (int)((float)len / r);
    if (n > SFX_MAX) n = SFX_MAX;
    const int16_t* s = g_pcm[t].data();
    for (int k = 0; k < n; k++)
    {
        float p = (float)k * r;
        int i = (int)p;
        float fr = p - (float)i;
        if (i >= len) break;
        float a = s[i], bb = (i + 1 < len) ? s[i + 1] : 0.0f;
        g_mix[k] += (a + (bb - a) * fr) * g;
    }
    if (n > g_mixLen) g_mixLen = n;
}
inline int Pick(int n)
{
    return rand() % n;
}

// Play_Motion_Tracker_Blip in the bank is layer 0x1E6ED10B (-13 dB, +80 cents) of:
//   random 0x1D733088 (-4 dB) > layer 0x1D922CCA {
//     random 0x195629D4 (-5 dB) of the click at -16 / -3.3 / -7 dB, the tone }
//   random 0x2A274D6A (-28 dB, +860 cents) of three textures
inline void BuildBlip()
{
    static const float click[3] = {-16.0f, -3.3f, -7.0f};
    Add(MAIN, -17.0f, 80.0f);
    Add(CLICK, -22.0f + click[Pick(3)], 80.0f);
    Add(TEX_A + Pick(3), -41.0f, 940.0f);
}
// Play_Motiontracker_ObjectInRange in the bank is layer 0x1532B750 (-3 dB) of:
//   random 0x01F826B7 (-8 dB) of three chirps
//   layer 0x26D2EEB5 (-3 dB) {
//     random 0x32A7CFA0 (-23 dB, +580 cents) of the textures,
//     random 0x3BC4FCD6 (-7 dB) > layer { the tone, random of the click at -96.3 dB / silence / -20 / -3 / -11 dB } }
//   random 0x2F43FA97 (-4 dB) of five tails
inline void BuildInRange()
{
    static const float click[5] = {-999.0f, -999.0f, -20.0f, -3.0f, -11.0f}; // The first two are silent takes
    Add(CHIRP_A + Pick(3), -11.0f, 0.0f);
    Add(TEX_A + Pick(3), -29.0f, 580.0f);
    Add(MAIN, -13.0f, 0.0f);
    int c = Pick(5);
    if (click[c] > -100.0f) Add(CLICK, -13.0f + click[c], 0.0f);
    Add(TAIL_A + Pick(5), -7.0f, 0.0f);
}

inline void Init(float volume)
{
    g_volume = volume;
    g_loaded = 0;
    for (int t = 0; t < TAKES; t++)
    {
        wem::Sound s;
        if (wem::Load(kSource[t], s) && s.rate == SFX_RATE)
        {
            g_pcm[t].swap(s.pcm);
            g_loaded++;
        }
    }
    WAVEFORMATEX wf{};
    wf.wFormatTag = WAVE_FORMAT_PCM;
    wf.nChannels = 2;
    wf.nSamplesPerSec = SFX_RATE;
    wf.wBitsPerSample = 16;
    wf.nBlockAlign = 4;
    wf.nAvgBytesPerSec = SFX_RATE * 4;
    g_voices = 0;
    for (int v = 0; v < SFX_VOICES; v++)
    {
        memset(&g_hdr[v], 0, sizeof(WAVEHDR));
        g_hdr[v].dwFlags = WHDR_DONE;
        if (waveOutOpen(&g_wo[v], WAVE_MAPPER, &wf, 0, 0, CALLBACK_NULL) == MMSYSERR_NOERROR)
            g_voices++;
        else
            g_wo[v] = nullptr;
    }
    if (g_loaded == TAKES)
        printf(
            "[trk] partner tracker sounds ready: %d/%d takes from your game, %d voices, volume x%.2f (coop.ini tracker_volume; 1 = the game's own level, as loud as yours at arm's length)\n",
            g_loaded, TAKES, g_voices, g_volume);
    else
        printf(
            "[trk] !! partner tracker sounds: only %d of %d takes are in your game's DATA\\SOUND (the tracker stays %s)\n",
            g_loaded, TAKES, g_pcm[MAIN].empty() ? "silent" : "partly silent");
}

// Where the partner is, seen from this player: the gain for the distance (0 to 1), the pan (-1 to 1, right is positive)
// and the cutoff of the low-pass (lower far away and behind).
inline void Spatial(const float her[3], const float me[3], const float right[3], const float fwd[3], float& gain,
    float& pan, float& cutoff, float& dist)
{
    float dx = her[0] - me[0], dy = her[1] - me[1], dz = her[2] - me[2];
    float d = sqrtf(dx * dx + dy * dy + dz * dz);
    dist = d;
    const float NEAR_M = 1.0f, FAR_M = 30.0f;
    gain = d <= NEAR_M ? 1.0f : NEAR_M / d; // Beyond 1 m, 6 dB less with each doubling of the distance
    if (d > FAR_M - 10.0f)
    {
        float f = (FAR_M - d) / 10.0f;
        gain *= f > 0.0f ? f : 0.0f;
    } // Nothing is left at 30 m
    float inv = 1.0f / (d + 0.001f);
    float side = (dx * right[0] + dy * right[1] + dz * right[2]) * inv,
          front = (dx * fwd[0] + dy * fwd[1] + dz * fwd[2]) * inv;
    pan = d < 0.5f ? 0.0f : side * 0.85f; // Never in one ear only
    float t = d / FAR_M;
    if (t > 1.0f) t = 1.0f;
    cutoff = 16000.0f * powf(2500.0f / 16000.0f, t); // 16 kHz close by, 2.5 kHz at 30 m
    if (front < 0.0f) cutoff *= 1.0f + 0.4f * front; // Behind this player: up to 40% lower
}

// kind 0: the blip, 1: "object in range". False if it is out of earshot, there is nothing to play it with, or no stream
// is free.
inline bool Play(int kind, float gain, float pan, float cutoff)
{
    if (g_voices == 0 || g_pcm[MAIN].empty() || gain <= 0.001f) return false;
    int v = -1;
    for (int k = 0; k < SFX_VOICES; k++)
        if (g_wo[k] && (g_hdr[k].dwFlags & WHDR_DONE))
        {
            v = k;
            break;
        }
    if (v < 0) return false;
    memset(g_mix, 0, sizeof(g_mix));
    g_mixLen = 0;
    if (kind == 0)
        BuildBlip();
    else
        BuildInRange();
    if (g_mixLen <= 0) return false;
    if (g_hdr[v].dwUser) waveOutUnprepareHeader(g_wo[v], &g_hdr[v], sizeof(WAVEHDR));
    if (pan < -1.0f) pan = -1.0f;
    if (pan > 1.0f) pan = 1.0f;
    // The rest of the game's own chain above these containers, -24 dB in all: actor mixer 0x10066F2D -10 dB, then the
    // buses of INIT.BNK: MotionTracker 0xFD14BA29 -5 dB > 0xFCFD6D8C > UI 0x5C770DB7 -8 dB > 0xB83BFEEA > Master Audio
    // Bus -1 dB. The game's volume for sound effects comes on top (RTPC SFX_Volume_Setting on the UI bus, linear from 0
    // to 1).
    const float level = 0.0630957f * g_gameSfx * g_volume * gain;
    const float a = (pan * 0.5f + 0.5f) * 1.5707963f, lg = cosf(a) * level, rg = sinf(a) * level; // Constant power
    const float alpha = 1.0f - expf(-6.2831853f * cutoff / (float)SFX_RATE);
    float lp1 = 0.0f, lp2 = 0.0f; // Two one-pole stages: 12 dB per octave
    short* o = g_out[v];
    for (int i = 0; i < g_mixLen; i++)
    {
        lp1 += alpha * (g_mix[i] - lp1);
        lp2 += alpha * (lp1 - lp2);
        int l = (int)(lp2 * lg), r = (int)(lp2 * rg);
        o[i * 2] = (short)(l < -32768 ? -32768 : (l > 32767 ? 32767 : l));
        o[i * 2 + 1] = (short)(r < -32768 ? -32768 : (r > 32767 ? 32767 : r));
    }
    memset(&g_hdr[v], 0, sizeof(WAVEHDR));
    g_hdr[v].lpData = (LPSTR)o;
    g_hdr[v].dwBufferLength = (DWORD)(g_mixLen * 4);
    g_hdr[v].dwUser = 1;
    if (waveOutPrepareHeader(g_wo[v], &g_hdr[v], sizeof(WAVEHDR)) != MMSYSERR_NOERROR)
    {
        g_hdr[v].dwUser = 0;
        g_hdr[v].dwFlags = WHDR_DONE;
        return false;
    }
    if (waveOutWrite(g_wo[v], &g_hdr[v], sizeof(WAVEHDR)) != MMSYSERR_NOERROR)
    {
        waveOutUnprepareHeader(g_wo[v], &g_hdr[v], sizeof(WAVEHDR));
        g_hdr[v].dwUser = 0;
        g_hdr[v].dwFlags = WHDR_DONE;
        return false;
    }
    return true;
}
} // namespace coopsfx
