#pragma once
// The mixer for the partner's vocal sounds: grunts, pain, screams and breaths, from where the partner's body stands.
// vox.h has the hooks and the messages.
//
// The partner's machine reports each take it starts and when its event ends. The same take is played here at the level
// the game plays it at: the sound node's volumes and make-up gain up to the master bus (vox_table.h), times vox_volume
// in coop.ini. It fades out if the event ends early (a cough or a burn cut short).
//
// The takes come from the player's own game (wem.h). Each is decoded on a thread of its own the first time it is
// needed. That takes a few milliseconds, and a tenth of a second for the longest.
//
// There is one waveOut stream. A thread of its own mixes it in blocks of 20 ms while anything plays. The main loop
// starts and ends the takes and sets where the partner is. All of them are at the partner's body, so the whole mix
// shares one gain, pan and low-pass, eased across each block so that it follows the partner.
#include <windows.h>
#include <mmsystem.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "audio/vox_table.h"
#include "audio/wem.h"

namespace coopvox
{
#define VOX_RATE 48000
#define VOX_BLOCK 960 // 20 ms
#define VOX_NBUF 3 // Blocks in the queue while playing: 60 ms
#define VOX_VOICES 12
#define VOX_TAKES 640

enum
{
    TAKE_LOADING,
    TAKE_READY,
    TAKE_MISSING
};
struct Take
{
    unsigned source;
    std::vector<int16_t> pcm;
    int rate;
    int state;
}; // 16-bit mono at its own rate. Filled under g_cs
inline Take g_take[VOX_TAKES];
inline volatile long g_takeN = 0;
inline long g_takesLoaded = 0, g_takesMissing = 0;

struct Voice
{
    const Take* take;
    const short* pcm;
    int len;
    double pos, step;
    float gain, cents, fade, fadeStep;
    unsigned pid;
    bool on;
    DWORD startMs;
}; // pcm is null while the take is still being decoded
inline Voice g_v[VOX_VOICES];
inline CRITICAL_SECTION g_cs;
inline HWAVEOUT g_wo = nullptr;
inline HANDLE g_ev = nullptr, g_thread = nullptr, g_loadEv = nullptr;
inline WAVEHDR g_hdr[VOX_NBUF];
inline short g_buf[VOX_NBUF][VOX_BLOCK * 2];
inline volatile bool g_quit = false;
inline bool g_ready = false;
inline float g_volume = 1.0f; // coop.ini vox_volume
inline volatile float g_gameSfx = 1.0f; // The game's volume for sound effects (0 to 1). Nothing sets it: it stays 1
// Where the partner is, set by the main loop in every pass
inline volatile float g_tGain = 0.0f, g_tPan = 0.0f, g_tCut = 16000.0f;
inline volatile long g_played = 0, g_ended = 0, g_unknown = 0, g_stolen = 0;
// The mixer thread's state
inline float g_gain = 0.0f, g_pan = 0.0f, g_cut = 16000.0f, g_lp1 = 0.0f, g_lp2 = 0.0f;
inline float g_mix[VOX_BLOCK];

inline const VoxSound* FindSound(unsigned node)
{
    int lo = 0, hi = kVoxSoundN - 1;
    while (lo <= hi)
    {
        int m = (lo + hi) / 2;
        unsigned v = kVoxSounds[m].node;
        if (v == node) return &kVoxSounds[m];
        if (v < node)
            lo = m + 1;
        else
            hi = m - 1;
    }
    return nullptr;
}
inline const char* EventName(unsigned id)
{
    int lo = 0, hi = kVoxEventN - 1;
    while (lo <= hi)
    {
        int m = (lo + hi) / 2;
        unsigned v = kVoxEvents[m].id;
        if (v == id) return kVoxEvents[m].name;
        if (v < id)
            lo = m + 1;
        else
            hi = m - 1;
    }
    return nullptr;
}
inline bool IsVoxEvent(unsigned id)
{
    return EventName(id) != nullptr;
} // Any thread: a binary search in a constant table

// Under g_cs: the voice's take is decoded, so it starts to play
inline void Ready(Voice& v, const Take& t)
{
    v.pcm = t.pcm.data();
    v.len = (int)t.pcm.size();
    v.step = (double)t.rate / (double)VOX_RATE * pow(2.0, (double)v.cents / 1200.0);
}
// Main loop: the take of a source. When it is asked for the first time, the loader thread decodes it. Null: this game
// doesn't have it.
inline const Take* GetTake(unsigned source)
{
    for (int i = 0; i < g_takeN; i++)
        if (g_take[i].source == source) return g_take[i].state == TAKE_MISSING ? nullptr : &g_take[i];
    if (g_takeN >= VOX_TAKES) return nullptr;
    Take& t = g_take[g_takeN];
    t.source = source;
    t.rate = 0;
    t.state = TAKE_LOADING;
    InterlockedIncrement(&g_takeN);
    SetEvent(g_loadEv);
    return &t;
}
inline DWORD WINAPI LoadThread(LPVOID)
{
    for (int next = 0; !g_quit;)
    {
        if (next >= g_takeN)
        {
            WaitForSingleObject(g_loadEv, INFINITE);
            continue;
        }
        Take& t = g_take[next++];
        wem::Sound s;
        const bool ok = wem::Load(t.source, s);
        EnterCriticalSection(&g_cs);
        if (ok)
        {
            t.pcm.swap(s.pcm);
            t.rate = s.rate;
        }
        t.state = ok ? TAKE_READY : TAKE_MISSING;
        for (Voice& v : g_v)
            if (v.on && !v.pcm && v.take == &t)
            {
                if (ok)
                    Ready(v, t);
                else
                    v.on = false;
            }
        LeaveCriticalSection(&g_cs);
        InterlockedIncrement(ok ? &g_takesLoaded : &g_takesMissing);
        SetEvent(g_ev);
    }
    return 0;
}

// Mixer thread: one block of 20 ms of everything that plays, with the partner's gain, pan and low-pass. False: nothing
// plays.
inline bool MixBlock(short* out)
{
    memset(g_mix, 0, sizeof(g_mix));
    bool any = false;
    EnterCriticalSection(&g_cs);
    for (int k = 0; k < VOX_VOICES; k++)
    {
        Voice& v = g_v[k];
        if (!v.on || !v.pcm) continue;
        any = true;
        for (int i = 0; i < VOX_BLOCK; i++)
        {
            int a = (int)v.pos;
            if (a >= v.len - 1)
            {
                v.on = false;
                break;
            }
            float fr = (float)(v.pos - a), s = v.pcm[a] + (v.pcm[a + 1] - v.pcm[a]) * fr;
            g_mix[i] += s * v.gain * v.fade;
            v.pos += v.step;
            if (v.fadeStep > 0.0f)
            {
                v.fade -= v.fadeStep;
                if (v.fade <= 0.0f)
                {
                    v.on = false;
                    break;
                }
            }
        }
    }
    LeaveCriticalSection(&g_cs);
    if (!any) return false;
    const float tg = g_tGain * g_gameSfx * g_volume, tp = g_tPan, tc = g_tCut;
    const float g0 = g_gain, p0 = g_pan;
    float alpha = 1.0f - expf(-6.2831853f * (g_cut + (tc - g_cut) * 0.5f) / (float)VOX_RATE);
    for (int i = 0; i < VOX_BLOCK; i++)
    {
        float t = (float)(i + 1) / (float)VOX_BLOCK;
        float g = g0 + (tg - g0) * t, p = p0 + (tp - p0) * t;
        if (p < -1.0f) p = -1.0f;
        if (p > 1.0f) p = 1.0f;
        float a = (p * 0.5f + 0.5f) * 1.5707963f; // Constant power
        g_lp1 += alpha * (g_mix[i] - g_lp1);
        g_lp2 += alpha * (g_lp1 - g_lp2); // Two one-pole stages: 12 dB per octave
        int l = (int)(g_lp2 * g * cosf(a)), r = (int)(g_lp2 * g * sinf(a));
        out[i * 2] = (short)(l < -32768 ? -32768 : (l > 32767 ? 32767 : l));
        out[i * 2 + 1] = (short)(r < -32768 ? -32768 : (r > 32767 ? 32767 : r));
    }
    g_gain = tg;
    g_pan = tp;
    g_cut = tc;
    return true;
}
inline DWORD WINAPI MixThread(LPVOID)
{
    while (!g_quit)
    {
        WaitForSingleObject(g_ev, 25);
        for (int b = 0; b < VOX_NBUF && !g_quit; b++)
        {
            WAVEHDR& h = g_hdr[b];
            if (h.dwUser && !(h.dwFlags & WHDR_DONE)) continue; // Still in the queue
            if (h.dwUser)
            {
                waveOutUnprepareHeader(g_wo, &h, sizeof(WAVEHDR));
                h.dwUser = 0;
            }
            if (!MixBlock(g_buf[b]))
            {
                g_lp1 = g_lp2 = 0.0f;
                break;
            } // Nothing plays: what is in the queue runs out
            memset(&h, 0, sizeof(WAVEHDR));
            h.lpData = (LPSTR)g_buf[b];
            h.dwBufferLength = VOX_BLOCK * 4;
            h.dwUser = 1;
            if (waveOutPrepareHeader(g_wo, &h, sizeof(WAVEHDR)) != MMSYSERR_NOERROR)
            {
                h.dwUser = 0;
                continue;
            }
            if (waveOutWrite(g_wo, &h, sizeof(WAVEHDR)) != MMSYSERR_NOERROR)
            {
                waveOutUnprepareHeader(g_wo, &h, sizeof(WAVEHDR));
                h.dwUser = 0;
            }
        }
    }
    return 0;
}

inline void Init(float volume)
{
    g_volume = volume;
    InitializeCriticalSection(&g_cs);
    memset(g_v, 0, sizeof(g_v));
    memset(g_hdr, 0, sizeof(g_hdr));
    g_ev = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    WAVEFORMATEX wf{};
    wf.wFormatTag = WAVE_FORMAT_PCM;
    wf.nChannels = 2;
    wf.nSamplesPerSec = VOX_RATE;
    wf.wBitsPerSample = 16;
    wf.nBlockAlign = 4;
    wf.nAvgBytesPerSec = VOX_RATE * 4;
    if (!g_ev || waveOutOpen(&g_wo, WAVE_MAPPER, &wf, (DWORD_PTR)g_ev, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR)
    {
        g_wo = nullptr;
        printf("[vox] !! no sound output for the partner's voice (waveOutOpen failed)\n");
        return;
    }
    g_loadEv = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    if (g_loadEv)
        if (HANDLE h = CreateThread(nullptr, 0, LoadThread, nullptr, 0, nullptr)) CloseHandle(h);
    g_thread = CreateThread(nullptr, 0, MixThread, nullptr, 0, nullptr);
    if (g_thread) SetThreadPriority(g_thread, THREAD_PRIORITY_ABOVE_NORMAL);
    g_ready = g_thread != nullptr;
    // How many of the campaign's takes this game has. They are looked up, not decoded.
    int have = 0, want = 0;
    for (int i = 0; i < kVoxSoundN; i++)
    {
        if (!kVoxSounds[i].campaign) continue;
        bool dup = false;
        for (int j = 0; j < i && !dup; j++)
            dup = kVoxSounds[j].campaign && kVoxSounds[j].source == kVoxSounds[i].source;
        if (dup) continue;
        want++;
        if (wem::Has(kVoxSounds[i].source)) have++;
    }
    if (have == want)
        printf(
            "[vox] the partner's voice (pain, grunts, screams, breaths) plays from her: %d/%d takes in your game, volume x%.2f (coop.ini vox_volume)\n",
            have, want, g_volume);
    else
        printf(
            "[vox] !! the partner's voice: only %d of its %d takes are in your game's DATA\\SOUND (the others stay silent)\n",
            have, want);
}

// Main loop: where the partner is now (gain, pan and cutoff from coopsfx::Spatial). The mixer eases to it across its
// next block.
inline void SetSpatial(float gain, float pan, float cutoff)
{
    g_tGain = gain;
    g_tPan = pan;
    g_tCut = cutoff;
}

// Main loop: the partner's game has started the take `node` for its playing id `pid`. Returns 0: played, 1: not a take
// of the bank, 2: this game doesn't have the take, 3: no sound output.
inline int Start(unsigned node, unsigned pid)
{
    if (!g_ready) return 3;
    const VoxSound* s = FindSound(node);
    if (!s)
    {
        g_unknown++;
        return 1;
    }
    const Take* t = GetTake(s->source);
    if (!t) return 2;
    float vr = s->volHi > s->volLo ? s->volLo + (s->volHi - s->volLo) * (float)rand() / (float)RAND_MAX : s->volLo;
    float pr =
        s->pitchHi > s->pitchLo ? s->pitchLo + (s->pitchHi - s->pitchLo) * (float)rand() / (float)RAND_MAX : s->pitchLo;
    float gain = powf(10.0f, (s->db + vr) / 20.0f);
    EnterCriticalSection(&g_cs);
    int k = -1;
    for (int i = 0; i < VOX_VOICES; i++)
        if (!g_v[i].on)
        {
            k = i;
            break;
        }
    if (k < 0)
    { // All are in use: the one that started first makes room
        k = 0;
        for (int i = 1; i < VOX_VOICES; i++)
            if (g_v[i].startMs - g_v[k].startMs > 0x80000000u) k = i;
        g_stolen++;
    }
    Voice& v = g_v[k];
    v.take = t;
    v.pcm = nullptr;
    v.len = 0;
    v.pos = 0.0;
    v.gain = gain;
    v.cents = s->pitch + pr;
    v.fade = 1.0f;
    v.fadeStep = 0.0f;
    v.pid = pid;
    v.startMs = GetTickCount();
    v.on = true;
    if (t->state == TAKE_READY)
        Ready(v, *t);
    else if (t->state == TAKE_MISSING)
        v.on = false;
    LeaveCriticalSection(&g_cs);
    g_played++;
    SetEvent(g_ev);
    return 0;
}
// Main loop: the partner's event `pid` has ended. A take with more than 150 ms to go was cut short there (a cough or a
// burn that stopped, a death) and fades out here over 80 ms. One that is nearly done plays to its end, because the
// message can come a little early: it may have been faster on its way than the one about the start.
inline void End(unsigned pid)
{
    if (!g_ready) return;
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < VOX_VOICES; i++)
    {
        Voice& v = g_v[i];
        if (!v.on || v.pid != pid || v.fadeStep != 0.0f) continue;
        if (!v.pcm)
        {
            v.on = false;
            continue;
        } // It was over before it was decoded
        double left = (v.len - 1 - v.pos) / v.step / VOX_RATE;
        if (left > 0.15)
        {
            v.fadeStep = 1.0f / (0.080f * VOX_RATE);
            g_ended++;
        }
    }
    LeaveCriticalSection(&g_cs);
}
// Main loop: fades out everything (the partner's body is gone, or the level changes)
inline void StopAll()
{
    if (!g_ready) return;
    EnterCriticalSection(&g_cs);
    for (Voice& v : g_v)
        if (v.on)
        {
            if (!v.pcm)
                v.on = false; // Still being decoded: it isn't played at all
            else if (v.fadeStep == 0.0f)
                v.fadeStep = 1.0f / (0.080f * VOX_RATE);
        }
    LeaveCriticalSection(&g_cs);
}
inline int Playing()
{
    int n = 0;
    for (int i = 0; i < VOX_VOICES; i++)
        if (g_v[i].on) n++;
    return n;
}
} // namespace coopvox
