#pragma once
// What this edition of the mod sends to its developers: nothing.
//
// There are two editions, built from two branches: "main" (this one) and "telemetry". There, this file sends the mod's
// log, if the player said yes when installing it. Everything else is the same in both, and the two play together.
#include "core/base.h"

#define COOP_EDITION ""

namespace telemetry
{
static void Start(const wchar_t*, const char*) {}
} // namespace telemetry
