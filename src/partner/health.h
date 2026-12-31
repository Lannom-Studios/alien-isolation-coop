#pragma once
// Health between the two machines: that of the host's NPCs on their copies, and each player's on the body that shows
// them on the other machine.
//
// A change is taken where the engine makes it, in SetHealth, and sent. A change to 0 runs the engine's death step (VA
// 0x7AD730): hc+0xC = 4, the killer is recorded, and the death data (VA 0x686E50) starts the death state machine
// (chr+0x2F88: dying, then dead), whose events the script's CHR_DeathMonitor nodes hear. So a copy really dies, and the
// client's own script hears of it.
// - An NPC's change is applied to its copy at its moment of the playback. A death waits up to 1.5 s for the copy to
//   play the host's death action, because the death data would otherwise choose an action of its own.
// - A player's change is applied to their body on the other machine, scaled to its maximum. A hurt partner walks hurt
//   (the death step's tier update sets the injury context), and a dead partner's body falls and dies there, out of the
//   AI's reach. spectate.h is the dead player's side of it.
// A dead character's brain, nav object and inventory are torn down (OnDead, VA 0x7B88F0 and 0x7BFD80): from then on
// only its own action is played out (copies.h, partner.h). coop.ini relay_health = 0 turns this file off.
#include "npc/copies.h"
#include "partner/partner.h"
#include "world/bus.h" // The players' roles on the wire

// VA 0x7B4AD0 SetHealth __thiscall(hc = chr+0x320, short hp, Character* killer) ret 8. It does nothing once the health
// is 0.
#define RVA_SET_HEALTH 0x3B4AD0

enum : uint8_t
{
    HK_NPC = 1,
    HK_PLAYER = 2
};
#pragma pack(push, 1)
struct HpRec
{
    uint8_t kind, pad;
    uint16_t hp, max, pad2;
    uint64_t id64, killer;
    uint32_t ms;
}; // 28 bytes; id64: the NPC's handle; killer: a role or a handle
struct HpMsg
{
    NetHdr h;
    uint8_t n, pad[3];
    HpRec r[16];
};
#pragma pack(pop)
static volatile bool g_hpOn = true; // coop.ini relay_health
static volatile int g_hpHooked = 0;
static volatile long g_hpCapNpc = 0, g_hpCapMe = 0, g_hpSent = 0, g_hpSentPkt = 0, g_hpRecv = 0, g_hpNpcSet = 0,
                     g_hpNpcKilled = 0, g_hpNpcKillWaited = 0, g_hpNpcNoCopy = 0, g_hpNpcFound = 0, g_hpHerSet = 0,
                     g_hpHerKilled = 0, g_hpStale = 0, g_hpFull = 0, g_hpFaults = 0;
static __declspec(thread) int t_hpApply = 0;
typedef void(__fastcall* tSetHealth)(void* hc, void* edx, uint32_t hp, void* killer);
static tSetHealth oSetHealth = nullptr;

