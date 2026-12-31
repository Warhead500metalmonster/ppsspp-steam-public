// Copyright (c) 2012- PPSSPP Project.

// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, version 2.0 or later versions.

// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License 2.0 for more details.

// A copy of the GPL 2.0 should have been included with the program.
// If not, see http://www.gnu.org/licenses/

// PPSSPPSteam.exe: the Steam side of ad hoc play over Steam, as Spacewar (AppID 480).
//
// It runs as a process of its own so that Steam treats it, not PPSSPP's window, as the game: Steam
// Input takes over the controller of the game it's running, and the PPSSPP window keeps its own.
// PPSSPP starts it (UI/SteamIntegration.cpp) and talks to it over stdin/stdout, a line per message:
//
//   in:  host | join <friendSteamId> <lobbyId or 0> | joinlobby <lobbyId> | invite <friendSteamId>
//        leave | game <discId or -> <title> | version <PPSSPP build number>
//   out: ready | fail | log <text> | msg <info|success|warning|error> <key> [<extra>]
//        override <host|client|clear> | status <role> <members> <hostName>
//        name <our Steam name>
//        friends <count>, then that many: friend <steamId> <lobbyId> <1 if surely hosting> <name>\t<game title>
//        online <count>, then that many: on <steamId> <name>
//        peers <count>, then that many: peer <up> <ping> <loss %> <build or 0> <discId or -> <name>\t<game title>
//
// It quits when stdin closes, which is also what happens when PPSSPP exits or crashes.
//
// The host connects the tunnel to its own built-in ad hoc server (27312) and aemu_postoffice relay
// (27313). A client listens on 127.0.0.1 at those ports and carries each connection to the host over
// a Steam P2P connection (virtual port = index into TUNNEL_PORTS), through Steam's relays.
//
// Each client also keeps a control connection to the host (CONTROL_VPORT) for as long as the session
// lasts. It shows whether the two can reach each other before any game is running, measures the ping,
// and tells each side which game the other has open.
//
// Games send most of what they do in a race as datagrams (PDP), many times a second. Carried as one
// reliable stream, a single lost packet holds up all that follow it until it's been sent again, and the
// other cars stop and then jump. So relay connections between two helpers that both know it
// (PROTOCOL >= 2) go to DATAGRAM_VPORT instead, where each datagram is sent at once as an unreliable
// message that repeats the two before it, and once more reliably in case all of those get lost. The
// receiver puts them back in order. A message there starts with a byte saying what it has: 'R' for
// stream data (the relay's init packet, and everything on PTP connections) or 'D' for datagrams.
//
// Steam doesn't connect an account to itself over P2P. To test on one machine, set PPSSPP_STEAM_TEST=1
// for both sides: they connect over 127.0.0.1 (TEST_STEAM_PORT + virtual port), and the client listens
// on its usual ports + TEST_PORT_OFFSET. PPSSPP_STEAM_TEST_LAG (ms) and PPSSPP_STEAM_TEST_LOSS (%) then
// make the connection worse in each direction, and PPSSPP_STEAM_TEST_PROTOCOL=1 acts like the first
// version.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "steam/steam_api.h"
#include "steam/isteamnetworkingsockets.h"
#include "steam/isteamnetworkingutils.h"

// Update.cpp: installs a downloaded version.
int RunUpdate();

namespace {

const uint32_t SPACEWAR_APP_ID = 480;
const uint16_t TUNNEL_PORTS[] = { 27312, 27313 };
const int NUM_TUNNEL_PORTS = 2;
const int CONTROL_VPORT = NUM_TUNNEL_PORTS;
const int DATAGRAM_VPORT = NUM_TUNNEL_PORTS + 1;
const int NUM_VPORTS = NUM_TUNNEL_PORTS + 2;
const int RELAY_INDEX = 1;  // In TUNNEL_PORTS.
const int PROTOCOL = 2;
// From aemu_postoffice_packets.h: the packet that starts a connection, and the header of a datagram.
const size_t RELAY_INIT_SIZE = 24;
const size_t RELAY_PDP_HEADER_SIZE = 14;
const size_t RELAY_PDP_SIZE_OFFSET = 10;
const uint32_t RELAY_PDP_MAX = 10 * 1024;
// Repeated datagrams must leave the message small enough for one packet.
const size_t MAX_REPEATED = 2;
const size_t MAX_DATAGRAM_MESSAGE = 1100;
// How long datagrams wait for a missing one before them.
const ULONGLONG REORDER_WAIT_MS = 40;
// How far ahead of the one that's next a datagram may be. The reliable copies fill in longer gaps.
const uint32_t MAX_SEQ_GAP = 1024;
// Steam holds back what's over this many bytes a second, which would delay a race with several players.
// Its default is a quarter of this.
const int SEND_RATE = 1024 * 1024;
// How long to wait for a connected host to say which protocol it has. The first version doesn't.
const ULONGLONG PROTOCOL_WAIT_MS = 3000;
const uint16_t TEST_STEAM_PORT = 27420;
const uint16_t TEST_PORT_OFFSET = 1000;
// Why a connection was closed, for the other side.
const int END_NOT_ALLOWED = k_ESteamNetConnectionEnd_App_Min + 1;
const int END_NO_GAME = k_ESteamNetConnectionEnd_App_Min + 2;
const int END_SESSION_OVER = k_ESteamNetConnectionEnd_App_Min + 10;
const size_t MAX_ONLINE_FRIENDS = 30;
const int MAX_LOBBY_MEMBERS = 16;
const size_t CHUNK = 16 * 1024;
// Don't read more from a TCP socket while this much is still waiting to go to Steam.
const size_t MAX_PENDING = 256 * 1024;

enum Role {
	ROLE_NONE = 0,
	ROLE_STARTING = 1,
	ROLE_HOST = 2,
	ROLE_CLIENT = 3,
};

std::mutex g_inputMutex;
std::deque<std::string> g_input;
bool g_inputClosed = false;

void Out(const std::string &line) {
	std::string clean = line;
	for (char &c : clean) {
		if (c == '\n' || c == '\r')
			c = ' ';
	}
	clean += '\n';
	fwrite(clean.data(), 1, clean.size(), stdout);
	fflush(stdout);
}

// Sends a message of several lines, if it's not the same as last time.
void OutList(const std::string &text, std::string &last) {
	if (text == last)
		return;
	last = text;
	size_t start = 0;
	while (start <= text.size()) {
		size_t end = std::min(text.find('\n', start), text.size());
		Out(text.substr(start, end - start));
		start = end + 1;
	}
}

void Log(const std::string &text) {
	Out("log " + text);
}

// Names and titles come from other people, and go into tab and line separated messages.
std::string Clean(std::string text, size_t maxLen = 96) {
	for (char &c : text) {
		if ((unsigned char)c < 32)
			c = ' ';
	}
	if (text.size() > maxLen) {
		text.resize(maxLen);
		// Don't leave half a UTF-8 character at the end.
		while (!text.empty() && ((unsigned char)text.back() & 0xC0) == 0x80)
			text.pop_back();
		if (!text.empty() && (unsigned char)text.back() >= 0xC0)
			text.pop_back();
	}
	return text;
}

std::string CleanGameId(const std::string &id) {
	std::string out;
	for (char c : id) {
		if ((isalnum((unsigned char)c) || c == '_') && out.size() < 16)
			out += c;
	}
	return out.empty() ? "-" : out;
}

void SetNoDelay(SOCKET s) {
	BOOL one = TRUE;
	setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof(one));
}

