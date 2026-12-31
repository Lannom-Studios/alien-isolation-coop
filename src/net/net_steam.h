#pragma once
// The co-op link through Steam's P2P networking (coop_link = steam in coop.ini).
//
// The game's steam_api.dll is from 2014. It lacks the exports that the accessors in a newer SDK need
// (SteamInternal_ContextInit, SteamInternal_FindOrCreateUserInterface). If the mod were linked with the SDK's
// steam_api.lib or called one of the inline accessors in its headers, its DLL would fail to load.
//
// So Bind looks up the old exports that steam_api.dll does have (SteamClient, SteamAPI_GetHSteamUser,
// SteamAPI_GetHSteamPipe, SteamAPI_RunCallbacks) and gets the interfaces from ISteamClient::GetISteam...().
// steam_api.dll passes this on to steamclient.dll, which is always up to date and knows the current interface versions.
// The SDK's headers are used only for the interface classes, the structs and the version strings.
//
// ISteamNetworking (SendP2PPacket, ReadP2PPacket, AcceptP2PSessionWithUser) and ISteamMatchmaking connect two players
// by their Steam IDs, without port forwarding or a VPN. Steam connects the two PCs directly where it can (each of them
// then sees the other's address), otherwise over its own relay.
#include "steam/steam_api.h"
#include <cstdio>

