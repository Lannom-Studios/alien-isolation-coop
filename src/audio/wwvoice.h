#pragma once
// The partner's voice in the game's own sound engine. It plays as a sound of the game's Wwise from the head of the
// partner's body, as an NPC's line would. So the game gives it the falloff and EQ of the NPC dialogue, the walls, doors
// and vents in between, and each room's reverb.
//
// The sound is in COOP_VOICE.BNK (wwbank.h), which is loaded once a level runs. Its source is Wwise's Audio Input
// plugin, which takes the samples from a callback. The plugin's three callbacks are global, and the game has its own
// for the sound of its videos: the ones here answer for the voice's playing id and pass every other one on to the
// game's.
//
// There are several ways to start ("post") the sound. Each has to prove itself in the level: it plays if the callback
// is asked for samples. Where none of them plays, in the lobby, without a body for the partner, or with voice_engine =
// 0 in coop.ini, the voice goes through the mod's own mixer (voicelink.h).
#include "partner/partner.h"
#include "audio/voice.h"
#include "audio/wwbank.h"

// VA 0xC2D750: Wwise's PostEvent, __cdecl(event, game object, flags, callback, cookie, number of externals, externals,
// playing id) -> playing id
#define RVA_AK_POST_EVENT 0x82D750
// VA 0xC2C4C0: Wwise's LoadBank, __cdecl(const char* name, pool id, AkBankID* out) -> AKRESULT (1: success). It waits
// until the bank is loaded.
#define RVA_AK_LOAD_BANK 0x82C4C0
#define RVA_AI_SETCB 0x895E60 // VA 0xC95E60: SetAudioInputCallbacks, __cdecl(fill, format, gain)
#define RVA_AI_SLOTS 0x17FA1C0 // VA 0x1BFA1C0: the callbacks that are set (fill, format, gain)
// VA 0x856580: the game's own post, __thiscall(sound manager, descriptor*, params*, sound object*, notify*, bool) ret
// 0x14 -> playing id
#define RVA_SND_POST 0x456580
#define RVA_SND_ROOT 0x12B1758 // VA 0x16B1758: the audio system. +0xC0: the sound manager, `this` of the game's post
#define OFF_CHR_SND_HEAD (0x11A0 + 0x180) // In a character's sound emitter (+0x11A0): its _HEAD object
#define WV_BANK "COOP_VOICE.BNK"
#define WV_UI_PLAY 0x0C057FE7u // The Play and Stop events of UI.BNK's own Audio Input sound, for the probe
#define WV_UI_STOP 0xBC5869E9u
// A post is judged only while the partner is this close: well inside the falloff of the NPCs' lines
#define WV_NEAR_M 12.0f
// -6 dB for the master bus: as much as the compressor on the NPC dialogue's bus would take off (9E1C2C3E: from -40 dB
// on, 1.5 to 1)
#define WV_LEVEL 0.5f

