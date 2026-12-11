// Copyright (c) 2013- PPSSPP Project.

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

#include <algorithm>
#include <cmath>
#include <ctime>
#include <sstream>

#include "ppsspp_config.h"

#include "Common/CPUDetect.h"
#include "Common/System/System.h"
#include "Common/UI/Root.h"
#include "Common/UI/Context.h"
#include "Common/UI/View.h"
#include "Common/UI/ViewGroup.h"

#include "Common/UI/ScreenManager.h"
#include "Common/File/FileUtil.h"
#include "Common/StringUtils.h"
#include "Core/System.h"
#include "Core/Util/RecentFiles.h"
#include "Core/ELF/ParamSFO.h"
#include "Core/Util/GameManager.h"

#include "UI/BackgroundAudio.h"
#include "UI/EmuScreen.h"
#include "UI/MainScreen.h"
#include "UI/GamePacker.h"
#include "UI/GameScreen.h"
#include "UI/GameInfoCache.h"
#include "UI/GameSettingsScreen.h"
#include "UI/IAPScreen.h"
#include "UI/RemoteISOScreen.h"
#include "UI/DisplayLayoutScreen.h"
#include "UI/SavedataScreen.h"
#include "UI/InstallUpdateScreen.h"
#include "UI/InstallZipScreen.h"
#include "UI/InstallPkgScreen.h"
#include "UI/Background.h"
#include "UI/GameBrowser.h"
#include "Core/Config.h"
#include "Core/Loaders.h"
#include "Common/Data/Text/I18n.h"
#include "Core/Util/DarwinFileSystemServices.h" // For the browser

#include "Core/HLE/sceUmd.h"
#include "Core/Util/PSARUnpack.h"

bool MainScreen::showHomebrewTab = false;

static void LaunchInEmuScreen(ScreenManager *screenManager, Screen *currentScreen, EmuScreen *emuScreen) {
	if (currentScreen) {
		screenManager->cancelScreensAbove(currentScreen);
	}
	screenManager->switchScreen(emuScreen);
}

static void LaunchFile(ScreenManager *screenManager, Screen *currentScreen, const Path &path) {
	if (GamePacker::IsPacking(path)) {
		// Can't play it while it's read (and maybe replaced), so show its progress instead.
		screenManager->push(new GameScreen(path, false));
		return;
	}

	std::string extension = path.GetFileExtension();
	if (extension == ".zip" || extension == ".7z") {
		// If is a zip file, we have a screen for that.
		screenManager->push(new InstallZipScreen(path));
	} else if (extension == ".pkg") {
		// A game update package - not something to boot, something to install.
		screenManager->push(new InstallPkgScreen(path));
	} else {
		// Check if we already know that this game isn't playable.
		// If coming from the main screen, the info will already be computed here since the icon is displayed etc.
		// Otherwise (launching from a file association, a shortcut, drag-and-drop...) we have to block until
		// it's available - we can't decide what to do below without it. HIGH, so we don't wait behind
		// whatever else is queued, like a search's loads for every game in a big list.
		// Only the file type at first: just a few of the cases below need the PARAM.SFO, and reading
		// it out of a disc image costs more disk access.
		std::shared_ptr<GameInfo> info = g_gameInfoCache->GetInfo(nullptr, path, GameInfoFlags::FILE_TYPE, nullptr, GameInfoFlags::EMPTY, TaskPriority::HIGH);
		info->WaitUntilReady(GameInfoFlags::FILE_TYPE);
		const auto waitForParamSFO = [&]() {
			g_gameInfoCache->GetInfo(nullptr, path, GameInfoFlags::PARAM_SFO, nullptr, GameInfoFlags::EMPTY, TaskPriority::HIGH);
			info->WaitUntilReady(GameInfoFlags::PARAM_SFO);
		};

		switch (info->fileType) {
		case IdentifiedFileType::PSP_UMD_VIDEO_ISO:
		{
			// The XMB plays it, if there's one to boot. Otherwise we show info about it.
			const Path vshPath = GetUmdVideoVSHPath();
			if (vshPath.empty()) {
				screenManager->push(new GameScreen(path, false));
			} else {
				LaunchInEmuScreen(screenManager, currentScreen, new EmuScreen(vshPath, path, true));
			}
			return;
		}
		case IdentifiedFileType::PSP_ISO:
		{
			// A disc with both a game and video on it. The XMB would start the game by itself, so for
			// the video, it comes up without auto-start and the disc waits in the Video column.
			const Path vshPath = GetUmdVideoVSHPath();
			if (vshPath.empty()) {
				break;
			}
			std::unique_ptr<FileLoader> fileLoader(ConstructFileLoader(path));
			if (!fileLoader || !(DetectUmdDiscType(fileLoader.get()) & PSP_UMD_TYPE_VIDEO)) {
				break;
			}
			if (!UmdHasBootableGame(fileLoader.get())) {
				// The game is only a placeholder, so there's just the video.
				LaunchInEmuScreen(screenManager, currentScreen, new EmuScreen(vshPath, path, false));
				return;
			}
			auto ga = GetI18NCategory(I18NCat::GAME);
			const std::vector<std::string> choices = { std::string(ga->T("Play game")), std::string(ga->T("Watch video")) };
			UI::ListPopupScreen *popup = new UI::ListPopupScreen(ga->T("This disc has both a game and video"), choices, -1, [=](int choice) {
				if (choice == 0) {
					LaunchInEmuScreen(screenManager, currentScreen, new EmuScreen(path));
				} else if (choice == 1) {
					LaunchInEmuScreen(screenManager, currentScreen, new EmuScreen(vshPath, path, false));
				}
			});
			popup->SetChoiceIcons({ { 0, ImageID("I_PLAY") }, { 1, ImageID("I_UMD_VIDEO_ISO") } });
			screenManager->push(popup);
			return;
		}
		case IdentifiedFileType::PSP_SAVEDATA_DIRECTORY:
		{
			// Show the savedata popup, why not?
			waitForParamSFO();
			std::string title = SanitizeString(info->GetTitle(), StringRestriction::NoLineBreaksOrSpecials, 0, 200);
			screenManager->push(new SavedataPopupScreen(Path(), path, true, title));
			return;
		}
		case IdentifiedFileType::PSP_PBP:
		case IdentifiedFileType::PSP_PBP_DIRECTORY:
		{
			// Check if it's an update file. If so, we'll offer to install it directly,
			// instead of running it (which currently will not work).
			waitForParamSFO();
			if (info->id == "MSTKUPDATE") {
				std::string title = info->GetTitle();  // includes the version.
				// The unpacker wants the PBP itself, not the folder it happens to sit in.
				const Path pbpPath = info->fileType == IdentifiedFileType::PSP_PBP ? path : path / "EBOOT.PBP";
				screenManager->push(new InstallUpdateScreen(pbpPath, title, true));
				return;
			}
			break;
		}
		default:
			break;
		}
		// Otherwise let the EmuScreen take care of it, including error handling.
		LaunchInEmuScreen(screenManager, currentScreen, new EmuScreen(path));
	}
}

static bool IsTempPath(const Path &str) {
	std::string item = str.ToString();

#ifdef _WIN32
	// Normalize slashes.
	item = ReplaceAll(item, "/", "\\");
#endif

	std::vector<std::string> tempPaths = System_GetPropertyStringVec(SYSPROP_TEMP_DIRS);
	for (auto temp : tempPaths) {
#ifdef _WIN32
		temp = ReplaceAll(temp, "/", "\\");
		if (!temp.empty() && temp[temp.size() - 1] != '\\')
			temp += "\\";
#else
		if (!temp.empty() && temp[temp.size() - 1] != '/')
			temp += "/";
#endif
		if (startsWith(item, temp))
			return true;
	}

	return false;
}

// Leaving a game creates a new MainScreen, which should come back on the tab the game was
// launched from. The default tab setting is only for the first one after startup.
static int g_lastMainScreenTab = -1;
// Tab indices shift when the Recent tab isn't shown, so the saved tab only applies if this matches.
static bool g_lastMainScreenHadRecent = false;

