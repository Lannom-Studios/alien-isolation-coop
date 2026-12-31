#pragma once
// The partner's vocal sounds from the partner's body: pain, grunts, screams, breaths, death cries, the held breath in a
// locker, coughing in gas.
//
// The game's vocal sounds for the player (PLAYER_VOCALISATIONS.BNK) are 2D: Wwise plays them in the listener's head
// wherever they are posted. So each machine reports the exact take that its own player's voice plays, and when the
// event ends. The other machine plays that take from the partner's body through a mixer of its own (voxmix.h).
//
// Three functions of Wwise (2013.2, linked into AI.exe) are hooked for this. They run on the game's threads and on
// Wwise's audio thread, so the hooks only put an entry into a ring and count.
//
// relay_vox = 0 in coop.ini on either machine turns this off for both. The partner's body then plays the vocal sounds
// of its own animations. vox_volume scales the sounds. In the echo test this player's own come from the partner's body,
// after the echo's delay.
#include "audio/voxmix.h"
#include "audio/sfx.h" // coopsfx::Spatial
#include "partner/partner.h"

// VA 0xC2D750: PostEvent, __cdecl(event, game object, flags, callback, cookie, number of externals, externals, playing
// id) -> playing id
#define RVA_VOX_AK_POST 0x82D750
// VA 0xC39500: the playing manager's notification of a duration, __thiscall(manager, playing id, duration, estimated
// duration, sound node) ret 0x10. It is called for every sound that starts, with the bank's sound node it plays: the
// exact take.
#define RVA_VOX_AK_DUR 0x839500
// VA 0xC39CA0: the playing manager's check for the end, __thiscall(manager, playing id, item) ret 8. The event is over
// once both of the item's counts (+0, +4) are 0.
#define RVA_VOX_AK_END 0x839CA0
#define VOX_EMITTER 0x11A0
#define VOX_TRACK 64
#define VOX_RING 256
#pragma pack(push, 1)
struct VoxMsg
{
    NetHdr h;
    uint32_t kind, pid, ev, node;
}; // kind 1: a take has started (its event, its sound node). 2: the event is over
#pragma pack(pop)
static volatile bool g_voxRelay =
    false; // Set by the main loop: somebody hears this player's sounds (a partner in the level, or the echo test)
struct VoxObjSet
{
    int n;
    unsigned id[256];
};
static VoxObjSet g_voxObjSet[2];
// The sound objects of the other characters. The main loop fills the set that isn't in use, then swaps the two
static VoxObjSet* volatile g_voxNpcObjs = &g_voxObjSet[0];
static volatile unsigned g_voxHerObj[4];
static volatile long g_voxPid[VOX_TRACK]; // This player's vocal events that are still playing (0 = free)
static volatile unsigned g_voxEv[VOX_TRACK];
static volatile DWORD g_voxPidMs[VOX_TRACK];
static volatile long g_voxTracked = 0;
struct VoxCap
{
    unsigned kind, pid, ev, node;
};
static VoxCap g_voxCap[VOX_RING];
static volatile long g_voxCapHead = 0, g_voxCapTail = 0, g_voxCapLock = 0;
static volatile long g_voxPosts = 0, g_voxHerMuted = 0, g_voxNpcSkipped = 0, g_voxCapDropped = 0, g_voxTrackFull = 0;
static volatile long g_voxSent = 0, g_voxRecvTakes = 0, g_voxRecvEnds = 0, g_voxPlayed = 0, g_voxNoTake = 0,
                     g_voxNoHer = 0, g_voxNotBank = 0, g_voxNoOut = 0, g_voxBad = 0;
