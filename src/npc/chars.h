#pragma once
// What the characters do, taken from the game's own network code and put on the wire: on the host its NPCs and the
// Alien, on both machines this machine's own player. The partner's body is never captured.
//
// The game was built to send every character's state over a network, and the sending half is still there: NetChar::Tick
// (VA 0x7E3A30) collects a character's actions and "sends" what changed, to a receiver that doesn't exist. A hook on it
// (hNetCharTick) sees what was sent in this frame and copies it into a lock-free ring, and the main loop sends that to
// the other machine. There a record goes to the character's copy (copies.h) or, if it is the player's, to the partner's
// body (partner.h).
#include "net/session.h"
#include "npc/cover.h" // for the extra fields of the cover actions

#define RVA_NETCHAR_TICK 0x3E3A30 // VA 0x7E3A30 NetChar::Tick __thiscall(nc)
#define RVA_VT_NETCHAR 0xEF7270 // VA 0x12F7270 NetChar's vtable (the only controller class)
#define OFF_CHR_ACTION 0x36C // the primary action
#define OFF_CHR_SECONDARY 0x370 // the secondary actions: 6 categories, 8 bytes apart
#define OFF_CHR_LEVELHANDLE 0x54 // 8 bytes: the character's handle in the level, the same on both machines
#define OFF_CHR_POS 0x70 // the engine's position, 3 floats
#define OFF_CHR_YAW 0x174 // the facing, in radians
#define OFF_CHR_NAME 0x10 // char[16]
#define OFF_CHR_CONTEXTS 0x728 // the animation context set (3 layers)
#define OFF_CHRMGR_NPCS 0xD0 // Character**: the NPCs
#define OFF_CHRMGR_NPCCOUNT 0xD4
// The two players are different characters on each machine, so a message names them by their roles: the sender's player
// and the receiver's player. The partner's body has one constant handle on both machines, {FNV1a("CoopPuppet"),
// FNV1a("CoopPartner")}, and stands for the other machine's player. Used by the capture, bus.h and health.h.
static const uint64_t kPartnerHandle = 0xC331D6D2405413BEull;
// The stand-in entity of the partner's body (doors.h): {FNV1a("CoopHerEntity"), no placement}. No entity of the 19
// levels has this id.
static const uint64_t kHerDoorHandle = 0x00000000C2642280ull;
static const uint64_t kRoleSenderPlayer = 0xC0DE5E4DC0DE5E4Dull, kRoleReceiverPlayer = 0xC0DE4ECBC0DE4ECBull;

// CHARACTER_CLASS *(*(chr+0x64)+4): 0 player, 1 Alien, 2 android, 3 civilian, 4 security, 5 facehugger ...
static int ChrClass(uintptr_t chr)
{
    uintptr_t desc = 0, cls = 0xFFFFFFFF;
    if (!SafeRead(chr + 0x64, &desc) || desc < 0x10000 || !SafeRead(desc + 4, &cls)) return -1;
    return (int)cls;
}
// The health component (chr+0x320): +0xC its state (4 = dead), +0x1C the health (u16), +0x1E the maximum (u16), +0x20
// the maximum's scale (float). When an NPC dies, its brain, navigation object and inventory are torn down (OnDead), so
// a dead character's body is left to its own action.
#define OFF_CHR_HC 0x320
#define RVA_GAME_TIME 0x12410A8 // VA 0x16410A8 (double): the game's clock, in seconds
static inline bool ChrDead(uintptr_t chr)
{
    uint32_t st = 0;
    return chr && SafeCopy(chr + OFF_CHR_HC + 0xC, &st, 4) && st == 4;
}
static inline uint16_t ChrHealth(uintptr_t chr)
{
    uint16_t h = 0;
    SafeCopy(chr + OFF_CHR_HC + 0x1C, &h, 2);
    return h;
}
static inline uint16_t ChrMaxHealth(uintptr_t chr)
{
    uint16_t m = 0;
    float s = 1.0f;
    if (!SafeCopy(chr + OFF_CHR_HC + 0x1E, &m, 2) || !SafeCopy(chr + OFF_CHR_HC + 0x20, &s, 4) ||
        !(s > 0.0f && s < 100.0f))
        return m;
    const float v = (float)m * s;
    return (uint16_t)(v > 65535.0f ? 65535.0f : v + 0.5f);
}