// One TCP connection carried over one Steam connection.
struct Pipe {
	SOCKET tcp = INVALID_SOCKET;
	HSteamNetConnection conn = k_HSteamNetConnection_Invalid;
	bool steamUp = false;
	// The host's connection to its own server is still being made until this is set.
	bool tcpUp = true;
	ULONGLONG tcpDeadline = 0;
	bool dead = false;
	std::vector<char> toSteam;
	std::vector<char> toTcp;
	size_t toTcpOffset = 0;

	// The rest is for DATAGRAM_VPORT.
	bool datagrams = false;
	enum Kind { UNKNOWN, STREAM, PDP } kind = UNKNOWN;
	bool client = false;
	uint32_t sendSeq = 0;
	std::deque<std::string> sent;  // The last few datagrams, for repeating.
	bool started = false;          // The init packet has come, datagrams can follow.
	uint32_t nextSeq = 1;
	struct Held {
		std::string data;
		ULONGLONG arrived;
	};
	std::map<uint32_t, Held> held;  // Came before the ones they follow.
	std::set<uint32_t> skipped;     // Given up on, but still welcome.
	int received = 0, repaired = 0, late = 0;
	ULONGLONG lastRelease = 0;
	int longestGap = 0;  // Since the last statistics.
};

// The other end of a control connection: the host for a client, each client for the host.
struct Peer {
	CSteamID id;
	HSteamNetConnection conn = k_HSteamNetConnection_Invalid;
	bool up = false;
	int ping = -1;
	int loss = -1;
	int protocol = 1;
	bool protocolKnown = false;
	ULONGLONG upSince = 0;
	int build = 0;  // Of its PPSSPP, 0 if it doesn't say.
	bool relayed = false;
	std::string gameId = "-";
	std::string gameTitle;
};

class Session {
public:
	Session();
	~Session();

	bool SteamQuit() const { return steamQuit_; }

	void Command(const std::string &line);
	void Pump();

private:
	STEAM_CALLBACK(Session, OnLobbyJoinRequested, GameLobbyJoinRequested_t);
	STEAM_CALLBACK(Session, OnRichPresenceJoinRequested, GameRichPresenceJoinRequested_t);
	STEAM_CALLBACK(Session, OnLobbyChatUpdate, LobbyChatUpdate_t);
	STEAM_CALLBACK(Session, OnConnectionStatus, SteamNetConnectionStatusChangedCallback_t);
	STEAM_CALLBACK(Session, OnSteamShutdown, SteamShutdown_t);

	void OnLobbyCreated(LobbyCreated_t *result, bool ioFailure);
	void OnLobbyEntered(LobbyEnter_t *result, bool ioFailure);
	CCallResult<Session, LobbyCreated_t> lobbyCreatedCall_;
	CCallResult<Session, LobbyEnter_t> lobbyEnterCall_;

	void Host();
	void JoinLobby(uint64_t lobbyId);
	void JoinFriend(uint64_t friendId, uint64_t lobbyId);
	void StartClient(CSteamID host);
	void Leave(const char *whyKey);

	bool StartHostListeners();
	bool StartClientListeners();
	void StopTunnels();
	void AcceptLocal();
	void PumpPipe(Pipe &pipe);
	void PumpToTcp(Pipe &pipe);
	bool SendDatagrams(Pipe &pipe);
	void ReceiveDatagrams(Pipe &pipe, const char *data, size_t size);
	void ReceiveDatagram(Pipe &pipe, uint32_t seq, std::string data, bool repeat);
	void ReleaseHeld(Pipe &pipe);
	void PumpPeers();
	void ConnectControl();
	// Makes it non-blocking, and has it end the wait in Pump().
	void WatchSocket(SOCKET s) { WSAEventSelect(s, socketEvent_, FD_READ | FD_WRITE | FD_ACCEPT | FD_CONNECT | FD_CLOSE); }
	HSteamListenSocket Listen(int vport);
	HSteamNetConnection ConnectToHost(int vport);
	void OnControlStatus(SteamNetConnectionStatusChangedCallback_t *info);
	void HostUnreachable();
	void SendGame(const Peer &peer);
	void UpdatePresence();
	void ClosePipe(Pipe &pipe, bool linger);
	Pipe *FindPipe(HSteamNetConnection conn);
	bool IsAllowedPeer(CSteamID id);
	void SendFriends();
	void SendOnline();
	void SendPeers();
	void SendStatus();
	void LogStatistics();

	Role role_ = ROLE_NONE;
	CSteamID lobby_;
	CSteamID hostId_;
	// If the lobby of an invite can't be joined, who sent it.
	CSteamID inviter_;
	HSteamListenSocket steamListen_[NUM_VPORTS];
	SOCKET localListen_[NUM_TUNNEL_PORTS];
	std::vector<std::unique_ptr<Pipe>> pipes_;
	std::vector<Peer> peers_;
	std::string gameId_ = "-";
	std::string gameTitle_;
	bool test_ = false;
	int protocol_ = PROTOCOL;
	int build_ = 0;
	HANDLE socketEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	HANDLE timer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
	bool steamQuit_ = false;
	ULONGLONG nextControlConnect_ = 0;
	ULONGLONG lastUnreachable_ = 0;
	ULONGLONG lastNoGame_ = 0;
	ULONGLONG lastPing_ = 0;
	ULONGLONG lastStatistics_ = 0;
	ULONGLONG lastFriends_ = 0;
	ULONGLONG lastStatusSent_ = 0;
	std::string lastFriendsText_;
	std::string lastOnlineText_;
	std::string lastPeersText_;
	std::string lastStatus_;
};

Session::Session() {
	for (int i = 0; i < NUM_VPORTS; i++)
		steamListen_[i] = k_HSteamListenSocket_Invalid;
	for (int i = 0; i < NUM_TUNNEL_PORTS; i++)
		localListen_[i] = INVALID_SOCKET;
	test_ = GetEnvironmentVariableA("PPSSPP_STEAM_TEST", nullptr, 0) > 0;
	if (test_) {
		char value[16]{};
		if (GetEnvironmentVariableA("PPSSPP_STEAM_TEST_LAG", value, sizeof(value)) > 0)
			SteamNetworkingUtils()->SetGlobalConfigValueInt32(k_ESteamNetworkingConfig_FakePacketLag_Send, atoi(value));
		if (GetEnvironmentVariableA("PPSSPP_STEAM_TEST_LOSS", value, sizeof(value)) > 0)
			SteamNetworkingUtils()->SetGlobalConfigValueFloat(k_ESteamNetworkingConfig_FakePacketLoss_Send, (float)atof(value));
		if (GetEnvironmentVariableA("PPSSPP_STEAM_TEST_PROTOCOL", value, sizeof(value)) > 0)
			protocol_ = atoi(value);
	}
	SteamNetworkingUtils()->SetGlobalConfigValueInt32(k_ESteamNetworkingConfig_SendRateMin, SEND_RATE);
	SteamNetworkingUtils()->SetGlobalConfigValueInt32(k_ESteamNetworkingConfig_SendRateMax, SEND_RATE);
	// Called on other threads too, which is fine for Out().
	SteamNetworkingUtils()->SetDebugOutputFunction(k_ESteamNetworkingSocketsDebugOutputType_Warning, [](ESteamNetworkingSocketsDebugOutputType, const char *text) {
		Log(text);
	});
	UpdatePresence();
	// Gets the relay network ready now, so the first connection doesn't wait for it.
	SteamNetworkingUtils()->InitRelayNetworkAccess();
}

