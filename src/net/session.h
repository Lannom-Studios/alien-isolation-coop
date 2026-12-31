#pragma once
// The messages between the two machines, over the link (link.h) to the lobby's partner.
//
// Every packet starts with a NetHdr: the magic "AIRL", the sender's build and a kind. A packet from another build is
// dropped, and the log says so once, because two different builds can't play together. Most kinds belong to other
// modules, and SessionOnPacket hands them over.
//
// This file also sends the status, once a second and at once when its level, its stage or the player's life changes:
// the level, whether the player exists, their position and zone, the machine's role, how far a level's start is, and
// which parts of the mod are on. The lobby's owner is the host (set in the main loop).
#include "net/lobby.h"
#include "core/files.h"

#define NET_MAGIC 0x4C524941u // "AIRL"
enum NetKind : uint8_t
{
    NK_STATUS = 1,
    NK_CHARS_REL = 10,
    NK_CHARS_UNREL = 11,
    NK_KEYFRAME = 12,
    NK_BODY = 13,
    NK_PBODY = 14,
    NK_PANIM = 15,
    NK_BUS = 16,
    NK_WEV = 17,
    NK_VOICE = 18,
    NK_FOLLOW = 19,
    NK_NOISE = 20,
    NK_HEALTH = 21,
    NK_SPECCAM = 22,
    NK_THROW = 23,
    NK_SFX = 24,
    NK_VOX = 25,
    NK_LOOT = 26,
    NK_PICKUP = 27,
    NK_DOOR = 29,
    NK_MENACE = 28,
    NK_SPOT = 30,
    NK_HIDE = 31,
    NK_WAIT = 32
};
// What the kinds carry: 10 to 13 the characters, 14 and 15 the partner's body and the requests for its scripted
// animations, 16 the game's own request and event bus, 17 the NPCs' weapons, 18 the partner's voice, 19 what the host's
// NPCs do to the level's script, 20 the client's noises, 21 health changes, 22 the camera for a partner who watches, 23
// throws, 24 the tracker's sounds, 25 vocal sounds, 26 and 27 containers and pickups, 28 the menace that the client's
// screen gives to the host's Alien, 29 doors, 30 the random items, 31 the hiding places, 32 what waits for both
// players. The functions below take them in, each in the file named behind it.
static void CharsOnPacket(const unsigned char* p, int n); // chars.h
static void CharsOnKeyframeAsk(); // chars.h
static void BodyOnPacket(const unsigned char* p, int n); // body.h
static void PartnerOnBody(const unsigned char* p, int n); // partner.h
static void PartnerOnAnim(const unsigned char* p, int n); // partner.h
static void BusOnPacket(const unsigned char* p, int n); // bus.h
static void WevOnPacket(const unsigned char* p, int n); // weapons.h
static void VoiceOnPacket(const unsigned char* p, int n); // voicelink.h
static void FollowOnPacket(const unsigned char* p, int n); // follow.h
static void NoiseOnPacket(const unsigned char* p, int n); // noise.h
static void HealthOnPacket(const unsigned char* p, int n); // health.h
static void SpectateOnPacket(const unsigned char* p, int n); // spectate.h
static void ThrowOnPacket(const unsigned char* p, int n); // throw.h
static void TrackerOnPacket(const unsigned char* p, int n); // tracker.h
static void VoxOnPacket(const unsigned char* p, int n); // vox.h
static void ItemsOnLootPacket(const unsigned char* p, int n); // items.h
static void ItemsOnPickPacket(const unsigned char* p, int n); // items.h
static void SpotsOnPacket(const unsigned char* p, int n); // spots.h
static void DoorsOnPacket(const unsigned char* p, int n); // doors.h
static void MenaceOnPacket(const unsigned char* p, int n); // menace.h
static void HidesOnPacket(const unsigned char* p, int n); // hides.h
static void WaitsOnPacket(const unsigned char* p, int n); // waits.h
static volatile bool g_specOn = false; // this player is dead and watches the partner (spectate.h)
#pragma pack(push, 1)
struct NetHdr
{
    uint32_t magic;
    uint16_t build;
    uint8_t kind;
    uint8_t ver;
};
struct StatusMsg
{
    NetHdr h;
    char level[32];
    uint8_t inLevel, host, busMode, followMode;
    float pos[3];
    uint32_t sendMs, zone;
    uint8_t dead, spect, running, layers, layers2, stage;
};
// The status:
// busMode, followMode  coop.ini bus_bridge and world_follow
// zone                 the player's zone
// dead, spect          the player is dead (its health component's state is 4); the player watches the partner
// running              the level's script runs (inLevel only says that the player exists)
// layers               bit 0 relay_nodes, 1 relay_world, 2 relay_throws, 3 relay_tracker, 4 relay_vox, 5 relay_items,
//                      6 relay_spectate, 7 always set
// layers2              bit 0 relay_death_sync, 1 relay_doors, 2 relay_melee, 3 relay_spots, 4 this player watches the
//                      partner's death, 5 this player is dead or at the game over, 6 relay_hides, 7 always set
// stage                how far the level's start is (STAGE_*, 3 bits), and the start lines passed in this load (5 bits)
// The layers are the parts of the mod that this machine has on. A part that works between the two machines runs only if
// both have it on, so a mismatch turns it off on both instead of breaking one side.
enum : uint8_t
{
    STAGE_NONE = 0,
    STAGE_LOADING,
    STAGE_LINE,
    STAGE_PLAYING,
    STAGE_OVER
}; // at the menu; loading a level or a checkpoint; loaded, at a start line; playing; its game over is up (startline.h)
// g_startLines: the start lines this machine has passed in this load. A Continue has two of them, one after the other.
static volatile uint8_t g_myStage = STAGE_NONE, g_startLines = 0;
// How often this machine's world has ended for a load: another level, or a checkpoint of the same level, which leaves
// g_levelVer as it is. The start lines count it (`load`), because every load comes by one of them. That there is no
// player isn't enough: a script that puts them into another suit builds their character anew, and the world goes on.
static volatile long g_loads = 0;
static volatile bool g_played = false, // Whether this world has been played, so that the next load ends it
    g_linesIn = false; // The hooks at both start lines are in (startline.h). Otherwise the main loop counts