// ---- the record (also the wire format) ----
// An action has two blocks of data: S, *(act+0x0C), is what it was started with; P, *(act+0x10), is what goes on
// changing.
enum : uint8_t
{
    CK_CHANGE = 1,
    CK_CONT = 2,
    CK_SEC_CHANGE = 3,
    CK_SEC_CONT = 4,
    CK_INFREQ = 5,
    CK_GONE = 6
}; // CK_GONE: the host despawned the character
#define CR_DATA 176
#pragma pack(push, 1)
struct CharRec
{
    uint8_t kind; // CK_*
    uint8_t type; // primary: the action's type (AT); secondary: the low byte of its type; infrequent: 0
    uint8_t seq; // the action's sequence number: act+0x19, or a secondary's counter (+0x1C)
    uint8_t cat; // a secondary's category, 0 to 5: noise, breathing, look-at, weapon, hand, face
    uint16_t type16; // secondary: its full type (+0x1E)
    uint8_t lenP, lenS; // the lengths of P and S (the data: P, then S, then the extra fields)
    uint64_t id64; // chr+0x54, the character's handle
    float pos[3], yaw; // chr+0x70, chr+0x174
    uint32_t timeMs; // the sender's clock (NowMs)
    uint32_t actVt; // primary: the action's class, as its vtable's RVA (type 1 has two classes)
    uint8_t len, extLen; // the length of the data; the share of the extra fields at its end
    uint8_t aflags, cls; // act+8; the character's class
};
#pragma pack(pop)
static_assert(sizeof(CharRec) == 44, "CharRec is 44 bytes on the wire");
// The extra fields, after P and S: what a type's start or update reads that the game's own blocks don't carry.
// - The walk types 55, 56, 57 and 59: the locomotion record, which their start and update read in every frame, from the
//   character's navigation object *(chr+0x42A8): +0x18 entry velocity, +0x1C desired heading, +0x20 movement heading,
//   +0x184 the heading that AT 56's speeds are relative to (VA 0x43CD30). These 16 bytes are followed by the type's own
//   fields: AT 55 act+0x44, +0x48, +0x4C, +0x54; AT 57 act+0x60 to +0x73 (its kind, flag and target heading); AT 59
//   act+0x4C, +0x50, +0x60.
// - AT 13: act+0xA0 to +0xBB, the impulse of a physics death. AT 80: act+0x60, the random number its start draws.
// - AT 15: act+0x70, 12 bytes, the push of a ragdoll death (its start reads it when its S block says so). AT 52, a
//   melee kill: act+0x44, 8 bytes, its attacker's handle, as a role (this class has no S block). AT 86: act+0x68, 4
//   bytes, how long the stun lasts (its start draws it: the seconds asked for, and up to a fifth more).
// - The cover types 38, 39, 44 and 45: 20 bytes (cover.h).
// - AT 18, a scripted animation, for an NPC: its clip's time (seconds into the clip, -1: unknown) and speed at this
//   moment, 8 bytes. They go with the change, and every half second while the clip plays, because the game sends
//   nothing more for a type without a P block. While the clip is laid onto a marker of the script, the marker's place
//   follows: the point, its X axis and its Z axis, 36 bytes (ClipPlace in copies.h).
// - AT 78, the Alien's grab: 8 or 12 bytes, see CapExt.
#define OFF_CHR_NAV 0x42A8
// The clip of a scripted animation (AT 18). Its player is *(act+0x14), the player's leaf *(+0x68) (always of one class,
// vtable RVA_VT_CLIPLEAF), the leaf's node *(+0x50). In the node: +8 the time, +0x40 the speed in force (0: it stands,
// has played out, or follows a time reference), +0x7C and +0x80 the seconds cut off its start and end, +0xA0 its data
// (0: not loaded yet), +0xCC how often it plays (1: once). ClipNode returns the node, or 0 if there is nothing to read.
#define RVA_VT_CLIPLEAF 0xEB27F0 // VA 0x12B27F0
static uintptr_t ClipNode(uintptr_t act) // any thread that runs the action
{
    uintptr_t pl = 0, leaf = 0, vt = 0, node = 0, data = 0;
    if (!SafeRead(act + 0x14, &pl) || pl < 0x10000 || !SafeRead(pl + 0x68, &leaf) || leaf < 0x10000 ||
        !SafeRead(leaf, &vt) || vt != g_base + RVA_VT_CLIPLEAF)
        return 0;
    if (!SafeRead(leaf + 0x50, &node) || node < 0x10000 || !SafeRead(node + 0xA0, &data) || data < 0x10000) return 0;
    return node;
}
// Where a clip is laid. AT 18's start (VA 0x66C4C0) and, in every frame, its apply (VA 0x656BE0) put the place of the
// request's marker (words 0 and 1 of the request, an entity of the script) into chr+0xF90: 4x4, its axes as rows, the
// point last. They do so while act+0x98 bit 7 or act+0x99 bit 0 is set. Both are off once the clip goes over to the
// place of its exit.
#define OFF_CHR_ALIGN 0xF90
static inline bool ClipLaid(uintptr_t act)
{
    return *reinterpret_cast<const uint64_t*>(act + 0x44) && ((*reinterpret_cast<const uint8_t*>(act + 0x98) & 0x80) ||
                                                                 (*reinterpret_cast<const uint8_t*>(act + 0x99) & 1));
} // only inside a __try
// Writes an action's extra fields to out and returns their length. On the tick's thread, inside its __try.
static unsigned CapExt(uintptr_t chr, uintptr_t act, uint8_t type, uint8_t* out)
{
    unsigned n = 0;
    auto put = [&](uintptr_t a, unsigned len) {
        memcpy(out + n, reinterpret_cast<const void*>(a), len);
        n += len;
    };
    if (type == 55 || type == 56 || type == 57 || type == 59)
    {
        const uintptr_t nav = *reinterpret_cast<const uintptr_t*>(chr + OFF_CHR_NAV);
        if (nav >= 0x10000)
        {
            put(nav + 0x18, 12);
            put(nav + 0x184, 4);
        }
        else
        {
            const float nan = NAN;
            memset(out, 0, 16);
            memcpy(out, &nan, 4);
            n = 16;
        } // no navigation object: a NaN says so, and the client keeps its own values
        if (type == 55)
        {
            put(act + 0x44, 12);
            put(act + 0x54, 4);
        }
        else if (type == 57)
            put(act + 0x60, 20);
        else if (type == 59)
        {
            put(act + 0x4C, 8);
            put(act + 0x60, 4);
        }
    }
    else if (type == 13)
        put(act + 0xA0, 28);
    else if (type == 80)
        put(act + 0x60, 4);
    else if (type == 15)
        put(act + 0x70, 12);
    else if (type == 52)
        put(act + 0x44, 8);
    else if (type == 86)
        put(act + 0x68, 4);
    else if (CoverType(type))
        n = CoverSampleExt(act, type, out);
    else if (type == 78)
    {
        // The Alien's gauge level (*(chr+0x4234)+0x74) and its "should break out" flag (chr+0x423C+9). Its grab reads
        // both.
        const uintptr_t mm = *reinterpret_cast<const uintptr_t*>(chr + 0x4234);
        const uint32_t lvl = mm >= 0x10000 ? *reinterpret_cast<const uint32_t*>(mm + 0x74) : 0xFFFFFFFFu;
        memcpy(out, &lvl, 4);
        out[4] = *reinterpret_cast<const uint8_t*>(chr + 0x423C + 9);
        out[5] = out[6] = out[7] = 0;
        n = 8;
        // Once it has its victim (bits 0 to 2 of its flags are 1): the row it drew for the hold, plus 1, and the
        // heading of the two (hGrabPick in kills.h).
        const uintptr_t row = (*reinterpret_cast<const uint8_t*>(act + 0x118) & 7) == 1
                                  ? *reinterpret_cast<const uintptr_t*>(act + 0x4C)
                                  : 0;
        if (row >= 0x10000 && *reinterpret_cast<const uint32_t*>(row + 4) < 25)
        {
            out[5] = (uint8_t)(1 + *reinterpret_cast<const uint32_t*>(row + 4));
            put(act + 0xB8, 4);
        }
    }
    else if (type == 18 && ChrClass(chr) > 0)
    { // its clip's time and speed
        float v[2] = {-1.0f, 0.0f};
        if (const uintptr_t nd = ClipNode(act))
        {
            v[0] = *reinterpret_cast<const float*>(nd + 8);
            v[1] = *reinterpret_cast<const float*>(nd + 0x40);
        }
        if (!BodyFinite(v, 2, 1e4f))
        {
            v[0] = -1.0f;
            v[1] = 0.0f;
        }
        memcpy(out, v, 8);
        n = 8;
        if (ClipLaid(act))
        {
            put(chr + OFF_CHR_ALIGN + 48, 12);
            put(chr + OFF_CHR_ALIGN, 12);
            put(chr + OFF_CHR_ALIGN + 32, 12);
        } // the marker it is laid onto
    }
    return n;
}