MainScreen::MainScreen() {
	g_BackgroundAudio.SetGame(Path());
	packGeneration_ = GamePacker::Generation();
}

MainScreen::~MainScreen() {
	// RemoteISOBrowseScreen derives from us, but with tabs of its own.
	if (tabHolder_ && createdMainTabs_) {
		g_lastMainScreenTab = tabHolder_->GetCurrentTab();
		g_lastMainScreenHadRecent = recentTabShown_;
	}
	g_BackgroundAudio.SetGame(Path());
}

bool MainScreen::WantsTextInput() const {
	// We don't want to pop a software keyboard on the main screen, just for type-to-search.
	return !System_GetPropertyBool(SYSPROP_KEYBOARD_IS_SOFT);
}


#if PPSSPP_PLATFORM(IOS)
constexpr std::string_view getGamesUri = "https://www.ppsspp.org/getgames_ios/";
constexpr std::string_view getHomebrewUri = "https://www.ppsspp.org/gethomebrew_ios/";
#else
constexpr std::string_view getGamesUri = "https://www.ppsspp.org/getgames/";
constexpr std::string_view getHomebrewUri = "https://www.ppsspp.org/gethomebrew/";
#endif
constexpr std::string_view remoteGamesUri = "https://www.ppsspp.org/docs/reference/disc-streaming/";

void MainScreen::CreateRecentTab() {
	using namespace UI;
	auto mm = GetI18NCategory(I18NCat::MAINMENU);

	LinearLayout *tabContainer = new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT));
	tabContainer->SetSpacing(0.0f);
	SearchBar *search = tabContainer->Add(new SearchBar(new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, Margins(8, 8, 8, 0))));

	ScrollView *scrollView = tabContainer->Add(new ScrollView(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, 1.0f)));
	scrollView->SetTag("MainScreenRecentGames");

	bool portrait = GetDeviceOrientation() == DeviceOrientation::Portrait;

	GameBrowser *tabRecentGames = new GameBrowser(GetRequesterToken(),
		Path("!RECENT"), BrowseFlags::NONE, portrait, &g_Config.iGameBrowserView1, screenManager(), "", "",
		new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT));
	tabRecentGames->SetSearchBar(search);

	scrollView->Add(tabRecentGames);
	gameBrowsers_.push_back(tabRecentGames);

	tabHolder_->AddTab(mm->T("Library"), ImageID("I_START"), tabContainer);
	tabRecentGames->OnChoice.Handle(this, &MainScreen::OnGameSelectedForDashboard);
	tabRecentGames->OnHoldChoice.Handle(this, &MainScreen::OnGameSelected);
	tabRecentGames->OnHighlight.Handle(this, &MainScreen::OnGameHighlight);
}

GameBrowser *MainScreen::CreateBrowserTab(const Path &path, std::string_view title, std::string_view howToTitle, std::string_view howToUri, BrowseFlags browseFlags, int *viewMode, float *scrollPos, I18NCat titleCat) {
	using namespace UI;
	auto mm = GetI18NCategory(titleCat);

	const bool portrait = GetDeviceOrientation() == DeviceOrientation::Portrait;

	LinearLayout *tabContainer = new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT));
	tabContainer->SetSpacing(0.0f);
	SearchBar *search = tabContainer->Add(new SearchBar(new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));

	ScrollView *scrollView = tabContainer->Add(new ScrollView(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, 1.0f)));
	scrollView->SetTag(title);  // Re-use title as tag, should be fine.

	GameBrowser *gameBrowser = new GameBrowser(GetRequesterToken(), path, browseFlags, portrait, viewMode, screenManager(),
		mm->T(howToTitle), howToUri,
		new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT));

	gameBrowser->SetSearchBar(search);

	scrollView->Add(gameBrowser);
	gameBrowsers_.push_back(gameBrowser);

	ImageID tabIcon = title == "Games" ? ImageID("I_CONTROLLER") : (title == "Homebrew & Demos" ? ImageID("I_APP") : ImageID("I_UMD"));
	tabHolder_->AddTab(mm->T(title), tabIcon, tabContainer);
	if (scrollPos) {
		scrollView->RememberPosition(scrollPos);
	}

	gameBrowser->OnChoice.Handle(this, &MainScreen::OnGameSelectedForDashboard);
	gameBrowser->OnHoldChoice.Handle(this, &MainScreen::OnGameSelected);
	gameBrowser->OnHighlight.Handle(this, &MainScreen::OnGameHighlight);

	return gameBrowser;
}

class LogoView : public UI::AnchorLayout {
public:
	LogoView(bool portrait, UI::LayoutParams *layoutParams) : UI::AnchorLayout(layoutParams), portrait_(portrait) {}
	void Draw(UIContext &dc) override {
		using namespace UI;
		UI::AnchorLayout::Draw(dc);

		const AtlasImage *iconImg = dc.Draw()->GetAtlas()->getImage(GetIconID());
		const AtlasImage *logoImg = dc.Draw()->GetAtlas()->getImage(ImageID("I_LOGO"));
		if (!iconImg) {
			return;
		}

		dc.Draw()->DrawImage(GetIconID(), bounds_.x, bounds_.y, 1.0f);

		if (bounds_.w < iconImg->w + logoImg->w + 36) {
			return;
		}

		dc.Draw()->DrawImage(ImageID("I_LOGO"), bounds_.x + iconImg->w + 8, bounds_.y + 4, 1.0f);

		std::string versionString = g_Config.sVersionOverride.empty() ? PPSSPP_GIT_VERSION : g_Config.sVersionOverride;
		// Strip the 'v' from the displayed version, and shorten the commit hash.
		if (versionString.size() > 2) {
			if (versionString[0] == 'v' && isdigit(versionString[1])) {
				versionString = versionString.substr(1);
			}
			if (CountChar(versionString, '-') == 2) {
				// Shorten the commit hash.
				size_t cutPos = versionString.find_last_of('-') + 8;
				versionString = versionString.substr(0, std::min(cutPos, versionString.size()));
			}
		}
		dc.Flush();

		const bool tiny = versionString.size() > 10;

		const FontStyle *style = GetTextStyle(dc, tiny ? TextSize::Tiny : TextSize::Small);
		dc.DrawText(*style, versionString,
			bounds_.x + iconImg->w + 8,
			bounds_.y + logoImg->h + (tiny ? 8 : 6),
			dc.GetTheme().infoStyle.fgColor);
	}

	void GetContentDimensions(const UIContext &dc, float &w, float &h) const override {
		const AtlasImage *iconImg = dc.Draw()->GetAtlas()->getImage(GetIconID());
		w = iconImg->w;
		h = iconImg->h;
	}

	bool Touch(const TouchInput &touch) override {
		bool retval = UI::AnchorLayout::Touch(touch);
		if (!portrait_ && (touch.flags & TouchInputFlags::DOWN) && bounds_.Contains(touch.x, touch.y) && touch.y >= bounds_.y2() - 20) {
			auto di = GetI18NCategory(I18NCat::DIALOG);
			System_CopyStringToClipboard(PPSSPP_GIT_VERSION);
			g_OSD.Show(OSDType::MESSAGE_INFO, ApplySafeSubstitutions(di->T("Copied to clipboard: %1"), PPSSPP_GIT_VERSION), 0.0f, "copyToClip");
			return true;
		}
		return retval;
	}

private:
	ImageID GetIconID() const {
		return System_GetPropertyBool(SYSPROP_APP_GOLD) ? ImageID("I_ICON_GOLD") : ImageID("I_ICON");
	}

	const bool portrait_;
};

