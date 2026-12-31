#pragma once
// The partner's character: how it is made, moved and animated.
//
// Each player sees the other as a character in their own game: Ellen Ripley, or Taylor in a level without Ellen's
// model. The DLL spawns it through the engine's own spawn request while the partner is in this level, and drives it
// with the controller of the copies (copies.h, the entry COPY_PARTNER), but from the partner's own stream. Each machine
// samples its player every 30 ms, and the other one plays the samples back on the sender's timeline. They give her walk
// or idle, her facing, crouch and hands; for each of the partner's scripted animations she plays a clip of her own
// (kHerClips). On the navmesh she moves at the partner's velocity, off it she is held at their place. What the engine
// itself starts on her (a grab, a fall) plays out.
//
// With coop.ini relay_echo = 1 (the echo test) a machine plays its own samples back on her after a delay, so that she
// walks this player's path.
//
// The engine thread (EngineTick) samples this player and places her, the engine's display tick runs her apply
// (RcPartner), and the main loop sends, receives and spawns her.
#include "core/pool.h" // The engine's 18 character objects
#include "npc/hands.h" // Her hands; includes copies.h and body.h (the stream's clock and playback)
static bool HerDeathStep(uintptr_t chr, uintptr_t act); // health.h: the partner's death on her; true: she is dead here