static void StageIs(uint8_t s, bool load = false) // called by the main loop and by the engine's thread
{
    if (s == STAGE_PLAYING || s == STAGE_OVER)
        g_played = true;
    else if (s != STAGE_NONE && g_played && (load || !g_linesIn))
    {
        g_played = false;
        InterlockedIncrement(&g_loads);
    }
    g_myStage = s;
}
static inline long WorldVer()
{
    return (long)(((uint32_t)g_levelVer << 16) + ((uint32_t)g_loads & 0xFFFF));
} // the number of the current world: what came in under another one and still waits belongs to the world before a load
static uint8_t StageByte()
{
    return (uint8_t)((g_myStage & 7) | ((g_startLines & 31) << 3));
}
static volatile bool g_nodesOn = true; // coop.ini relay_nodes: the game's own multiplayer nodes are bridged
static volatile bool g_worldOn = true; // coop.ini relay_world: the shared world (bus.h)
static volatile bool g_partnerNodesOn = true, g_partnerWorldOn = true; // the partner's, from their status
// coop.ini relay_throws, relay_tracker and relay_vox (for throw.h, tracker.h and vox.h), here and at the partner's
static volatile bool g_throwOn = true, g_trkOn = true, g_voxOn = true;
static volatile bool g_partnerThrowsOn = true, g_partnerTrkOn = true, g_partnerVoxOn = true;
static inline bool ThrowsOn()
{
    return g_throwOn && g_partnerThrowsOn;
} // each of them runs only if both machines have it on
static inline bool TrkOn()
{
    return g_trkOn && g_partnerTrkOn;
}
static inline bool VoxOn()
{
    return g_voxOn && g_partnerVoxOn;
}
// The pairs from here on are one part of the mod each: whether it is on here (its coop.ini key is set and all its hooks
// are in), and whether it is on at the partner's (from the status). This one is coop.ini relay_items.
static volatile bool g_itemsCfg = true, g_partnerItemsOn = true;
static inline bool ItemsOn()
{
    return g_itemsCfg && g_partnerItemsOn;
}
static volatile bool g_doorsCfg = false,
                     g_partnerDoorsOn = true; // coop.ini relay_doors
