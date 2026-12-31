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

#include "Common/Data/Text/I18n.h"
#include "Common/StringUtils.h"
#include "Common/System/System.h"
#include "Common/UI/Root.h"
#include "Common/UI/ScrollView.h"
#include "Core/System.h"
#include "Core/Util/RecentFiles.h"
#include "UI/GameInfoCache.h"
#include "UI/PauseScreen.h"
#include "UI/SteamScreen.h"

// Looks for the game the host has open among those played here. Their info loads in the background, so
// this may take a few calls.
void SteamPanel::FindHostGame(const SteamStatus &status) {
	std::string id, title;
	if (status.role == SteamSessionRole::Client && !status.peers.empty() && status.peers[0].connected && !PSP_IsInited()) {
		id = status.peers[0].gameId;
		title = status.peers[0].gameTitle;
	}
	if (id != hostGameId_) {
		hostGameId_ = id;
		hostGamePath_.clear();
		hostGameSearched_ = false;
	}
	hostGameTitle_ = title.empty() ? id : title;
	if (id.empty() || hostGameSearched_) {
		return;
	}
	bool allReady = true;
	for (const std::string &file : g_recentFiles.GetRecentFiles()) {
		const Path path(file);
		std::shared_ptr<GameInfo> info = g_gameInfoCache->GetInfo(nullptr, path, GameInfoFlags::PARAM_SFO);
		if (!info->Ready(GameInfoFlags::PARAM_SFO)) {
			allReady = false;
			continue;
		}
		std::lock_guard<std::mutex> guard(info->lock);
		if (info->id == id) {
			hostGamePath_ = path;
			hostGameSearched_ = true;
			return;
		}
	}
	hostGameSearched_ = allReady;
}

void SteamPanel::Refresh() {
	SteamStatus status = g_Steam.GetStatus();
	FindHostGame(status);
	std::string key = std::to_string((int)status.role) + (inviting_ ? "i" : "") + (status.needsRestart ? "r" : "");
	key += "|" + hostGamePath_.ToString();
	if (inviting_ && status.online.empty()) {
		key += "e";
	}
	// Only listed then. A rebuild for nothing would move the others around.
	const std::vector<SteamFriend> joinable = status.role == SteamSessionRole::None ? status.joinable : std::vector<SteamFriend>();
	for (const auto &f : joinable) {
		key += "|" + std::to_string(f.steamId) + "," + std::to_string(f.lobbyId) + "," + f.name + "," + f.gameTitle;
	}
	if (key != key_ || !text_) {
		key_ = key;
		std::string focused;
		for (const auto &[id, view] : choices_) {
			if (view->HasFocus()) {
				focused = id;
			}
		}
		Rebuild(status);
		if (!focused.empty() && !choices_.empty()) {
			UI::View *next = choices_[0].second;
			for (const auto &[id, view] : choices_) {
				if (id == focused) {
					next = view;
				}
			}
			UI::SetFocusedView(next, UI::FocusFlags::CAUSE_RESTORE);
		}
	}
	std::string text = Describe(status);
	if (text != text_->GetText()) {
		text_->SetText(text);
	}
}

std::string SteamPanel::Describe(const SteamStatus &status) {
	auto n = GetI18NCategory(I18NCat::NETWORKING);
	std::string text;
	switch (status.role) {
	case SteamSessionRole::Host:
		text = ApplySafeSubstitutions(n->T("SteamHostStatus", "Hosting a Steam lobby (%1 players). Start the game; friends join from here or via Steam."), status.players);
		break;
	case SteamSessionRole::Client:
		text = ApplySafeSubstitutions(n->T("SteamClientStatus", "In %1's Steam lobby. Start the same game and enter its multiplayer mode."), status.hostName);
		break;
	case SteamSessionRole::Starting:
		text = n->T("SteamStarting", "Connecting to Steam...");
		break;
	default:
		if (status.initialized) {
			text = n->T("SteamIdle", "Play ad hoc with Steam friends, no port forwarding needed. Friends who are hosting show up here.");
		} else {
			text = n->T("SteamOff", "Not connected to Steam. Start Steam and log in.");
		}
		break;
	}
	for (const SteamPeer &peer : status.peers) {
		text += "\n" + peer.name + ": ";
		if (!peer.connected) {
			text += n->T("SteamPeerConnecting", "connecting...");
			continue;
		}
		text += n->T("SteamPeerConnected", "connected");
		if (peer.ping >= 0) {
			text += ", " + std::to_string(peer.ping) + " ms";
		}
		if (peer.loss > 0) {
			text += ", " + ApplySafeSubstitutions(n->T("SteamPeerLoss", "%1 packet loss"), std::to_string(peer.loss) + "%");
		}
		if (SteamIntegration::Build() != 0 && peer.build < SteamIntegration::Build()) {
			text += std::string(", ") + std::string(n->T("SteamPeerOldVersion", "older PPSSPP version"));
		}
		if (peer.gameId.empty()) {
			text += std::string(", ") + std::string(n->T("SteamPeerNoGame", "no game open"));
		} else {
			text += ", " + peer.gameTitle + " (" + peer.gameId + ")";
		}
	}
	return text;
}