Session::~Session() {
	StopTunnels();
	if (lobby_.IsValid())
		SteamMatchmaking()->LeaveLobby(lobby_);
	SteamFriends()->ClearRichPresence();
	CloseHandle(socketEvent_);
	if (timer_)
		CloseHandle(timer_);
}

void Session::Command(const std::string &line) {
	unsigned long long a = 0, b = 0;
	if (line == "host") {
		Host();
	} else if (sscanf(line.c_str(), "join %llu %llu", &a, &b) == 2) {
		JoinFriend(a, b);
	} else if (sscanf(line.c_str(), "joinlobby %llu", &a) == 1) {
		JoinLobby(a);
	} else if (sscanf(line.c_str(), "invite %llu", &a) == 1) {
		// Steam's own invite dialog is part of the overlay, which needs a window.
		if (lobby_.IsValid()) {
			bool sent = SteamMatchmaking()->InviteUserToLobby(lobby_, CSteamID(a));
			Out(std::string(sent ? "msg success SteamInviteSent " : "msg error SteamInviteFailed ") + Clean(SteamFriends()->GetFriendPersonaName(CSteamID(a))));
		}
	} else if (line.compare(0, 8, "version ") == 0) {
		// Comes before anything else, so there's nobody to tell yet.
		build_ = atoi(line.c_str() + 8);
	} else if (line.compare(0, 5, "game ") == 0) {
		size_t sp = line.find(' ', 5);
		gameId_ = CleanGameId(line.substr(5, sp == std::string::npos ? sp : sp - 5));
		gameTitle_ = sp == std::string::npos ? "" : Clean(line.substr(sp + 1));
		UpdatePresence();
		for (const Peer &peer : peers_)
			SendGame(peer);
	} else if (line == "leave") {
		Leave(nullptr);
	}
}

void Session::Host() {
	if (role_ != ROLE_NONE)
		Leave(nullptr);
	role_ = ROLE_STARTING;
	SteamAPICall_t call = SteamMatchmaking()->CreateLobby(k_ELobbyTypeFriendsOnly, MAX_LOBBY_MEMBERS);
	lobbyCreatedCall_.Set(call, this, &Session::OnLobbyCreated);
}

void Session::OnLobbyCreated(LobbyCreated_t *result, bool ioFailure) {
	bool failed = ioFailure || result->m_eResult != k_EResultOK;
	if (role_ != ROLE_STARTING) {
		// Left again before the answer came.
		if (!failed)
			SteamMatchmaking()->LeaveLobby(CSteamID(result->m_ulSteamIDLobby));
		return;
	}
	if (failed) {
		role_ = ROLE_NONE;
		Out("msg error SteamLobbyFailed");
		return;
	}
	lobby_ = CSteamID(result->m_ulSteamIDLobby);
	hostId_ = SteamUser()->GetSteamID();
	SteamMatchmaking()->SetLobbyData(lobby_, "ppsspp_adhoc", "1");
	SteamMatchmaking()->SetLobbyJoinable(lobby_, true);
	if (!StartHostListeners()) {
		Leave(nullptr);
		Out("msg error SteamLobbyFailed");
		return;
	}
	role_ = ROLE_HOST;
	lastFriends_ = 0;  // Lists the friends to invite right away.
	UpdatePresence();
	Out("override host");
	Out("msg success SteamHosting");
	Log("hosting lobby " + std::to_string(lobby_.ConvertToUint64()));
}

void Session::JoinLobby(uint64_t lobbyId) {
	if (role_ != ROLE_NONE)
		Leave(nullptr);
	role_ = ROLE_STARTING;
	SteamAPICall_t call = SteamMatchmaking()->JoinLobby(CSteamID(lobbyId));
	lobbyEnterCall_.Set(call, this, &Session::OnLobbyEntered);
}

void Session::OnLobbyEntered(LobbyEnter_t *result, bool ioFailure) {
	bool failed = ioFailure || result->m_EChatRoomEnterResponse != k_EChatRoomEnterResponseSuccess;
	if (role_ != ROLE_STARTING && role_ != ROLE_CLIENT) {
		// Left again before the answer came.
		if (!failed)
			SteamMatchmaking()->LeaveLobby(CSteamID(result->m_ulSteamIDLobby));
		return;
	}
	if (failed) {
		if (role_ == ROLE_STARTING) {
			role_ = ROLE_NONE;
			if (inviter_.IsValid())
				StartClient(inviter_);
			else
				Out("msg error SteamJoinFailed");
		}
		return;
	}
	lobby_ = CSteamID(result->m_ulSteamIDLobby);
	CSteamID owner = SteamMatchmaking()->GetLobbyOwner(lobby_);
	if (role_ == ROLE_CLIENT) {
		// Already connected straight to the host.
		return;
	}
	if (owner == SteamUser()->GetSteamID()) {
		Leave("SteamJoinFailed");
		return;
	}
	StartClient(owner);
}

void Session::JoinFriend(uint64_t friendId, uint64_t lobbyId) {
	if (role_ != ROLE_NONE)
		Leave(nullptr);
	// The host accepts its Steam friends without a lobby, and Steam doesn't always say which lobby a
	// friend is in, so connect straight to them. The lobby, when known, adds the player count.
	StartClient(CSteamID(friendId));
	if (role_ == ROLE_CLIENT && lobbyId != 0) {
		SteamAPICall_t call = SteamMatchmaking()->JoinLobby(CSteamID(lobbyId));
		lobbyEnterCall_.Set(call, this, &Session::OnLobbyEntered);
	}
}

void Session::StartClient(CSteamID host) {
	hostId_ = host;
	if (!StartClientListeners()) {
		Leave(nullptr);
		Out("msg error SteamPortsBusy");
		return;
	}
	role_ = ROLE_CLIENT;
	UpdatePresence();
	lastUnreachable_ = 0;
	lastNoGame_ = 0;
	Peer peer;
	peer.id = hostId_;
	peers_.push_back(peer);
	ConnectControl();
	Out("override client");
	Out("msg info SteamConnecting " + Clean(SteamFriends()->GetFriendPersonaName(hostId_)));
}

void Session::Leave(const char *whyKey) {
	StopTunnels();
	if (lobby_.IsValid()) {
		SteamMatchmaking()->LeaveLobby(lobby_);
		lobby_ = CSteamID();
	}
	hostId_ = CSteamID();
	inviter_ = CSteamID();
	bool wasActive = role_ != ROLE_NONE;
	role_ = ROLE_NONE;
	UpdatePresence();
	if (wasActive)
		Out("override clear");
	if (whyKey)
		Out(std::string("msg warning ") + whyKey);
}

