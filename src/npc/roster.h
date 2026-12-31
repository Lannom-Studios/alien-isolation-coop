#pragma once
// Makes the client's NPCs the same ones as the host's.
//
// Each machine starts a level from its own save, and its script spawns from its own state. An NPC that only the client
// has would stand there like a statue, because its brain waits for the host's word (copies.h). One that only the host
// has would be invisible on the client, and shoot. So on the client, in a running level:
// * an NPC that the host's stream hasn't named for 20 s goes;
// * an NPC that the host's stream has named for 5 s, with no such character here, is spawned by its own Character node.
//   The host's next record makes it a copy, and a teleport puts it in the host's place.
//
// The engine has room for 18 characters, the player, the partner's body and corpses included (the pool at VA
// 0x16F3348). With none free, the node waits and asks a corpse to go, as in single-player. coop.ini relay_roster = 0
// turns all this off.
#include "core/pins.h"

#define TYPE_CHARACTER 0xC561798Au // The type id of a Character node (from the type's name, as kCmdTypes in copies.h)
#define PIN_SPAWN 0x38BD237Au // Its `spawn` pin
// The state of a Character node: 0 waiting for a free place, 1 and 2 on its way, 3 there, 4 dead, 5 despawned, 6 never
// spawned. State 3 is set once the character is made (VA 0x4D61C0) and lasts as long as it lives, or for good if the
// character goes without the node's own `despawn`.
#define OFF_CNODE_STATE 0xF0
#define OFF_CNODE_ID 0xD4 // The number of the node's character, 0 if it has none
static volatile bool g_rosterOn = true; // coop.ini relay_roster
#define PIN_FINISHED_SPAWNING 0xDEF8F174u // Its `finished_spawning` pin
static volatile long g_rosGone = 0, g_rosAsked = 0, g_rosWaits = 0, g_rosNoNode = 0, g_rosHeldSpawns = 0,
                     g_rosStays = 0, g_rosAtOnce = 0, g_rosTwice = 0;

