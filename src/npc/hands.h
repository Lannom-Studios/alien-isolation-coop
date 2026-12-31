#pragma once
// The hands, the stance and the head of the host's NPCs, shown by their copies on the client.
//
// The records of chars.h don't say what is in a hand, whether the weapon is raised or which animation contexts are set
// (VA 0x7E04F0 sends the infrequent data only when the alliance, the weapon slot or the state bits change). So the body
// stream carries these things as they are (the BF_HANDS block of body.h), and each copy is brought to them at the
// playback's moment:
// - the hands (category 3 of the secondary actions) with the engine's own calls, in the order its NPC code makes them;
// - the raised weapon, set right after the copy's own inventory update, which recomputes it in every frame;
// - the animation contexts: layers 0 (crouched, injured) and 1 (aware) are set, layer 2 (the weapon) follows the draws;
// - the automatic secondary actions (noises, head, the Alien's tail): the engine's dispatcher is told which to pick.
// The host also counts each NPC's teleports, in every sample, so the client never blends across one and puts its copy
// there at once.
#include "npc/body.h"

#define RVA_SEC_HOLSTER 0x254E60 // VA 0x654E60 __thiscall(sec, holsterCurrent, cur, 1, draw, target, 1, 0, 1) ret 0x20
#define RVA_SEC_AIM 0x270AF0 // VA 0x670AF0 __thiscall(sec, bool fromHeld) ret 4
#define RVA_SEC_GUNHELD 0x269BD0 // VA 0x669BD0 __thiscall(sec, u32) ret 4
#define RVA_SEC_RELOAD 0x254DD0 // VA 0x654DD0 __fastcall(sec)
#define RVA_SEC_IDLE 0x254B70 // VA 0x654B70 __fastcall(sec)
#define RVA_SEC_SETDEF 0x248B40 // VA 0x648B40 __thiscall(set, cat, type) ret 8: set+0x30+cat*4
#define RVA_SEC_SETCHOOSE 0x248B50 // VA 0x648B50 __thiscall(set, cat, fn, arg) ret 0xC: set+0x48+cat*4, +0x60+cat*4
#define RVA_CTX_PUSH 0x3E0400 // VA 0x7E0400 __cdecl(Character*, u32 hash, u32 layer)
#define RVA_CTX_POP 0x3E0460 // VA 0x7E0460 __cdecl(Character*, u32 hash, u32 layer)
#define RVA_CTX_SETPUSH 0x62DC20 // VA 0xA2DC20, the context set's own push
#define RVA_CTX_SETPOP 0x636F30 // VA 0xA36F30, its own pop; only the calls to these two tell the two above apart
#define RVA_INV_UPDATE 0x3CCFB0 // VA 0x7CCFB0 __thiscall(inv): the inventory update (hooked, for the client)
#define RVA_INV_ITEM 0x374A10 // VA 0x774A10 __thiscall(inv, slot) ret 4: the item in a slot, or 0
// VA 0x7E04C0 NetChar vt[8] __thiscall(nc, const float* pos, float, u8 discontinuous) ret 0xC (hooked, for the host)
#define RVA_NC_MOVED 0x3E04C0
// The inventory: +0x50 the aim point, +0x150C the current slot, +0x1510 in the hand, +0x1528 its owner.
#define OFF_CHR_INV 0x1100
#define OFF_CHR_RAISED 0x2D7
#define OFF_CHR_WANTCROUCH 0x3E3A // the crouch the LOCOSTATE pass (VA 0x7D2AD0) is to apply (u8; applied at +0x3E46)
#define OFF_CHR_WANTINJURY 0x3E3C // the injury level it is to apply, 0 to 3 (u8; applied at +0x3E48)
enum : uint32_t
{
    CTX_NONE = 0xADA7AFDBu,
    CTX_CROUCHED = 0xF537610Au,
    CTX_AWARE = 0x2C733C69u,
    CTX_INJ1 = 0xD5E62888u,
    CTX_INJ2 = 0xD8E62D41u,
    CTX_INJ3 = 0xD7E62BAEu
};
typedef void(__fastcall* tSecHolster)(void* sec, void* edx, uint32_t holsterCur, uint32_t cur, uint32_t a3,
    uint32_t draw, uint32_t target, uint32_t a6, uint32_t a7, uint32_t a8);