// ---- the capture ring: from any thread that changes a health to the main loop ----
struct HpSlot
{
    volatile long seq;
    HpRec r;
};
static HpSlot g_hpOut[128];
static volatile long g_hpOutHead = 0;
static long g_hpOutTail = 0;
static void HpOutInit()
{
    for (int i = 0; i < 128; i++) g_hpOut[i].seq = i;
}
static void HpOutPut(const HpRec& r)
{
    long pos = g_hpOutHead;
    for (int tries = 0; tries < 64; tries++)
    {
        HpSlot& s = g_hpOut[pos & 127];
        const long dif = s.seq - pos;
        if (dif == 0)
        {
            if (InterlockedCompareExchange(&g_hpOutHead, pos + 1, pos) == pos)
            {
                s.r = r;
                MemoryBarrier();
                s.seq = pos + 1;
                return;
            }
            pos = g_hpOutHead;
        }
        else if (dif < 0)
            break;
        else
            pos = g_hpOutHead;
    }
    InterlockedIncrement(&g_hpFull);
}
static uint64_t HpKillerToWire(uintptr_t killer)
{
    if (!killer) return 0;
    if (killer == g_localChr) return kRoleSenderPlayer;
    if (killer == g_partnerChr) return kRoleReceiverPlayer;
    uint64_t h = 0;
    SafeCopy(killer + OFF_CHR_LEVELHANDLE, &h, 8);
    return h;
}
static uintptr_t HpKillerFromWire(uint64_t k) // The engine thread
{
    if (!k) return 0;
    if (k == kRoleSenderPlayer) return g_partnerChr; // The sender's player: the partner's body here
    if (k == kRoleReceiverPlayer) return g_localChr; // This machine's own player
    const int i = CopyByHandle(k);
    return i >= 0 ? g_copy[i].chr : 0;
}
// Any thread: only reads, and fills a ring slot
static void __fastcall hSetHealth(void* hc, void* edx, uint32_t hp, void* killer)
{
    uint16_t before = 0;
    const uintptr_t c = reinterpret_cast<uintptr_t>(hc) - OFF_CHR_HC;
    const bool watch = g_hpOn && !t_hpApply && (g_capOn || g_capSelf);
    if (watch) SafeCopy(reinterpret_cast<uintptr_t>(hc) + 0x1C, &before, 2);
    oSetHealth(hc, edx, hp, killer);
    if (!watch) return;
    uint16_t after = 0;
    if (!SafeCopy(reinterpret_cast<uintptr_t>(hc) + 0x1C, &after, 2) || after == before) return;
    HpRec r = {};
    r.hp = after;
    r.ms = NowMs();
    __try
    {
        if (c == g_localChr)
        { // This machine's player: for the body that shows them on the partner's machine
            if (!g_capSelf) return;
            r.kind = HK_PLAYER;
            r.max = ChrMaxHealth(c);
            r.killer = HpKillerToWire(reinterpret_cast<uintptr_t>(killer));
            InterlockedIncrement(&g_hpCapMe);
        }
        else
        {
            if (!g_isHost || !g_capOn || c == g_partnerChr || ChrClass(c) <= 0)
                return; // Only the host's NPCs, never a player or the partner's body
            r.kind = HK_NPC;
            r.max = ChrMaxHealth(c);
            memcpy(&r.id64, reinterpret_cast<const void*>(c + OFF_CHR_LEVELHANDLE), 8);
            r.killer = HpKillerToWire(reinterpret_cast<uintptr_t>(killer));
            InterlockedIncrement(&g_hpCapNpc);
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_hpFaults);
        return;
    }
    HpOutPut(r);
}
// The partner's body is never killed by this machine's game: it dies only when its player does (HpApplyHer,
// HerDeathStep). An instant kill, and the lethal end of a grab by the Alien or an android (AT 79, AT 71), call
// Character::Kill, VA 0x7D0C10 __thiscall(chr, Character* killer) ret 4: the whole health as lethal damage. That call
// is dropped for the body, and the grab's "dead now" (VA 0x79A3C0) then finds no death data.
#define RVA_CHR_KILL 0x3D0C10
typedef void(__fastcall* tChrKill)(void* chr, void* edx, void* killer);
static tChrKill oChrKill = nullptr;
static volatile long g_hpKillBlocked = 0;
static void __fastcall hChrKill(void* chr, void* edx, void* killer)
{
    if (g_hpOn && chr && reinterpret_cast<uintptr_t>(chr) == g_partnerChr)
    {
        InterlockedIncrement(&g_hpKillBlocked);
        return;
    }
    oChrKill(chr, edx, killer);
}
static int InstallHealthHook(GameBase base) // Returns bits: 1 SetHealth, 2 Character::Kill
{
    static const unsigned char p[] = {0x56, 0x8B, 0xF1, 0x0F, 0xB7, 0x46, 0x1C,
        0x66}; // push esi; mov esi,ecx; movzx eax,word [esi+0x1C]; (test ax,ax)
    static const unsigned char pk[] = {0x51, 0x56, 0x8B, 0xF1, 0x8B, 0x4E, 0x64,
        0x80}; // push ecx; push esi; mov esi,ecx; mov ecx,[esi+0x64]; cmp byte [ecx+0x1F],0
    HpOutInit();
    int r = 0;
    const uintptr_t t = base + RVA_SET_HEALTH, k = base + RVA_CHR_KILL;
    if (BytesAt(t, p, 8) &&
        MH_CreateHook(reinterpret_cast<LPVOID>(t), reinterpret_cast<LPVOID>(&hSetHealth),
            reinterpret_cast<LPVOID*>(&oSetHealth)) == MH_OK &&
        MH_EnableHook(reinterpret_cast<LPVOID>(t)) == MH_OK)
        r |= 1;
    if ((r & 1) && BytesAt(k, pk, 8) &&
        MH_CreateHook(reinterpret_cast<LPVOID>(k), reinterpret_cast<LPVOID>(&hChrKill),
            reinterpret_cast<LPVOID*>(&oChrKill)) == MH_OK &&
        MH_EnableHook(reinterpret_cast<LPVOID>(k)) == MH_OK)
        r |= 2;
    g_hpHooked = r;
    return r;
}

