#pragma once
// Fires an input pin of a level's node, as a link of the level's script does. Engine thread only.
//
// The engine's call_triggers can only fire output pins (FollowFire in follow.h). An input pin goes through the pin
// dispatcher, VA 0x9271C0: __thiscall(entity manager, target handle object, u32* source guid, link node*, context by
// value, double delay, a6), ret 0x1C. It queues the pin for its target with a script context, which build_context makes
// (VA 0x926FF0, flag 0x80000000). The link node has the engine's own layout: {pin, delay, target handle object, next}.
//
// The context is not released here, because the queued event keeps it and gives it back once it has run: build_context
// adds one reference, filling in the event adds another, and the dispatcher drops one. The two handle objects are
// released: the event takes a reference of its own to its target. All of this is done under the engine's script lock,
// and past the mod's own hook on the dispatcher (copies.h), which holds back the script's commands to copies.
#include "world/follow.h"
#include "npc/copies.h"
#include "npc/weapons.h" // RVA_ENTITY_MGR

static volatile long g_pinDelivered = 0, g_pinUnres = 0, g_pinFaults = 0;
static uintptr_t PinMgr()
{
    uintptr_t m = 0;
    SafeRead(g_base + RVA_ENTITY_MGR, &m);
    return m >= 0x10000 ? m : 0;
}
// Engine thread. Returns 1 if the pin was queued, 0 if there is no such entity here, -1 after a fault.
// src is the entity that the context names as the one it is about; 0 stands for the target itself.
static int PinDeliverFor(uint64_t target, uint32_t pin, float delay, uint64_t src)
{
    const uintptr_t mgr = PinMgr();
    if (!mgr || !target) return 0;
    const tPinDispatch disp = oPinDispatch; // Null without the hook, which checked the function's bytes
    if (!disp)
    {
        InterlockedIncrement(&g_pinUnres);
        return 0;
    }
    LPCRITICAL_SECTION cs = reinterpret_cast<LPCRITICAL_SECTION>(g_base + RVA_SCRIPT_LOCK);
    EnterCriticalSection(cs);
    uintptr_t th = 0, sh = 0, ch = 0;
    int rc = 0;
    __try
    {
        const uint64_t t = target, s = src;
        reinterpret_cast<tResolve>(g_base + RVA_RESOLVE)(reinterpret_cast<void*>(mgr), nullptr, &th, &t);
        if (th && s && s != t)
            reinterpret_cast<tResolve>(g_base + RVA_RESOLVE)(reinterpret_cast<void*>(mgr), nullptr, &sh, &s);
        if (th && (sh || !s || s == t))
        {
            struct LinkNode
            {
                uint32_t pin;
                float delay;
                uintptr_t target;
                uintptr_t next;
            } node = {pin, delay, th, 0};
            unsigned int srcGuid = 0;
            reinterpret_cast<tBuildCtx>(g_base + RVA_BUILD_CTX)(
                reinterpret_cast<void*>(mgr), nullptr, &ch, sh ? &sh : &th, 0x80000000u, 0, nullptr);
            if (ch)
            {
                disp(reinterpret_cast<void*>(mgr), nullptr, reinterpret_cast<void*>(th), &srcGuid, &node,
                    reinterpret_cast<void*>(ch), 0.0, nullptr);
                rc = 1;
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        rc = -1;
    }
    __try
    {
        HolderRelease(&sh);
        HolderRelease(&th);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        rc = -1;
    }
    LeaveCriticalSection(cs);
    InterlockedIncrement(rc == 1 ? &g_pinDelivered : rc == 0 ? &g_pinUnres : &g_pinFaults);
    return rc;
}
static int PinDeliver(uint64_t target, uint32_t pin, float delay = 0.0f)
{
    return PinDeliverFor(target, pin, delay, 0);
}
// The native entity of a handle, or 0 if there is none here or it isn't of that type (0: any type). Engine thread. The
// result is borrowed (no reference is taken), since the level keeps the entity.
static uintptr_t NodeOfHandle(uint64_t h, uint32_t type)
{
    const uintptr_t mgr = PinMgr();
    if (!mgr || !h) return 0;
    LPCRITICAL_SECTION cs = reinterpret_cast<LPCRITICAL_SECTION>(g_base + RVA_SCRIPT_LOCK);
    EnterCriticalSection(cs);
    uintptr_t th = 0, node = 0;
    uint32_t t = 0;
    __try
    {
        const uint64_t hh = h;
        reinterpret_cast<tResolve>(g_base + RVA_RESOLVE)(reinterpret_cast<void*>(mgr), nullptr, &th, &hh);
        if (!(th && SafeRead(th + 0xC, &node) && node >= 0x10000 && SafeCopy(node + 0x10, &t, 4) &&
                (!type || t == type)))
            node = 0;
        HolderRelease(&th);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        node = 0;
    }
    LeaveCriticalSection(cs);
    return node;
}