class DashboardAmbientView : public UI::View {
public:
	DashboardAmbientView(UI::LayoutParams *params) : UI::View(params) {}
	void Draw(UIContext &dc) override {
		const float t = (float)time_now_d();
		for (int i = 0; i < 18; ++i) {
			const float seed = (float)i;
			const float x = bounds_.x + bounds_.w * (0.08f + 0.84f * (0.5f + 0.5f * std::sin(seed * 12.7f + t * 0.035f)));
			const float y = bounds_.y + bounds_.h * (0.12f + 0.76f * (0.5f + 0.5f * std::cos(seed * 8.3f - t * 0.045f)));
			const float size = 2.0f + (i % 3);
			Bounds particle(x, y, size, size);
			dc.FillRoundRect(UI::Drawable((i % 2) ? 0x205DAAFF : 0x184D8DDF), particle, size);
		}
	}
};

class DashboardPageDot : public UI::View {
public:
	DashboardPageDot(bool active, UI::LayoutParams *params) : UI::View(params), active_(active) {}
	void Draw(UIContext &dc) override {
		const float width = active_ ? 20.0f : 6.0f;
		const float height = 6.0f;
		Bounds dot = Bounds::FromCenterWH(bounds_.centerX(), bounds_.centerY(), width, height);
		dc.FillRoundRect(UI::Drawable(active_ ? 0xFFFFFFFF : 0x668B98AA), dot, 3.0f);
	}
private:
	bool active_;
};

class DashboardWaveView : public UI::View {
public:
	DashboardWaveView(UI::LayoutParams *params) : UI::View(params) {}
	void Draw(UIContext &dc) override {
		const float phase = (float)time_now_d();
		const float width = bounds_.w / 36.0f;
		const float amplitude[] = { 6.0f, 9.0f, 4.0f };
		const float speed[] = { 1.0f, 0.72f, 1.35f };
		const uint32_t color[] = { 0x506E9BC8, 0x356DA9E8, 0x2869D7FF };
		for (int layer = 0; layer < 3; ++layer) {
			for (int i = 0; i < 36; ++i) {
				const float x = bounds_.x + i * width;
				const float y = bounds_.y + bounds_.h * (0.38f + layer * 0.24f) +
					std::sin(x * 0.018f + phase * speed[layer] + layer * 1.7f) * amplitude[layer];
				Bounds ribbon(x, y, width + 1.0f, 2.8f);
				dc.FillRoundRect(UI::Drawable(color[layer]), ribbon, 2.0f);
			}
		}
	}
};

void MainScreen::CreateMainButtons(UI::LinearLayout *parent, bool portrait) {
	using namespace UI;
	auto mm = GetI18NCategory(I18NCat::MAINMENU);
	auto di = GetI18NCategory(I18NCat::DIALOG);
	const bool showGold = System_GetPropertyInt(SYSPROP_DEVICE_TYPE) != DEVICE_TYPE_VR;
	// Previously we hid the gold button when you already had gold, by setting showGold to this:
	// !System_GetPropertyBool(SYSPROP_APP_GOLD) && (System_GetPropertyInt(SYSPROP_DEVICE_TYPE) != DEVICE_TYPE_VR);

	if (portrait) {
		// Icon buttons only, and no exit button - there's no space.
		parent->Add(new Spacer(1.0f, new LinearLayoutParams(1.0f)));
		if (System_GetPropertyBool(SYSPROP_HAS_FILE_BROWSER)) {
			parent->Add(new Choice(ImageID("I_FOLDER_OPEN"), new LinearLayoutParams()))->OnClick.Handle(this, &MainScreen::OnLoadFile);
		}
		parent->Add(new Choice(ImageID("I_GEAR"), new LinearLayoutParams()))->OnClick.Handle(this, &MainScreen::OnGameSettings);
		parent->Add(new Choice(ImageID("I_INFO"), new LinearLayoutParams()))->OnClick.Handle(this, &MainScreen::OnCredits);
		if (showGold) {
			Choice *gold = parent->Add(new Choice(ImageID("I_ICON_GOLD"), new LinearLayoutParams()));
			gold->OnClick.Add([this](UI::EventParams &) {
				LaunchBuyGold(this->screenManager());
			});
			gold->SetIconRight(ImageID("I_ICON_GOLD"), 0.5f);
			gold->SetImageScale(0.6f);  // for the left icon.
			gold->SetShine(true);
		}
		parent->SetRoundCorners();
		return;
	} else {
		ChoiceGroupList *buttons = parent->Add(new ChoiceGroupList());
		buttons->SetPadding(Margins(0));
		buttons->SetSpacing(12.0f);

		ChoiceGroup *mainButtons = buttons->Add(new ChoiceGroup());

		if (System_GetPropertyBool(SYSPROP_HAS_FILE_BROWSER)) {
			mainButtons->Add(new Choice(mm->T("Load", "Load...")))->OnClick.Handle(this, &MainScreen::OnLoadFile);
		}
		mainButtons->Add(new Choice(mm->T("Game Settings", "Settings")))->OnClick.Handle(this, &MainScreen::OnGameSettings);
		mainButtons->Add(new Choice(mm->T("About PPSSPP")))->OnClick.Handle(this, &MainScreen::OnCredits);
		mainButtons->Add(new Choice(mm->T("www.ppsspp.org")))->OnClick.Handle(this, &MainScreen::OnPPSSPPOrg);

		if (showGold) {
			Choice *gold = mainButtons->Add(new Choice(System_GetPropertyBool(SYSPROP_APP_GOLD) ? std::string_view("PPSSPP Gold") : mm->T("Buy PPSSPP Gold")));
			gold->OnClick.Add([this](UI::EventParams &) {
				LaunchBuyGold(this->screenManager());
			});
			gold->SetIconRight(ImageID("I_ICON_GOLD"), 0.5f);
			gold->SetImageScale(0.6f);
			gold->SetShine(true);
		}

		// Exit button.

		// Officially, iOS apps should not have exit buttons. Remove it to maximize app store review chances.
		// (The exit button previously created problems on Android, but now we allow it in landscape mode.)
#if !PPSSPP_PLATFORM(IOS_APP_STORE)
		Choice *exitButton = buttons->Add(new Choice(di->T("Exit")));
		exitButton->OnClick.Add([](UI::EventParams &e) {
			// Let's make sure the config was saved, since it may not have been.
			if (!g_Config.Save("MainScreen::OnExit")) {
				System_Toast("Failed to save settings!\nCheck permissions, or try to restart the device.");
			}
			UpdateUIState(UISTATE_EXIT);
			// Request the framework to exit cleanly.
			System_ExitApp();
		});
		exitButton->SetRoundCorners(RoundCorners::All);
		if (g_Config.bHideExitButton) {
			exitButton->SetVisibility(V_GONE);
		}
#endif
	}
}