// ---- the ring: a bounded queue; the ticks' worker threads claim slots, the main loop takes them ----
#define CRING 2048
struct CRingSlot
{
    volatile long seq;
    CharRec h;
    unsigned char data[CR_DATA];
};
static CRingSlot g_cring[CRING];
static volatile long g_cringHead = 0;
static long g_cringTail = 0;
static volatile bool g_cringInit = false;
static volatile long g_capChg = 0, g_capCont = 0, g_capSecChg = 0, g_capSecCont = 0, g_capInfreq = 0, g_capFull = 0,
                     g_capFaults = 0, g_capBadVt = 0, g_capTicks = 0, g_capGone = 0;
static volatile long g_capTypeN[256];
static void CRingInit()
{
    if (g_cringInit) return;
    for (int i = 0; i < CRING; i++) g_cring[i].seq = i;
    MemoryBarrier();
    g_cringInit = true;
}
static CRingSlot* CRingClaim(long* posOut)
{
    long pos = g_cringHead;
    for (int tries = 0; tries < 64; tries++)
    {
        CRingSlot* r = &g_cring[pos & (CRING - 1)];
        const long dif = r->seq - pos;
        if (dif == 0)
        {
            if (InterlockedCompareExchange(&g_cringHead, pos + 1, pos) == pos)
            {
                *posOut = pos;
                return r;
            }
            pos = g_cringHead;
        }
        else if (dif < 0)
        {
            InterlockedIncrement(&g_capFull);
            return nullptr;
        }
        else
            pos = g_cringHead;
    }
    InterlockedIncrement(&g_capFull);
    return nullptr;
}
static void CRingPublish(CRingSlot* r, long pos)
{
    MemoryBarrier();
    r->seq = pos + 1;
}
static bool CRingTake(CRingSlot* out) // main loop only
{
    const long pos = g_cringTail;
    CRingSlot* r = &g_cring[pos & (CRING - 1)];
    if (r->seq - (pos + 1) != 0) return false; // empty, or still being written
    MemoryBarrier();
    memcpy(out, r, sizeof(CRingSlot));
    MemoryBarrier();
    r->seq = pos + CRING;
    g_cringTail = pos + 1;
    return true;
}