static inline bool DoorsOn()
{
    return g_doorsCfg && g_partnerDoorsOn;
}
static volatile bool g_spotsCfg = false,
                     g_partnerSpotsOn = false; // coop.ini relay_spots
static volatile bool g_hidesCfg = false,
                     g_partnerHidesOn = false; // coop.ini relay_hides
static inline bool HidesOn()
{
    return g_hidesCfg && g_partnerHidesOn;
}
static volatile bool g_specCfg = false,
                     g_partnerSpecOn = false; // coop.ini relay_spectate (spectate.h)
static inline bool SpectateBoth()
{
    return g_specCfg && g_partnerSpecOn;
} // spectating needs both on; otherwise a death is a game over for both (spectate.h)
static volatile bool g_dsCfg = false,
                     g_partnerDsOn = true; // coop.ini relay_death_sync (with Character::Kill hooked)
static volatile bool g_selfOver = false; // this player died or got the game over and isn't back yet (SelfOverPoll)
static volatile DWORD g_dsHold = 0; // since when the game over waits here for the partner to see the death (0: not)
// Since when this player watches the partner's death to its end (0: not). The status says so, because the dead player's
// game over waits for it (spectate.h).
static volatile DWORD g_dsWatch = 0;
static volatile bool g_meleeCfg = false,
                     g_partnerMeleeOn = false; // coop.ini relay_melee
static inline bool MeleeOn()
{
    return g_meleeCfg && g_partnerMeleeOn;
} // strikes, grabs and their ends go between the two machines only if both have it on
#pragma pack(pop)
// This level's loader is through (startline.h). What its script does from here on belongs to this world, although the
// player isn't there yet.
static volatile bool g_worldUp = false;
static volatile long g_worldSeq = 0; // how often that has happened: a new level, a reload
static volatile DWORD g_worldMs = 0; // when it last happened
// Set by the main loop: this machine's level is loaded and its script runs. The status carries it, and follow.h keeps
// the partner's zone awake only while it is set.
static volatile bool g_levelRunning = false;

static volatile bool g_isHost = true;
// coop.ini bus_bridge: this machine's, and on the client the host's from its status (-1: not heard yet)
static volatile int g_busCfg = 2, g_busHostMode = -1;
static volatile int g_busClientMode = -1; // on the host: the client's bus_bridge, from its status
static volatile int g_followCfg = 2, g_followHostMode = -1; // coop.ini world_follow here, and the host's
struct Partner
{
    bool seen;
    DWORD lastMs;
    uint16_t build;
    char level[32];
    bool inLevel, host;
    float pos[3];
    volatile uint32_t zone;
    volatile DWORD zoneMs;
    volatile bool dead, spect, running, watch, over;
    volatile uint8_t stage, lines;
}; // zone: for follow.h; dead, spect, watch, over: for spectate.h; running: for nodes.h; stage and lines: startline.h
static Partner g_partner = {};
// A player whose partner has died gets the game over while alive (spectate.h). So "dead" alone doesn't tell whether a
// machine's world is over.
static inline bool PartnerOver()
{
    return g_partner.dead || g_partner.over;
}
// The same for this machine (main loop): its player died or got the game over, and their world isn't back yet. It is
// back when the start is at its last step or the level is playing. A dead player lives again a moment before that, but
// only what the partner sends from then on belongs to the new world.
static void SelfOverPoll()
{
    const uintptr_t me = LocalPlayer();
    uint32_t st = 0;
    const uint8_t s = g_myStage;
    if (s == STAGE_OVER || (me && SafeCopy(me + 0x320 + 0xC, &st, 4) && st == 4))
        g_selfOver = true;
    else if (s == STAGE_NONE || (me && (s == STAGE_PLAYING || s == STAGE_LINE)))
        g_selfOver = false;
}
static volatile long g_netRecv = 0, g_netSent = 0, g_netBadBuild = 0, g_netUnknown = 0, g_netShort = 0;

