#pragma once
// The one way to the other player, for every module. There are two carriers behind it:
// - the cloud (the default): Cloudflare's relay and the mod's own server (cloud_room.h). It works with any copy of the
//   game, needs no Steam, and neither player learns the other's address.
// - Steam's P2P to the partner in the Steam lobby (net_steam.h), with coop_link = steam in coop.ini.
//
// Only the main loop's thread calls these functions, except HasPeer, which any thread may call.
#include "net/net_steam.h"
#include "net/cloud_room.h"

namespace cooplink
{
static bool g_cloud = true; // From coop.ini's coop_link. Set once, before the main loop runs.
static bool g_cloudUp = false; // The cloud link's threads are running
static volatile bool g_linked = false; // Cloud: something is heard from the other player. Pump refreshes it.

static bool OpenCloud(const char* server, const wchar_t* roomFile)
{
    char b[16];
    sprintf_s(b, "%u", (unsigned)COOP_BUILD);
    g_cloud = true;
    g_cloudUp = coopcloud::Start(server, b, roomFile);
    return g_cloudUp;
}
static bool Ready()
{
    return g_cloud ? g_cloudUp : coopsteam::g_ok;
} // There is a carrier, so lobbies can be made
static bool HasPeer()
{
    return g_cloud ? g_linked : coopsteam::g_peerSet;
} // There is someone to send to. g_partner says whether they answer.
static bool SendNow(const void* p, int n)
{
    return g_cloud ? coopcloud::Send(p, n) : coopsteam::SendNow(p, n);
} // Sent at once or not at all, up to 1200 bytes
static bool SendReliable(const void* p, int n)
{
    return g_cloud ? coopcloud::SendReliable(p, n) : coopsteam::SendReliable(p, n);
} // Arrives, and in order
static int Recv(void* buf, int max)
{
    return g_cloud ? coopcloud::Recv(buf, max) : coopsteam::Recv(buf, max);
}
static void Pump() // In every pass of the main loop
{
    if (g_cloud)
        g_linked = coopcloud::Linked();
    else if (coopsteam::g_ok)
        coopsteam::Pump();
}
} // namespace cooplink
