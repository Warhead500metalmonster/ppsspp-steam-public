#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Ad hoc multiplayer over Steam, under the Spacewar test app (AppID 480), so that friends can play
// without port forwarding or a VPN.
//
// The host creates a friends-only Steam lobby and runs PPSSPP's built-in ad hoc server and its
// aemu_postoffice relay. The others join the lobby, and a tunnel carries their PPSSPP's TCP
// connections to 127.0.0.1:27312 (ad hoc server) and :27313 (relay) to the host's, over Steam's
// relay network. While a session runs, the networking settings are overridden to match (see
// Config::SetAdhocOverride), so nothing needs setting by hand.
//
// Built only when the Steamworks SDK is there (USE_STEAM); otherwise Available() is false and the
// rest does nothing.

enum class SteamSessionRole {
	None,
	Starting,  // Creating or joining a lobby.
	Host,
	Client,
};

struct SteamFriend {
	uint64_t steamId = 0;
	uint64_t lobbyId = 0;
	std::string name;
	std::string gameTitle;
};

// Someone in the session with us: the host for a client, each client for the host.
struct SteamPeer {
	bool connected = false;
	int ping = -1;  // ms, < 0 if not known yet.
	int loss = -1;  // Percentage of packets lost, < 0 if not known yet.
	std::string name;
	std::string gameId;  // Disc ID, empty if no game is open.
	std::string gameTitle;
};

struct SteamStatus {
	bool initialized = false;
	SteamSessionRole role = SteamSessionRole::None;
	std::string hostName;    // Whose session we're in.
	int players = 0;         // Including us.
	std::vector<SteamFriend> joinable;  // Friends hosting a session.
	std::vector<SteamFriend> online;    // Friends to invite, while hosting.
	std::vector<SteamPeer> peers;
};

class SteamIntegration {
public:
	// Whether this build has Steam support at all.
	static bool Available();

	// Starts the Steam helper if it isn't running. False if it couldn't, or if Steam isn't running,
	// which it tells the user about unless quiet.
	bool EnsureInit(bool quiet);
	void Shutdown();
	// On the main thread every frame: applies settings and shows messages from the
	// helper, and connects to Steam in the background if that's enabled.
	void Update();

	void HostSession();
	void JoinFriend(uint64_t friendId, uint64_t lobbyId);
	void InviteFriend(uint64_t friendId);
	void LeaveSession();

	SteamStatus GetStatus();
};

extern SteamIntegration g_Steam;
