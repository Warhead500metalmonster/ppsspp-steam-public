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

#pragma once

#include <functional>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "Common/File/Path.h"
#include "Common/UI/PopupScreens.h"
#include "Common/UI/View.h"
#include "Common/UI/ViewGroup.h"
#include "UI/SteamIntegration.h"

// Host or join ad hoc play over Steam. The buttons are only rebuilt when they change, since that
// loses the focus; the text about the players is updated in place.
class SteamPanel : public UI::LinearLayout {
public:
	// restartGame is for the button shown when the open game doesn't use the session yet. Without it
	// there's no button.
	explicit SteamPanel(std::function<void()> restartGame = {}) : UI::LinearLayout(ORIENT_VERTICAL, new UI::LinearLayoutParams(UI::FILL_PARENT, UI::WRAP_CONTENT)), restartGame_(std::move(restartGame)) {
		SetSpacing(0.0f);
		Refresh();
	}

	void Update() override {
		Refresh();
		UI::LinearLayout::Update();
	}

private:
	void Refresh();
	static std::string Describe(const SteamStatus &status);
	void Rebuild(const SteamStatus &status);
	void AddChoice(const std::string &id, UI::Choice *choice, std::function<void()> onClick);
	void FindHostGame(const SteamStatus &status);
	std::function<void()> restartGame_;
	UI::TextView *text_ = nullptr;
	// The buttons, by what they do, for keeping the focus over a rebuild.
	std::vector<std::pair<std::string, UI::View *>> choices_;
	bool inviting_ = false;
	// The host's game, if we've played it here too, for a button to open it.
	std::string hostGameId_;
	std::string hostGameTitle_;
	Path hostGamePath_;
	bool hostGameSearched_ = false;
	std::string key_;
};

// The panel on its own, opened from the main menu and the pause menu. Finishes with DR_YES if it
// restarted the game.
class SteamScreen : public UI::PopupScreen {
public:
	SteamScreen();

	const char *tag() const override { return "Steam"; }

protected:
	UI::Size PopupWidth() const override { return 650; }

	void CreatePopupContents(UI::ViewGroup *parent) override;
	void update() override;

private:
	bool restarted_ = false;
};