void MainScreen::CreateViews() {
	// Information in the top left.
	// Back button to the bottom left.
	// Scrolling action menu to the right.
	using namespace UI;

	const bool vertical = GetDeviceOrientation() == DeviceOrientation::Portrait;

	auto mm = GetI18NCategory(I18NCat::MAINMENU);

	// Thie is the true root, leaves room for persistent notifications.
	root_ = new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, FILL_PARENT));
	selectedGameTitle_ = nullptr;

	// The console dashboard is designed for landscape. Match the reference
	// prototype by showing a simple rotate hint instead of squeezing the hub.
	if (vertical) {
		root_->Add(new Spacer(new LinearLayoutParams(1.0f)));
		TextView *rotateHint = new TextView("ROTATE YOUR DEVICE", ALIGN_HCENTER, false);
		rotateHint->SetTextColor(0xFFFFFFFF);
		root_->Add(rotateHint);
		root_->Add(new TextView("Turn your phone sideways to open the game dashboard", ALIGN_HCENTER, false));
		root_->Add(new Spacer(new LinearLayoutParams(1.0f)));
		return;
	}

	tabHolder_ = new TabHolder(ORIENT_HORIZONTAL, 66, TabHolderFlags::Dashboard, nullptr, nullptr, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, 1.0f, Margins(8, 4, 8, 0)));
	ViewGroup *leftColumn = tabHolder_;
	tabHolder_->SetTag("MainScreenGames");
	gameBrowsers_.clear();

	tabHolder_->SetClip(true);

	// Use the cover-art carousel as the default presentation for the console hub.
	// This also upgrades existing PPSSPP configs that previously defaulted to list mode.
	g_Config.iGameBrowserView1 = (int)GameBrowserViewMode::GRID;
	g_Config.iGameBrowserView2 = (int)GameBrowserViewMode::GRID;
	g_Config.iGameBrowserView3 = (int)GameBrowserViewMode::GRID;

	bool showRecent = g_Config.iMaxRecent > 0;
	bool hasStorageAccess = !System_GetPropertyBool(SYSPROP_SUPPORTS_PERMISSIONS) ||
		System_GetPermissionStatus(SYSTEM_PERMISSION_STORAGE) == PERMISSION_STATUS_GRANTED;
	bool storageIsTemporary = IsTempPath(GetSysDirectory(DIRECTORY_SAVEDATA)) && !confirmedTemporary_;
	if (showRecent && !hasStorageAccess) {
		showRecent = g_recentFiles.HasAny();
	}

	if (showRecent) {
		CreateRecentTab();
	}
	recentTabShown_ = showRecent;
	createdMainTabs_ = true;

	Button *focusButton = nullptr;
	if (hasStorageAccess) {
		CreateBrowserTab(Path(g_Config.currentDirectory), "Games", "How to get games", getGamesUri, BrowseFlags::STANDARD, &g_Config.iGameBrowserView2, &g_Config.fGameListScrollPosition);

		if (g_Config.bRemoteTab && !g_Config.sLastRemoteISOServer.empty()) {
			Path remotePath(FormatRemoteISOUrl(g_Config.sLastRemoteISOServer.c_str(), g_Config.iLastRemoteISOPort, RemoteSubdir().c_str()));
			GameBrowser *remoteBrowser = CreateBrowserTab(remotePath, "Remote disc streaming", "Remote disc streaming", remoteGamesUri, BrowseFlags::NAVIGATE, &g_Config.iGameBrowserView4, &g_Config.fRemoteScrollPosition, I18NCat::REMOTEISO);
			remoteBrowser->SetHomePath(remotePath);
		}

		if (g_lastMainScreenTab >= 0 && g_lastMainScreenHadRecent == showRecent) {
			tabHolder_->SetCurrentTab(g_lastMainScreenTab, true);
		} else {
			// 0 is Recent, 1 is Games. Homebrew & Demos is removed from this dashboard.
			int defaultTab = std::clamp(g_Config.iDefaultTab, 0, 1);
			if (defaultTab == 0 && (!showRecent || !g_recentFiles.HasAny())) {
				// Nothing to show in Recent.
				defaultTab = 1;
			}
			// Without the Recent tab, the others move down one.
			tabHolder_->SetCurrentTab(showRecent ? defaultTab : defaultTab - 1, true);
		}

		if (backFromStore_ || showHomebrewTab) {
			// After Games, which is first if there's no Recent tab.
			tabHolder_->SetCurrentTab(showRecent ? 1 : 0, true);
			backFromStore_ = false;
			showHomebrewTab = false;
		}

		if (storageIsTemporary) {
			LinearLayout *buttonHolder = new LinearLayout(ORIENT_HORIZONTAL, new LinearLayoutParams(WRAP_CONTENT, WRAP_CONTENT));
			buttonHolder->Add(new Spacer(new LinearLayoutParams(1.0f)));
			focusButton = new Button(mm->T("SavesAreTemporaryIgnore", "Ignore warning"), new LinearLayoutParams(WRAP_CONTENT, WRAP_CONTENT));
			focusButton->SetPadding(32, 16);
			buttonHolder->Add(focusButton)->OnClick.Add([this](UI::EventParams &e) {
				confirmedTemporary_ = true;
				RecreateViews();
			});
			buttonHolder->Add(new Spacer(new LinearLayoutParams(1.0f)));

			leftColumn->Add(new Spacer(new LinearLayoutParams(0.1f)));
			leftColumn->Add(new TextView(mm->T("SavesAreTemporary", "PPSSPP saving in temporary storage"), ALIGN_HCENTER, false));
			leftColumn->Add(new TextView(mm->T("SavesAreTemporaryGuidance", "Extract PPSSPP somewhere to save permanently"), ALIGN_HCENTER, false));
			leftColumn->Add(new Spacer(10.0f));
			leftColumn->Add(buttonHolder);
			leftColumn->Add(new Spacer(new LinearLayoutParams(0.1f)));
		}
	} else {
		if (!showRecent) {
			leftColumn = new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, 1.0f));
			// Just so it's destroyed on recreate.
			leftColumn->Add(tabHolder_);
			tabHolder_->SetVisibility(V_GONE);
		}

		LinearLayout *buttonHolder = new LinearLayout(ORIENT_HORIZONTAL, new LinearLayoutParams(WRAP_CONTENT, WRAP_CONTENT));
		buttonHolder->Add(new Spacer(new LinearLayoutParams(1.0f)));
		focusButton = new Button(mm->T("Give PPSSPP permission to access storage"), new LinearLayoutParams(WRAP_CONTENT, WRAP_CONTENT));
		focusButton->SetPadding(32, 16);
		buttonHolder->Add(focusButton)->OnClick.Handle(this, &MainScreen::OnAllowStorage);
		buttonHolder->Add(new Spacer(new LinearLayoutParams(1.0f)));

		leftColumn->Add(new Spacer(new LinearLayoutParams(0.1f)));
		leftColumn->Add(buttonHolder);
		leftColumn->Add(new Spacer(10.0f));
		leftColumn->Add(new TextView(mm->T("PPSSPP can't load games or save right now"), ALIGN_HCENTER, false));
		leftColumn->Add(new Spacer(new LinearLayoutParams(0.1f)));
	}

	// The top navigation is the icon-only tab strip. Settings lives in the same strip.
	LinearLayout *settingsTab = new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, FILL_PARENT));
	settingsTab->Add(new Spacer(new LinearLayoutParams(1.0f)));
	Choice *openSettings = settingsTab->Add(new Choice(mm->T("Game Settings", "Settings"), ImageID("I_GEAR"), new LinearLayoutParams(WRAP_CONTENT, WRAP_CONTENT, 0.0f, Margins(24, 8, 24, 8))));
	openSettings->SetRoundCorners(RoundCorners::All);
	openSettings->OnClick.Handle(this, &MainScreen::OnGameSettings);
	settingsTab->Add(new Spacer(new LinearLayoutParams(1.0f)));
	tabHolder_->AddTab(mm->T("Game Settings", "Settings"), ImageID("I_GEAR"), settingsTab);

	// PS5-inspired header: navigation stays on the left, system status on the right.
	// PPSSPP has no media-app library or console user profiles, so don't draw fake controls.
	LinearLayout *brandBar = root_->Add(new LinearLayout(ORIENT_HORIZONTAL,
		new LinearLayoutParams(FILL_PARENT, 72.0f, Margins(28, 8, 28, 0))));
	brandBar->SetSpacing(12.0f);
	tabHolder_->MoveDashboardTabsTo(brandBar);
	brandBar->Add(new Spacer(new LinearLayoutParams(1.0f)));
	// Import a complete game folder with the platform folder picker.
	if (System_GetPropertyBool(SYSPROP_HAS_FILE_BROWSER)) {
		Choice *importFolder = brandBar->Add(new Choice(ImageID("I_FOLDER_OPEN"),
			new LinearLayoutParams(48.0f, 48.0f)));
		importFolder->SetRoundCorners(RoundCorners::All);
		importFolder->OnClick.Add([this, mm](EventParams &) {
			System_BrowseForFolder(GetRequesterToken(), mm->T("Browse"), Path(g_Config.currentDirectory),
				[this](std::string_view value, int) {
					if (value.empty()) return;
					const size_t gamesTab = recentTabShown_ ? 1 : 0;
					if (gamesTab < gameBrowsers_.size()) gameBrowsers_[gamesTab]->SetPath(Path(value));
					if (tabHolder_) tabHolder_->SetCurrentTab((int)gamesTab);
				});
		});
	}
	dashboardClock_ = brandBar->Add(new TextView("--:--", ALIGN_RIGHT, true,
		new LinearLayoutParams(WRAP_CONTENT, FILL_PARENT)));
	dashboardClock_->SetTextColor(0xFFE0E7F0);

	AnchorLayout *dashboard = root_->Add(new AnchorLayout(new LinearLayoutParams(FILL_PARENT, FILL_PARENT, 1.0f)));
	// Subtle blue ambient motion inspired by the standard PS5 home background.
	dashboard->Add(new DashboardAmbientView(new AnchorLayoutParams(FILL_PARENT, FILL_PARENT, NONE, NONE, NONE, 0, Centering::Horizontal)));
	dashboard->Add(new DashboardWaveView(new AnchorLayoutParams(FILL_PARENT, 92.0f, NONE, NONE, NONE, 110, Centering::Horizontal)));
	LinearLayout *rootLayout = new LinearLayout(ORIENT_VERTICAL,
		new AnchorLayoutParams(FILL_PARENT, FILL_PARENT, 0, 0, 0, 0));
	rootLayout->SetSpacing(0.0f);
	leftColumn->ReplaceLayoutParams(new LinearLayoutParams(1.0f));
	rootLayout->Add(leftColumn);
	dashboard->Add(rootLayout);

	// Game hub details sit beneath the cover rail. Selecting a tile never launches it;
	// the dedicated Play action is the only launch control on this screen.
	LinearLayout *selectedGameInfo = dashboard->Add(new LinearLayout(ORIENT_VERTICAL,
		new AnchorLayoutParams(FILL_PARENT, WRAP_CONTENT, NONE, NONE, NONE, 18, Centering::Horizontal)));
	selectedGameInfo->SetSpacing(8.0f);
	selectedGameInfo->SetPadding(Margins(0));
	selectedGameTitle_ = selectedGameInfo->Add(new TextView("SELECT A GAME", ALIGN_HCENTER, false));
	selectedGameTitle_->SetTextColor(0xFFFFFFFF);
	TextView *platformTag = selectedGameInfo->Add(new TextView("PSP  •  GAME", ALIGN_HCENTER, false));
	platformTag->SetTextColor(0xFFB7C0CD);
	Choice *playGame = selectedGameInfo->Add(new Choice("Play", ImageID("I_PLAY"),
		new LinearLayoutParams(180.0f, 52.0f, Margins(0, 8, 0, 0))));
	playGame->SetRoundCorners(RoundCorners::All);
	playGame->OnClick.Add([this](EventParams &) {
		if (!selectedDashboardGamePath_.empty() && g_GameManager.GetState() != GameManagerState::INSTALLING) {
			LaunchFile(screenManager(), nullptr, selectedDashboardGamePath_);
		}
	});

	// Dynamic page position for the currently focused game.
	dashboardPageDots_ = dashboard->Add(new LinearLayout(ORIENT_HORIZONTAL,
		new AnchorLayoutParams(FILL_PARENT, 12.0f, NONE, NONE, NONE, 72, Centering::Horizontal)));
	dashboardPageDots_->SetSpacing(7.0f);
	dashboardPageDots_->SetContentGravity(Gravity::G_HCENTER);
	dashboardPageDots_->SetVisibility(V_GONE);

	// Touch D-pad for moving through the game carousel. It stays on the dashboard
	// and does not appear while a game is running.
	LinearLayout *dpad = dashboard->Add(new LinearLayout(ORIENT_VERTICAL,
		new AnchorLayoutParams(156.0f, 142.0f, NONE, NONE, NONE, 18, Centering::Right)));
	dpad->SetSpacing(3.0f);
	auto addDpadButton = [dpad](LinearLayout *row, std::string_view glyph, std::function<void()> action) {
		Choice *button = row->Add(new Choice(glyph, new LinearLayoutParams(46.0f, 42.0f)));
		button->SetRoundCorners(RoundCorners::All);
		button->OnClick.Add([action](EventParams &) { action(); });
	};
	LinearLayout *dpadUp = dpad->Add(new LinearLayout(ORIENT_HORIZONTAL, new LinearLayoutParams(FILL_PARENT, 42.0f)));
	dpadUp->Add(new Spacer(new LinearLayoutParams(1.0f)));
	addDpadButton(dpadUp, "↑", [this]() {
		if (tabHolder_) tabHolder_->SetCurrentTab(std::max(0, tabHolder_->GetCurrentTab() - 1));
	});
	dpadUp->Add(new Spacer(new LinearLayoutParams(1.0f)));
	LinearLayout *dpadMiddle = dpad->Add(new LinearLayout(ORIENT_HORIZONTAL, new LinearLayoutParams(FILL_PARENT, 42.0f)));
	addDpadButton(dpadMiddle, "←", [this]() {
		const size_t index = recentTabShown_ ? 1 : 0;
		if (index < gameBrowsers_.size()) gameBrowsers_[index]->FocusRelativeGame(-1);
	});
	addDpadButton(dpadMiddle, "↓", [this]() {
		if (tabHolder_) tabHolder_->SetCurrentTab(std::min(2, tabHolder_->GetCurrentTab() + 1));
	});
	addDpadButton(dpadMiddle, "→", [this]() {
		const size_t index = recentTabShown_ ? 1 : 0;
		if (index < gameBrowsers_.size()) gameBrowsers_[index]->FocusRelativeGame(1);
	});

	if (focusButton) {
		root_->SetDefaultFocusView(focusButton);
	} else if (tabHolder_->GetVisibility() != V_GONE) {
		root_->SetDefaultFocusView(tabHolder_);
	}

	root_->SetTag("mainroot");

	const UI::Drawable dismissableBackground = screenManager()->getUIContext()->GetTheme().itemDownStyle.background;

	auto CreateDismissableBar = [this, dismissableBackground](std::string_view message, std::string_view action, std::function<void()> onDismiss) {
		Margins margins(12, 12);
		UI::LinearLayout *bar = new LinearLayout(ORIENT_HORIZONTAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, margins));
		bar->SetPadding(Margins(12, 8, 8, 8));

		UI::Margins textMargins(0, 0);
		UI::Margins buttonMargins(0, 0);
		UI::Drawable solid(dismissableBackground);
		bar->SetBG(solid);

		bar->Add(new TextView(message, FLAG_WRAP_TEXT, false, new LinearLayoutParams(1.0f, UI::Gravity::G_VCENTER, textMargins)));
		if (!action.empty()) {
			bar->Add(new Choice(action, new LinearLayoutParams(0.0f, UI::Gravity::G_VCENTER, buttonMargins)))->OnClick.Handle(this, &MainScreen::OnDownloadUpgrade);
		}

		Choice *dismiss = bar->Add(new Choice("", ImageID("I_CROSS"), new LinearLayoutParams(0.0f, UI::Gravity::G_VCENTER, buttonMargins)));
		dismiss->OnClick.Add([this, onDismiss](UI::EventParams &e) {
			onDismiss();
			RecreateViews();
		});

		bar->SetRoundCorners();
		return bar;
	};

	if (!g_Config.sUpgradeMessage.empty()) {
		auto di = GetI18NCategory(I18NCat::DIALOG);
		std::string upgradeMessage(di->T("New version of PPSSPP available"));
		// The version only really fits in the horizontal layout.
		upgradeMessage += ": " + g_Config.sUpgradeVersion;
		UI::LinearLayout *upgradeBar = CreateDismissableBar(upgradeMessage, di->T("Download"), []() {
			g_Config.DismissUpgrade();
			g_Config.Save("dismissupgrade");
		});

		// Slip in at the top.
		root_->Insert(0, upgradeBar);
	}

