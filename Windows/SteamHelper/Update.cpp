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

// Installs an update that PPSSPP has downloaded and checked (UI/SteamUpdate.cpp):
//
//   PPSSPPSteam.exe --update <PPSSPP's process ID> <zip> <PPSSPP's folder> <0, or 1 if elevated>
//
// PPSSPP runs a copy in a temporary folder, since this replaces PPSSPPSteam.exe too. It waits for
// PPSSPP to quit, unpacks the zip next to the installed files, and then moves the new ones into place.
// Only files that are in the zip are touched, so settings and saves stay.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>

#include <filesystem>
#include <string>
#include <vector>

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "user32.lib")

namespace fs = std::filesystem;

namespace {

const wchar_t *EXE_NAME = L"PPSSPPWindows64.exe";

bool Run(std::wstring commandLine) {
	STARTUPINFOW si{};
	si.cb = sizeof(si);
	PROCESS_INFORMATION pi{};
	if (!CreateProcessW(nullptr, &commandLine[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
		return false;
	DWORD exitCode = 1;
	if (WaitForSingleObject(pi.hProcess, 120000) == WAIT_OBJECT_0)
		GetExitCodeProcess(pi.hProcess, &exitCode);
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	return exitCode == 0;
}

// The helper can take a moment longer to quit than PPSSPP, and virus scanners open new files.
bool MoveWithRetries(const fs::path &from, const fs::path &to) {
	for (int i = 0; i < 40; i++) {
		if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING))
			return true;
		Sleep(250);
	}
	return false;
}

// Moves the files in the backup to where they were. False if some couldn't be.
bool RestoreBackup(const fs::path &backup, const fs::path &target) {
	std::error_code ec;
	std::vector<fs::path> files;
	for (const auto &entry : fs::recursive_directory_iterator(backup, ec)) {
		if (entry.is_regular_file())
			files.push_back(entry.path().lexically_relative(backup));
	}
	bool ok = !ec;
	for (const fs::path &file : files)
		ok = MoveWithRetries(backup / file, target / file) && ok;
	return ok;
}

// Returns what went wrong, or an empty string.
std::wstring Install(const fs::path &zip, const fs::path &target) {
	// On the same drive as the target, so that moving can't fail halfway through a file.
	const fs::path unpacked = target / L"update.tmp";
	const fs::path backup = unpacked / L"backup";
	std::error_code ec;
	// Left by an update that was cut short.
	if (fs::exists(backup, ec) && !RestoreBackup(backup, target))
		return L"can't put back the files in update.tmp\\backup";
	fs::remove_all(unpacked, ec);
	if (!fs::create_directory(unpacked, ec))
		return L"can't write to the folder";

	wchar_t system[MAX_PATH];
	GetSystemDirectoryW(system, MAX_PATH);
	const std::wstring tar = std::wstring(system) + L"\\tar.exe";
	if (!Run(L"\"" + tar + L"\" -xf \"" + zip.wstring() + L"\" -C \"" + unpacked.wstring() + L"\"")) {
		fs::remove_all(unpacked, ec);
		return L"can't unpack the download";
	}
	const fs::path source = unpacked / L"PPSSPP-Steam";
	if (!fs::exists(source / EXE_NAME, ec)) {
		fs::remove_all(unpacked, ec);
		return L"the download is incomplete";
	}

	// The programs first: if one is still in use, nothing has changed yet.
	std::vector<fs::path> files;
	for (const auto &entry : fs::recursive_directory_iterator(source, ec)) {
		if (!entry.is_regular_file())
			continue;
		fs::path relative = entry.path().lexically_relative(source);
		if (relative == EXE_NAME)
			files.insert(files.begin(), relative);
		else if (relative.extension() == L".exe" || relative.extension() == L".dll")
			files.insert(files.begin() + (files.empty() || files[0] != EXE_NAME ? 0 : 1), relative);
		else
			files.push_back(relative);
	}
	if (ec || files.empty())
		return L"can't read the unpacked files";

	// What's replaced goes to a backup, which is put back if something fails.
	std::wstring failed;
	for (const fs::path &file : files) {
		fs::create_directories((target / file).parent_path(), ec);
		fs::create_directories((backup / file).parent_path(), ec);
		if (fs::exists(target / file, ec) && !MoveWithRetries(target / file, backup / file)) {
			failed = L"can't replace " + file.wstring();
			break;
		}
		if (!MoveWithRetries(source / file, target / file)) {
			failed = L"can't write " + file.wstring();
			break;
		}
	}
	if (!failed.empty()) {
		// Without the backup there'd be nothing left of the files that couldn't be put back.
		if (!RestoreBackup(backup, target))
			return failed + L"\nThe old files are in update.tmp\\backup";
	} else {
		// If it can't all be deleted, it mustn't be taken for the backup of an unfinished update.
		MoveWithRetries(backup, unpacked / L"old");
	}
	fs::remove_all(unpacked, ec);
	return failed;
}

}  // namespace

int RunUpdate() {
	int argc = 0;
	wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
	if (!argv || argc < 6)
		return 2;
	const DWORD pid = wcstoul(argv[2], nullptr, 10);
	const fs::path zip = argv[3];
	const fs::path target = argv[4];
	const bool elevated = !wcscmp(argv[5], L"1");

	// Two at once would delete each other's files. The first one opens PPSSPP again. Closed when we quit.
	SetLastError(0);
	if (!CreateMutexW(nullptr, FALSE, L"PPSSPPSteamUpdate") || GetLastError() == ERROR_ALREADY_EXISTS)
		return 4;

	if (HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid)) {
		DWORD result = WaitForSingleObject(process, 60000);
		CloseHandle(process);
		if (result != WAIT_OBJECT_0)
			return 3;
	}

	std::wstring error = Install(zip, target);
	std::error_code ec;
	fs::remove(zip, ec);
	if (!error.empty()) {
		std::wstring text = L"PPSSPP g\u00fcncellenemedi, eski s\u00fcr\u00fcm duruyor.\nPPSSPP couldn't be updated, the old version is still there.\n\n" + error;
		MessageBoxW(nullptr, text.c_str(), L"PPSSPP", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
	}
	const std::wstring exe = (target / EXE_NAME).wstring();
	if (elevated) {
		// Explorer starts it without our administrator rights.
		ShellExecuteW(nullptr, L"open", L"explorer.exe", (L"\"" + exe + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
	} else {
		ShellExecuteW(nullptr, L"open", exe.c_str(), nullptr, target.c_str(), SW_SHOWNORMAL);
	}
	return error.empty() ? 0 : 1;
}
