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
#include "Common/UI/ScrollView.h"
#include "UI/PauseScreen.h"
#include "UI/SteamScreen.h"

void SteamPanel::Refresh() {
	SteamStatus status = g_Steam.GetStatus();
	std::string key = std::to_string((int)status.role) + (inviting_ ? "i" : "") + (status.needsRestart ? "r" : "");
	for (const auto &f : status.joinable) {
		key += "|" + std::to_string(f.steamId) + "," + std::to_string(f.lobbyId) + "," + f.name + "," + f.gameTitle;
	}
	if (key != key_ || !text_) {
		key_ = key;
		Rebuild(status);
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

void SteamPanel::Rebuild(const SteamStatus &status) {
	using namespace UI;
	auto n = GetI18NCategory(I18NCat::NETWORKING);
	Clear();
	text_ = Add(new TextView("", new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
	text_->SetSmall(true);
	text_->SetWordWrap();

	if (status.role == SteamSessionRole::None) {
		inviting_ = false;
		Add(new Choice(n->T("SteamHost", "Host a Steam game")))->OnClick.Add([](EventParams &) {
			g_Steam.HostSession();
		});
		for (const auto &f : status.joinable) {
			uint64_t friendId = f.steamId, lobby = f.lobbyId;
			std::string label = ApplySafeSubstitutions(n->T("SteamJoinFriend", "Join %1"), f.name);
			if (!f.gameTitle.empty()) {
				label += " (" + f.gameTitle + ")";
			}
			Add(new Choice(label))->OnClick.Add([friendId, lobby](EventParams &) {
				g_Steam.JoinFriend(friendId, lobby);
			});
		}
		return;
	}
	if (status.needsRestart && restartGame_) {
		Add(new Choice(n->T("SteamRestartButton", "Restart the game to use this session"), ImageID("I_WARNING")))->OnClick.Add([this](EventParams &) {
			restartGame_();
		});
	}
	if (status.role == SteamSessionRole::Host) {
		Add(new Choice(n->T("SteamInvite", "Invite Steam friends")))->OnClick.Add([this](EventParams &) {
			inviting_ = !inviting_;
		});
		// The list as it was when opened, so that it doesn't move while choosing.
		if (inviting_ && status.online.empty()) {
			Add(new TextView(n->T("SteamNobodyOnline", "None of your Steam friends are online"), new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)))->SetSmall(true);
		} else if (inviting_) {
			for (const auto &f : status.online) {
				uint64_t friendId = f.steamId;
				Add(new Choice(ApplySafeSubstitutions(n->T("SteamInviteFriend", "Invite: %1"), f.name)))->OnClick.Add([friendId](EventParams &) {
					g_Steam.InviteFriend(friendId);
				});
			}
		}
	}
	Add(new Choice(n->T("SteamLeave", "Leave the Steam session")))->OnClick.Add([](EventParams &) {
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
