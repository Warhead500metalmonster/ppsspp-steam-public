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

#include "UI/SteamUpdate.h"

#if !defined(USE_STEAM)

namespace SteamUpdate {
void Update() {}
SteamUpdateState State() { return SteamUpdateState::None; }
int NewBuild() { return 0; }
void Install() {}
void Dismiss() {}
}

#else

#include <cstdio>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include "Common/Crypto/sha256.h"
#include "Common/Data/Encoding/Utf8.h"
#include "Common/Data/Format/JSONReader.h"
#include "Common/Data/Text/I18n.h"
#include "Common/File/FileUtil.h"
#include "Common/File/Path.h"
#include "Common/Log.h"
#include "Common/Net/HTTPRequest.h"
#include "Common/StringUtils.h"
#include "Common/System/OSD.h"
#include "Common/System/Request.h"
#include "Common/TimeUtil.h"
#include "Core/Config.h"
#include "UI/SteamIntegration.h"

namespace {

#define RELEASES_URL "https://github.com/Warhead500metalmonster/ppsspp-steam-public/releases/"

SteamUpdateState g_state = SteamUpdateState::None;
double g_nextCheck = 0.0;
// When to install by itself, 0 if it isn't going to.
double g_installAt = 0.0;

const double CHECK_EVERY = 6 * 60 * 60.0;
// After this long, restarting would get in the way.
const double AUTO_INSTALL_WITHIN = 120.0;
const int MAX_AUTO_TRIES = 2;
int g_newBuild = 0;
std::string g_sha256;

int InstalledBuild() {
	int build = 0;
	return sscanf(PPSSPP_GIT_VERSION, "steam-%d-", &build) == 1 ? build : 0;
}

std::wstring TempDir() {
	wchar_t temp[MAX_PATH + 1];
	GetTempPathW(MAX_PATH + 1, temp);
	return std::wstring(temp) + L"PPSSPPSteamUpdate\\";
}

std::wstring ZipPath() {
	return TempDir() + L"PPSSPP-Steam.zip";
}

std::wstring ExeDir() {
	wchar_t path[MAX_PATH];
	std::wstring w(path, GetModuleFileNameW(nullptr, path, MAX_PATH));
	return w.substr(0, w.find_last_of(L"\\/") + 1);
}

// SHA-256 of a file in hex, empty if it can't be read.
std::string HashFile(const Path &path) {
	FILE *f = File::OpenCFile(path, "rb");
	if (!f) {
		return "";
	}
	sha256_context ctx;
	sha256_starts(&ctx);
	std::string buf(65536, '\0');
	size_t got;
	while ((got = fread(&buf[0], 1, buf.size(), f)) > 0) {
		sha256_update(&ctx, (const uint8_t *)buf.data(), (uint32_t)got);
	}
	fclose(f);
	uint8_t digest[32];
	sha256_finish(&ctx, digest);
	std::string hex;
	for (uint8_t b : digest) {
		hex += StringFromFormat("%02x", b);
	}
	return hex;
}

void ZipDownloaded(http::Request &request) {
	const Path zip(ConvertWStringToUTF8(ZipPath()));
	if (request.ResultCode() != 200 || HashFile(zip) != g_sha256) {
		ERROR_LOG(Log::System, "Update: downloading build %d failed (%d)", g_newBuild, request.ResultCode());
		File::Delete(zip);
		g_state = SteamUpdateState::Failed;
		return;
	}
	INFO_LOG(Log::System, "Update: build %d is ready", g_newBuild);
	g_state = SteamUpdateState::Ready;
}

void InfoDownloaded(http::Request &request) {
	if (request.ResultCode() != 200) {
		WARN_LOG(Log::System, "Update: couldn't check for a new version (%d)", request.ResultCode());
		return;
	}
	std::string data;
	request.buffer().TakeAll(&data);
	json::JsonReader reader(data.c_str(), data.size());
	const json::JsonGet root = reader.root();
	if (!root) {
		return;
	}
	const int build = root.getInt("build", 0);
	if (build <= InstalledBuild() || !root.getString("sha256", &g_sha256) || g_sha256.size() != 64) {
		return;
	}
	g_newBuild = build;
	CreateDirectoryW(TempDir().c_str(), nullptr);
	const Path zip(ConvertWStringToUTF8(ZipPath()));
	if (HashFile(zip) == g_sha256) {
		// Downloaded before, but not installed.
		g_state = SteamUpdateState::Ready;
		return;
	}
	g_state = SteamUpdateState::Downloading;
	const std::string url = StringFromFormat(RELEASES_URL "download/steam-%d/PPSSPP-Steam.zip", build);
	g_DownloadManager.StartDownload(url, zip, http::RequestFlags::Default, nullptr, "update", &ZipDownloaded);
}

bool CanWriteTo(const std::wstring &dir) {
	const std::wstring test = dir + L"update.test";
	HANDLE file = CreateFileW(test.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
	if (file == INVALID_HANDLE_VALUE) {
		return false;
	}
	CloseHandle(file);
	return true;
}

// An installer (Windows/SteamHelper/Update.cpp) is at work: PPSSPP was opened again before it was done.
bool Installing() {
	HANDLE mutex = OpenMutexW(SYNCHRONIZE, FALSE, L"PPSSPPSteamUpdate");
	if (mutex) {
		CloseHandle(mutex);
		return true;
	}
	// One with administrator rights may not let us open it.
	return GetLastError() == ERROR_ACCESS_DENIED;
}

// How often this build has been installed by itself. If that doesn't end with it running, something is
// wrong, and trying at every start would keep PPSSPP from opening.
int AutoTries(bool addOne) {
	const Path path(ConvertWStringToUTF8(TempDir() + L"tries.txt"));
	int build = 0, tries = 0;
	if (FILE *f = File::OpenCFile(path, "rb")) {
		if (fscanf(f, "%d %d", &build, &tries) != 2 || build != g_newBuild) {
			tries = 0;
		}
		fclose(f);
	}
	if (addOne) {
		tries++;
		if (FILE *f = File::OpenCFile(path, "wb")) {
			fprintf(f, "%d %d", g_newBuild, tries);
			fclose(f);
		}
	}
	return tries;
}

// Called when a download is ready.
void PlanInstall(double now) {
	if (now > AUTO_INSTALL_WITHIN || Installing() || !CanWriteTo(ExeDir()) || AutoTries(false) >= MAX_AUTO_TRIES) {
		return;
	}
	g_installAt = now + 3.0;
	g_OSD.Show(OSDType::MESSAGE_INFO, T(I18NCat::NETWORKING, "SteamUpdateInstalling", "Installing a new version, PPSSPP will open again"), 5.0f);
}

}  // namespace

namespace SteamUpdate {

void Update() {
	const double now = time_now_d();
	static bool planned = false;
	if (g_state == SteamUpdateState::Ready && !planned) {
		planned = true;
		PlanInstall(now);
	}
	if (g_installAt != 0.0 && now >= g_installAt) {
		// This only runs in the main menu. If something else was opened meanwhile, leave it to the button.
		const bool missed = now > g_installAt + 1.0;
		g_installAt = 0.0;
		if (!missed && g_state == SteamUpdateState::Ready && g_Steam.GetStatus().role == SteamSessionRole::None) {
			AutoTries(true);
			Install();
		}
		return;
	}

	if (now < g_nextCheck || !g_Config.bCheckForNewVersion || InstalledBuild() == 0) {
		return;
	}
	g_nextCheck = now + CHECK_EVERY;
	if (g_state == SteamUpdateState::Downloading || g_state == SteamUpdateState::Ready) {
		return;
	}
	g_DownloadManager.StartDownload(RELEASES_URL "latest/download/update.json", Path(), http::RequestFlags::Default, nullptr, "update check", &InfoDownloaded);
}

SteamUpdateState State() {
	return g_state;
}

int NewBuild() {
	return g_newBuild;
}

void Dismiss() {
	g_installAt = 0.0;
	g_state = SteamUpdateState::None;
}

void Install() {
	if (g_state != SteamUpdateState::Ready || Installing()) {
		return;
	}
	// The installer replaces PPSSPPSteam.exe too, so it runs from a copy.
	const std::wstring target = ExeDir();
	const std::wstring installer = TempDir() + L"PPSSPPSteam.exe";
	const bool elevate = !CanWriteTo(target);
	bool ok = CopyFileW((target + L"PPSSPPSteam.exe").c_str(), installer.c_str(), FALSE) &&
		CopyFileW((target + L"steam_api64.dll").c_str(), (TempDir() + L"steam_api64.dll").c_str(), FALSE);
	if (ok) {
		// A backslash before the closing quote would escape it.
		const std::wstring params = L"--update " + std::to_wstring(GetCurrentProcessId()) + L" \"" + ZipPath() + L"\" \"" +
			target.substr(0, target.size() - 1) + L"\" " + (elevate ? L"1" : L"0");
		const std::wstring dir = TempDir();
		SHELLEXECUTEINFOW info{ sizeof(info) };
		info.lpVerb = elevate ? L"runas" : L"open";
		info.lpFile = installer.c_str();
		info.lpParameters = params.c_str();
		info.lpDirectory = dir.c_str();
		info.nShow = SW_HIDE;
		ok = ShellExecuteExW(&info) != FALSE;
	}
	if (!ok) {
		WARN_LOG(Log::System, "Update: couldn't start the installer (%lu)", GetLastError());
		g_OSD.Show(OSDType::MESSAGE_ERROR, T(I18NCat::NETWORKING, "SteamUpdateFailed", "The update couldn't be installed"), 6.0f);
		return;
	}
	System_ExitApp();
}

}  // namespace SteamUpdate

#endif