// ---- spawn requests: request 41, VA 0x797490 __thiscall(CharMgr+0x10, const u8 desc[0x130], u32) ret 8 ----
#define RVA_SPAWN_POST 0x397490
#define SPAWN_DESC 0x130
typedef void(__fastcall* tSpawnPost)(void* self, void* edx, const uint8_t* desc, uint32_t a);
static tSpawnPost oSpawnPost = nullptr;
struct SpawnSample
{
    volatile long seq;
    uint8_t d[SPAWN_DESC];
    uint32_t ret, ms;
};
#define SPAWN_RING 16
static SpawnSample g_spawnRing[SPAWN_RING];
static volatile long g_spawnHead = 0;
static long g_spawnTail = 0;
static volatile bool g_spawnReady = false;
static volatile long g_spawnSeen = 0, g_spawnDropped = 0;
// The description in the last spawn request for a human NPC (class 3, 4, 6, 7 or 9, never a player): the template for
// hers. g_humanDescVer is odd while it is written.
static uint8_t g_humanDesc[SPAWN_DESC];
static volatile long g_humanDescVer = 0;
// Any thread: notes the request for the log, and keeps a human NPC's as the template
static void __fastcall hSpawnPost(void* self, void* edx, const uint8_t* desc, uint32_t a)
{
    InterlockedIncrement(&g_spawnSeen);
    __try
    {
        const uint32_t cls = *reinterpret_cast<const uint32_t*>(desc + 0x30);
        if (desc && !desc[0x4C] && (cls == 3 || cls == 4 || cls == 6 || cls == 7 || cls == 9))
        {
            InterlockedIncrement(&g_humanDescVer);
            memcpy(g_humanDesc, desc, SPAWN_DESC);
            MemoryBarrier();
            InterlockedIncrement(&g_humanDescVer);
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    if (g_spawnReady && desc)
    {
        long pos = g_spawnHead;
        bool put = false;
        for (int tries = 0; tries < 8 && !put; tries++)
        {
            SpawnSample& s = g_spawnRing[pos & (SPAWN_RING - 1)];
            const long dif = s.seq - pos;
            if (dif == 0)
            {
                if (InterlockedCompareExchange(&g_spawnHead, pos + 1, pos) == pos)
                {
                    __try
                    {
                        memcpy(s.d, desc, SPAWN_DESC);
                    }
                    __except (EXCEPTION_EXECUTE_HANDLER)
                    {
                        memset(s.d, 0, SPAWN_DESC);
                    }
                    s.ret = (uint32_t)(reinterpret_cast<uintptr_t>(_ReturnAddress()) - g_base);
                    s.ms = GetTickCount();
                    MemoryBarrier();
                    s.seq = pos + 1;
                    put = true;
                }
                else
                    pos = g_spawnHead;
            }
            else if (dif < 0)
                break;
            else
                pos = g_spawnHead;
        }
        if (!put) InterlockedIncrement(&g_spawnDropped);
    }
    oSpawnPost(self, edx, desc, a);
}
static bool SpawnTake(SpawnSample* out) // Main loop: the next noted request, if there is one
{
    SpawnSample& s = g_spawnRing[g_spawnTail & (SPAWN_RING - 1)];
    if (s.seq - (g_spawnTail + 1) != 0) return false;
    MemoryBarrier();
    memcpy(out->d, s.d, SPAWN_DESC);
    out->ret = s.ret;
    out->ms = s.ms;
    MemoryBarrier();
    s.seq = g_spawnTail + SPAWN_RING;
    g_spawnTail++;
    return true;
}
static void SpawnPrint(const SpawnSample& s, bool hex) // Main loop: logs one description; hex: its raw bytes too
{
    const uint8_t* d = s.d;
    auto u32 = [&](int o) {
        uint32_t v;
        memcpy(&v, d + o, 4);
        return v;
    };
    auto f32 = [&](int o) {
        float v;
        memcpy(&v, d + o, 4);
        return v;
    };
    char nm[0x41], at[0x4D];
    memcpy(nm, d + 0x64, 0x40);
    nm[0x40] = 0;
    memcpy(at, d + 0xA4, 0x4C);
    at[0x4C] = 0;
    for (char* p = nm; *p; p++)
        if (*p < 32 || *p > 126)
        {
            *p = 0;
            break;
        }
    for (char* p = at; *p; p++)
        if (*p < 32 || *p > 126)
        {
            *p = 0;
            break;
        }
    uint64_t h;
    memcpy(&h, d + 0x28, 8);
    printf(
        "[spawn] request 41 from AI+0x%X: id %u (%u) \"%s\" attribute set \"%s\" | handle %016llX | class %u, alliance %u, is_player %u, backstage %u/%u, spawn_id %u\n",
        s.ret, u32(0), u32(0xF0), nm, at, (unsigned long long)h, u32(0x30), u32(0x34), d[0x4C], d[0x4D], d[0x4E],
        u32(0x48));
    printf(
        "[spawn]   at (%.2f %.2f %.2f) yaw %.3f | anim set %08X, tree %08X, skeleton %08X / %08X, inventory %u | voice %u, sounds %u/%u/%u | PopToNavMesh %u, cinematic %u, @13 %u\n",
        f32(0x50), f32(0x54), f32(0x58), f32(0x60), u32(0x14), u32(0x18), u32(0x20), u32(0x24), u32(0x1C), u32(0x38),
        u32(0x3C), u32(0x40), u32(0x44), d[0x11], d[0x12], d[0x13]);
    printf("[spawn]   model template %08X, custom %u, seed %08X, parts %08X %08X %08X %08X %08X %08X\n", u32(0xFC),
        u32(0xF4), u32(0xF8), u32(0x100), u32(0x104), u32(0x108), u32(0x10C), u32(0x110), u32(0x114));
    if (hex)
        for (int o = 0; o < SPAWN_DESC; o += 32)
        {
            char line[160];
            int n = sprintf_s(line, "[spawn]   +%03X:", o);
            for (int k = 0; k < 32 && o + k < SPAWN_DESC; k++)
                n += sprintf_s(line + n, sizeof(line) - n, "%s%02X", (k & 3) ? "" : " ", d[o + k]);
            printf("%s\n", line);
        }
}

// ---- the level's DisplayModel templates: VA 0x922520 __thiscall(*0x174EF40, u32* out, const char* name) ret 8 ----
// Only searches the level's list. The value at VA 0x174E254 stands for a template that isn't there.
#define RVA_TEMPLATE_FIND 0x522520
#define RVA_TEMPLATE_MGR 0x134EF40
#define RVA_TEMPLATE_NONE 0x134E254
typedef void(__fastcall* tTemplateFind)(void* self, void* edx, uint32_t* out, const char* name);
static bool g_templateOk = false;
// The first two can be the partner's body. gamedata.h puts one of them into the levels that have neither.
static const char* const kModels[] = {"DisplayModel:E_RIPLEY", "DisplayModel:TAYLOR_GP", "DisplayModel:VERLAINE_GP",
    "DisplayModel:AXEL_GP", "DisplayModel:RICARDO_GP", "DisplayModel:SAMUELS_GP", "DisplayModel:MARLOW_GP",
    "DisplayModel:ANDROID", "DisplayModel:RIPLEY_FP", "DisplayModel:NPC"};
#define N_MODELS (int)(sizeof(kModels) / sizeof(kModels[0]))
static volatile long g_modelVer = 0, g_modelLevelVer = -1;
static int8_t g_modelHave[N_MODELS];
static uint32_t g_modelTpl[N_MODELS];
static const uint32_t kBodyRig[2] = {0x21F92DEA, 0xAE4341C0}; // Their skeletons: FNV-1a of "E_RIPLEY", "TAYLOR_GP"
static int BodyModel()
{
    return g_modelHave[0] == 1 ? 0 : g_modelHave[1] == 1 ? 1 : -1;
} // The partner's body in this level: an index into kModels, or -1
// This level's last lookup is done (tick.h: 1 s into the level, and at 5 s if Ellen wasn't there)
static volatile bool g_modelFinal = false;
static void ModelCensus() // Engine thread: which of the models this level has
{
    if (!g_templateOk) return;
    uintptr_t mgr = 0, none = 0;
    if (!SafeRead(g_base + RVA_TEMPLATE_MGR, &mgr) || mgr < 0x10000 || !SafeRead(g_base + RVA_TEMPLATE_NONE, &none))
        return;
    for (int k = 0; k < N_MODELS; k++)
    {
        uint32_t out = 0;
        int8_t have = -1;
        __try
        {
            reinterpret_cast<tTemplateFind>(g_base + RVA_TEMPLATE_FIND)(
                reinterpret_cast<void*>(mgr), nullptr, &out, kModels[k]);
            have = out != (uint32_t)none ? 1 : 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            have = -1;
        }
        g_modelHave[k] = have;
        g_modelTpl[k] = out;
    }
    g_modelLevelVer = g_levelVer;
    MemoryBarrier();
    InterlockedIncrement(&g_modelVer);
}

// ---- the character slots (CharMgr+0x230: 36 x 0x1D0, state at +0, the Character at +0x160) ----
static void SlotCensus(char* out, int n) // Main loop: how many of them are in use, for the log
{
    uintptr_t m = 0, cm = 0;
    out[0] = 0;
    if (!SafeRead(g_base + RVA_MAIN, &m) || !m || !SafeRead(m + OFF_MAIN_CHRMGR, &cm) || !cm) return;
    int st[8] = {0}, used = 0, other = 0;
    for (int k = 0; k < 36; k++)
    {
        uint32_t s = 0;
        uintptr_t c = 0;
        if (!SafeCopy(cm + 0x230 + k * 0x1D0, &s, 4)) return;
        SafeRead(cm + 0x230 + k * 0x1D0 + 0x160, &c);
        if (s < 8)
            st[s]++;
        else
            other++;
        if (c) used++;
    }
    uint32_t np = 0, nn = 0;
    SafeCopy(cm + OFF_CHRMGR_PLAYERCOUNT, &np, 4);
    SafeCopy(cm + OFF_CHRMGR_NPCCOUNT, &nn, 4);
    sprintf_s(out, n, "%d of 36 slots hold a character (states 0:%d 1:%d 2:%d 3:%d 4:%d 5+:%d) | players %u, NPCs %u",
        used, st[0], st[1], st[2], st[3], st[4], st[5] + st[6] + st[7] + other, np, nn);
}

// ---- the partner's action records: only counted, she is driven by the body stream below ----
static volatile long g_ptRecv = 0, g_ptChg = 0, g_ptCont = 0, g_ptSec = 0, g_ptInf = 0, g_ptTypeN[256];
static void PartnerOnRecord(const CharRec& h, const unsigned char*) // Main loop
{
    InterlockedIncrement(&g_ptRecv);
    switch (h.kind)
    {
    case CK_CHANGE:
        InterlockedIncrement(&g_ptChg);
        InterlockedIncrement(&g_ptTypeN[h.type]);
        break;
    case CK_CONT: InterlockedIncrement(&g_ptCont); break;
    case CK_SEC_CHANGE:
    case CK_SEC_CONT: InterlockedIncrement(&g_ptSec); break;
    case CK_INFREQ: InterlockedIncrement(&g_ptInf); break;
    }
}

// ---- her spawn: request 41 with a description of our own ----
// Posted in the script's context (the next pin dispatch), as a Character node does it. In single-player a request is
// applied at once on the thread that posts it (VA 0x797527), so that can't be the DLL's own thread.
#define RVA_CHAR_ID_NEXT 0x12AE64C // VA 0x16AE64C: the next character id (the engine takes it with lock xadd, 0x490E4D)
// Her handle is the constant kPartnerHandle (chars.h).
static uint8_t g_partnerDesc[SPAWN_DESC];
static volatile long g_partnerPosted = 0, g_partnerFaults = 0;
// Without a template (no human NPC was spawned since the game started) its fields, the voice with its sound sets
// (+0x38) and +0x4F, are those of a survivor in Mission 2. All other fields are set below.
static const uint8_t kDescFallback38[16] = {
    0x02, 0, 0, 0, 0x88, 0xFE, 0x0F, 0xD8, 0xEA, 0x39, 0x57, 0x5E, 0xCF, 0x83, 0xCB, 0xA6};
// Main loop: writes her description; *fallback: there was no template
static bool PartnerBuild(
    uint8_t* d, const float pos[3], float yaw, int model, uint32_t none, uint32_t id, bool* fallback)
{
    *fallback = false;
    bool have = false;
    for (int tries = 0; tries < 4 && !have; tries++)
    { // A consistent copy of the template
        const long v0 = g_humanDescVer;
        if (!v0) break;
        if (v0 & 1) continue;
        MemoryBarrier();
        memcpy(d, g_humanDesc, SPAWN_DESC);
        MemoryBarrier();
        have = g_humanDescVer == v0;
    }
    if (!have)
    {
        memset(d, 0, SPAWN_DESC);
        memcpy(d + 0x38, kDescFallback38, 16);
        d[0x4F] = 0x33;
        *fallback = true;
    }
    auto w32 = [&](int o, uint32_t v) { memcpy(d + o, &v, 4); };
    auto wf = [&](int o, float v) { memcpy(d + o, &v, 4); };
    w32(0x00, id);
    w32(0xF0, id);
    memset(d + 0x04, 0, 0x0D); // No saved character data, no saved model
    d[0x11] = 1;
    d[0x12] = 0; // PopToNavMesh on; not cinematic, so she keeps her nav object
    w32(0x14, 0x21F92DEA);
    w32(0x18, 0xF864FC82);
    w32(0x1C, 0); // Animation set E_RIPLEY, tree HUMANOID, inventory DEFAULT_PLAYER
    w32(0x20, kBodyRig[model]);
    w32(0x24, kBodyRig[model]); // The body's own skeleton
    memcpy(d + 0x28, &kPartnerHandle, 8);
    w32(0x30, 0);
    w32(0x34, 1); // Class PLAYER, alliance PLAYER (still an NPC: is_player is 0)
    w32(0x48, 0);
    d[0x4C] = 0;
    d[0x4D] = 0;
    d[0x4E] = 0;
    wf(0x50, pos[0]);
    wf(0x54, pos[1]);
    wf(0x58, pos[2]);
    wf(0x60, yaw);
    memset(d + 0x64, 0, 0x40);
    memcpy(d + 0x64, "CoopPuppet", 10);
    memset(d + 0xA4, 0, 0x4C);
    memcpy(d + 0xA4, "CUTSCENE", 8); // An attribute set without a behaviour (NoBehaviour)
    w32(0xF4, 0);
    w32(0xF8, 0);
    w32(0xFC, g_modelTpl[model]);
    for (int k = 0; k < 6; k++)
    {
        w32(0x100 + 4 * k, none);
        w32(0x118 + 4 * k, 0xFFFFFFFFu);
    } // No modular parts
    return true;
}
static void PartnerScriptDrain() // In the script's context (a pin dispatch): posts the waiting request
{
    if (InterlockedCompareExchange(&g_partnerPending, 2, 1) != 1) return;
    uintptr_t m = 0, cm = 0;
    __try
    {
        if (SafeRead(g_base + RVA_MAIN, &m) && m && SafeRead(m + OFF_MAIN_CHRMGR, &cm) && cm && oSpawnPost)
        {
            oSpawnPost(reinterpret_cast<void*>(cm + 0x10), nullptr, g_partnerDesc, 0);
            InterlockedIncrement(&g_partnerPosted);
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_partnerFaults);
    }
    g_partnerPending = 0;
}
// Her first place (engine thread): the agent teleport, as for a copy's snap, and her nav object's point (+0x138), where
// update1 (VA 0x7C67B0) holds her while there is no navmesh polygon under her. PopToNavMesh alone isn't enough: off the
// navmesh (at Mission 2's checkpoint, for example) it searches within 200 m and can put her far away.
static volatile long g_placeWant = 0, g_placeDone = 0, g_placeNoSlot = 0;
static float g_placeAt[3], g_placeYaw = 0.0f;
static volatile uintptr_t g_partnerChr = 0; // Her character, set by the main loop; 0: none
static void PartnerPlaceTick() // Engine thread: puts her where PartnerPlaceAt asked
{
    if (!g_placeWant) return;
    const uintptr_t c = g_partnerChr;
    if (!c) return;
    InterlockedExchange(&g_placeWant, 0);
    if (ChrDead(c)) return; // Dead here (health.h): never moved again
    __try
    {
        uintptr_t slot = 0;
        for (int i = 0; i < 18 && !slot; i++)
        {
            const uintptr_t sl = g_base + RVA_AGENT_ARRAY + i * 0xB0;
            if (*reinterpret_cast<uintptr_t*>(sl) == c) slot = sl;
        }
        float to[3] = {g_placeAt[0], g_placeAt[1], g_placeAt[2]};
        if (slot && g_teleportOk)
        {
            t_rcSelf = 1;
            reinterpret_cast<tAgentTeleport>(g_base + RVA_AGENT_TELEPORT)(reinterpret_cast<void*>(slot), nullptr, to);
            t_rcSelf = 0;
        }
        else
            InterlockedIncrement(&g_placeNoSlot);
        *reinterpret_cast<float*>(c + OFF_CHR_YAW) = g_placeYaw;
        const uintptr_t nav = *reinterpret_cast<uintptr_t*>(c + OFF_CHR_NAV);
        if (nav >= 0x10000) memcpy(reinterpret_cast<void*>(nav + 0x138), to, 12);
        InterlockedIncrement(&g_placeDone);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        t_rcSelf = 0;
        InterlockedIncrement(&g_partnerFaults);
    }
}
static void PartnerPlaceAt(const float p[3], float yaw) // Main loop: asks for her to be placed there
{
    g_placeAt[0] = p[0];
    g_placeAt[1] = p[1];
    g_placeAt[2] = p[2];
    g_placeYaw = yaw;
    MemoryBarrier();
    InterlockedExchange(&g_placeWant, 1);
}
static void PartnerPlaceInFront(uintptr_t pl, float dist) // Main loop: dist m in front of this player, facing them
{
    float p[3], yaw = 0.0f;
    if (!SafeCopy(pl + OFF_CHR_POS, p, 12) || !SafeCopy(pl + OFF_CHR_YAW, &yaw, 4)) return;
    const float at[3] = {p[0] + dist * sinf(yaw), p[1], p[2] + dist * cosf(yaw)};
    float fy = yaw + 3.14159265f;
    if (fy > 3.14159265f) fy -= 6.2831853f;
    PartnerPlaceAt(at, fy);
}
static uintptr_t PartnerFind() // Main loop: her character in the engine's NPC list, found by her handle; 0: not there
{
    uintptr_t m = 0, cm = 0, arr = 0;
    uint32_t n = 0;
    if (!SafeRead(g_base + RVA_MAIN, &m) || !m || !SafeRead(m + OFF_MAIN_CHRMGR, &cm) || !cm ||
        !SafeRead(cm + OFF_CHRMGR_NPCS, &arr) || !arr || !SafeCopy(cm + OFF_CHRMGR_NPCCOUNT, &n, 4))
        return 0;
    if (n > 256) n = 256;
    for (uint32_t i = 0; i < n; i++)
    {
        uintptr_t c = 0;
        uint64_t h = 0;
        if (SafeRead(arr + i * 4, &c) && c && SafeCopy(c + OFF_CHR_LEVELHANDLE, &h, 8) && h == kPartnerHandle) return c;
    }
    return 0;
}

// ---- the partner's body stream ----
static volatile bool g_partnerOn = true; // coop.ini relay_partner (default 1): show the partner's body
static volatile bool g_echoOn = false; // coop.ini relay_echo: the echo test (she walks this player's path, later)
static volatile DWORD g_echoDelayMs = 6000; // coop.ini relay_echo_delay, there in seconds
#define OFF_CHR_CROUCHED 0x2AF // The crouched flag, a player's and an NPC's (set by the crouch entry, VA 0x7CAE20)
#pragma pack(push, 1)
// One sample of a player.
// pos, yaw: chr+0x70, chr+0x174. type, seq: the action's type and number (act+0x1A, act+0x19).
// flags: BF_CROUCH, BF_DEAD and the HW_ bits; st: the SW_ bits (all in copies.h).
// hand: the inventory slot (0 to 10, 0x0F: no inventory), with 0x80 while its item is in the hand. w3: the type of the
// weapon slot's action. hfl: HF_TORCH, HF_FIRE (body.h).
// set, clip: a scripted animation's (type 18), from its request (act+0x44, words 9 and 10, FNV-1a of the names).
// vyaw, vpitch: where the player looks, 32767 = pi.
struct PBodyMsg
{
    NetHdr h;
    uint32_t timeMs;
    float pos[3], yaw;
    uint8_t type, seq, flags, hand;
    uint32_t set, clip;
    int16_t vyaw, vpitch;
    uint8_t w3, hfl;
    uint16_t st;
};
#pragma pack(pop)
static_assert(sizeof(PBodyMsg) == 48, "the partner's body sample is 48 bytes on the wire");
#define PBODY_PERIOD_MS 30

// ---- this player, sampled on the engine thread; the main loop takes the newest sample (a seqlock) ----
// The request of each new scripted animation is sent too, once and reliably: the other machine plays it on the
// partner's body. req: its 22 words (act+0x44): 0 to 8 the alignment markers, 9 the set, 10 the clip, 11 and 12 the
// first and last frame, 13 the play count, 14 the speed, 15 to 20 the blend times, 21 the flags. Word 22: act+0x9C.
#pragma pack(push, 1)
struct PAnimMsg
{
    NetHdr h;
    uint32_t timeMs;
    uint8_t seq, pad[3];
    uint32_t req[23];
};
#pragma pack(pop)
static_assert(sizeof(PAnimMsg) == 108, "the partner's scripted animation request is 108 bytes on the wire");
static volatile bool g_pSampleOn = false; // Set by the main loop: the partner is in this level, or the echo test runs
static PBodyMsg g_pOut;
static volatile long g_pOutSeq = 0;
static PAnimMsg g_pReqOut;
static volatile long g_pReqOutSeq = 0;
static volatile long g_pSampled = 0, g_pSampleFaults = 0, g_pReqTaken = 0;
static bool ItemAnimSample(uintptr_t pl, uint8_t ptype, uint8_t pseq, uint32_t* req, uint8_t* seq);
static void PartnerSampleHands(uintptr_t pl, PBodyMsg* m); // props.h: this player's hands into the sample
static void HerHandsFile(const PBodyMsg& m, BodySnap* s); // props.h: the partner's hands out of a received sample
static void HerHandsSnap(BodySnap* s, bool clip); // props.h: limits them to what her body can do now
static bool HerAimUp(uintptr_t chr);
// Turns her head to where the partner looks. The look-at action's own pull (VA 0x64CAD0) reads this from the character,
// so it has to be set right before that: +0x29C0 the point, +0x29CC whether there is one, +0x29CD, +0x29CE and +0x29D0
// its flags, +0x29D4 how fast.
static inline void HerLookAt(uintptr_t chr, const float* p)
{
    memcpy(reinterpret_cast<void*>(chr + 0x29C0), p, 12);
    uint8_t* f = reinterpret_cast<uint8_t*>(chr);
    f[0x29CD] = f[0x29CE] = f[0x29D0] = 0;
    f[0x29D4] = 2;
    f[0x29CC] = 1;
}
// What the enemies' checks ask about a player, as the HW_ bits (copies.h), read from the same fields: VA 0x64EFB0 and
// 0x64F060 (may an android grab, strike them), VA 0x6D3A30, 0x6D3980 and 0x6D34D0 (the Alien: their weapon has a
// property, has ammo, is aimed at it).
#define RVA_HELD_GUN 0x3829E0 // VA 0x7829E0 __thiscall(inventory) ret: the weapon in hand or 0 (its item's vt+0x14)
static uint8_t SelfWord(uintptr_t pl, uintptr_t act) // Engine thread, in the sampler's __try
{
    // cmp byte [ecx+0x1510],0; je
    static const unsigned char pG[] = {0x80, 0xB9, 0x10, 0x15, 0x00, 0x00, 0x00, 0x74};
    // +0x18: mov eax,[ecx]; mov edx,[eax+0x14]; jmp edx; xor eax,..
    static const unsigned char aG[] = {0x8B, 0x01, 0x8B, 0x50, 0x14, 0xFF, 0xE2, 0x33};
    static const bool s_gun = BytesAt(g_base + RVA_HELD_GUN, pG, 8) && BytesAt(g_base + RVA_HELD_GUN + 0x18, aG, 8);
    auto at = [&](unsigned o) { return *reinterpret_cast<const uint8_t*>(pl + o) != 0; };
    uint8_t w = 0;
    if (at(0x423C + 0x1E) || (act && *reinterpret_cast<const uint8_t*>(act + 0x1A) == 18))
        w |= HW_NOGRAB; // Protected by a script, or in a scripted animation
    if (at(0x423C + 0x1F)) w |= HW_NOHIT;
    if (at(0x2B3) || at(0x2B4)) w |= HW_HIDDEN;
    if (at(0x2B0)) w |= HW_DEEP;
    const uintptr_t inv = *reinterpret_cast<const uintptr_t*>(pl + OFF_CHR_INV);
    if (inv < 0x10000) return w;
    if (*reinterpret_cast<const uint8_t*>(inv + 0xA1)) w |= HW_AIM;
    const uintptr_t gun = s_gun ? reinterpret_cast<uintptr_t(__fastcall*)(void*, void*)>(g_base + RVA_HELD_GUN)(
                                      reinterpret_cast<void*>(inv), nullptr)
                                : 0;
    if (gun >= 0x10000 && (*reinterpret_cast<const uint8_t*>(gun + 0xC8) & 1))
    { // +0xC8: the weapon's properties, one bit each. Bit 0: the Alien is wary of it
        const uint8_t fl = *reinterpret_cast<const uint8_t*>(gun + 0x140);
        if (*reinterpret_cast<const uint32_t*>(gun + 0xE0) && (!(fl & 4) || (fl & 8)))
            w |= HW_FLAME; // With ammo in it, as VA 0x6D39F2 reads it
    }
    return w;
}
// Engine thread, in the sampler's __try: where the player is, as the SW_ bits (copies.h)
static uint16_t SelfState(uintptr_t pl)
{
    auto at = [&](unsigned o, uint16_t bit) { return *reinterpret_cast<const uint8_t*>(pl + o) ? bit : (uint16_t)0; };
    return (uint16_t)(at(0x2B4, SW_VENT) | at(0x2B3, SW_ATVENT) | at(0x2B0, SW_DEEP) |
                      at(OFF_CHR_MARKS + 38, SW_LADDER) | at(OFF_CHR_MARKS + 13, SW_HIDING) |
                      at(OFF_CHR_MARKS + 14, SW_BUST) | at(OFF_CHR_MARKS + 21, SW_WON) |
                      at(OFF_CHR_MARKS + 31, SW_NOHIT) | at(OFF_CHR_MARKS + 30, SW_NOGRAB));
}
static volatile long g_herStates = 0, g_hidNews = 0;
// VA 0x7260A0 __thiscall(chr+0x33E0, u32 on) ret 4: tells the enemies that this player hides. The setter of mark 13
// calls it, but only for a character with a player's controller. On: every enemy within its own range learns once where
// they went (a stimulus; the enemy's own mark 13 says that it knows). Off: all of them forget it.
#define RVA_HID_NEWS 0x3260A0
static void HidNews(uintptr_t chr, bool on) // Engine thread; under the script's lock, like the script's own call
{
    LPCRITICAL_SECTION cs = reinterpret_cast<LPCRITICAL_SECTION>(g_base + RVA_SCRIPT_LOCK);
    EnterCriticalSection(cs);
    __try
    {
        reinterpret_cast<void(__fastcall*)(uintptr_t, void*, uint32_t)>(g_base + RVA_HID_NEWS)(
            chr + 0x33E0, nullptr, on ? 1u : 0u);
        InterlockedIncrement(&g_hidNews);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    LeaveCriticalSection(cs);
}
// Engine thread, on the host: copies where the partner is (the SW_ bits) into her marks. The Alien picks its attacks by
// them (VA 0x6E3A29 for a vent, 0x6D5CC0 the low ones, 0x6E3A8C for a ladder), and nothing else sets them on her.
static void HerStateTick()
{
    static uintptr_t s_chr = 0;
    static int s_st = 0;
    static bool s_mine = false; // s_mine: this player hides
    const uintptr_t her = g_isHost ? g_partnerChr : 0;
    if (her != s_chr)
    {
        s_chr = her;
        s_st = 0;
        s_mine = false;
    }
    if (!her) return;
    const bool hides = HidesOn();
    int st = HerState();
    st = st < 0 ? 0
                : st & ((MeleeOn() ? SW_VENT | SW_DEEP | SW_LADDER | SW_NOHIT | SW_NOGRAB : 0) |
                           (hides ? SW_HIDING | SW_BUST | SW_WON : 0));
    uint8_t m13 = 0;
    if (hides && g_localChr) SafeCopy(g_localChr + OFF_CHR_MARKS + 13, &m13, 1);
    const bool mine = m13 != 0;
    if (!(st | s_st) && !mine && !s_mine) return;
    __try
    {
        uint8_t* const mk = reinterpret_cast<uint8_t*>(her + OFF_CHR_MARKS);
        *reinterpret_cast<uint8_t*>(her + 0x2B4) = (st & SW_VENT) ? 1 : 0;
        *reinterpret_cast<uint8_t*>(her + 0x2B0) = (st & SW_DEEP) ? 1 : 0;
        mk[38] = (st & SW_LADDER) ? 1 : 0;
        mk[31] = (st & SW_NOHIT) ? 1 : 0;
        mk[30] = (st & SW_NOGRAB) ? 1 : 0;
        if (g_hidesCfg)
        {
            mk[13] = (st & SW_HIDING) ? 1 : 0;
            mk[14] = (st & SW_BUST) ? 1 : 0;
            mk[21] = (st & SW_WON) ? 1 : 0;
        } // Also while only this player hides: that news sets mark 13 on every character nearby, on her too
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return;
    }
    if (g_hidesCfg)
    {
        // The news, as the setter of mark 13 sends it for a player. When one of the two comes out, it is sent again for
        // the one who still hides, because the enemies have forgotten both.
        const bool hers = (st & SW_HIDING) != 0, was = (s_st & SW_HIDING) != 0;
        if (hers != was)
        {
            HidNews(her, hers);
            if (!hers && mine) HidNews(g_localChr, true);
        }
        else if (s_mine && !mine && hers)
            HidNews(her, true);
    }
    s_mine = mine;
    if (st != s_st)
    {
        s_st = st;
        InterlockedIncrement(&g_herStates);
    }
}
static void PartnerSampleTick() // Engine thread: a sample every PBODY_PERIOD_MS
{
    if (!g_pSampleOn) return;
    static DWORD s_last = 0;
    const DWORD now = GetTickCount();
    if (now - s_last < PBODY_PERIOD_MS) return;
    s_last = now;
    const uintptr_t pl = g_localChr;
    if (!pl) return;
    PBodyMsg m;
    memset(&m, 0, sizeof(m));
    static PAnimMsg a;
    bool newReq = false;
    static uint8_t s_rseq = 0;
    static uint32_t s_rclip = 0;
    static bool s_rhave = false;
    __try
    {
        memcpy(m.pos, reinterpret_cast<const void*>(pl + OFF_CHR_POS), 12);
        m.yaw = *reinterpret_cast<const float*>(pl + OFF_CHR_YAW);
        m.flags |= SelfWord(pl, *reinterpret_cast<const uintptr_t*>(pl + OFF_CHR_ACTION));
        m.st = SelfState(pl);
        if (const uintptr_t act = *reinterpret_cast<const uintptr_t*>(pl + OFF_CHR_ACTION))
        {
            m.type = *reinterpret_cast<const uint8_t*>(act + 0x1A);
            m.seq = *reinterpret_cast<const uint8_t*>(act + 0x19);
            uint32_t ireq[23];
            uint8_t iseq = 0;
            if (m.type == 18)
            {
                m.set = *reinterpret_cast<const uint32_t*>(act + 0x44 + 9 * 4);
                m.clip = *reinterpret_cast<const uint32_t*>(act + 0x44 + 10 * 4);
                if (!s_rhave || m.seq != s_rseq || m.clip != s_rclip)
                {
                    memset(&a, 0, sizeof(a));
                    a.seq = m.seq;
                    memcpy(a.req, reinterpret_cast<const void*>(act + 0x44), 22 * 4);
                    a.req[22] = *reinterpret_cast<const uint32_t*>(act + 0x9C);
                    s_rhave = true;
                    s_rseq = m.seq;
                    s_rclip = m.clip;
                    newReq = true;
                }
            }
            else if (ThrowsOn() && ItemAnimSample(pl, m.type, m.seq, ireq, &iseq))
            { // An item action, sampled as a scripted animation of its clip
                m.type = 18;
                m.seq = iseq;
                m.set = ireq[9];
                m.clip = ireq[10];
                if (!s_rhave || m.seq != s_rseq || m.clip != s_rclip)
                {
                    memset(&a, 0, sizeof(a));
                    a.seq = m.seq;
                    memcpy(a.req, ireq, sizeof(ireq));
                    s_rhave = true;
                    s_rseq = m.seq;
                    s_rclip = m.clip;
                    newReq = true;
                }
            }
        }
        if (*reinterpret_cast<const uint8_t*>(pl + OFF_CHR_CROUCHED)) m.flags |= BF_CROUCH;
        if (*reinterpret_cast<const uint32_t*>(pl + 0x320 + 0xC) == 4)
            m.flags |= BF_DEAD; // The health component's state: 4 = dead
        PartnerSampleHands(pl, &m);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_pSampleFaults);
        return;
    }
    m.timeMs = NowMs();
    if (newReq)
    { // First the request, so that the other side has it before the sample that shows it
        a.timeMs = m.timeMs;
        InterlockedIncrement(&g_pReqOutSeq);
        memcpy(&g_pReqOut, &a, sizeof(a));
        MemoryBarrier();
        InterlockedIncrement(&g_pReqOutSeq);
        InterlockedIncrement(&g_pReqTaken);
    }
    InterlockedIncrement(&g_pOutSeq);
    memcpy(&g_pOut, &m, sizeof(m));
    MemoryBarrier();
    InterlockedIncrement(&g_pOutSeq);
    InterlockedIncrement(&g_pSampled);
}

// ---- receiving: the partner's samples (in the echo test this player's), on the sender's timeline (body.h) ----
#define PBODY_RING 32
static BodySnap g_pRing[PBODY_RING];
static int g_pRingHead = 0, g_pRingCount = 0;
static StreamClock g_pClk;
static CRITICAL_SECTION g_pCs;
static volatile long g_pCsReady = 0;
static volatile int g_pTypeNow = -1; // The partner's action type in their newest sample (the playback is behind it)
static volatile bool g_pRecvOn = false; // Set by the main loop: her body is wanted here, so samples are filed
static volatile long g_pRecvPkt = 0, g_pRecvStale = 0, g_pRecvBad = 0, g_pRecvResets = 0, g_pNetInEcho = 0,
                     g_pDeadSeen = 0, g_pCrouchSeen = 0, g_pTypeSeen[256];
// ---- the partner's scripted animations (action type AT 18: climbs, vaults, ladders, vents, lockers, the tools) ----
// Each one is logged: its clip, how long it took, how far it moved the partner, and her clip for it, if there is one. A
// request names its set and clip by their FNV-1a hashes; these are the names behind them, for the log.
static const char* const kPlayerClips[] = {"enter_vent", "exit_vent", "exit_floor_vent", "open_vent_from_inside",
    "fp_radiation_vent_entry", "player_floor_vent_extract_b", "player_floor_vent_extract_f",
    "player_wall_vent_extract_b", "player_wall_vent_extract_f", "cut_vent_trans_to_vent", "cut_push_out_vent_panel",
    "cut_vent_panel", "trav_fp_mantle_up_1m", "trav_fp_mantle_up_1_5m", "trav_fp_mantle_up_2m", "trav_fp_vault_1m",
    "trav_fp_vault_1_5m", "trav_fp_vault_2m", "trav_fp_leap_1_5m", "trav_fp_leap_2_5m", "trav_fp_leap_4m",
    "fp_ladder_onto_bottom", "fp_ladder_onto_bottom_left", "fp_ladder_onto_bottom_head_on",
    "fp_ladder_leap_onto_bottom", "fp_ladder_leap_onto_bottom_left", "fp_ladder_crouch_onto_bottom",
    "fp_ladder_crouch_onto_bottom_left", "fp_ladder_onto_top", "fp_ladder_onto_top_left", "fp_ladder_onto_top_right",
    "fp_ladder_crouch_onto_top", "fp_ladder_crouch_onto_top_left", "fp_ladder_up_lhand", "fp_ladder_up_rhand",
    "fp_ladder_down_lhand", "fp_ladder_down_rhand", "fp_ladder_idle_lhand", "fp_ladder_idle_rhand",
    "fp_ladder_off_top_lhand", "fp_ladder_off_top_rhand", "fp_ladder_off_top_left_lhand",
    "fp_ladder_off_top_left_rhand", "fp_ladder_off_top_right_lhand", "fp_ladder_off_top_right_rhand",
    "fp_ladder_off_top_to_crouch_lhand", "fp_ladder_off_top_to_crouch_rhand", "fp_ladder_off_bottom_lhand",
    "fp_ladder_off_bottom_rhand", "fp_ladder_off_bottom_to_crouch_lhand", "fp_ladder_off_bottom_to_crouch_rhand",
    "player_hiding_high_enter", "player_hiding_high_idle", "player_hiding_high_exit", "player_hiding_high_torrens",
    "player_hiding_low_enter", "player_hiding_low_idle", "player_hiding_low_exit", "hacking_tool_intro",
    "hacking_tool_loop", "hacking_tool_confirm", "hacking_tool_outro", "interact_keycard_stand_add", "lever_2_use",
    "cut_panel_fp_enter", "cut_panel_fp_cut", "cut_panel_fp_pull_lever", "cut_panel_fp_exit", "rewire_box_open_player",
    "rewire_box_use_player", "rewire_box_close_player", "door_brace_full", "push_button_01", "lift_button_press",
    "use_terminal_intro", "use_terminal_breathe", "use_terminal_exit", "place_ied", "m04_scene01", "m07_scene01_player",
    "coop_throw", "coop_flare_light", "jb_idle_pda_intro", "jb_idle_pda_outro", "1ST_PERSON", "1ST_PERSON_RIPLEY",
    "1ST_PERSON_MARLOW", "1ST_PERSON_SPACESUIT", "E_RIPLEY", "HUMAN"};
#define N_PCLIPS (int)(sizeof(kPlayerClips) / sizeof(kPlayerClips[0]))
static uint32_t g_pClipHash[N_PCLIPS];
static uint32_t Fnv1a(const char* s)
{
    uint32_t h = 0x811C9DC5u;
    for (; *s; ++s)
    {
        h ^= (unsigned char)*s;
        h *= 0x01000193u;
    }
    return h;
}
static const char* PlayerClipName(uint32_t h, char* buf, int n)
{
    if (!g_pClipHash[0])
        for (int k = 0; k < N_PCLIPS; k++) g_pClipHash[k] = Fnv1a(kPlayerClips[k]);
    for (int k = 0; k < N_PCLIPS; k++)
        if (g_pClipHash[k] == h) return kPlayerClips[k];
    sprintf_s(buf, n, "clip %08X", h);
    return buf;
}
// ---- her clip for each of the partner's ----
// The partner's scripted animations are first-person clips of the player's own sets. For each, her body plays a clip of
// her set (E_RIPLEY). The mod's animation file (gamedata.h) adds these to it: the player's own clips where they work on
// her (lockers, tools), third-person versions of her own where they don't (vents, the door keypad, the console), and
// the NPCs' traversals for mantles, vaults and ladders.
// - speed: her clip's length divided by the partner's, so that both end together. For HC_LOOP: the pace of the cycle.
// - group: clips loaded together. A ladder is a dozen requests in a row, so the first one asks for all its clips.
// - HC_MOVES: the clip moves her itself, by its root motion and the partner's alignment markers (on and off a ladder, a
//   mantle, a vault, in and out of a vent). Held at the partner's place it would slide against their own path.
// - HC_LOOP: a climbing cycle, looped through the partner's next requests for it. Started again at every rung, it would
//   never finish a hand over hand.
// - HC_RANGE: the partner's first and last frame apply to her clip too, because it is the same one.
// - HC_SCENE: a held step of a scene recipe (below), looped until the scene's next step.
enum : uint8_t
{
    HC_MOVES = 1,
    HC_LOOP = 2,
    HC_RANGE = 4,
    HC_SCENE = 8
};
// FNV-1a("1ST_PERSON"), the set that the short requests in mid-climb on a ladder (0 to 0.25 s) name
#define HASH_1ST_PERSON 0xF859E989u
struct HerClip
{
    const char* from;
    const char* to;
    float speed;
    uint8_t group, flags;
};
static const HerClip kHerClips[] = {
    {"player_hiding_high_enter", "player_hiding_high_enter", 1.000f, 2, HC_RANGE},
    {"player_hiding_high_idle", "player_hiding_high_idle", 1.000f, 2, HC_RANGE},
    {"player_hiding_high_exit", "player_hiding_high_exit", 1.000f, 2, HC_RANGE},
    {"player_hiding_high_torrens", "player_hiding_high_torrens", 1.000f, 2, HC_RANGE},
    {"player_hiding_low_enter", "player_hiding_low_enter", 1.000f, 3, HC_RANGE},
    {"player_hiding_low_idle", "player_hiding_low_idle", 1.000f, 3, HC_RANGE},
    {"player_hiding_low_exit", "player_hiding_low_exit", 1.000f, 3, HC_RANGE},
    {"enter_vent", "enter_vent", 1.026f, 4, HC_MOVES},
    {"exit_vent", "exit_vent", 1.000f, 4, HC_MOVES},
    {"exit_floor_vent", "exit_floor_vent", 1.311f, 4, HC_MOVES},
    {"trav_fp_mantle_up_1m", "trav_mantle_up_1m", 1.907f, 0, HC_MOVES},
    {"trav_fp_mantle_up_1_5m", "trav_mantle_up_1_5m", 1.747f, 0, HC_MOVES},
    {"trav_fp_mantle_up_2m", "trav_mantle_up_2m", 1.094f, 0, HC_MOVES},
    {"trav_fp_vault_1m", "trav_vault_1m", 0.522f, 0, HC_MOVES},
    {"trav_fp_vault_1_5m", "trav_vault_1_5m", 1.629f, 0, HC_MOVES},
    {"trav_fp_vault_2m", "trav_vault_2m", 1.383f, 0, HC_MOVES},
    {"trav_fp_leap_1_5m", "coop_trav_fp_leap_1_5m", 1.000f, 0, HC_RANGE},
    {"trav_fp_leap_2_5m", "coop_trav_fp_leap_2_5m", 1.000f, 0, HC_RANGE},
    {"trav_fp_leap_4m", "coop_trav_fp_leap_4m", 1.000f, 0, HC_RANGE},
    {"hacking_tool_intro", "hacking_tool_intro", 1.000f, 5, HC_RANGE},
    {"hacking_tool_loop", "hacking_tool_loop", 1.000f, 5, HC_RANGE},
    {"hacking_tool_confirm", "hacking_tool_confirm", 1.000f, 5, HC_RANGE},
    {"hacking_tool_outro", "hacking_tool_outro", 1.000f, 5, HC_RANGE},
    {"hacking_tool_nudge1", "hacking_tool_nudge1", 1.000f, 5, HC_RANGE},
    {"hacking_tool_nudge2", "hacking_tool_nudge2", 1.000f, 5, HC_RANGE},
    {"hacking_tool_nudge3", "hacking_tool_nudge3", 1.000f, 5, HC_RANGE},
    {"hacking_tool_nudge_up", "hacking_tool_nudge_up", 1.000f, 5, HC_RANGE},
    {"hacking_tool_nudge_down", "hacking_tool_nudge_down", 1.000f, 5, HC_RANGE},
    {"hacking_tool_nudge_left", "hacking_tool_nudge_left", 1.000f, 5, HC_RANGE},
    {"hacking_tool_nudge_right", "hacking_tool_nudge_right", 1.000f, 5, HC_RANGE},
    {"hacking_tool_twist_switch", "hacking_tool_twist_switch", 1.000f, 5, HC_RANGE},
    {"hacking_tool_twist_switch_scrub", "hacking_tool_twist_switch_scrub", 1.000f, 5, HC_RANGE},
    {"hackingupgradecap", "hackingupgradecap", 1.000f, 5, HC_RANGE},
    {"interact_keycard_stand_add", "jb_use_door_keypad", 1.348f, 0},
    {"lever_2_use", "lever_2_use", 1.000f, 0, HC_RANGE},
    {"cut_panel_fp_enter", "cut_panel_fp_enter", 1.000f, 6, HC_RANGE},
    {"cut_panel_fp_enter_02_short", "cut_panel_fp_enter_02_short", 1.000f, 6, HC_RANGE},
    {"cut_panel_fp_cut", "cut_panel_fp_cut", 1.000f, 6, HC_RANGE},
    {"cut_panel_fp_pull_lever", "cut_panel_fp_pull_lever", 1.000f, 6, HC_RANGE},
    {"cut_panel_fp_exit", "cut_panel_fp_exit", 1.000f, 6, HC_RANGE},
    {"cut_panel_fp_put_cutter_away", "cut_panel_fp_put_cutter_away", 1.000f, 6, HC_RANGE},
    {"cut_panel_fp_put_cutter_away_fast", "cut_panel_fp_put_cutter_away_fast", 1.000f, 6, HC_RANGE},
    {"cut_panel_trans_to_panel", "cut_panel_trans_to_panel", 1.000f, 6, HC_RANGE},
    {"rewire_box_open_player", "rewire_box_open_player", 1.000f, 7, HC_RANGE},
    {"rewire_box_use_player", "rewire_box_use_player", 1.000f, 7, HC_RANGE},
    {"rewire_box_close_player", "rewire_box_close_player", 1.000f, 7, HC_RANGE},
    {"door_brace_full", "door_brace_full", 1.000f, 0, HC_RANGE},
    {"cut_vent_panel", "cut_vent_panel", 1.000f, 4, HC_RANGE},
    {"cut_push_out_vent_panel", "cut_push_out_vent_panel", 1.000f, 4, HC_MOVES | HC_RANGE},
    {"push_button_01", "jb_use_door_keypad", 2.703f, 0},
    {"lift_button_press", "jb_use_door_keypad", 2.174f, 0},
    {"use_terminal_intro", "android_console_start", 0.461f, 8},
    {"use_terminal_breathe", "android_console_loop", 1.000f, 8},
    {"use_terminal_exit", "android_console_end", 0.549f, 8},
    {"fp_ladder_onto_bottom", "trav_ladder_stand_to_ladder_idle", 0.526f, 1, HC_MOVES},
    {"fp_ladder_onto_bottom_left", "trav_ladder_stand_to_ladder_idle", 0.711f, 1, HC_MOVES},
    {"fp_ladder_onto_bottom_head_on", "trav_ladder_stand_to_ladder_idle", 1.243f, 1, HC_MOVES},
    {"fp_ladder_leap_onto_bottom", "trav_ladder_stand_to_ladder_idle", 0.711f, 1, HC_MOVES},
    {"fp_ladder_leap_onto_bottom_left", "trav_ladder_stand_to_ladder_idle", 0.665f, 1, HC_MOVES},
    {"fp_ladder_crouch_onto_bottom", "trav_ladder_stand_to_ladder_idle", 0.526f, 1, HC_MOVES},
    {"fp_ladder_crouch_onto_bottom_left", "trav_ladder_stand_to_ladder_idle", 0.571f, 1, HC_MOVES},
    {"fp_ladder_onto_top", "trav_ladder_stand_down_to_ladder_idle", 1.348f, 1, HC_MOVES},
    {"fp_ladder_onto_top_left", "trav_ladder_stand_down_to_ladder_idle", 1.563f, 1, HC_MOVES},
    {"fp_ladder_onto_top_right", "trav_ladder_stand_down_to_ladder_idle", 1.563f, 1, HC_MOVES},
    {"fp_ladder_crouch_onto_top", "trav_ladder_stand_down_to_ladder_idle", 1.348f, 1, HC_MOVES},
    {"fp_ladder_crouch_onto_top_left", "trav_ladder_stand_down_to_ladder_idle", 0.847f, 1, HC_MOVES},
    {"fp_ladder_up_lhand", "trav_ladder_up_cycle_40cm_leftstart", 1.200f, 1, HC_LOOP},
    {"fp_ladder_up_rhand", "trav_ladder_up_cycle_40cm_leftstart", 1.200f, 1, HC_LOOP},
    {"fp_ladder_down_lhand", "trav_ladder_down_cycle_40cm_leftstart", 1.200f, 1, HC_LOOP},
    {"fp_ladder_down_rhand", "trav_ladder_down_cycle_40cm_leftstart", 1.200f, 1, HC_LOOP},
    {"fp_ladder_idle_lhand", "trav_ladder_idle", 1.000f, 1, HC_LOOP},
    {"fp_ladder_idle_rhand", "trav_ladder_idle", 1.000f, 1, HC_LOOP},
    {"fp_ladder_off_top_lhand", "trav_ladder_idle_off_top_to_stand", 1.468f, 1, HC_MOVES},
    {"fp_ladder_off_top_rhand", "trav_ladder_idle_off_top_to_stand", 1.210f, 1, HC_MOVES},
    {"fp_ladder_off_top_left_lhand", "trav_ladder_idle_off_top_to_stand", 1.346f, 1, HC_MOVES},
    {"fp_ladder_off_top_left_rhand", "trav_ladder_idle_off_top_to_stand", 1.292f, 1, HC_MOVES},
    {"fp_ladder_off_top_right_lhand", "trav_ladder_idle_off_top_to_stand", 1.538f, 1, HC_MOVES},
    {"fp_ladder_off_top_right_rhand", "trav_ladder_idle_off_top_to_stand", 1.308f, 1, HC_MOVES},
    {"fp_ladder_off_top_to_crouch_lhand", "trav_ladder_idle_off_top_to_stand", 2.019f, 1, HC_MOVES},
    {"fp_ladder_off_top_to_crouch_rhand", "trav_ladder_idle_off_top_to_stand", 2.111f, 1, HC_MOVES},
    {"fp_ladder_off_bottom_lhand", "trav_ladder_down_to_stand", 1.406f, 1, HC_MOVES},
    {"fp_ladder_off_bottom_rhand", "trav_ladder_down_to_stand", 1.115f, 1, HC_MOVES},
    {"fp_ladder_off_bottom_to_crouch_lhand", "trav_ladder_down_to_stand", 1.222f, 1, HC_MOVES},
    {"fp_ladder_off_bottom_to_crouch_rhand", "trav_ladder_down_to_stand", 1.115f, 1, HC_MOVES},
    // The steps of the scene recipes (below): her own clips, which stand in for the partner's scene clip
    {"melee_impact_0_to_ground", "melee_impact_0_to_ground", 1.000f, 9, 0},
    {"jb_se_on_floor_idle_01", "jb_se_on_floor_idle_01", 1.000f, 9, HC_SCENE},
    {"jb_se_on_floor_exit_standard", "jb_se_on_floor_exit_standard", 1.000f, 9, 0},
    // The item actions (ItemAnimSample, below). Their requests already name her clips.
    {"coop_throw", "coop_throw", 1.000f, 10, 0},
    {"coop_flare_light", "coop_flare_light", 1.000f, 10, 0},
    {"jb_idle_pda_intro", "jb_idle_pda_intro", 1.000f, 10, 0},
    {"jb_idle_pda_outro", "jb_idle_pda_outro", 1.000f, 10, 0},
    {"place_ied", "place_ied", 1.000f, 10, 0},
    // The maintenance jack's two swings, each with its recovery (the player's own clips)
    {"melee_standard_01_p1", "melee_standard_01_p1", 1.000f, 11, 0},
    {"melee_standard_01_p2", "melee_standard_01_p2", 1.000f, 11, 0},
    {"melee_standard_02_p1", "melee_standard_02_p1", 1.000f, 11, 0},
    {"melee_standard_02_p2", "melee_standard_02_p2", 1.000f, 11, 0},
#include "partner/herclips_scenes.h" // The story scenes
};
#define N_HERCLIPS (int)(sizeof(kHerClips) / sizeof(kHerClips[0]))
#define HASH_E_RIPLEY 0x21F92DEAu // FNV-1a("E_RIPLEY"): her animation set, also in her spawn request
static uint32_t g_hcFrom[N_HERCLIPS], g_hcTo[N_HERCLIPS];
static volatile bool g_hcReady = false;
static int g_hcLadderIdle = -1; // The entry of her ladder idle, shown while the partner holds still on the rungs
static void HerClipsInit() // Called by InstallPartnerHooks, before any thread looks one up
{
    for (int k = 0; k < N_HERCLIPS; k++)
    {
        g_hcFrom[k] = Fnv1a(kHerClips[k].from);
        g_hcTo[k] = Fnv1a(kHerClips[k].to);
    }
    for (int k = 0; k < N_HERCLIPS && g_hcLadderIdle < 0; k++)
        if (!strcmp(kHerClips[k].from, "fp_ladder_idle_lhand")) g_hcLadderIdle = k;
    MemoryBarrier();
    g_hcReady = true;
}
static int HerClipFind(uint32_t from)
{
    if (!g_hcReady) return -1;
    for (int k = 0; k < N_HERCLIPS; k++)
        if (g_hcFrom[k] == from) return k;
    return -1;
}
static inline long PClipKey(uint8_t seq, uint32_t clip)
{
    const long k = (long)(((clip * 2654435761u) & 0xFFFFFF00u) | seq);
    return k ? k : 0x100;
} // A request as one number, never 0 (0 stands for none)
// The received requests: the main loop files them, her apply finds the one that the playback shows. Each is a seqlock.
#define PREQ_N 8
struct PReq
{
    volatile long ver;
    long key;
    uint32_t req[23];
};
static PReq g_pReq[PREQ_N];
static int g_pReqNext = 0;
static volatile long g_pReqRecv = 0, g_pReqSent = 0;
static bool PartnerReqFind(long key, uint32_t* out) // Any thread
{
    for (int k = 0; k < PREQ_N; k++)
    {
        const PReq& r = g_pReq[k];
        for (int tries = 0; tries < 4; tries++)
        {
            const long v0 = r.ver;
            if (v0 & 1) continue;
            MemoryBarrier();
            const long rk = r.key;
            uint32_t q[23];
            memcpy(q, r.req, sizeof(q));
            MemoryBarrier();
            if (r.ver != v0) continue;
            if (rk == key)
            {
                memcpy(out, q, sizeof(q));
                return true;
            }
            break;
        }
    }
    return false;
}
// Clips to load ahead: a request's clip and its group, from the moment the request arrives. The main loop writes here,
// and PartnerBodyTick on the engine thread holds the clips for 8 s.
struct PWant
{
    volatile uint32_t clip;
    volatile DWORD ms;
};
static PWant g_pWant[4];
static int g_pWantNext = 0;
static void PartnerPrefetch(uint32_t clip)
{
    PWant& w = g_pWant[g_pWantNext];
    g_pWantNext = (g_pWantNext + 1) & 3;
    w.clip = clip;
    MemoryBarrier();
    w.ms = GetTickCount() | 1;
}
// ---- the item actions ----
// The partner's throw, flare strike, medkit and placing of an IED aren't scripted animations on their player: the first
// three are actions of the weapon slot (category 3 of the secondaries, chr+0x388: THROW_READY_ITEM 0x19,
// ACTIVATE_READY_ITEM 0x1A), the last is the primary action AT_PLACE_READY_ITEM (0x5C). So the sender makes a request
// for each and samples it as a scripted animation (18) of that clip, which her body plays like any other (kHerClips).
// The clips: full-body ones made from the player's first-person layers for the throw and the flare, raising and
// lowering a PDA for the medkit, the player's own place_ied for the IED. The item itself leaves her hand in throw.h.
struct ItemClip
{
    const char* part[2];
    DWORD partMs[2];
    float speed;
};
static const ItemClip kItemClips[6] = {{{"coop_throw", nullptr}, {1200, 0}, 1.0f},
    {{"coop_flare_light", nullptr}, {1933, 0}, 1.0f}, {{"jb_idle_pda_intro", "jb_idle_pda_outro"}, {1137, 1137}, 1.17f},
    {{"place_ied", nullptr}, {1167, 0}, 1.0f}, {{"melee_standard_01_p1", "melee_standard_01_p2"}, {533, 900}, 1.0f},
    {{"melee_standard_02_p1", "melee_standard_02_p2"}, {400, 833}, 1.0f}}; // The last two: the jack's swings
static volatile long g_itemAnims = 0;
static volatile long g_itemAnimLast = -1;
// Engine thread: the temporary slot's item in the player's hand: 1 a flare, 2 a medkit, 0 anything else
static int HeldItemKind(uintptr_t pl)
{
    uintptr_t inv = 0, m = 0, ri = 0, def = 0;
    uint8_t ih = 0;
    uint32_t cur = 0;
    if (!SafeRead(pl + OFF_CHR_INV, &inv) || inv < 0x10000 || !SafeCopy(inv + 0x1510, &ih, 1) ||
        !SafeCopy(inv + 0x150C, &cur, 4) || !ih || cur != 9)
        return 0;
    if (!SafeRead(g_base + RVA_MAIN, &m) || !m || !SafeRead(m + 0x44, &ri) || !ri || !SafeRead(ri + 0x3BC8, &def) ||
        def < 0x10000)
        return 0;
    static const int offs[2] = {0x58, 0x50}; // Its name is at one: "Thrown\flare", "Equipment\small_medikit_held"
    for (int i = 0; i < 2; i++)
    {
        uintptr_t q = 0;
        char s[64] = "";
        if (SafeRead(def + offs[i], &q) && q >= 0x10000 && SafeCopy(q, s, sizeof(s) - 1))
        {
            if (strstr(s, "flare")) return 1;
            if (strstr(s, "medikit")) return 2;
        }
    }
    return 0;
}
// Engine thread (the sampler): true while an item action plays; req, seq: its request and number
static bool ItemAnimSample(uintptr_t pl, uint8_t ptype, uint8_t pseq, uint32_t* req, uint8_t* seq)
{
    static uint32_t s_h[6][2];
    static bool s_init = false;
    static unsigned s_key = 0, s_edge = 0;
    static uint16_t s_st = 0;
    static uint8_t s_seq = 0x40;
    static DWORD s_t0 = 0;
    static int s_clip = -1, s_part = -1;
    if (!s_init)
    {
        s_init = true;
        for (int i = 0; i < 6; i++)
            for (int p = 0; p < 2; p++) s_h[i][p] = kItemClips[i].part[p] ? Fnv1a(kItemClips[i].part[p]) : 0;
    }
    unsigned key = 0;
    int clip = -1; // key: a new value for each new action; clip: its entry in kItemClips
    uintptr_t sa = 0;
    uint16_t st = 0;
    if (SafeRead(pl + OFF_CHR_SECONDARY + 3 * 8, &sa) && sa >= 0x10000 && SafeCopy(sa + 0x1E, &st, 2))
    {
        if ((st == 0x19 || st == 0x1A) && st != s_st) s_edge++;
        if (st == 0x19)
        {
            key = 0x19000u | (s_edge & 0xFFF);
            clip = 0;
        }
        else if (st == 0x1A)
        {
            const int k = HeldItemKind(pl);
            key = 0x1A000u | (s_edge & 0xFFF);
            clip = k == 1 ? 1 : k == 2 ? 2 : -1;
        }
        s_st = st;
    }
    else
        s_st = 0;
    if (ptype == 0x5C)
    {
        key = 0x5C000u | pseq;
        clip = 3;
    }
    const DWORD now = GetTickCount();
    {
        // A swing of the jack: at a character the primary action AT_PLAYER_STANDARD_MELEE (47), at nothing the weapon
        // slot's action 0x23, with a count of its own. One swing can show both, so within 0.3 s they are the same one.
        // Within 1.5 s of the last swing comes the other one of the combo.
        static unsigned s_k47 = 0, s_k23 = 0, s_swings = 0;
        static DWORD s_swMs = 0;
        static int s_combo = 0;
        uint8_t cnt = 0;
        const unsigned k47 = ptype == 47 ? 0x100u | pseq : 0,
                       k23 = st == 0x23 && SafeCopy(sa + 0x1C, &cnt, 1) ? 0x100u | cnt : 0;
        if (k47 | k23)
        {
            const bool fresh = (k47 && k47 != s_k47) || (k23 && k23 != s_k23);
            if (k47) s_k47 = k47;
            if (k23) s_k23 = k23;
            if (fresh && (!s_swMs || MsAge(s_swMs, now) > 300))
            {
                s_combo = s_swMs && MsAge(s_swMs, now) < 1500 ? 1 - s_combo : 0;
                s_swings++;
                s_swMs = now | 1;
            }
            key = 0x47000000u | (s_swings & 0xFFFF);
            clip = 4 + s_combo;
        }
    }
    if (key && key != s_key)
    {
        s_key = key;
        if (clip >= 0)
        {
            s_clip = clip;
            s_t0 = now;
            s_part = -1;
            g_itemAnimLast = clip;
            InterlockedIncrement(&g_itemAnims);
        }
    }
    // A grab or a hit ends what the player was doing (VA 0x717F70, 0x778940), so the sample ends it too, before its
    // time is up: a grab (AT 70, 71, 79) all of it, a hit (the flinch, AT 82) a swing of the jack. Otherwise she would
    // swing on in the android's hands, or start the swing's second half afterwards.
    if (MeleeOn() && (ptype == 70 || ptype == 71 || ptype == 79 || (ptype == 82 && s_clip >= 4))) s_clip = -1;
    if (s_clip < 0) return false;
    const ItemClip& ic = kItemClips[s_clip];
    const DWORD el = now - s_t0, total = ic.partMs[0] + (ic.part[1] ? ic.partMs[1] : 0);
    if (el >= total)
    {
        s_clip = -1;
        return false;
    } // The clip plays whole, even if the game's action ends first
    const int part = (ic.part[1] && el >= ic.partMs[0]) ? 1 : 0;
    if (part != s_part)
    {
        s_part = part;
        s_seq = (uint8_t)(0x40 | ((s_seq + 1) & 0x3F));
    } // Each part is a request of its own
    memset(req, 0, 23 * sizeof(uint32_t));
    req[9] = HASH_1ST_PERSON;
    req[10] = s_h[s_clip][part];
    req[11] = req[12] = 0xFFFFFFFFu;
    req[13] = 1; // The whole clip, once
    const float speed = ic.speed, blendIn = s_clip >= 4 ? 0.10f : 0.15f, unset = -1.0f,
                blendOut = s_clip >= 4 ? 0.20f : 0.25f; // The jack's swings blend faster
    memcpy(&req[14], &speed, 4);
    memcpy(&req[16], &blendIn, 4);
    memcpy(&req[18], &unset, 4);
    memcpy(&req[19], &blendOut, 4);
    req[21] = 0x400C2C38u; // The flags of a door panel hack's request: played in place, no alignment markers
    *seq = s_seq;
    return true;
}
// ---- scene recipes ----
// A story scene that the player lives through in first person is one long clip (Mission 2's walkway collapse,
// m04_scene01: 17.6 s), and no body has a third-person version of it. Instead she plays her own clips, timed by the
// scene's events: while the partner's samples show the scene's clip, the step for the time since it began stands in for
// it. A step is one of the clips above, played in place. The samples still move her, so she falls through the floor
// with the partner.
// The log names a scene with neither a recipe nor a clip ("the partner played <clip> ... no clip of hers for it").
// coop.ini relay_scenes = 0 turns the recipes off.
struct SceneStep
{
    float at;
    const char* clip;
    float blendIn;
};
struct SceneRecipe
{
    const char* scene;
    const char* what;
    SceneStep step[6];
};
static const SceneRecipe kSceneRecipes[] = {
    // CAGEAnimation_tunnel_fall at its play speed of 0.6: the walkway gives way at 0 s, impact at 2.8 s, the slide down
    // the baggage ramp from 5.4 s, the floor at 8.2 s, the end at 17.6 s. She is knocked onto her back, stays down
    // through the slide and gets up at the end.
    {"m04_scene01", "the walkway collapse",
        {{0.0f, "melee_impact_0_to_ground", 0.2f}, {3.3f, "jb_se_on_floor_idle_01", 0.8f},
            {14.3f, "jb_se_on_floor_exit_standard", 0.3f}, {-1.0f, nullptr, 0.0f}}},
};
#define N_SCENES (int)(sizeof(kSceneRecipes) / sizeof(kSceneRecipes[0]))
static uint32_t g_scHash[N_SCENES], g_scStepHash[N_SCENES][6];
static int g_scSteps[N_SCENES];
static volatile bool g_scReady = false;
static volatile bool g_scenesOn = true; // coop.ini relay_scenes: only what this machine shows, so the two may differ
static void ScenesInit()
{
    for (int i = 0; i < N_SCENES; i++)
    {
        g_scHash[i] = Fnv1a(kSceneRecipes[i].scene);
        int k = 0;
        for (; k < 6 && kSceneRecipes[i].step[k].clip; k++) g_scStepHash[i][k] = Fnv1a(kSceneRecipes[i].step[k].clip);
        g_scSteps[i] = k;
    }
    MemoryBarrier();
    g_scReady = true;
}
static int SceneFind(uint32_t clip)
{
    if (!g_scReady || !g_scenesOn) return -1;
    for (int i = 0; i < N_SCENES; i++)
        if (g_scHash[i] == clip) return i;
    return -1;
}
// The scene shown now. The engine's tick and the display tick both come here (SceneSubst). A frame in which they
// disagree does no harm: RcPartner starts a clip only after it was shown for 50 ms.
static long g_scKey = 0;
static DWORD g_scT0 = 0;
static int g_scStep = -1;
static volatile long g_scShown = 0, g_scStepsShown = 0;
static uint32_t SceneSubst(uint8_t seq, uint32_t clip) // The clip to play: in a scene its step's, otherwise the same
{
    const int si = SceneFind(clip);
    if (si < 0) return clip;
    const long key = PClipKey(seq, clip);
    const DWORD now = GetTickCount();
    if (key != g_scKey)
    {
        g_scKey = key;
        g_scT0 = now;
        g_scStep = -1;
        InterlockedIncrement(&g_scShown);
    }
    const float el = (float)(now - g_scT0) / 1000.0f;
    int k = 0;
    for (int i = 0; i < g_scSteps[si]; i++)
        if (el >= kSceneRecipes[si].step[i].at) k = i;
    if (k != g_scStep)
    {
        g_scStep = k;
        InterlockedIncrement(&g_scStepsShown);
    }
    return g_scStepHash[si][k];
}
static DWORD g_scOffMs = 0;
// Engine thread (PartnerBodyTick); off: the samples show no scene. After 0.3 s of that the same scene would start over
// (after a reload). Not at once: the display tick may still show it for a frame.
static void SceneIdle(bool off)
{
    if (!off)
    {
        g_scOffMs = 0;
        return;
    }
    const DWORD now = GetTickCount();
    if (!g_scOffMs)
        g_scOffMs = now | 1;
    else if (MsAge(g_scOffMs, now) >= 300)
        g_scKey = 0;
}
// Main loop: files one request for each step of a scene, and has their clips loaded
static void SceneFileSteps(const PAnimMsg& a)
{
    const int si = SceneFind(a.req[10]);
    if (si < 0) return;
    for (int k = 0; k < g_scSteps[si]; k++)
    {
        PReq& r = g_pReq[g_pReqNext];
        g_pReqNext = (g_pReqNext + 1) % PREQ_N;
        uint32_t q[23];
        memset(q, 0, sizeof(q)); // Our own request: the whole clip once, in place, at its own speed
        q[9] = HASH_E_RIPLEY;
        q[10] = g_scStepHash[si][k];
        q[11] = q[12] = 0xFFFFFFFFu;
        q[13] = 1;
        const float one = 1.0f, bi = kSceneRecipes[si].step[k].blendIn, unset = -1.0f, bo = 0.3f;
        memcpy(&q[14], &one, 4);
        memcpy(&q[16], &bi, 4);
        memcpy(&q[18], &unset, 4);
        memcpy(&q[19], &bo, 4);
        q[21] = 0x400C2C38u; // Played in place, no alignment markers: the samples move her
        InterlockedIncrement(&r.ver);
        r.key = PClipKey(a.seq, g_scStepHash[si][k]);
        memcpy(r.req, q, sizeof(r.req));
        MemoryBarrier();
        InterlockedIncrement(&r.ver);
        PartnerPrefetch(g_scStepHash[si][k]);
    }
    printf("[partner] the partner's %s (%s): her scene recipe, %d steps\n", kSceneRecipes[si].what,
        kSceneRecipes[si].scene, g_scSteps[si]);
}
// Main loop: files a request of the partner's (in the echo test this player's)
static void PartnerAnimFile(const PAnimMsg& a)
{
    PReq& r = g_pReq[g_pReqNext];
    g_pReqNext = (g_pReqNext + 1) % PREQ_N;
    InterlockedIncrement(&r.ver);
    r.key = PClipKey(a.seq, a.req[10]);
    memcpy(r.req, a.req, sizeof(r.req));
    MemoryBarrier();
    InterlockedIncrement(&r.ver);
    PartnerPrefetch(a.req[10]);
    SceneFileSteps(a);
    InterlockedIncrement(&g_pReqRecv);
}
struct PAnimObs
{
    bool on;
    uint8_t seq;
    uint32_t set, clip;
    double t0, t1;
    float p0[3], p1[3];
};
static PAnimObs g_pAnim = {};
static volatile long g_pAnimSeen = 0;
static void PAnimEnd() // Main loop: the partner's clip is over, which gives one line in the log
{
    if (!g_pAnim.on) return;
    g_pAnim.on = false;
    InterlockedIncrement(&g_pAnimSeen);
    char b1[24], b2[24];
    const float dx = g_pAnim.p1[0] - g_pAnim.p0[0], dy = g_pAnim.p1[1] - g_pAnim.p0[1],
                dz = g_pAnim.p1[2] - g_pAnim.p0[2];
    const int hi = HerClipFind(g_pAnim.clip), si = SceneFind(g_pAnim.clip);
    printf("[partner] the partner played %s (%s): %.2f s, moved %.2f m across and %.2f m up/down -- %s%s\n",
        PlayerClipName(g_pAnim.clip, b1, sizeof(b1)), PlayerClipName(g_pAnim.set, b2, sizeof(b2)),
        g_pAnim.t1 - g_pAnim.t0, sqrtf(dx * dx + dz * dz), dy,
        si >= 0   ? "on her body as her scene recipe: "
        : hi >= 0 ? "on her body as "
                  : "no clip of hers for it (she walks or stands where they are)",
        si >= 0   ? kSceneRecipes[si].what
        : hi >= 0 ? kHerClips[hi].to
                  : "");
}
static void PAnimObserve(const PBodyMsg& m, double t) // Main loop, each filed sample; t: on the sender's timeline
{
    if (m.type == 18)
    {
        if (!g_pAnim.on || m.seq != g_pAnim.seq || m.clip != g_pAnim.clip)
        {
            PAnimEnd();
            g_pAnim.on = true;
            g_pAnim.seq = m.seq;
            g_pAnim.set = m.set;
            g_pAnim.clip = m.clip;
            g_pAnim.t0 = t;
            memcpy(g_pAnim.p0, m.pos, 12);
        }
        g_pAnim.t1 = t;
        memcpy(g_pAnim.p1, m.pos, 12);
    }
    else
        PAnimEnd();
}
static void PartnerFile(const PBodyMsg& m) // Main loop: files a sample
{
    if (!g_pCsReady || !g_pRecvOn) return;
    if (!BodyFinite(m.pos, 3, 1e5f) || !BodyFinite(&m.yaw, 1, 1000.0f))
    {
        InterlockedIncrement(&g_pRecvBad);
        return;
    }
    InterlockedIncrement(&g_pRecvPkt);
    InterlockedIncrement(&g_pTypeSeen[m.type]);
    g_pTypeNow = m.type;
    if (m.flags & BF_DEAD) InterlockedIncrement(&g_pDeadSeen);
    if (m.flags & BF_CROUCH) InterlockedIncrement(&g_pCrouchSeen);
    EnterCriticalSection(&g_pCs);
    const int st = g_pClk.Stamp(m.timeMs, NowSec());
    const double t = g_pClk.senderT;
    if (st == 2)
    {
        g_pRingCount = 0;
        InterlockedIncrement(&g_pRecvResets);
    } // A new timeline: the old samples don't belong to it
    if (st < 0)
        InterlockedIncrement(&g_pRecvStale);
    else if (st > 0)
    { // 0: the same instant again
        BodySnap& s = g_pRing[g_pRingHead];
        memset(&s, 0, sizeof(s));
        s.t = t;
        memcpy(s.pos, m.pos, 12);
        s.yaw = m.yaw;
        s.type = m.type;
        s.flags = (uint8_t)(m.flags & (BF_CROUCH | BF_DEAD));
        s.word = (uint8_t)(m.flags & HW_ALL);
        s.st = m.st;
        s.seq = m.seq;
        s.clip = m.type == 18 ? m.clip : 0;
        HerHandsFile(m, &s);
        g_pRingHead = (g_pRingHead + 1) % PBODY_RING;
        if (g_pRingCount < PBODY_RING) g_pRingCount++;
    }
    LeaveCriticalSection(&g_pCs);
    if (st >= 0) PAnimObserve(m, t); // Outside the lock: it may print, and the playback only tries the lock
}
static void PartnerOnBody(const unsigned char* p, int n) // Main loop: a sample from the partner
{
    if (g_echoOn)
    {
        InterlockedIncrement(&g_pNetInEcho);
        return;
    } // The echo test plays only this machine's own samples
    if (n < (int)sizeof(PBodyMsg))
    {
        InterlockedIncrement(&g_pRecvBad);
        return;
    }
    PBodyMsg m;
    memcpy(&m, p, sizeof(m));
    PartnerFile(m);
}
// Main loop: the request of a scripted animation from the partner
static void PartnerOnAnim(const unsigned char* p, int n)
{
    if (g_echoOn)
    {
        InterlockedIncrement(&g_pNetInEcho);
        return;
    }
    if (n < (int)sizeof(PAnimMsg))
    {
        InterlockedIncrement(&g_pRecvBad);
        return;
    }
    if (!g_pRecvOn) return;
    PAnimMsg a;
    memcpy(&a, p, sizeof(a));
    PartnerAnimFile(a);
}
static void PartnerStreamClear() // Main loop: forgets the samples and their timeline (a new body, or none)
{
    if (!g_pCsReady) return;
    EnterCriticalSection(&g_pCs);
    g_pRingCount = 0;
    const long r = g_pClk.resets;
    g_pClk = StreamClock();
    g_pClk.resets = r;
    LeaveCriticalSection(&g_pCs);
}
static bool PartnerNewest(float pos[3], float* yaw) // Main loop: the partner's newest place, if there is one
{
    bool ok = false;
    if (!g_pCsReady) return false;
    EnterCriticalSection(&g_pCs);
    if (g_pRingCount)
    {
        const BodySnap& s = g_pRing[(g_pRingHead + PBODY_RING - 1) % PBODY_RING];
        memcpy(pos, s.pos, 12);
        *yaw = s.yaw;
        ok = true;
    }
    LeaveCriticalSection(&g_pCs);
    return ok;
}

// ---- sending (main loop) ----
// The newest sample once, and each new request. In the echo test they go into a queue back to this machine.
struct EchoItem
{
    DWORD due;
    uint8_t kind;
    union {
        PBodyMsg b;
        PAnimMsg a;
    };
}; // kind: NK_PBODY or NK_PANIM
#define ECHO_N 2048 // More than a minute of samples
static EchoItem g_echoQ[ECHO_N];
static unsigned g_echoHead = 0, g_echoTail = 0; // Main loop only
static volatile long g_pSentPkt = 0, g_pEchoed = 0, g_pEchoFull = 0;
static bool EchoPut(uint8_t kind, const void* msg)
{
    if (g_echoHead - g_echoTail >= ECHO_N)
    {
        InterlockedIncrement(&g_pEchoFull);
        return false;
    }
    EchoItem& e = g_echoQ[g_echoHead % ECHO_N];
    e.due = GetTickCount() + g_echoDelayMs;
    e.kind = kind;
    if (kind == NK_PANIM)
        memcpy(&e.a, msg, sizeof(PAnimMsg));
    else
        memcpy(&e.b, msg, sizeof(PBodyMsg));
    g_echoHead++;
    return true;
}
static void PartnerSend(bool link)
{
    { // The request of a new scripted animation, sent before the sample that shows it
        static long s_rsent = 0;
        const long r0 = g_pReqOutSeq;
        if (!(r0 & 1) && r0 != s_rsent)
        {
            MemoryBarrier();
            PAnimMsg a;
            memcpy(&a, &g_pReqOut, sizeof(a));
            MemoryBarrier();
            if (g_pReqOutSeq == r0)
            {
                s_rsent = r0;
                NetHeader(a.h, NK_PANIM);
                if (g_echoOn)
                {
                    if (EchoPut(NK_PANIM, &a) && g_pRecvOn) PartnerPrefetch(a.req[10]);
                } // Her clip is asked for now: it plays when the delay is up
                else if (link && cooplink::SendReliable(&a, sizeof(a)))
                    InterlockedIncrement(&g_pReqSent);
            }
        }
    }
    static long s_sent = 0;
    const long v0 = g_pOutSeq;
    if ((v0 & 1) || v0 == s_sent) return;
    MemoryBarrier();
    PBodyMsg m;
    memcpy(&m, &g_pOut, sizeof(m));
    MemoryBarrier();
    if (g_pOutSeq != v0) return; // Written meanwhile: the next pass takes the newer one
    s_sent = v0;
    NetHeader(m.h, NK_PBODY);
    if (g_echoOn)
    {
        EchoPut(NK_PBODY, &m);
        return;
    }
    if (link && cooplink::SendNow(&m, sizeof(m))) InterlockedIncrement(&g_pSentPkt);
}
// Main loop: files each sample and request of the echo test when its delay is up, as if a partner had sent it
static void PartnerEchoPump()
{
    const DWORD now = GetTickCount();
    while (g_echoTail != g_echoHead)
    {
        const EchoItem& e = g_echoQ[g_echoTail % ECHO_N];
        if ((int32_t)(now - e.due) < 0) break;
        if (e.kind == NK_PANIM)
        {
            if (g_pRecvOn) PartnerAnimFile(e.a);
        }
        else
        {
            PartnerFile(e.b);
            InterlockedIncrement(&g_pEchoed);
        }
        g_echoTail++;
    }
}

// ---- her movement is the partner's ----
// The engine moves a character by its animation's root motion (update1, VA 0x7C67B0: the position plus the root delta
// at chr+0x730; then the agent step's velocity, VA 0xB85160). Her walk clips stride at speeds of their own (the
// crouched ones, the player's first-person clips, barely move at all): with them alone she would fall behind and be
// snapped forward again and again. Instead the agent step gets the partner's horizontal velocity at this moment of
// their stream, plus a correction of 3 times the error, at most 2.5 m/s. The vertical part (gravity, steps, ramps)
// stays the engine's. Her walk's blend gets the same velocity, so that her legs match it.
static volatile bool g_pHold = false; // Set by PartnerBodyTick: a snap to the partner's place didn't hold, so she waits
static volatile long g_pVelOverrides = 0, g_pHolds = 0;
static inline void PartnerCorr(const float* tp, const float* p, float* cx, float* cz)
{
    float fx = 3.0f * (tp[0] - p[0]), fz = 3.0f * (tp[2] - p[2]);
    const float fl = sqrtf(fx * fx + fz * fz);
    if (fl > 2.5f)
    {
        fx *= 2.5f / fl;
        fz *= 2.5f / fl;
    }
    *cx = fx;
    *cz = fz;
}

// ---- the playback (engine thread): her sample at this frame's moment, and her walk's inputs from it ----
static volatile float g_pDelayMs = 0.0f;
static volatile long g_pStarved = 0, g_pBusy = 0, g_pPlayFrames = 0;
static uint32_t g_pMomMs = 0;
// For props.h, on this thread only. g_pMomMs: the newest sample's stamp, g_pMomSender: its time on the timeline,
// g_pMomPlay: the moment shown now, g_pMomAt: when that was.
static double g_pMomSender = 0.0, g_pMomPlay = 0.0, g_pMomAt = 0.0;
static void PartnerPlaybackTick()
{
    if (!g_pCsReady) return;
    const uintptr_t chr = g_copy[COPY_PARTNER].chr;
    const long gen = g_copy[COPY_PARTNER].gen;
    BodyNow& o = g_bnow[COPY_PARTNER];
    if (!chr)
    {
        if (o.valid)
        {
            InterlockedIncrement(&o.ver);
            o.valid = false;
            MemoryBarrier();
            InterlockedIncrement(&o.ver);
        }
        return;
    }
    if (!TryEnterCriticalSection(&g_pCs))
    {
        InterlockedIncrement(&g_pBusy);
        return;
    } // A sample is being filed: the last frame's stays
    static StreamPlayback s_pb;
    static float s_delay = 100.0f;
    static bool s_starvedLast = false;
    static BodySnap ord[PBODY_RING];
    BodySnap cur;
    bool ok = false;
    const double now = NowSec();
    if (g_pClk.have && g_pRingCount > 0)
    {
        const double tPlay = s_pb.Instant(now, g_pClk, s_delay, s_starvedLast);
        g_pMomMs = g_pClk.lastMs;
        g_pMomSender = g_pClk.senderT;
        g_pMomPlay = tPlay;
        g_pMomAt = now; // With these props.h plays the partner's shots at their moment
        const bool starvedNow = tPlay > g_pClk.senderT + 0.005;
        const int n = g_pRingCount;
        for (int k = 0; k < n; k++) ord[k] = g_pRing[(g_pRingHead - n + k + 2 * PBODY_RING) % PBODY_RING];
        bool starved = false;
        ok = BodyAt(ord, n, tPlay, &cur, &starved);
        if (starvedNow) InterlockedIncrement(&g_pStarved);
        s_starvedLast = starvedNow;
        g_pDelayMs = s_delay;
    }
    LeaveCriticalSection(&g_pCs);
    // Her walk's inputs, smoothed over 80 ms: the velocity she moves at (the partner's, plus the correction toward
    // their place) in the frame of her facing, and their turn rate. Forward is the facing (sin yaw, cos yaw), lateral
    // its matrix's first row (cos yaw, -sin yaw). While she waits (g_pHold) she stands.
    static float s_v[2] = {0.0f, 0.0f}, s_turn = 0.0f, s_vy = 0.0f;
    static double s_prev = 0.0;
    static long s_gen = -1;
    if (gen != s_gen)
    {
        s_gen = gen;
        s_v[0] = s_v[1] = s_turn = s_vy = 0.0f;
    }
    float dt = s_prev > 0.0 ? (float)(now - s_prev) : 0.0167f;
    s_prev = now;
    if (dt < 0.002f) dt = 0.002f;
    if (dt > 0.1f) dt = 0.1f;
    if (ok)
    {
        const float k = 1.0f - expf(-dt / 0.08f);
        float tr = cur.yawRate;
        if (tr > 6.0f || tr < -6.0f) tr = 0.0f; // A snap turn, not a turn rate
        float tx = 0.0f, tz = 0.0f;
        if (!g_pHold)
        {
            float p3[3], cx = 0.0f, cz = 0.0f;
            if (SafeCopy(chr + OFF_CHR_POS, p3, 12)) PartnerCorr(cur.pos, p3, &cx, &cz);
            tx = cur.vel[0] + cx;
            tz = cur.vel[1] + cz;
        }
        else
            tr = 0.0f;
        s_v[0] += (tx - s_v[0]) * k;
        s_v[1] += (tz - s_v[1]) * k;
        s_turn += (tr - s_turn) * k;
        const float ry = cur.vy > -8.0f && cur.vy < 8.0f ? cur.vy : 0.0f;
        s_vy += (ry - s_vy) * k;
        cur.vy = s_vy; // Tells climbing on a ladder from holding still
        const float sy = sinf(cur.yaw), cy = cosf(cur.yaw);
        cur.blend[0] = s_v[0] * sy + s_v[1] * cy;
        cur.blend[1] = s_v[0] * cy - s_v[1] * sy;
        cur.blend[2] = 0.0f;
        cur.blend[3] = s_turn;
        cur.spd = sqrtf(s_v[0] * s_v[0] + s_v[1] * s_v[1]);
        if (cur.spd > 0.15f) cur.flags |= BF_CYCLE; // Marks a walking body
        InterlockedIncrement(&g_pPlayFrames);
    }
    else
    {
        s_v[0] = s_v[1] = s_turn = s_vy = 0.0f;
    }
    // The height of this player's moving floor, if the partner rides on it too (ride.h)
    if (ok) RideBodyY(COPY_PARTNER, gen, &cur);
    InterlockedIncrement(&o.ver); // Odd: being written
    o.valid = ok;
    o.gen = gen;
    if (ok) o.s = cur;
    MemoryBarrier();
    InterlockedIncrement(&o.ver); // Even: complete
}

// ---- her walk's speeds ----
// The walk cycle's update (VA 0x66D4B0) computes its forward and lateral speeds from the cycle's P block, with VA
// 0x43CD30 __thiscall(act+0x44, float heading, float* lat, float* fwd) ret 0xC, and hands them to the motion component
// (VA 0x68D6D0) as the velocity that the clips are matched to. Her P block is her own logic's and empty, so while her
// update runs the results are replaced by the partner's speeds.
#define RVA_LOCAL_VEL 0x03CD30
typedef void(__fastcall* tLocalVel)(void* self, void* edx, float heading, float* lat, float* fwd);
static tLocalVel oLocalVel = nullptr;
static bool g_localVelOk = false;
static __declspec(thread) uintptr_t t_cycAct = 0;
static __declspec(thread) float t_cycLat = 0.0f, t_cycFwd = 0.0f;
static volatile long g_pVelWrites = 0;
// Called often: in every walking character's cycle update
static void __fastcall hLocalVel(void* self, void* edx, float heading, float* lat, float* fwd)
{
    oLocalVel(self, edx, heading, lat, fwd);
    const uintptr_t a = t_cycAct;
    if (a && reinterpret_cast<uintptr_t>(self) == a + 0x44)
    {
        *lat = t_cycLat;
        *fwd = t_cycFwd;
        InterlockedIncrement(&g_pVelWrites);
    }
}

// ---- her apply: slot [4] of her controller, in the engine's display tick and on its thread ----
static volatile long g_pWalkStarts = 0, g_pIdleStarts = 0, g_pRestarts = 0, g_pEngineHeld = 0, g_pStartOther = 0,
                     g_pApplyFaults = 0, g_pCycFrames = 0;
static volatile long g_pClipStarts = 0, g_pClipRefused = 0, g_pClipWaitFrames = 0, g_pClipLate = 0, g_pClipNoReq = 0,
                     g_pClipKept = 0, g_pClipDone = 0;
// The action types that the engine itself plays on her (a fall, a hit, a grab, a death, a traversal): never replaced
static bool PartnerEngineOwns(uint8_t t)
{
    switch (t)
    {
    case 9:
    case 10:
    case 11:
    case 12:
    case 13:
    case 14:
    case 15:
    case 18:
    case 19:
    case 48:
    case 49:
    case 50:
    case 51:
    case 52:
    case 60:
    case 61:
    case 62:
    case 63:
    case 64:
    case 65:
    case 66:
    case 67:
    case 68:
    case 69:
    case 70:
    case 71:
    case 72:
    case 73:
    case 78:
    case 79:
    case 80:
    case 81:
    case 82:
    case 86:
    case 87:
    case 90: return true;
    }
    return t >= 22 && t <= 37;
}
static bool HerAway(uintptr_t chr) // In a __try: the partner is more than 0.8 m from her
{
    static __declspec(thread) BodyNow bn;
    if (!BodyNowRead(COPY_PARTNER, &bn)) return false;
    const float* p = reinterpret_cast<const float*>(chr + OFF_CHR_POS);
    const float dx = bn.s.pos[0] - p[0], dz = bn.s.pos[2] - p[2];
    return dx * dx + dz * dz > 0.64f;
}
static inline bool HerHalf(uint8_t t)
{
    return t == 68 || t == 70 || t == 71 || t == 79;
} // A flinch (68), a grab's end (70), her half of a grab (71, 79): that clip moves all of her
// In a __try: her half of a grab, or a flinch, has played out, so she follows the partner's stream again
static inline bool PartnerEngineDone(uintptr_t act, uint8_t t)
{
    if (!MeleeOn() || !HerHalf(t)) return false;
    // A flinch also ends when the partner moves away
    return (*reinterpret_cast<const uint8_t*>(act + 8) & 4) ||
           (t == 68 && HerAway(*reinterpret_cast<const uintptr_t*>(act + 4)));
}
// ---- her flinch ----
// A strike that lands on her here (on the host an android's at the partner, on the client a copy's at the host's
// player) is for the other machine to take: bus.h sends it there or drops it. To show it here too, bus.h notes who
// struck, and slot [4] plays a person's flinch on her (AT 68: its clips are in her set, its start turns it by where the
// striker stands). It never replaces an action of the engine's on her, nor a clip of the partner's except a swing.
static volatile LONG64 g_herHitBy = 0;
static volatile DWORD g_herHitMs = 0;
static volatile long g_herFlinches = 0;
static void HerStruck(uint64_t by)
{
    InterlockedExchange64(&g_herHitBy, (LONG64)by);
    g_herHitMs = GetTickCount() | 1;
} // Any thread
// In a __try, in one of the partner's clips: is it a swing of the jack (kItemClips 4 and 5, two parts each)?
static bool HerSwings(uintptr_t act)
{
    static const uint32_t s_h[4] = {Fnv1a(kItemClips[4].part[0]), Fnv1a(kItemClips[4].part[1]),
        Fnv1a(kItemClips[5].part[0]), Fnv1a(kItemClips[5].part[1])};
    const uint32_t clip = *reinterpret_cast<const uint32_t*>(act + 0x44 + 10 * 4);
    for (const uint32_t h : s_h)
        if (clip == h) return true;
    return false;
}
// Slot [4], in the caller's __try; true: she has a new action
static bool HerFlinch(uintptr_t chr, uintptr_t act, uint8_t aty, bool ours)
{
    if (!g_herHitMs) return false;
    const long age = MsAge(g_herHitMs, GetTickCount());
    g_herHitMs = 0;
    const uint64_t by = (uint64_t)InterlockedExchange64(&g_herHitBy, 0);
    const bool swing = ours && aty == 18 && HerSwings(act); // A hit ends the partner's own swing too (VA 0x778940)
    if (age > 400 || !by || !MeleeOn() || !g_se[SE_RAW68].ok || !g_se[SE_LISTENER].ok || (aty == 18 && !swing) ||
        (!ours && PartnerEngineOwns(aty) && !PartnerEngineDone(act, aty)) || !ChrHealth(chr))
        return false;
    const uintptr_t a = FindCharByHandle(by);
    const int cls = a ? ChrClass(a) : -1;
    // Only a person's or an android's strike: the Alien and the facehugger only kill
    if (cls < 2 || cls == 5) return false;
    const float* p = reinterpret_cast<const float*>(chr + OFF_CHR_POS);
    const float* q = reinterpret_cast<const float*>(a + OFF_CHR_POS);
    __declspec(align(16)) float dir[4] = {p[0] - q[0], 0.0f, p[2] - q[2], 0.0f};
    const float l = sqrtf(dir[0] * dir[0] + dir[2] * dir[2]);
    if (!(l > 0.05f && l < 5.0f)) return false;
    dir[0] /= l;
    dir[2] /= l;
    t_rcSelf = 1;
    OwnPrologue(act);
    reinterpret_cast<void(__fastcall*)(void*, void*, uintptr_t, uint32_t, const float*, uint32_t)>(
        g_base + g_se[SE_RAW68].rva)(reinterpret_cast<void*>(act), nullptr, a, 0, dir, 0);
    Vcall(act, 0x60 / 4);
    t_rcSelf = 0;
    if (!*reinterpret_cast<const uintptr_t*>(act + 0x14))
        *reinterpret_cast<uint8_t*>(act + 8) |= 4; // No animation tree: over at once
    if (swing)
    {
        RelayCtrl& c = g_rc[COPY_PARTNER];
        InterlockedExchange(&c.pDoneKey, c.pClipKey);
    } // The swing isn't started again once the flinch is over
    InterlockedIncrement(&g_herFlinches);
    return true;
}
// ---- her half of a grab is never left standing ----
// A person's half of a grab ends in their death: the Alien's victim has no other end unless it is a player (VA
// 0x655CD5), and an android's finisher waits after its kill (VA 0x652E90). But only the partner's machine decides her
// death (Character::Kill is refused for her, health.h). So her half is marked as finished when it has been out of the
// pairs' map for 2 s with no word of a death (that comes once a second) or has lasted a minute, and a grab's end or a
// flinch after 8 s. Then she follows the partner's stream again (PartnerEngineDone).
static volatile long g_herHalfCut = 0;
static double g_herGrabAt = -1e9; // The game's clock when an android last held her (prey.h: how soon the next one may)
static void HerHalfTick(uintptr_t chr, uintptr_t act, uint8_t t) // Only in slot [4], in the caller's __try
{
    if (t == 71) g_herGrabAt = *reinterpret_cast<const double*>(g_base + RVA_GAME_TIME);
    static DWORD s_ms = 0, s_off = 0;
    static uint8_t s_seq = 0, s_t = 0; // s_ms: since when this one lasts; s_off: since when it is out of the pairs' map
    // The Alien's swipe lets go at once. Her clip goes on for 5.3 s, down and up again, and ends by itself.
    const bool swiped = t == 79 && *reinterpret_cast<const uint8_t*>(act + 0xDA);
    const bool held = t == 71 || (t == 79 && !swiped), ending = t == 70 || t == 68 || swiped;
    const uint8_t sq = *reinterpret_cast<const uint8_t*>(act + 0x19);
    if (!MeleeOn() || !(held || ending) || (*reinterpret_cast<const uint8_t*>(act + 8) & 4))
    {
        s_ms = 0;
        return;
    }
    const DWORD now = GetTickCount();
    if (!s_ms || s_seq != sq || s_t != t)
    {
        s_ms = now | 1;
        s_off = 0;
        s_seq = sq;
        s_t = t;
    }
    if (held && HerHeld(chr, act, t))
        s_off = 0;
    else if (!s_off)
        s_off = now | 1;
    if (held ? MsAge(s_off ? s_off : now, now) < 2000 && MsAge(s_ms, now) < 60000 : MsAge(s_ms, now) < 8000) return;
    *reinterpret_cast<uint8_t*>(act + 8) |= 4;
    s_ms = 0;
    InterlockedIncrement(&g_herHalfCut);
}
// Her dead body stays where it is. About a second after a death the engine makes the body a corpse: its place on the
// navmesh (chr+0x42A8) and its second physics body go, then it leaves the list of characters (VA 0x799640: chr+0x2F9).
// With nothing to stand on it would fall through the floor, 100 m in two seconds, in view of a player who watches, and
// on to the edge of the physics world (512 m). So from then on its velocity holds it in place. In a locker or a
// trolley, where it can't stand on the floor, it is held from its death on.
// The agent step's thread (hAgentVel, in its __try), called often; true: held
static bool HerCorpseVel(uintptr_t chr, const float* p, float* out)
{
    static long s_n = -1;
    static float s_at[3] = {};
    if (!ChrDead(chr))
    {
        g_herDead = 0;
        return false;
    } // The object is a living character again
    // Still a character, not yet a corpse
    if (*reinterpret_cast<const uintptr_t*>(chr + OFF_CHR_NAV) && !g_herDeadHid) return false;
    if (s_n != g_herDeaths)
    {
        s_n = g_herDeaths;
        memcpy(s_at, p, 12);
        InterlockedIncrement(&g_herKept);
    }
    for (int k = 0; k < 3; k++)
    {
        const float v = (s_at[k] - p[k]) * 8.0f;
        out[k] = v > 2.0f ? 2.0f : v < -2.0f ? -2.0f : v;
    }
    out[3] = 0.0f;
    return true;
}
// The agent step's thread (hAgentVel), called often: it only reads
static bool PartnerAgentVel(uintptr_t chr, const float* p, const float* vel, float* out)
{
    const RelayCtrl& c = g_rc[COPY_PARTNER];
    if (c.state != 1 || c.chr != chr || g_pHold) return false; // She waits: the engine's own velocity, her idle's
    BodyNow bn;
    if (!BodyNowRead(COPY_PARTNER, &bn) || bn.gen != g_copy[COPY_PARTNER].gen) return false;
    const uintptr_t act = *reinterpret_cast<const uintptr_t*>(chr + OFF_CHR_ACTION);
    if (!act) return false;
    const uint8_t aty = *reinterpret_cast<const uint8_t*>(act + 0x1A);
    const bool ours = c.startedOk && aty == c.startedType && *reinterpret_cast<const uint8_t*>(act + 0x19) == c.mySeq;
    // An action of the engine's places her itself, and in the partner's scripted animations PartnerBodyTick holds her.
    if (aty == 18 || (!ours && PartnerEngineOwns(aty) && !PartnerEngineDone(act, aty))) return false;
    float cx = 0.0f, cz = 0.0f;
    PartnerCorr(bn.s.pos, p, &cx, &cz);
    out[0] = bn.s.vel[0] + cx;
    out[1] = vel[1];
    out[2] = bn.s.vel[1] + cz;
    out[3] = vel[3];
    InterlockedIncrement(&g_pVelOverrides);
    return true;
}
static void RcPartner(RelayCtrl* c)
{
    static __declspec(thread) BodyNow bn;
    const bool body = BodyNowRead(COPY_PARTNER, &bn) && bn.gen == c->gen;
    const uintptr_t chr = c->chr;
    const GameBase b = g_base;
    __try
    {
        uintptr_t act = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_ACTION);
        if (!act) return;
        if (HerDeathStep(chr, act))
        {
            RcDeadTick(chr, *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_ACTION));
            return;
        } // The partner has died, so she does here too
        if (MeleeOn() && ReactPending(chr))
        {
            CopyReaction(COPY_PARTNER, chr);
            act = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_ACTION);
        } // A grab of her, or its end, that her brain's tick hasn't started
        uint8_t aty = *reinterpret_cast<uint8_t*>(act + 0x1A);
        bool ours = c->startedOk && aty == c->startedType && *reinterpret_cast<uint8_t*>(act + 0x19) == c->mySeq;
        if (HerFlinch(chr, act, aty, ours))
        {
            act = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_ACTION);
            aty = *reinterpret_cast<uint8_t*>(act + 0x1A);
            ours = false;
        }
        if (!ours) HerHalfTick(chr, act, aty);
        // 1. Walking (above 0.25 m/s) or standing (below 0.10) at this moment of the partner's stream. It is the speed
        // she moves at, so she also walks the last steps to the partner's place.
        if (!body || g_pHold)
            c->pMoving = 0;
        else if (!c->pMoving && bn.s.spd > 0.25f)
            c->pMoving = 1;
        else if (c->pMoving && bn.s.spd < 0.10f)
            c->pMoving = 0;
        uint8_t want = c->pMoving ? 56 : 1;
        // The engine's own action plays out. When it ends, the engine makes her idle and she follows the stream again.
        const bool engine = !ours && PartnerEngineOwns(aty) && !PartnerEngineDone(act, aty);
        // 1b. The partner's scripted animation at this moment. Her clip for it (kHerClips) starts when its request is
        // here, its data is loaded (PartnerBodyTick says so) and the playback has shown it for 50 ms: a request
        // replaced at once would only be a blip.
        const DWORD now = GetTickCount();
        const uint32_t pclip = body && bn.s.type == 18 ? SceneSubst(bn.s.seq, bn.s.clip) : bn.s.clip; // A scene's step
        const long key = body && bn.s.type == 18 ? PClipKey(bn.s.seq, pclip) : 0;
        if (key != c->pSeenKey)
        {
            c->pSeenKey = key;
            c->pSeenMs = now;
            c->pClipTries = 0;
        }
        static __declspec(thread) uint32_t req[23];
        const int hi = key && key != c->pFailKey ? HerClipFind(pclip) : -1;
        const bool haveReq = hi >= 0 && PartnerReqFind(key, req);
        if (hi >= 0 && !haveReq) InterlockedIncrement(&g_pClipNoReq);
        // Still on the rungs (below 0.10 m/s for 0.3 s, until above 0.25 m/s again): her ladder idle, whichever request
        // is shown. A partner who holds still keeps a climbing request on one frame of their clip, and on that frame
        // her climbing cycle would be her bind pose.
        int hw = hi;
        if (hi >= 0 && (kHerClips[hi].flags & HC_LOOP) && g_hcLadderIdle >= 0)
        {
            const float avy = fabsf(bn.s.vy);
            if (avy < 0.10f)
            {
                if (!c->pHoldMs) c->pHoldMs = now | 1;
                if (MsAge(c->pHoldMs, now) >= 300) c->pHold = 1;
            }
            else
            {
                c->pHoldMs = 0;
                if (avy > 0.25f) c->pHold = 0;
            }
            if (c->pHold) hw = g_hcLadderIdle;
        }
        else
        {
            c->pHold = 0;
            c->pHoldMs = 0;
        }
        bool clipNow = false;
        if (haveReq)
        {
            const uint32_t herCur = ours && aty == 18 ? *reinterpret_cast<const uint32_t*>(act + 0x44 + 10 * 4) : 0;
            const bool finished = ours && aty == 18 && (*reinterpret_cast<const uint8_t*>(act + 8) & 4) != 0;
            bool playing = ours && aty == 18 && c->pClipKey == key && herCur == g_hcTo[hw];
            // A looping clip of hers that is also the one wanted now (the climb, the hold) goes on through the
            // partner's next requests. A different one (they stop, turn or step off) starts its own.
            if (!playing && ours && aty == 18 && (c->pClipFlags & HC_LOOP) && (kHerClips[hw].flags & HC_LOOP) &&
                herCur == g_hcTo[hw])
            {
                c->pClipKey = key;
                playing = true;
                InterlockedIncrement(&g_pClipKept);
            }
            // Hers has played out while theirs goes on. A finished clip is her bind pose, so she walks or idles, and
            // this request's clip isn't started again.
            if (playing && finished && !(c->pClipFlags & HC_LOOP))
            {
                InterlockedExchange(&c->pDoneKey, key);
                playing = false;
                InterlockedIncrement(&g_pClipDone);
            }
            const bool done = c->pDoneKey == key;
            const bool ready = c->pReadyKey == key || now - c->pSeenMs > 1500; // Or no word of its data for 1.5 s
            if (playing)
                want = 18;
            else if (done)
            {
            } // Her walk or idle, below
            else if (ready && now - c->pSeenMs >= 50 && !engine && (!c->pClipTries || now - c->pSwitchMs >= 300))
            { // A refused one is tried again after 0.3 s
                clipNow = true;
                if (c->pReadyKey != key) InterlockedIncrement(&g_pClipLate);
            }
            else if (ours && aty == 18 && !finished)
                want = 18; // The previous clip plays on while the data of this one is loaded
            else
                InterlockedIncrement(&g_pClipWaitFrames);
        }
        if (clipNow)
        {
            // Her clip, at the partner's pace. It plays in place, without their alignment markers, because
            // PartnerBodyTick holds her where they are. Only a clip that moves her (HC_MOVES) keeps the markers, to
            // align her to the same ladder, ledge or vent.
            uint32_t r[22];
            memcpy(r, req, sizeof(r));
            const uint8_t hf = kHerClips[hw].flags;
            if (!(hf & HC_MOVES))
                for (int k = 0; k < 9; k++) r[k] = 0;
            // Their first and last frame belong to their clip: kept only where hers is the same one (HC_RANGE).
            // Otherwise hers plays whole.
            if (!(hf & HC_RANGE))
            {
                r[11] = 0xFFFFFFFFu;
                r[12] = 0xFFFFFFFFu;
            }
            r[9] = HASH_E_RIPLEY;
            r[10] = g_hcTo[hw];
            float sp;
            memcpy(&sp, &r[14], 4);
            if (!(sp > 0.05f && sp < 20.0f)) sp = 1.0f;
            sp *= kHerClips[hw].speed;
            // Looped until the partner's climb stops, turns or ends, or until the scene's next step
            if (hf & (HC_LOOP | HC_SCENE)) r[13] = 0xFFFFFFFFu;
            memcpy(&r[14], &sp, 4);
            for (const int i : {16, 19})
            {
                float v;
                memcpy(&v, &r[i], 4);
                if (!BodyFinite(&v, 1, 60.0f))
                {
                    v = 0.2f;
                    memcpy(&r[i], &v, 4);
                }
            } // The blend times came over the link, so they are checked
            c->pClipFlags = hf;
            if (body) *reinterpret_cast<float*>(chr + OFF_CHR_YAW) = bn.s.yaw; // An HC_MOVES clip then turns her itself
            c->pSwitchMs = now;
            InterlockedExchange(&c->pRestart, 0);
            if (g_se[SE_18].ok)
            {
                t_rcSelf = 1;
                reinterpret_cast<void(__fastcall*)(void*, void*, const uint32_t*, uint32_t)>(b + g_se[SE_18].rva)(
                    reinterpret_cast<void*>(act), nullptr, r, 0);
                t_rcSelf = 0;
                act = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_ACTION);
                aty = *reinterpret_cast<uint8_t*>(act + 0x1A);
                c->startedOk = 1;
                c->startedType = aty;
                c->mySeq = *reinterpret_cast<uint8_t*>(act + 0x19);
                c->startedVt = (uint32_t)(*reinterpret_cast<uintptr_t*>(act) - b);
                ours = true;
                c->pClipKey = key;
                // The start marks a clip that it can't play as finished at once, and a body left in it stands in its
                // bind pose. So she walks or idles at once, and the clip is tried again after 0.3 s, at most 3 times.
                const bool refused = aty != 18 || (*reinterpret_cast<uint8_t*>(act + 8) & 4);
                if (refused)
                {
                    InterlockedIncrement(&g_pClipRefused);
                    c->pClipKey = 0;
                    if (++c->pClipTries >= 3) c->pFailKey = key;
                }
                else
                    InterlockedIncrement(&g_pClipStarts);
                CevPut(CE_PCLIP, COPY_PARTNER, refused ? 2 : 1, (uint16_t)hw, sp, (float)(now - c->pSeenMs));
                want = refused ? (c->pMoving ? 56 : 1) : 18;
                if (refused)
                {
                    InterlockedExchange(&c->pRestart, 1);
                    ours = false;
                } // Her walk or idle below, in this tick
            }
        }
        if (engine)
            InterlockedIncrement(&g_pEngineHeld);
        else if (want != 18)
        {
            const bool restart = c->pRestart != 0; // After a crouch change: the same action again in the new context
            const bool fromClip = ours && aty == 18; // The partner's clip is over: her walk or idle at once
            if ((restart || !ours || aty != want) && (restart || fromClip || now - c->pSwitchMs >= 250))
            { // At most 4 starts a second against something that keeps replacing hers
                c->pSwitchMs = now;
                InterlockedExchange(&c->pRestart, 0);
                const int e = want == 56 ? SE_56 : SE_IDLE_KIND; // Idle by kind: for her class a human's (0x402D50)
                if (g_se[e].ok)
                {
                    t_rcSelf = 1;
                    reinterpret_cast<tThisV>(b + g_se[e].rva)(reinterpret_cast<void*>(act), nullptr);
                    t_rcSelf = 0;
                    act = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_ACTION);
                    aty = *reinterpret_cast<uint8_t*>(act + 0x1A);
                    c->startedOk = 1;
                    c->startedType = aty;
                    c->mySeq = *reinterpret_cast<uint8_t*>(act + 0x19);
                    c->startedVt = (uint32_t)(*reinterpret_cast<uintptr_t*>(act) - b);
                    ours = true;
                    InterlockedIncrement(restart ? &g_pRestarts : want == 56 ? &g_pWalkStarts : &g_pIdleStarts);
                    if (aty != want) InterlockedIncrement(&g_pStartOther);
                }
            }
        }
        const uintptr_t avt = *reinterpret_cast<uintptr_t*>(act);
        // 2. Her facing: the partner's. While she waits (g_pHold) she faces them. An HC_MOVES clip turns her itself.
        const bool movesClip = ours && aty == 18 && (c->pClipFlags & HC_MOVES);
        if (body && !engine && !movesClip)
        {
            float yaw = bn.s.yaw;
            if (g_pHold)
            {
                const float* p3 = reinterpret_cast<const float*>(chr + OFF_CHR_POS);
                const float dx = bn.s.pos[0] - p3[0], dz = bn.s.pos[2] - p3[2];
                if (dx * dx + dz * dz > 0.01f)
                    yaw = atan2f(dx, dz);
                else
                    yaw = *reinterpret_cast<float*>(chr + OFF_CHR_YAW);
            }
            *reinterpret_cast<float*>(chr + OFF_CHR_YAW) = yaw;
        }
        // 2b. Her hands like the partner's, with what props.h has given her. aimNow is the aim point, for 3.
        // One of the partner's clips, a flinch, a grab or its end has her arms and her head, so her gun is lowered at
        // once. (A grab also takes it out of the partner's own hand, VA 0x7D5C10, and with the stream out of hers.)
        const bool clipHas = (ours && aty == 18) || (!ours && HerHalf(aty));
        if (body) HerHandsSnap(&bn.s, clipHas);
        const float* aimNow = HandsApply(c, chr, body ? &bn.s : nullptr);
        // 3. The pulls: the primary action's own (her idle's, her walk cycle's), then the secondaries' own
        if (*reinterpret_cast<uintptr_t*>(avt + 0x0C) != b + RVA_PULL_NOP) Vcall(act, 3);
        for (int k = 0; k < 6; k++)
        {
            const uintptr_t s0 = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_SECONDARY + k * 8);
            if (!s0) continue;
            if (k == 2 && g_propLevel > 0 && body && (bn.s.flags & BF_HANDS) &&
                *reinterpret_cast<const uint16_t*>(s0 + 0x1E) == 0x10)
            {
                // No point: the look-at lets go of her head (VA 0x64CB5C). Left at 1, its pull keeps the last point.
                if (clipHas)
                    *reinterpret_cast<uint8_t*>(chr + 0x29CC) = 0;
                else
                    HerLookAt(chr, bn.s.aim);
            }
            Vcall(s0, 3);
            const uintptr_t s1 = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_SECONDARY + 4 + k * 8);
            if (k == 3 && aimNow && *reinterpret_cast<const uint16_t*>(s0 + 0x1E) == 0x0B)
                memcpy(reinterpret_cast<void*>(s0 + 0x20), aimNow, 12); // The aim action gets the partner's aim point
            if (s1) Vcall(s1, 3);
        }
        // 4. The action's apply. Her walk cycle gets the partner's speeds: the turn rate before it (act+0x48, which it
        // copies to +0x70 and hands on), the forward and lateral speeds while it runs (hLocalVel), and the blend after
        // it (as for the copies).
        const bool cyc = ours && avt == b + RVA_VT_LOCO_CYCLE && body && g_localVelOk;
        if (cyc)
        {
            *reinterpret_cast<float*>(act + 0x48) = bn.s.blend[3];
            t_cycLat = bn.s.blend[1];
            t_cycFwd = bn.s.blend[0];
            t_cycAct = act;
        }
        Vcall(act, 8);
        t_cycAct = 0;
        if (cyc)
        {
            memcpy(reinterpret_cast<void*>(act + 0x64), bn.s.blend, 16);
            InterlockedIncrement(&g_pCycFrames);
        }
        // 5. The secondaries' applies. 6. Their dispatcher.
        for (int k = 0; k < 6; k++)
        {
            const uintptr_t s0 = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_SECONDARY + k * 8);
            if (!s0) continue;
            Vcall(s0, 8);
            const uintptr_t s1 = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_SECONDARY + 4 + k * 8);
            if (s1) Vcall(s1, 8);
        }
        if (g_se[SE_DISPATCH].ok) HandsDispatch(c, chr, body ? &bn.s : nullptr); // Keeps her hands at what was set
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        t_rcSelf = 0;
        t_cycAct = 0;
        InterlockedIncrement(&g_pApplyFaults);
        InterlockedIncrement(&c->nFault);
    }
}