#if PPSSPP_PLATFORM(WINDOWS) && PPSSPP_ARCH(X86)
	if (cpu_info.OS64bit && !g_Config.bWow64WarningDismissed) {
		auto di = GetI18NCategory(I18NCat::DIALOG);
		std::string_view message = di->T("You're running the 32-bit version. Use PPSSPPWindows64.exe instead for best performance.");
		UI::LinearLayout *upgradeBar = CreateDismissableBar(message, "", [this]() {
			g_Config.bWow64WarningDismissed = true;
			g_Config.Save("dismisswow64");
		});
		root_->Insert(0, upgradeBar);
	}
#endif
}

bool MainScreen::key(const KeyInput &key) {
	if (key.flags & KeyInputFlags::DOWN) {
		if (key.keyCode == NKCODE_F && (key.flags & KEY_MOD_SHORTCUT) && System_GetPropertyBool(SYSPROP_HAS_TEXT_INPUT_DIALOG)) {
			auto se = GetI18NCategory(I18NCat::SEARCH);
			System_InputBoxGetString(GetRequesterToken(), se->T("Search term"), searchFilter_, false, [this](std::string_view value, int) {
				searchFilter_ = StripSpaces(value);
				searchChanged_ = true;
			});
		}
	}

	bool retval = UIBaseScreen::key(key);
	if (retval) {
		return true;
	}

	// This is not a DialogScreen so we have to implement behavior here too.
	// However we add a small safety hatch by checking for gamepad, and for now we only allow this behavior
	// on Android. Might reconsider for other platforms.
	#if PPSSPP_PLATFORM(ANDROID)
	if (key.flags & KeyInputFlags::DOWN) {
		if ((key.deviceId == DEVICE_ID_PAD_0 || key.deviceId == DEVICE_ID_XINPUT_0) && UI::IsEscapeKey(key)) {
			System_ExitApp();
		}
	}
	#endif
	return true;
}

