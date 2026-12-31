#pragma once
// The partner's throws, which leave their character's hand in this game.
//
// A throw (VA 0x7D4830 -> 0x7B9500, with the launch data from the player's hand and view) ends in the spawn of the
// throwables manager, VA 0x7B5050. Placing an IED or dropping a lit flare ends in a second one, VA 0x7B5190. Each makes
// an instance of the thrown archetype (Required_Assets\Thrown\*) and fires its spawn_explosive: a real item, with its
// physics, light, noise and the AI's reactions. Only the local player's throws and placements call the two. So each
// machine captures its own player's and sends the item, the spawn's offset from the player, its rotation, velocity and
// time left, and the other machine makes the same call at the partner's body, for the items without an explosion
// (kThrowItems).
// The engine's own throw action (THROW_READY_ITEM, 0x19) is for the player only and isn't used. For every item, the
// arm's motion is a clip in the partner's samples (the item actions in partner.h).
//
// The hooks run on the engine thread and only use rings and counters. coop.ini relay_throws = 0 on either machine
// switches this off for both. The echo test plays this player's own throws from the partner's body, after the echo's
// delay.
#include "partner/partner.h"
#include "world/bus.h" // g_busWatchUntil: the watch on the hits after a throw

// VA 0x7B5050 __thiscall(mgr, const float mat[12], const float vel[3], float 15.0, const char* name, float timeLeft)
// ret 0x14: a thrown item. mat is 3x4, with the position in its last column
#define RVA_THROW_SPAWN 0x3B5050
// VA 0x7B5190 __thiscall(mgr, const float mat[12], const char* name, float timeLeft) ret 0xC: a placed or dropped item
#define RVA_PLACE_SPAWN 0x3B5190
#define RVA_THROW_MGR 0x12F0DE4 // VA 0x16F0DE4: pointer to the throwables manager
// VA 0x70F310 __thiscall(ai = *(Main+0x5C), thrower = the character's vfunc +0x1C, category 3, pos) ret 0xC: warns the
// NPCs that are fighting the thrower
#define RVA_IED_NOTIFY 0x30F310
enum ThrowItem : uint8_t
{
    TI_NONE,
    TI_FLARE,
    TI_NOISEMAKER,
    TI_FLASHBANG,
    TI_SMOKE_BOMB,
    TI_PIPE_BOMB,
    TI_MOLOTOV,
    TI_EMP_MINE,
    TI_EXPLOSIVE_MINE,
    TI_INCENDIARY_MINE,
    TI_N
};
// Which items leave the partner's hand. An item whose archetype carries an explosion
// (Required_Assets\Explosion\Explosion_Base, with an ammo type that hits whatever it reaches: GRENADE_HE, _FIRE, _STUN,
// _SMOKE, EMP_BURST_LARGE) doesn't: its hits already reach the other machine over the bus, from the thrower's game, and
// a second blast would deal them again, past the friendly fire scale. A placed item whose archetype can be taken back
// (the prompt of the placed noisemaker: DEL_TimeToPlacedDetonation -> PlayerTriggerBox_1 -> AddToInventory_2) doesn't
// either, because this player could take the partner's copy, a second one. That leaves the flare, thrown or dropped,
// and the thrown noisemaker.
static const struct
{
    const char* key;
    const char* thrown;
    bool relayThrow, relayPlace;
} kThrowItems[TI_N] = {{"", nullptr, false, false}, {"flare", "Thrown\\flare", true, true},
    {"noisemaker", "Thrown\\noisemaker", true, false}, {"flashbang", "Thrown\\flashbang", false, false},
    {"smoke_bomb", "Thrown\\smoke_bomb", false, false}, {"pipe_bomb", "Thrown\\pipe_bomb", false, false},
    {"molotov_cocktail", "Thrown\\molotov_cocktail", false, false}, {"emp_mine", "Thrown\\emp_mine", false, false},
    {"explosive_mine", "Thrown\\explosive_mine", false, false},
    {"incendiary_mine", "Thrown\\incendiary_mine", false, false}};