void SteamPanel::AddChoice(const std::string &id, UI::Choice *choice, std::function<void()> onClick) {
	Add(choice)->OnClick.Add([onClick](UI::EventParams &) {
		onClick();
	});
	choices_.emplace_back(id, choice);
}

void SteamPanel::Rebuild(const SteamStatus &status) {
	using namespace UI;
	auto n = GetI18NCategory(I18NCat::NETWORKING);
	Clear();
	choices_.clear();
	text_ = Add(new TextView("", new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
	text_->SetSmall(true);
	text_->SetWordWrap();

	if (status.role == SteamSessionRole::None) {
		inviting_ = false;
		AddChoice("host", new Choice(n->T("SteamHost", "Host a Steam game")), []() {
			g_Steam.HostSession();
		});
		for (const auto &f : status.joinable) {
			uint64_t friendId = f.steamId, lobby = f.lobbyId;
			std::string label = ApplySafeSubstitutions(n->T("SteamJoinFriend", "Join %1"), f.name);
			if (!f.gameTitle.empty()) {
				label += " (" + f.gameTitle + ")";
			}
			AddChoice(std::to_string(friendId), new Choice(label), [friendId, lobby]() {
				g_Steam.JoinFriend(friendId, lobby);
			});
		}
		return;
	}
	if (status.needsRestart && restartGame_) {
		AddChoice("restart", new Choice(n->T("SteamRestartButton", "Restart the game to use this session"), ImageID("I_WARNING")), [this]() {
			restartGame_();
		});
	}
	if (!hostGamePath_.empty()) {
		const std::string path = hostGamePath_.ToString();
		AddChoice("open", new Choice(ApplySafeSubstitutions(n->T("SteamOpenHostGame", "Open the host's game: %1"), hostGameTitle_), ImageID("I_PLAY")), [path]() {
			// The main screen launches it, and closes what's on top of it.
			System_PostUIMessage(UIMessage::REQUEST_GAME_BOOT, path);
		});
	}
	if (status.role == SteamSessionRole::Host) {
		AddChoice("invite", new Choice(n->T("SteamInvite", "Invite Steam friends")), [this]() {
			inviting_ = !inviting_;
		});
		// The list as it was when opened, so that it doesn't move while choosing.
		if (inviting_ && status.online.empty()) {
			Add(new TextView(n->T("SteamNobodyOnline", "None of your Steam friends are online"), new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)))->SetSmall(true);
		} else if (inviting_) {
			for (const auto &f : status.online) {
				uint64_t friendId = f.steamId;
				AddChoice(std::to_string(friendId), new Choice(ApplySafeSubstitutions(n->T("SteamInviteFriend", "Invite: %1"), f.name)), [friendId]() {
					g_Steam.InviteFriend(friendId);
				});
			}
		}
	}
	AddChoice("leave", new Choice(n->T("SteamLeave", "Leave the Steam session")), []() {
		g_Steam.LeaveSession();
	});
}

SteamScreen::SteamScreen() : UI::PopupScreen(T(I18NCat::NETWORKING, "Steam multiplayer"), T(I18NCat::DIALOG, "Back")) {
	g_Steam.EnsureInit(true);
}

void SteamScreen::CreatePopupContents(UI::ViewGroup *parent) {
	using namespace UI;
	ScrollView *scroll = parent->Add(new ScrollView(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, 1.0f)));
	scroll->Add(new SteamPanel([this]() {
		ConfirmAndResetGame(screenManager(), [this]() {
			// Maybe from a popup on top of this one, so not right now.
			restarted_ = true;
		});
	}));
}

void SteamScreen::update() {
	UI::PopupScreen::update();
	if (restarted_) {
		restarted_ = false;
		TriggerFinish(DR_YES);
	}
}