// ---- her controller, stance and place (engine thread, on the host and the client) ----
// VA 0x7CAE20 __thiscall(chr), plain ret: the engine's NPC crouch entry (+0x3E3A, +0x2AF, the CROUCHED context)
#define RVA_CROUCH_ENTER 0x3CAE20
#define RVA_CROUCH_EXIT 0x3CAE90 // VA 0x7CAE90 __thiscall(chr): its exit
static bool g_crouchOk = false;
static volatile bool g_pAimSet = false; // Crouched with her gun up: AWARE stands in for CROUCHED (PartnerBodyTick)
// In a __try, on CopyReaction's thread: stands her up before her half of a grab starts. (The partner's own player is
// stood up by their game.)
static void HerStandUp(uintptr_t chr)
{
    if (!g_crouchOk || !*reinterpret_cast<const uint8_t*>(chr + OFF_CHR_CROUCHED)) return;
    if (g_pAimSet && g_ctxOk)
    { // CROUCHED is put back first: the exit removes that one by its name, and AWARE would stay on her after the grab.
        reinterpret_cast<tCtxSet>(g_base + RVA_CTX_POP)(chr, CTX_AWARE, 0);
        reinterpret_cast<tCtxSet>(g_base + RVA_CTX_PUSH)(chr, CTX_CROUCHED, 0);
        g_pAimSet = false;
    }
    reinterpret_cast<tThisV>(g_base + RVA_CROUCH_EXIT)(reinterpret_cast<void*>(chr), nullptr);
    g_rc[COPY_PARTNER].pCrouch = 0;
}
static volatile long g_pAttached = 0, g_pSnaps = 0, g_pNavPins = 0, g_pCrouchCalls = 0, g_pNoSlot = 0,
                     g_pBodyFaults = 0;
