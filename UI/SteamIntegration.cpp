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

#include "ppsspp_config.h"

#include "UI/SteamIntegration.h"

SteamIntegration g_Steam;

#if !defined(USE_STEAM)

bool SteamIntegration::Available() { return false; }
bool SteamIntegration::EnsureInit(bool quiet) { return false; }
void SteamIntegration::Shutdown() {}
void SteamIntegration::Update() {}
void SteamIntegration::HostSession() {}
void SteamIntegration::JoinFriend(uint64_t friendId, uint64_t lobbyId) {}
void SteamIntegration::InviteFriend(uint64_t friendId) {}
void SteamIntegration::LeaveSession() {}
SteamStatus SteamIntegration::GetStatus() { return SteamStatus(); }
int SteamIntegration::Build() { return 0; }

#else

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <deque>
#include <map>
#include <mutex>
#include <thread>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>

#include "Common/Data/Text/I18n.h"
#include "Common/File/DirListing.h"
#include "Common/File/FileUtil.h"
#include "Common/Log.h"
#include "Common/StringUtils.h"
#include "Common/System/OSD.h"
#include "Common/Thread/ThreadUtil.h"
#include "Common/TimeUtil.h"
#include "Core/Config.h"
#include "Core/ELF/ParamSFO.h"
#include "Core/Instance.h"
#include "Core/System.h"

// Steam runs in PPSSPPSteam.exe (Windows/SteamHelper/SteamHelper.cpp), next to this exe, so that
// Steam Input takes over that process's controller rather than ours. See that file for the protocol.

