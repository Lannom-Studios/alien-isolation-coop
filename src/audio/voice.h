#pragma once
// What the parts of the voice chat share:
//
// * What is known of this player's microphone, for the menu's pages (menu.h) and the log. The microphone itself is in
//   mic.h.
// * The mod's own mixer. It plays the partner's voice through Windows (waveOut) in the lobby, and wherever the game's
//   sound engine can't play it (wwvoice.h). It has a jitter buffer, volume, panning, a low-pass and a small reverb,
//   which voicelink.h sets by where the partner is.
// * Steam's voice functions, for voice_mic = steam in coop.ini. They need the Steam version of the game on both sides.
#include "net/net_steam.h"
#include <cmath>
#include <mmsystem.h>

namespace coopvoice
{
enum
{
    MIX_RATE = 24000
}; // The mixer's rate, which the reverb's delays are made for
enum
{
    CUSHION_MS = 140
}; // How much of a talk has to be in before it plays, here and in wwvoice.h. With 100 it broke off about once a minute
inline float g_remoteLevel = 0.0f; // How loud the partner's voice was sent (RMS)

// ---- what is known of this player's microphone, and what the lobby says about it (menu.h) ----
// Its states: nothing heard yet, heard, only silence for a while, there is none, blocked by Windows' privacy settings,
// and it doesn't open.
enum Mic
{
    MIC_WAIT,
    MIC_WORKS,
    MIC_SILENT,
    MIC_MISSING,
    MIC_BLOCKED,
    MIC_BROKEN
};
inline volatile int g_mic = MIC_WAIT;
inline volatile bool g_micOn = true; // The player's own switch
inline volatile bool g_hear = true; // The enemies hear both players' voices in the games that this player hosts
// coop\coop_mic.txt keeps the two switches for the next start: a line "on" or "off" for each
inline wchar_t g_micFile[MAX_PATH * 2] = L"";
inline char g_micNames[2][200] = {};
// Which of the two is the microphone's name in Windows (UTF-8, empty if it isn't known)
inline volatile long g_micName = 0;
inline bool MicOn()
{
    return g_micOn;
}
// At the start: the switches as the player left them. on: how the microphone's is if it was never touched
inline void MicFile(const wchar_t* file, bool on)
{
    wcsncpy_s(g_micFile, file, _TRUNCATE);
    g_micOn = on;
    g_hear = true;
    FILE* f = nullptr;
    char v[8] = "";
    if (!_wfopen_s(&f, g_micFile, L"r") && f)
    {
        if (fgets(v, sizeof(v), f)) g_micOn = _strnicmp(v, "off", 3) != 0;
        if (fgets(v, sizeof(v), f)) g_hear = _strnicmp(v, "off", 3) != 0;
        fclose(f);
    }
}
inline void MicKeep() // Writes the switches to the file
{
    FILE* f = nullptr;
    if (!g_micFile[0]) return;
    if (!_wfopen_s(&f, g_micFile, L"w") && f)
    {
        fprintf(f, "%s\n%s\n", g_micOn ? "on" : "off", g_hear ? "on" : "off");
        fclose(f);
    }
    else
        printf("[voice] !! that can't be kept for the next start (coop\\coop_mic.txt can't be written)\n");
}
inline void SetMicOn(bool on)
{
    if (g_micOn == on) return;
    g_micOn = on;
    printf("[voice] your microphone is %s\n", on ? "on" : "off");
    MicKeep();
}
inline void SetHear(bool on)
{
    if (g_hear == on) return;
    g_hear = on;
    printf("[voice] in the games you host, the enemies %s your voices\n", on ? "hear" : "don't hear");
    MicKeep();
}
// The key that switches the microphone, in the menu and in the game (coop.ini voice_key). menu.h counts how often it is
// pressed, voicelink.h acts on it.
inline int g_key = 'M';
inline char g_keyName[8] = "M";
inline volatile long g_keyHits = 0;
// A letter, a digit from 1 to 9, one of the 12 function keys, or "none". False if it is something else: the key stays
// as it is
inline bool SetKey(const char* v)
{
    char t[8] = "", f[16];
    strncpy_s(t, v, _TRUNCATE);
    for (char& c : t) c = (char)toupper((unsigned char)c);
    int n = t[0] == 'F' ? atoi(t + 1) : 0;
    sprintf_s(f, "F%d", n);
    if (strcmp(f, t)) n = 0;
    if (!strcmp(t, "NONE") || !strcmp(t, "OFF") || !strcmp(t, "0"))
    {
        g_key = 0;
        g_keyName[0] = 0;
        return true;
    }
    const int k = n >= 1 && n <= 12                                                         ? VK_F1 + n - 1
                  : !t[1] && ((t[0] >= 'A' && t[0] <= 'Z') || (t[0] >= '1' && t[0] <= '9')) ? t[0]
                                                                                            : 0;
    if (!k) return false;
    g_key = k;
    strcpy_s(g_keyName, t);
    return true;
}
struct Tone
{
    char riff[4];
    uint32_t size;
    char wave[8];
    uint32_t fmt;
    uint16_t tag, ch;
    uint32_t rate, avg;
    uint16_t align, bits;
    char data[4];
    uint32_t bytes;
    short pcm[3360];
}; // 140 ms, as a WAV file
// Two short notes: rising when it is on, falling when it is off. In a level nothing else tells the player
inline const Tone& KeyTone(bool on)
{
    static Tone s[2];
    Tone& w = s[on];
    if (w.size) return w;
    enum
    {
        N = 3360,
        HALF = N / 2
    };
    memcpy(w.riff, "RIFF", 4);
    memcpy(w.wave, "WAVEfmt ", 8);
    memcpy(w.data, "data", 4);
    w.fmt = 16;
    w.tag = w.ch = 1;
    w.rate = MIX_RATE;
    w.avg = MIX_RATE * 2;
    w.align = 2;
    w.bits = 16;
    w.bytes = sizeof(w.pcm);
    for (int i = 0; i < N; i++)
    {
        const int k = i % HALF;
        const float hz = (i < HALF) == on ? 620.0f : 930.0f, edge = (float)(k < 120          ? k
                                                                            : HALF - k < 480 ? HALF - k
                                                                                             : 480) /
                                                                    (k < 120 ? 120.0f : 480.0f);
        w.pcm[i] = (short)(3300.0f * edge * sinf(6.2831853f * hz * k / MIX_RATE));
    }
    w.size = sizeof(w) - 8;
    return w;
}
// The microphone's thread fills the name that isn't in use and then switches to it, because the main loop may be
// reading the other one
inline void SetMicName(const wchar_t* w)
{
    wchar_t s[64];
    wcsncpy_s(s, w, _TRUNCATE);
    char* o = g_micNames[g_micName ^ 1];
    if (WideCharToMultiByte(CP_UTF8, 0, s, -1, o, sizeof(g_micNames[0]), nullptr, nullptr) <= 0) o[0] = 0;
    MemoryBarrier();
    g_micName = g_micName ^ 1;
}
inline const char* MicName()
{
    return g_micNames[g_micName & 1];
}
inline const char* MicCode() // For the other player's page: at most 7 letters (lobby.h's RoomSay)
{
    static const char* const c[] = {"wait", "ok", "silent", "none", "blocked", "broken"};
    return g_micOn ? c[g_mic] : "off";
}
// The line under the menu about the Microphone row (%s: the microphone's name). hear: the enemies hear it too
inline const char* MicText(bool on, int mic, bool hear)
{
    if (on && mic == MIC_WORKS && hear) return "%s works: your friend and the enemies hear you.";
    static const char* const t[] = {"%s: say something to see if it works.", "%s works: your friend can hear you.",
        "Only silence comes from %s. Is it muted, or the wrong one?",
        "Windows finds no microphone. Plug one in, or turn it on in Windows' sound settings.",
        "Windows blocks it. Under Settings, Privacy, Microphone, allow desktop apps to use it.",
        "Windows can't open it. Another program may have it to itself."};
    return on ? t[mic] : "Your friend can't hear you.";
}
inline const char* MicProblem() // One row of the lobby's status, empty if there is nothing to fix
{
    static const char* const t[] = {"", "", "Your microphone is silent.", "No microphone was found.",
        "Windows blocks your microphone.", "Your microphone doesn't open."};
    return g_micOn ? t[g_mic] : "";
}

// ---- Steam's voice functions (coop.ini voice_mic = steam) ----
inline bool g_recording = false;
inline long g_capFrames = 0;
inline DWORD g_recordMs = 0;
inline void Record(bool on)
{
    if (!coopsteam::g_user || g_recording == on) return;
    if (on)
        coopsteam::g_user->StartVoiceRecording();
    else
        coopsteam::g_user->StopVoiceRecording();
    g_recording = on;
    g_recordMs = GetTickCount();
    printf("[voice] Steam's recording %s\n", on ? "started" : "stopped");
}
// What Steam has recorded, in its own packed form. Returns the number of bytes, 0 if there is nothing. level: how loud
// it is (RMS).
inline int Capture(unsigned char* out, int cap, float* level)
{
    unsigned int avail = 0, n = 0, bytes = 0;
    static short pcm[16000];
    *level = 0.0f;
    if (!coopsteam::g_user || !g_recording) return 0;
    if (coopsteam::g_user->GetAvailableVoice(&avail) != k_EVoiceResultOK || !avail ||
        coopsteam::g_user->GetVoice(true, out, (uint32)cap, &n) != k_EVoiceResultOK || !n)
    {
        if (g_mic == MIC_WAIT && GetTickCount() - g_recordMs > 8000) g_mic = MIC_SILENT;
        return 0;
    }
    g_capFrames++;
    g_mic = MIC_WORKS;
    if (coopsteam::g_user->DecompressVoice(out, n, pcm, sizeof(pcm), &bytes, MIX_RATE) == k_EVoiceResultOK &&
        bytes >= 2)
    {
        double s = 0;
        for (unsigned i = 0; i < bytes / 2; i++) s += (double)pcm[i] * pcm[i];
        *level = (float)(sqrt(s / (bytes / 2)) / 32768.0);
    }
    return (int)n;
}
// Unpacks one of Steam's packets into 16-bit samples at the given rate. Returns the number of samples, 0 if it fails.
inline int Decompress(const unsigned char* in, int bytes, short* out, int outBytes, int rate)
{
    unsigned int got = 0;
    if (!coopsteam::g_user || bytes <= 0) return 0;
    return coopsteam::g_user->DecompressVoice(in, (uint32)bytes, out, (uint32)outBytes, &got, (uint32)rate) ==
                   k_EVoiceResultOK
               ? (int)(got / 2)
               : 0;
}

// ---- playback through waveOut ----
inline HWAVEOUT g_wo = nullptr;
// Buffers for waveOut. Each pass of the main loop takes one, and a stall of the link is followed by many short ones.
#define VOICE_NBUF 48
#define VOICE_BUFBYTES 32000 // 333 ms of 16-bit stereo
inline WAVEHDR g_hdr[VOICE_NBUF];
inline char g_pbuf[VOICE_NBUF][VOICE_BUFBYTES];
inline int g_nextBuf = 0;

inline void InitPlayback()
{
    WAVEFORMATEX wf{};
    wf.wFormatTag = WAVE_FORMAT_PCM;
    wf.nChannels = 2; // Stereo, for the panning
    wf.nSamplesPerSec = MIX_RATE;
    wf.wBitsPerSample = 16;
    wf.nBlockAlign = 4;
    wf.nAvgBytesPerSec = MIX_RATE * 4;
    if (waveOutOpen(&g_wo, WAVE_MAPPER, &wf, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR)
    {
        g_wo = nullptr;
        printf("[voice] waveOutOpen FAILED\n");
        return;
    }
    for (int i = 0; i < VOICE_NBUF; i++)
    {
        memset(&g_hdr[i], 0, sizeof(WAVEHDR));
        g_hdr[i].dwFlags = WHDR_DONE;
    }
    printf("[voice] playback opened (%d Hz stereo)\n", (int)MIX_RATE);
}

inline float g_lpState = 0.0f; // The state of the one-pole low-pass, carried from one chunk to the next

// pan: -1 is left, +1 is right. volume: a factor for the samples. lpAlpha: 1 is clear, less is duller.
inline void Play(const short* pcm, int samples, float volume, float pan, float lpAlpha)
{
    if (!g_wo || samples <= 0 || volume <= 0.001f) return;
    for (; samples > VOICE_BUFBYTES / 4; pcm += VOICE_BUFBYTES / 4, samples -= VOICE_BUFBYTES / 4)
        Play(pcm, VOICE_BUFBYTES / 4, volume, pan, lpAlpha);
    const int outBytes = samples * 4;
    int b = -1;
    for (int k = 0; k < VOICE_NBUF; k++)
    {
        int idx = (g_nextBuf + k) % VOICE_NBUF;
        if (g_hdr[idx].dwFlags & WHDR_DONE)
        {
            b = idx;
            break;
        }
    }
    if (b < 0) return; // All buffers are in use: this chunk is dropped
    g_nextBuf = (b + 1) % VOICE_NBUF;
    if (g_hdr[b].dwUser) waveOutUnprepareHeader(g_wo, &g_hdr[b], sizeof(WAVEHDR));
    if (pan < -1) pan = -1;
    if (pan > 1) pan = 1;
    if (lpAlpha < 0.05f) lpAlpha = 0.05f;
    if (lpAlpha > 1) lpAlpha = 1;
    float a = (pan * 0.5f + 0.5f) * 1.5707963f; // 0 to pi/2
    float lg = cosf(a) * volume, rg = sinf(a) * volume; // Left and right, at constant power
    short* dst = (short*)g_pbuf[b];
    for (int i = 0; i < samples; i++)
    {
        g_lpState += lpAlpha * ((float)pcm[i] - g_lpState);
        int l = (int)(g_lpState * lg), r = (int)(g_lpState * rg);
        dst[i * 2] = (short)(l < -32768 ? -32768 : (l > 32767 ? 32767 : l));
        dst[i * 2 + 1] = (short)(r < -32768 ? -32768 : (r > 32767 ? 32767 : r));
    }
    memset(&g_hdr[b], 0, sizeof(WAVEHDR));
    g_hdr[b].lpData = g_pbuf[b];
    g_hdr[b].dwBufferLength = (DWORD)outBytes;
    g_hdr[b].dwUser = 1;
    bool in = waveOutPrepareHeader(g_wo, &g_hdr[b], sizeof(WAVEHDR)) == MMSYSERR_NOERROR;
    if (in && waveOutWrite(g_wo, &g_hdr[b], sizeof(WAVEHDR)) != MMSYSERR_NOERROR)
    {
        waveOutUnprepareHeader(g_wo, &g_hdr[b], sizeof(WAVEHDR));
        in = false;
    }
    if (!in)
    { // The output is gone: nothing else would ever mark this buffer as done
        g_hdr[b].dwUser = 0;
        g_hdr[b].dwFlags = WHDR_DONE;
    }
}

// ---- a small reverb after Freeverb: 4 comb and 2 allpass filters, for mono samples, in place ----
// roomSize, 0 to 1, sets the length of the decay. dry and wet are the gains of the direct voice and of the room. They
// are separate because with distance the direct voice falls off faster than the room: that is what tells the ear "far
// away".
inline float g_cbuf[4][800];
inline int g_cpos[4];
inline float g_abuf[2][340];
inline int g_apos[2];
inline void Reverb(short* pcm, int n, float roomSize, float dry, float wet)
{
    static const int clen[4] = {607, 646, 695, 738}; // The delays of the comb filters, in samples at 24 kHz
    static const int alen[2] = {302, 240}; // The delays of the allpass filters
    float fb = 0.70f + 0.22f * roomSize; // The feedback of the comb filters, for the decay. It has to stay below 1
    for (int i = 0; i < n; i++)
    {
        float in = (float)pcm[i];
        float sum = 0;
        for (int c = 0; c < 4; c++)
        {
            float y = g_cbuf[c][g_cpos[c]];
            g_cbuf[c][g_cpos[c]] = in + y * fb;
            if (++g_cpos[c] >= clen[c]) g_cpos[c] = 0;
            sum += y;
        }
        sum *= 0.25f;
        for (int a = 0; a < 2; a++)
        {
            float bv = g_abuf[a][g_apos[a]];
            float y = -sum + bv;
            g_abuf[a][g_apos[a]] = sum + bv * 0.5f;
            if (++g_apos[a] >= alen[a]) g_apos[a] = 0;
            sum = y;
        }
        float o = in * dry + sum * wet;
        int s = (int)o;
        pcm[i] = (short)(s < -32768 ? -32768 : (s > 32767 ? 32767 : s));
    }
}

// ---- the jitter buffer: the partner's voice, until it is played ----
inline short g_jfifo[48000]; // Samples at MIX_RATE, 2 s at most
inline int g_jlen = 0;
inline bool g_jprimed = false; // The cushion (CUSHION_MS) has come in

inline bool PlaybackIdle() // Whether waveOut has played everything it was given
{
    for (int i = 0; i < VOICE_NBUF; i++)
        if (g_hdr[i].dwUser && !(g_hdr[i].dwFlags & WHDR_DONE)) return false;
    return true;
}

inline void PushIncoming(const short* pcm, int n) // Main loop: the partner's voice, decoded, at MIX_RATE
{
    if (n <= 0 || n > 48000) return;
    if (g_jlen + n > 48000)
    {
        const int drop = g_jlen + n - 48000;
        memmove(g_jfifo, g_jfifo + drop, (size_t)(g_jlen - drop) * 2);
        g_jlen -= drop;
    }
    memcpy(g_jfifo + g_jlen, pcm, (size_t)n * 2);
    g_jlen += n;
}
} // namespace coopvoice
