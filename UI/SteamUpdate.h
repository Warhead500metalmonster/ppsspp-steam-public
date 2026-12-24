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

// Updates for the Steam version, from the releases of its public GitHub repository. A new version is
// downloaded in the background. It's installed by itself if it's ready while PPSSPP has only just been
// opened. Later than that, or if it takes administrator rights, it waits for the main menu's button.
//
// A build that can update itself has a version like steam-12-abc1234, where 12 is the build number.
// Its release is tagged steam-12, and has PPSSPP-Steam.zip and update.json:
//
//   {"build": 12, "sha256": "<of the zip>"}

enum class SteamUpdateState {
	None,         // Up to date, or not known yet.
	Downloading,
	Ready,        // Install() can be called.
	Failed,
};

namespace SteamUpdate {

// Looks for a new version now and then, and installs it if it's time to. The main menu calls it every
// frame.
void Update();
SteamUpdateState State();
int NewBuild();
// Starts the installer and quits PPSSPP, which starts again when it's done.
void Install();
void Dismiss();

}  // namespace SteamUpdate