// ---- the main loop: sending and receiving ----
static void HealthSend()
{
    for (int guard = 0; guard < 8; guard++)
    {
        HpMsg m;
        memset(&m, 0, sizeof(m));
        NetHeader(m.h, NK_HEALTH);
        while (m.n < 16)
        {
            HpSlot& s = g_hpOut[g_hpOutTail & 127];
            if (s.seq - (g_hpOutTail + 1) != 0) break;
            MemoryBarrier();
            m.r[m.n++] = s.r;
            MemoryBarrier();
            s.seq = g_hpOutTail + 128;
            g_hpOutTail++;
        }
        if (!m.n) return;
        const int len = (int)(sizeof(NetHdr) + 4 + m.n * sizeof(HpRec));
        if (cooplink::Ready() && cooplink::SendReliable(&m, len))
        {
            InterlockedIncrement(&g_hpSentPkt);
            InterlockedExchangeAdd(&g_hpSent, m.n);
        }
    }
}
struct HpIn
{
    HpRec r;
    long lv;
    DWORD recvMs, firstDueMs;
};
static HpIn g_hpIn[128];
static volatile long g_hpInHead = 0;
static long g_hpInTail = 0; // From the main loop to the engine thread
static HpIn g_hpPend[48];
static int g_hpPendN = 0; // The engine thread: waiting for their moment
static void HealthOnPacket(const unsigned char* p, int n) // The main loop
{
    if (!g_hpOn || n < (int)(sizeof(NetHdr) + 4)) return;
    HpMsg m;
    memset(&m, 0, sizeof(m));
    memcpy(&m, p, n < (int)sizeof(m) ? n : (int)sizeof(m));
    const int k = m.n > 16 ? 16 : m.n;
    if (n < (int)(sizeof(NetHdr) + 4 + k * sizeof(HpRec))) return;
    for (int i = 0; i < k; i++)
    {
        InterlockedIncrement(&g_hpRecv);
        const long h = g_hpInHead;
        if (h - g_hpInTail >= 128)
        {
            InterlockedIncrement(&g_hpFull);
            continue;
        }
        HpIn& e = g_hpIn[h & 127];
        e.r = m.r[i];
        e.lv = WorldVer();
        e.recvMs = GetTickCount();
        e.firstDueMs = 0;
        MemoryBarrier();
        g_hpInHead = h + 1;
    }
}