static inline bool ThrowRelayed(uint8_t kind, uint8_t item)
{
    return item > TI_NONE && item < TI_N && (kind ? kThrowItems[item].relayPlace : kThrowItems[item].relayThrow);
}
#pragma pack(push, 1)
struct ThrowMsg
{
    NetHdr h;
    uint8_t kind, item, cat, pad;
    float off[3], rot[9], vel[3], timeLeft;
}; // kind: 0 thrown, 1 placed or dropped. off: the spawn's place relative to the player. cat: the ready item's category
#pragma pack(pop)
typedef void(__fastcall* tThrowSpawn)(
    void* mgr, void* edx, const float* mat, const float* vel, float k, const char* name, float timeLeft);
typedef void(__fastcall* tPlaceSpawn)(void* mgr, void* edx, const float* mat, const char* name, float timeLeft);
typedef void(__fastcall* tIedNotify)(void* ai, void* edx, uintptr_t thrower, int cat, const float* pos);
static tThrowSpawn oThrowSpawn = nullptr;
static tPlaceSpawn oPlaceSpawn = nullptr;
static __declspec(thread) bool t_herThrow = false; // This module's own call for the partner: not captured again
struct ThrowCap
{
    ThrowMsg m;
    char name[48];
};
#define THROW_RING 16
static ThrowCap g_thCap[THROW_RING];
static volatile long g_thCapHead = 0, g_thCapTail = 0, g_thCapLock = 0; // This player's: engine thread -> main loop
static ThrowMsg g_thIn[THROW_RING];
static volatile long g_thInHead = 0, g_thInTail = 0; // The partner's: main loop -> engine thread
static volatile long g_thCaptured = 0, g_thCapFull = 0, g_thSent = 0, g_thRecv = 0, g_thLaunched = 0, g_thNoBody = 0,
                     g_thSkipped = 0, g_thFaults = 0, g_thWarned = 0, g_thInFull = 0;
static volatile long g_thKept = 0; // This player's throws that aren't sent (kThrowItems)

