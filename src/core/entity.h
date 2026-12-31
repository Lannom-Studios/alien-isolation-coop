#pragma once
// The handles of the level's entities: the names that mean the same thing on both machines.
//
// A handle has 8 bytes: the entity's own id and the id of the composite instance it is in. (A character keeps its
// handle at chr+0x54.) The instance id is made from the instance's placement id, with the id of each ancestor folded in
// by the engine's combine function (VA 0x8BF3D0, a 64-bit Wang hash). The same level gives the same handles on both
// machines.
//
// The engine's own functions for this take and drop references on the parents. The ones here only read.
//
// Two kinds of object lead to an entity:
// * a handle object, which the script's calls pass around: +4 the reference count, +0xC the native entity;
// * the native entity: +8 the handle object of its composite instance, +0xC its own id.
#include "core/base.h"

static unsigned CathodeCombine(unsigned cur, unsigned other) // VA 0x8BF3D0. The 64-bit key has cur in its high half
{
    if (!other) return cur;
    if (!cur) return other;
    unsigned long long h = ((unsigned long long)cur << 32) | other;
    h = ~h + (h << 18);
    h = (h ^ (h >> 31)) * 21;
    h = (h ^ (h >> 11)) * 65;
    return (unsigned)(h >> 22) ^ (unsigned)h;
}
static unsigned InstFold(unsigned id, uintptr_t p) // An instance's id: its placement id, each ancestor's folded in
{
    for (int depth = 0; p >= 0x10000; depth++)
    {
        uintptr_t pc = 0, pid = 0;
        if (depth > 40 || !SafeRead(p + 0xC, &pc) || pc < 0x10000 || !SafeRead(pc + 0xC, &pid)) return 0;
        id = CathodeCombine(id, (unsigned)pid);
        p = 0;
        SafeRead(pc + 8, &p);
    }
    return id;
}
static unsigned long long NodeHandle(uintptr_t node) // A native entity's handle: the instance id high, its own id low
{
    uintptr_t own = 0, parent = 0;
    if (node < 0x10000 || !SafeRead(node + 0xC, &own)) return 0;
    SafeRead(node + 8, &parent);
    unsigned inst = 0;
    if (parent >= 0x10000)
    {
        uintptr_t pn = 0, id = 0, p = 0;
        if (!SafeRead(parent + 0xC, &pn) || pn < 0x10000 || !SafeRead(pn + 0xC, &id)) return 0;
        SafeRead(pn + 8, &p);
        if (!(inst = InstFold((unsigned)id, p))) return 0;
    }
    return ((unsigned long long)inst << 32) | (unsigned)own;
}
static unsigned long long HandleObjHandle(uintptr_t obj) // The handle of the entity that a handle object leads to
{
    uintptr_t node = 0;
    if (obj < 0x10000 || !SafeRead(obj + 0xC, &node) || node < 0x10000) return 0;
    return NodeHandle(node);
}
