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

#pragma once

#include <functional>
#include <string_view>

#include "Common/File/Path.h"
#include "Common/UI/UIScreen.h"
#include "Common/UI/ViewGroup.h"
#include "Common/UI/TabHolder.h"
#include "Common/UI/PopupScreens.h"
#include "UI/BaseScreens.h"
#include "UI/SimpleDialogScreen.h"
#include "Common/File/PathBrowser.h"

#include "UI/GameBrowser.h"

class RemoteISOBrowseScreen;

struct HighlightedBackground {
	Path gamePath;
	double startTime;
	double endTime;
};

class MainScreen : public UIBaseScreen {
public:
	MainScreen();
	~MainScreen();

	bool isTopLevel() const override { return true; }

	const char *tag() const override { return "Main"; }

	// Horrible hack to show the demos & homebrew tab after having installed a game from a zip file.
	static bool showHomebrewTab;

	bool key(const KeyInput &touch) override;

	bool WantsTextInput() const override;
protected:
	ViewLayoutMode LayoutMode() const override { return ViewLayoutMode::IgnoreBottomInset; }

	void CreateViews() override;
	void CreateRecentTab();
	GameBrowser *CreateBrowserTab(const Path &path, std::string_view title, std::string_view howToTitle, std::string_view howToUri, BrowseFlags browseFlags, int *viewMode, float *scrollPos, I18NCat titleCat = I18NCat::MAINMENU);
	void CreateMainButtons(UI::LinearLayout *parent, bool vertical);

	void DrawBackground(UIContext &dc) override;
	void update() override;
	void sendMessage(UIMessage message, const char *value) override;
	void dialogFinished(const Screen *dialog, DialogResult result) override;

	void DrawBackgroundFor(UIContext &dc, const Path &gamePath, float alpha);

	void OnGameSelected(UI::EventParams &e);
	void OnGameSelectedInstant(UI::EventParams &e);
	void OnGameSelectedForDashboard(UI::EventParams &e);
	void OnGameHighlight(UI::EventParams &e);
	void UpdateDashboardPageDots(const Path &gamePath);
	// Event handlers
	void OnLoadFile(UI::EventParams &e);
	void OnGameSettings(UI::EventParams &e);
	void OnCredits(UI::EventParams &e);
	void OnPPSSPPOrg(UI::EventParams &e);
	void OnForums(UI::EventParams &e);
	void OnDownloadUpgrade(UI::EventParams &e);
	void OnAllowStorage(UI::EventParams &e);
	void RefreshGamesTab();

	UI::TabHolder *tabHolder_ = nullptr;
	UI::TextView *selectedGameTitle_ = nullptr;
	UI::TextView *selectedGameDescription_ = nullptr;
	UI::LinearLayout *dashboardPageDots_ = nullptr;
	UI::TextView *dashboardClock_ = nullptr;
	double lastClockUpdate_ = 0.0;

	Path restoreFocusGamePath_;
	std::vector<GameBrowser *> gameBrowsers_;

	std::vector<HighlightedBackground> highlightedBackgrounds_;
	Path highlightedGamePath_;
	Path selectedDashboardGamePath_;
	Path lastTappedDashboardGamePath_;

	bool backFromStore_ = false;
	bool lockBackgroundAudio_ = false;
	int packGeneration_ = 0;  // GamePacker::Generation() the game lists were made at.
	bool lastVertical_ = false;
	bool confirmedTemporary_ = false;
	bool searchChanged_ = false;
	bool recentTabShown_ = false;
	bool createdMainTabs_ = false;
	std::string searchFilter_;

	friend class RemoteISOBrowseScreen;
private:
	void InstantHighlight(const Path &path);
};

class UmdReplaceScreen : public UITwoPaneBaseDialogScreen {
public:
	// insert: put a disc into the empty drive (the VSH) rather than swap the one a game is running from.
	explicit UmdReplaceScreen(bool insert = false)
		: UITwoPaneBaseDialogScreen(Path(), TwoPaneFlags::SettingsToTheRight | TwoPaneFlags::NoTopbarInLandscape), insert_(insert) {}
	const char *tag() const override { return "UmdReplace"; }

protected:
	std::string_view GetTitle() const override;
	void CreateSettingsViews(UI::ViewGroup *parent, bool inPopup) override;
	void CreateContentViews(UI::ViewGroup *parent) override;
	void update() override;

private:
	void OnGameSelected(UI::EventParams &e);
	void UseDisc(const Path &path);

	bool insert_;
};

class GridSettingsPopupScreen : public UI::PopupScreen {
public:
	// The icon size buttons change the size for viewMode.
	GridSettingsPopupScreen(std::string_view label, GameBrowserViewMode viewMode) : PopupScreen(label), viewMode_(viewMode) {}
	void CreatePopupContents(UI::ViewGroup *parent) override;
	UI::Event OnRecentChanged;

	const char *tag() const override { return "GridSettings"; }

	void dialogFinished(const Screen *dialog, DialogResult result) override;

private:
	GameBrowserViewMode viewMode_;
	bool recentCleared_ = false;
};

void LaunchBuyGold(ScreenManager *screenManager);