static uint8_t ThrowItemOf(const char* s)
{
    if (!s || !*s) return TI_NONE;
    for (int k = TI_N - 1; k >= 1; k--)
        if (strstr(s, kThrowItems[k].key)) return (uint8_t)k;
    return TI_NONE;
}
// Engine thread, no I/O: one throw or placement of this player's
static void ThrowCapture(int kind, const float* mat, const float* vel, const char* name, float timeLeft)
{
    const uintptr_t pl = LocalPlayer();
    if (!pl || !mat) return;
    ThrowCap n;
    memset(&n, 0, sizeof(n)); // Everything is read first, so that nothing that can fault runs under the ring's lock
    float mm[12], vv[3] = {0, 0, 0};
    if (!SafeCopy(reinterpret_cast<uintptr_t>(mat), mm, sizeof(mm)) ||
        (vel && !SafeCopy(reinterpret_cast<uintptr_t>(vel), vv, sizeof(vv))))
    {
        InterlockedIncrement(&g_thFaults);
        return;
    }
    if (name) SafeCopy(reinterpret_cast<uintptr_t>(name), n.name, sizeof(n.name) - 1);
    n.m.kind = (uint8_t)kind;
    n.m.item = ThrowItemOf(n.name);
    uintptr_t m = 0, inv = 0, def = 0;
    uint32_t cat = 0; // The category of the ready item (3 = an IED, for the warning to the NPCs)
    if (SafeRead(g_base + RVA_MAIN, &m) && m && SafeRead(m + 0x44, &inv) && inv && SafeRead(inv + 0x3BC8, &def) &&
        def >= 0x10000)
        SafeCopy(def + 0x0C, &cat, 4);
    n.m.cat = (uint8_t)cat;
    float p[3] = {0, 0, 0};
    SafeCopy(pl + OFF_CHR_POS, p, 12);
    n.m.off[0] = mm[3] - p[0];
    n.m.off[1] = mm[7] - p[1];
    n.m.off[2] = mm[11] - p[2];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) n.m.rot[i * 3 + j] = mm[i * 4 + j];
    n.m.vel[0] = vv[0];
    n.m.vel[1] = vv[1];
    n.m.vel[2] = vv[2];
    n.m.timeLeft = timeLeft;
    g_busWatchUntil = GetTickCount() + 8000; // The hits after any throw of this player's are noted for 8 s (bus.h)
    while (InterlockedExchange(&g_thCapLock, 1)) YieldProcessor();
    const long h = g_thCapHead;
    if (h - g_thCapTail >= THROW_RING)
    {
        InterlockedExchange(&g_thCapLock, 0);
        InterlockedIncrement(&g_thCapFull);
        return;
    }
    g_thCap[h & (THROW_RING - 1)] = n;
    MemoryBarrier();
    g_thCapHead = h + 1;
    InterlockedExchange(&g_thCapLock, 0);
    InterlockedIncrement(&g_thCaptured);
}
static void __fastcall hThrowSpawn(
    void* mgr, void* edx, const float* mat, const float* vel, float k, const char* name, float timeLeft)
{
    if (ThrowsOn() && !t_herThrow)
    {
        __try
        {
            ThrowCapture(0, mat, vel, name, timeLeft);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            InterlockedIncrement(&g_thFaults);
        }
    }
    oThrowSpawn(mgr, edx, mat, vel, k, name, timeLeft);
}
static void __fastcall hPlaceSpawn(void* mgr, void* edx, const float* mat, const char* name, float timeLeft)
{
    if (ThrowsOn() && !t_herThrow)
    {
        __try
        {
            ThrowCapture(1, mat, nullptr, name, timeLeft);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            InterlockedIncrement(&g_thFaults);
        }
    }
    oPlaceSpawn(mgr, edx, mat, name, timeLeft);
}
static int InstallThrowHooks(GameBase base) // Returns bits: 1 the throw, 2 the placement
{
    // Both begin with mov eax,fs:[0]; push -1; push <SEH handler, relocated>; push eax; mov fs:[0],esp. The bytes
    // before and after the handler are checked.
    static const unsigned char tA[] = {0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x6A, 0xFF},
                               tB[] = {0x56, 0x57, 0x33, 0xC0, 0x8D, 0x51, 0x04, 0x8D}; // at 0, +0x15
    static const unsigned char pA[] = {0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x6A, 0xFF},
                               pB[] = {0x83, 0xEC, 0x0C, 0x33, 0xC0, 0x8D, 0x51, 0x04}; // at 0, +0x15
    int r = 0;
    LPVOID t = reinterpret_cast<LPVOID>(base + RVA_THROW_SPAWN), p = reinterpret_cast<LPVOID>(base + RVA_PLACE_SPAWN);
    if (BytesAt((uintptr_t)t, tA, 8) && BytesAt((uintptr_t)t + 0x15, tB, 8) &&
        MH_CreateHook(t, &hThrowSpawn, reinterpret_cast<LPVOID*>(&oThrowSpawn)) == MH_OK && MH_EnableHook(t) == MH_OK)
        r |= 1;
    if (BytesAt((uintptr_t)p, pA, 8) && BytesAt((uintptr_t)p + 0x15, pB, 8) &&
        MH_CreateHook(p, &hPlaceSpawn, reinterpret_cast<LPVOID*>(&oPlaceSpawn)) == MH_OK && MH_EnableHook(p) == MH_OK)
        r |= 2;
    return r;
}