void Session::OnLobbyJoinRequested(GameLobbyJoinRequested_t *req) {
	// Accepted an invite, or "Join game" on a friend, in Steam. The one who sent it may not be the
	// host, so ask the lobby who is.
	JoinLobby(req->m_steamIDLobby.ConvertToUint64());
	inviter_ = req->m_steamIDFriend;
}

void Session::OnRichPresenceJoinRequested(GameRichPresenceJoinRequested_t *req) {
	unsigned long long id = 0;
	if (sscanf(req->m_rgchConnect, "+connect_lobby %llu", &id) == 1 && id != 0) {
		JoinLobby(id);
		inviter_ = req->m_steamIDFriend;
	}
}

void Session::OnSteamShutdown(SteamShutdown_t *) {
	steamQuit_ = true;
}

// What friends' PPSSPPs (and Steam) see about us.
void Session::UpdatePresence() {
	ISteamFriends *friends = SteamFriends();
	char connect[64]{};
	const char *role = "none";
	const char *status = "PPSSPP";
	if (role_ == ROLE_HOST) {
		snprintf(connect, sizeof(connect), "+connect_lobby %llu", (unsigned long long)lobby_.ConvertToUint64());
		role = "host";
		status = "Hosting PSP ad hoc in PPSSPP";
	} else if (role_ == ROLE_CLIENT) {
		role = "client";
		status = "Playing PSP ad hoc in PPSSPP";
	}
	friends->SetRichPresence("connect", connect);
	friends->SetRichPresence("status", status);
	friends->SetRichPresence("ppsspp_role", role);
	friends->SetRichPresence("ppsspp_title", gameTitle_.c_str());
}

void Session::SendGame(const Peer &peer) {
	if (!peer.up)
		return;
	std::string msg = "game " + gameId_ + " " + gameTitle_;
	SteamNetworkingSockets()->SendMessageToConnection(peer.conn, msg.data(), (uint32)msg.size(), k_nSteamNetworkingSend_ReliableNoNagle, nullptr);
}

HSteamListenSocket Session::Listen(int vport) {
	if (!test_)
		return SteamNetworkingSockets()->CreateListenSocketP2P(vport, 0, nullptr);
	SteamNetworkingIPAddr addr;
	addr.SetIPv4(0x7F000001, (uint16)(TEST_STEAM_PORT + vport));
	return SteamNetworkingSockets()->CreateListenSocketIP(addr, 0, nullptr);
}

HSteamNetConnection Session::ConnectToHost(int vport) {
	if (test_) {
		SteamNetworkingIPAddr addr;
		addr.SetIPv4(0x7F000001, (uint16)(TEST_STEAM_PORT + vport));
		return SteamNetworkingSockets()->ConnectByIPAddress(addr, 0, nullptr);
	}
	SteamNetworkingIdentity identity;
	identity.SetSteamID(hostId_);
	return SteamNetworkingSockets()->ConnectP2P(identity, vport, 0, nullptr);
}

void Session::ConnectControl() {
	peers_[0].conn = ConnectToHost(CONTROL_VPORT);
	nextControlConnect_ = GetTickCount64() + 3000;
	if (peers_[0].conn == k_HSteamNetConnection_Invalid)
		HostUnreachable();
}

// Says so now and then, while it keeps trying.
void Session::HostUnreachable() {
	ULONGLONG now = GetTickCount64();
	if (lastUnreachable_ == 0 || now - lastUnreachable_ > 30000) {
		lastUnreachable_ = now;
		Out("msg warning SteamHostUnreachable " + Clean(SteamFriends()->GetFriendPersonaName(hostId_)));
	}
}

void Session::OnControlStatus(SteamNetConnectionStatusChangedCallback_t *info) {
	ISteamNetworkingSockets *net = SteamNetworkingSockets();
	auto peer = std::find_if(peers_.begin(), peers_.end(), [&](const Peer &p) { return p.conn == info->m_hConn; });
	std::string name = Clean(SteamFriends()->GetFriendPersonaName(info->m_info.m_identityRemote.GetSteamID()));

	switch (info->m_info.m_eState) {
	case k_ESteamNetworkingConnectionState_Connected:
		peer->up = true;
		peer->upSince = GetTickCount64();
		{
			std::string hello = "protocol " + std::to_string(protocol_);
			net->SendMessageToConnection(peer->conn, hello.data(), (uint32)hello.size(), k_nSteamNetworkingSend_ReliableNoNagle, nullptr);
			hello = "version " + std::to_string(build_);
			net->SendMessageToConnection(peer->conn, hello.data(), (uint32)hello.size(), k_nSteamNetworkingSend_ReliableNoNagle, nullptr);
		}
		SendGame(*peer);
		Out((role_ == ROLE_HOST ? "msg success SteamPlayerJoined " : "msg success SteamConnected ") + name);
		break;
	case k_ESteamNetworkingConnectionState_ClosedByPeer:
	case k_ESteamNetworkingConnectionState_ProblemDetectedLocally: {
		int reason = info->m_info.m_eEndReason;
		bool wasUp = peer->up;
		Log("control connection closed (" + std::to_string(reason) + "): " + info->m_info.m_szEndDebug);
		net->CloseConnection(info->m_hConn, 0, nullptr, false);
		if (role_ == ROLE_HOST) {
			peers_.erase(peer);
			if (wasUp)
				Out("msg info SteamPlayerLeft " + name);
			break;
		}
		if (reason == END_SESSION_OVER) {
			Leave("SteamHostLeft");
			break;
		}
		if (reason == END_NOT_ALLOWED) {
			Leave("SteamNotAllowed");
			break;
		}
		// The game reconnects before this does, and needs to know the protocol for that.
		Peer again;
		again.id = peer->id;
		again.protocol = peer->protocol;
		again.protocolKnown = peer->protocolKnown;
		again.build = peer->build;
		*peer = again;
		nextControlConnect_ = GetTickCount64() + 3000;
		HostUnreachable();
		break;
	}
	default:
		break;
	}
}

void Session::PumpPeers() {
	ISteamNetworkingSockets *net = SteamNetworkingSockets();
	ULONGLONG now = GetTickCount64();
	if (role_ == ROLE_CLIENT && peers_[0].conn == k_HSteamNetConnection_Invalid && now >= nextControlConnect_)
		ConnectControl();

	bool measure = now - lastPing_ > 2000;
	if (measure)
		lastPing_ = now;
	for (Peer &peer : peers_) {
		if (!peer.up)
			continue;
		SteamNetworkingMessage_t *msgs[8];
		int count = net->ReceiveMessagesOnConnection(peer.conn, msgs, 8);
		for (int i = 0; i < count; i++) {
			std::string text((const char *)msgs[i]->m_pData, std::min<size_t>(msgs[i]->m_cbSize, 256));
			msgs[i]->Release();
			if (text.compare(0, 9, "protocol ") == 0) {
				peer.protocol = atoi(text.c_str() + 9);
				peer.protocolKnown = true;
			}
			if (text.compare(0, 8, "version ") == 0)
				peer.build = std::max(0, atoi(text.c_str() + 8));
			if (text.compare(0, 5, "game ") != 0)
				continue;
			size_t sp = text.find(' ', 5);
			peer.gameId = CleanGameId(text.substr(5, sp == std::string::npos ? sp : sp - 5));
			peer.gameTitle = sp == std::string::npos ? "" : Clean(text.substr(sp + 1));
		}
		SteamNetConnectionRealTimeStatus_t rt;
		if (measure && net->GetConnectionRealTimeStatus(peer.conn, &rt, 0, nullptr) == k_EResultOK)
{
			peer.ping = rt.m_nPing;
			SteamNetConnectionInfo_t info;
			if (net->GetConnectionInfo(peer.conn, &info))
				peer.relayed = (info.m_nFlags & k_nSteamNetworkConnectionInfoFlags_Relayed) != 0;
			// < 0 if not known yet.
			float quality = std::min(rt.m_flConnectionQualityLocal, rt.m_flConnectionQualityRemote);
			peer.loss = quality < 0.0f ? -1 : (int)((1.0f - quality) * 100.0f + 0.5f);
		}
	}
}

