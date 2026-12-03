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

#include "Common/File/Path.h"

#include "Common/UI/View.h"
#include "Common/UI/UIScreen.h"

#include "UI/BaseScreens.h"
#include "UI/SimpleDialogScreen.h"
#include "Common/UI/Notice.h"

class SavedataView;

class InstallZipScreen : public UITwoPaneBaseDialogScreen {
public:
	InstallZipScreen(const Path &zipPath);

	void update() override;
	bool key(const KeyInput &key) override;
	void TriggerFinish(DialogResult result) override;

	const char *tag() const override { return "InstallZip"; }

protected:
	void BeforeCreateViews() override;
	void CreateSettingsViews(UI::ViewGroup *parent, bool inPopup) override;
	void CreateContentViews(UI::ViewGroup *parent) override;
	std::string_view GetTitle() const override;
	ViewLayoutMode LayoutMode() const override {
		return ViewLayoutMode::ApplyInsets;
	}
private:
	void OnInstall(UI::EventParams &params);
	void OnPlay(UI::EventParams &params);

	UI::Choice *installChoice_ = nullptr;
	UI::Choice *playChoice_ = nullptr;
	NoticeView *doneView_ = nullptr;
	NoticeView *overwriteWarning_ = nullptr;
	SavedataView *existingSaveView_ = nullptr;
	Path savedataToOverwrite_;
	Path zipPath_;
	std::vector<Path> destFolders_;
	int destFolderChoice_ = 0;

	ZipFileInfo zipFileInfo_{};
	bool returnToHomebrew_ = true;
	bool installStarted_ = false;
	bool installRefreshed_ = false;  // Cached info about what the install replaced has been dropped.
	bool deleteZipFile_ = false;
};