static volatile bool g_capOn = false; // set by the main loop: this is the host, and the partner is in the same level
// Each machine also captures its own player (class 0, players[0]) while the partner is in the same level. The other
// machine drives the partner's body from these records (partner.h) and tells them from the host's NPCs by their class.
static volatile bool g_capSelf = false;
static volatile uintptr_t g_localChr = 0; // players[0], published by EngineTick in every frame

// Where an action's start block S has a handle that can be a player's; 0 = the type has none. Such a target, victim or
// attacker is sent as its role: the host's player is the partner's body on the client, and the partner's body on the
// host is the client's own player.
// - 4 bytes in: AT 62 the facehugger's target (S at act+0x68), AT 65 the target (S at +0x7C), AT 66 the victim (S at
//   +0xD4), AT 68 a hit's attacker (S at +0x70), AT 70 the other half of a grab's break (S at +0x68), AT 78 the victim
//   (S at +0xFC), AT 88 and AT 89 the target (S at +0x40).
// - 8 bytes in: AT 12 a glancing hit's attacker (S at +0x40; +4 is its angle).
// The start code of 62, 68, 70 and 12 is at VA 0x658E50, 0x65A5D0, 0x65C090 and 0x656060.
static unsigned RoleOffset(uint8_t t)
{
    switch (t)
    {
    case 62:
    case 65:
    case 66:
    case 68:
    case 70:
    case 78:
    case 88:
    case 89: return 4;
    case 12: return 8;
    }
    return 0;
}
static void RoleSwap(uint8_t* p) // one handle: a player's is replaced by its role
{
    uint64_t h = 0, me = 0;
    memcpy(&h, p, 8);
    const uintptr_t pl = g_localChr;
    if (pl) memcpy(&me, reinterpret_cast<const void*>(pl + OFF_CHR_LEVELHANDLE), 8);
    if (me && h == me)
        h = kRoleSenderPlayer;
    else if (h == kPartnerHandle)
        h = kRoleReceiverPlayer;
    else
        return;
    memcpy(p, &h, 8);
}
static void CapRoles(uint8_t type, uint8_t* d, unsigned lp, unsigned ls)
{
    const unsigned o = RoleOffset(type);
    if (!o || ls < o + 8) return;
    RoleSwap(d + lp + o); // the record's data is P, then S
}
// One record of the primary action, a change or a continuous update. On the tick's thread.
static void CapPrimary(uintptr_t chr, uintptr_t act, uint8_t kind, uint32_t tms, uint8_t cls)
{
    long pos = 0;
    CRingSlot* r = CRingClaim(&pos);
    if (!r) return;
    CharRec& h = r->h;
    memset(&h, 0, sizeof(h));
    __try
    {
        h.kind = kind;
        h.type = *reinterpret_cast<const uint8_t*>(act + 0x1A);
        h.seq = *reinterpret_cast<const uint8_t*>(act + 0x19);
        h.aflags = *reinterpret_cast<const uint8_t*>(act + 8);
        h.cls = cls;
        h.timeMs = tms;
        memcpy(&h.id64, reinterpret_cast<const void*>(chr + OFF_CHR_LEVELHANDLE), 8);
        memcpy(h.pos, reinterpret_cast<const void*>(chr + OFF_CHR_POS), 12);
        h.yaw = *reinterpret_cast<const float*>(chr + OFF_CHR_YAW);
        const uintptr_t P = *reinterpret_cast<const uintptr_t*>(act + 0x10),
                        S = kind == CK_CHANGE ? *reinterpret_cast<const uintptr_t*>(act + 0x0C) : 0;
        // Each block's first byte is its length.
        unsigned lp = P ? *reinterpret_cast<const uint8_t*>(P) : 0, ls = S ? *reinterpret_cast<const uint8_t*>(S) : 0;
        if (lp > 128) lp = 128;
        if (lp + ls > 128) ls = 128 - lp; // the game's own send buffer holds 128 bytes
        if (lp) memcpy(r->data, reinterpret_cast<const void*>(P), lp);
        if (ls) memcpy(r->data + lp, reinterpret_cast<const void*>(S), ls);
        CapRoles(h.type, r->data, lp, ls); // in the copy, never in the engine's own block
        h.actVt = (uint32_t)(*reinterpret_cast<const uintptr_t*>(act) - g_base);
        const unsigned e = CapExt(chr, act, h.type, r->data + lp + ls);
        // The attacker's handle, which AT 52 has in its extra fields.
        if (h.type == 52 && e >= 8) RoleSwap(r->data + lp + ls);
        h.lenP = (uint8_t)lp;
        h.lenS = (uint8_t)ls;
        h.extLen = (uint8_t)e;
        h.len = (uint8_t)(lp + ls + e);
        if (kind == CK_CHANGE)
        {
            InterlockedIncrement(&g_capChg);
            InterlockedIncrement(&g_capTypeN[h.type]);
        }
        else
            InterlockedIncrement(&g_capCont);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        h.kind = 0;
        h.len = 0;
        InterlockedIncrement(&g_capFaults);
    }
    CRingPublish(r, pos); // always: a claimed slot that is never published would stop the queue
}
static void CapSecondary(uintptr_t chr, uintptr_t nc, int cat, uintptr_t sec, uint8_t kind, uint32_t tms, uint8_t cls)
{
    long pos = 0;
    CRingSlot* r = CRingClaim(&pos);
    if (!r) return;
    CharRec& h = r->h;
    memset(&h, 0, sizeof(h));
    __try
    {
        h.kind = kind;
        h.cat = (uint8_t)cat;
        h.seq = *reinterpret_cast<const uint8_t*>(sec + 0x1C);
        h.cls = cls;
        h.timeMs = tms;
        h.type16 = *reinterpret_cast<const uint16_t*>(sec + 0x1E);
        h.type = (uint8_t)h.type16;
        memcpy(&h.id64, reinterpret_cast<const void*>(chr + OFF_CHR_LEVELHANDLE), 8);
        memcpy(h.pos, reinterpret_cast<const void*>(chr + OFF_CHR_POS), 12);
        h.yaw = *reinterpret_cast<const float*>(chr + OFF_CHR_YAW);
        unsigned n = *reinterpret_cast<const uint16_t*>(nc + 0x3F0 + cat * 2);
        if (n > 0x80) n = 0x80; // what the NetChar kept as sent is at +0xF0 + cat*0x80
        if (n) memcpy(r->data, reinterpret_cast<const void*>(nc + 0xF0 + cat * 0x80), n);
        unsigned e = 0;
        if (cat == 3 && h.type16 == 0x0B)
        { // aiming: the aim point (the inventory's +0x50) isn't in the block
            const uintptr_t inv = *reinterpret_cast<const uintptr_t*>(chr + 0x1100);
            if (inv)
            {
                memcpy(r->data + n, reinterpret_cast<const void*>(inv + 0x50), 12);
                e = 12;
            }
        }
        h.lenP = (uint8_t)n;
        h.extLen = (uint8_t)e;
        h.len = (uint8_t)(n + e);
        InterlockedIncrement(kind == CK_SEC_CHANGE ? &g_capSecChg : &g_capSecCont);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        h.kind = 0;
        h.len = 0;
        InterlockedIncrement(&g_capFaults);
    }
    CRingPublish(r, pos);
}
static void CapInfreq(uintptr_t chr, uintptr_t nc, uint32_t tms, uint8_t cls)
{
    long pos = 0;
    CRingSlot* r = CRingClaim(&pos);
    if (!r) return;
    CharRec& h = r->h;
    memset(&h, 0, sizeof(h));
    __try
    {
        h.kind = CK_INFREQ;
        h.cls = cls;
        h.timeMs = tms;
        memcpy(&h.id64, reinterpret_cast<const void*>(chr + OFF_CHR_LEVELHANDLE), 8);
        memcpy(h.pos, reinterpret_cast<const void*>(chr + OFF_CHR_POS), 12);
        h.yaw = *reinterpret_cast<const float*>(chr + OFF_CHR_YAW);
        // chr+0x2E4 (the alliance), the weapon slot (inv+0x150C), the 29 state bits.
        memcpy(r->data, reinterpret_cast<const void*>(nc + 0x3C), 12);
        unsigned n = 12;
        // Its animation contexts: a layer's hash is valid while its count isn't 0.
        const uintptr_t ctx = *reinterpret_cast<const uintptr_t*>(chr + OFF_CHR_CONTEXTS);
        for (int k = 0; k < 3; k++)
        {
            unsigned hh = 0;
            if (ctx && *reinterpret_cast<const unsigned*>(ctx + 0x38 + k * 4))
                hh = *reinterpret_cast<const unsigned*>(ctx + 0x10 + k * 0x10);
            memcpy(r->data + n, &hh, 4);
            n += 4;
        }
        h.lenP = (uint8_t)n;
        h.len = (uint8_t)n;
        InterlockedIncrement(&g_capInfreq);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        h.kind = 0;
        h.len = 0;
        InterlockedIncrement(&g_capFaults);
    }
    CRingPublish(r, pos);
}
// One of the host's NPCs is despawned (called by the hook on the despawn, hDespawnApply in copies.h): the client's copy
// has to go too.
static void CapGone(uintptr_t chr, uint8_t cls) // the despawning thread (the script's): reads only
{
    long pos = 0;
    CRingSlot* r = CRingClaim(&pos);
    if (!r) return;
    CharRec& h = r->h;
    memset(&h, 0, sizeof(h));
    __try
    {
        h.kind = CK_GONE;
        h.cls = cls;
        h.timeMs = NowMs();
        memcpy(&h.id64, reinterpret_cast<const void*>(chr + OFF_CHR_LEVELHANDLE), 8);
        memcpy(h.pos, reinterpret_cast<const void*>(chr + OFF_CHR_POS), 12);
        h.yaw = *reinterpret_cast<const float*>(chr + OFF_CHR_YAW);
        InterlockedIncrement(&g_capGone);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        h.kind = 0;
        h.len = 0;
        InterlockedIncrement(&g_capFaults);
    }
    CRingPublish(r, pos);
}
// The flags in the P block of the Alien's grab (act+0x118) say "it has its victim" with bits 0 to 2 = 1, but the
// action's start leaves in them whatever the memory held. So they are cleared while it is still closing in (step
// act+0xE0 = 0). The engine sets them only when it attaches (VA 0x6638D0), and the client's copy waits for that moment
// (AT 78 in copies.h). This has to come before the engine's tick, which compares the block with the one it sent last.
static inline void GrabFlagsClean(uintptr_t nc) // inside a __try; for every character and frame
{
    const uintptr_t chr = *reinterpret_cast<const uintptr_t*>(nc + 8),
                    act = chr ? *reinterpret_cast<const uintptr_t*>(chr + OFF_CHR_ACTION) : 0;
    if (act && *reinterpret_cast<const uint8_t*>(act + 0x1A) == 78 && !*reinterpret_cast<const uint32_t*>(act + 0xE0))
        *reinterpret_cast<uint8_t*>(act + 0x118) &= 0xF8;
}
typedef void(__fastcall* tNetCharTick)(void* nc, void* edx);
static tNetCharTick oNetCharTick = nullptr;
// NetChar vt[4], once per character and frame, on whichever worker thread runs AI_CHARACTER_DISPLAY_ACTIONS: only reads
// and copies. What was sent shows in the NetChar's own fields, compared before and after the call:
// +0x48        the primary action's last sent sequence number: a change
// +0xD0        the primary's last send time: a continuous update, P (VA 0x7E09A0) or a keep-alive (VA 0x7E0CC0)
// +0x3FC + c   the change counter of a secondary action (category c, 0 to 5): a change
// +0x404 + 4c  a secondary's last send time: a continuous update
// +0x38        the infrequent data's send time: alliance, weapon slot, state bits; the record adds the contexts
// Continuous updates come at the action's own rates (vt+0x18 = 0.2 s, vt+0x1C = 0.5 s), or when P changes.
static void __fastcall hNetCharTick(void* self, void* edx)
{
    const uintptr_t nc = reinterpret_cast<uintptr_t>(self);
    uint8_t s48 = 0, sCnt[6] = {0};
    float sD0 = 0.0f, s38 = 0.0f, sT[6] = {0};
    bool snap = false;
    if ((g_capOn || g_capSelf) && g_cringInit)
    {
        __try
        {
            if (g_capOn) GrabFlagsClean(nc);
            s48 = *reinterpret_cast<const uint8_t*>(nc + 0x48);
            sD0 = *reinterpret_cast<const float*>(nc + 0xD0);
            s38 = *reinterpret_cast<const float*>(nc + 0x38);
            memcpy(sCnt, reinterpret_cast<const void*>(nc + 0x3FC), 6);
            memcpy(sT, reinterpret_cast<const void*>(nc + 0x404), 24);
            snap = true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            snap = false;
        }
    }
    oNetCharTick(self, edx);
    if (!snap) return;
    InterlockedIncrement(&g_capTicks);
    __try
    {
        if (*reinterpret_cast<const uintptr_t*>(nc) != g_base + RVA_VT_NETCHAR)
        {
            InterlockedIncrement(&g_capBadVt);
            return;
        }
        const uintptr_t chr = *reinterpret_cast<const uintptr_t*>(nc + 8);
        if (!chr) return;
        const int cls = ChrClass(chr);
        if (cls < 0) return;
        // A player (class 0): only this machine's own, not the partner's body. An NPC: only on the host.
        if (cls == 0 ? !(g_capSelf && chr == g_localChr) : !g_capOn) return;
        const uint32_t tms = NowMs();
        const uintptr_t act = *reinterpret_cast<const uintptr_t*>(chr + OFF_CHR_ACTION);
        if (act)
        {
            if (*reinterpret_cast<const uint8_t*>(nc + 0x48) != s48)
                CapPrimary(chr, act, CK_CHANGE, tms, (uint8_t)cls);
            else if (*reinterpret_cast<const float*>(nc + 0xD0) != sD0)
                CapPrimary(chr, act, CK_CONT, tms, (uint8_t)cls);
            else if (cls > 0 && *reinterpret_cast<const uint8_t*>(act + 0x1A) == 18)
            { // its clip's clock, twice a second
                static volatile uint32_t s_clipMs[18]; // by the character's pool index (chr+0x60), so one writer each
                const uint32_t ix = *reinterpret_cast<const uint32_t*>(chr + 0x60);
                if (ix < 18 && tms - s_clipMs[ix] >= 500)
                {
                    s_clipMs[ix] = tms;
                    CapPrimary(chr, act, CK_CONT, tms, (uint8_t)cls);
                }
            }
        }
        for (int c = 0; c < 6; c++)
        {
            const uintptr_t sec = *reinterpret_cast<const uintptr_t*>(chr + OFF_CHR_SECONDARY + c * 8);
            if (!sec) continue;
            if (*reinterpret_cast<const uint8_t*>(nc + 0x3FC + c) != sCnt[c])
                CapSecondary(chr, nc, c, sec, CK_SEC_CHANGE, tms, (uint8_t)cls);
            else if (*reinterpret_cast<const float*>(nc + 0x404 + 4 * c) != sT[c])
                CapSecondary(chr, nc, c, sec, CK_SEC_CONT, tms, (uint8_t)cls);
        }
        if (*reinterpret_cast<const float*>(nc + 0x38) != s38) CapInfreq(chr, nc, tms, (uint8_t)cls);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_capFaults);
    }
}
// A keyframe: every NPC's full state again, through the game's own sending. The "last sent" fields of each NetChar are
// changed so that its next tick finds everything different: +0x48 = ~seq (a primary change), +0x50 to +0xCF cleared
// (the last P), +0x3FC + c = ~counter (each secondary), +0x44 flipped (the infrequent data). On the engine thread
// (EngineTick), after the frame's ticks: when the capture starts, and when the client asks because a copy got a
// continuous update before any change.
static volatile long g_kfWant = 0, g_kfDone = 0, g_kfChars = 0;
static void CapKeyframe()
{
    uintptr_t m = 0, cm = 0, arr = 0;
    uint32_t n = 0;
    if (!SafeRead(g_base + RVA_MAIN, &m) || !m || !SafeRead(m + OFF_MAIN_CHRMGR, &cm) || !cm ||
        !SafeRead(cm + OFF_CHRMGR_NPCS, &arr) || !arr || !SafeCopy(cm + OFF_CHRMGR_NPCCOUNT, &n, 4))
        return;
    if (n > 256) n = 256;
    long done = 0;
    for (uint32_t i = 0; i < n; i++)
    {
        uintptr_t chr = 0;
        if (!SafeRead(arr + i * 4, &chr) || !chr) continue;
        __try
        {
            // The size of its controller stack, whose lowest entry (chr+0x1158) is the NetChar.
            if (*reinterpret_cast<const uint32_t*>(chr + 0x1164) < 1) continue;
            const uintptr_t nc = *reinterpret_cast<const uintptr_t*>(chr + 0x1158);
            if (nc < 0x10000 || *reinterpret_cast<const uintptr_t*>(nc) != g_base + RVA_VT_NETCHAR ||
                *reinterpret_cast<const uintptr_t*>(nc + 8) != chr)
                continue;
            const uintptr_t act = *reinterpret_cast<const uintptr_t*>(chr + OFF_CHR_ACTION);
            if (act) *reinterpret_cast<uint8_t*>(nc + 0x48) = (uint8_t)~*reinterpret_cast<const uint8_t*>(act + 0x19);
            memset(reinterpret_cast<void*>(nc + 0x50), 0, 0x80);
            for (int c = 0; c < 6; c++)
            {
                const uintptr_t sec = *reinterpret_cast<const uintptr_t*>(chr + OFF_CHR_SECONDARY + c * 8);
                if (sec)
                    *reinterpret_cast<uint8_t*>(nc + 0x3FC + c) =
                        (uint8_t)~*reinterpret_cast<const uint8_t*>(sec + 0x1C);
            }
            *reinterpret_cast<uint32_t*>(nc + 0x44) ^= 0xFFFFFFFFu;
            done++;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }
    g_kfChars = done;
    InterlockedIncrement(&g_kfDone);
}
static void CharsOnKeyframeAsk()
{
    if (g_isHost && g_capOn) InterlockedIncrement(&g_kfWant);
} // main loop: the client asks for a keyframe
// The host and the client both install it; g_capOn and g_capSelf decide what is captured.
static bool InstallCaptureHook(GameBase base)
{
    static const unsigned char pTick[] = {0x51, 0x53, 0x55, 0x8B, 0xE9}; // push ecx; push ebx; push ebp; mov ebp,ecx
    const uintptr_t t = base + RVA_NETCHAR_TICK;
    CRingInit();
    if (!BytesAt(t, pTick, sizeof(pTick))) return false;
    if (MH_CreateHook(reinterpret_cast<LPVOID>(t), reinterpret_cast<LPVOID>(&hNetCharTick),
            reinterpret_cast<LPVOID*>(&oNetCharTick)) != MH_OK)
        return false;
    return MH_EnableHook(reinterpret_cast<LPVOID>(t)) == MH_OK;
}

// ---- the wire: the main loop packs the ring's records, changes reliably, continuous updates unreliably ----
static volatile long g_crSentRec = 0, g_crSentPkt = 0, g_crSentBytes = 0;
struct CharPacket
{
    unsigned char buf[1200];
    int n, recs;
};
static void CharPacketStart(CharPacket& p, NetKind k)
{
    NetHdr h;
    NetHeader(h, k);
    memcpy(p.buf, &h, sizeof(h));
    p.n = sizeof(h);
    p.recs = 0;
}
static void CharPacketFlush(CharPacket& p, bool reliable)
{
    if (!p.recs) return;
    if (reliable ? cooplink::SendReliable(p.buf, p.n) : cooplink::SendNow(p.buf, p.n))
    {
        InterlockedIncrement(&g_crSentPkt);
        InterlockedExchangeAdd(&g_crSentBytes, p.n);
    }
    const NetKind k = (NetKind)p.buf[6];
    CharPacketStart(p, k);
}
static void CharsSend() // main loop, every pass
{
    static CharPacket rel, unrel;
    static bool s_init = false;
    if (!s_init)
    {
        s_init = true;
        CharPacketStart(rel, NK_CHARS_REL);
        CharPacketStart(unrel, NK_CHARS_UNREL);
    }
    static CRingSlot s;
    int taken = 0;
    while (taken < 512 && CRingTake(&s))
    {
        taken++;
        // A capture that faulted, or the partner has left the level since.
        if (!s.h.kind || !(s.h.cls == 0 ? g_capSelf : g_capOn)) continue;
        const bool reliable =
            s.h.kind == CK_CHANGE || s.h.kind == CK_SEC_CHANGE || s.h.kind == CK_INFREQ || s.h.kind == CK_GONE;
        CharPacket& p = reliable ? rel : unrel;
        const int need = (int)sizeof(CharRec) + s.h.len;
        if (p.n + need > (int)sizeof(p.buf)) CharPacketFlush(p, reliable);
        memcpy(p.buf + p.n, &s.h, sizeof(CharRec));
        memcpy(p.buf + p.n + sizeof(CharRec), s.data, s.h.len);
        p.n += need;
        p.recs++;
        InterlockedIncrement(&g_crSentRec);
    }
    CharPacketFlush(rel, true);
    CharPacketFlush(unrel, false);
}

// ---- the receiver: a record goes to the character's copy or to the partner's body ----
static volatile long g_crRecv = 0, g_crRecvChg = 0, g_crRecvCont = 0, g_crRecvSec = 0, g_crRecvInf = 0,
                     g_crRecvGone = 0, g_crNoChar = 0, g_crBad = 0;
static volatile long g_crRecvTypeN[256];
// Main loop: the NPC that has this level handle in this machine's NPC list, or 0. The list is searched each time,
// because a character that the script has despawned keeps its handle in its freed slot: a remembered address would go
// on matching.
static uintptr_t FindCharByHandle(uint64_t id64)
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
        if (SafeRead(arr + i * 4, &c) && c && SafeCopy(c + OFF_CHR_LEVELHANDLE, &h, 8) && h == id64) return c;
    }
    return 0;
}
static void CopiesOnRecord(const CharRec& h, const unsigned char* d); // copies.h: the record goes to its copy
static void PartnerOnRecord(const CharRec& h, const unsigned char* d); // partner.h: a record of the partner's player
static void CharsOnPacket(const unsigned char* p, int n) // main loop
{
    int o = (int)sizeof(NetHdr);
    while (o + (int)sizeof(CharRec) <= n)
    {
        CharRec h;
        memcpy(&h, p + o, sizeof(h));
        if (o + (int)sizeof(CharRec) + h.len > n || h.len > CR_DATA)
        {
            InterlockedIncrement(&g_crBad);
            return;
        }
        // An action's blocks go into buffers of 128 bytes (HostAct in copies.h), the limit that the sender keeps too.
        if ((h.kind == CK_CHANGE || h.kind == CK_CONT) &&
            ((int)h.lenP + h.lenS > 128 || (int)h.lenP + h.lenS + h.extLen > h.len))
        {
            InterlockedIncrement(&g_crBad);
            return;
        }
        // A secondary's block has at most 0x80 bytes, followed by its extra fields (copies.h reads them by lenP).
        if ((h.kind == CK_SEC_CHANGE || h.kind == CK_SEC_CONT) && (h.lenP > 0x80 || (int)h.lenP + h.extLen > h.len))
        {
            InterlockedIncrement(&g_crBad);
            return;
        }
        if (!BodyFinite(h.pos, 3, 1e5f) || !BodyFinite(&h.yaw, 1, 1000.0f))
        {
            InterlockedIncrement(&g_crBad);
            o += (int)sizeof(CharRec) + h.len;
            continue;
        } // a place or an angle that isn't a number, or is out of range
        InterlockedIncrement(&g_crRecv);
        switch (h.kind)
        {
        case CK_CHANGE:
            InterlockedIncrement(&g_crRecvChg);
            InterlockedIncrement(&g_crRecvTypeN[h.type]);
            break;
        case CK_CONT: InterlockedIncrement(&g_crRecvCont); break;
        case CK_SEC_CHANGE:
        case CK_SEC_CONT: InterlockedIncrement(&g_crRecvSec); break;
        case CK_INFREQ: InterlockedIncrement(&g_crRecvInf); break;
        case CK_GONE: InterlockedIncrement(&g_crRecvGone); break;
        default: InterlockedIncrement(&g_crBad); break;
        }
        if (h.cls == 0)
            PartnerOnRecord(h, p + o + sizeof(CharRec));
        else
            CopiesOnRecord(h, p + o + sizeof(CharRec));
        o += (int)sizeof(CharRec) + h.len;
    }
}