void Session::OnLobbyChatUpdate(LobbyChatUpdate_t *update) {
	if (role_ != ROLE_CLIENT || update->m_ulSteamIDLobby != lobby_.ConvertToUint64())
		return;
	// The host's Steam can lose the lobby for a moment while the game goes on. One that really leaves
	// says so on the control connection.
	if (!peers_.empty() && peers_[0].up)
		return;
	const uint32 gone = k_EChatMemberStateChangeLeft | k_EChatMemberStateChangeDisconnected | k_EChatMemberStateChangeKicked | k_EChatMemberStateChangeBanned;
	if (CSteamID(update->m_ulSteamIDUserChanged) == hostId_ && (update->m_rgfChatMemberStateChange & gone))
		Leave("SteamHostLeft");
}

bool Session::IsAllowedPeer(CSteamID id) {
	if (id == SteamUser()->GetSteamID() || SteamFriends()->GetFriendRelationship(id) == k_EFriendRelationshipFriend)
		return true;
	if (lobby_.IsValid()) {
		int count = SteamMatchmaking()->GetNumLobbyMembers(lobby_);
		for (int i = 0; i < count; i++) {
			if (SteamMatchmaking()->GetLobbyMemberByIndex(lobby_, i) == id)
				return true;
		}
	}
	return false;
}

void Session::OnConnectionStatus(SteamNetConnectionStatusChangedCallback_t *info) {
	ISteamNetworkingSockets *net = SteamNetworkingSockets();
	HSteamNetConnection conn = info->m_hConn;
	Pipe *pipe = FindPipe(conn);
	for (const Peer &peer : peers_) {
		if (peer.conn == conn) {
			OnControlStatus(info);
			return;
		}
	}

	switch (info->m_info.m_eState) {
	case k_ESteamNetworkingConnectionState_Connecting: {
		// Only the host gets incoming connections, on one of its listen sockets.
		int vport = -1;
		for (int i = 0; i < NUM_VPORTS; i++) {
			if (info->m_info.m_hListenSocket != k_HSteamListenSocket_Invalid && info->m_info.m_hListenSocket == steamListen_[i])
				vport = i;
		}
		if (vport < 0 || pipe)
			break;
		CSteamID remote = info->m_info.m_identityRemote.GetSteamID();
		if (role_ != ROLE_HOST || !IsAllowedPeer(remote)) {
			net->CloseConnection(conn, END_NOT_ALLOWED, "Not allowed", false);
			break;
		}
		if (vport == CONTROL_VPORT) {
			if (net->AcceptConnection(conn) != k_EResultOK) {
				net->CloseConnection(conn, 0, nullptr, false);
				break;
			}
			// One that reconnects replaces its old connection.
			for (size_t i = 0; i < peers_.size(); i++) {
				if (peers_[i].id == remote) {
					net->CloseConnection(peers_[i].conn, 0, nullptr, false);
					peers_.erase(peers_.begin() + i);
					break;
				}
			}
			Peer peer;
			peer.id = remote;
			peer.conn = conn;
			peers_.push_back(peer);
			break;
		}
		// Connect to our own built-in server or relay. They run while the host has a game going. The
		// Steam side is accepted once that's done (PumpPipe): Windows takes two seconds to refuse a
		// connection to a closed port, which mustn't hold up the other players.
		SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (s == INVALID_SOCKET) {
			net->CloseConnection(conn, 0, nullptr, false);
			break;
		}
		WatchSocket(s);
		SetNoDelay(s);
		sockaddr_in addr{};
		addr.sin_family = AF_INET;
		addr.sin_port = htons(TUNNEL_PORTS[vport == DATAGRAM_VPORT ? RELAY_INDEX : vport]);
		addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		connect(s, (sockaddr *)&addr, sizeof(addr));
		auto p = std::make_unique<Pipe>();
		p->tcp = s;
		p->conn = conn;
		p->datagrams = vport == DATAGRAM_VPORT;
		p->tcpUp = false;
		p->tcpDeadline = GetTickCount64() + 1500;
		pipes_.push_back(std::move(p));
		break;
	}
	case k_ESteamNetworkingConnectionState_Connected:
		if (pipe)
			pipe->steamUp = true;
		break;
	case k_ESteamNetworkingConnectionState_ClosedByPeer:
	case k_ESteamNetworkingConnectionState_ProblemDetectedLocally:
		Log(std::string("tunnel closed: ") + info->m_info.m_szEndDebug);
		if (role_ == ROLE_CLIENT && info->m_info.m_eEndReason == END_NO_GAME) {
			ULONGLONG now = GetTickCount64();
			if (lastNoGame_ == 0 || now - lastNoGame_ > 15000) {
				lastNoGame_ = now;
				Out("msg warning SteamHostNoGame " + Clean(SteamFriends()->GetFriendPersonaName(hostId_)));
			}
		}
		if (pipe) {
			// What arrived before it closed still counts.
			if (pipe->steamUp && !pipe->dead)
				PumpToTcp(*pipe);
			ClosePipe(*pipe, false);
		} else
			net->CloseConnection(conn, 0, nullptr, false);
		break;
	default:
		break;
	}
}

bool Session::StartHostListeners() {
	for (int i = 0; i < NUM_VPORTS; i++) {
		steamListen_[i] = Listen(i);
		if (steamListen_[i] == k_HSteamListenSocket_Invalid)
			return false;
	}
	return true;
}

bool Session::StartClientListeners() {
	for (int i = 0; i < NUM_TUNNEL_PORTS; i++) {
		SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (s == INVALID_SOCKET)
			return false;
		BOOL exclusive = TRUE;
		setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&exclusive, sizeof(exclusive));
		sockaddr_in addr{};
		addr.sin_family = AF_INET;
		addr.sin_port = htons((uint16_t)(TUNNEL_PORTS[i] + (test_ ? TEST_PORT_OFFSET : 0)));
		addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		if (bind(s, (sockaddr *)&addr, sizeof(addr)) != 0 || listen(s, 16) != 0) {
			closesocket(s);
			return false;
		}
		WatchSocket(s);
		localListen_[i] = s;
	}
	return true;
}

