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

// Official git repository and contact information can be found at
// https://github.com/hrydgard/ppsspp and http://www.ppsspp.org/.

// Logging in to and out of RetroAchievements, against a small fake server.

#include <algorithm>
#include <atomic>
#include <functional>
#include <string>
#include <thread>

#include "Common/Net/HTTPClient.h"
#include "Common/Net/HTTPServer.h"
#include "Common/Net/Resolve.h"
#include "Common/Net/Sinks.h"
#include "Common/StringUtils.h"
#include "Common/System/NativeApp.h"
#include "Common/TimeUtil.h"
#include "Core/Config.h"
#include "Core/RetroAchievements.h"
#include "Core/System.h"

#include "unittest/UnitTest.h"

static const char *const TOKEN_SECRET = "retroachievements";

// Requests with the old token wait for this, then get rejected.
static std::atomic<bool> g_releaseOldToken;
static std::atomic<int> g_oldTokenResponses;

static void HandleLogin(const http::ServerRequest &request) {
	std::string body(std::max(request.Header().content_length, 0), '\0');
	if (body.empty() || !request.In()->TakeExact(&body[0], body.size())) {
		return;
	}

	int status = 200;
	std::string response = "{\"Success\":true,\"User\":\"Tester\",\"Token\":\"newtoken\",\"Score\":0,\"Messages\":0}";
	const bool oldToken = body.find("t=oldtoken") != std::string::npos;
	if (oldToken) {
		while (!g_releaseOldToken) {
			sleep_ms(5, "test-login-wait");
		}
	}
	if (oldToken || body.find("p=wrong") != std::string::npos) {
		status = 401;
		response = "{\"Success\":false,\"Status\":401,\"Code\":\"invalid_credentials\",\"Error\":\"Invalid credentials.\"}";
	}

	request.Out()->Push(StringFromFormat("HTTP/1.1 %d Status\r\nServer: test\r\n", status));
	request.Out()->Push(StringFromFormat("Content-Type: application/json\r\nContent-Length: %d\r\nConnection: close\r\n\r\n", (int)response.size()));
	request.Out()->Push(response);
	request.Out()->Flush();
	if (oldToken) {
		g_oldTokenResponses++;
	}
}

static bool PumpUntil(const std::function<bool()> &done) {
	const double end = time_now_d() + 5.0;
	while (!done()) {
		if (time_now_d() > end) {
			return false;
		}
		Achievements::Idle();
		g_DownloadManager.Update();
		sleep_ms(5, "test-login-pump");
	}
	return true;
}

static void PumpFor(double seconds) {
	const double end = time_now_d() + seconds;
	PumpUntil([end] { return time_now_d() > end; });
}

static bool RunLoginTests() {
	auto notLoggingIn = [] { return !Achievements::IsLoggingIn(); };

	// Log out while a login by token is pending. The late response must not affect the next login.
	EXPECT_TRUE(NativeSaveSecret(TOKEN_SECRET, "oldtoken"));
	g_Config.sAchievementsUserName = "Tester";
	g_Config.bAchievementsEnable = true;
	Achievements::Initialize();
	EXPECT_TRUE(Achievements::IsLoggingIn());
	EXPECT_FALSE(Achievements::LoginAsync("Tester", "right"));
	Achievements::Logout();
	EXPECT_FALSE(Achievements::IsLoggingIn());
	EXPECT_FALSE(Achievements::HasToken());

	EXPECT_TRUE(Achievements::LoginAsync("Tester", "right"));
	g_releaseOldToken = true;
	EXPECT_TRUE(PumpUntil([] { return g_oldTokenResponses == 1; }));
	EXPECT_TRUE(PumpUntil(notLoggingIn));
	PumpFor(0.2);
	EXPECT_TRUE(Achievements::IsLoggedIn());
	EXPECT_EQ_STR(NativeLoadSecret(TOKEN_SECRET), std::string("newtoken"));

	// A game config with achievements off shuts them down. Once back in the menu, they come back by themselves.
	g_Config.bAchievementsEnable = false;
	Achievements::Initialize();
	EXPECT_TRUE(Achievements::GetClient() == nullptr);
	EXPECT_FALSE(Achievements::LoginAsync("Tester", "right"));
	g_Config.bAchievementsEnable = true;
	EXPECT_TRUE(PumpUntil([] { return Achievements::IsLoggedIn(); }));

	// A plain logout, then a rejected password and a good one.
	Achievements::Logout();
	EXPECT_FALSE(Achievements::IsLoggedIn());
	EXPECT_TRUE(Achievements::LoginAsync("Tester", "wrong"));
	EXPECT_TRUE(PumpUntil(notLoggingIn));
	EXPECT_FALSE(Achievements::IsLoggedIn());
	std::string error;
	EXPECT_FALSE(Achievements::LoginProblems(&error));
	EXPECT_TRUE(Achievements::LoginAsync("Tester", "right"));
	EXPECT_TRUE(PumpUntil(notLoggingIn));
	EXPECT_TRUE(Achievements::IsLoggedIn());
	return true;
}

bool TestAchievementsLogin() {
	g_releaseOldToken = false;
	g_oldTokenResponses = 0;

	// Sockets don't work on Windows without this.
	net::Init();

	http::Server server(new NewThreadExecutor());
	server.SetFallbackHandler(&HandleLogin);
	EXPECT_TRUE(server.ListenLoopback(0, "achievements test"));
	std::atomic<bool> stop{false};
	std::thread serverThread([&] {
		while (!stop) {
			server.RunSlice(0.05);
		}
	});

	const std::string savedHost = g_Config.sAchievementsHost;
	const std::string savedUserName = g_Config.sAchievementsUserName;
	const bool savedEnable = g_Config.bAchievementsEnable;
	const GlobalUIState savedState = GetUIState();
	g_Config.sAchievementsHost = StringFromFormat("http://127.0.0.1:%d", server.Port());
	UpdateUIState(UISTATE_MENU);

	const bool result = RunLoginTests();

	g_releaseOldToken = true;
	Achievements::Shutdown(false);
	g_DownloadManager.CancelAll();
	NativeClearSecret(TOKEN_SECRET);
	g_Config.sAchievementsHost = savedHost;
	g_Config.sAchievementsUserName = savedUserName;
	g_Config.bAchievementsEnable = savedEnable;
	UpdateUIState(savedState);
	stop = true;
	serverThread.join();
	server.Stop();
	return result;
}
