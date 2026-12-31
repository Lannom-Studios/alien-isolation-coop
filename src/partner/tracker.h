#pragma once
// The partner's motion tracker, heard from the partner's body.
//
// The engine plays two sounds for a tracker: a blip for each sweep that sees movement (posted at VA 0x8467D0) and an
// alert for an object in range (VA 0x824BA0). Both go through one helper for UI sounds. They are authored in 2D, so
// Wwise can't place them. sfx.h makes the two sounds from the game's own takes and plays them from where the partner's
// body stands.
//
// Each of the two names is used in only one place in the game, so the pointer to the name tells which sound it is. The
// hook only counts them, on any of the game's threads. The main loop sends each change and plays the partner's.
//
// relay_tracker = 0 in coop.ini on either machine turns this off for both. tracker_volume scales the sounds: 1 is the
// game's own level, as loud as this player's own tracker at arm's length. In the echo test this player's own come from
// the partner's body.
#include "audio/sfx.h"
#include "partner/partner.h"

// VA 0x810C90: the helper for UI sounds, (const char* name, sound object) ret 8. ECX isn't read
#define RVA_UI_SOUND 0x410C90
#define RVA_STR_TRK_BLIP 0xF002A4 // VA 0x13002A4 "Play_Motion_Tracker_Blip"
#define RVA_STR_TRK_NEAR 0xEFC9B4 // VA 0x12FC9B4 "Play_Motiontracker_ObjectInRange"
#pragma pack(push, 1)
struct SfxMsg
{
    NetHdr h;
    uint8_t what, n;
    uint16_t pad;
}; // what: 0 the blip, 1 "object in range". n: how many since the last message
#pragma pack(pop)
typedef void(__fastcall* tUiSound)(void* ecx, void* edx, const char* name, void* obj);
static tUiSound oUiSound = nullptr;
static uintptr_t g_trkStrBlip = 0, g_trkStrNear = 0;
static volatile long g_trkBlips = 0, g_trkNears = 0; // This player's, counted by the hook
static volatile long g_trkSent = 0, g_trkRecv = 0, g_trkPlayed = 0, g_trkFar = 0, g_trkNoVoice = 0, g_trkNoBody = 0;
static void __fastcall hUiSound(void* ecx, void* edx, const char* name, void* obj)
{
    const uintptr_t n = reinterpret_cast<uintptr_t>(name);
    if (n && n == g_trkStrBlip)
        InterlockedIncrement(&g_trkBlips);
    else if (n && n == g_trkStrNear)
        InterlockedIncrement(&g_trkNears);
    oUiSound(ecx, edx, name, obj);
}
static bool InstallTrackerHook(GameBase base, float volume)
{
    static const unsigned char a[] = {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x81, 0xEC},
                               b[] = {0xDC, 0x00, 0x00, 0x00, 0x8B, 0x4D, 0x08, 0x8B}; // The code at +0 and at +8
    char s1[25] = "", s2[33] = ""; // Both names have to be in place, or the hook would count nothing
    if (!SafeCopy(base + RVA_STR_TRK_BLIP, s1, 24) || strcmp(s1, "Play_Motion_Tracker_Blip") ||
        !SafeCopy(base + RVA_STR_TRK_NEAR, s2, 32) || strcmp(s2, "Play_Motiontracker_ObjectInRange"))
        return false;
    g_trkStrBlip = base + RVA_STR_TRK_BLIP;
    g_trkStrNear = base + RVA_STR_TRK_NEAR;
    coopsfx::Init(volume);
    LPVOID f = reinterpret_cast<LPVOID>(base + RVA_UI_SOUND);
    return BytesAt((uintptr_t)f, a, 8) && BytesAt((uintptr_t)f + 8, b, 8) &&
           MH_CreateHook(f, &hUiSound, reinterpret_cast<LPVOID*>(&oUiSound)) == MH_OK && MH_EnableHook(f) == MH_OK;
}
static void TrackerPlay(int what) // Main loop: one of the partner's tracker sounds, from the partner's body
{
    InterlockedIncrement(&g_trkRecv);
    const uintptr_t her = g_partnerChr, pl = LocalPlayer();
    float hp[3], t[16];
    if (!her || !pl || !SafeCopy(her + OFF_CHR_POS, hp, 12) || !SafeCopy(pl + 0x400, t, sizeof(t)))
    {
        InterlockedIncrement(&g_trkNoBody);
        return;
    }
    const float me[3] = {t[12], t[13], t[14]}, rt[3] = {t[0], t[1], t[2]},
                fw[3] = {t[8], t[9], t[10]}; // This player's transform: its rows are right, up, forward and position
    float gain = 0, pan = 0, cut = 0, dist = 0;
    coopsfx::Spatial(hp, me, rt, fw, gain, pan, cut, dist);
    const bool ok = gain > 0.001f && coopsfx::Play(what, gain, pan, cut);
    InterlockedIncrement(ok ? &g_trkPlayed : gain <= 0.001f ? &g_trkFar : &g_trkNoVoice);
    static int s_said = 0;
    if (s_said < 6)
    {
        s_said++;
        printf("[trk] her tracker: %s %s -- %.1f m away, gain %.2f, pan %+.2f, muffle %.1f kHz\n",
            what ? "OBJECT IN RANGE" : "a blip",
            ok               ? "played from her body"
            : gain <= 0.001f ? "out of earshot"
                             : "NOT played (its takes missing, or no free voice)",
            dist, gain, pan, cut / 1000.0f);
    }
}
static void TrackerOnPacket(const unsigned char* p, int n)
{
    if (n < (int)sizeof(SfxMsg))
    {
        InterlockedIncrement(&g_netShort);
        return;
    }
    if (g_echoOn || !TrkOn()) return; // The echo test plays only this machine's own
    SfxMsg m;
    memcpy(&m, p, sizeof(m));
    if (m.what < 2) TrackerPlay(m.what); // Once for each message, not n times: after a stall they would come in a burst
}
struct TrkEcho
{
    DWORD due;
    uint8_t what;
};
static TrkEcho g_trkEcho[32];
static unsigned g_trkEchoHead = 0, g_trkEchoTail = 0;
static void TrackerPump(bool link) // Main loop, every pass
{
    static long s_b = 0, s_n = 0;
    static bool s_init = false;
    const long b = g_trkBlips, nn = g_trkNears;
    if (!s_init)
    {
        s_init = true;
        s_b = b;
        s_n = nn;
    }
    for (int what = 0; what < 2; what++)
    {
        const long d = (what ? nn : b) - (what ? s_n : s_b);
        if (d <= 0 || !TrkOn()) continue;
        if (g_echoOn)
        {
            if (g_trkEchoHead - g_trkEchoTail < 32)
            {
                TrkEcho& e = g_trkEcho[g_trkEchoHead % 32];
                e.due = GetTickCount() + g_echoDelayMs;
                e.what = (uint8_t)what;
                g_trkEchoHead++;
            }
        }
        else if (link)
        {
            SfxMsg m;
            memset(&m, 0, sizeof(m));
            NetHeader(m.h, NK_SFX);
            m.what = (uint8_t)what;
            m.n = (uint8_t)(d > 255 ? 255 : d);
            if (cooplink::SendNow(&m, sizeof(m))) InterlockedIncrement(&g_trkSent);
        }
        static int s_said = 0;
        if (s_said < 3)
        {
            s_said++;
            printf("[trk] your tracker: %s -> %s\n", what ? "OBJECT IN RANGE" : "a blip",
                g_echoOn ? "her body plays it here, the echo's delay later"
                : link   ? "sent: the partner hears it from you"
                         : "not sent (no partner in your level)");
        }
    }
    s_b = b;
    s_n = nn;
    const DWORD now = GetTickCount();
    while (g_trkEchoTail != g_trkEchoHead && (int32_t)(now - g_trkEcho[g_trkEchoTail % 32].due) >= 0)
    {
        TrackerPlay(g_trkEcho[g_trkEchoTail % 32].what);
        g_trkEchoTail++;
    }
}
static void TrackerStatsLine() // Every 30 s
{
    if (!(g_trkBlips | g_trkNears | g_trkRecv)) return;
    printf(
        "[trk] your tracker: %ld blips, %ld in range (%ld sent) | the partner's: %ld heard, %ld played from her body, %ld out of earshot, %ld no free voice, %ld no body here | takes %d/%d\n",
        (long)g_trkBlips, (long)g_trkNears, (long)g_trkSent, (long)g_trkRecv, (long)g_trkPlayed, (long)g_trkFar,
        (long)g_trkNoVoice, (long)g_trkNoBody, coopsfx::g_loaded, (int)coopsfx::TAKES);
}