void MainScreen::RefreshGamesTab() {
	// Games comes after Recent, when that's shown.
	const size_t gamesTab = recentTabShown_ ? 1 : 0;
	if (gamesTab < gameBrowsers_.size()) {
		gameBrowsers_[gamesTab]->RequestRefresh();
	}
}

void MainScreen::OnAllowStorage(UI::EventParams &e) {
	System_AskForPermission(SYSTEM_PERMISSION_STORAGE);
}

// See Config::SupportsUpgradeCheck() if you add more platforms.
void MainScreen::OnDownloadUpgrade(UI::EventParams &e) {
#if PPSSPP_PLATFORM(ANDROID)
	// Go to app store
	if (System_GetPropertyBool(SYSPROP_APP_GOLD)) {
		System_LaunchUrl(LaunchUrlType::BROWSER_URL, "market://details?id=org.ppsspp.ppssppgold");
	} else {
		System_LaunchUrl(LaunchUrlType::BROWSER_URL, "market://details?id=org.ppsspp.ppsspp");
	}
#elif PPSSPP_PLATFORM(WINDOWS)
	System_LaunchUrl(LaunchUrlType::BROWSER_URL, "https://www.ppsspp.org/download");
#elif PPSSPP_PLATFORM(IOS_APP_STORE)
	System_LaunchUrl(LaunchUrlType::BROWSER_URL, "itms-apps://itunes.apple.com/app/id6496972903");
#else
	// Go directly to ppsspp.org and let the user sort it out
	// (for details and in case downloads doesn't have their platform.)
	System_LaunchUrl(LaunchUrlType::BROWSER_URL, "https://www.ppsspp.org/");
#endif
}

void MainScreen::sendMessage(UIMessage message, const char *value) {
	// Always call the base class method first to handle the most common messages.
	UIBaseScreen::sendMessage(message, value);

	if (message == UIMessage::REQUEST_GAME_BOOT) {
		LaunchFile(screenManager(), this, Path(value));
	} else if (message == UIMessage::PERMISSION_GRANTED && !strcmp(value, "storage")) {
		RecreateViews();
	} else if (message == UIMessage::RECENT_FILES_CHANGED) {
		RecreateViews();
	}
}

void MainScreen::update() {
	UIScreen::update();
	UpdateUIState(UISTATE_MENU);

	// Keep the compact top-right clock current without formatting it every frame.
	const double clockNow = time_now_d();
	if (dashboardClock_ && clockNow - lastClockUpdate_ >= 1.0) {
		lastClockUpdate_ = clockNow;
		const std::time_t wallClock = std::time(nullptr);
		std::tm localClock{};
#if defined(_WIN32)
		localtime_s(&localClock, &wallClock);
#else
		localtime_r(&wallClock, &localClock);
#endif
		char timeText[32]{};
		std::strftime(timeText, sizeof(timeText), "%I:%M %p", &localClock);
		dashboardClock_->SetText(timeText);
	}

	if (packGeneration_ != GamePacker::Generation()) {
		// A pack finished: a new file, and maybe the original gone.
		packGeneration_ = GamePacker::Generation();
		const GamePacker::Result result = GamePacker::LastResult();
		if (restoreFocusGamePath_ == result.oldPath) {
			restoreFocusGamePath_ = result.newPath;
		}
		for (auto browser : gameBrowsers_) {
			browser->RequestRefresh();
		}
	}

	if (searchChanged_) {
		for (auto browser : gameBrowsers_) {
			if (browser->GetVisibility() == UI::V_VISIBLE) {
				browser->SetSearchFilter(searchFilter_, false);
			}
		}
		searchChanged_ = false;
	}
}

void MainScreen::OnLoadFile(UI::EventParams &e) {
	if (System_GetPropertyBool(SYSPROP_HAS_FILE_BROWSER)) {
		auto mm = GetI18NCategory(I18NCat::MAINMENU);
		System_BrowseForFile(GetRequesterToken(), mm->T("Load"), BrowseFileType::BOOTABLE, [](std::string_view value, int) {
			System_PostUIMessage(UIMessage::REQUEST_GAME_BOOT, value);
		});
	}
}

void MainScreen::DrawBackground(UIContext &dc) {
	// PS5-inspired default theme: deep blue gradient base instead of flat black.
	dc.FillRect(UI::Drawable(0xFF102B52), dc.GetBounds());
	const Bounds screenBounds = dc.GetBounds();
	dc.FillRoundRect(UI::Drawable(0x303F79C5), Bounds(screenBounds.x - screenBounds.w * 0.12f, screenBounds.y + screenBounds.h * 0.48f, screenBounds.w * 1.25f, screenBounds.h * 0.34f), screenBounds.h * 0.20f);
	dc.FillRoundRect(UI::Drawable(0x203B68A8), Bounds(screenBounds.x + screenBounds.w * 0.18f, screenBounds.y + screenBounds.h * 0.12f, screenBounds.w * 0.95f, screenBounds.h * 0.42f), screenBounds.h * 0.22f);
	if (highlightedBackgrounds_.empty()) {
		return;
	}

	constexpr float fadeTime = 0.25f;

	double now = time_now_d();

	for (auto iter = highlightedBackgrounds_.begin(); iter != highlightedBackgrounds_.end(); ) {
		std::shared_ptr<GameInfo> ginfo;
		ginfo = g_gameInfoCache->GetInfo(dc.GetDrawContext(), iter->gamePath, GameInfoFlags::PIC1);
		float timeSinceStart = float(now - std::max(iter->startTime, ginfo->pic1.timeLoaded));
		float alpha = std::clamp(timeSinceStart / fadeTime, 0.0f, 1.0f);
		if (iter->endTime > 0.0) {
			// TODO: Consider only fading out if it's the last one in the list, to avoid background shine-through.
			float fadeOutAlpha = std::max(0.0f, float(now - iter->endTime) / fadeTime);
			if (fadeOutAlpha > 1.0f) {
				iter = highlightedBackgrounds_.erase(iter);
				continue;
			}
			alpha *= 1.0f - fadeOutAlpha;
		}
		iter++;

		if (!ginfo->pic1.texture) {
			continue;
		}

		DrawBackgroundTexture(dc, ginfo->pic1.texture, Lin::Vec3(0.0f, 0.0f, 0.0f), alpha);
	}
	// Keep selected-game artwork vivid; use only a light tint for readable text.
	dc.FillRect(UI::Drawable(0x2408172A), dc.GetBounds());
}