typedef void(__fastcall* tSecU)(void* sec, void* edx, uint32_t a);
typedef void(__fastcall* tSecSetDef)(void* set, void* edx, uint32_t cat, uint32_t type);
typedef void(__fastcall* tSecSetChoose)(void* set, void* edx, uint32_t cat, uint32_t fn, uint32_t arg);
typedef void(__cdecl* tCtxSet)(uintptr_t chr, uint32_t hash, uint32_t layer);
// The engine's calls are as disassembled. Each part runs only if its own are.
static bool g_handsOk = false, g_ctxOk = false, g_holdOk = false;
// coop.ini relay_hands on the client: 0 = a copy's hands, stance and head are its own.
static volatile bool g_handsOn = true;
// The partner's body goes through HandsApply and HandsDispatch too. Set by props.h: how much of what it holds this
// machine draws, the slots it has needed so far, and the slots whose item is in its inventory.
static volatile int g_propLevel = 0;
static volatile long g_propWant = 0, g_propReady = 0;
static inline bool HandsAimFamily(unsigned t)
{
    return t == 0xB || t == 4 || t == 5 || t == 6;
} // aim, recoil, charge, reload
static inline bool HandsInSwitch(unsigned t) // the types the dispatcher can start (it makes anything else an idle)
{
    return t == 1 || t == 2 || t == 3 || t == 0x0D || t == 0x0E || (t >= 0x0F && t <= 0x16) || t == 0x1B || t == 0x1F ||
           t == 0x22;
}