// ---- the main loop: this player's throws go out (in the echo test back to this machine), the partner's come in ----
struct ThrowEcho
{
    DWORD due;
    ThrowMsg m;
};
static ThrowEcho g_thEcho[THROW_RING];
static unsigned g_thEchoHead = 0, g_thEchoTail = 0;
static void ThrowFile(const ThrowMsg& m) // Main loop: one of the partner's throws, for the engine thread
{
    InterlockedIncrement(&g_thRecv);
    if (m.kind > 1 || !ThrowRelayed(m.kind, m.item) || !BodyFinite(m.off, 3, 10.0f) || !BodyFinite(m.rot, 9, 1.5f) ||
        !BodyFinite(m.vel, 3, 200.0f) || !BodyFinite(&m.timeLeft, 1, 1000.0f))
    {
        InterlockedIncrement(&g_thSkipped);
        return;
    } // Not an item that leaves the partner's hand, or not a sane spawn
    if (g_thInHead - g_thInTail >= THROW_RING)
    {
        InterlockedIncrement(&g_thInFull);
        return;
    }
    g_thIn[g_thInHead & (THROW_RING - 1)] = m;
    MemoryBarrier();
    g_thInHead++;
    static int s_said = 0;
    if (s_said < 6)
    {
        s_said++;
        printf("[throw] the partner %s %s (category %u, %.1f m/s) -> from her hand here%s\n",
            m.kind ? "placed / dropped" : "threw", kThrowItems[m.item].key, (unsigned)m.cat,
            sqrtf(m.vel[0] * m.vel[0] + m.vel[1] * m.vel[1] + m.vel[2] * m.vel[2]),
            g_isHost && m.cat == 3 && !m.kind ? " (your NPCs fighting her are warned)" : "");
    }
}
static void ThrowOnPacket(const unsigned char* p, int n)
{
    if (n < (int)sizeof(ThrowMsg))
    {
        InterlockedIncrement(&g_netShort);
        return;
    }
    if (g_echoOn || !ThrowsOn()) return; // The echo test plays only this machine's own throws
    ThrowMsg m;
    memcpy(&m, p, sizeof(m));
    ThrowFile(m);
}
static void ThrowPump(bool link) // Main loop
{
    while (g_thCapTail != g_thCapHead)
    {
        ThrowCap c = g_thCap[g_thCapTail & (THROW_RING - 1)];
        MemoryBarrier();
        g_thCapTail++;
        static int s_said = 0;
        const bool rel = ThrowRelayed(c.m.kind, c.m.item);
        if (!rel) InterlockedIncrement(&g_thKept);
        const float d = sqrtf(c.m.off[0] * c.m.off[0] + c.m.off[1] * c.m.off[1] + c.m.off[2] * c.m.off[2]),
                    v = sqrtf(c.m.vel[0] * c.m.vel[0] + c.m.vel[1] * c.m.vel[1] + c.m.vel[2] * c.m.vel[2]);
        if (s_said < 6)
        {
            s_said++;
            printf("[throw] you %s '%s' (%s, category %u) %.2f m from you, %.1f m/s, time left %.2f s -> %s\n",
                c.m.kind ? "placed / dropped" : "threw", c.name,
                c.m.item ? kThrowItems[c.m.item].key : "not an item this build knows", (unsigned)c.m.cat, d, v,
                c.m.timeLeft,
                !c.m.item  ? "not sent"
                : !rel     ? (c.m.kind && kThrowItems[c.m.item].relayThrow
                                     ? "stays your own (a placed one can be taken back: her copy would be a second)"
                                     : "stays your own (its hits reach the partner with the script messages)")
                : g_echoOn ? "her hand here, the echo's delay later"
                : link     ? "sent"
                           : "not sent (no partner in your level)");
        }
        if (!rel || !ThrowsOn()) continue; // ThrowsOn: it may have been switched off on one machine since
        NetHeader(c.m.h, NK_THROW);
        if (g_echoOn)
        {
            if (g_thEchoHead - g_thEchoTail < THROW_RING)
            {
                ThrowEcho& e = g_thEcho[g_thEchoHead % THROW_RING];
                e.due = GetTickCount() + g_echoDelayMs;
                e.m = c.m;
                g_thEchoHead++;
            }
        }
        else if (link && cooplink::SendReliable(&c.m, sizeof(c.m)))
            InterlockedIncrement(&g_thSent);
    }
    const DWORD now = GetTickCount();
    while (g_thEchoTail != g_thEchoHead && (int32_t)(now - g_thEcho[g_thEchoTail % THROW_RING].due) >= 0)
    {
        ThrowFile(g_thEcho[g_thEchoTail % THROW_RING].m);
        g_thEchoTail++;
    }
    {
        static long s_ia = 0;
        static int s_said = 0;
        const long n = g_itemAnims; // The arm's motion: the item actions that partner.h puts into the samples
        if (n != s_ia)
        {
            s_ia = n;
            const long c = g_itemAnimLast;
            if (s_said < 6)
            {
                s_said++;
                printf("[throw] you %s -- her body plays %s for it%s\n",
                    c == 0   ? "throw"
                    : c == 1 ? "strike a flare"
                    : c == 2 ? "use a medkit"
                    : c == 3 ? "place an IED"
                             : "swing the jack",
                    c >= 0 && c < 6 ? kItemClips[c].part[0] : "?",
                    g_echoOn ? " (the echo's delay later)"
                    : link   ? ""
                             : " (once the partner is in your level)");
            }
        }
    }
}
static void ThrowStatsLine() // Part of the statistics logged every 30 s
{
    if (!(g_thCaptured | g_thRecv | g_itemAnims)) return;
    printf(
        "[throw] yours %ld (sent %ld, your own %ld, ring full %ld), your item actions %ld | the partner's %ld: from her hand %ld, no body here %ld, skipped %ld, queue full %ld | your NPCs warned %ld | faults %ld\n",
        (long)g_thCaptured, (long)g_thSent, (long)g_thKept, (long)g_thCapFull, (long)g_itemAnims, (long)g_thRecv,
        (long)g_thLaunched, (long)g_thNoBody, (long)g_thSkipped, (long)g_thInFull, (long)g_thWarned, (long)g_thFaults);
}