static volatile float g_pLastErr = 0.0f, g_pLastDy = 0.0f;
static volatile uint32_t g_pLastPoly = 0;
// By mode: bit 0 crouched, bit 1 held off the navmesh
static volatile long g_pModeFrames[4], g_pHitchN[4], g_pStuck = 0;
static volatile long g_pRootFrames = 0, g_pRootNone = 0;
static volatile float g_pClipMoved[3] = {0, 0, 0}; // How far a clip that moves her has taken her by its own motion
// ---- the nav re-acquire ----
// Off the navmesh (her nav object has no polygon) the engine holds her at her nav object's point (+0x138) each frame.
// But update1 (VA 0x7C67B0) first calls the re-acquire, VA 0x44B350 __thiscall(nav), plain ret: it searches the navmesh
// in a 2 m box around that point and moves the point onto the polygon it finds, if any. With the partner off the
// navmesh but within 2 m of its edge (in a save room, for example), this would put her on the edge each frame, up to 2
// m from them, and her velocity would take her off it again. So a re-acquire of hers that moves her more than 30 cm
// across or 60 cm up or down is undone: she stays held where the partner is, and gets her polygon back when they walk
// onto the navmesh again. In one of the partner's clips (a ladder, a mantle) every re-acquire is undone.
#define RVA_NAV_REACQUIRE 0x04B350
typedef void(__fastcall* tNavReacq)(void* nav, void* edx);
static tNavReacq oNavReacq = nullptr;
static volatile uintptr_t g_pNav = 0; // Set by PartnerBodyTick: her nav object, *(chr+0x42A8)
static volatile bool g_dPass = false; // doors.h: held while the partner goes through a door that isn't open here
// Set by PartnerBodyTick: she is held at the partner's place (in or just before one of their scripted animations, past
// a door, on a moving floor)
static volatile bool g_pForcePin = false;
// g_pGhosts: how often she was led past something that blocked her
static volatile long g_pReacqUndone = 0, g_pReacqTaken = 0, g_pGhosts = 0;
static void __fastcall hNavReacq(void* nav, void* edx) // The nav update's thread, for every character's nav object
{
    const uintptr_t n = reinterpret_cast<uintptr_t>(nav), mine = g_pNav;
    bool force = g_pForcePin;
    if (!mine || n != mine)
    { // Also the copies of the host's NPCs that this machine leads (copies.h)
        int k = -1;
        if (g_cpNavAny && n)
            for (int i = 0; i < COPY_NPCS; i++)
                if (g_cpNav[i] == n)
                {
                    k = i;
                    break;
                }
        if (k < 0)
        {
            oNavReacq(nav, edx);
            return;
        }
        force = g_cpNavForce[k];
    }
    float before[3] = {0, 0, 0};
    bool had = false;
    __try
    {
        memcpy(before, reinterpret_cast<const void*>(n + 0x138), 12);
        had = *reinterpret_cast<const uint32_t*>(n + 0x1C4) == 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        had = false;
    }
    oNavReacq(nav, edx);
    if (!had) return; // It had a polygon, so the function did nothing
    __try
    {
        if (!*reinterpret_cast<const uint32_t*>(n + 0x1C4)) return; // None found: held at +0x138 as it was
        const float* a = reinterpret_cast<const float*>(n + 0x138);
        const float mx = a[0] - before[0], my = a[1] - before[1], mz = a[2] - before[2];
        if (force || mx * mx + mz * mz > 0.09f || fabsf(my) > 0.6f)
        {
            *reinterpret_cast<uint32_t*>(n + 0x1C4) = 0;
            memcpy(reinterpret_cast<void*>(n + 0x138), before, 12);
            InterlockedIncrement(&g_pReacqUndone);
        }
        else
            InterlockedIncrement(&g_pReacqTaken);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}
static void PartnerBodyTick()
{
    RelayCtrl& c = g_rc[COPY_PARTNER];
    const Copy& cp = g_copy[COPY_PARTNER];
    const uintptr_t chr = cp.chr;
    const long gen = cp.gen;
    const DWORD now = GetTickCount();
    if (c.state == 1 && (!chr || c.chr != chr || c.gen != gen)) RcDetach(&c);
    if (c.state == 2 && (!chr || c.gen != gen)) c.state = 0;
    if (c.state == 1)
    {
        bool ok = false;
        __try
        {
            ok = RcBelow(&c) != 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
        if (!ok && InterlockedCompareExchange(&c.state, 2, 1) == 1) InterlockedIncrement(&g_rcOrphaned);
    }
    if (!chr)
    {
        g_pNav = 0;
        g_pForcePin = false;
        ClipKeep(COPY_PARTNER, -1, 0, 0, 0, 0, now);
        return;
    } // Her clips are given back after their grace time
    if (c.state == 0)
    {
        if (!RcAttach(COPY_PARTNER, chr, gen)) return;
        InterlockedIncrement(&g_pAttached);
    }
    if (c.state != 1) return;
    if (ChrDead(chr))
    {
        g_pNav = 0;
        g_pForcePin = false;
        ClipKeep(COPY_PARTNER, -1, 0, 0, 0, 0, now);
        return;
    } // Dead here (health.h): her nav object is gone
    {
        uintptr_t nv = 0;
        SafeRead(chr + OFF_CHR_NAV, &nv);
        g_pNav = nv >= 0x10000 ? nv : 0;
    } // For the re-acquire hook
    BodyNow bn;
    if (!BodyNowRead(COPY_PARTNER, &bn) || bn.gen != gen)
    {
        g_pForcePin = false;
        return;
    } // No stream yet: she stands where she is
    static DWORD s_snapMs = 0, s_disMs = 0;
    static DWORD s_ghostMs = 0;
    static long s_ghostGen = -1;
    if (s_ghostGen != gen)
    {
        s_ghostGen = gen;
        s_ghostMs = 0;
    } // s_ghostMs: since when she is led past something that blocks her here (a shut door)
    // This machine's world stands still (its menu is open, for example): small snaps keep her at the partner's place,
    // as with the copies.
    const bool stands = WorldStands();
    __try
    {
        const uintptr_t act = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_ACTION);
        const uint8_t aty = act ? *reinterpret_cast<uint8_t*>(act + 0x1A) : 0;
        const bool ours =
            act && c.startedOk && aty == c.startedType && *reinterpret_cast<uint8_t*>(act + 0x19) == c.mySeq;
        // Her clips for the partner's scripted animations: this moment's with its whole group, those whose requests
        // have come but haven't played yet (8 s: the echo test's come 6 s ahead), and the one she plays. The clip
        // ledger (anim.h) holds them while they are needed and for 1.5 s after. RcPartner starts this moment's clip
        // once it is loaded.
        SceneIdle(bn.s.type != 18 || SceneFind(bn.s.clip) < 0);
        const uint32_t pclip = bn.s.type == 18 ? SceneSubst(bn.s.seq, bn.s.clip) : bn.s.clip; // A scene's step
        const long key = bn.s.type == 18 ? PClipKey(bn.s.seq, pclip) : 0;
        const int hi = key && key != c.pFailKey ? HerClipFind(pclip) : -1;
        const uint32_t cur = ours && aty == 18 ? *reinterpret_cast<uint32_t*>(act + 0x44 + 10 * 4) : 0;
        ClipKeep(COPY_PARTNER, gen, HASH_E_RIPLEY, cur, HASH_E_RIPLEY, hi >= 0 ? g_hcTo[hi] : 0, now);
        auto takeGroup = [&](int k) {
            if (k < 0) return;
            ClipTake(COPY_PARTNER, gen, HASH_E_RIPLEY, g_hcTo[k]);
            if (const uint8_t gr = kHerClips[k].group)
                for (int j = 0; j < N_HERCLIPS; j++)
                    if (kHerClips[j].group == gr) ClipTake(COPY_PARTNER, gen, HASH_E_RIPLEY, g_hcTo[j]);
        };
        takeGroup(hi);
        for (PWant& w : g_pWant)
        {
            const DWORD wm = w.ms;
            if (wm && MsAge(wm, now) < 8000) takeGroup(HerClipFind(w.clip));
        }
        if (hi >= 0)
        {
            unsigned ctx = 0;
            if (AnimMemo(HASH_E_RIPLEY, g_hcTo[hi], &ctx) && ctx == AN_NOTFOUND)
            { // Not in her set: the mod's animation file doesn't have it
                if (c.pFailKey != key)
                {
                    c.pFailKey = key;
                    CevPut(CE_PCLIP, COPY_PARTNER, 3, (uint16_t)hi, 0.0f, 0.0f);
                }
            }
            else if (c.pReadyKey != key && AnimLoaded(HASH_E_RIPLEY, g_hcTo[hi]) != 0)
                c.pReadyKey = key; // Loaded, or there is no telling: it may start
        }
        // In her clip for the partner's, or just before it, she is held at the partner's place: her nav object's
        // polygon is dropped, so update1 puts her at +0x138 every frame, and the re-acquire hook keeps her off the
        // navmesh meanwhile.
        const bool herClip = ours && aty == 18;
        if (MeleeOn() && PairType(aty)) s_ghostMs = 0; // A grab places her itself
        // RideHolds: kept on this player's moving floor (ride.h)
        g_pForcePin = g_dPass || herClip || (hi >= 0 && key != c.pFailKey) || s_ghostMs != 0 || RideHolds(COPY_PARTNER);
        if (act && !ours && PartnerEngineOwns(aty) && !PartnerEngineDone(act, aty))
            return; // A grab, a fall, a hit: the engine places her itself
        // Her stance: the partner's crouch, by the engine's NPC crouch entry and exit, as the game's own receive
        // handler (VA 0x7D2AD0) does for a remote crouch bit. Her action then starts again in the new context
        // (RcPartner).
        if (g_crouchOk)
        {
            const uint8_t want = (bn.s.flags & BF_CROUCH) ? 1 : 0,
                          cur = *reinterpret_cast<uint8_t*>(chr + OFF_CHR_CROUCHED) ? 1 : 0;
            // Crouched with her gun up: CROUCHED has no aim clips, so AWARE takes its place (in the mod's animation
            // file an upright aiming body on crouched legs). CROUCHED is put back before the engine's own exit removes
            // it.
            static long s_aimGen = -1;
            if (s_aimGen != gen)
            {
                s_aimGen = gen;
                g_pAimSet = false;
            } // HerStandUp puts CROUCHED back too, for a grab
            const bool aimUp = want && HerAimUp(chr);
            auto ctxSwap = [&](uint32_t off, uint32_t on) {
                t_rcSelf = 1;
                reinterpret_cast<tCtxSet>(g_base + RVA_CTX_POP)(chr, off, 0);
                reinterpret_cast<tCtxSet>(g_base + RVA_CTX_PUSH)(chr, on, 0);
                t_rcSelf = 0;
                g_pAimSet = on == CTX_AWARE;
                InterlockedExchange(&c.pRestart, 1);
            };
            if (g_pAimSet && !aimUp) ctxSwap(CTX_AWARE, CTX_CROUCHED);
            if (cur != want)
            {
                if (!s_disMs) s_disMs = now;
            }
            else
                s_disMs = 0;
            if (want != c.pCrouch || (s_disMs && now - s_disMs >= 500))
            { // A change, or her own flag has disagreed for 0.5 s because something else set it
                c.pCrouch = want;
                s_disMs = 0;
                reinterpret_cast<tThisV>(g_base + (want ? RVA_CROUCH_ENTER : RVA_CROUCH_EXIT))(
                    reinterpret_cast<void*>(chr), nullptr);
                InterlockedExchange(&c.pRestart, 1);
                InterlockedIncrement(&g_pCrouchCalls);
            }
            if (aimUp && !g_pAimSet && cur && c.pCrouch)
                ctxSwap(CTX_CROUCHED, CTX_AWARE); // cur: she has been down since the last frame at least
        }
        // Her place. Off the navmesh (her nav object has no polygon: +0x1C4 is 0) the engine puts her at her nav
        // object's point (+0x138) every frame and teleports her agent there. So that point is set to the partner's
        // place, and +0x174 too, where a rescue would take her. On the navmesh she moves at the partner's velocity
        // (PartnerAgentVel), and a snap corrects what that can't: more than 1.5 m off while she stands, 3 m while she
        // walks, 6 m while the partner plays a clip, or 2.5 m up or down.
        const float* tp = bn.s.pos;
        const float* p3 = reinterpret_cast<const float*>(chr + OFF_CHR_POS);
        const float dx = tp[0] - p3[0], dy = tp[1] - p3[1], dz = tp[2] - p3[2], e = sqrtf(dx * dx + dz * dz),
                    e3 = sqrtf(dx * dx + dy * dy + dz * dz);
        g_pLastErr = e;
        g_pLastDy = dy;
        const uintptr_t nav = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_NAV);
        if (g_pForcePin && nav >= 0x10000) *reinterpret_cast<uint32_t*>(nav + 0x1C4) = 0;
        const uint32_t poly = nav >= 0x10000 ? *reinterpret_cast<uint32_t*>(nav + 0x1C4) : 1;
        g_pLastPoly = poly;
        static long s_gen = -1;
        static bool s_check = false;
        static float s_snapE3 = 0.0f, s_failAt[3] = {0, 0, 0};
        static DWORD s_holdUntil = 0;
        static int s_failN = 0;
        if (gen != s_gen)
        {
            s_gen = gen;
            s_check = false;
            g_pHold = false;
            s_failN = 0;
        }
        // Where she is held. In a clip that moves her (HC_MOVES): where it has taken her, its start plus each frame's
        // root motion and alignment. The engine adds these itself on the navmesh, but not while she is held (update1,
        // VA 0x7C67B0: the delta at chr+0x730 turned by her facing, with the alignment's correction in world space at
        // chr+0x1010 while chr+0xFF4 is set, and all of it only while chr+0x260 lets root motion move her). Otherwise:
        // the partner's place. Her distance from it when the hold starts, or when a clip that moves her ends, fades out
        // over 0.15 s instead of a jump.
        const bool movesClip = herClip && (c.pClipFlags & HC_MOVES) != 0;
        float hp[3] = {tp[0], tp[1], tp[2]};
        {
            static float s_cp[3], s_off[3] = {0, 0, 0}, s_rm[3];
            static long s_cpKey = 0, s_offGen = -1, s_rf0 = 0, s_rn0 = 0;
            static bool s_was = false, s_held = false;
            static double s_t = 0.0;
            static int s_cpHi = -1;
            const double tn = NowSec();
            float fdt = s_t > 0.0 ? (float)(tn - s_t) : 0.0167f;
            s_t = tn;
            if (fdt < 0.0f || fdt > 0.1f) fdt = 0.0167f;
            if (s_offGen != gen)
            {
                s_offGen = gen;
                s_off[0] = s_off[1] = s_off[2] = 0.0f;
                s_was = false;
                s_held = false;
                s_cpKey = 0;
            }
            const bool held = !poly;
            if (movesClip)
            {
                if (s_cpKey != c.pClipKey)
                {
                    s_cpKey = c.pClipKey;
                    memcpy(s_cp, p3, 12);
                    s_rm[0] = s_rm[1] = s_rm[2] = 0.0f;
                    s_cpHi = hi;
                    s_rf0 = g_pRootFrames;
                    s_rn0 = g_pRootNone;
                }
                float d[4];
                memcpy(d, reinterpret_cast<const void*>(chr + 0x730), 16);
                const float yaw = *reinterpret_cast<const float*>(chr + OFF_CHR_YAW), sy = sinf(yaw), cy = cosf(yaw);
                float wx = d[0] * cy + d[2] * sy, wy = d[1], wz = -d[0] * sy + d[2] * cy;
                if (*reinterpret_cast<const uint32_t*>(chr + 0xFF4))
                {
                    wx += *reinterpret_cast<const float*>(chr + 0x1010);
                    wy += *reinterpret_cast<const float*>(chr + 0x1014);
                    wz += *reinterpret_cast<const float*>(chr + 0x1018);
                }
                if (*reinterpret_cast<const uint8_t*>(chr + 0x260) && BodyFinite(&wx, 1, 2.0f) &&
                    BodyFinite(&wy, 1, 2.0f) && BodyFinite(&wz, 1, 2.0f))
                {
                    s_cp[0] += wx;
                    s_cp[1] += wy;
                    s_cp[2] += wz;
                    s_rm[0] += wx;
                    s_rm[1] += wy;
                    s_rm[2] += wz;
                    InterlockedIncrement(&g_pRootFrames);
                }
                else
                    InterlockedIncrement(&g_pRootNone);
                memcpy(hp, s_cp, 12);
                g_pClipMoved[0] = s_rm[0];
                g_pClipMoved[1] = s_rm[1];
                g_pClipMoved[2] = s_rm[2];
            }
            else
            {
                if (s_was)
                { // A clip that moves her has ended: fade from where it left her. The log says how far it took her.
                    for (int k = 0; k < 3; k++) s_off[k] = s_cp[k] - tp[k];
                    // For the log: the share of its frames without root motion, in percent
                    const long rf = g_pRootFrames - s_rf0, rn = g_pRootNone - s_rn0;
                    CevPut(CE_PCLIPMOVE, COPY_PARTNER, (uint8_t)(rf + rn > 0 ? 100 * rn / (rf + rn) : 0),
                        (uint16_t)(s_cpHi >= 0 ? s_cpHi : 0xFFFF), sqrtf(s_rm[0] * s_rm[0] + s_rm[2] * s_rm[2]),
                        s_rm[1], sqrtf(s_off[0] * s_off[0] + s_off[1] * s_off[1] + s_off[2] * s_off[2]));
                }
                else if (held && !s_held)
                {
                    for (int k = 0; k < 3; k++) s_off[k] = p3[k] - tp[k];
                } // The hold starts: from where she is
                const float o2 = s_off[0] * s_off[0] + s_off[1] * s_off[1] + s_off[2] * s_off[2];
                if (o2 > 9.0f) s_off[0] = s_off[1] = s_off[2] = 0.0f; // More than 3 m away a jump is right
                const float k = expf(-fdt / 0.15f);
                for (int j = 0; j < 3; j++)
                {
                    s_off[j] *= k;
                    hp[j] = tp[j] + s_off[j];
                }
                // 30 cm closer to the keyboard while a terminal's clip plays (group 8), eased over 0.45 s
                static float s_fwd = 0.0f;
                const float want = herClip && hi >= 0 && kHerClips[hi].group == 8 ? 0.30f : 0.0f,
                            st = fdt * (0.30f / 0.45f);
                s_fwd =
                    s_fwd < want ? (s_fwd + st < want ? s_fwd + st : want) : (s_fwd - st > want ? s_fwd - st : want);
                hp[0] += sinf(bn.s.yaw) * s_fwd;
                hp[2] += cosf(bn.s.yaw) * s_fwd;
            }
            s_was = movesClip;
            s_held = held;
        }
        // Her movement, measured against the partner's. A frame in which the two differ by more than 10 cm is a jolt,
        // counted by how she moved (on the navmesh or held, standing or crouched). Half a second of moving far slower
        // than asked is "blocked" (a shut door, a corner).
        {
            static float s_hp[3], s_ht[3], s_stuckT = 0.0f;
            static double s_hT = 0.0;
            static long s_hGen = -1;
            static DWORD s_hitchMs = 0;
            static bool s_stuckSaid = false;
            const double tn = NowSec();
            const bool crouched = *reinterpret_cast<uint8_t*>(chr + OFF_CHR_CROUCHED) != 0;
            const int mode = (crouched ? 1 : 0) | (!poly ? 2 : 0);
            if (stands) s_stuckT = 0.0f;
            if (s_hGen == gen && s_hT > 0.0 && tn - s_hT > 0.004 && tn - s_hT < 0.1 && now - s_snapMs > 100 &&
                !movesClip && !stands)
            { // A clip that moves her goes its own way
                const float fdt = (float)(tn - s_hT);
                const float hx = p3[0] - s_hp[0], hz = p3[2] - s_hp[2], qx = tp[0] - s_ht[0], qz = tp[2] - s_ht[2];
                const float dev = sqrtf((hx - qx) * (hx - qx) + (hz - qz) * (hz - qz)), her = sqrtf(hx * hx + hz * hz),
                            them = sqrtf(qx * qx + qz * qz);
                InterlockedIncrement(&g_pModeFrames[mode]);
                if (dev > 0.10f)
                {
                    InterlockedIncrement(&g_pHitchN[mode]);
                    if (now - s_hitchMs >= 500)
                    {
                        s_hitchMs = now;
                        CevPut(CE_HITCH, COPY_PARTNER, aty, (uint8_t)mode, dev, her, them);
                    }
                }
                if (poly && !herClip && bn.s.spd > 1.0f && her / fdt < 0.3f * bn.s.spd)
                {
                    s_stuckT += fdt;
                    // After a third of a second of that, and half a metre off, she is led past what blocks her: her nav
                    // object's polygon is dropped, so the hold above takes her to the partner's place. Otherwise she
                    // would fall 3 m behind and then jump.
                    if (s_stuckT > 0.35f && e > 0.5f && !s_ghostMs)
                    {
                        s_ghostMs = now | 1;
                        InterlockedIncrement(&g_pGhosts);
                    }
                    if (s_stuckT > 0.5f && !s_stuckSaid)
                    {
                        s_stuckSaid = true;
                        InterlockedIncrement(&g_pStuck);
                        CevPut(CE_STUCK, COPY_PARTNER, aty, crouched ? 1 : 0, bn.s.spd, p3[0], p3[2]);
                    }
                }
                else
                {
                    s_stuckT = 0.0f;
                    s_stuckSaid = false;
                }
            }
            memcpy(s_hp, p3, 12);
            memcpy(s_ht, tp, 12);
            s_hT = tn;
            s_hGen = gen;
        }
        if (nav >= 0x10000 && !poly && !stands)
        { // While the world stands still the engine doesn't put her at that point, but the snaps below do.
            memcpy(reinterpret_cast<void*>(nav + 0x138), hp, 12);
            memcpy(reinterpret_cast<void*>(nav + 0x174), hp, 12);
            InterlockedIncrement(&g_pNavPins);
            s_check = false;
            g_pHold = false;
            // She is past what blocked her once she is at the partner's place, after 0.6 s at least
            const float ox = hp[0] - tp[0], oy = hp[1] - tp[1], oz = hp[2] - tp[2];
            if (s_ghostMs && MsAge(s_ghostMs, now) >= 600 && ox * ox + oy * oy + oz * oz < 0.01f) s_ghostMs = 0;
        }
        else
        {
            // Did the last snap hold? If she is back where she was 0.25 s later, the engine has put her back on her
            // navmesh (the partner stands on something above it, for example). Then she waits, facing them, until they
            // have moved 2 m or 8 s have passed, instead of popping up and down once a second.
            if (s_check && now - s_snapMs >= 250)
            {
                s_check = false;
                if (e3 > 0.5f && e3 > 0.6f * s_snapE3)
                { // She waits 8 s, or 2 minutes at the same spot again (within 1 m): the partner is still up there
                    const float fx = tp[0] - s_failAt[0], fy = tp[1] - s_failAt[1], fz = tp[2] - s_failAt[2];
                    s_failN = (s_failN && fx * fx + fy * fy + fz * fz < 1.0f) ? s_failN + 1 : 1;
                    g_pHold = true;
                    s_holdUntil = now + (s_failN > 1 ? 120000 : 8000);
                    memcpy(s_failAt, tp, 12);
                    InterlockedIncrement(&g_pHolds);
                    CevPut(CE_UNREACHABLE, COPY_PARTNER, aty, bn.s.type, e, dy, s_snapE3);
                }
                else
                    s_failN = 0;
            }
            if (g_pHold)
            {
                const float mx = tp[0] - s_failAt[0], my = tp[1] - s_failAt[1], mz = tp[2] - s_failAt[2];
                if (mx * mx + my * my + mz * mz > 4.0f || (int32_t)(now - s_holdUntil) >= 0) g_pHold = false;
            }
            const float lim = stands ? 0.3f : bn.s.type == 18 ? 6.0f : c.pMoving ? 3.0f : 1.5f;
            if (!g_pHold && (e > lim || (fabsf(dy) > 2.5f && bn.s.type != 18)) &&
                now - s_snapMs >= (stands ? 250u : 1000u) && g_teleportOk)
            {
                s_snapMs = now;
                if (!stands) CevPut(CE_SNAP, COPY_PARTNER, aty, bn.s.type, e, dy);
                float to[3] = {tp[0], tp[1], tp[2]};
                if (const uintptr_t slot = AgentSlotOf(chr))
                {
                    t_rcSelf = 1;
                    reinterpret_cast<tAgentTeleport>(g_base + RVA_AGENT_TELEPORT)(
                        reinterpret_cast<void*>(slot), nullptr, to);
                    t_rcSelf = 0;
                    // Her nav object's polygon is dropped too, and the next update1 looks for one at the new place. Off
                    // the navmesh, by more than the re-acquire hook allows, she is held there, as after a climb.
                    if (nav >= 0x10000)
                    {
                        memcpy(reinterpret_cast<void*>(nav + 0x138), to, 12);
                        memcpy(reinterpret_cast<void*>(nav + 0x174), to, 12);
                        *reinterpret_cast<uint32_t*>(nav + 0x1C4) = 0;
                    }
                    *reinterpret_cast<float*>(chr + OFF_CHR_YAW) = bn.s.yaw;
                    InterlockedIncrement(&g_pSnaps);
                    s_check = !stands;
                    s_snapE3 = e3;
                }
                else
                    InterlockedIncrement(&g_pNoSlot);
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        t_rcSelf = 0;
        InterlockedIncrement(&g_pBodyFaults);
    }
}

// ---- spawning and despawning her (main loop) ----
// She is here while the partner is in this level, or while the echo test runs.
static volatile long g_pSpawnAsked = 0, g_pSpawned = 0, g_pDespawned = 0;
static void PartnerMake(uintptr_t chr) // Makes this character the partner's body: its entry among the copies
{
    Copy& c = g_copy[COPY_PARTNER];
    c.id64 = kPartnerHandle;
    c.lastRecMs = GetTickCount();
    c.brainOff = false;
    c.cls = ChrClass(chr);
    c.despawnHeld = false;
    c.hostGone = false;
    memset(c.name, 0, sizeof(c.name));
    strcpy_s(c.name, "partner");
    InterlockedIncrement(&c.gen);
    MemoryBarrier();
    c.chr = chr;
    g_copyAny = true;
    // Set here so that every path sets it, also for a body found already in the level (after this player's death and
    // reload). Her handle, the noises, the Alien's prey, the refused kill and her sounds depend on it.
    g_partnerChr = chr;
    InterlockedIncrement(&g_pSpawned);
}
static void PartnerRelease(const char* why, bool despawn)
{
    Copy& c = g_copy[COPY_PARTNER];
    const uintptr_t chr = c.chr;
    if (!chr) return;
    c.chr = 0;
    // The engine thread takes her controller off at its next tick, or her NetChar's release does if she goes sooner.
    g_partnerChr = 0;
    bool any = false;
    for (int k = 0; k < COPY_MAX; k++)
        if (g_copy[k].chr)
        {
            any = true;
            break;
        }
    g_copyAny = any;
    uint64_t whom = 0; // Her handle: by the time of the despawn, another character may have her place in memory
    SafeCopy(chr + OFF_CHR_LEVELHANDLE, &whom, 8);
    if (despawn)
    {
        DespawnQueue(chr, false, whom);
        InterlockedIncrement(&g_pDespawned);
    } // Request 42, in the script's context
    printf("[partner] her body let go (%s)%s\n", why, despawn ? " -- despawned" : "");
}
static void PartnerBodyPoll(bool here) // Main loop, every pass; here: the partner is in this machine's level
{
    static long s_lv = -1;
    static uintptr_t s_pl = 0;
    static DWORD s_since = 0, s_asked = 0, s_check = 0;
    static int s_state = 0; // 0 waiting, 1 asked for, 2 here, 3 not possible in this level
    static long s_postedAt = 0;
    static DWORD s_postedMs = 0;
    static bool s_saidLate = false, s_saidWait = false; // s_postedMs: when her request was posted
    static DWORD s_coming = 0; // When a posted request was given up. She can still appear after that
    const uintptr_t pl = LocalPlayer();
    const DWORD now = GetTickCount();
    if (g_levelVer != s_lv || pl != s_pl)
    { // A new level, or this player is gone: she went with the old one
        s_lv = g_levelVer;
        s_pl = pl;
        s_since = now;
        s_state = 0;
        s_coming = 0;
        InterlockedCompareExchange(&g_partnerPending, 0, 1); // A request that still waits is the old level's
        if (g_copy[COPY_PARTNER].chr) PartnerRelease("a new level here", false);
        g_herDead = 0;
        g_echoTail = g_echoHead; // The echo test's samples from the old level are dropped
        PartnerStreamClear();
    }
    const bool want = pl && (g_echoOn || (g_partnerOn && here));
    g_poolKeep = want && s_state < 2; // One of the engine's 18 places for characters stays free for her
    // The partner's machine shows this player from these samples, whether or not this one shows the partner.
    g_pSampleOn = pl && (g_echoOn || here);
    g_pRecvOn = want;
    if (!want)
    {
        // Calls the request off. If it was posted already, she is sent away when she comes.
        if (s_state == 1 && InterlockedCompareExchange(&g_partnerPending, 0, 1) != 1) s_coming = now | 1;
        if (s_coming && pl)
        {
            if (MsAge(s_coming, now) > 20000)
                s_coming = 0;
            else if (const uintptr_t c = PartnerFind())
            {
                s_coming = 0;
                PartnerMake(c);
            }
        }
        if (g_copy[COPY_PARTNER].chr) PartnerRelease("the partner left your level", true);
        if (s_state != 3) s_state = 0;
        if (g_pRingCount) PartnerStreamClear();
        return;
    }
    if (s_state == 2)
    { // She is here: still in the level?
        if (now - s_check < 250) return;
        s_check = now;
        const uintptr_t c = g_copy[COPY_PARTNER].chr;
        if (!c)
        {
            s_state = 0;
            return;
        }
        if (PartnerFind() != c)
        {
            PartnerRelease(
                g_partner.dead ? "her body is gone from the NPCs: the partner is dead" : "she is gone from the level",
                false);
            s_state = 0;
        }
        return;
    }
    // No new body while the partner is dead: their dead body leaves the engine's NPC list, and a living one would be
    // spawned in its place at once. The next one comes when they live again.
    if (s_state == 0 && PartnerOver() && !g_echoOn)
    { // PartnerOver: dead, or alive at the game over after this player's death
        static long s_saidLv = -1;
        if (s_saidLv != g_levelVer)
        {
            s_saidLv = g_levelVer;
            printf("[partner] the partner is dead: no body for them here until they live again\n");
        }
        return;
    }
    if (s_state == 0 && now - s_since > 1500 && g_modelVer && g_modelLevelVer == g_levelVer)
    { // 1.5 s into the level
        const int k = BodyModel();
        if (k < 0 && !g_modelFinal) return; // The models are looked up once more at 5 s
        if (k < 0)
        {
            s_state = 3;
            printf(
                "[partner] !! this level has neither of the partner's bodies (the [files] lines say why): the partner can't be seen in it\n");
            return;
        }
        if (const uintptr_t c = PartnerFind())
        { // Her body is already there
            PartnerMake(c);
            s_state = 2;
            s_coming = 0;
            printf("[partner] the partner's body is already in this level\n");
            return;
        }
        if (s_coming)
        { // The one that was asked for before may be on its way: there must not be two of her
            if (MsAge(s_coming, now) < 15000) return;
            s_coming = 0;
        }
        float at[3], yaw = 0.0f;
        if (g_echoOn || !PartnerNewest(at, &yaw))
        { // Echo test: 2 m in front of this player. Else there is no sample yet: the place in the partner's status.
            float p[3] = {0, 0, 0}, py = 0.0f;
            SafeCopy(pl + OFF_CHR_POS, p, 12);
            SafeCopy(pl + OFF_CHR_YAW, &py, 4);
            if (g_echoOn)
            {
                at[0] = p[0] + 2.0f * sinf(py);
                at[1] = p[1];
                at[2] = p[2] + 2.0f * cosf(py);
                yaw = py + 3.14159265f;
            }
            else
            {
                memcpy(at, g_partner.pos, 12);
                yaw = 0.0f;
                if (at[0] == 0.0f && at[1] == 0.0f && at[2] == 0.0f) memcpy(at, p, 12);
            }
        }
        if (PoolFree() < 1)
        { // All 18 places are taken: a corpse is asked to go, as the engine's own nodes do
            static long s_fullLv = -1;
            if (s_fullLv != g_levelVer)
            {
                s_fullLv = g_levelVer;
                printf(
                    "[partner] no place for the partner's body among the engine's 18 characters: it waits for one\n");
            }
            g_poolAsk = 1;
            return;
        }
        uintptr_t none = 0;
        SafeRead(g_base + RVA_TEMPLATE_NONE, &none);
        const uint32_t id =
            (uint32_t)InterlockedExchangeAdd(reinterpret_cast<volatile long*>(g_base + RVA_CHAR_ID_NEXT), 1);
        bool fb = false;
        PartnerBuild(g_partnerDesc, at, yaw, k, (uint32_t)none, id, &fb);
        s_state = 1;
        s_asked = now;
        InterlockedIncrement(&g_pSpawnAsked);
        s_postedAt = g_partnerPosted;
        s_postedMs = 0;
        s_saidLate = s_saidWait = false;
        g_poolHerAgain = 0;
        printf("[partner] asking for %s (%s) at %.2f %.2f %.2f%s\n", k ? "Taylor" : "Ellen",
            g_echoOn ? "the echo test" : "the partner's body", at[0], at[1], at[2],
            fb ? " -- no human NPC spawned since the game started: her description's voice fields are the built-in ones"
               : "");
        MemoryBarrier();
        g_partnerPending = 1; // PartnerScriptDrain posts it in the script's context
        return;
    }
    if (s_state == 1)
    {
        if (const uintptr_t c = PartnerFind())
        {
            s_state = 2;
            float q[3] = {0, 0, 0};
            SafeCopy(c + OFF_CHR_POS, q, 12);
            uint32_t cnt = 0;
            SafeCopy(c + OFF_CTRL_COUNT, &cnt, 4);
            PartnerMake(c);
            // Her first place: the partner's newest. Without one, and in the echo test until the path comes back, in
            // front of this player.
            float to[3], ty = 0.0f;
            if (!g_echoOn && PartnerNewest(to, &ty))
                PartnerPlaceAt(to, ty);
            else
                PartnerPlaceInFront(pl, 1.5f);
            // Its stamp is `now | 1`, so the age can be -1
            const long sincePost = s_postedMs && MsAge(s_postedMs, now) > 0 ? MsAge(s_postedMs, now) : 0;
            printf(
                "[partner] the partner's body is in the level %lu ms after the request (%ld ms after it was posted; character %08X, spawned at %.2f %.2f %.2f, controllers %u)%s\n",
                (unsigned long)(now - s_asked), sincePost, (unsigned)c, q[0], q[1], q[2], cnt,
                g_echoOn ? " -- the echo test: she walks your path behind you once it comes back"
                         : " -- she follows the partner now");
        }
        else if (InterlockedExchange(&g_poolHerAgain, 0))
        { // The last free place was taken while her request was on its way: ask again
            s_state = 0;
        }
        else
        {
            // She may come late, so she is never given up on. The time counts from the post, which waits for the
            // level's script to run.
            if (g_partnerPosted != s_postedAt && !s_postedMs) s_postedMs = now | 1;
            if (!s_postedMs && now - s_asked > 30000 && !s_saidWait)
            {
                s_saidWait = true;
                printf("[partner] her request waits for this level's script to run (%lu s so far)\n",
                    (unsigned long)((now - s_asked) / 1000));
            }
            if (s_postedMs && MsAge(s_postedMs, now) > 15000 && !s_saidLate)
            {
                s_saidLate = true;
                printf(
                    "[partner] !! no character with her handle 15 s after her request was posted (faults %ld) -- still looking\n",
                    (long)g_partnerFaults);
            }
        }
    }
}
// Main loop, every 10 s while her body or the stream is there: the log's lines about them
static void PartnerStatsLine()
{
    static DWORD s_t = 0;
    const DWORD now = GetTickCount();
    if (now - s_t < 10000) return;
    s_t = now;
    if (!g_copy[COPY_PARTNER].chr && !g_pRecvPkt && !g_pSampled) return;
    char ty[300];
    int o = 0;
    ty[0] = 0;
    for (int t = 0; t < 256 && o < 260; t++)
        if (g_pTypeSeen[t]) o += sprintf_s(ty + o, sizeof(ty) - o, "%s%d x%ld", o ? ", " : "", t, (long)g_pTypeSeen[t]);
    printf(
        "[partner] stream: you %ld samples (%s %ld), %ld scripted animation request(s) (%s %ld) | in %ld (late %ld, bad %ld, new timelines %ld%s), requests %ld | playback %.0f ms behind, ran dry %ld frames | their types: %s | crouched %ld, dead %ld | their clips %ld\n",
        (long)g_pSampled, g_echoOn ? "echoed" : "sent", g_echoOn ? (long)g_pEchoed : (long)g_pSentPkt,
        (long)g_pReqTaken, g_echoOn ? "echoed" : "sent", g_echoOn ? (long)g_pReqRecv : (long)g_pReqSent,
        (long)g_pRecvPkt, (long)g_pRecvStale, (long)g_pRecvBad, (long)g_pRecvResets,
        g_pNetInEcho ? ", the partner's ignored in the echo test" : "", (long)g_pReqRecv, (double)g_pDelayMs,
        (long)g_pStarved, o ? ty : "none", (long)g_pCrouchSeen, (long)g_pDeadSeen, (long)g_pAnimSeen);
    if (g_pSpawnAsked || g_copy[COPY_PARTNER].chr)
    {
        printf(
            "[partner] her body: %s | starts: walk %ld, idle %ld, again after a crouch %ld (crouch changes %ld), something else %ld | the engine's own action %ld frames | the walk on the partner's speeds %ld frames (%ld speed writes) | moved at the partner's velocity %ld steps | snaps %ld, waited for the partner %ld time(s)%s, held off the navmesh %ld frames | now %.2f m off, %.2f up/down, polygon %s | faults %ld/%ld\n",
            g_copy[COPY_PARTNER].chr ? "live" : "none", (long)g_pWalkStarts, (long)g_pIdleStarts, (long)g_pRestarts,
            (long)g_pCrouchCalls, (long)g_pStartOther, (long)g_pEngineHeld, (long)g_pCycFrames, (long)g_pVelWrites,
            (long)g_pVelOverrides, (long)g_pSnaps, (long)g_pHolds, g_pHold ? " (waiting now)" : "", (long)g_pNavPins,
            (double)g_pLastErr, (double)g_pLastDy, g_pLastPoly ? "yes" : "NO", (long)g_pApplyFaults,
            (long)g_pBodyFaults);
        printf(
            "[partner]   her clips for theirs: %ld started, %ld refused, %ld played out before theirs (then her walk or idle), %ld climbing requests carried on by the cycle she plays, waited for their data %ld frames (%ld started without word of it), no request in hand %ld frames | re-acquires undone %ld, taken %ld | jolts (10 cm in a frame): standing %ld of %ld frames, crouched %ld of %ld, held %ld of %ld, held crouched %ld of %ld | blocked %ld time(s) | clips held %ld\n",
            (long)g_pClipStarts, (long)g_pClipRefused, (long)g_pClipDone, (long)g_pClipKept, (long)g_pClipWaitFrames,
            (long)g_pClipLate, (long)g_pClipNoReq, (long)g_pReacqUndone, (long)g_pReacqTaken, (long)g_pHitchN[0],
            (long)g_pModeFrames[0], (long)g_pHitchN[1], (long)g_pModeFrames[1], (long)g_pHitchN[2],
            (long)g_pModeFrames[2], (long)g_pHitchN[3], (long)g_pModeFrames[3], (long)g_pStuck, (long)g_anHeld);
        if (g_scShown)
            printf("[partner]   her scene recipes: %ld scene(s) shown, %ld step(s)\n", (long)g_scShown,
                (long)g_scStepsShown);
    }
}

static bool g_reacqOk = false;
// ---- her handle resolves to her body ----
// The engine turns a character's handle into the character through the level's entity table: VA 0x6545C0 __thiscall(the
// entity manager *0x174EF40, const u32 handle[2]) ret 4 (the resolver VA 0x9236A0, then the entity's native object).
// Its 82 callers are the senses' messages (sight's "seen" and "not seen", the forced senses, damage), the noise board's
// listeners, the bus's damage receivers, and the targets and victims of actions. Her handle (kPartnerHandle) names no
// entity of the level, because the DLL spawns her, so all of them would drop her: an enemy that sees her would never
// note it. With this hook her handle gives her body on both machines, as a placed character's does.
#define RVA_HANDLE_CHR 0x2545C0 // VA 0x6545C0
typedef uintptr_t(__fastcall* tHandleChr)(void* mgr, void* edx, const uint32_t* h);
static tHandleChr oHandleChr = nullptr;
static volatile long g_herResolved = 0;
// Any thread, called very often: one compare, no I/O
static uintptr_t __fastcall hHandleChr(void* mgr, void* edx, const uint32_t* h)
{
    const uintptr_t her = g_partnerChr;
    if (her && h)
    {
        uint64_t v = 0;
        __try
        {
            v = *reinterpret_cast<const uint64_t*>(h);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            v = 0;
        }
        if (v == kPartnerHandle)
        {
            InterlockedIncrement(&g_herResolved);
            return her;
        }
    }
    return oHandleChr(mgr, edx, h);
}
static bool InstallHerHandleHook(GameBase base)
{
    static const unsigned char p0[] = {0x6A, 0xFF, 0x68}; // push -1; push <SEH handler, relocated: not compared>
    static const unsigned char p7[] = {0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x50}; // mov eax, fs:[0]; push eax
    const uintptr_t t = base + RVA_HANDLE_CHR;
    if (!BytesAt(t, p0, 3) || !BytesAt(t + 7, p7, 7)) return false;
    return MH_CreateHook(reinterpret_cast<LPVOID>(t), reinterpret_cast<LPVOID>(&hHandleChr),
               reinterpret_cast<LPVOID*>(&oHandleChr)) == MH_OK &&
           MH_EnableHook(reinterpret_cast<LPVOID>(t)) == MH_OK;
}

// ---- her handle in the raw lookup ----
// Other code looks a handle up itself: the entity table's ref (VA 0x9236A0 __thiscall(the entity manager, ref* out,
// const u32 handle[2]) ret 8, 184 callers), then a cast of that ref to a character (VA 0x8B4760 and 0x8B4810
// __cdecl(const ref*), 0 for anything else). A gun does this twice for each hit: for the hit's point in the world (VA
// 0x79E800 keeps it on the bone that was hit; for a victim that doesn't resolve it is read through an empty ref, near
// the level's origin) and for the damage. For her the range would then be beyond every band of the ammo's row, and the
// damage that of the farthest band. So the lookup that was given her handle notes the ref it filled, on its thread, and
// a cast of that ref, while it is still empty, gives her body.
#define RVA_REF_BY_HANDLE 0x5236A0 // VA 0x9236A0
#define RVA_REF_AS_CHR_A 0x4B4760 // VA 0x8B4760 (type *0x174BAC4: the guns' casts)
#define RVA_REF_AS_CHR_B 0x4B4810 // VA 0x8B4810 (type *0x174BAC8: the one that VA 0x6545C0 uses)
static __declspec(thread) uintptr_t t_herRef = 0; // The ref the lookup last filled for her handle, on this thread
static volatile long g_herRawA = 0, g_herRawB = 0;
typedef void*(__fastcall* tRefByHandle)(void* mgr, void* edx, uintptr_t* out, const uint32_t* h);
typedef uintptr_t(__cdecl* tRefAsChr)(const uintptr_t* ref);
static tRefByHandle oRefByHandle = nullptr;
static tRefAsChr oRefAsChrA = nullptr, oRefAsChrB = nullptr;
// For doorprobe.h: inside a volume's enter (TriggerEnter); inside a door's evaluation with her in it
static __declspec(thread) int t_dpInTrig = 0, t_dpInDoor = 0;
static volatile long g_dpTrigHerLookups = 0, g_dpDoorHerLookups = 0;
// The holder of her stand-in entity (doors.h), laid out like the engine's own: vtable, references, size, the entity. It
// lives in the DLL's memory as long as the process, and its references start far above one, so no release is the last.
struct EntHolder
{
    uintptr_t vt;
    volatile long refs;
    uint32_t size;
    uintptr_t obj;
};
static EntHolder g_herHolder = {};
static volatile bool g_herEntReady = false;
// Any thread, called very often: two compares, no I/O
static void* __fastcall hRefByHandle(void* mgr, void* edx, uintptr_t* out, const uint32_t* h)
{
    uint64_t v = 0;
    if (h && (g_partnerChr || g_herEntReady))
    {
        __try
        {
            v = *reinterpret_cast<const uint64_t*>(h);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            v = 0;
        }
    }
    if (v == kHerDoorHandle && g_herEntReady && out)
    { // Her stand-in entity, for the doors' lists and filters and the script's events: a reference like the engine's
        if (t_herRef == reinterpret_cast<uintptr_t>(out)) t_herRef = 0;
        InterlockedIncrement(&g_herHolder.refs);
        *out = reinterpret_cast<uintptr_t>(&g_herHolder);
        return out;
    }
    void* const r = oRefByHandle(mgr, edx, out, h);
    if (g_partnerChr)
    {
        if (v == kPartnerHandle)
        {
            t_herRef = reinterpret_cast<uintptr_t>(out);
            if (t_dpInTrig) InterlockedIncrement(&g_dpTrigHerLookups);
            if (t_dpInDoor) InterlockedIncrement(&g_dpDoorHerLookups); // For doorprobe.h
            return r;
        }
    }
    if (t_herRef == reinterpret_cast<uintptr_t>(out)) t_herRef = 0; // That ref holds another handle's entity now
    return r;
}
static inline uintptr_t HerForRef(const uintptr_t* ref)
{
    if (!ref || reinterpret_cast<uintptr_t>(ref) != t_herRef) return 0;
    uintptr_t v = 1;
    __try
    {
        v = *ref;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        v = 1;
    }
    return v ? 0 : g_partnerChr; // The ref of her lookup, still empty
}
static uintptr_t __cdecl hRefAsChrA(const uintptr_t* ref)
{
    const uintptr_t r = oRefAsChrA(ref);
    if (r) return r;
    const uintptr_t her = HerForRef(ref);
    if (her) InterlockedIncrement(&g_herRawA);
    return her;
}
static uintptr_t __cdecl hRefAsChrB(const uintptr_t* ref)
{
    const uintptr_t r = oRefAsChrB(ref);
    if (r) return r;
    const uintptr_t her = HerForRef(ref);
    if (her) InterlockedIncrement(&g_herRawB);
    return her;
}
// The lookup's first bytes are as expected. They are checked here, before our hook replaces them: follow.h calls the
// same function, and its own check would find the hook's jump instead.
static volatile bool g_rawLookupVerified = false;
static int InstallHerRawHooks(GameBase base) // Returns bits: 1 the lookup, 2 the guns' cast, 4 the other cast
{
    // push ebp; mov ebp,esp; push -1; push <SEH handler: not compared>
    static const unsigned char p0[] = {0x55, 0x8B, 0xEC, 0x6A, 0xFF, 0x68};
    // +0xA: mov eax,fs:[0]; push eax; sub esp,0x2C
    static const unsigned char pL[] = {0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x50, 0x83};
    // +0xA: mov eax,fs:[0]; push eax; push ecx
    static const unsigned char pC[] = {0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x50, 0x51};
    // +0x27: push 1; push <the cast's type, relocated: compared below>
    static const unsigned char pT[] = {0x6A, 0x01, 0x68};
    struct H
    {
        uintptr_t at;
        const unsigned char* a;
        uintptr_t type;
        LPVOID fn;
        LPVOID* orig;
        int bit;
    } hk[] = {
        {base + RVA_REF_BY_HANDLE, pL, 0, reinterpret_cast<LPVOID>(&hRefByHandle),
            reinterpret_cast<LPVOID*>(&oRefByHandle), 1},
        {base + RVA_REF_AS_CHR_A, pC, base + 0x134BAC4, reinterpret_cast<LPVOID>(&hRefAsChrA),
            reinterpret_cast<LPVOID*>(&oRefAsChrA), 2},
        {base + RVA_REF_AS_CHR_B, pC, base + 0x134BAC8, reinterpret_cast<LPVOID>(&hRefAsChrB),
            reinterpret_cast<LPVOID*>(&oRefAsChrB), 4},
    };
    int r = 0;
    for (H& h : hk)
    {
        if (!BytesAt(h.at, p0, 6) || !BytesAt(h.at + 0xA, h.a, 8)) continue;
        if (h.type)
        {
            uintptr_t op = 0;
            if (!BytesAt(h.at + 0x27, pT, 3) || !SafeRead(h.at + 0x2A, &op) || op != h.type) continue;
        }
        if (h.bit == 1) g_rawLookupVerified = true;
        if (MH_CreateHook(reinterpret_cast<LPVOID>(h.at), h.fn, h.orig) == MH_OK &&
            MH_EnableHook(reinterpret_cast<LPVOID>(h.at)) == MH_OK)
            r |= h.bit;
    }
    return r;
}
// Returns how many of the 6 parts are in place: the hooks on the spawn requests, her walk's speeds and the nav
// re-acquire, the template lookup, the crouch entry and exit.
static int InstallPartnerHooks(GameBase base)
{
    // push ebp; mov ebp,esp; push ebx; push esi; push edi; mov edi,ecx
    static const unsigned char pPost[] = {0x55, 0x8B, 0xEC, 0x53, 0x56, 0x57, 0x8B, 0xF9};
    // push ebp; mov ebp,esp; mov eax,[ebp+0xC]; push esi; push eax
    static const unsigned char pFind[] = {0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x0C, 0x56, 0x50};
    // movss xmm0,[ecx+0xC]; subss xmm0,[esp+4] (... ret 0xC)
    static const unsigned char pVel[] = {0xF3, 0x0F, 0x10, 0x41, 0x0C, 0xF3, 0x0F, 0x5C};
    // push esi; mov esi,ecx; cmp byte [esi+0x3E2E],0
    static const unsigned char pCrIn[] = {0x56, 0x8B, 0xF1, 0x80, 0xBE, 0x2E, 0x3E, 0x00};
    // push esi; mov esi,ecx; mov al,[esi+0x3E34]
    static const unsigned char pCrOut[] = {0x56, 0x8B, 0xF1, 0x8A, 0x86, 0x34, 0x3E, 0x00};
    // sub esp,0x68; push ebx; mov ebx,ecx; cmp dword [ebx+0x1C4],0 (... plain ret)
    static const unsigned char pReacq[] = {0x83, 0xEC, 0x68, 0x53, 0x8B, 0xD9, 0x83, 0xBB};
    int n = 0;
    for (int k = 0; k < SPAWN_RING; k++) g_spawnRing[k].seq = k;
    MemoryBarrier();
    g_spawnReady = true;
    if (!g_pCsReady)
    {
        InitializeCriticalSection(&g_pCs);
        MemoryBarrier();
        g_pCsReady = 1;
    }
    HerClipsInit();
    ScenesInit();
    const uintptr_t ra = base + RVA_NAV_REACQUIRE;
    g_reacqOk = BytesAt(ra, pReacq, sizeof(pReacq)) &&
                MH_CreateHook(reinterpret_cast<LPVOID>(ra), reinterpret_cast<LPVOID>(&hNavReacq),
                    reinterpret_cast<LPVOID*>(&oNavReacq)) == MH_OK &&
                MH_EnableHook(reinterpret_cast<LPVOID>(ra)) == MH_OK;
    if (g_reacqOk) n++;
    const uintptr_t sp = base + RVA_SPAWN_POST, lv = base + RVA_LOCAL_VEL;
    if (BytesAt(sp, pPost, sizeof(pPost)) &&
        MH_CreateHook(reinterpret_cast<LPVOID>(sp), reinterpret_cast<LPVOID>(&hSpawnPost),
            reinterpret_cast<LPVOID*>(&oSpawnPost)) == MH_OK &&
        MH_EnableHook(reinterpret_cast<LPVOID>(sp)) == MH_OK)
        n++;
    g_templateOk = BytesAt(base + RVA_TEMPLATE_FIND, pFind, sizeof(pFind));
    if (g_templateOk) n++;
    g_localVelOk = BytesAt(lv, pVel, sizeof(pVel)) &&
                   MH_CreateHook(reinterpret_cast<LPVOID>(lv), reinterpret_cast<LPVOID>(&hLocalVel),
                       reinterpret_cast<LPVOID*>(&oLocalVel)) == MH_OK &&
                   MH_EnableHook(reinterpret_cast<LPVOID>(lv)) == MH_OK;
    if (g_localVelOk) n++;
    const bool ci = BytesAt(base + RVA_CROUCH_ENTER, pCrIn, sizeof(pCrIn)),
               co = BytesAt(base + RVA_CROUCH_EXIT, pCrOut, sizeof(pCrOut));
    g_crouchOk = ci && co;
    n += (ci ? 1 : 0) + (co ? 1 : 0);
    return n;
}