void Session::StopTunnels() {
	for (auto &pipe : pipes_)
		ClosePipe(*pipe, false);
	pipes_.clear();
	for (Peer &peer : peers_) {
		if (peer.conn != k_HSteamNetConnection_Invalid)
			SteamNetworkingSockets()->CloseConnection(peer.conn, END_SESSION_OVER, "Session over", false);
	}
	peers_.clear();
	for (int i = 0; i < NUM_VPORTS; i++) {
		if (steamListen_[i] != k_HSteamListenSocket_Invalid) {
			SteamNetworkingSockets()->CloseListenSocket(steamListen_[i]);
			steamListen_[i] = k_HSteamListenSocket_Invalid;
		}
	}
	for (int i = 0; i < NUM_TUNNEL_PORTS; i++) {
		if (localListen_[i] != INVALID_SOCKET) {
			closesocket(localListen_[i]);
			localListen_[i] = INVALID_SOCKET;
		}
	}
}

Pipe *Session::FindPipe(HSteamNetConnection conn) {
	for (auto &pipe : pipes_) {
		if (pipe->conn == conn)
			return pipe.get();
	}
	return nullptr;
}

void Session::ClosePipe(Pipe &pipe, bool linger) {
	if (!pipe.dead && pipe.received > 0)
		Log("datagrams received: " + std::to_string(pipe.received) + ", from a repeat: " + std::to_string(pipe.repaired) + ", late: " + std::to_string(pipe.late));
	if (pipe.conn != k_HSteamNetConnection_Invalid) {
		SteamNetworkingSockets()->CloseConnection(pipe.conn, 0, nullptr, linger);
		pipe.conn = k_HSteamNetConnection_Invalid;
	}
	if (pipe.tcp != INVALID_SOCKET) {
		closesocket(pipe.tcp);
		pipe.tcp = INVALID_SOCKET;
	}
	pipe.dead = true;
}

void Session::AcceptLocal() {
	for (int i = 0; i < NUM_TUNNEL_PORTS; i++) {
		if (localListen_[i] == INVALID_SOCKET)
			continue;
		// The relay connection lasts for the whole game, so find out first how it should be made.
		const Peer &host = peers_[0];
		if (i == RELAY_INDEX && protocol_ >= 2 && !host.protocolKnown && (!host.up || GetTickCount64() - host.upSince < PROTOCOL_WAIT_MS))
			continue;
		while (true) {
			SOCKET s = accept(localListen_[i], nullptr, nullptr);
			if (s == INVALID_SOCKET)
				break;
			WatchSocket(s);
			SetNoDelay(s);
			bool datagrams = i == RELAY_INDEX && protocol_ >= 2 && peers_[0].protocol >= 2;
			HSteamNetConnection conn = ConnectToHost(datagrams ? DATAGRAM_VPORT : i);
			if (conn == k_HSteamNetConnection_Invalid) {
				closesocket(s);
				continue;
			}
			auto p = std::make_unique<Pipe>();
			p->tcp = s;
			p->conn = conn;
			p->datagrams = datagrams;
			p->client = true;
			p->started = true;
			pipes_.push_back(std::move(p));
		}
	}
}

void Session::PumpPipe(Pipe &pipe) {
	ISteamNetworkingSockets *net = SteamNetworkingSockets();
	static char buf[CHUNK];

	if (!pipe.tcpUp) {
		fd_set writeSet, errorSet;
		FD_ZERO(&writeSet);
		FD_ZERO(&errorSet);
		FD_SET(pipe.tcp, &writeSet);
		FD_SET(pipe.tcp, &errorSet);
		timeval now{ 0, 0 };
		int ready = select(0, nullptr, &writeSet, &errorSet, &now);
		if (ready > 0 && FD_ISSET(pipe.tcp, &writeSet)) {
			pipe.tcpUp = true;
			if (net->AcceptConnection(pipe.conn) != k_EResultOK)
				ClosePipe(pipe, false);
		} else if (ready != 0 || GetTickCount64() > pipe.tcpDeadline) {
			Log("the local server isn't up (no game running here?)");
			net->CloseConnection(pipe.conn, END_NO_GAME, "Host has no game running", false);
			pipe.conn = k_HSteamNetConnection_Invalid;
			ClosePipe(pipe, false);
		}
		return;
	}

	// TCP -> Steam. Data that arrives before the Steam side is up waits in toSteam.
	while (pipe.toSteam.size() < MAX_PENDING) {
		int got = recv(pipe.tcp, buf, (int)sizeof(buf), 0);
		if (got > 0) {
			pipe.toSteam.insert(pipe.toSteam.end(), buf, buf + got);
			continue;
		}
		if (got == 0 || WSAGetLastError() != WSAEWOULDBLOCK) {
			// The local side closed: send what's left and let Steam close after it.
			if (pipe.steamUp && pipe.datagrams)
				SendDatagrams(pipe);
			else if (pipe.steamUp && !pipe.toSteam.empty())
				net->SendMessageToConnection(pipe.conn, pipe.toSteam.data(), (uint32)pipe.toSteam.size(), k_nSteamNetworkingSend_ReliableNoNagle, nullptr);
			ClosePipe(pipe, true);
			return;
		}
		break;
	}
	if (pipe.steamUp && pipe.datagrams) {
		if (!SendDatagrams(pipe)) {
			ClosePipe(pipe, false);
			return;
		}
	} else if (pipe.steamUp) {
		size_t sent = 0;
		while (sent < pipe.toSteam.size()) {
			size_t len = std::min(CHUNK, pipe.toSteam.size() - sent);
			EResult r = net->SendMessageToConnection(pipe.conn, pipe.toSteam.data() + sent, (uint32)len, k_nSteamNetworkingSend_ReliableNoNagle, nullptr);
			if (r == k_EResultOK) {
				sent += len;
			} else if (r == k_EResultLimitExceeded) {
				break;  // Steam's buffer is full, try again later.
			} else {
				ClosePipe(pipe, false);
				return;
			}
		}
		pipe.toSteam.erase(pipe.toSteam.begin(), pipe.toSteam.begin() + sent);
	}

	PumpToTcp(pipe);
}

