// Copyright (c) 2016- PPSSPP Project.

// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, version 2.0 or later versions.

// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License 2.0 for more details.

// A copy of the GPL 2.0 should have been included with the program.
// If not, see http://www.gnu.org/licenses/

// Official git repository and contact information can be found at
// https://github.com/hrydgard/ppsspp and http://www.ppsspp.org/.

#pragma once

#include <thread>
#include <mutex>

#include "Common/UI/UIScreen.h"
#include "Common/UI/ViewGroup.h"
#include "UI/BaseScreens.h"
#include "UI/MainScreen.h"
#include "UI/TabbedDialogScreen.h"

class RemoteISOScreen : public UITabbedBaseDialogScreen {
public:
	RemoteISOScreen(const Path &filename);

	const char *tag() const override { return "RemoteISO"; }
	void CreateTabs() override;

protected:
	void OnChangeRemoteISOSubdir(UI::EventParams &e);

	void CreateConnectTab(UI::ViewGroup *viewGroup);
	void CreateSettingsTab(UI::ViewGroup *viewGroup);

	void update() override;

	void HandleStartServer(UI::EventParams &e);
	void HandleStopServer(UI::EventParams &e);
	void HandleBrowse(UI::EventParams &e);

	void sendMessage(UIMessage message, const char *value) override;

	UI::TextView *firewallWarning_ = nullptr;
	bool serverRunning_ = false;
	bool serverStopping_ = false;

	int frameCount_ = 0;
};

enum class ScanStatus {
	SCANNING,
	RETRY_SCAN,
	FOUND,
	FAILED,
	LOADING,
	LOADED,
};

class RemoteISOConnectScreen : public UIBaseDialogScreen {
public:
	RemoteISOConnectScreen();
	~RemoteISOConnectScreen();

	const char *tag() const override { return "RemoteISOConnect"; }

protected:
	void update() override;
	void CreateViews() override;

	ScanStatus GetStatus();
	void ExecuteScan();
	void ExecuteLoad();
	bool FindServer(std::string &resultHost, int &resultPort);

	UI::TextView *statusView_ = nullptr;

	ScanStatus status_ = ScanStatus::SCANNING;
	std::string statusMessage_;
	double nextRetry_ = 0.0;
	std::thread scanThread_;
	std::mutex statusLock_;
	std::string host_;
	int port_ = -1;
	std::string url_;
	std::vector<Path> games_;
};

class RemoteISOBrowseScreen : public MainScreen {
public:
	RemoteISOBrowseScreen(const std::string &url, const std::vector<Path> &games)
		: url_(url), games_(games) {}

	const char *tag() const override { return "RemoteISOBrowse"; }

	// Unlike the main screen it's built on, this one is pushed, and Back leaves it.
	bool isTopLevel() const override { return false; }
	bool key(const KeyInput &key) override;

protected:
	void CreateViews() override;

	std::string url_;
	std::vector<Path> games_;
};

std::string RemoteSubdir();
std::string FormatRemoteISOUrl(const char *host, int port, const char *subdir);