// ---- the plugin's callbacks: these for the voice's playing id, the game's for the rest ----
typedef void(__cdecl* tAiFill)(uint32_t pid, uint8_t* buf);
typedef void(__cdecl* tAiFormat)(uint32_t pid, uint32_t* fmt);
typedef float(__cdecl* tAiGain)(uint32_t pid);
typedef void(__cdecl* tAiSetCb)(void* fill, void* fmt, void* gain);
static tAiSetCb oAiSetCb = nullptr;
static volatile tAiFill g_gameFill = nullptr;
static volatile tAiFormat g_gameFormat = nullptr;
static volatile tAiGain g_gameGain = nullptr;
static volatile uint32_t g_wvPid = 0; // The voice's playing id (0 = none)
// From a post until its playing id is known: a callback in between is for the voice
static volatile bool g_wvPosting = false;
static volatile float g_wvGain = 1.0f;
#define WV_RING 131072u // 2.7 s. A power of two, so that the two counters may wrap around
static float g_wvRing[WV_RING];
static volatile long g_wvW = 0, g_wvR = 0;
static volatile bool g_wvPrimed = false; // The cushion is in. The main loop writes the ring, the audio thread reads it
static volatile long g_wvFills = 0, g_wvUnder = 0, g_wvFormats = 0, g_wvOthers = 0, g_wvSkips = 0;
static volatile DWORD g_wvPushMs = 0; // When the last packet went in
static volatile DWORD g_wvFillMs = 0; // When the voice's sound was last asked for samples
static volatile uint32_t g_wvOtherPid = 0;
static volatile DWORD g_wvOtherMs = 0; // The last other playing id that asked for a format, for the log
// Wwise's audio thread: no locks, no input or output. buf is an AkAudioBuffer: +0 the samples, +8 the state, +0xC the
// frames wanted (u16), +0xE the frames given (u16).
static void __cdecl WvFill(uint32_t pid, uint8_t* buf)
{
    if (pid && (pid == g_wvPid || g_wvPosting))
    {
        float* out = *reinterpret_cast<float**>(buf);
        const int want = *reinterpret_cast<const uint16_t*>(buf + 0xC);
        long avail = (long)((uint32_t)g_wvW - (uint32_t)g_wvR);
        if (avail < 0) avail = 0;
        const long cushion = WV_RATE / 1000 * coopvoice::CUSHION_MS;
        if (avail > WV_RATE * 4 / 10)
        {
            g_wvR = g_wvW - cushion;
            avail = cushion;
            InterlockedIncrement(&g_wvSkips);
        } // More than 0.4 s behind: it catches up
        // A talk waits for the cushion before it plays, but its end doesn't wait for the next talk: 150 ms without a
        // packet are enough.
        if (!g_wvPrimed && (avail >= cushion || (avail > 0 && MsAge(g_wvPushMs, GetTickCount()) > 150)))
            g_wvPrimed = true;
        int n = 0;
        if (out && g_wvPrimed)
        {
            n = avail < want ? (int)avail : want;
            const uint32_t r = (uint32_t)g_wvR;
            for (int i = 0; i < n; i++) out[i] = g_wvRing[(r + i) % WV_RING];
            MemoryBarrier();
            g_wvR = (long)(r + n);
            if (avail - n <= 0) g_wvPrimed = false;
        }
        if (out && n < want)
        {
            for (int i = n; i < want; i++) out[i] = 0.0f;
            if (g_wvPrimed || n) InterlockedIncrement(&g_wvUnder);
        } // Silence keeps the sound going
        *reinterpret_cast<uint16_t*>(buf + 0xE) = out ? (uint16_t)want : 0;
        *reinterpret_cast<int32_t*>(buf + 8) = 45; // AK_DataReady
        g_wvFillMs = GetTickCount();
        InterlockedIncrement(&g_wvFills);
        return;
    }
    InterlockedIncrement(&g_wvOthers);
    const tAiFill g = g_gameFill;
    if (g)
        g(pid, buf);
    else
    {
        *reinterpret_cast<uint16_t*>(buf + 0xE) = 0;
        *reinterpret_cast<int32_t*>(buf + 8) = 2;
    }
}
static void __cdecl WvFormat(uint32_t pid, uint32_t* fmt)
{
    if (pid && (pid == g_wvPid || g_wvPosting))
    {
        fmt[0] = WV_RATE;
        fmt[1] = 0xA4800004u;
        InterlockedIncrement(&g_wvFormats);
        return;
    } // 48 kHz, mono (centre), 32-bit float, not interleaved
    g_wvOtherPid = pid;
    g_wvOtherMs = GetTickCount();
    const tAiFormat g = g_gameFormat;
    if (g) g(pid, fmt);
}
static float __cdecl WvGain(uint32_t pid)
{
    if (pid && pid == g_wvPid) return g_wvGain;
    const tAiGain g = g_gameGain;
    return g ? g(pid) : 1.0f;
}
// The game registers its callbacks (VA 0xA1BEF0). They are kept, and the ones here are registered in their place.
static void __cdecl hAiSetCb(void* fill, void* fmt, void* gain)
{
    if (fill && fmt && fill != reinterpret_cast<void*>(&WvFill))
    {
        g_gameFill = reinterpret_cast<tAiFill>(fill);
        g_gameFormat = reinterpret_cast<tAiFormat>(fmt);
        g_gameGain = reinterpret_cast<tAiGain>(gain);
    }
    oAiSetCb(reinterpret_cast<void*>(&WvFill), reinterpret_cast<void*>(&WvFormat), reinterpret_cast<void*>(&WvGain));
}
// What the game's post is given, as the game builds it for sounds on a character's _HEAD object (VA 0x7840D0). The
// descriptor: +0 the event, +4 its pool (only without an object), +8 its options (none; "/N" would mean not occluded).
// The parameters: +0x14 = 1.0, +0x21 = 1 (occluded), no position of their own, no RTPCs, no external sources. Both are
// static, because the game keeps the descriptor's address on the object.
//
// Before it calls Wwise's PostEvent, the game's post marks the object as playing (+4 bit 0, the count at +0x30) and as
// occluded (+4 bit 3), keeps the descriptor (+8), and tells the sound world's tracker (the sound manager's +0xC8, its
// vtable[1]). The game's room reverb skips an object that isn't marked as playing.
static uint32_t g_wvDesc[16] = {};
static uint8_t g_wvParams[0xD0] = {};
static bool g_wvHooked = false, g_wvGameOk = false;
static bool InstallWwVoice(GameBase base)
{
    static const unsigned char pSet[] = {
        0x8B, 0x4C, 0x24, 0x04, 0x85, 0xC9, 0x74, 0x1C}; // mov ecx,[esp+4]; test ecx,ecx; je
    static const unsigned char aSet[] = {
        0x8B, 0x44, 0x24, 0x08, 0x85, 0xC0, 0x74, 0x14}; // mov eax,[esp+8]; test eax,eax; je
    static const unsigned char pPost[] = {
        0x83, 0xEC, 0x10, 0x53, 0x57, 0x8B, 0x7C, 0x24}; // sub esp,0x10; push ebx; push edi; mov edi,[esp+0x30]
    static const unsigned char pLoad[] = {
        0x83, 0xEC, 0x30, 0x56, 0x57, 0x8B, 0x7C, 0x24}; // sub esp,0x30; push esi; push edi; mov edi,[esp+0x3c]
    static const unsigned char pGame[] = {
        0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x48, 0x89, 0x4D}; // push ebp; mov ebp,esp; sub esp,0x48; mov [ebp-8],ecx
    static const unsigned char aGame[] = {
        0xF8, 0x8B, 0x09, 0x80, 0xB9, 0xE5, 0x00, 0x00}; // ...; mov ecx,[ecx]; cmp byte [ecx+0xE5],0 (the engine on)
    const uintptr_t sc = base + RVA_AI_SETCB;
    if (!BytesAt(sc, pSet, 8) || !BytesAt(sc + 8, aSet, 8) || !BytesAt(base + RVA_AK_POST_EVENT, pPost, 8) ||
        !BytesAt(base + RVA_AK_LOAD_BANK, pLoad, 8))
        return false;
    g_wvGameOk = BytesAt(base + RVA_SND_POST, pGame, 8) && BytesAt(base + RVA_SND_POST + 8, aGame, 8);
    {
        const float one = 1.0f;
        memcpy(g_wvParams + 0x14, &one, 4);
        g_wvParams[0x21] = 1;
    }
    if (MH_CreateHook(reinterpret_cast<LPVOID>(sc), reinterpret_cast<LPVOID>(&hAiSetCb),
            reinterpret_cast<LPVOID*>(&oAiSetCb)) != MH_OK ||
        MH_EnableHook(reinterpret_cast<LPVOID>(sc)) != MH_OK)
        return false;
    __try
    { // Callbacks that the game registered before the hook was in: they are kept, and the ones here take their place
        uintptr_t* slot = reinterpret_cast<uintptr_t*>(base + RVA_AI_SLOTS);
        if (slot[0] && slot[0] != reinterpret_cast<uintptr_t>(&WvFill))
        {
            g_gameFill = reinterpret_cast<tAiFill>(slot[0]);
            g_gameFormat = reinterpret_cast<tAiFormat>(slot[1]);
            g_gameGain = reinterpret_cast<tAiGain>(slot[2]);
        }
        oAiSetCb(
            reinterpret_cast<void*>(&WvFill), reinterpret_cast<void*>(&WvFormat), reinterpret_cast<void*>(&WvGain));
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
    g_wvHooked = true;
    return true;
}

// ---- the main loop: the bank in each level, the voice on the partner's head while they talk ----
// coop.ini voice_engine. 0: always the mod's own mixer. 1: the game's sound engine (the default). 2: the same, but on
// the NPC dialogue's bus (wwbank.h).
static volatile int g_wvMode = 1;
enum
{
    WVS_GAME = 0,
    WVS_WWISE,
    WVS_PROBE,
    WVS_MIXER
};
static const char* const kWvWay[] = {"the game's own post on her head", "Wwise's post on her head",
    "the probe (UI.BNK's own Audio Input sound)", "our own mixer"};
// The way in use in this level: the first that plays. The probe, once in a session, plays a sound of the game's own
// that uses the same plugin (2D, for a moment). It only shows, in the log, whether the plugin runs in a level at all.
static volatile int g_wvWay = WVS_GAME;
static bool g_wvBankIn = false;
static long g_wvBankLv = -1;
static DWORD g_wvBankTry = 0;
static int g_wvBankTries = 0;
static uint32_t g_wvObj = 0;
static uintptr_t g_wvObjPtr = 0;
static DWORD g_wvLastVoiceMs = 0;
static volatile DWORD g_wvPostMs = 0;
static volatile long g_wvFillsAtPost = 0;
static volatile bool g_wvEndedUnfed = false;
static DWORD g_wvHoldMs = 0;
static bool g_wvHeard = false, g_wvProbed = false, g_wvLogged = false, g_wvPostNear = false;
static int g_wvNoPid = 0;
static volatile long g_wvPosts = 0, g_wvPostFails = 0, g_wvStops = 0, g_wvEnded = 0, g_wvPushed = 0, g_wvRestarts = 0;
typedef uint32_t(__cdecl* tAkPostEvent)(
    uint32_t ev, uint32_t obj, uint32_t flags, void* cb, void* cookie, uint32_t nExt, void* ext, uint32_t pid);
typedef uint32_t(__fastcall* tSndPost)(
    void* mgr, void* edx, const void* desc, const void* params, void* obj, void* notify, int flag);
// Wwise's thread: the voice's event is over. Only Wwise's own post reports this, with the playing id at info + 8.
static void __cdecl WvEnded(uint32_t type, uint8_t* info)
{
    if (!(type & 1) || !info) return;
    uint32_t pid;
    memcpy(&pid, info + 8, 4);
    if (pid && pid == g_wvPid)
    {
        if (g_wvFills == g_wvFillsAtPost) g_wvEndedUnfed = true;
        g_wvPid = 0;
        InterlockedIncrement(&g_wvEnded);
    }
}
static uint32_t WvHerHead(uintptr_t* objPtr = nullptr)
{
    const uintptr_t her = g_copy[COPY_PARTNER].chr;
    uintptr_t o = 0, id = 0;
    if (!her || !SafeRead(her + OFF_CHR_SND_HEAD, &o) || !o || !SafeRead(o, &id)) return 0;
    if (objPtr) *objPtr = o;
    return (uint32_t)id;
}
static float WvHerDist() // From this player (the render transform, as the mixer measures it too)
{
    const uintptr_t me = LocalPlayer(), her = g_copy[COPY_PARTNER].chr;
    float m4[16], hp[3];
    if (!me || !her || !SafeCopy(me + 0x400, m4, sizeof(m4)) || !SafeCopy(her + OFF_CHR_POS, hp, sizeof(hp)))
        return 1e9f;
    const float dx = hp[0] - m4[12], dy = hp[1] - m4[13], dz = hp[2] - m4[14];
    return sqrtf(dx * dx + dy * dy + dz * dz);
}
// Logs the sound object of the partner's head: {Wwise id, flags, descriptor, -, position, orientation, number of sounds
// playing, room}
static void WvLogHead(uintptr_t op, const char* when)
{
    uint32_t w[14] = {};
    float hp[3] = {};
    const uintptr_t her = g_copy[COPY_PARTNER].chr;
    if (!op || !SafeCopy(op, w, sizeof(w)))
    {
        printf("[voice]   her head's sound object (%s): unreadable\n", when);
        return;
    }
    const bool body = her && SafeCopy(her + OFF_CHR_POS, hp, sizeof(hp));
    float p[3];
    memcpy(p, &w[4], 12);
    const float dx = p[0] - hp[0], dy = p[1] - hp[1], dz = p[2] - hp[2];
    printf(
        "[voice]   her head's sound object (%s): Wwise id %08X, flags %08X (playing %u, occluded %u, unplaced %u), %u sounds on it, room %u | placed %.1f m from her body%s, %.1f m from you\n",
        when, w[0], w[1], w[1] & 1, (w[1] >> 3) & 1, (w[1] >> 2) & 1, w[12], w[13],
        body ? sqrtf(dx * dx + dy * dy + dz * dz) : -1.0f, body ? "" : " (her body unreadable)", WvHerDist());
}
// Whether the partner's voice can go through the game's sound engine now. Loads the bank when it has to
static bool WvReady()
{
    if (!g_wvMode || !g_wvHooked || !wwbank::g_playEvt || !LocalPlayer()) return false;
    if (g_wvBankLv != g_levelVer)
    { // Loading a level unloads the banks, and every level tries the ways again
        g_wvBankLv = g_levelVer;
        g_wvBankIn = false;
        g_wvBankTries = 0;
        g_wvPid = 0;
        g_wvObj = 0;
        g_wvObjPtr = 0;
        g_wvWay = g_wvGameOk ? WVS_GAME : WVS_WWISE;
        g_wvHeard = false;
        g_wvLogged = false;
        g_wvEndedUnfed = false;
        g_wvPostMs = 0;
        g_wvNoPid = 0;
    }
    if (g_wvWay >= WVS_MIXER) return false;
    const DWORD now = GetTickCount();
    if (!g_wvBankIn && g_wvBankTries < 6 && now - g_wvBankTry > 5000)
    {
        g_wvBankTry = now;
        g_wvBankTries++;
        uint32_t id = 0;
        int r = 0;
        __try
        {
            r = reinterpret_cast<int(__cdecl*)(const char*, int, uint32_t*)>(g_base + RVA_AK_LOAD_BANK)(
                WV_BANK, -1, &id);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            r = -1;
        }
        g_wvBankIn = r == 1 || r == 69; // AK_Success, AK_BankAlreadyLoaded
        printf(
            g_wvBankIn
                ? "[voice] %s loaded (result %d): the partner's voice goes to her head in the game's own sound world\n"
                : "[voice] !! %s didn't load (result %d, try %d of 6): the partner's voice plays as before\n",
            WV_BANK, r, g_wvBankTries);
    }
    return g_wvBankIn && WvHerHead() != 0;
}
static void WvPush(const short* pcm, int n) // Main loop: one decoded packet (48 kHz)
{
    const uint32_t w = (uint32_t)g_wvW, r = (uint32_t)g_wvR;
    if (w - r + n > WV_RING)
    {
        InterlockedIncrement(&g_wvUnder);
        return;
    } // The audio thread has stopped reading: dropped
    for (int i = 0; i < n; i++) g_wvRing[(w + i) % WV_RING] = pcm[i] * (1.0f / 32768.0f);
    MemoryBarrier();
    g_wvPushMs = GetTickCount();
    g_wvW = (long)(w + n);
    InterlockedIncrement(&g_wvPushed);
}
// Main loop: takes the voice's sound off the partner's head, with the Stop event of the way in use, on that object only
static void WvStop()
{
    const uint32_t obj = g_wvObj, ev = g_wvWay == WVS_PROBE ? WV_UI_STOP : wwbank::g_stopEvt;
    if (obj)
    {
        __try
        {
            reinterpret_cast<tAkPostEvent>(g_base + RVA_AK_POST_EVENT)(ev, obj, 0, nullptr, nullptr, 0, nullptr, 0);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
        InterlockedIncrement(&g_wvStops);
    }
    g_wvPid = 0;
    g_wvObj = 0;
    g_wvObjPtr = 0;
}
// Main loop: this way doesn't play here, so the next one gets its turn
static void WvNextWay(DWORD now, const char* why)
{
    const int w = g_wvWay;
    const DWORD fmtAgo = g_wvOtherMs ? now - g_wvOtherMs : 0;
    printf(
        "[voice] !! %s didn't play (%s) | her object %08X, our playing id %08X, formats asked %ld, the last other playing id asking %08X (%lu ms ago)\n",
        kWvWay[w], why, g_wvObj, (unsigned)g_wvPid, (long)g_wvFormats, (unsigned)g_wvOtherPid, (unsigned long)fmtAgo);
    WvLogHead(g_wvObjPtr, "after it");
    WvStop();
    int n = w + 1;
    if (n == WVS_PROBE && g_wvProbed) n = WVS_MIXER;
    g_wvWay = n;
    g_wvEndedUnfed = false;
    g_wvPostMs = 0;
    g_wvHoldMs = now;
    g_wvNoPid = 0;
    if (n == WVS_PROBE)
    {
        g_wvProbed = true;
        printf(
            "[voice] the probe: UI.BNK's own Audio Input sound (plain 2D) for a moment -- does the plugin run in a level at all\n");
    }
    else if (n == WVS_MIXER)
        printf("[voice] the partner's voice plays through our own mixer in this level\n");
    else
        printf("[voice] now %s\n", kWvWay[n]);
}
// Whether the post played. It did if WvFill has been asked for samples since: a sound that Wwise really plays is asked
// for at once. It has 1.5 s for that. A way that has never played in this level then gives way to the next one.
//
// Only a post made with the partner in earshot is judged. Farther away Wwise may rightly keep a sound silent (a virtual
// voice), so it is posted again once the partner is near.
static void WvJudge(DWORD now)
{
    const int w = g_wvWay;
    // Nothing was posted, or it was stopped here
    if (w >= WVS_MIXER || !g_wvPostMs || (!g_wvPid && !g_wvEndedUnfed)) return;
    const bool fed = g_wvFills != g_wvFillsAtPost;
    if (w == WVS_PROBE)
    {
        if (fed)
        {
            printf(
                "[voice] the probe played: the plugin runs in a level, so our bank's sound is what doesn't (its samples %lu ms after the post)\n",
                (unsigned long)(g_wvFillMs - g_wvPostMs));
            WvNextWay(now, "the probe done");
        }
        else if (g_wvEndedUnfed || now - g_wvPostMs > 1500)
        {
            printf("[voice] the probe didn't play either: the Audio Input plugin doesn't run in a level here\n");
            WvNextWay(now, "the probe done");
        }
        return;
    }
    const bool inEar = WvHerDist() < WV_NEAR_M;
    if (fed)
    {
        if (!g_wvHeard)
        {
            g_wvHeard = true;
            printf(
                "[voice] her voice plays in the game's own sound engine (%s): its samples asked for %lu ms after the post\n",
                kWvWay[w], (unsigned long)(g_wvFillMs - g_wvPostMs));
            WvLogHead(g_wvObjPtr, "playing");
        }
        // It was asked for samples before and isn't now, while the partner talks: something stopped it (UI.BNK's
        // LEVEL_RESET stops all sounds but five). It is posted again. Distance alone doesn't end the requests.
        if (g_wvPid && MsAge(g_wvFillMs, now) > 1500 && now - g_wvLastVoiceMs < 500)
        {
            WvStop();
            InterlockedIncrement(&g_wvRestarts);
            g_wvHoldMs = now + 500;
        }
        return;
    }
    if (!g_wvPostNear)
    { // A post made out of earshot proves nothing: again once the partner is near, or a second after it ended
        if (inEar || g_wvEndedUnfed)
        {
            WvStop();
            g_wvEndedUnfed = false;
            g_wvPostMs = 0;
            g_wvHoldMs = inEar ? now : now + 1000;
        }
        return;
    }
    if (!g_wvEndedUnfed && now - g_wvPostMs < 1500) return;
    if (g_wvHeard)
    {
        WvStop();
        g_wvEndedUnfed = false;
        g_wvPostMs = 0;
        InterlockedIncrement(&g_wvRestarts);
        g_wvHoldMs = now + 1000;
        return;
    } // It has played in this level: again after a second
    WvNextWay(now, g_wvEndedUnfed ? "its event ended at once" : "nothing asked for its samples within 1.5 s");
}
static void WvPost(DWORD now, uintptr_t op, uint32_t obj)
{
    const int w = g_wvWay;
    uint32_t pid = 0;
    bool noMgr = false;
    if (!g_wvLogged)
    {
        g_wvLogged = true;
        printf("[voice] her voice's first post in this level: %s\n", kWvWay[w]);
        WvLogHead(op, "before it");
    }
    g_wvFillsAtPost = g_wvFills;
    g_wvEndedUnfed = false;
    g_wvPostMs = now;
    g_wvPostNear = w == WVS_PROBE || WvHerDist() < WV_NEAR_M;
    g_wvPosting = true;
    __try
    {
        if (w == WVS_GAME)
        {
            uintptr_t root = 0, mgr = 0;
            if (SafeRead(g_base + RVA_SND_ROOT, &root) && root && SafeRead(root + 0xC0, &mgr) && mgr)
            {
                g_wvDesc[0] = wwbank::g_playEvt;
                pid = reinterpret_cast<tSndPost>(g_base + RVA_SND_POST)(reinterpret_cast<void*>(mgr), nullptr, g_wvDesc,
                    g_wvParams, reinterpret_cast<void*>(op), nullptr, 0);
            }
            else
                noMgr = true;
        }
        else
        {
            const uint32_t ev = w == WVS_PROBE ? WV_UI_PLAY : wwbank::g_playEvt;
            pid = reinterpret_cast<tAkPostEvent>(g_base + RVA_AK_POST_EVENT)(
                ev, obj, 1 /* AK_EndOfEvent */, reinterpret_cast<void*>(&WvEnded), nullptr, 0, nullptr, 0);
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        pid = 0;
    }
    g_wvPid = pid;
    g_wvPosting = false;
    g_wvObj = obj;
    g_wvObjPtr = op;
    if (pid)
    {
        InterlockedIncrement(&g_wvPosts);
        g_wvNoPid = 0;
        if (g_wvPosts <= 3) WvLogHead(op, "just posted");
        return;
    }
    InterlockedIncrement(&g_wvPostFails);
    g_wvObj = 0;
    g_wvObjPtr = 0;
    g_wvPostMs = 0;
    g_wvHoldMs = now + 1000;
    if (++g_wvNoPid >= 3)
        WvNextWay(now, noMgr ? "no sound manager" : "no playing id, three times");
    else if (w != WVS_PROBE)
        g_wvBankIn = false; // The bank may have gone with a change of level: it is loaded again
}
static bool WvHolds(DWORD now)
{
    return g_wvHoldMs && (long)(now - g_wvHoldMs) < 0;
} // 0: no hold. As a time it would lie in the future on a PC that has been up for over 24.8 days
static void WvKeepPlaying() // Main loop, after a packet went in: puts the voice's sound on the partner's head
{
    const DWORD now = GetTickCount();
    g_wvLastVoiceMs = now;
    if (g_wvWay >= WVS_MIXER) return;
    uintptr_t op = 0;
    const uint32_t obj = WvHerHead(&op);
    if (!obj) return;
    if (g_wvObj && obj != g_wvObj)
    {
        WvStop();
        g_wvEndedUnfed = false;
        g_wvPostMs = 0;
    } // The partner's head has another sound object now
    WvJudge(now);
    if (g_wvWay >= WVS_MIXER || g_wvPid || g_wvEndedUnfed || WvHolds(now)) return;
    WvPost(now, op, obj);
}
// Main loop, every pass: judges the post, and stops the sound after 5 s without a packet or when the partner's body
// goes
static void WvIdle()
{
    const DWORD now = GetTickCount();
    WvJudge(now);
    if (!g_wvPid && !g_wvObj) return;
    if (now - g_wvLastVoiceMs < 5000 && WvHerHead() == g_wvObj) return;
    WvStop();
    g_wvEndedUnfed = false;
    g_wvPostMs = 0;
}