// ---- the engine thread (EngineTick): on the copies at their moment, and on the partner's body ----
static volatile long g_hpHerWaited = 0, g_hpHerFell = 0;
static volatile uintptr_t g_hpFaultAt = 0; // The address of the first fault in the game (an RVA), for the statistics
static int HpFault(const EXCEPTION_POINTERS* ep)
{
    if (!g_hpFaultAt && ep && ep->ExceptionRecord)
        g_hpFaultAt = reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress) - g_base;
    InterlockedIncrement(&g_hpFaults);
    return EXCEPTION_EXECUTE_HANDLER;
}
static volatile long g_herDieWant = 0;
static volatile uintptr_t g_herDieKiller = 0; // Her death waits here for RcPartner (her controller's slot 4)
static bool HerInHiding(); // doors.h: she is in a locker or a trolley, or just out of it
// The body her death is meant for. It can wait 14 s for the Alien's kill to play, and a partner who left and came back
// meanwhile has a new body.
static volatile long g_herDieGen = 0;
static void HpSet(uintptr_t chr, uint16_t hp, uintptr_t killer)
{
    t_hpApply = 1;
    __try
    {
        reinterpret_cast<tSetHealth>(
            oSetHealth ? reinterpret_cast<void*>(oSetHealth) : reinterpret_cast<void*>(g_base + RVA_SET_HEALTH))(
            reinterpret_cast<void*>(chr + OFF_CHR_HC), nullptr, hp, reinterpret_cast<void*>(killer));
    }
    __except (HpFault(GetExceptionInformation()))
    {
    }
    t_hpApply = 0;
}
// Whether an action is the host's own death of that character, or ends in it: the plain deaths (13, 14), and with
// relay_melee also the ragdoll (15), a melee kill (52), the deaths by a facehugger and an EMP (63, 64), and the end of
// a grab (70) if this character is its victim (act+0x78) and died in it (act+0x79). The attacker's stagger is of the
// same type.
static bool HpDeathType(uintptr_t act, uint8_t t)
{
    if (t == 13 || t == 14) return true;
    if (!MeleeOn()) return false;
    uint8_t v[2] = {0, 0};
    return t == 15 || t == 52 || t == 63 || t == 64 || (t == 70 && SafeCopy(act + 0x78, v, 2) && v[0] && v[1]);
}
static bool HpApplyNpc(HpIn& e, DWORD now) // True: done
{
    if (g_isHost || !g_copiesOn) return true;
    double due = 0.0, tn = 0.0;
    const bool moment = BodyMoment(e.r.ms, &due, &tn);
    if (moment && tn < due && due - tn < 2.0) return false; // Not its moment of the playback yet
    if (moment && tn - due > 5.0)
    {
        InterlockedIncrement(&g_hpStale);
        return true;
    } // 5 s behind the playback: from the host's level before a reload
    const int i = CopyByHandle(e.r.id64);
    const uintptr_t chr = i >= 0 && i < COPY_NPCS && g_rc[i].state == 1 ? g_copy[i].chr : 0;
    if (!chr)
    {
        InterlockedIncrement(&g_hpNpcNoCopy);
        return true;
    }
    if (ChrDead(chr) || !ChrHealth(chr)) return true; // Already dead here
    if (e.r.hp == 0)
    { // Its death: once the copy plays the host's death action, or after 1.5 s
        if (!e.firstDueMs) e.firstDueMs = now | 1;
        uint8_t aty = 0;
        uintptr_t act = 0;
        if (SafeRead(chr + OFF_CHR_ACTION, &act) && act) SafeCopy(act + 0x1A, &aty, 1);
        const bool dies = HpDeathType(act, aty);
        if (!dies && MsAge(e.firstDueMs, now) < 1500) return false;
        if (!dies) InterlockedIncrement(&g_hpNpcKillWaited);
        HpSet(chr, 0, HpKillerFromWire(e.r.killer));
        InterlockedIncrement(&g_hpNpcKilled);
        return true;
    }
    HpSet(chr, e.r.hp, HpKillerFromWire(e.r.killer));
    InterlockedIncrement(&g_hpNpcSet);
    return true;
}
static bool HpApplyHer(const HpIn& e, DWORD now) // True: done
{
    const uintptr_t her = g_partnerChr;
    if (!her || ChrDead(her) || !ChrHealth(her)) return true;
    if (e.r.hp == 0)
    {
        // The partner's death waits up to 3 s for their own status to say that they are dead, because a death from
        // before a reload would kill their new body at once. RcPartner, in her controller's slot 4, then carries it
        // out.
        if (!g_partner.dead)
        {
            if (MsAge(e.recvMs, now) < 3000) return false;
            InterlockedIncrement(&g_hpStale);
            return true;
        }
        g_herDieKiller = HpKillerFromWire(e.r.killer);
        g_herDieGen = g_copy[COPY_PARTNER].gen;
        InterlockedExchange(&g_herDieWant, 1);
        return true;
    }
    const uint16_t mine = ChrMaxHealth(her);
    uint32_t v = e.r.hp;
    if (e.r.max && mine)
    {
        v = (uint32_t)((double)e.r.hp * (double)mine / (double)e.r.max + 0.5);
        if (!v) v = 1;
        if (v > mine) v = mine;
    }
    HpSet(her, (uint16_t)v, HpKillerFromWire(e.r.killer));
    InterlockedIncrement(&g_hpHerSet);
    return true;
}
static void HealthTick() // The engine thread, on both machines
{
    const DWORD now = GetTickCount();
    while (g_hpInTail != g_hpInHead)
    {
        const HpIn e = g_hpIn[g_hpInTail & 127];
        MemoryBarrier();
        g_hpInTail++;
        if (e.lv != WorldVer())
        {
            InterlockedIncrement(&g_hpStale);
            continue;
        }
        if (e.r.kind == HK_PLAYER && e.r.hp)
        {
            HpApplyHer(e, now);
            continue;
        }
        if ((e.r.kind == HK_NPC || e.r.kind == HK_PLAYER) && g_hpPendN < 48) g_hpPend[g_hpPendN++] = e;
    }
    for (int k = 0; k < g_hpPendN;)
    {
        HpIn& e = g_hpPend[k];
        const bool done = e.lv != WorldVer() || MsAge(e.recvMs, now) > 10000 ||
                          (e.r.kind == HK_PLAYER ? HpApplyHer(e, now) : HpApplyNpc(e, now));
        if (done)
        {
            memmove(&g_hpPend[k], &g_hpPend[k + 1], (size_t)(g_hpPendN - k - 1) * sizeof(HpIn));
            g_hpPendN--;
        } // Keeps their order
        else
            k++;
    }
    // A health is sent only when it changes, so a death from before this player joined, or from before the character
    // was a copy, never arrives. The body stream says who is dead on the host: after 2 s of that the copy dies here
    // too.
    static DWORD s_deadMs[COPY_MAX];
    static long s_deadGen[COPY_MAX];
    if (g_hpOn && !g_isHost && g_copiesOn)
        for (int i = 0; i < COPY_NPCS; i++)
        {
            const uintptr_t chr = g_copy[i].chr;
            if (!chr)
            {
                s_deadMs[i] = 0;
                continue;
            }
            BodyNow bn;
            if (g_rc[i].state != 1 || !BodyNowRead(i, &bn) || bn.gen != g_copy[i].gen || !(bn.s.flags & BF_DEAD) ||
                ChrDead(chr) || !ChrHealth(chr))
            {
                s_deadMs[i] = 0;
                continue;
            }
            if (!s_deadMs[i] || s_deadGen[i] != bn.gen)
            {
                s_deadMs[i] = now | 1;
                s_deadGen[i] = bn.gen;
            }
            else if (MsAge(s_deadMs[i], now) > 2000)
            {
                s_deadMs[i] = 0;
                HpSet(chr, 0, 0);
                InterlockedIncrement(&g_hpNpcFound);
            }
        }
}
// ---- the death of the partner's body ----
// It runs in slot 4 of her controller (RcPartner in partner.h calls HerDeathStep first): the death's action, then
// SetHealth.
// In the hands of the Alien or an android, their grab shows her death instead. The news of it arrives before the grab
// does, because the playback runs 0.15 s or more behind and the Alien's grab kills at its very start. If she died at
// once, the Alien would find no victim and stand beside a body that stopped in its step. So her death waits for her
// half of the grab to begin (at most 2.5 s, while the partner's own action says that they are in one), and then for the
// kill to let go of her (AT 79: +0xD8, "Start_Death", 0.3 s before the end of the clip; at most 14 s, the longest clip
// takes 11.2 s).
//
// A death in nobody's hands: she falls as a ragdoll (AT 15), because the engine's plain death (AT 14) would leave her
// standing in her pose. True: she does.
static bool HerFalls(uintptr_t chr, uintptr_t act)
{
    if (HerInHiding()) return false; // In a locker or a trolley she keeps the pose of the kill
    const uintptr_t wm = *reinterpret_cast<const uintptr_t*>(g_base + RVA_AMMO_ROWS),
                    rows = wm ? *reinterpret_cast<const uintptr_t*>(wm + 0x20C) : 0;
    if (!MeleeOn() || !g_se[SE_RAW15].ok || !g_se[SE_LISTENER].ok || !rows ||
        !*reinterpret_cast<const uintptr_t*>(rows))
        return false; // The start of AT 15 reads ammo row 0
    __declspec(align(16)) float dir[4] = {0, 0, 0, 0};
    const float* const p = reinterpret_cast<const float*>(chr + OFF_CHR_POS);
    __declspec(align(16)) float from[4] = {p[0], p[1], p[2], 0}; // The game reads both vectors with aligned loads
    if (g_herDieKiller)
    {
        const float* const k = reinterpret_cast<const float*>(g_herDieKiller + OFF_CHR_POS);
        memcpy(from, k, 12);
        const float dx = p[0] - k[0], dz = p[2] - k[2], l = sqrtf(dx * dx + dz * dz);
        if (l > 0.05f)
        {
            dir[0] = dx / l;
            dir[2] = dz / l;
        }
    }
    OwnPrologue(act);
    reinterpret_cast<void(__fastcall*)(void*, void*, const float*, uint32_t, uint32_t, const float*)>(
        g_base + g_se[SE_RAW15].rva)(reinterpret_cast<void*>(act), nullptr, from, 0, 0xFFFF, dir);
    *reinterpret_cast<uint32_t*>(act + 0x64) = 0; // Without the push of a blow
    Vcall(act, 0x60 / 4);
    InterlockedIncrement(&g_hpHerFell);
    return *reinterpret_cast<const uint8_t*>(act + 0x1A) == 15;
}
static bool HerDeathWaits(uintptr_t chr, uintptr_t act, uint8_t at, long age)
{
    if (!MeleeOn() || !act) return false;
    if (at == 79 && !(*reinterpret_cast<const uint8_t*>(act + 8) & 4))
        return !*reinterpret_cast<const uint8_t*>(act + 0xD8) && age < 14000 && HerHeld(chr, act, at);
    const int there = g_pTypeNow;
    return at != 70 && at != 71 && at != 79 && (there == 70 || there == 71 || there == 79) && age < 2500;
}
static bool HerDeathStep(uintptr_t chr, uintptr_t act) // True: she is dead here and is left alone from then on
{
    if (ChrDead(chr))
    {
        if (g_herDead != chr)
        {
            g_herDeadHid = HerInHiding();
            InterlockedIncrement(&g_herDeaths);
            g_herDead = chr;
        }
        return true;
    } // g_herDead is for HerCorpseVel (partner.h)
    static DWORD s_want = 0;
    if (g_herDieWant && g_herDieGen != g_copy[COPY_PARTNER].gen) InterlockedExchange(&g_herDieWant, 0);
    if (!g_herDieWant)
    {
        s_want = 0;
        return false;
    }
    const DWORD now = GetTickCount();
    if (!s_want) s_want = now | 1;
    if (HerDeathWaits(chr, act, act ? *reinterpret_cast<const uint8_t*>(act + 0x1A) : 0, MsAge(s_want, now)))
        return false;
    if (MsAge(s_want, now) > 200) InterlockedIncrement(&g_hpHerWaited);
    s_want = 0;
    InterlockedExchange(&g_herDieWant, 0);
    const uint8_t at = act ? *reinterpret_cast<const uint8_t*>(act + 0x1A) : 0;
    // In the hands of an android or the Alien, or dying in an android's: that action shows her death itself (act+0x79
    // of AT 70: this one died)
    const bool held =
        MeleeOn() && ((at == 71 && PairHas(chr)) ||
                         (at == 79 && (*reinterpret_cast<const uint8_t*>(act + 0xD8) || HerHeld(chr, act, at))) ||
                         (at == 70 && *reinterpret_cast<const uint8_t*>(act + 0x79)));
    if (act && !held)
    {
        t_rcSelf = 1;
        __try
        {
            if (!HerFalls(chr, act) && g_se[SE_14].ok)
                reinterpret_cast<tThisU>(g_base + g_se[SE_14].rva)(reinterpret_cast<void*>(act), nullptr, 0);
        }
        __except (HpFault(GetExceptionInformation()))
        {
        }
        t_rcSelf = 0;
    }
    HpSet(chr, 0, g_herDieKiller);
    InterlockedIncrement(&g_hpHerKilled);
    g_herTakenMs = 0;
    return ChrDead(chr);
}
// ---- an android's grab of the partner's body, on the host ----
// The main thread: the client says that the partner died in this android's grab. Called before that end is posted, so
// that her half of the grab (AT 71) finds her health at 0 and shows the death.
static void HerDiesInGrab(uintptr_t joe)
{
    const uintptr_t her = g_partnerChr;
    uintptr_t act = 0;
    uint8_t t = 0;
    if (!her || ChrDead(her) || !SafeRead(her + OFF_CHR_ACTION, &act) || !act || !SafeCopy(act + 0x1A, &t, 1) ||
        t != 71)
        return;
    HpSet(her, 0, joe);
    InterlockedIncrement(&g_hpHerKilled);
}
// A guard: if she is held here while her player isn't held on their machine (by the action in their stream, for 2 s),
// or if the grab lasts 30 s, she breaks free, as if their machine had said so (asked at most every 2 s). Without it a
// lost packet would leave the host's android strangling her for good.
static void GrabGuardTick() // The engine thread (EngineTick), on the host
{
    static DWORD s_on = 0, s_off = 0, s_ask = 0;
    const DWORD now = GetTickCount();
    const uintptr_t her = g_partnerChr;
    bool in = false;
    uint64_t joe = 0;
    if (g_isHost && MeleeOn() && her && g_busReady && g_busMode >= 2)
    {
        __try
        {
            const uintptr_t act = ChrDead(her) ? 0 : *reinterpret_cast<const uintptr_t*>(her + OFF_CHR_ACTION);
            if (act && *reinterpret_cast<const uint8_t*>(act + 0x1A) == 71 &&
                !(*reinterpret_cast<const uint8_t*>(act + 8) & 4))
            {
                memcpy(&joe, reinterpret_cast<const void*>(act + 0xA8), 8);
                in = joe != 0;
            }
        } // AT 71's start block is at act+0x90, the attacker's handle at its +0x18
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            in = false;
        }
    }
    if (!in)
    {
        s_on = 0;
        s_off = 0;
        return;
    }
    if (!s_on) s_on = now | 1;
    static BodyNow bn;
    const bool theirs = BodyNowRead(COPY_PARTNER, &bn) && (bn.s.type == 71 || bn.s.type == 70);
    if (theirs)
        s_off = 0;
    else if (!s_off)
        s_off = now | 1;
    if (!(s_off && MsAge(s_off, now) > 2000) && MsAge(s_on, now) < 30000) return;
    if (s_ask && MsAge(s_ask, now) < 2000) return;
    s_ask = now | 1;
    const uint16_t id = g_bkReq[BK_GRABEND];
    if (!id || !oReqPost) return;
    uint8_t w[0x24];
    memset(w, 0, sizeof(w));
    BusSetH(w, 0, joe);
    BusSetH(w, 8, kPartnerHandle);
    w[0x10] = 1;
    oReqPost(id, w, sizeof(w));
    InterlockedIncrement(&g_grabGuard);
}
static void HealthStatsLine() // Part of the statistics that are logged every 30 s
{
    if (g_joeStrikes | g_joeGrabs | g_grabFailed | g_rcReactPlayed | g_rcReactFaults | g_grabFreed | g_grabDied |
        g_grabGuard | g_grabToldHost | g_herFlinches | g_herHalfCut)
        printf(
            "[grab] the androids here: strikes played %ld, grabs %ld (%ld of you), couldn't start %ld, breaks made here first %ld, \"it's over\" sent to the host %ld | from the partner: broke free %ld, died %ld, the guard's own %ld | pair halves played %ld (a grab's victim %ld, the Alien's %ld, ends %ld + %ld), her flinches %ld, halves of hers let go %ld, faults %ld\n",
            (long)g_joeStrikes, (long)g_joeGrabs, (long)g_joeGrabsMine, (long)g_grabFailed, (long)g_grabAdopted,
            (long)g_grabToldHost, (long)g_grabFreed, (long)g_grabDied, (long)g_grabGuard, (long)g_rcReactPlayed,
            (long)g_rcReact[0x18], (long)g_rcReact[0x17], (long)g_rcReact[2], (long)g_rcReact[3], (long)g_herFlinches,
            (long)g_herHalfCut, (long)g_rcReactFaults);
    if (g_grabStarts | g_grabNoVictim | g_hpKillBlocked) // The Alien's grabs, and kills of the partner's body blocked
        printf(
            "[grab] the host's Alien's grabs here: %ld started (%ld on your own player; %ld took someone else), %ld with no victim here, host changes held during your grab %ld | kills of her body blocked %ld\n",
            (long)g_grabStarts, (long)g_grabLocal, (long)g_grabTook, (long)g_grabNoVictim, (long)g_grabHeld,
            (long)g_hpKillBlocked);
    if (!(g_hpCapNpc | g_hpCapMe | g_hpRecv | g_hpNpcFound)) return;
    printf(
        "[health] %s: changes sent %ld (%s %ld, your player's %ld) in %ld packets | received %ld: %s %ld, killed %ld (%ld without the host's death action in 1.5 s), no copy %ld, found dead there %ld | her body: set %ld, killed %ld (waited for the grab that did it %ld, fell %ld) | stale %ld, ring full %ld, faults %ld (the first at +0x%X)\n",
        g_isHost ? "host" : "client", (long)g_hpSent, g_isHost ? "your NPCs'" : "-", (long)g_hpCapNpc, (long)g_hpCapMe,
        (long)g_hpSentPkt, (long)g_hpRecv, g_isHost ? "-" : "the host's NPCs set on their copies", (long)g_hpNpcSet,
        (long)g_hpNpcKilled, (long)g_hpNpcKillWaited, (long)g_hpNpcNoCopy, (long)g_hpNpcFound, (long)g_hpHerSet,
        (long)g_hpHerKilled, (long)g_hpHerWaited, (long)g_hpHerFell, (long)g_hpStale, (long)g_hpFull, (long)g_hpFaults,
        (unsigned)g_hpFaultAt);
}