// Sends what's in toSteam as messages for DATAGRAM_VPORT. False if the connection is gone.
bool Session::SendDatagrams(Pipe &pipe) {
	ISteamNetworkingSockets *net = SteamNetworkingSockets();
	std::vector<char> &in = pipe.toSteam;
	size_t used = 0;
	bool ok = true;
	while (ok) {
		const char *data = in.data() + used;
		size_t left = in.size() - used;
		size_t take;
		std::string msg;
		bool datagram = false;
		if (pipe.kind == Pipe::PDP) {
			uint32_t size;
			if (left < RELAY_PDP_HEADER_SIZE)
				break;
			memcpy(&size, data + RELAY_PDP_SIZE_OFFSET, sizeof(size));
			if (size > RELAY_PDP_MAX) {
				Log("bad datagram size from PPSSPP");
				ok = false;
				break;
			}
			take = RELAY_PDP_HEADER_SIZE + size;
			if (left < take)
				break;
			datagram = true;
		} else if (pipe.kind == Pipe::STREAM) {
			if (left == 0)
				break;
			take = std::min(CHUNK, left);
			msg = "R" + std::string(data, take);
		} else {
			// The client side starts with the init packet. The host's waits for that to come.
			if (!pipe.client || left < RELAY_INIT_SIZE)
				break;
			take = RELAY_INIT_SIZE;
			msg = "R" + std::string(data, take);
		}

		std::string current;
		if (datagram) {
			current.assign(data, take);
			uint32_t seq = pipe.sendSeq + 1;
			uint32_t size = (uint32_t)take;
			msg = "D";
			msg.append((const char *)&seq, 4).append((const char *)&size, 4).append(current);
		}
		EResult r = net->SendMessageToConnection(pipe.conn, msg.data(), (uint32)msg.size(), datagram ? k_nSteamNetworkingSend_Reliable : k_nSteamNetworkingSend_ReliableNoNagle, nullptr);
		if (r == k_EResultLimitExceeded)
			break;  // Steam's buffer is full, try again later.
		if (r != k_EResultOK) {
			ok = false;
			break;
		}
		if (datagram) {
			pipe.sendSeq++;
			// The quick copy, oldest first, with those before it that fit. NoNagle also gets the
			// reliable one going, usually in the same packet.
			size_t total = msg.size();
			size_t repeats = 0;
			while (repeats < pipe.sent.size() && total + pipe.sent[repeats].size() + 8 <= MAX_DATAGRAM_MESSAGE) {
				total += pipe.sent[repeats].size() + 8;
				repeats++;
			}
			std::string quick = "D";
			for (size_t i = repeats; i-- > 0; ) {
				uint32_t seq = pipe.sendSeq - 1 - (uint32_t)i;
				uint32_t size = (uint32_t)pipe.sent[i].size();
				quick.append((const char *)&seq, 4).append((const char *)&size, 4).append(pipe.sent[i]);
			}
			quick.append(msg, 1, std::string::npos);
			net->SendMessageToConnection(pipe.conn, quick.data(), (uint32)quick.size(), k_nSteamNetworkingSend_UnreliableNoNagle, nullptr);
			pipe.sent.push_front(std::move(current));
			if (pipe.sent.size() > MAX_REPEATED)
				pipe.sent.pop_back();
		} else if (pipe.kind == Pipe::UNKNOWN) {
			int32_t type;
			memcpy(&type, data, sizeof(type));
			pipe.kind = type == 0 || type == 4 ? Pipe::PDP : Pipe::STREAM;
		}
		used += take;
	}
	in.erase(in.begin(), in.begin() + used);
	return ok;
}

void Session::ReceiveDatagrams(Pipe &pipe, const char *data, size_t size) {
	if (size < 1)
		return;
	if (data[0] == 'R') {
		if (!pipe.client && pipe.kind == Pipe::UNKNOWN && size >= 1 + RELAY_INIT_SIZE) {
			int32_t type;
			memcpy(&type, data + 1, sizeof(type));
			pipe.kind = type == 0 || type == 4 ? Pipe::PDP : Pipe::STREAM;
			pipe.started = true;
		}
		pipe.toTcp.insert(pipe.toTcp.end(), data + 1, data + size);
		return;
	}
	// The last one is the new one.
	size_t pos = 1;
	while (size - pos >= 8) {
		uint32_t seq, len;
		memcpy(&seq, data + pos, 4);
		memcpy(&len, data + pos + 4, 4);
		pos += 8;
		if (len > size - pos || len < RELAY_PDP_HEADER_SIZE)
			return;
		ReceiveDatagram(pipe, seq, std::string(data + pos, len), pos + len < size);
		pos += len;
	}
}

void Session::ReceiveDatagram(Pipe &pipe, uint32_t seq, std::string data, bool repeat) {
	if (seq < pipe.nextSeq) {
		// Already had it, unless it was given up on.
		if (pipe.skipped.erase(seq)) {
			pipe.toTcp.insert(pipe.toTcp.end(), data.begin(), data.end());
			pipe.late++;
		}
		return;
	}
	if (seq - pipe.nextSeq > MAX_SEQ_GAP || !pipe.held.emplace(seq, Pipe::Held{ std::move(data), GetTickCount64() }).second)
		return;
	pipe.received++;
	if (repeat)
		pipe.repaired++;
}

// Passes on the datagrams whose turn it is.
void Session::ReleaseHeld(Pipe &pipe) {
	if (!pipe.started)
		return;
	while (!pipe.held.empty()) {
		auto first = pipe.held.begin();
		if (first->first != pipe.nextSeq) {
			if (GetTickCount64() - first->second.arrived < REORDER_WAIT_MS)
				return;
			for (uint32_t seq = pipe.nextSeq; seq < first->first; seq++)
				pipe.skipped.insert(seq);
			if (pipe.nextSeq > MAX_SEQ_GAP)
				pipe.skipped.erase(pipe.skipped.begin(), pipe.skipped.lower_bound(pipe.nextSeq - MAX_SEQ_GAP));
		}
		const std::string &data = first->second.data;
		pipe.toTcp.insert(pipe.toTcp.end(), data.begin(), data.end());
		ULONGLONG released = GetTickCount64();
		if (pipe.lastRelease != 0)
			pipe.longestGap = std::max(pipe.longestGap, (int)(released - pipe.lastRelease));
		pipe.lastRelease = released;
		pipe.nextSeq = first->first + 1;
		pipe.held.erase(first);
	}
}

// Steam -> TCP. New messages are only taken once the last ones have gone out.
void Session::PumpToTcp(Pipe &pipe) {
	ISteamNetworkingSockets *net = SteamNetworkingSockets();
	while (true) {
		while (pipe.toTcpOffset < pipe.toTcp.size()) {
			int n = send(pipe.tcp, pipe.toTcp.data() + pipe.toTcpOffset, (int)(pipe.toTcp.size() - pipe.toTcpOffset), 0);
			if (n > 0) {
				pipe.toTcpOffset += n;
			} else if (WSAGetLastError() == WSAEWOULDBLOCK) {
				return;
			} else {
				ClosePipe(pipe, false);
				return;
			}
		}
		pipe.toTcp.clear();
		pipe.toTcpOffset = 0;

		if (pipe.datagrams) {
			ReleaseHeld(pipe);
			if (!pipe.toTcp.empty())
				continue;
		}

		SteamNetworkingMessage_t *msgs[32];
		int count = net->ReceiveMessagesOnConnection(pipe.conn, msgs, 32);
		if (count <= 0)
			return;
		for (int i = 0; i < count; i++) {
			const char *data = (const char *)msgs[i]->m_pData;
			if (pipe.datagrams)
				ReceiveDatagrams(pipe, data, msgs[i]->m_cbSize);
			else
				pipe.toTcp.insert(pipe.toTcp.end(), data, data + msgs[i]->m_cbSize);
			msgs[i]->Release();
		}
	}
}