static void VoxCapPush(unsigned kind, unsigned pid, unsigned ev, unsigned node)
{
    while (InterlockedExchange(&g_voxCapLock, 1)) YieldProcessor();
    const long h = g_voxCapHead;
    if (h - g_voxCapTail < VOX_RING)
    {
        VoxCap& c = g_voxCap[h & (VOX_RING - 1)];
        c.kind = kind;
        c.pid = pid;
        c.ev = ev;
        c.node = node;
        MemoryBarrier();
        g_voxCapHead = h + 1;
    }
    else
        InterlockedIncrement(&g_voxCapDropped);
    InterlockedExchange(&g_voxCapLock, 0);
}
static int VoxFindPid(unsigned pid)
{
    for (int i = 0; i < VOX_TRACK; i++)
        if ((unsigned)g_voxPid[i] == pid) return i;
    return -1;
}
// Whose sound object it is: 1 the partner's body, 2 another character, 0 this player's or a script's. Sounds on another
// character (a Ripley in a cutscene) are left alone, because both games play them. What is left is this player's own or
// a script's (a locker's held breath, a burn, gas) and is sent.
static int VoxObjOwner(unsigned obj)
{
    for (int i = 0; i < 4; i++)
        if (g_voxHerObj[i] == obj) return 1;
    const VoxObjSet* s = g_voxNpcObjs;
    for (int i = 0; i < s->n; i++)
        if (s->id[i] == obj) return 2;
    return 0;
}
typedef unsigned(__cdecl* tVoxAkPost)(
    unsigned ev, unsigned obj, unsigned flags, void* cb, void* cookie, unsigned nExt, void* ext, unsigned pid);