// ---- the host ----
static volatile long g_hsHandsSent = 0, g_hsTeleports = 0, g_hsTpMissed = 0;
// The NPCs' teleports, from NetChar's move notice (any thread) to the sampler (the engine thread): a ring of published
// slots.
struct TpSlot
{
    volatile long seq;
    uintptr_t chr;
};
static TpSlot g_tpRing[32];
static volatile long g_tpHead = 0;
static long g_tpTail = 0;
typedef void(__fastcall* tNcMoved)(void* nc, void* edx, const float* pos, float f, uint32_t disc);
static tNcMoved oNcMoved = nullptr;
// Every move of a character: a test, then at most a slot.
static void __fastcall hNcMoved(void* nc, void* edx, const float* pos, float f, uint32_t disc)
{
    if ((disc & 0xFF) && g_capOn)
    {
        __try
        {
            const uintptr_t chr = *reinterpret_cast<uintptr_t*>(reinterpret_cast<uintptr_t>(nc) + 8);
            const long k = InterlockedIncrement(&g_tpHead) - 1;
            TpSlot& s = g_tpRing[k & 31];
            s.chr = chr;
            MemoryBarrier();
            s.seq = k + 1;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }
    oNcMoved(nc, edx, pos, f, disc);
}
// Each NPC the sampler has seen: its count of teleports, and the hands block last sent. Only on the sampler's thread.
struct NpcMem
{
    uintptr_t chr;
    long pass;
    uint8_t tps, dirty;
    DWORD ms;
    BodyHands last;
};
static NpcMem g_nmem[128];
static NpcMem* NpcMemOf(uintptr_t chr, long pass)
{
    NpcMem* fr = nullptr;
    for (NpcMem& m : g_nmem)
    {
        if (m.chr == chr)
        {
            m.pass = pass;
            return &m;
        }
        if (!fr && (!m.chr || pass - m.pass > 100)) fr = &m;
    }
    if (!fr) return nullptr;
    memset(fr, 0, sizeof(*fr));
    fr->chr = chr;
    fr->pass = pass;
    return fr;
}
static void WevTabBegin();
static void WevTabAdd(uintptr_t chr, uintptr_t inv);
static void WevTabEnd(); // weapons.h: the table of the weapons in their hands
static void HandsSampleEnd()
{
    WevTabEnd();
} // the sampler, after its NPCs
static void HandsSamplePass(long pass) // the sampler, before its NPCs: the teleports since the last pass
{
    WevTabBegin();
    const long head = g_tpHead;
    for (; g_tpTail < head; g_tpTail++)
    {
        const TpSlot& s = g_tpRing[g_tpTail & 31];
        if (s.seq != g_tpTail + 1)
        {
            InterlockedIncrement(&g_hsTpMissed);
            continue;
        } // overwritten since, or still being written
        if (NpcMem* m = NpcMemOf(s.chr, pass))
        {
            m->tps++;
            InterlockedIncrement(&g_hsTeleports);
        }
    }
}
// One NPC's hands, stance and head. Returns true if the block goes into this sample: it has changed, has just changed,
// or was last sent 250 ms ago. Inside the sampler's __try.
static bool HandsSample(uintptr_t chr, long pass, DWORD now, BodyHands* o, uint8_t* tps)
{
    memset(o, 0, sizeof(*o));
    o->hand = 0x0F;
    const uintptr_t inv = *reinterpret_cast<const uintptr_t*>(chr + OFF_CHR_INV);
    if (inv >= 0x10000)
    {
        const uint8_t ih = *reinterpret_cast<const uint8_t*>(inv + 0x1510);
        const uint32_t cur = *reinterpret_cast<const uint32_t*>(inv + 0x150C);
        o->hand = (uint8_t)((cur < 11 ? cur : 10) | (ih ? 0x80 : 0));
        if (ih) WevTabAdd(chr, inv); // the events of its weapon go to its copy (weapons.h)
    }
    auto ty = [&](int cat, int obj) -> uint8_t {
        const uintptr_t a = *reinterpret_cast<const uintptr_t*>(chr + OFF_CHR_SECONDARY + cat * 8 + obj * 4);
        return a >= 0x10000 ? (uint8_t)*reinterpret_cast<const uint16_t*>(a + 0x1E) : 0;
    };
    o->w0 = ty(0, 0);
    o->w2 = ty(2, 0);
    o->w3 = ty(3, 0);
    o->w3b = ty(3, 1);
    if (*reinterpret_cast<const uint8_t*>(chr + OFF_CHR_RAISED)) o->hfl |= HF_RAISED;
    if (inv >= 0x10000 && HandsAimFamily(o->w3))
    {
        const float* a = reinterpret_cast<const float*>(inv + 0x50);
        if (BodyFinite(a, 3, 1e5f))
        {
            memcpy(o->aim, a, 12);
            o->hfl |= HF_AIMPT;
        }
    }
    // A layer's hash is valid while its count isn't 0 (as in CapInfreq).
    const uintptr_t cs = *reinterpret_cast<const uintptr_t*>(chr + OFF_CHR_CONTEXTS);
    if (cs >= 0x10000)
        for (int k = 0; k < 3; k++)
            if (*reinterpret_cast<const uint32_t*>(cs + 0x38 + k * 4))
                o->ctx[k] = *reinterpret_cast<const uint32_t*>(cs + 0x10 + k * 0x10);
    NpcMem* m = NpcMemOf(chr, pass);
    if (!m)
    {
        *tps = 0;
        return true;
    }
    *tps = m->tps;
    // A change goes into three samples in a row. A lost packet, or a set of samples that was never sent, would
    // otherwise hide it for 250 ms.
    if (memcmp(&m->last, o, sizeof(*o)))
    {
        m->last = *o;
        m->dirty = 3;
    }
    if (m->dirty || now - m->ms >= 250)
    {
        if (m->dirty) m->dirty--;
        m->ms = now;
        InterlockedIncrement(&g_hsHandsSent);
        return true;
    }
    return false;
}

// ---- the client: in each copy's apply (Rc4 in copies.h) ----
struct HandsRun
{
    long gen;
    DWORD drawMs, aimMs, layerMs, idleMs, ctxMs;
    uint16_t draws;
    bool reloadDone, logged1, logged2;
    uint8_t raisedWant, ih;
    float aim[3];
}; // ih: only for the partner's body: a weapon is in the hand, plus 1 (0 = not seen yet)
static HandsRun g_hr[COPY_MAX];
// This copy's hands are driven. The inventory update's hook reads it on its own thread.
static volatile bool g_hrDriven[COPY_MAX];
static volatile long g_hdDraws = 0, g_hdHolsters = 0, g_hdAims = 0, g_hdHeld = 0, g_hdNone = 0, g_hdReloads = 0,
                     g_hdUnready = 0, g_hdRaised = 0;
static volatile long g_hdCrouch = 0, g_hdInjury = 0, g_hdAwareOn = 0, g_hdAwareOff = 0, g_hdCtx0Other = 0,
                     g_hdForced[4] = {0, 0, 0, 0}, g_hdAimPts = 0;
static volatile long g_hdHoldFaults = 0;
static inline void SecStop(uintptr_t a)
{
    Vcall(a, 0x34 / 4);
}
// Brings a context layer to the host's (0 = none): a push replaces the current one, pops end it.
static void CtxLayerTo(uintptr_t chr, int layer, uint32_t want)
{
    const uintptr_t set = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_CONTEXTS);
    if (set < 0x10000) return;
    const uint32_t* hp = reinterpret_cast<const uint32_t*>(set + 0x10 + layer * 0x10);
    const uint32_t* cp = reinterpret_cast<const uint32_t*>(set + 0x38 + layer * 4);
    const uint32_t cur = *cp ? *hp : 0;
    if (want == CTX_NONE) want = 0;
    if (want == (cur == CTX_NONE ? 0 : cur)) return;
    if (want)
    {
        reinterpret_cast<tCtxSet>(g_base + RVA_CTX_PUSH)(chr, want, (uint32_t)layer);
        InterlockedIncrement(&g_hdAwareOn);
    }
    else
    {
        for (int k = 0; k < 8 && *cp && *hp == cur; k++)
            reinterpret_cast<tCtxSet>(g_base + RVA_CTX_POP)(chr, cur, (uint32_t)layer);
        InterlockedIncrement(&g_hdAwareOff);
    }
}
// Brings the copy's hands, stance and raised weapon to the host's at this moment of the playback. Returns the aim point
// for its aim, or null.
static const float* HandsApply(RelayCtrl* c, uintptr_t chr, const BodySnap* s)
{
    // The partner's body: its stance and contexts are partner.h's, and it holds only what props.h has given it.
    const bool her = c->idx == COPY_PARTNER;
    if (c->idx < 0 || (c->idx >= COPY_NPCS && !her)) return nullptr;
    HandsRun& R = g_hr[c->idx];
    if (R.gen != c->gen)
    {
        memset(&R, 0, sizeof(R));
        R.gen = c->gen;
    }
    bool driven = false;
    const float* aimOut = nullptr;
    // Dead, here or on the host: the death cleans up the secondary actions itself, so there is nothing to draw, aim or
    // crouch.
    const bool dead = s && ((s->flags & BF_DEAD) || *reinterpret_cast<const uint32_t*>(chr + 0x320 + 0xC) == 4);
    if ((her ? g_propLevel >= 2 && g_propReady != 0 : (bool)g_handsOn) && s && (s->flags & BF_HANDS) && !dead)
    {
        const DWORD now = GetTickCount();
        const GameBase b = g_base;
        // 1. The stance: layer 0, through the copy's own LOCOSTATE pass, which pushes and pops as the game does. When
        // both are crouched, the copy keeps its own crouch level.
        if (!her)
        {
            const uint32_t c0 = s->ctx[0];
            const uint8_t wc = c0 == CTX_CROUCHED ? 1 : 0, wi = c0 == CTX_INJ1   ? 1
                                                                : c0 == CTX_INJ2 ? 2
                                                                : c0 == CTX_INJ3 ? 3
                                                                                 : 0;
            if (c0 && c0 != CTX_NONE && !wc && !wi) InterlockedIncrement(&g_hdCtx0Other);
            uint8_t* pc = reinterpret_cast<uint8_t*>(chr + OFF_CHR_WANTCROUCH);
            uint8_t* pi = reinterpret_cast<uint8_t*>(chr + OFF_CHR_WANTINJURY);
            if ((*pc != 0) != (wc != 0))
            {
                *pc = wc;
                InterlockedIncrement(&g_hdCrouch);
            }
            if (*pi != wi)
            {
                *pi = wi;
                InterlockedIncrement(&g_hdInjury);
            }
            // Layer 1 (aware) directly: nothing else writes it on a copy.
            if (g_ctxOk)
            {
                t_rcSelf = 1;
                CtxLayerTo(chr, 1, s->ctx[1]);
                t_rcSelf = 0;
            }
        }
        // 2. The hands.
        const uint8_t hand = s->hand, w3 = s->w3;
        const unsigned slot = hand & 0x0F;
        const bool wantIn = (hand & 0x80) != 0;
        const uintptr_t inv = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_INV);
        const uintptr_t a3 = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_SECONDARY + 3 * 8);
        if (g_handsOk && slot != 15 && inv >= 0x10000 && a3 >= 0x10000)
        {
            // Not without an inventory, on the host or here: that is the Alien, whose category 3 is its tail
            // (HandsDispatch).
            driven = true;
            R.raisedWant = (s->hfl & HF_RAISED) ? 1 : 0;
            const uint16_t type = *reinterpret_cast<uint16_t*>(a3 + 0x1E);
            const uint8_t fl = *reinterpret_cast<uint8_t*>(a3 + 8);
            const uint8_t inHand = *reinterpret_cast<uint8_t*>(inv + 0x1510);
            const unsigned cur = *reinterpret_cast<uint32_t*>(inv + 0x150C);
            if (her)
            {
                if (R.ih && R.ih != inHand + 1) InterlockedExchange(&c->pRestart, 1);
                R.ih = (uint8_t)(inHand + 1);
            } // restarts its walk or idle, in the weapon's stance
            const bool handOk = wantIn ? (inHand && cur == slot) : !inHand;
            const bool switching = type == 7 && !(fl & 4); // a draw or holster still plays: the engine finishes it
            void* a = reinterpret_cast<void*>(a3);
            t_rcSelf = 1;
            if (!handOk)
            {
                const bool have =
                    !wantIn ||
                    (slot < 11 && (her ? *reinterpret_cast<const uintptr_t*>(inv + slot * 4) != 0
                                       : reinterpret_cast<uintptr_t(__fastcall*)(void*, void*, uint32_t)>(
                                             b + RVA_INV_ITEM)(reinterpret_cast<void*>(inv), nullptr, slot) != 0));
                if (!have)
                {
                    if (!R.logged1)
                    {
                        R.logged1 = true;
                        CevPut(CE_HANDS, c->idx, 1, (uint8_t)hand, (float)cur, (float)inHand, (float)type);
                    }
                } // nothing in that slot here (the partner's are read directly: VA 0x774A10 gives 0 for the tracker)
                else if (!switching)
                {
                    if (fl & 2)
                    { // ready for it: act+8 bit 1, as tested by the engine's draw and holster (VA 0x46B070, 0x6C8C70)
                        if (now - R.drawMs >= 400)
                        {
                            R.drawMs = now;
                            R.draws++;
                            if (wantIn)
                            {
                                reinterpret_cast<tSecHolster>(b + RVA_SEC_HOLSTER)(
                                    a, nullptr, cur != slot ? 1 : 0, cur, 1, 1, slot, 1, 0, 1);
                                InterlockedIncrement(&g_hdDraws);
                            }
                            else
                            {
                                reinterpret_cast<tSecHolster>(b + RVA_SEC_HOLSTER)(
                                    a, nullptr, 1, cur, 1, 0, cur, 1, 0, 1);
                                InterlockedIncrement(&g_hdHolsters);
                            }
                        }
                    }
                    else if (type != 1 && now - R.idleMs >= 300)
                    { // not ready: put down first (as VA 0x43AFB0 does), then the draw
                        R.idleMs = now;
                        SecStop(a3);
                        reinterpret_cast<tThisV>(b + RVA_SEC_IDLE)(a, nullptr);
                        InterlockedIncrement(&g_hdUnready);
                    }
                    if (R.draws >= 12 && !R.logged1)
                    {
                        R.logged1 = true;
                        CevPut(CE_HANDS, c->idx, 3, (uint8_t)hand, (float)cur, (float)inHand, (float)type);
                    }
                }
            }
            else if (!switching)
            {
                R.draws = 0;
                if (w3 != 6) R.reloadDone = false;
                if (inHand && w3 == 6)
                {
                    // The host reloads (from its aim or its held gun). The copy does so once, when it is ready, and a
                    // finished reload waits for the host's to end.
                    if (type != 6 && !R.reloadDone && (fl & 2))
                    {
                        reinterpret_cast<tThisV>(b + RVA_SEC_RELOAD)(a, nullptr);
                        R.reloadDone = true;
                        InterlockedIncrement(&g_hdReloads);
                    }
                }
                else if (inHand && HandsAimFamily(w3))
                { // the host aims or fires: so does the copy
                    if (type == 6)
                    {
                        reinterpret_cast<tSecU>(b + RVA_SEC_AIM)(a, nullptr, 1);
                        InterlockedIncrement(&g_hdAims);
                    } // its reload is over: aims again, from held
                    else if (type != 0xB && (fl & 6) && now - R.aimMs >= 300)
                    {
                        // Ready or finished (the test of the engine's own start, VA 0x43B260). From a draw it aims
                        // "from held".
                        R.aimMs = now;
                        reinterpret_cast<tSecU>(b + RVA_SEC_AIM)(a, nullptr,
                            ((her && slot == 6) || (type == 7 && (*reinterpret_cast<uint8_t*>(a3 + 0x2C) & 0x14)))
                                ? 1
                                : 0); // from held; the tracker (slot 6) too, because its raise has no callback
                        InterlockedIncrement(&g_hdAims);
                    }
                }
                else if (inHand && w3 == 0x1F)
                { // the host's holds its gun (done as in VA 0x43B640)
                    if (type != 0x1F && now - R.layerMs >= 300)
                    {
                        R.layerMs = now;
                        SecStop(a3);
                        reinterpret_cast<tSecU>(b + RVA_SEC_GUNHELD)(a, nullptr, 0);
                        InterlockedIncrement(&g_hdHeld);
                    }
                }
                else if (w3 == 1 && (type == 0x1F || type == 7 || HandsAimFamily(type)))
                { // the host's has put it down (some rigs have no held-gun layer, such as Axel's)
                    if (now - R.layerMs >= 300)
                    {
                        R.layerMs = now;
                        SecStop(a3);
                        reinterpret_cast<tThisV>(b + RVA_SEC_IDLE)(a, nullptr);
                        InterlockedIncrement(&g_hdNone);
                    }
                }
                // Layer 2 (the weapon's context) follows the copy's own draws, because the engine's equip pushes it. A
                // difference that lasts is logged once.
                const uintptr_t cs = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_CONTEXTS);
                if (!her && cs >= 0x10000)
                {
                    const uint32_t mine = *reinterpret_cast<uint32_t*>(cs + 0x38 + 8)
                                              ? *reinterpret_cast<uint32_t*>(cs + 0x10 + 0x20)
                                              : 0;
                    const uint32_t hers = s->ctx[2] == CTX_NONE ? 0 : s->ctx[2];
                    if ((mine == CTX_NONE ? 0 : mine) == hers)
                        R.ctxMs = 0;
                    else if (!R.ctxMs)
                        R.ctxMs = now | 1;
                    else if (MsAge(R.ctxMs, now) > 2000 && !R.logged2)
                    {
                        R.logged2 = true;
                        float fm, fh;
                        memcpy(&fm, &mine, 4);
                        memcpy(&fh, &hers, 4);
                        CevPut(CE_HANDS, c->idx, 2, (uint8_t)hand, fm, fh);
                    }
                }
            }
            t_rcSelf = 0;
            // 3. The aim point: the host's, written where the copy's aim takes it from (its inventory) and returned for
            // the apply's own write.
            const uintptr_t a3now = *reinterpret_cast<uintptr_t*>(chr + OFF_CHR_SECONDARY + 3 * 8);
            if ((s->hfl & HF_AIMPT) && a3now >= 0x10000 && *reinterpret_cast<uint16_t*>(a3now + 0x1E) == 0xB)
            {
                memcpy(reinterpret_cast<void*>(inv + 0x50), s->aim, 12);
                memcpy(R.aim, s->aim, 12);
                aimOut = R.aim;
                InterlockedIncrement(&g_hdAimPts);
            }
        }
    }
    g_hrDriven[c->idx] = driven;
    return aimOut;
}
// Step 6 of Rc4: runs the dispatcher of the copy's secondary actions (VA 0x672940, which nothing else runs for a copy)
// with the host's choices. Around the call a category's chooser is off and its default is the host's type, then both
// are put back. So the noises (DUCK, SEARCH_NOISE), the look-ats and the Alien's tail play where the host's do. The
// hands are held the same way at what HandsApply set, so that no idle follows a finished reload.
static void HandsDispatch(RelayCtrl* c, uintptr_t chr, const BodySnap* s)
{
    const uintptr_t set = chr + OFF_CHR_SECONDARY;
    int n = 0;
    uint8_t cats[3];
    uint32_t fn[3], arg[3], def[3];
    __try
    {
        // The partner's body: only its hands, once props.h drives them, and a look-at. The noises are its own.
        const bool her = c->idx == COPY_PARTNER;
        if (g_holdOk && (her ? g_propLevel >= 1 : g_handsOn && c->idx >= 0 && c->idx < COPY_NPCS) && s &&
            (s->flags & BF_HANDS) && !(s->flags & BF_DEAD))
        {
            static const uint8_t kCats[3] = {0, 2, 3};
            for (uint8_t cat : kCats)
            {
                if (her && (cat == 0 || (cat == 3 && !g_hrDriven[c->idx])))
                    continue; // its look-at is always on, and partner.h gives it its point
                const uintptr_t o0 = *reinterpret_cast<uintptr_t*>(set + cat * 8);
                if (o0 < 0x10000) continue;
                unsigned want;
                if (cat == 3 && g_hrDriven[c->idx])
                    want = *reinterpret_cast<uint16_t*>(o0 + 0x1E); // the hands: what HandsApply set stays
                else
                {
                    want = cat == 0 ? s->w0 : cat == 2 ? (her ? 0x10u : s->w2) : s->w3;
                    if (!HandsInSwitch(want)) continue;
                }
                const uint32_t f0 = *reinterpret_cast<uint32_t*>(set + 0x48 + cat * 4),
                               a0 = *reinterpret_cast<uint32_t*>(set + 0x60 + cat * 4);
                const uint32_t d0 = *reinterpret_cast<uint32_t*>(set + 0x30 + cat * 4);
                cats[n] = cat;
                fn[n] = f0;
                arg[n] = a0;
                def[n] = d0;
                n++; // saved before the first write, because the __finally restores exactly these
                reinterpret_cast<tSecSetChoose>(g_base + RVA_SEC_SETCHOOSE)(
                    reinterpret_cast<void*>(set), nullptr, cat, 0, 0);
                reinterpret_cast<tSecSetDef>(g_base + RVA_SEC_SETDEF)(reinterpret_cast<void*>(set), nullptr, cat, want);
                InterlockedIncrement(&g_hdForced[cat]);
            }
        }
        reinterpret_cast<tThisV>(g_base + g_se[SE_DISPATCH].rva)(reinterpret_cast<void*>(set), nullptr);
    }
    __finally
    { // also after a fault, which the apply's own handler counts
        for (int k = 0; k < n; k++)
        {
            reinterpret_cast<tSecSetChoose>(g_base + RVA_SEC_SETCHOOSE)(
                reinterpret_cast<void*>(set), nullptr, cats[k], fn[k], arg[k]);
            reinterpret_cast<tSecSetDef>(g_base + RVA_SEC_SETDEF)(
                reinterpret_cast<void*>(set), nullptr, cats[k], def[k]);
        }
    }
}
// The raised weapon, chr+0x2D7 (it picks the NPC idle's variant Aimed_Idle). The inventory update recomputes it in
// every frame from the copy's own alertness, even without a brain, so it is set to the host's right after that.
typedef void(__fastcall* tInvUpdate)(void* inv, void* edx);
static tInvUpdate oInvUpdate = nullptr;
// Every character, every frame: one test unless there are copies.
static void __fastcall hInvUpdate(void* inv, void* edx)
{
    oInvUpdate(inv, edx);
    if (!g_copyAny || g_isHost) return;
    __try
    {
        const uintptr_t chr = *reinterpret_cast<uintptr_t*>(reinterpret_cast<uintptr_t>(inv) + 0x1528);
        const int i = CopyIndex(chr);
        if (i >= 0 && i < COPY_NPCS && g_hrDriven[i] && g_rc[i].state == 1 && g_hr[i].gen == g_copy[i].gen)
        {
            uint8_t* f = reinterpret_cast<uint8_t*>(chr + OFF_CHR_RAISED);
            const uint8_t w = g_hr[i].raisedWant;
            if (*f != w)
            {
                *f = w;
                InterlockedIncrement(&g_hdRaised);
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

// ---- the installation ----
// Each function is checked by its first bytes and an anchor further in, never by bytes that relocation changes. Returns
// bits: 1 the inventory update's hook, 2 the move notice's hook.
static int InstallHandsHooks(GameBase base)
{
    static const unsigned char pHol[] = {
        0x56, 0x8B, 0xF1, 0x57, 0x85, 0xF6, 0x74, 0x08}; // push esi; mov esi,ecx; push edi; test esi,esi; je
    static const unsigned char pSeh[] = {0x6A, 0xFF, 0x68}; // push -1; push <SEH handler> (relocated)
    static const unsigned char aAim[] = {
        0xE8, 0xA5, 0xFD, 0xFF, 0xFF, 0x8B, 0x06, 0x8B}; // VA 0x670B36: the raw aim start's call
    static const unsigned char aHeld[] = {
        0xE8, 0xD5, 0xFD, 0xFF, 0xFF, 0x8B, 0x06, 0x8B}; // VA 0x669C16: the raw held-gun start's call
    static const unsigned char pRel[] = {0x53, 0x56, 0x8B, 0xF1, 0x33, 0xDB, 0x3B, 0xF3};
    static const unsigned char pIdle[] = {0x56, 0x8B, 0xF1, 0x85, 0xF6, 0x74, 0x08, 0x8B};
    static const unsigned char pDef[] = {0x8B, 0x44, 0x24, 0x08, 0x8B, 0x54, 0x24, 0x04};
    static const unsigned char aDef[] = {0x89, 0x44, 0x91, 0x30, 0xC2, 0x08, 0x00}; // mov [ecx+edx*4+0x30],eax; ret 8
    static const unsigned char pCho[] = {0x8B, 0x44, 0x24, 0x04, 0x8B, 0x54, 0x24, 0x0C};
    static const unsigned char aCho[] = {
        0x89, 0x54, 0x81, 0x60, 0x8B, 0x54, 0x24, 0x08}; // mov [ecx+eax*4+0x60],edx; mov edx,[esp+8]
    static const unsigned char pCtx[] = {0x83, 0xEC, 0x10, 0x8B, 0x4C, 0x24, 0x1C, 0x8B};
    static const unsigned char pInv[] = {
        0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x83, 0xEC}; // push ebp; mov ebp,esp; and esp,-16; sub esp,..
    static const unsigned char aInv[] = {0x14, 0x53, 0x56, 0x8B, 0xF1, 0x8B, 0x96,
        0x28}; // +8: ..0x14; push ebx; push esi; mov esi,ecx; mov edx,[esi+0x1528]
    static const unsigned char pMov[] = {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x83, 0xEC};
    static const unsigned char aMov[] = {
        0x20, 0x80, 0x7D, 0x10, 0x00, 0x74, 0x0C, 0x8D}; // +8: ..0x20; cmp byte [ebp+0x10],0 (the flag); je; lea
    static const unsigned char pItem[] = {
        0x8B, 0x44, 0x24, 0x04, 0x83, 0x3C, 0x81, 0x00}; // mov eax,[esp+4]; cmp dword [ecx+eax*4],0
    static const unsigned char aItem[] = {
        0x74, 0x0D, 0x8B, 0x0C, 0x81, 0x8B, 0x01, 0x8B}; // je; mov ecx,[ecx+eax*4]; mov eax,[ecx]; mov edx,..
    g_handsOk = BytesAt(base + RVA_SEC_HOLSTER, pHol, 8) && BytesAt(base + RVA_SEC_AIM, pSeh, 3) &&
                BytesAt(base + RVA_SEC_AIM + 0x46, aAim, 8) && BytesAt(base + RVA_SEC_GUNHELD, pSeh, 3) &&
                BytesAt(base + RVA_SEC_GUNHELD + 0x46, aHeld, 8) && BytesAt(base + RVA_SEC_RELOAD, pRel, 8) &&
                BytesAt(base + RVA_SEC_IDLE, pIdle, 8) && BytesAt(base + RVA_INV_ITEM, pItem, 8) &&
                BytesAt(base + RVA_INV_ITEM + 8, aItem, 8) && g_se[SE_DISPATCH].ok;
    g_holdOk = BytesAt(base + RVA_SEC_SETDEF, pDef, 8) && BytesAt(base + RVA_SEC_SETDEF + 8, aDef, 7) &&
               BytesAt(base + RVA_SEC_SETCHOOSE, pCho, 8) && BytesAt(base + RVA_SEC_SETCHOOSE + 8, aCho, 8) &&
               g_se[SE_DISPATCH].ok;
    g_ctxOk = BytesAt(base + RVA_CTX_PUSH, pCtx, 8) && CallsTo(base + RVA_CTX_PUSH + 0x20, base + RVA_CTX_SETPUSH) &&
              BytesAt(base + RVA_CTX_POP, pCtx, 8) && CallsTo(base + RVA_CTX_POP + 0x20, base + RVA_CTX_SETPOP);
    for (TpSlot& s : g_tpRing) s.seq = 0;
    int n = 0;
    const uintptr_t iu = base + RVA_INV_UPDATE, mv = base + RVA_NC_MOVED;
    if (g_handsOk && BytesAt(iu, pInv, 8) && BytesAt(iu + 8, aInv, 8) &&
        MH_CreateHook(reinterpret_cast<LPVOID>(iu), reinterpret_cast<LPVOID>(&hInvUpdate),
            reinterpret_cast<LPVOID*>(&oInvUpdate)) == MH_OK &&
        MH_EnableHook(reinterpret_cast<LPVOID>(iu)) == MH_OK)
        n |= 1;
    if (BytesAt(mv, pMov, 8) && BytesAt(mv + 8, aMov, 8) &&
        MH_CreateHook(reinterpret_cast<LPVOID>(mv), reinterpret_cast<LPVOID>(&hNcMoved),
            reinterpret_cast<LPVOID*>(&oNcMoved)) == MH_OK &&
        MH_EnableHook(reinterpret_cast<LPVOID>(mv)) == MH_OK)
        n |= 2;
    return n;
}