// Friends who are hosting. Those whose PPSSPP doesn't say what it's doing are listed too.
void Session::SendFriends() {
	std::string all;
	int listed = 0;
	int count = SteamFriends()->GetFriendCount(k_EFriendFlagImmediate);
	for (int i = 0; i < count; i++) {
		CSteamID id = SteamFriends()->GetFriendByIndex(i, k_EFriendFlagImmediate);
		FriendGameInfo_t game;
		if (!SteamFriends()->GetFriendGamePlayed(id, &game) || game.m_gameID.AppID() != SPACEWAR_APP_ID)
			continue;
		std::string role = SteamFriends()->GetFriendRichPresence(id, "ppsspp_role");
		if (role.empty())
			SteamFriends()->RequestFriendRichPresence(id);
		else if (role != "host")
			continue;
		unsigned long long lobby = game.m_steamIDLobby.IsValid() ? game.m_steamIDLobby.ConvertToUint64() : 0;
		all += "\nfriend " + std::to_string(id.ConvertToUint64()) + " " + std::to_string(lobby) + (role.empty() ? " 0 " : " 1 ") + Clean(SteamFriends()->GetFriendPersonaName(id)) + "\t" + Clean(SteamFriends()->GetFriendRichPresence(id, "ppsspp_title"));
		listed++;
	}
	OutList("friends " + std::to_string(listed) + all, lastFriendsText_);
}

// Friends the host can invite, those with PPSSPP open first.
void Session::SendOnline() {
	std::vector<std::string> playing, others;
	int count = role_ == ROLE_HOST ? SteamFriends()->GetFriendCount(k_EFriendFlagImmediate) : 0;
	for (int i = 0; i < count; i++) {
		CSteamID id = SteamFriends()->GetFriendByIndex(i, k_EFriendFlagImmediate);
		if (SteamFriends()->GetFriendPersonaState(id) == k_EPersonaStateOffline)
			continue;
		FriendGameInfo_t game;
		bool here = SteamFriends()->GetFriendGamePlayed(id, &game) && game.m_gameID.AppID() == SPACEWAR_APP_ID;
		(here ? playing : others).push_back("\non " + std::to_string(id.ConvertToUint64()) + " " + Clean(SteamFriends()->GetFriendPersonaName(id)));
	}
	playing.insert(playing.end(), others.begin(), others.end());
	if (playing.size() > MAX_ONLINE_FRIENDS)
		playing.resize(MAX_ONLINE_FRIENDS);
	std::string all = "online " + std::to_string(playing.size());
	for (const auto &l : playing)
		all += l;
	OutList(all, lastOnlineText_);
}

void Session::SendPeers() {
	std::string all = "peers " + std::to_string(peers_.size());
	for (const Peer &p : peers_)
		all += "\npeer " + std::to_string((int)p.up) + " " + std::to_string(p.ping) + " " + std::to_string(p.loss) + " " + std::to_string(p.build) + " " + p.gameId + " " + Clean(SteamFriends()->GetFriendPersonaName(p.id)) + "\t" + p.gameTitle;
	OutList(all, lastPeersText_);
}

void Session::SendStatus() {
	int members = 1;
	for (const Peer &p : peers_)
		members += p.up ? 1 : 0;
	std::string hostName = hostId_.IsValid() ? Clean(SteamFriends()->GetFriendPersonaName(hostId_)) : "";
	OutList("status " + std::to_string((int)role_) + " " + std::to_string(members) + " " + hostName, lastStatus_);
}

// For finding out afterwards what a session was like.
void Session::LogStatistics() {
	std::string text;
	for (const Peer &p : peers_) {
		if (p.up)
			text += "ping " + std::to_string(p.ping) + " ms, loss " + std::to_string(std::max(p.loss, 0)) + "%, " + (p.relayed ? "relayed" : "direct") + "; ";
	}
	for (auto &pipe : pipes_) {
		if (pipe->received == 0)
			continue;
		text += "datagrams " + std::to_string(pipe->received) + ", repeated " + std::to_string(pipe->repaired) + ", late " + std::to_string(pipe->late) + ", longest gap " + std::to_string(pipe->longestGap) + " ms; ";
		pipe->longestGap = 0;
	}
	if (!text.empty())
		Log("stats: " + text);
}

void Session::Pump() {
	SteamAPI_RunCallbacks();
	AcceptLocal();
	for (auto &pipe : pipes_) {
		if (!pipe->dead)
			PumpPipe(*pipe);
	}
	PumpPeers();
	pipes_.erase(std::remove_if(pipes_.begin(), pipes_.end(), [](const std::unique_ptr<Pipe> &p) { return p->dead; }), pipes_.end());

	ULONGLONG now = GetTickCount64();
	// Going through the friends takes time from the game's data.
	if (now - lastFriends_ > (pipes_.empty() ? 3000 : 10000)) {
		lastFriends_ = now;
		SendFriends();
		SendOnline();
	}
	if (now - lastStatusSent_ >= 50) {
		lastStatusSent_ = now;
		SendPeers();
		SendStatus();
	}
	if (now - lastStatistics_ > 10000) {
		lastStatistics_ = now;
		if (!pipes_.empty())
			LogStatistics();
	}

	// Local data ends the wait at once. Steam has nothing to wait on, so while a game is connected its
	// side is looked at every half millisecond, which takes a high resolution timer.
	LARGE_INTEGER due;
	due.QuadPart = pipes_.empty() ? (role_ == ROLE_NONE ? -100000 : -20000) : -5000;  // In 100 ns.
	if (timer_ && SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE)) {
		HANDLE handles[] = { socketEvent_, timer_ };
		WaitForMultipleObjects(2, handles, FALSE, 100);
	} else {
		WaitForSingleObject(socketEvent_, pipes_.empty() ? 10 : 1);
	}
}

void ReadInput() {
	HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
	std::string pending;
	char buf[512];
	DWORD got = 0;
	while (ReadFile(in, buf, sizeof(buf), &got, nullptr) && got > 0) {
		pending.append(buf, got);
		size_t nl;
		while ((nl = pending.find('\n')) != std::string::npos) {
			std::string line = pending.substr(0, nl);
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			pending.erase(0, nl + 1);
			std::lock_guard<std::mutex> guard(g_inputMutex);
			g_input.push_back(line);
		}
	}
	std::lock_guard<std::mutex> guard(g_inputMutex);
	g_inputClosed = true;
}

}  // namespace

int main(int argc, char **argv) {
	if (argc > 1 && !strcmp(argv[1], "--update"))
		return RunUpdate();

	// Runs as Spacewar, Valve's test app that every Steam account can use.
	SetEnvironmentVariableA("SteamAppId", "480");
	SetEnvironmentVariableA("SteamGameId", "480");

	WSADATA wsa;
	WSAStartup(MAKEWORD(2, 2), &wsa);

	if (!SteamAPI_Init()) {
		Out("fail");
		return 1;
	}
	Log(std::string("initialized as app ") + std::to_string(SteamUtils()->GetAppID()) + ", user " + SteamFriends()->GetPersonaName());
	Out("ready");
	Out(std::string("name ") + Clean(SteamFriends()->GetPersonaName()));

	std::thread reader(ReadInput);
	reader.detach();

	{
		Session session;
		while (true) {
			std::deque<std::string> commands;
			bool closed;
			{
				std::lock_guard<std::mutex> guard(g_inputMutex);
				commands.swap(g_input);
				closed = g_inputClosed;
			}
			for (auto &c : commands)
				session.Command(c);
			if (closed || session.SteamQuit())
				break;
			session.Pump();
		}
	}
	// Lets the "session over" messages get out.
	for (int i = 0; i < 20; i++) {
		SteamAPI_RunCallbacks();
		Sleep(10);
	}
	SteamAPI_Shutdown();
	return 0;
}