static tVoxAkPost oVoxAkPost = nullptr;
// In props.h: whether it is one of the 2D sounds with which the partner's body takes or draws an item. This player
// mustn't hear them.
static bool HerDrawMute(unsigned ev);
// Sounds that belong to the first-person clips the partner's body plays: the swing of the maintenance jack, the
// player's clothes (FOLEY_PLAYER.BNK). They are 2D too.
static bool HerClipSound(unsigned ev)
{
    static const unsigned k[] = {0x6694DD60u, 0x0C84799Fu, 0xC72C5C76u, 0xE8DE60F8u, 0x44D30BB8u, 0x21D2712Bu,
        0xE0A6A381u, 0x6D27B8DCu, 0xC043C735u, 0x98543B13u, 0xEA0C1B03u, 0xE099A084u};
    for (unsigned e : k)
        if (e == ev) return true;
    return false;
}
static unsigned __cdecl hVoxAkPost(
    unsigned ev, unsigned obj, unsigned flags, void* cb, void* cookie, unsigned nExt, void* ext, unsigned pid)
{
    if (HerDrawMute(ev)) return 0;
    if (HerClipSound(ev) && VoxObjOwner(obj) == 1)
    {
        InterlockedIncrement(&g_voxHerMuted);
        return 0;
    } // On the partner's body only
    // No vocal sound, or switched off: the game plays it as usual
    if (!VoxOn() || !coopvox::IsVoxEvent(ev)) return oVoxAkPost(ev, obj, flags, cb, cookie, nExt, ext, pid);
    const int who = obj ? VoxObjOwner(obj) : 0;
    if (who == 1)
    {
        InterlockedIncrement(&g_voxHerMuted);
        return 0;
    }
    // The animations of the partner's body carry vocal sounds too, which would play in this player's head. The
    // partner's real ones come over the network
    const unsigned r = oVoxAkPost(ev, obj, flags, cb, cookie, nExt, ext, pid);
    if (who == 2)
    {
        InterlockedIncrement(&g_voxNpcSkipped);
        return r;
    }
    InterlockedIncrement(&g_voxPosts);
    if (r && g_voxRelay)
    {
        int i = 0;
        for (; i < VOX_TRACK; i++)
            if (g_voxPid[i] == 0 && InterlockedCompareExchange(&g_voxPid[i], (long)r, 0) == 0)
            {
                g_voxEv[i] = ev;
                g_voxPidMs[i] = GetTickCount();
                InterlockedIncrement(&g_voxTracked);
                break;
            }
        if (i == VOX_TRACK) InterlockedIncrement(&g_voxTrackFull);
    }
    return r;
}
typedef void(__fastcall* tVoxAkDur)(void* mgr, void* edx, unsigned pid, float dur, float est, unsigned node);
static tVoxAkDur oVoxAkDur = nullptr;
static void __fastcall hVoxAkDur(
    void* mgr, void* edx, unsigned pid, float dur, float est, unsigned node) // Wwise's audio thread
{
    if (g_voxTracked > 0)
    {
        const int i = VoxFindPid(pid);
        if (i >= 0) VoxCapPush(1, pid, g_voxEv[i], node);
    }
    oVoxAkDur(mgr, edx, pid, dur, est, node);
}
typedef void(__fastcall* tVoxAkEnd)(void* mgr, void* edx, unsigned pid, void* item);
static tVoxAkEnd oVoxAkEnd = nullptr;
// Called under the playing manager's lock
static void __fastcall hVoxAkEnd(void* mgr, void* edx, unsigned pid, void* item)
{
    if (g_voxTracked > 0 && item && reinterpret_cast<const long*>(item)[0] == 0 &&
        reinterpret_cast<const long*>(item)[1] == 0)
    {
        const int i = VoxFindPid(pid);
        if (i >= 0)
        {
            VoxCapPush(2, pid, g_voxEv[i], 0);
            g_voxPid[i] = 0;
            InterlockedDecrement(&g_voxTracked);
        }
    }
    oVoxAkEnd(mgr, edx, pid, item);
}
// Returns how many of the three hooks are in. All three are needed
static int InstallVoxHooks(GameBase base, float volume)
{
    static const unsigned char pPost[] = {
        0x83, 0xEC, 0x10, 0x53, 0x57, 0x8B, 0x7C, 0x24}; // sub esp,0x10; push ebx; push edi; mov edi,[esp+0x30]
    static const unsigned char pDur[] = {
        0x83, 0xEC, 0x1C, 0x56, 0x57, 0x8B, 0xF1, 0x8D}; // sub esp,0x1c; push esi; push edi; mov esi,ecx; lea edi,..
    static const unsigned char pEnd[] = {
        0x83, 0xEC, 0x10, 0x56, 0x8B, 0x74, 0x24, 0x1C}; // sub esp,0x10; push esi; mov esi,[esp+0x1c]
    LPVOID pe = reinterpret_cast<LPVOID>(base + RVA_VOX_AK_POST), nd = reinterpret_cast<LPVOID>(base + RVA_VOX_AK_DUR),
           ec = reinterpret_cast<LPVOID>(base + RVA_VOX_AK_END);
    if (!BytesAt((uintptr_t)pe, pPost, 8) || !BytesAt((uintptr_t)nd, pDur, 8) || !BytesAt((uintptr_t)ec, pEnd, 8))
        return 0;
    coopvox::Init(volume);
    int v = 0; // PostEvent comes last: nothing is tracked until the other two are in
    if (MH_CreateHook(nd, &hVoxAkDur, reinterpret_cast<LPVOID*>(&oVoxAkDur)) == MH_OK && MH_EnableHook(nd) == MH_OK)
        v++;
    if (MH_CreateHook(ec, &hVoxAkEnd, reinterpret_cast<LPVOID*>(&oVoxAkEnd)) == MH_OK && MH_EnableHook(ec) == MH_OK)
        v++;
    if (v == 2 && MH_CreateHook(pe, &hVoxAkPost, reinterpret_cast<LPVOID*>(&oVoxAkPost)) == MH_OK &&
        MH_EnableHook(pe) == MH_OK)
        v++;
    return v;
}