void MainScreen::DrawBackgroundFor(UIContext &dc, const Path &gamePath, float alpha) {
	::DrawGameBackground(dc, gamePath, Lin::Vec3(0.f, 0.f, 0.f), alpha);
}

void MainScreen::OnGameSelected(UI::EventParams &e) {
	Path path(e.s);
	std::shared_ptr<GameInfo> ginfo = g_gameInfoCache->GetInfo(nullptr, path, GameInfoFlags::FILE_TYPE);
	if (ginfo->fileType == IdentifiedFileType::PSP_SAVEDATA_DIRECTORY) {
		return;
	}
	if (g_GameManager.GetState() == GameManagerState::INSTALLING)
		return;

	// Restore focus if it was highlighted (e.g. by gamepad.)
	restoreFocusGamePath_ = highlightedGamePath_;
	g_BackgroundAudio.SetGame(path);
	lockBackgroundAudio_ = true;
	screenManager()->push(new GameScreen(path, false));
}

void MainScreen::InstantHighlight(const Path &path) {
	// Clear the previous highlight immediately, so we don't have multiple at once.
	highlightedBackgrounds_.clear();
	highlightedBackgrounds_.push_back({path, 0.0f, -1.0});
}

void MainScreen::UpdateDashboardPageDots(const Path &gamePath) {
	if (!dashboardPageDots_) {
		return;
	}

	int selectedIndex = -1;
	int gameCount = 0;
	for (GameBrowser *browser : gameBrowsers_) {
		if (browser && browser->GetVisibility() == UI::V_VISIBLE &&
			browser->GetGamePosition(gamePath, &selectedIndex, &gameCount)) {
			break;
		}
	}

	dashboardPageDots_->Clear();
	if (gameCount <= 0 || selectedIndex < 0) {
		dashboardPageDots_->SetVisibility(UI::V_GONE);
		return;
	}

	const int dotCount = std::min(9, gameCount);
	const int activeDot = std::min(dotCount - 1, selectedIndex * dotCount / gameCount);
	for (int i = 0; i < dotCount; ++i) {
		const float width = i == activeDot ? 20.0f : 6.0f;
		dashboardPageDots_->Add(new DashboardPageDot(i == activeDot,
			new UI::LinearLayoutParams(width, 6.0f)));
	}
	dashboardPageDots_->SetVisibility(UI::V_VISIBLE);
}

void MainScreen::OnGameHighlight(UI::EventParams &e) {
	using namespace UI;

	Path path(e.s);

	const FocusFlags focusFlags = (FocusFlags)e.a;

	if (path == highlightedGamePath_ && (focusFlags & FocusFlags::GOT_FOCUS)) {
		// Already highlighted, nothing to do.
		return;
	}

	if (focusFlags & FocusFlags::LOST_FOCUS) {
		// Lost focus, so we want to fade out the background.

		// Trigger fadeouts on any active highlights.
		for (auto &iter : highlightedBackgrounds_) {
			if (iter.endTime < 0.0) {
				iter.endTime = time_now_d();
			}
		}
		highlightedGamePath_.clear();
		// Focus moved to another game or view, or the mouse or a touch took it (which focuses what was
		// clicked before it turns keyboard focus off, so that's CAUSE_OTHER): fade the music out with
		// the background. Not on a screen change, so it keeps playing on the game's details screen.
		if (focusFlags & (FocusFlags::CAUSE_FOCUS_MOVE | FocusFlags::CAUSE_KB_FOCUS_DISABLED | FocusFlags::CAUSE_OTHER)) {
			g_BackgroundAudio.SetGame(Path());
		}
		return;
	}

	highlightedGamePath_ = path;
	selectedDashboardGamePath_ = path;
	UpdateDashboardPageDots(path);
	if (selectedGameTitle_) {
		std::shared_ptr<GameInfo> selectedInfo = g_gameInfoCache->GetInfo(nullptr, path, GameInfoFlags::PARAM_SFO);
		selectedGameTitle_->SetText(selectedInfo && !selectedInfo->GetTitle().empty() ? selectedInfo->GetTitle() : path.GetFilename());
	}

	_dbg_assert_(!path.empty());

	if (path.empty()) {
		// Nothing highlighed? Exit.
		return;
	}

	// Add a new entry to the highlight list.
	highlightedBackgrounds_.push_back({path, time_now_d(), -1.0});
	if ((!highlightedGamePath_.empty() || (focusFlags & FocusFlags::LOST_FOCUS)) && !lockBackgroundAudio_) {
		g_BackgroundAudio.SetGame(highlightedGamePath_);
	}

	lockBackgroundAudio_ = false;
}

void MainScreen::OnGameSelectedInstant(UI::EventParams &e) {
	ScreenManager *screen = screenManager();
	LaunchFile(screen, nullptr, Path(e.s));
}

void MainScreen::OnGameSelectedForDashboard(UI::EventParams &e) {
	Path path(e.s);
	if (path.empty() || g_GameManager.GetState() == GameManagerState::INSTALLING) {
		return;
	}

	// A tile tap only changes the selected game. Launching is handled by the
	// separate Play button in the game hub below the carousel.
	highlightedGamePath_ = path;
	selectedDashboardGamePath_ = path;
	InstantHighlight(path);
	std::shared_ptr<GameInfo> selectedInfo = g_gameInfoCache->GetInfo(nullptr, path, GameInfoFlags::PARAM_SFO);
	if (selectedGameTitle_) {
		selectedGameTitle_->SetText(selectedInfo && !selectedInfo->GetTitle().empty() ? selectedInfo->GetTitle() : path.GetFilename());
	}
}

void MainScreen::OnGameSettings(UI::EventParams &e) {
	// Not passing a game ID, changing the global settings.
	screenManager()->push(new GameSettingsScreen(Path()));
}

void MainScreen::OnCredits(UI::EventParams &e) {
	screenManager()->push(new CreditsScreen());
}

void LaunchBuyGold(ScreenManager *screenManager) {
	screenManager->push(new IAPScreen(System_GetPropertyBool(SYSPROP_USE_IAP)));
}

void MainScreen::OnPPSSPPOrg(UI::EventParams &e) {
	System_LaunchUrl(LaunchUrlType::BROWSER_URL, "https://www.ppsspp.org");
}

void MainScreen::OnForums(UI::EventParams &e) {
	System_LaunchUrl(LaunchUrlType::BROWSER_URL, "https://forums.ppsspp.org");
}

void MainScreen::dialogFinished(const Screen *dialog, DialogResult result) {
	std::string tag = dialog->tag();
	if (tag == "Store") {
		backFromStore_ = true;
		RecreateViews();
	} else if (tag == "Game") {
		if (static_cast<const GameScreen *>(dialog)->GameRemoved()) {
			// Deleted or removed from recents. The recents tab recreates itself on RECENT_FILES_CHANGED.
			restoreFocusGamePath_.clear();
			g_BackgroundAudio.SetGame(Path());
			for (auto browser : gameBrowsers_) {
				browser->RequestRefresh();
			}
		} else if (!restoreFocusGamePath_.empty() && UI::IsFocusMovementEnabled()) {
			// Prevent the background from fading, since we just were displaying it.
			InstantHighlight(restoreFocusGamePath_);

			// Refocus the game button itself.
			int tab = tabHolder_->GetCurrentTab();
			if (tab >= 0 && tab < (int)gameBrowsers_.size()) {
				gameBrowsers_[tab]->FocusGame(restoreFocusGamePath_);
			}

			// Don't get confused next time.
			restoreFocusGamePath_.clear();
		} else {
			// Not refocusing, so we need to stop the audio.
			g_BackgroundAudio.SetGame(Path());
		}
	} else if (tag == "InstallZip") {
		INFO_LOG(Log::System, "InstallZip finished, refreshing");
		RefreshGamesTab();
	} else if (tag == "IAP") {
		// Gold status may have changed.
		RecreateViews();
	} else if (tag == "Upload") {
		// Files may have been uploaded.
		RecreateViews();
	} else if (tag == "SavedataPopup") {
		// We must have come from the file browser tab.
		RefreshGamesTab();
	}
}