// ---- named by the host's stream, but not here (main loop, called from BodyOnPacket) ----
struct RosterMiss
{
    uint64_t id64;
    DWORD firstMs, lastMs, askMs;
    int asks;
    bool saidNoNode, saidBusy, wanted;
};
static RosterMiss g_rosMiss[24];
// NPCs that the host sent away shortly after this machine's script had sent them away and asked for them again, as in a
// room that both players leave and come back to (`stayed` in copies.h). The script won't ask for them another time, so
// the next one of the host's is spawned here as soon as its stream names it.
static struct
{
    uint64_t id64;
    DWORD ms;
} g_rosWanted[32];
static int g_rosWantedAt = 0;
static void RosterWanted(uint64_t id64)
{
    g_rosWanted[g_rosWantedAt] = {id64, GetTickCount() | 1};
    g_rosWantedAt = (g_rosWantedAt + 1) & 31;
}
static bool RosterIsWanted(uint64_t id64, DWORD now)
{
    for (const auto& w : g_rosWanted)
        if (w.id64 == id64 && w.ms && MsAge(w.ms, now) < 60000) return true;
    return false;
}
static void RosterNamed(uint64_t id64, bool dead)
{
    if (!g_rosterOn || !id64 || dead) return;
    const DWORD now = GetTickCount();
    RosterMiss* at = nullptr;
    for (RosterMiss& m : g_rosMiss)
    {
        if (m.id64 == id64)
        {
            if (MsAge(m.lastMs, now) > 1000)
            {
                m.firstMs = now;
                m.wanted = RosterIsWanted(id64, now);
                m.asks = 0;
                m.askMs = 0;
            }
            m.lastMs = now;
            return;
        }
        if (!at && (!m.id64 || MsAge(m.lastMs, now) > 60000)) at = &m;
    }
    if (at)
    {
        *at = {};
        at->id64 = id64;
        at->firstMs = at->lastMs = now;
        at->wanted = RosterIsWanted(id64, now);
    }
}
// ---- the request: the main loop asks, the engine thread sends the pin and answers ----
// A character's level handle (chr+0x54) is the handle of its Character node (the entity NPC_LOGIC_DUDE of
// Archetypes\Misc_Subarchetypes\NPC_Logic, in all 19 levels), so that node's own `spawn` pin makes the character. The
// pin's method (VA 0x4905C0) sets the node's state to 0 whatever it was, so with the character alive it would make a
// second one. That is why the pin is sent only if there is no such character here and the node isn't at work on it
// already.
struct RosterAsk
{
    volatile long st;
    uint64_t id64;
    int rc;
    uint32_t node;
};
// st: 0 free, 1 asked, 2 answered.
// rc: 1 the pin was sent, 2 the node is at work on it (node: its state), 3 the character is here now, 0 no such node,
// -1 a fault.
static RosterAsk g_rosAsk = {0, 0, 0, 0};
static uint64_t g_rosOurs[32];
static volatile long g_rosOursN = 0; // The NPCs spawned from here. The script's own spawn would make a second one
static void RosterTick() // Engine thread, on the client
{
    if (g_rosAsk.st != 1) return;
    MemoryBarrier();
    const uint64_t id = g_rosAsk.id64;
    int rc = 0;
    uint32_t st = 99;
    if (FindCharByHandle(id))
        rc = 3;
    else if (const uintptr_t node = NodeOfHandle(id, TYPE_CHARACTER))
    {
        if (!SafeCopy(node + OFF_CNODE_STATE, &st, 4))
            rc = -1;
        else if (st <= 2)
            rc = 2;
        else
        {
            rc = PinDeliver(id, PIN_SPAWN) == 1 ? 1 : -1;
            if (rc == 1)
            {
                bool known = false;
                const long n = g_rosOursN;
                for (long k = 0; k < n && k < 32; k++)
                    if (g_rosOurs[k] == id) known = true;
                if (!known && n < 32)
                {
                    g_rosOurs[n] = id;
                    MemoryBarrier();
                    g_rosOursN = n + 1;
                }
            }
        }
    }
    g_rosAsk.rc = rc;
    g_rosAsk.node = st;
    MemoryBarrier();
    g_rosAsk.st = 2;
}
// Puts a Character node back to what it was before a despawn that was held back. Called in the script's context.
// The node's despawn (VA 0x4BE020) cleared the number of its character and set the state to 5, although the character
// stayed. Without the number, the next `despawn` would ask for nobody, so nothing would be held back, and the `spawn`
// after it would make a second character next to the first. So the number goes back in, and the state is 3 again.
static void RosterNodeHasIt(uint64_t h, uintptr_t c)
{
    const uintptr_t node = NodeOfHandle(h, TYPE_CHARACTER);
    uint32_t had = 0, st = 0, id = 0;
    uintptr_t m = 0, cm = 0;
    if (!node || !SafeCopy(node + OFF_CNODE_ID, &had, 4) || !SafeCopy(node + OFF_CNODE_STATE, &st, 4) || had ||
        st != 5 || !SafeRead(g_base + RVA_MAIN, &m) || !m || !SafeRead(m + OFF_MAIN_CHRMGR, &cm) || !cm)
        return;
    __try
    {
        if (DespawnIdOf(cm + 0xC, c, &id) && id)
        {
            *reinterpret_cast<volatile uint32_t*>(node + OFF_CNODE_ID) = id;
            *reinterpret_cast<volatile uint32_t*>(node + OFF_CNODE_STATE) = 3;
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}
// ---- a spawn by this machine's script of a character that is here already ----
// hPinDispatch (copies.h) asks RosterDropsSpawn about each `spawn` pin. True means that the pin is dropped, because the
// engine would make a second character. That is so for
// * one that was spawned from here (g_rosOurs);
// * one that the host still has and that is a copy here. Mostly the script sent it away before, and its despawn was
//   held back (copies.h). It was never gone, so it just stays, and the script gets the `finished_spawning` that follows
//   any spawn;
// * on either machine, one whose node is making it already (states 1 and 2), or that is there and alive (3). The engine
//   would begin again with another number and make both. Two such pins come when both players take the same step at the
//   same moment, or when the mod asks just before the script does.
// A character that is dead or on its way out doesn't count. Neither does state 3 with nobody there: the node keeps that
// state when the mod took the character away, and the script wants it back.
static bool RosterOnItsWay(const unsigned* node, bool here) // here: its character is in the level, alive, and stays
{
    uintptr_t nd = 0;
    uint32_t ty = 0, st = 0;
    if (!SafeRead((uintptr_t)node[2] + 0xC, &nd) || nd < 0x10000 || !SafeCopy(nd + 0x10, &ty, 4) ||
        ty != TYPE_CHARACTER || !SafeCopy(nd + OFF_CNODE_STATE, &st, 4))
        return false;
    if (st < 1 || st > (here ? 3u : 2u)) return false;
    InterlockedIncrement(&g_rosTwice);
    return true;
}
static bool RosterDropsSpawn(const unsigned* node) // Called in the script's context, inside its __try
{
    if (!g_rosterOn) return false;
    const uint64_t h = HandleObjHandle(node[2]);
    if (!h) return false;
    const uintptr_t c = FindCharByHandle(h);
    const int i = c ? CopyIndex(c) : -1;
    const bool here = c && !ChrDead(c) && !(i >= 0 && g_copy[i].hostGone) && !GoneSince(h, GetTickCount(), 1000);
    if (g_isHost || !here) return RosterOnItsWay(node, here);
    const bool his = i >= 0 && i < COPY_NPCS;
    if (!his || !g_copy[i].despawnHeld)
    {
        const long n = g_rosOursN;
        for (long k = 0; k < n && k < 32; k++)
            if (g_rosOurs[k] == h)
            {
                InterlockedIncrement(&g_rosHeldSpawns);
                return true;
            }
        if (!his) return RosterOnItsWay(node, true);
    }
    g_copy[i].despawnHeld = false;
    g_copy[i].stayed = true;
    InterlockedIncrement(&g_rosStays);
    RosterNodeHasIt(h, c);
    if (const uintptr_t mgr = PinMgr()) FollowFire(mgr, h, 0, PIN_FINISHED_SPAWNING, 0x80000000u);
    return true;
}
// For pool.h: there was no place for the character that this node asked for, so the node goes back to waiting for one.
// Main thread, while the events are flushed.
static void PoolNodeWaits(uint64_t id)
{
    const uintptr_t node = NodeOfHandle(id, TYPE_CHARACTER);
    uint32_t st = 0;
    if (!node || !SafeCopy(node + OFF_CNODE_STATE, &st, 4) || st != 2) return;
    __try
    {
        *reinterpret_cast<volatile uint32_t*>(node + OFF_CNODE_STATE) = 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}
// ---- the main loop ----
static bool InMyView(uintptr_t c) // Within 25 m of this player, in the 120 degrees they face
{
    const uintptr_t me = LocalPlayer();
    float a[3], b[3], yaw = 0.0f;
    if (!me || !SafeCopy(me + OFF_CHR_POS, a, 12) || !SafeCopy(me + OFF_CHR_YAW, &yaw, 4) ||
        !SafeCopy(c + OFF_CHR_POS, b, 12))
        return false;
    const float dx = b[0] - a[0], dz = b[2] - a[2], d = sqrtf(dx * dx + dz * dz);
    if (!(d < 25.0f) || fabsf(b[1] - a[1]) > 4.0f) return false;
    return d < 1.5f || dx * sinf(yaw) + dz * cosf(yaw) > 0.5f * d;
}
struct RosterExtra
{
    uintptr_t chr;
    uint64_t id64;
    DWORD firstMs;
    bool sent;
};
static RosterExtra g_rosExtra[18];
static void RosterPoll(bool live) // Every pass. live: the host is in this level with this client, and alive
{
    static DWORD s_run = 0, s_look = 0;
    static long s_lv = -1;
    const DWORD now = GetTickCount();
    if (s_lv != g_levelVer)
    {
        s_lv = g_levelVer;
        s_run = 0;
        memset(g_rosMiss, 0, sizeof(g_rosMiss));
        memset(g_rosExtra, 0, sizeof(g_rosExtra));
        g_rosOursN = 0;
    }
    if (g_rosAsk.st == 2)
    { // The engine thread's answer
        MemoryBarrier();
        const uint64_t id = g_rosAsk.id64;
        const int rc = g_rosAsk.rc;
        const uint32_t st = g_rosAsk.node;
        g_rosAsk.st = 0;
        for (RosterMiss& m : g_rosMiss)
            if (m.id64 == id)
            {
                if (rc == 1)
                {
                    InterlockedIncrement(&g_rosAsked);
                    printf(
                        "[roster] the host has %016llX, you don't: spawned here by its own node (it was in state %u, time %d)\n",
                        (unsigned long long)id, st, m.asks);
                }
                else if (rc == 2)
                {
                    InterlockedIncrement(&g_rosWaits);
                    m.asks--; // Not counted as a try: the node spawns it when it can
                    if (!m.saidBusy)
                    {
                        m.saidBusy = true;
                        printf("[roster] the host has %016llX, you don't: its node is at it (state %u%s)\n",
                            (unsigned long long)id, st, st ? "" : ": waiting for a free place, 18 characters at most");
                    }
                }
                else if (rc != 3 && !m.saidNoNode)
                {
                    m.saidNoNode = true;
                    InterlockedIncrement(&g_rosNoNode);
                    printf("[roster] !! the host has %016llX, you don't, and its node %s\n", (unsigned long long)id,
                        rc ? "didn't take the spawn" : "isn't in your level's script");
                }
            }
    }
    const bool on = live && g_rosterOn && g_levelRunning && g_partner.running && !PartnerOver() && !WorldStands() &&
                    g_bodyRecvMs && MsAge(g_bodyRecvMs, now) < 2000; // Without its stream the host's NPCs are unknown
    if (!on)
    {
        s_run = 0;
        for (RosterMiss& m : g_rosMiss) m.id64 = 0;
        for (RosterExtra& x : g_rosExtra) x.chr = 0;
        return;
    } // Every wait starts again
    if (!s_run) s_run = now | 1;
    const bool look = now - s_look >= 500;
    if (look) s_look = now;
    // The host's NPCs that are missing here.
    if (g_rosAsk.st == 0)
        for (RosterMiss& m : g_rosMiss)
        {
            if (!m.id64 || MsAge(m.lastMs, now) > 1000 || m.asks >= 3 || (m.askMs && MsAge(m.askMs, now) < 10000))
                continue;
            if (!m.wanted && (!look || MsAge(s_run, now) <= 10000 || MsAge(m.firstMs, now) < 5000)) continue;
            // The host's last sample of an NPC it has just sent away can arrive after the message that it is gone.
            if (m.wanted && MsAge(m.firstMs, m.lastMs) < 200) continue;
            // It is here: the host's next record makes it a copy. A wanted one can be the old one, on its way out.
            if (FindCharByHandle(m.id64)) continue;
            if (m.wanted && !m.asks) InterlockedIncrement(&g_rosAtOnce);
            m.askMs = now | 1;
            m.asks++;
            g_rosAsk.id64 = m.id64;
            MemoryBarrier();
            g_rosAsk.st = 1;
            break;
        }
    if (!look) return;
    // The NPCs here that the host doesn't have: no copies, not named by its stream, and not in a scripted animation of
    // this machine's own. After 20 s they go, by the last step of a despawn alone (DespawnQueue with held = true): this
    // machine's script isn't told, and the Character node can spawn the NPC again. One within 25 m in front of this
    // player stays up to 2 minutes: the host may be only a trigger box behind, and once its NPC appears, this one
    // becomes the copy of it.
    uintptr_t m = 0, cm = 0, arr = 0;
    uint32_t n = 0;
    if (!SafeRead(g_base + RVA_MAIN, &m) || !m || !SafeRead(m + OFF_MAIN_CHRMGR, &cm) || !cm ||
        !SafeRead(cm + OFF_CHRMGR_NPCS, &arr) || !arr || !SafeCopy(cm + OFF_CHRMGR_NPCCOUNT, &n, 4))
        return;
    if (n > 64) n = 64;
    uintptr_t seen[18];
    int seenN = 0;
    for (uint32_t k = 0; k < n; k++)
    {
        uintptr_t c = 0;
        uint64_t id = 0;
        if (!SafeRead(arr + k * 4, &c) || !PreHeldChr(c) || CopyIndex(c) >= 0 ||
            !SafeCopy(c + OFF_CHR_LEVELHANDLE, &id, 8) || !id || ChrDead(c))
            continue;
        bool named = false;
        for (const RosterMiss& x : g_rosMiss)
            if (x.id64 == id && MsAge(x.lastMs, now) < 5000) named = true;
        uintptr_t act = 0;
        uint8_t aty = 0;
        if (SafeRead(c + OFF_CHR_ACTION, &act) && act) SafeCopy(act + 0x1A, &aty, 1);
        if (named || aty == 18) continue;
        if (seenN < 18) seen[seenN++] = c;
        RosterExtra* e = nullptr;
        for (RosterExtra& x : g_rosExtra)
            if (x.chr == c && x.id64 == id) e = &x;
        if (!e)
        {
            for (RosterExtra& x : g_rosExtra)
                if (!x.chr)
                {
                    x = {c, id, now, false};
                    break;
                }
            continue;
        }
        if (e->sent || MsAge(e->firstMs, now) < 20000 || MsAge(s_run, now) < 20000 ||
            (MsAge(e->firstMs, now) < 120000 && InMyView(c)))
            continue;
        e->sent = true;
        char nm[17] = "";
        SafeCopy(c + OFF_CHR_NAME, nm, 16);
        for (int j = 0; j < 16; j++)
            if (nm[j] && (nm[j] < 32 || nm[j] > 126))
            {
                nm[j] = 0;
                break;
            }
        printf("[roster] %s (%016llX) is only in your level, the host doesn't have it (20 s): it goes\n",
            nm[0] ? nm : "?", (unsigned long long)id);
        GoneNote(id);
        DespawnQueue(c, true, id);
        InterlockedIncrement(&g_rosGone);
    }
    for (RosterExtra& x : g_rosExtra)
    {
        if (!x.chr) continue;
        bool there = false;
        for (int j = 0; j < seenN; j++)
            if (seen[j] == x.chr) there = true;
        if (!there) x.chr = 0;
    }
}
// ---- a character whose files don't come, on both machines ----
// The engine makes a character once its animation set, skeleton and model are loaded (VA 0x7A76E0, each frame). If one
// of them never comes, the character waits for good and nothing says so. The log does, after 20 s.
// The character manager has 36 places. In each: +0 its state (0: only described), byte +0x14 whether it still waits for
// the files, +0x18 the clip database of its animation set, +0x84 the set's name, +0x98 the character's level handle.
#define OFF_CHRMGR_PLACES 0x230
#define CHR_PLACE_SIZE 0x1D0
static volatile long g_spawnStuck = 0;
static void SpawnWatch(DWORD now) // Main loop
{
    static DWORD s_at = 0, s_since[36];
    static uint64_t s_id[36];
    static bool s_said[36];
    if (s_at && MsAge(s_at, now) < 1000) return;
    s_at = now | 1;
    uintptr_t m = 0, cm = 0;
    if (WorldStands())
    {
        memset(s_since, 0, sizeof(s_since));
        return;
    } // A movie or a menu: nothing is loaded meanwhile
    if (!SafeRead(g_base + RVA_MAIN, &m) || !m || !SafeRead(m + OFF_MAIN_CHRMGR, &cm) || !cm) return;
    for (int k = 0; k < 36; k++)
    {
        uint32_t p[0xA0 / 4];
        uint64_t id = 0;
        const bool got = SafeCopy(cm + OFF_CHRMGR_PLACES + k * CHR_PLACE_SIZE, p, sizeof(p));
        if (got) memcpy(&id, p + 0x98 / 4, 8);
        if (!got || p[0] != 0 || !(p[0x14 / 4] & 0xFF) || !id || !p[0x84 / 4])
        {
            s_since[k] = 0;
            continue;
        }
        if (!s_since[k] || s_id[k] != id)
        {
            s_since[k] = now | 1;
            s_id[k] = id;
            s_said[k] = false;
            continue;
        }
        if (s_said[k] || MsAge(s_since[k], now) < 20000) continue;
        s_said[k] = true;
        InterlockedIncrement(&g_spawnStuck);
        int st = -1;
        if (p[0x18 / 4] >= 0x10000) SafeCopy(p[0x18 / 4] + ANIM_SET_STATE, &st, 4);
        int used = 0, size = 0;
        AnimDbPool(&used, &size);
        printf(
            "[chars] !! %s%016llX has waited 20 s for its files and isn't made: its animation set %08X is %s; the sets' memory holds %d of %d KB\n",
            id == kPartnerHandle ? "the partner's body " : "", (unsigned long long)id, p[0x84 / 4],
            st == 3   ? "in (so its model or skeleton isn't)"
            : st == 0 ? "NOT loaded"
            : st < 0  ? "not known"
                      : "on its way",
            used >> 10, size >> 10);
    }
}
static void RosterStatsLine() // Main loop, with the regular lines every 30 s
{
    if (g_rosTwice) printf("[roster] a second spawn of somebody already on the way, let go: %ld\n", (long)g_rosTwice);
    if (!(g_rosGone | g_rosAsked | g_rosWaits | g_rosNoNode | g_rosHeldSpawns | g_rosStays | g_goneNoCopy)) return;
    printf(
        "[roster] only here, gone: %ld | the host's, spawned here: %ld (its node busy or no free place %ld, no such node %ld, a second spawn by your script let go %ld, one it had sent away stays %ld, wanted again and asked for at once %ld) | the host's despawns of ones not yet copies: %ld\n",
        (long)g_rosGone, (long)g_rosAsked, (long)g_rosWaits, (long)g_rosNoNode, (long)g_rosHeldSpawns, (long)g_rosStays,
        (long)g_rosAtOnce, (long)g_goneNoCopy);
}