// ---- the engine thread: the partner's throws leave the character's hand ----
static void ThrowTick()
{
    while (g_thInTail != g_thInHead)
    {
        const ThrowMsg t = g_thIn[g_thInTail & (THROW_RING - 1)];
        MemoryBarrier();
        g_thInTail++;
        const uintptr_t her = g_partnerChr;
        if (!her)
        {
            InterlockedIncrement(&g_thNoBody);
            continue;
        }
        uintptr_t mgr = 0;
        if (!oThrowSpawn || !oPlaceSpawn || !SafeRead(g_base + RVA_THROW_MGR, &mgr) || mgr < 0x10000)
        {
            InterlockedIncrement(&g_thSkipped);
            continue;
        }
        float hp[3];
        if (!SafeCopy(her + OFF_CHR_POS, hp, 12))
        {
            InterlockedIncrement(&g_thNoBody);
            continue;
        }
        float m[12];
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++) m[i * 4 + j] = t.rot[i * 3 + j];
        m[3] = hp[0] + t.off[0];
        m[7] = hp[1] + t.off[1];
        m[11] = hp[2] + t.off[2];
        t_herThrow = true;
        __try
        {
            if (t.kind == 0)
                oThrowSpawn(
                    reinterpret_cast<void*>(mgr), nullptr, m, t.vel, 15.0f, kThrowItems[t.item].thrown, t.timeLeft);
            else
                oPlaceSpawn(reinterpret_cast<void*>(mgr), nullptr, m, kThrowItems[t.item].thrown, t.timeLeft);
            InterlockedIncrement(&g_thLaunched);
            g_busWatchUntil = GetTickCount() + 8000;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            InterlockedIncrement(&g_thFaults);
        }
        t_herThrow = false;
        if (g_isHost && t.cat == 3 && t.kind == 0)
        {
            // The host warns its NPCs that are fighting the partner, as the engine does after the player's own throw.
            // None of the items that are sent has category 3.
            __try
            {
                uintptr_t main = 0, ai = 0, vt = 0, fn = 0;
                if (SafeRead(g_base + RVA_MAIN, &main) && main && SafeRead(main + 0x5C, &ai) && ai >= 0x10000 &&
                    SafeRead(her, &vt) && vt >= 0x10000 && SafeRead(vt + 0x1C, &fn) && fn >= 0x10000)
                {
                    const uintptr_t thrower = reinterpret_cast<uintptr_t(__fastcall*)(void*, void*)>(fn)(
                        reinterpret_cast<void*>(her), nullptr);
                    const float pos[3] = {m[3], m[7], m[11]};
                    reinterpret_cast<tIedNotify>(g_base + RVA_IED_NOTIFY)(
                        reinterpret_cast<void*>(ai), nullptr, thrower, 3, pos);
                    InterlockedIncrement(&g_thWarned);
                }
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                InterlockedIncrement(&g_thFaults);
            }
        }
    }
}