static void NetHeader(NetHdr& h, NetKind k)
{
    h.magic = NET_MAGIC;
    h.build = (uint16_t)COOP_BUILD;
    h.kind = k;
    h.ver = 1;
}
static void SessionSendStatus() // main loop
{
    StatusMsg m;
    memset(&m, 0, sizeof(m));
    NetHeader(m.h, NK_STATUS);
    strncpy_s(m.level, g_levelName, _TRUNCATE);
    const uintptr_t pl = LocalPlayer();
    m.inLevel = pl ? 1 : 0;
    m.host = g_isHost ? 1 : 0;
    m.busMode = (uint8_t)g_busCfg;
    m.followMode = (uint8_t)g_followCfg;
    if (pl)
    {
        float t[16];
        if (SafeCopy(pl + 0x400, t, sizeof(t)))
        {
            m.pos[0] = t[12];
            m.pos[1] = t[13];
            m.pos[2] = t[14];
        }
    } // the player's transform, with the translation in the last row
    if (pl) SafeCopy(pl + 0x1B0, &m.zone, 4); // the player's zone, which the host keeps awake (follow.h)
    if (pl)
    {
        uint32_t st = 0;
        SafeCopy(pl + 0x320 + 0xC, &st, 4);
        m.dead = st == 4 ? 1 : 0;
    } // the health component's state, 4: dead
    m.spect = g_specOn ? 1 : 0;
    m.running = pl && g_levelRunning ? 1 : 0;
    m.layers = 0x80 | (g_nodesOn ? 1 : 0) | (g_worldOn ? 2 : 0) | (g_throwOn ? 4 : 0) | (g_trkOn ? 8 : 0) |
               (g_voxOn ? 16 : 0) | (g_itemsCfg ? 32 : 0) | (g_specCfg ? 64 : 0);
    m.layers2 = 0x80 | (g_dsCfg ? 1 : 0) | (g_doorsCfg ? 2 : 0) | (g_meleeCfg ? 4 : 0) | (g_spotsCfg ? 8 : 0) |
                (g_dsWatch ? 16 : 0) | (g_selfOver ? 32 : 0) | (g_hidesCfg ? 64 : 0);
    m.stage = StageByte();
    m.sendMs = NowMs();
    if (cooplink::SendNow(&m, sizeof(m))) InterlockedIncrement(&g_netSent);
}
static void SessionOnStatus(const StatusMsg& m)
{
    if (!BodyFinite(m.pos, 3, 1e5f))
    {
        InterlockedIncrement(&g_netUnknown);
        return;
    }
    const bool first = !g_partner.seen;
    const DWORD now = GetTickCount();
    static uint32_t s_sendMs = 0;
    // A newer status came first. An older one after it could swap "dead" and "alive".
    if (!first && (int32_t)(m.sendMs - s_sendMs) < 0 && MsAge(g_partner.lastMs, now) < 5000) return;
    s_sendMs = m.sendMs;
    char lv[sizeof(m.level)];
    memcpy(lv, m.level, sizeof(lv));
    lv[sizeof(lv) - 1] = 0; // a name that fills the whole buffer would end the game at the strcpy_s below
    const bool lvChanged = first || strcmp(lv, g_partner.level) || (m.inLevel != 0) != g_partner.inLevel;
    if (m.layers & 0x80)
    { // the partner's relay_nodes and relay_world, set before g_partner.running
        const bool pn = (m.layers & 1) != 0, pw = (m.layers & 2) != 0;
        if (pn != g_partnerNodesOn || pw != g_partnerWorldOn || first)
        {
            if (!pn || !pw || !first)
                printf("[nodes] the partner's relay_nodes is %d, relay_world %d%s\n", pn ? 1 : 0, pw ? 1 : 0,
                    (!pn && g_nodesOn) || (!pw && g_worldOn)
                        ? ": off between the two machines (each game's own), whatever this one's says"
                        : "");
            g_partnerNodesOn = pn;
            g_partnerWorldOn = pw;
            MemoryBarrier();
        }
        const bool pt = (m.layers & 4) != 0, pk = (m.layers & 8) != 0, pv = (m.layers & 16) != 0;
        if (pt != g_partnerThrowsOn || pk != g_partnerTrkOn || pv != g_partnerVoxOn || first)
        {
            if (!pt || !pk || !pv || !first)
                printf("[link] the partner's relay_throws is %d, relay_tracker %d, relay_vox %d%s\n", pt ? 1 : 0,
                    pk ? 1 : 0, pv ? 1 : 0,
                    (!pt && g_throwOn) || (!pk && g_trkOn) || (!pv && g_voxOn)
                        ? ": what's off there is off between the two machines"
                        : "");
            g_partnerThrowsOn = pt;
            g_partnerTrkOn = pk;
            g_partnerVoxOn = pv;
        }
        const bool pi = (m.layers & 32) != 0;
        if (pi != g_partnerItemsOn || (first && !pi))
        {
            printf("[link] the partner's relay_items is %d%s\n", pi ? 1 : 0,
                !pi && g_itemsCfg ? ": containers and pickups are each game's own between the two machines" : "");
            g_partnerItemsOn = pi;
        }
        const bool ps = (m.layers & 64) != 0;
        if (ps != g_partnerSpecOn || (first && g_specCfg))
        {
            if (ps || g_specCfg)
                printf("[link] the partner's relay_spectate is %d%s\n", ps ? 1 : 0,
                    ps && g_specCfg ? ": a dead player watches the partner"
                                    : ": off between the two machines (a death is game over for both)");
            g_partnerSpecOn = ps;
        }
    }
    if (m.layers2 & 0x80)
    {
        const bool pd = (m.layers2 & 1) != 0;
        if (pd != g_partnerDsOn || (first && pd != g_dsCfg))
        {
            printf("[link] the partner's relay_death_sync is %d%s\n", pd ? 1 : 0,
                pd && g_dsCfg ? ": a death is game over for both"
                              : ": off between the two machines (a death is each player's own game over)");
            g_partnerDsOn = pd;
        }
        const bool pm = (m.layers2 & 4) != 0;
        if (pm != g_partnerMeleeOn || (first && pm != g_meleeCfg))
        {
            printf("[link] the partner's relay_melee is %d%s\n", pm ? 1 : 0,
                pm && g_meleeCfg ? ": the androids' strikes and grabs reach both games"
                                 : ": off between the two machines (the host's androids only idle in the other game)");
            g_partnerMeleeOn = pm;
        }
        const bool ps = (m.layers2 & 8) != 0;
        if (ps != g_partnerSpotsOn)
        {
            g_partnerSpotsOn = ps;
            printf("[link] the partner's relay_spots is %d%s\n", ps ? 1 : 0,
                !ps && g_spotsCfg ? ": the random items are each game's own" : "");
        }
        const bool ph = (m.layers2 & 64) != 0;
        if (ph != g_partnerHidesOn)
        {
            g_partnerHidesOn = ph;
            printf("[link] the partner's relay_hides is %d%s\n", ph ? 1 : 0,
                !ph && g_hidesCfg ? ": the enemies search and open only the host's hiding place" : "");
        }
        const bool po = (m.layers2 & 2) != 0;
        if (po != g_partnerDoorsOn || (first && !po))
        {
            printf("[link] the partner's relay_doors is %d%s\n", po ? 1 : 0,
                !po && g_doorsCfg ? ": doors, floor vents and lockers aren't told between the two machines" : "");
            g_partnerDoorsOn = po;
        }
    }
    g_partner.seen = true;
    g_partner.lastMs = now;
    g_partner.build = m.h.build;
    g_partner.inLevel = m.inLevel != 0;
    g_partner.host = m.host != 0;
    memcpy(g_partner.pos, m.pos, sizeof(m.pos));
    strcpy_s(g_partner.level, lv);
    g_partner.zone = m.inLevel ? m.zone : 0;
    g_partner.zoneMs = now;
    g_partner.running = m.inLevel && m.running;
    g_partner.stage = m.stage & 7;
    g_partner.lines = m.stage >> 3;
    { // the partner's death, and whether they watch (spectate.h)
        const bool dead = m.inLevel && m.dead, spect = m.inLevel && m.spect;
        if (dead != g_partner.dead)
            printf(dead ? "[spectate] your partner died\n" : "[spectate] your partner is alive\n");
        g_partner.dead = dead;
        g_partner.spect = spect;
        g_partner.watch = m.inLevel && (m.layers2 & 0x80) && (m.layers2 & 16);
        g_partner.over = (m.layers2 & 0x80) && (m.layers2 & 32);
    }
    if (m.host)
    {
        if (g_busHostMode != (int)m.busMode)
        {
            g_busHostMode = m.busMode;
            if (!g_isHost) printf("[bus] the host's bus_bridge is %u\n", (unsigned)m.busMode);
        }
    }
    else if (g_busClientMode != (int)m.busMode)
    { // the client's bus_bridge, on the host: the bridge runs at the lower of the two
        g_busClientMode = m.busMode;
        if (g_isHost && m.busMode < 2)
            printf("[bus] the client's bus_bridge is %u: the bridge is off between the two\n", (unsigned)m.busMode);
    }
    if (m.host)
    {
        if (g_followHostMode != (int)m.followMode)
        {
            g_followHostMode = m.followMode;
            if (!g_isHost) printf("[follow] the host's world_follow is %u\n", (unsigned)m.followMode);
        }
    }
    if (lvChanged)
    {
        const bool same = g_partner.inLevel && LocalPlayer() && !_stricmp(lv, g_levelName);
        const char* rel = !g_partner.inLevel || !LocalPlayer() ? ""
                          : same                               ? " -- the same level as you"
                                                               : " -- NOT your level";
        if (first)
            printf("[link] partner connected (build %u, %s): %s%s%s\n", (unsigned)m.h.build,
                m.host ? "the host" : "the client", g_partner.inLevel ? "in " : "at the menu",
                g_partner.inLevel ? lv : "", rel);
        else
            printf("[link] partner: %s%s%s\n", g_partner.inLevel ? "in " : "at the menu", g_partner.inLevel ? lv : "",
                rel);
    }
}
static void SessionOnPacket(const unsigned char* p, int n) // main loop: one packet from the partner
{
    if (n < (int)sizeof(NetHdr))
    {
        InterlockedIncrement(&g_netShort);
        return;
    }
    NetHdr h;
    memcpy(&h, p, sizeof(h));
    if (h.magic != NET_MAGIC)
    {
        InterlockedIncrement(&g_netUnknown);
        return;
    } // not one of this mod's packets
    if (h.build != (uint16_t)COOP_BUILD)
    {
        static uint16_t s_said = 0;
        if (s_said != h.build)
        {
            s_said = h.build;
            printf(
                "[link] !! the partner runs build %u, you run %u -- both need the same build; their packets are dropped\n",
                (unsigned)h.build, (unsigned)COOP_BUILD);
        }
        InterlockedIncrement(&g_netBadBuild);
        return;
    }
    InterlockedIncrement(&g_netRecv);
    switch (h.kind)
    {
    case NK_STATUS:
        if (n >= (int)sizeof(StatusMsg))
        {
            StatusMsg m;
            memcpy(&m, p, sizeof(m));
            SessionOnStatus(m);
        }
        else
            InterlockedIncrement(&g_netShort);
        break;
    case NK_CHARS_REL:
    case NK_CHARS_UNREL: CharsOnPacket(p, n); break;
    case NK_KEYFRAME: CharsOnKeyframeAsk(); break;
    case NK_BODY: BodyOnPacket(p, n); break;
    case NK_PBODY: PartnerOnBody(p, n); break;
    case NK_PANIM: PartnerOnAnim(p, n); break;
    case NK_BUS: BusOnPacket(p, n); break;
    case NK_WEV: WevOnPacket(p, n); break;
    case NK_VOICE: VoiceOnPacket(p, n); break;
    case NK_FOLLOW: FollowOnPacket(p, n); break;
    case NK_NOISE: NoiseOnPacket(p, n); break;
    case NK_HEALTH: HealthOnPacket(p, n); break;
    case NK_SPECCAM: SpectateOnPacket(p, n); break;
    case NK_THROW: ThrowOnPacket(p, n); break;
    case NK_SFX: TrackerOnPacket(p, n); break;
    case NK_VOX: VoxOnPacket(p, n); break;
    case NK_LOOT: ItemsOnLootPacket(p, n); break;
    case NK_PICKUP: ItemsOnPickPacket(p, n); break;
    case NK_DOOR: DoorsOnPacket(p, n); break;
    case NK_SPOT: SpotsOnPacket(p, n); break;
    case NK_MENACE: MenaceOnPacket(p, n); break;
    case NK_HIDE: HidesOnPacket(p, n); break;
    case NK_WAIT: WaitsOnPacket(p, n); break;
    default: InterlockedIncrement(&g_netUnknown); break;
    }
}
// The main loop, every pass: takes in what came, sends the status once a second and at once at a change, and notices a
// silent partner. It also logs the link's health.
static void SessionPoll()
{
    static unsigned char buf[4096];
    int n; // buf: the longest packet, a large burst of voice, has 1412 bytes
    if (cooplink::g_cloud)
    { // a partner who came in anew, or whose game was started again, begins as an unknown one
        static long s_session = 0;
        coopcloud::View v;
        coopcloud::Look(&v);
        if (v.session != s_session)
        {
            s_session = v.session;
            if (g_partner.seen)
            {
                g_partner = {};
                printf("[link] a new connection: the partner's game started again, or it is another player\n");
            }
        }
    }
    while ((n = cooplink::Recv(buf, sizeof(buf))) > 0) SessionOnPacket(buf, n);
    static DWORD s_sent = 0;
    static long s_lv = -1;
    static bool s_in = false;
    const DWORD now = GetTickCount();
    const bool in = LocalPlayer() != 0;
    static uint8_t s_stage = 0xFF, s_life = 0;
    const uint8_t stage = StageByte(); // a change of the stage goes out at once
    uint32_t hst = 0;
    if (in) SafeCopy(LocalPlayer() + 0x320 + 0xC, &hst, 4);
    // A death goes out at once too, and so do the beginning and the end of watching one, and a game over and its end.
    const uint8_t life = (uint8_t)((hst == 4 ? 1 : 0) | (g_dsWatch ? 2 : 0) | (g_selfOver ? 4 : 0));
    if (cooplink::HasPeer() &&
        (now - s_sent >= 1000 || s_lv != g_levelVer || s_in != in || s_stage != stage || s_life != life))
    {
        s_sent = now;
        s_lv = g_levelVer;
        s_in = in;
        s_stage = stage;
        s_life = life;
        SessionSendStatus();
    }
    static bool s_silent = false;
    if (g_partner.seen)
    {
        const bool silent = now - g_partner.lastMs > 5000;
        if (silent != s_silent)
        {
            s_silent = silent;
            printf(silent ? "[link] !! nothing from the partner for 5 s\n" : "[link] the partner is back\n");
        }
    }
    if (cooplink::g_cloud)
    { // the link's health, once a minute and whenever it turns bad or good again
        static DWORD s_said = 0;
        static bool s_bad = false;
        static DWORD s_look = 0;
        if (cooplink::HasPeer() && now - s_look >= 1000)
        {
            s_look = now;
            coopcloud::View v;
            coopcloud::Look(&v);
            const bool bad = v.pingMs > 250 || v.queued > 65536;
            if (bad != s_bad || now - s_said >= 60000)
            {
                s_bad = bad;
                s_said = now;
                printf(
                    "[link] %s | %d ms there and back, %.1f%% of their packets lost, %ld resent, %ld dropped, %.1f KB waiting | %.1f MB out, %.1f MB in\n",
                    bad ? "!! the connection is slow" : "the connection is good", v.pingMs, v.lossPct, v.resent,
                    v.dropped, v.queued / 1024.0, v.outMB, v.inMB);
            }
        }
        return;
    }
    // The state of Steam's P2P session, once a second. While it is up, the streams of every frame (the bodies) are sent
    // with "no delay": a packet that Steam can't send at once is dropped, not held and released in a burst.
    static DWORD s_ss = 0;
    static int s_conn = -1, s_relay = -1;
    if (coopsteam::g_peerSet && now - s_ss >= 1000)
    {
        s_ss = now;
        P2PSessionState_t st;
        memset(&st, 0, sizeof(st));
        const bool ok = coopsteam::SessionState(&st);
        const int conn = ok && st.m_bConnectionActive ? 1 : 0, relay = conn && st.m_bUsingRelay ? 1 : 0;
        if (conn != s_conn || relay != s_relay)
        {
            if (conn)
                printf("[link] P2P session up: %s\n", relay ? "through Steam's relay servers" : "direct");
            else if (s_conn == 1)
                printf("[link] P2P session down%s\n", ok && st.m_eP2PSessionError ? " (an error)" : "");
            s_conn = conn;
            s_relay = relay;
        }
    }
}