// ---- the main loop: whose sound objects are whose, this player's takes out, the partner's in ----
// The Wwise ids of a character's four sound objects (0 = none). Its sound emitter (+0x11A0) points to them: +0x180
// _HEAD, +0x184 _BODY, +0x188 _BREATH, +0x18C _UNOCCLUDED. Each has its id at +0.
static void VoxEmitterObjs(uintptr_t chr, unsigned out[4])
{
    for (int k = 0; k < 4; k++)
    {
        out[k] = 0;
        uintptr_t o = 0, id = 0;
        if (SafeRead(chr + VOX_EMITTER + 0x180 + 4 * k, &o) && o && SafeRead(o, &id)) out[k] = (unsigned)id;
    }
}
static void VoxObjsRefresh() // 4 times a second
{
    const uintptr_t her = g_partnerChr, me = LocalPlayer();
    unsigned h[4] = {0, 0, 0, 0};
    if (her) VoxEmitterObjs(her, h);
    for (int k = 0; k < 4; k++) g_voxHerObj[k] = h[k];
    VoxObjSet* s = (g_voxNpcObjs == &g_voxObjSet[0]) ? &g_voxObjSet[1] : &g_voxObjSet[0];
    s->n = 0;
    uintptr_t m = 0, cm = 0, arr = 0;
    uint32_t cnt = 0;
    if (SafeRead(g_base + RVA_MAIN, &m) && m && SafeRead(m + OFF_MAIN_CHRMGR, &cm) && cm &&
        SafeRead(cm + OFF_CHRMGR_NPCS, &arr) && arr && SafeCopy(cm + OFF_CHRMGR_NPCCOUNT, &cnt, 4))
    {
        if (cnt > 64) cnt = 64;
        for (uint32_t i = 0; i < cnt; i++)
        {
            uintptr_t c = 0;
            if (!SafeRead(arr + i * 4, &c) || !c || c == her || c == me) continue;
            unsigned ids[4];
            VoxEmitterObjs(c, ids);
            for (int k = 0; k < 4; k++)
                if (ids[k] && s->n < 256) s->id[s->n++] = ids[k];
        }
    }
    MemoryBarrier();
    g_voxNpcObjs = s;
}
static void VoxApply(unsigned kind, unsigned pid, unsigned ev, unsigned node,
    bool echo) // A message of the partner's, or of this player's in the echo test
{
    static int s_log = 0;
    if (kind == 2)
    {
        InterlockedIncrement(&g_voxRecvEnds);
        coopvox::End(pid);
        return;
    }
    InterlockedIncrement(&g_voxRecvTakes);
    const char* en = coopvox::EventName(ev);
    if (!g_partnerChr)
    {
        InterlockedIncrement(&g_voxNoHer);
        if (s_log < 6)
        {
            s_log++;
            printf("[vox] %s %s -- her body isn't here to say it\n", echo ? "echo:" : "partner:", en ? en : "?");
        }
        return;
    }
    const int r = coopvox::Start(node, pid);
    InterlockedIncrement(r == 0 ? &g_voxPlayed : r == 2 ? &g_voxNoTake : r == 1 ? &g_voxNotBank : &g_voxNoOut);
    if (s_log < 8 || (r == 2 && g_voxNoTake < 6))
    {
        s_log++;
        printf("[vox] %s %s (take %08X) -> %s\n", echo ? "echo:" : "the partner:", en ? en : "?", node,
            r == 0   ? "played from her body"
            : r == 1 ? "NOT a take of the bank (another build?)"
            : r == 2 ? "its take isn't in your game's DATA\\SOUND"
                     : "no sound output");
    }
}
static void VoxOnPacket(const unsigned char* p, int n)
{
    if (n < (int)sizeof(VoxMsg))
    {
        InterlockedIncrement(&g_netShort);
        return;
    }
    if (g_echoOn || !VoxOn()) return; // The echo test plays only this machine's own
    VoxMsg m;
    memcpy(&m, p, sizeof(m));
    if (m.kind != 1 && m.kind != 2)
    {
        InterlockedIncrement(&g_voxBad);
        return;
    }
    VoxApply(m.kind, m.pid, m.ev, m.node, false);
}
struct VoxEchoItem
{
    DWORD t;
    VoxCap c;
};
static VoxEchoItem g_voxEchoQ[256];
static long g_voxEchoHead = 0, g_voxEchoTail = 0;
static void VoxPump(bool link) // Main loop, every pass
{
    static DWORD s_objMs = 0;
    static bool s_herWas = false;
    static int s_log = 0;
    const DWORD now = GetTickCount();
    g_voxRelay = VoxOn() && (g_echoOn || link);
    if (now - s_objMs >= 250)
    {
        s_objMs = now;
        VoxObjsRefresh();
        for (int i = 0; i < VOX_TRACK; i++)
        { // No end was seen in 5 minutes: the slot is freed
            const long p = g_voxPid[i];
            if (p && MsAge(g_voxPidMs[i], now) > 300000 && InterlockedCompareExchange(&g_voxPid[i], 0, p) == p)
                InterlockedDecrement(&g_voxTracked);
        }
    }
    while (g_voxCapTail != g_voxCapHead)
    { // This player's sounds go to the partner, or in the echo test to the partner's body after the delay
        const VoxCap c = g_voxCap[g_voxCapTail & (VOX_RING - 1)];
        MemoryBarrier();
        g_voxCapTail++;
        if (c.kind == 1 && s_log < 6)
        {
            s_log++;
            const char* en = coopvox::EventName(c.ev);
            printf("[vox] you: %s (take %08X) -> %s\n", en ? en : "?", c.node,
                g_echoOn ? "her body says it here, the echo's delay later" : "sent: the partner hears it from you");
        }
        if (g_echoOn)
        {
            if (g_voxEchoHead - g_voxEchoTail >= 256) g_voxEchoTail++;
            VoxEchoItem& e = g_voxEchoQ[g_voxEchoHead & 255];
            e.t = now;
            e.c = c;
            g_voxEchoHead++;
            continue;
        }
        if (!link || !VoxOn()) continue;
        VoxMsg m;
        memset(&m, 0, sizeof(m));
        NetHeader(m.h, NK_VOX);
        m.kind = c.kind;
        m.pid = c.pid;
        m.ev = c.ev;
        m.node = c.node;
        if (cooplink::SendReliable(&m, sizeof(m)) && c.kind == 1) InterlockedIncrement(&g_voxSent);
    }
    if (!g_echoOn) g_voxEchoTail = g_voxEchoHead;
    while (g_voxEchoTail != g_voxEchoHead && now - g_voxEchoQ[g_voxEchoTail & 255].t >= g_echoDelayMs)
    {
        const VoxCap c = g_voxEchoQ[g_voxEchoTail & 255].c;
        g_voxEchoTail++;
        VoxApply(c.kind, c.pid, c.ev, c.node, true);
    }
    const uintptr_t her = g_partnerChr,
                    pl = LocalPlayer(); // Where the partner is, for the mixer. It eases to it across its next block
    float hp[3], t[16];
    const bool there = her && pl && SafeCopy(her + OFF_CHR_POS, hp, 12) && SafeCopy(pl + 0x400, t, sizeof(t));
    if (there)
    {
        const float me[3] = {t[12], t[13], t[14]}, rt[3] = {t[0], t[1], t[2]}, fw[3] = {t[8], t[9], t[10]};
        float gain = 0, pan = 0, cut = 0, dist = 0;
        coopsfx::Spatial(hp, me, rt, fw, gain, pan, cut, dist);
        coopvox::SetSpatial(gain, pan, cut);
    }
    else if (s_herWas)
        coopvox::StopAll();
    s_herWas = there;
}
static void VoxStatsLine() // Every 30 s
{
    if (!(g_voxPosts | g_voxHerMuted | g_voxRecvTakes)) return;
    printf(
        "[vox] your voice's sounds: %ld posted, %ld sent | her body's own muted %ld, NPCs' left alone %ld | the partner's: %ld takes (%ld played from her, %ld not installed, %ld not of the bank, %ld no sound output, %ld with no body here), %ld ends, %ld bad | ring full %ld, slots full %ld | takes loaded %ld, missing %ld\n",
        (long)g_voxPosts, (long)g_voxSent, (long)g_voxHerMuted, (long)g_voxNpcSkipped, (long)g_voxRecvTakes,
        (long)g_voxPlayed, (long)g_voxNoTake, (long)g_voxNotBank, (long)g_voxNoOut, (long)g_voxNoHer,
        (long)g_voxRecvEnds, (long)g_voxBad, (long)g_voxCapDropped, (long)g_voxTrackFull, coopvox::g_takesLoaded,
        coopvox::g_takesMissing);
}