namespace {

struct Pending {
	OSDType type;
	std::string key;
	std::string extra;
};

std::mutex g_mutex;
SteamStatus g_status;
std::deque<Pending> g_messages;
std::deque<std::string> g_overrides;
// Lists being received from the helper, line by line.
std::vector<SteamFriend> g_joinableIncoming;
std::vector<SteamFriend> g_onlineIncoming;
std::vector<SteamPeer> g_peersIncoming;
size_t g_joinableExpected = 0;
size_t g_onlineExpected = 0;
size_t g_peersExpected = 0;

HANDLE g_process = nullptr;
HANDLE g_toHelper = nullptr;
std::thread g_reader;
bool g_running = false;
// Set by the reader when the helper has quit, for Update() to clean up after it.
std::atomic<bool> g_exited{ false };
// Whether to say so if Steam can't be reached: only if the user asked for it.
std::atomic<bool> g_quiet{ true };
double g_nextAutoConnect = 0.0;
double g_nextGameCheck = 0.0;
std::string g_sentGame;
std::string g_gameId;
std::string g_warnedMismatch;
bool g_needsRestart = false;
std::string g_steamName;
// When each friend who's hosting was last seen doing so.
std::map<uint64_t, double> g_seenHosting;
int g_badChecks = 0;
double g_nextConnectionWarning = 0.0;

// What the helper's messages say. %1 is a name.
struct MessageText {
	const char *key;
	const char *text;
};
const MessageText g_messageTexts[] = {
	{ "SteamLobbyFailed", "Couldn't create a Steam lobby" },
	{ "SteamHosting", "Steam lobby ready. Invite your friends." },
	{ "SteamJoinFailed", "Couldn't join the Steam lobby" },
	{ "SteamPortsBusy", "Steam: ports 27312/27313 are in use. Close the running game and join again." },
	{ "SteamConnecting", "Steam: connecting to %1..." },
	{ "SteamConnected", "Steam: connected to %1. Start the game." },
	{ "SteamHostUnreachable", "Steam: can't reach %1, trying again. Do they have the same PPSSPP version?" },
	{ "SteamHostNoGame", "Steam: %1 hasn't started the game yet" },
	{ "SteamNotAllowed", "Steam: the host didn't accept you. Are you Steam friends?" },
	{ "SteamHostLeft", "The host left the Steam lobby" },
	{ "SteamPlayerJoined", "Steam: %1 joined" },
	{ "SteamPlayerLeft", "Steam: %1 left" },
	{ "SteamInviteSent", "Steam: invited %1" },
	{ "SteamInviteFailed", "Steam: couldn't invite %1" },
	{ "SteamConnectionLost", "The Steam session has ended: the connection to Steam was lost" },
	{ "SteamHelperFailed", "PPSSPPSteam.exe couldn't be started. Your antivirus may be blocking it." },
	{ "SteamNotRunning", "Couldn't connect to Steam. Is Steam running and logged in?" },
};

// Whether the Steam client is running. If it isn't logged in, the helper finds out.
bool SteamRunning() {
	HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (snapshot == INVALID_HANDLE_VALUE) {
		return false;
	}
	PROCESSENTRY32W entry{};
	entry.dwSize = sizeof(entry);
	bool found = false;
	for (BOOL more = Process32FirstW(snapshot, &entry); more && !found; more = Process32NextW(snapshot, &entry)) {
		found = _wcsicmp(entry.szExeFile, L"steam.exe") == 0;
	}
	CloseHandle(snapshot);
	return found;
}

std::wstring ExeDir() {
	wchar_t path[MAX_PATH];
	DWORD len = GetModuleFileNameW(nullptr, path, MAX_PATH);
	std::wstring w(path, len);
	size_t slash = w.find_last_of(L"\\/");
	if (slash != std::wstring::npos)
		w.resize(slash + 1);
	return w;
}

OSDType ParseType(const std::string &s) {
	if (s == "success")
		return OSDType::MESSAGE_SUCCESS;
	if (s == "warning")
		return OSDType::MESSAGE_WARNING;
	if (s == "error")
		return OSDType::MESSAGE_ERROR;
	return OSDType::MESSAGE_INFO;
}

// Splits off the first word of s.
std::string Word(std::string &s) {
	size_t sp = s.find(' ');
	std::string w = s.substr(0, sp);
	s = sp == std::string::npos ? "" : s.substr(sp + 1);
	return w;
}

// Splits "name<tab>title".
void SplitTitle(const std::string &s, std::string *name, std::string *title) {
	size_t tab = s.find('\t');
	*name = s.substr(0, tab);
	*title = tab == std::string::npos ? "" : s.substr(tab + 1);
}

// PSP/SYSTEM/steam_log.txt, for looking into problems after a game.
void WriteSessionLog(const std::string &line) {
	const Path path = GetSysDirectory(DIRECTORY_SYSTEM) / "steam_log.txt";
	File::FileInfo info;
	const bool startOver = File::GetFileInfo(path, &info) && info.size > 1024 * 1024;
	FILE *f = File::OpenCFile(path, startOver ? "wb" : "ab");
	if (!f) {
		return;
	}
	SYSTEMTIME t;
	GetLocalTime(&t);
	fprintf(f, "%04d-%02d-%02d %02d:%02d:%02d [%s] %s\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, PPSSPP_GIT_VERSION, line.c_str());
	fclose(f);
}

void HandleLine(std::string line) {
	std::string cmd = Word(line);
	std::lock_guard<std::mutex> guard(g_mutex);
	if (cmd == "log") {
		INFO_LOG(Log::sceNet, "Steam: %s", line.c_str());
		WriteSessionLog(line);
	} else if (cmd == "ready") {
		INFO_LOG(Log::sceNet, "Steam: helper ready");
		g_status.initialized = true;
	} else if (cmd == "name") {
		g_steamName = line;
	} else if (cmd == "fail") {
		if (!g_quiet) {
			g_messages.push_back({ OSDType::MESSAGE_ERROR, "SteamNotRunning", "" });
		}
	} else if (cmd == "msg") {
		WriteSessionLog(line);
		std::string type = Word(line);
		std::string key = Word(line);
		g_messages.push_back({ ParseType(type), key, line });
	} else if (cmd == "override") {
		g_overrides.push_back(line);
	} else if (cmd == "status") {
		g_status.role = (SteamSessionRole)atoi(Word(line).c_str());
		g_status.players = atoi(Word(line).c_str());
		g_status.hostName = line;
	} else if (cmd == "friends") {
		g_joinableIncoming.clear();
		g_joinableExpected = atoi(line.c_str());
	} else if (cmd == "online") {
		g_onlineIncoming.clear();
		g_onlineExpected = atoi(line.c_str());
	} else if (cmd == "peers") {
		g_peersIncoming.clear();
		g_peersExpected = atoi(line.c_str());
	} else if (cmd == "friend") {
		SteamFriend f;
		f.steamId = strtoull(Word(line).c_str(), nullptr, 10);
		f.lobbyId = strtoull(Word(line).c_str(), nullptr, 10);
		f.hosting = Word(line) == "1";
		SplitTitle(line, &f.name, &f.gameTitle);
		g_joinableIncoming.push_back(f);
	} else if (cmd == "on") {
		SteamFriend f;
		f.steamId = strtoull(Word(line).c_str(), nullptr, 10);
		f.name = line;
		g_onlineIncoming.push_back(f);
	} else if (cmd == "peer") {
		SteamPeer p;
		p.connected = Word(line) == "1";
		p.ping = atoi(Word(line).c_str());
		p.loss = atoi(Word(line).c_str());
		p.build = atoi(Word(line).c_str());
		p.gameId = Word(line);
		if (p.gameId == "-") {
			p.gameId.clear();
		}
		SplitTitle(line, &p.name, &p.gameTitle);
		g_peersIncoming.push_back(p);
	}
	// Lists are taken over once they're complete.
	if (g_joinableIncoming.size() == g_joinableExpected) {
		g_status.joinable = g_joinableIncoming;
	}
	if (g_onlineIncoming.size() == g_onlineExpected) {
		g_status.online = g_onlineIncoming;
	}
	if (g_peersIncoming.size() == g_peersExpected) {
		g_status.peers = g_peersIncoming;
	}
}

void ReaderThread(HANDLE fromHelper) {
	SetCurrentThreadName("SteamHelperRead");
	std::string pending;
	char buf[1024];
	DWORD got = 0;
	while (ReadFile(fromHelper, buf, sizeof(buf), &got, nullptr) && got > 0) {
		pending.append(buf, got);
		size_t nl;
		while ((nl = pending.find('\n')) != std::string::npos) {
			std::string line = pending.substr(0, nl);
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			pending.erase(0, nl + 1);
			HandleLine(line);
		}
	}
	CloseHandle(fromHelper);
	std::lock_guard<std::mutex> guard(g_mutex);
	if (g_status.role != SteamSessionRole::None) {
		g_overrides.push_back("clear");
		g_messages.push_back({ OSDType::MESSAGE_WARNING, "SteamConnectionLost", "" });
	}
	g_status = SteamStatus();
	g_joinableIncoming.clear();
	g_onlineIncoming.clear();
	g_peersIncoming.clear();
	g_joinableExpected = g_onlineExpected = g_peersExpected = 0;
	INFO_LOG(Log::sceNet, "Steam: helper exited");
	g_exited = true;
}

void Send(const std::string &line) {
	if (!g_toHelper)
		return;
	std::string l = line + "\n";
	DWORD written = 0;
	WriteFile(g_toHelper, l.data(), (DWORD)l.size(), &written, nullptr);
}

// Cleans up after a helper that has quit or is about to.
void CloseHelper() {
	if (g_toHelper) {
		// Closing its stdin tells the helper to leave and quit.
		CloseHandle(g_toHelper);
		g_toHelper = nullptr;
	}
	if (WaitForSingleObject(g_process, 3000) == WAIT_TIMEOUT) {
		TerminateProcess(g_process, 0);
	}
	CloseHandle(g_process);
	g_process = nullptr;
	if (g_reader.joinable()) {
		g_reader.join();
	}
	g_running = false;
	g_exited = false;
	g_sentGame.clear();
}

// Says so when a bad connection is what makes the other players stop and jump.
void WarnAboutConnection() {
	const int BAD_PING = 180;
	const int BAD_LOSS = 5;
	const SteamPeer *bad = nullptr;
	const SteamStatus status = g_Steam.GetStatus();
	for (const SteamPeer &peer : status.peers) {
		if (peer.connected && (peer.ping >= BAD_PING || peer.loss >= BAD_LOSS)) {
			bad = &peer;
		}
	}
	// A single bad moment isn't worth a message.
	g_badChecks = bad ? g_badChecks + 1 : 0;
	const double now = time_now_d();
	if (g_badChecks < 5 || now < g_nextConnectionWarning) {
		return;
	}
	g_nextConnectionWarning = now + 90.0;
	auto n = GetI18NCategory(I18NCat::NETWORKING);
	std::string text = ApplySafeSubstitutions(n->T("SteamBadConnection", "The connection to %1 is weak: %2 ms, %3 packet loss"), bad->name, std::to_string(bad->ping), std::to_string(std::max(bad->loss, 0)) + "%");
	g_OSD.Show(OSDType::MESSAGE_WARNING, text, 5.0f, "steam_connection");
}

// A nickname for games made from the Steam name. They can't be relied on to show more than ASCII.
std::string GameNickname(std::string name) {
	const char *const letters[][2] = {
		{ "\xC4\xB1", "i" }, { "\xC4\xB0", "I" }, { "\xC5\x9F", "s" }, { "\xC5\x9E", "S" }, { "\xC4\x9F", "g" }, { "\xC4\x9E", "G" },
		{ "\xC3\xBC", "u" }, { "\xC3\x9C", "U" }, { "\xC3\xB6", "o" }, { "\xC3\x96", "O" }, { "\xC3\xA7", "c" }, { "\xC3\x87", "C" },
	};
	for (const auto &letter : letters) {
		name = ReplaceAll(name, letter[0], letter[1]);
	}
	return SanitizeString(name, StringRestriction::AlphaNumDashUnderscore, 1, 16);
}

// Says so when a friend starts hosting.
void AnnounceHosts(double now) {
	const SteamStatus status = g_Steam.GetStatus();
	for (const SteamFriend &f : status.joinable) {
		if (!f.hosting) {
			continue;
		}
		auto seen = g_seenHosting.find(f.steamId);
		// Not again if they were only gone for a moment.
		const bool isNew = seen == g_seenHosting.end() || now - seen->second > 60.0;
		g_seenHosting[f.steamId] = now;
		if (isNew && status.role == SteamSessionRole::None) {
			auto n = GetI18NCategory(I18NCat::NETWORKING);
			std::string text = ApplySafeSubstitutions(n->T("SteamFriendHosting", "%1 is hosting a game. Open Steam multiplayer to join."), f.name);
			g_OSD.Show(OSDType::MESSAGE_INFO, text, f.gameTitle, 6.0f, "steam_hosting");
		}
	}
}

// Tells the helper (and through it the other players) which game is open, and warns if it's not the
// same as theirs: games only find others with the same disc ID, as a rule.
void UpdateGame() {
	std::string id, title;
	if (PSP_IsInited() && g_paramSFO.IsValid()) {
		id = g_paramSFO.GetValueString("DISC_ID");
		title = g_paramSFO.GetValueString("TITLE");
	}
	for (char &c : title) {
		if ((unsigned char)c < 32) {
			c = ' ';
		}
	}
	g_gameId = id;
	std::string line = "game " + (id.empty() ? "-" : id) + " " + title;
	if (line != g_sentGame) {
		g_sentGame = line;
		Send(line);
	}

	if (id.empty()) {
		return;
	}
	for (const SteamPeer &peer : g_Steam.GetStatus().peers) {
		if (!peer.connected || peer.gameId.empty() || peer.gameId == id) {
			continue;
		}
		std::string mismatch = id + "|" + peer.gameId + "|" + peer.name;
		if (mismatch == g_warnedMismatch) {
			continue;
		}
		g_warnedMismatch = mismatch;
		auto n = GetI18NCategory(I18NCat::NETWORKING);
		g_OSD.Show(OSDType::MESSAGE_WARNING, ApplySafeSubstitutions(n->T("SteamGameMismatch", "%1 has a different game or region open: %2. Yours is %3. You may not find each other."), peer.name, peer.gameId, id), 10.0f, "steam_mismatch");
	}
}

}  // namespace

bool SteamIntegration::Available() {
	return true;
}

bool SteamIntegration::EnsureInit(bool quiet) {
	if (g_running && g_exited) {
		CloseHelper();
	}
	g_quiet = quiet;
	if (g_running) {
		return true;
	}
	if (!SteamRunning()) {
		if (!quiet) {
			std::lock_guard<std::mutex> guard(g_mutex);
			g_messages.push_back({ OSDType::MESSAGE_ERROR, "SteamNotRunning", "" });
		}
		return false;
	}

	std::wstring dir = ExeDir();
	std::wstring exe = dir + L"PPSSPPSteam.exe";
	if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) {
		WARN_LOG(Log::sceNet, "Steam: PPSSPPSteam.exe not found next to PPSSPP");
		if (!quiet) {
			g_OSD.Show(OSDType::MESSAGE_ERROR, "Steam: PPSSPPSteam.exe not found next to PPSSPP");
		}
		return false;
	}

	SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };
	HANDLE outRead, outWrite, inRead, inWrite;
	if (!CreatePipe(&outRead, &outWrite, &sa, 0))
		return false;
	if (!CreatePipe(&inRead, &inWrite, &sa, 0)) {
		CloseHandle(outRead);
		CloseHandle(outWrite);
		return false;
	}
	// Our ends aren't inherited.
	SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);
	SetHandleInformation(inWrite, HANDLE_FLAG_INHERIT, 0);

	STARTUPINFOW si{};
	si.cb = sizeof(si);
	si.dwFlags = STARTF_USESTDHANDLES;
	si.hStdInput = inRead;
	si.hStdOutput = outWrite;
	si.hStdError = outWrite;
	PROCESS_INFORMATION pi{};
	std::wstring cmdLine = L"\"" + exe + L"\"";
	// The helper reads steam_appid.txt from its working directory.
	BOOL ok = CreateProcessW(exe.c_str(), &cmdLine[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi);
	CloseHandle(inRead);
	CloseHandle(outWrite);
	if (!ok) {
		CloseHandle(outRead);
		CloseHandle(inWrite);
		WARN_LOG(Log::sceNet, "Steam: couldn't start PPSSPPSteam.exe (%lu)", GetLastError());
		if (!quiet) {
			std::lock_guard<std::mutex> guard(g_mutex);
			g_messages.push_back({ OSDType::MESSAGE_ERROR, "SteamHelperFailed", "" });
		}
		return false;
	}
	CloseHandle(pi.hThread);
	g_process = pi.hProcess;
	g_toHelper = inWrite;
	g_running = true;
	Send("version " + std::to_string(Build()));
	g_reader = std::thread(ReaderThread, outRead);
	return true;
}