std::string_view UmdReplaceScreen::GetTitle() const {
	auto pa = GetI18NCategory(I18NCat::PAUSE);
	return insert_ ? pa->T("Insert UMD") : pa->T("Switch UMD");
}

void UmdReplaceScreen::CreateContentViews(UI::ViewGroup *parent) {
	using namespace UI;
	auto mm = GetI18NCategory(I18NCat::MAINMENU);

	const bool portrait = GetDeviceOrientation() == DeviceOrientation::Portrait;

	TabHolder *tabs = new TabHolder(ORIENT_HORIZONTAL, 64, TabHolderFlags::Default, nullptr, nullptr, new LinearLayoutParams(FILL_PARENT, FILL_PARENT, 1.0f));
	tabs->SetTag("UmdReplace");
	tabs->SetClip(true);
	parent->Add(tabs);

	if (g_Config.iMaxRecent > 0) {
		ScrollView *scrollRecentGames = new ScrollView(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT));
		scrollRecentGames->SetTag("UmdReplaceRecentGames");
		GameBrowser *tabRecentGames = new GameBrowser(GetRequesterToken(),
			Path("!RECENT"), BrowseFlags::UMDS_ONLY, portrait, &g_Config.iGameBrowserView1, screenManager(), "", "",
			new LinearLayoutParams(FILL_PARENT, FILL_PARENT));
		scrollRecentGames->Add(tabRecentGames);
		tabs->AddTab(mm->T("Recent"), ImageID::invalid(), scrollRecentGames);
		tabRecentGames->OnChoice.Handle(this, &UmdReplaceScreen::OnGameSelected);
		tabRecentGames->OnHoldChoice.Handle(this, &UmdReplaceScreen::OnGameSelected);
	}
	ScrollView *scrollAllGames = new ScrollView(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT));
	scrollAllGames->SetTag("UmdReplaceAllGames");

	GameBrowser *tabAllGames = new GameBrowser(GetRequesterToken(), Path(g_Config.currentDirectory), BrowseFlags::STANDARD | BrowseFlags::UMDS_ONLY, portrait, &g_Config.iGameBrowserView2, screenManager(),
		"", "", new LinearLayoutParams(FILL_PARENT, FILL_PARENT));

	scrollAllGames->Add(tabAllGames);

	tabs->AddTab(mm->T("Games"), ImageID::invalid(), scrollAllGames);

	tabAllGames->OnChoice.Handle(this, &UmdReplaceScreen::OnGameSelected);

	tabAllGames->OnHoldChoice.Handle(this, &UmdReplaceScreen::OnGameSelected);

	if (g_recentFiles.HasAny()) {
		tabs->SetCurrentTab(0, true);
	} else if (g_Config.iMaxRecent > 0) {
		tabs->SetCurrentTab(1, true);
	}
}

void UmdReplaceScreen::CreateSettingsViews(UI::ViewGroup *parent, bool inPopup) {
	using namespace UI;
	auto mm = GetI18NCategory(I18NCat::MAINMENU);

	if (System_GetPropertyBool(SYSPROP_HAS_FILE_BROWSER)) {
		ChoiceGroupList *settings = parent->Add(new ChoiceGroupList());
		ChoiceGroup *choices = settings->Add(new ChoiceGroup());
		choices->Add(new Choice(mm->T("Load", "Load..."), ImageID("I_FOLDER_OPEN")))->OnClick.Add([this](UI::EventParams &e) {
			auto mm = GetI18NCategory(I18NCat::MAINMENU);
			System_BrowseForFile(GetRequesterToken(), mm->T("Load"), BrowseFileType::BOOTABLE, [this](std::string_view value, int) {
				UseDisc(Path(value));
				TriggerFinish(DR_OK);
			});
		});
	}
}

void UmdReplaceScreen::update() {
	UIBaseDialogScreen::update();
	UpdateUIState(UISTATE_PAUSEMENU);
}

void UmdReplaceScreen::OnGameSelected(UI::EventParams &e) {
	UseDisc(Path(e.s));
	TriggerFinish(DR_OK);
}

void UmdReplaceScreen::UseDisc(const Path &path) {
	if (!insert_) {
		__UmdReplace(path);
		return;
	}
	std::string error;
	if (!__UmdInsert(path, &error)) {
		g_OSD.Show(OSDType::MESSAGE_ERROR, error);
	}
}

void GridSettingsPopupScreen::CreatePopupContents(UI::ViewGroup *parent) {
	using namespace UI;

	auto di = GetI18NCategory(I18NCat::DIALOG);
	auto sy = GetI18NCategory(I18NCat::SYSTEM);
	auto mm = GetI18NCategory(I18NCat::MAINMENU);

	ScrollView *scroll = parent->Add(new ScrollView(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, 1.0f)));

	PopupChoiceGroupList *groupList = scroll->Add(new PopupChoiceGroupList());

	ChoiceGroup *group = groupList->Add(new ChoiceGroup());

	// Same order as GameBrowserViewMode.
	static const char *defaultTabs[] = { "Recent", "Games", "Homebrew & Demos" };
	group->Add(new PopupMultiChoice(&g_Config.iDefaultTab, sy->T("Default tab"), defaultTabs, 0, ARRAY_SIZE(defaultTabs), I18NCat::MAINMENU, screenManager()));

	ChoiceGroup *iconSizeGroup = groupList->Add(new ChoiceGroup(sy->T("Icon size")));
	iconSizeGroup->Add(new Choice(sy->T("Increase size")))->OnClick.Add([this](UI::EventParams &e) {
		StepGameBrowserIconScale(viewMode_, true);
		screenManager()->RecreateAllViews();
	});
	iconSizeGroup->Add(new Choice(sy->T("Decrease size")))->OnClick.Add([this](UI::EventParams &e) {
		StepGameBrowserIconScale(viewMode_, false);
		screenManager()->RecreateAllViews();
	});

	ChoiceGroup *extraInfoGroup = groupList->Add(new ChoiceGroup(sy->T("Display Extra Info")));
	extraInfoGroup->Add(new CheckBox(&g_Config.bShowIDOnGameIcon, sy->T("Show ID")));
	extraInfoGroup->Add(new CheckBox(&g_Config.bShowRegionOnGameIcon, sy->T("Show region flag")));

	if (g_Config.iMaxRecent > 0) {
		ChoiceGroup *recentGroup = groupList->Add(new ChoiceGroup(sy->T("Clear Recent")));
		recentGroup->Add(new Choice(sy->T("Clear Recent Games List")))->OnClick.Add([this](UI::EventParams &e) {
			auto di = GetI18NCategory(I18NCat::DIALOG);
			auto sy = GetI18NCategory(I18NCat::SYSTEM);
			// dialogFinished closes this popup once the prompt is gone.
			screenManager()->push(new MessagePopupScreen(sy->T("Clear Recent"), sy->T("ClearRecentConfirm", "Clear the \"Recent\" list? Your games won't be deleted."), di->T("Clear"), di->T("Cancel"), [this](bool yes) {
				if (yes) {
					g_recentFiles.Clear();
					recentCleared_ = true;
				}
			}));
		});
	}
}

void GridSettingsPopupScreen::dialogFinished(const Screen *dialog, DialogResult result) {
	if (!recentCleared_) {
		return;
	}
	recentCleared_ = false;
	UI::EventParams e{};
	OnRecentChanged.Trigger(e);
	TriggerFinish(DR_OK);
}