namespace coopsteam
{
typedef ISteamClient*(S_CALLTYPE* PFN_Client)();
typedef HSteamUser(S_CALLTYPE* PFN_HUser)();
typedef HSteamPipe(S_CALLTYPE* PFN_HPipe)();
typedef void(S_CALLTYPE* PFN_RunCb)();

inline ISteamUser* g_user = nullptr;
inline ISteamFriends* g_friends = nullptr;
inline ISteamMatchmaking* g_mm = nullptr;
inline ISteamNetworking* g_net = nullptr;
inline ISteamUtils* g_utils = nullptr; // To poll the results of API calls (creating and joining a lobby)
inline PFN_RunCb g_runCb = nullptr;
inline bool g_ok = false;

// Only the game calls SteamAPI_Init. A call from the mod could run at the same time as the game's, which it isn't made
// for, and Steam's crash reporter, which is set up in it, then takes the game down. coop.cpp calls this function once
// the game's call is through.
inline bool Bind()
{
    HMODULE h = GetModuleHandleA("steam_api.dll");
    if (!h)
    {
        printf("[steam] steam_api.dll not loaded in process\n");
        return false;
    }

    auto pClient = (PFN_Client)GetProcAddress(h, "SteamClient");
    auto pHUser = (PFN_HUser)GetProcAddress(h, "SteamAPI_GetHSteamUser");
    auto pHPipe = (PFN_HPipe)GetProcAddress(h, "SteamAPI_GetHSteamPipe");
    g_runCb = (PFN_RunCb)GetProcAddress(h, "SteamAPI_RunCallbacks");
    if (!pClient || !pHUser || !pHPipe)
    {
        printf("[steam] missing old exports (client=%p hu=%p hp=%p)\n", (void*)pClient, (void*)pHUser, (void*)pHPipe);
        return false;
    }

    ISteamClient* client = pClient();
    if (!client)
    {
        printf("[steam] SteamClient() returned null\n");
        return false;
    }

    HSteamUser hu = pHUser();
    HSteamPipe hp = pHPipe();
    {
        char aid[64];
        DWORD al = GetEnvironmentVariableA("SteamAppId", aid, (DWORD)sizeof(aid));
        printf("[steam] diag: SteamAppId=%s hUser=%d hPipe=%d%s\n", al ? aid : "(UNSET!)", (int)hu, (int)hp,
            (hu == 0 || hp == 0) ? "  <- INVALID: game has not bound a Steam user session yet" : "");
    }
    if (!hu || !hp) return false;
    g_user = client->GetISteamUser(hu, hp, STEAMUSER_INTERFACE_VERSION);
    g_friends = client->GetISteamFriends(hu, hp, STEAMFRIENDS_INTERFACE_VERSION);
    g_mm = client->GetISteamMatchmaking(hu, hp, STEAMMATCHMAKING_INTERFACE_VERSION);
    g_net = client->GetISteamNetworking(hu, hp, STEAMNETWORKING_INTERFACE_VERSION);
    g_utils = client->GetISteamUtils(hp, STEAMUTILS_INTERFACE_VERSION);
    g_ok = (g_user && g_friends && g_mm && g_net);
    return g_ok;
}

inline void RunCallbacks()
{
    if (g_runCb) g_runCb();
}

// ---- the P2P transport (ISteamNetworking: addressed by Steam ID, relayed by Steam) ----
inline CSteamID g_peer;
inline bool g_peerSet = false;

inline void SetPeer(unsigned long long steamID64)
{
    if (!steamID64 || !g_net) return;
    // The lobby sets the same partner again and again.
    if (g_peerSet && g_peer.ConvertToUint64() == (uint64)steamID64) return;
    if (g_peerSet) g_net->CloseP2PSessionWithUser(g_peer); // Or the previous partner's packets would get mixed in
    g_peer = CSteamID((uint64)steamID64);
    g_net->AcceptP2PSessionWithUser(g_peer); // Accepted before anything has come, and again in every Pump
    g_peerSet = true;
    printf("[steam] the link talks to the partner in the lobby\n");
}

// Called in every pass of the main loop: dispatches Steam's callbacks and accepts the partner's P2P session (again).
// The game's old DLL has no SteamAPI_RegisterCallback, so P2PSessionRequest_t never arrives. Accepting the known
// partner each time takes in their session without it.
inline void Pump()
{
    if (g_runCb) g_runCb();
    if (g_peerSet && g_net) g_net->AcceptP2PSessionWithUser(g_peer);
}

inline bool Send(const void* data, int len)
{
    if (!g_peerSet || !g_net) return false;
    return g_net->SendP2PPacket(g_peer, data, (uint32)len, k_EP2PSendUnreliable, 0);
}
// For state that is sent every frame (the player's pose, the NPCs' bodies, voice). While a connection is being set up
// or adjusted, Steam holds plain unreliable packets back and then releases them in a burst, which looks like a jump of
// the clock on the other side. With k_EP2PSendUnreliableNoDelay they are dropped instead. This is used once the session
// is active; before that it is the plain send.
inline volatile bool g_sessionActive = false;
inline bool SendNow(const void* data, int len)
{
    if (!g_peerSet || !g_net) return false;
    return g_net->SendP2PPacket(
        g_peer, data, (uint32)len, g_sessionActive ? k_EP2PSendUnreliableNoDelay : k_EP2PSendUnreliable, 0);
}
// The session as Steam sees it: direct or through Valve's relay, and how much waits to be sent. Refreshes
// g_sessionActive.
inline bool SessionState(P2PSessionState_t* st)
{
    if (!g_peerSet || !g_net || !g_net->GetP2PSessionState(g_peer, st))
    {
        g_sessionActive = false;
        return false;
    }
    g_sessionActive = st->m_bConnectionActive != 0;
    return true;
}
inline volatile long g_foreignPackets = 0; // Packets from anyone but the partner, dropped
inline bool SendReliable(const void* data, int len) // For events that must arrive, such as a taken item
{
    if (!g_peerSet || !g_net) return false;
    return g_net->SendP2PPacket(g_peer, data, (uint32)len, k_EP2PSendReliable, 0);
}

inline int Recv(void* buf, int maxlen) // Returns the number of bytes received, or 0 if there is nothing
{
    if (!g_net) return 0;
    for (int k = 0; k < 64; k++)
    { // Only the partner's packets count: a previous partner may still be sending
        uint32 size = 0;
        if (!g_net->IsP2PPacketAvailable(&size, 0)) return 0;
        uint32 read = 0;
        CSteamID sender;
        if (!g_net->ReadP2PPacket(buf, (uint32)maxlen, &read, &sender, 0)) return 0;
        if (g_peerSet && sender != g_peer)
        {
            InterlockedIncrement(&g_foreignPackets);
            continue;
        }
        return (int)read;
    }
    return 0;
}

inline void ReportStatus()
{
    printf("[steam] interfaces: user=%p friends=%p matchmaking=%p networking=%p\n", (void*)g_user, (void*)g_friends,
        (void*)g_mm, (void*)g_net);
    printf("[steam]   versions requested: %s / %s / %s / %s\n", STEAMUSER_INTERFACE_VERSION,
        STEAMFRIENDS_INTERFACE_VERSION, STEAMMATCHMAKING_INTERFACE_VERSION, STEAMNETWORKING_INTERFACE_VERSION);
    printf("[steam] %s\n", g_ok ? "ALL needed interfaces OK -- Steam P2P relay usable (no VPN / no port-forward)"
                                : "SOME interfaces missing -- likely an interface-version mismatch (see above)");
}
} // namespace coopsteam