void SteamIntegration::Shutdown() {
	if (!g_running) {
		return;
	}
	CloseHelper();
	g_Config.ClearAdhocOverride();
}

void SteamIntegration::Update() {
	double now = time_now_d();
	if (g_running && g_exited) {
		CloseHelper();
		// Steam may be shutting down, or not be ready yet.
		g_nextAutoConnect = now + 15.0;
	}
	if (!g_running && now >= g_nextAutoConnect) {
		g_nextAutoConnect = now + 5.0;
		if (g_Config.bSteamAutoConnect && PPSSPP_ID <= 1) {
			EnsureInit(true);
		}
	}
	if (!PSP_IsInited()) {
		// The next game starts with the session's settings.
		g_needsRestart = false;
	}
	if (g_running && now >= g_nextGameCheck) {
		g_nextGameCheck = now + 1.0;
		UpdateGame();
		if (PSP_IsInited()) {
			WarnAboutConnection();
		}
		AnnounceHosts(now);
	}

	std::deque<Pending> messages;
	std::deque<std::string> overrides;
	std::string nickname;
	{
		std::lock_guard<std::mutex> guard(g_mutex);
		messages.swap(g_messages);
		overrides.swap(g_overrides);
		if (!overrides.empty()) {
			nickname = GameNickname(g_steamName);
		}
	}

	auto n = GetI18NCategory(I18NCat::NETWORKING);
	for (auto &m : messages) {
		std::string text = m.key + " " + m.extra;
		for (const MessageText &t : g_messageTexts) {
			if (m.key == t.key) {
				text = ApplySafeSubstitutions(n->T(t.key, t.text), m.extra);
			}
		}
		g_OSD.Show(m.type, text, 6.0f);
	}

	for (auto &o : overrides) {
		if (o == "host") {
			g_Config.SetAdhocOverride(true, "127.0.0.1", nickname);
		} else if (o == "client") {
			g_Config.SetAdhocOverride(false, "127.0.0.1", nickname);
		} else {
			g_Config.ClearAdhocOverride();
			g_needsRestart = false;
			continue;
		}
		if (PSP_IsInited()) {
			// Ad hoc settings are read when the game starts its networking.
			g_needsRestart = true;
			g_OSD.Show(OSDType::MESSAGE_WARNING, n->T("SteamRestartGame", "Restart the game so it uses the Steam connection"), 8.0f);
		}
	}
}

void SteamIntegration::HostSession() {
	if (EnsureInit(false)) {
		Send("host");
	}
}

void SteamIntegration::JoinFriend(uint64_t friendId, uint64_t lobbyId) {
	if (EnsureInit(false))
		Send("join " + std::to_string(friendId) + " " + std::to_string(lobbyId));
}

void SteamIntegration::InviteFriend(uint64_t friendId) {
	Send("invite " + std::to_string(friendId));
}

void SteamIntegration::LeaveSession() {
	Send("leave");
}

int SteamIntegration::Build() {
	int build = 0;
	return sscanf(PPSSPP_GIT_VERSION, "steam-%d-", &build) == 1 ? build : 0;
}

SteamStatus SteamIntegration::GetStatus() {
	std::lock_guard<std::mutex> guard(g_mutex);
	SteamStatus status = g_status;
	status.needsRestart = g_needsRestart;
	return status;
}

#endif
