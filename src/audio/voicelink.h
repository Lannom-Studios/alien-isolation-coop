#pragma once
// The voice chat between the two machines. Everything here runs in the main loop.
//
// This player's voice goes to the partner as it comes in (NK_VOICE): packets of 20 ms from mic.h, or Steam's recording
// with voice_mic = steam in coop.ini. The partner's voice is played by the game's own sound engine where it can
// (wwvoice.h), and by the mod's own mixer everywhere else (voice.h).
//
// The mixer places the voice at the partner's body: full within voice_near, falling with the distance after that,
// silent from voice_far on, panned to the side the partner is on, and with distance duller and with more of the room in
// it. In the lobby, while a level loads, or while the partner has no body here yet, the voice is played plain. The keys
// voice_near, voice_rolloff, voice_far, voice_volume and voice_muffle of coop.ini are read again whenever the file is
// saved, so they can be tuned while playing.
#include "partner/partner.h"
#include "npc/noise.h"
#include "audio/voice.h"
#include "audio/mic.h"
#include "audio/wwvoice.h"

enum : uint8_t
{
    VC_STEAM = 0,
    VC_OPUS = 1
};
#pragma pack(push, 1)
struct VoiceMsg
{
    NetHdr h;
    uint8_t codec, first, loud;
    uint16_t seq, bytes, level1000;
}; // The encoded voice follows. first: a talk begins with it. loud: how loud it is to the enemies (mic.h's Packet).
// seq: counts the packets that were sent
#pragma pack(pop)
static bool g_voiceSteam = false; // coop.ini voice_mic = steam: this player's voice comes from Steam's recording
static coopmic::VoiceIn g_voiceIn; // Turns the partner's packets back into sound
struct VoiceCurve
{
    float nearM, rolloff, farM, volume, muffle;
};
static volatile bool g_wvUse = false; // The partner's voice goes through the game's own sound engine now
static VoiceCurve g_voiceCurve = {2.0f, 1.0f, 30.0f, 1.0f, 0.8f};
static volatile long g_voiceSent = 0, g_voiceRecv = 0, g_voicePlayed = 0;
static DWORD g_voiceRecvMs = 0;
// At a distance of d metres: the gain of the direct voice, that of the room, and the low-pass (1 is clear). The direct
// voice falls off with the inverse of the distance: with voice_rolloff = 1 it has half its gain at twice voice_near.
static void VoiceGains(float d, float* dry, float* wet, float* lp)
{
    const VoiceCurve& c = g_voiceCurve;
    const float g = d <= c.nearM ? 1.0f : c.nearM / (c.nearM + c.rolloff * (d - c.nearM));
    const float fadeFrom = c.nearM + (c.farM - c.nearM) * 0.7f;
    float fade = 1.0f; // The last 30% of the way fades out smoothly
    if (d >= c.farM)
        fade = 0.0f;
    else if (d > fadeFrom)
    {
        const float t = (c.farM - d) / (c.farM - fadeFrom);
        fade = t * t * (3.0f - 2.0f * t);
    }
    *dry = c.volume * g * fade;
    *wet = c.volume * 0.15f * fade * (0.4f + 0.6f * sqrtf(g)); // The room's share grows with the distance
    float t = d <= c.nearM ? 0.0f : logf(d / c.nearM) / logf(c.farM / c.nearM);
    if (t > 1.0f) t = 1.0f;
    *lp = 1.0f - c.muffle * 0.75f * t;
}
// Reads the voice_* keys of coop.ini. always: logs them even if nothing has changed
static void VoiceCurveLoad(bool always)
{
    VoiceCurve c = {2.0f, 1.0f, 30.0f, 1.0f, 0.8f};
    wchar_t path[MAX_PATH * 2];
    FILE* f = nullptr;
    if (IniPath(path, MAX_PATH * 2) && _wfopen_s(&f, path, L"r") == 0 && f)
    {
        char line[256];
        while (fgets(line, sizeof(line), f))
        {
            char* k = line;
            while (*k == ' ' || *k == '\t') k++;
            if (*k == '#' || *k == ';') continue;
            char* eq = strchr(k, '=');
            if (!eq) continue;
            char* e = eq;
            while (e > k && (e[-1] == ' ' || e[-1] == '\t')) e--;
            *e = 0;
            const float v = (float)atof(eq + 1);
            if (!_stricmp(k, "voice_near"))
                c.nearM = v < 0.1f ? 0.1f : (v > 20.0f ? 20.0f : v);
            else if (!_stricmp(k, "voice_rolloff"))
                c.rolloff = v < 0.0f ? 0.0f : (v > 10.0f ? 10.0f : v);
            else if (!_stricmp(k, "voice_far"))
                c.farM = v < 2.0f ? 2.0f : (v > 200.0f ? 200.0f : v);
            else if (!_stricmp(k, "voice_volume"))
                c.volume = v < 0.0f ? 0.0f : (v > 4.0f ? 4.0f : v);
            else if (!_stricmp(k, "voice_muffle"))
                c.muffle = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
        }
        fclose(f);
    }
    if (c.farM < c.nearM + 1.0f) c.farM = c.nearM + 1.0f;
    const bool changed = memcmp(&c, &g_voiceCurve, sizeof(c)) != 0;
    g_voiceCurve = c;
    if (!always && !changed) return;
    if (c.rolloff > 0.0f)
        printf(
            "[voice] the partner's voice: full within %.1f m, half at %.1f m, a quarter at %.1f m, silent from %.0f m; volume %.2f, muffle %.2f (coop.ini voice_near / voice_rolloff / voice_far / voice_volume / voice_muffle: saved changes apply in game)\n",
            c.nearM, c.nearM + c.nearM / c.rolloff, c.nearM + 3.0f * c.nearM / c.rolloff, c.farM, c.volume, c.muffle);
    else
        printf("[voice] the partner's voice: no falloff up to %.0f m (voice_rolloff = 0); volume %.2f, muffle %.2f\n",
            c.farM, c.volume, c.muffle);
}
static void VoiceCurveWatch() // Reads them again when coop.ini has been saved, which is checked every 2 s
{
    static DWORD s_last = 0;
    static FILETIME s_mt = {};
    static bool s_first = true;
    const DWORD now = GetTickCount();
    if (!s_first && now - s_last < 2000) return;
    s_last = now;
    wchar_t path[MAX_PATH * 2];
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (!IniPath(path, MAX_PATH * 2) || !GetFileAttributesExW(path, GetFileExInfoStandard, &fa))
    {
        if (s_first)
        {
            s_first = false;
            VoiceCurveLoad(true);
        }
        return;
    }
    if (s_first || CompareFileTime(&fa.ftLastWriteTime, &s_mt) != 0)
    {
        s_mt = fa.ftLastWriteTime;
        VoiceCurveLoad(s_first);
        s_first = false;
    }
}
static void VoiceOnPacket(const unsigned char* p, int n) // A voice packet from the partner
{
    if (n < (int)sizeof(VoiceMsg)) return;
    VoiceMsg m;
    memcpy(&m, p, sizeof(m));
    const unsigned char* d = p + sizeof(VoiceMsg);
    if (!m.bytes || (int)sizeof(VoiceMsg) + m.bytes > n) return;
    const bool game = g_wvUse; // Into the game's own sound engine (wwvoice.h)
    static short pcm[24000];
    int got = 0;
    static_assert(
        coopmic::VoiceIn::MOST <= 24000 && WV_RATE == coopmic::RATE && coopvoice::MIX_RATE == coopmic::RATE / 2,
        "the rates VoiceIn gives");
    if (m.codec == VC_OPUS)
        got = g_voiceIn.Packet(game, m.seq, m.first != 0, d, m.bytes, pcm);
    else if (coopsteam::g_user)
        got = coopvoice::Decompress(d, m.bytes, pcm, sizeof(pcm), game ? WV_RATE : coopvoice::MIX_RATE);
    else
    {
        static bool s_said = false;
        if (!s_said)
        {
            s_said = true;
            printf(
                "[voice] the partner sends Steam's own voice packets (coop.ini voice_mic = steam there): this copy of the game can't play them\n");
        }
    }
    InterlockedIncrement(&g_voiceRecv);
    g_voiceRecvMs = GetTickCount();
    coopvoice::g_remoteLevel = m.level1000 / 1000.0f;
    NoiseSaid(NV_HER, m.loud);
    if (got <= 0) return;
    if (game)
    {
        WvPush(pcm, got);
        WvKeepPlaying();
    }
    else
        coopvoice::PushIncoming(pcm, got);
}
static bool g_voiceWith = false; // The other player is there to hear this one (set in VoiceLinkPump)
static void VoiceSend(uint8_t codec, bool first, const void* data, int bytes, float level, uint8_t loud)
{
    static uint16_t s_seq = 0;
    static unsigned char pk[sizeof(VoiceMsg) + 1400];
    if (bytes <= 0 || bytes > 1400 || !g_voiceWith) return;
    NoiseSaid(NV_ME, loud); // What the partner can hear, the enemies can
    VoiceMsg m;
    NetHeader(m.h, NK_VOICE);
    m.codec = codec;
    m.first = first;
    m.loud = loud;
    m.seq = ++s_seq;
    m.bytes = (uint16_t)bytes;
    m.level1000 = (uint16_t)(level < 1.0f ? level * 1000.0f : 1000.0f);
    memcpy(pk, &m, sizeof(m));
    memcpy(pk + sizeof(m), data, (size_t)bytes);
    const int len = (int)sizeof(m) + bytes;
    if (len > 1200 ? cooplink::SendReliable(pk, len) : cooplink::SendNow(pk, len))
        InterlockedIncrement(&g_voiceSent); // More than 1200 bytes, a burst of Steam's, can't be sent unreliably
}
#ifdef COOP_TEST
// For tests: this player says something that loud (Packet::loud in mic.h), in packets that are silent
extern "C" __declspec(dllexport) volatile long g_coopTestSay = 0;
static void VoiceTestSay(DWORD now)
{
    static const uint8_t kSilence[] = {0xF8, 0xFF, 0xFE}; // 20 ms of it, as Opus packs it
    static DWORD s_at = 0;
    static bool s_on = false;
    const long say = g_coopTestSay;
    if (say && now - s_at >= 20)
    {
        s_at = now;
        VoiceSend(VC_OPUS, !s_on, kSilence, sizeof(kSilence), 0.09f, (uint8_t)say);
    }
    s_on = say != 0;
}
#endif
static void VoiceStatsLine() // Every 30 s, in the lobby too
{
    if (g_voiceSent || g_voiceRecv || cooplink::HasPeer() || coopmic::g_isOpen)
    {
        char mic[160] = "";
        if (const coopmic::Chain* c = coopmic::g_chain)
            sprintf_s(mic, ", %ld talks, %.0f dBFS brought up by %.0f dB, %ld packets too late, %ld too many",
                (long)c->talks, (double)c->levelDb, (double)c->gainDb, (long)coopmic::g_stale, (long)coopmic::g_full);
        printf(
            "[voice] your microphone: %s%s | %ld packets sent | the partner's: %ld came, %ld lost on the way (%ld of them rebuilt), %ld too late | %ld pieces through our mixer\n",
            coopvoice::MicCode(), mic, (long)g_voiceSent, (long)g_voiceRecv, g_voiceIn.lost, g_voiceIn.rebuilt,
            g_voiceIn.late, (long)g_voicePlayed);
    }
    if (g_wvPushed || g_wvPosts)
        printf(
            "[voice]   through the game's sound engine (%s%s): %ld packets, its sound posted %ld times (%ld failed), stopped %ld, ended %ld, restarted %ld | fills %ld (%ld short, %ld caught up), formats %ld, the game's own %ld\n",
            kWvWay[g_wvWay < 0 || g_wvWay > WVS_MIXER ? WVS_MIXER : g_wvWay],
            g_wvHeard ? ", playing in this level" : "", (long)g_wvPushed, (long)g_wvPosts, (long)g_wvPostFails,
            (long)g_wvStops, (long)g_wvEnded, (long)g_wvRestarts, (long)g_wvFills, (long)g_wvUnder, (long)g_wvSkips,
            (long)g_wvFormats, (long)g_wvOthers);
}
// In every pass: this player's voice out, the partner's in. link: both are in the same level
static void VoiceLinkPump(bool link)
{
    static bool s_init = false;
    if (!s_init)
    {
        s_init = true;
        coopvoice::InitPlayback();
    }
    VoiceCurveWatch();
    if (!cooplink::HasPeer()) g_voiceIn.on = false; // Whoever comes next counts their packets from the start
    { // The game's own sound engine plays it once the partner's body and the bank are there (wwvoice.h)
        const bool use = link && WvReady();
        g_wvGain = g_voiceCurve.volume * (wwbank::g_npcBus ? 1.0f : WV_LEVEL);
        if (use != g_wvUse)
        {
            g_wvUse = use;
            printf(
                use ? "[voice] the partner's voice now plays from her head in the game's own sound world (its falloff, walls, doors, vents, rooms)\n"
                    : "[voice] the partner's voice plays through our own mixer (%s)\n",
                !g_wvMode              ? "coop.ini voice_engine = 0"
                : !link                ? "not in the same level"
                : g_wvWay >= WVS_MIXER ? "the game's sound engine didn't play it in this level: the lines above say why"
                                       : "her body or the bank isn't in yet");
        }
        WvIdle();
    }
    const DWORD now = GetTickCount();
    {
        // The microphone is open with the other player, and in a lobby's menu to try it out. A link that drops for a
        // moment doesn't close it.
        //
        // Steam's link keeps the partner's address after they have left. So with Steam both also have to be in the same
        // level, or in a lobby together. Otherwise the voice would go on to somebody who has left.
        const bool lobby = cooplobby::g_st == cooplobby::St::In;
        g_voiceWith = cooplink::HasPeer() && (cooplink::g_cloud || link || (lobby && cooplobby::PartnerId()));
        static DWORD s_want = 0;
        const bool want = g_voiceWith || (lobby && !LocalPlayer());
        if (want) s_want = now | 1;
        static long s_hits = 0;
        const long hits = coopvoice::g_keyHits;
        if (hits != s_hits)
        {
            // The microphone's key was pressed. In a lobby it also works while the connection to the partner is silent,
            // because the lobby lasts through the levels. Two short notes tell the player what the key did.
            const bool turn = (want || lobby) && ((hits - s_hits) & 1);
            s_hits = hits;
            if (turn)
            {
                coopvoice::SetMicOn(!coopvoice::MicOn());
                PlaySoundA(reinterpret_cast<const char*>(&coopvoice::KeyTone(coopvoice::MicOn())), nullptr,
                    SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
            }
        }
        const bool open = coopvoice::MicOn() && s_want && MsAge(s_want, now) < 10000;
#ifdef COOP_TEST
        VoiceTestSay(now);
#endif
        if (g_voiceSteam)
        {
            static unsigned char vbuf[2048];
            float level = 0.0f;
            coopvoice::Record(open);
            const int vb = coopvoice::Capture(vbuf, sizeof(vbuf), &level);
            if (vb > 0)
            {
                const bool talk = level > 0.02f;
                if (talk) g_mpMeTalkMs = now;
                VoiceSend(VC_STEAM, false, vbuf, vb, level, talk ? coopmic::Chain::TALK : 0);
            }
        }
        else
        {
            coopmic::MicWant(open);
            coopmic::Packet k;
            while (coopmic::Take(&k))
                if (open)
                {
                    if (k.level > coopmic::HEARD) g_mpMeTalkMs = now;
                    VoiceSend(VC_OPUS, k.first, k.data, k.bytes, k.level, k.loud);
                }
        }
    }
    if (now - g_voiceRecvMs < 300 && coopvoice::g_remoteLevel > coopmic::HEARD) g_mpPartnerTalkMs = now;
    // The mixer: the partner's voice waits for a cushion first, then each pass plays what has come in.
    if (coopvoice::g_jlen == 0 && coopvoice::PlaybackIdle()) coopvoice::g_jprimed = false;
    // The end of a talk is played after 150 ms without a packet: it doesn't wait for the next talk
    if (!coopvoice::g_jprimed && (coopvoice::g_jlen >= coopvoice::MIX_RATE / 1000 * coopvoice::CUSHION_MS ||
                                     (coopvoice::g_jlen > 0 && now - g_voiceRecvMs > 150)))
        coopvoice::g_jprimed = true;
    if (!coopvoice::g_jprimed || coopvoice::g_jlen <= 0) return;
    const uintptr_t me = LocalPlayer(), her = g_copy[COPY_PARTNER].chr;
    float m4[16], hp[3];
    bool pos = false;
    if (me && her && SafeCopy(me + 0x400, m4, sizeof(m4)) && SafeCopy(her + OFF_CHR_POS, hp, sizeof(hp))) pos = true;
    static float sDry = -1.0f, sWet = 0.0f, sLp = 1.0f, sPan = 0.0f;
    if (!pos)
    { // The lobby, a level that is loading, or no body for the partner yet: plain
        coopvoice::Play(coopvoice::g_jfifo, coopvoice::g_jlen, g_voiceCurve.volume, 0.0f, 1.0f);
        InterlockedIncrement(&g_voicePlayed);
        coopvoice::g_jlen = 0;
        sDry = -1.0f;
        return;
    }
    const float dx = hp[0] - m4[12], dy = hp[1] - m4[13], dz = hp[2] - m4[14], d = sqrtf(dx * dx + dy * dy + dz * dz);
    // The partner's direction along this player's right, which is the first row of the player's transform
    const float pan = (dx * m4[0] + dy * m4[1] + dz * m4[2]) / (d + 0.001f);
    float dry = 1.0f, wet = 0.15f, lp = 1.0f;
    VoiceGains(d, &dry, &wet, &lp);
    if (sDry < 0.0f)
    {
        sDry = dry;
        sWet = wet;
        sLp = lp;
        sPan = pan;
    } // The first chunk begins with these values
    sDry += (dry - sDry) * 0.3f;
    sWet += (wet - sWet) * 0.3f;
    sLp += (lp - sLp) * 0.3f;
    sPan += (pan - sPan) * 0.3f;
    if (sDry + sWet > 0.001f)
    { // Otherwise it is out of earshot and dropped
        coopvoice::Reverb(coopvoice::g_jfifo, coopvoice::g_jlen, 0.4f, sDry, sWet);
        coopvoice::Play(coopvoice::g_jfifo, coopvoice::g_jlen, 1.0f, sPan, sLp);
        InterlockedIncrement(&g_voicePlayed);
    }
    coopvoice::g_jlen = 0;
}
