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
#include <memory>

#include "ppsspp_config.h"

#include "Common/Render/DrawBuffer.h"
#include "Common/Thread/Promise.h"
#include "Common/Thread/ThreadManager.h"
#include "Common/UI/Context.h"
#include "Common/UI/View.h"
#include "Common/UI/ViewGroup.h"
#include "Common/UI/PopupScreens.h"
#include "Common/UI/Notice.h"
#include "Common/Data/Text/I18n.h"
#include "Common/Data/Text/Parsers.h"
#include "Common/Data/Encoding/Utf8.h"
#include "Common/File/FileUtil.h"
#include "Common/StringUtils.h"
#include "Common/System/System.h"
#include "Common/System/OSD.h"
#include "Common/System/Request.h"
#include "Common/System/NativeApp.h"
#include "Common/UI/ScreenManager.h"
#include "Core/Config.h"
#include "Core/FileLoaders/PS1EbootFileLoader.h"
#include "Core/Reporting.h"
#include "Core/System.h"
#include "Core/Loaders.h"
#include "Core/HLE/Plugins.h"
#include "Core/Util/GameDB.h"
#include "Core/Util/RecentFiles.h"
#include "Core/Util/PathUtil.h"
#include "Core/Util/PSARUnpack.h"
#include "Core/Util/VideoPlayer.h"
#include "UI/OnScreenDisplay.h"
#include "UI/Background.h"
#include "UI/CwCheatScreen.h"
#include "UI/EmuScreen.h"
#include "UI/GameScreen.h"
#include "UI/GameSettingsScreen.h"
#include "UI/GameInfoCache.h"
#include "UI/GamePacker.h"
#include "UI/InstallUpdateScreen.h"
#include "UI/BaseScreens.h"
#include "UI/MiscScreens.h"
#include "UI/MainScreen.h"
#include "UI/BackgroundAudio.h"
#include "UI/SavedataScreen.h"
#include "UI/ShareFiles.h"
#include "UI/MiscViews.h"

static Path PS1PBPPath(const Path &gamePath, IdentifiedFileType fileType) {
	if (fileType == IdentifiedFileType::PSP_PS1_PBP) {
		return gamePath;
	}
	if (fileType != IdentifiedFileType::PSP_PBP_DIRECTORY) {
		return Path();
	}
	const Path pbpPath = ResolvePBPFile(gamePath);
	std::unique_ptr<FileLoader> loader(ConstructFileLoader(pbpPath));
	std::string error;
	return Identify_File(loader.get(), &error) == IdentifiedFileType::PSP_PS1_PBP ? pbpPath : Path();
}

void LaunchPS1PBP(ScreenManager *screenManager, Screen *currentScreen, const Path &path, const std::string &gameTitle) {
	std::unique_ptr<FileLoader> loader(ConstructFileLoader(path));
	std::vector<PS1PBPDisc> discs;
	std::string error;
	if (!GetPS1PBPDiscs(loader.get(), &discs, &error)) {
		auto di = GetI18NCategory(I18NCat::DIALOG);
		screenManager->push(new UI::MessagePopupScreen(di->T("Error"), error, di->T("OK"), ""));
		return;
	}
	const auto launch = [screenManager, currentScreen, path](int discSlot) {
		if (currentScreen) {
			screenManager->cancelScreensAbove(currentScreen);
		}
		screenManager->switchScreen(new EmuScreen(path, Path(), std::nullopt, discSlot));
	};
	if (discs.size() == 1) {
		launch(discs[0].slot);
		return;
	}

	std::vector<std::string> choices;
	for (const PS1PBPDisc &disc : discs) {
		choices.push_back(StringFromFormat("Disc %d", disc.slot + 1));
	}
	const std::string title = SanitizeString(gameTitle, StringRestriction::NoLineBreaksOrSpecials, 0, 200);
	UI::ListPopupScreen *popup = new UI::ListPopupScreen(title, choices, -1, [launch, discs](int choice) {
		if (choice >= 0 && choice < (int)discs.size()) {
			launch(discs[choice].slot);
		}
	});
	screenManager->push(popup);
}

// This is in an objective-C file.
#if PPSSPP_PLATFORM(IOS)
void copyDeepLinkForPath(std::string_view filePath);
#elif PPSSPP_PLATFORM(ANDROID)
// The path is a content URI that PPSSPP has access to, so frontends and adb can launch it.
void copyDeepLinkForPath(std::string_view filePath) {
	System_CopyStringToClipboard(std::string(filePath));
}
#else
// dummy
void copyDeepLinkForPath(std::string_view) {}
#endif

// Room kept free at the bottom for the compression progress bar.
static constexpr float PACK_BAR_HEIGHT = 48.0f;

constexpr GameInfoFlags g_desiredFlags = GameInfoFlags::PARAM_SFO | GameInfoFlags::ICON | GameInfoFlags::PIC0 | GameInfoFlags::PIC1 | GameInfoFlags::ICON1_PMF | GameInfoFlags::UNCOMPRESSED_SIZE | GameInfoFlags::SIZE | GameInfoFlags::SAVEDATA_SIZE | GameInfoFlags::BUNDLED_UPDATE_INFO;

class PMFView : public UI::InertView {
public:
	PMFView(const Path &gamePath, std::string data, UI::LayoutParams *params) : UI::InertView(params), gamePath_(gamePath), video_(std::move(data)) {
		startTime_ = Instant::Now();
	}

	void DeviceLost() override {
		video_.DeviceLost();
	}

	void GetContentDimensions(const UIContext &dc, float &w, float &h) const override {
		// Just use the video size.
		w = video_.Width();
		h = video_.Height();
	}

	void Draw(UIContext &dc) override {
		const double videoTime = g_BackgroundAudio.PreviewVideoTime(gamePath_, video_.HasAudio(), startTime_.ElapsedSeconds());
		if (videoTime < 0.0) {
			// Waiting for the PMF's sound (see GameButton::Draw).
			startTime_ = Instant::Now();
			return;
		}
		if (video_.Update(dc.GetDrawContext(), videoTime)) {
			dc.DrawRectDropShadow(bounds_, 10.0f, 0.7f);
			video_.DrawFrame(dc, bounds_);
		}
	}

private:
	Path gamePath_;
	PMFVideoTexture video_;
	Instant startTime_;
};

GameScreen::GameScreen(const Path &gamePath, bool inGame) : UITwoPaneBaseDialogScreen(gamePath, TwoPaneFlags::SettingsToTheRight | TwoPaneFlags::CustomContextMenu | TwoPaneFlags::DropShadowTitle), inGame_(inGame) {
	// In-game, the game's own audio is playing - don't start the preview music on top of it.
	if (!inGame_) {
		g_BackgroundAudio.SetGame(gamePath);
	}
	System_PostUIMessage(UIMessage::GAME_SELECTED, gamePath.ToString());

	// We want to re-fetch savedata size when opening this screen. We re-fetch PARAM_SFO because it's connected to updating the hasConfig bool.
	constexpr GameInfoFlags refetchFlags = GameInfoFlags::SAVEDATA_SIZE | GameInfoFlags::PARAM_SFO;

	info_ = g_gameInfoCache->GetInfo(NULL, gamePath_, g_desiredFlags, &knownFlags_, refetchFlags);
	packGeneration_ = GamePacker::Generation();
}

GameScreen::~GameScreen() {
	if (CRC32string == "...") {
		Reporting::CancelCRC();
	}
	System_PostUIMessage(UIMessage::GAME_SELECTED, "");
}

template <typename I> std::string int2hexstr(I w, size_t hex_len = sizeof(I) << 1) {
	static const char* digits = "0123456789ABCDEF";
	std::string rc(hex_len, '0');
	for (size_t i = 0, j = (hex_len - 1) * 4; i < hex_len; ++i, j -= 4)
		rc[i] = digits[(w >> j) & 0x0f];
	return rc;
}

void GameScreen::update() {
	UITwoPaneBaseDialogScreen::update();

	// Removing the game happens from popups, which have to close before we can.
	if (gameRemoved_ && !finishRequested_) {
		finishRequested_ = true;
		TriggerFinish(DR_OK);
		return;
	}

	bool recreate = false;

	if (packGeneration_ != GamePacker::Generation()) {
		packGeneration_ = GamePacker::Generation();
		const GamePacker::Result result = GamePacker::LastResult();
		if (result.oldPath == gamePath_ && result.newPath != gamePath_) {
			// The original was replaced: this is the game now.
			gamePath_ = result.newPath;
			if (CRC32string == "...") {
				Reporting::CancelCRC();
			}
			CRC32string.clear();
			knownHasCRC_ = false;
			g_BackgroundAudio.SetGame(gamePath_);
			System_PostUIMessage(UIMessage::GAME_SELECTED, gamePath_.ToString());
		}
		// Replacing clears the info cache, which leaves ours stale.
		knownFlags_ = GameInfoFlags::EMPTY;
		info_ = g_gameInfoCache->GetInfo(NULL, gamePath_, g_desiredFlags, &knownFlags_);
		recreate = true;
	}
	if (GamePacker::IsBusy() != packBarShown_) {
		recreate = true;
	}

	GameInfoFlags hasFlags;
	g_gameInfoCache->GetInfo(NULL, gamePath_, g_desiredFlags, &hasFlags);

	if (knownFlags_ != hasFlags) {
		bool justAudio = ((u32)knownFlags_ ^ (u32)hasFlags) == (u32)GameInfoFlags::SND;

		knownFlags_ = hasFlags;
		// don't need to recreate if the audio loaded.
		if (!justAudio) {
			recreate = true;
		}
	}

	if (!lookupsStarted_ && (knownFlags_ & GameInfoFlags::PARAM_SFO)) {
		StartLookups();
	}
	if (lookupTask_ && lookupTask_->done) {
		lookups_ = std::move(lookupTask_->result);
		lookupTask_.reset();
		if (lookupsPending_) {
			lookupsPending_ = false;
			StartLookups();
		}
		recreate = true;
	}

	// Has the user requested a CRC32?
	if (CRC32string == "...") {
		// Wait until the CRC32 is ready.  It might take time on some devices.
		const bool hasCRC = Reporting::HasCRC(gamePath_);
		if (hasCRC != knownHasCRC_) {
			knownHasCRC_ = hasCRC;
			recreate = true;
		}
	}

	if (recreate) {
		RecreateViews();
	}
}

static bool FileTypeSupportsCRC(IdentifiedFileType fileType) {
	switch (fileType) {
	case IdentifiedFileType::PSP_PBP:
	case IdentifiedFileType::PSP_PBP_DIRECTORY:
	case IdentifiedFileType::PSP_ISO_NP:
	case IdentifiedFileType::PSP_ISO:
		return true;
	default:
		return false;
	}
}

static bool FileTypeHasIcon(IdentifiedFileType fileType) {
	switch (fileType) {
	case IdentifiedFileType::PSP_PBP:
	case IdentifiedFileType::PSP_PBP_DIRECTORY:
	case IdentifiedFileType::PSP_ISO_NP:
	case IdentifiedFileType::PSP_ISO:
	case IdentifiedFileType::PSP_UMD_VIDEO_ISO:
	case IdentifiedFileType::PSP_DISC_DIRECTORY:
		return true;
	default:
		return false;
	}
}

static bool FileTypeIsPlayable(IdentifiedFileType fileType) {
	switch (fileType) {
	case IdentifiedFileType::ERROR_IDENTIFYING:
	case IdentifiedFileType::UNKNOWN:
	case IdentifiedFileType::PS2_ISO:
	case IdentifiedFileType::PS3_ISO:
	case IdentifiedFileType::UNKNOWN_BIN:
	case IdentifiedFileType::UNKNOWN_ELF:
	case IdentifiedFileType::UNKNOWN_ISO:
	case IdentifiedFileType::NORMAL_DIRECTORY:
	case IdentifiedFileType::PSP_SAVEDATA_DIRECTORY:
	case IdentifiedFileType::PSP_UMD_VIDEO_ISO:
		// Reverse logic.
		return false;
	default:
		return true;
	}
}

void GameScreen::StartLookups() {
	lookupsStarted_ = true;
	if (lookupTask_) {
		lookupsPending_ = true;
		return;
	}
	lookupTask_ = std::make_shared<LookupTask>();
	// Homebrew reuses real disc IDs often enough that we'd get false positives.
	const std::string updateId = info_->region == GameRegion::HOMEBREW ? std::string() : info_->id;
	g_threadManager.EnqueueTask(new IndependentTask(TaskType::IO_BLOCKING, TaskPriority::NORMAL,
		[task = lookupTask_, id = info_->id, updateId, fileType = info_->fileType, lang = g_Config.sLanguageIni]() {
		Lookups &result = task->result;
		if (!updateId.empty()) {
			result.hasInstalledUpdate = FindInstalledGameUpdate(updateId, &result.installedUpdate);
		}
		result.plugins = HLEPlugins::FindPlugins(id, lang);
		if (fileType == IdentifiedFileType::PSP_UMD_VIDEO_ISO) {
			result.umdVideoVSHPath = GetUmdVideoVSHPath();
		} else if (fileType == IdentifiedFileType::PSX_ISO) {
			result.ps1FirmwareProblem = PS1FirmwareProblem();
		}
		// Everything above is published by this store.
		task->done = true;
	}));
}

void GameScreen::dialogFinished(const Screen *dialog, DialogResult result) {
	// Could have been the firmware installer, or a deleted game update.
	if (lookupsStarted_) {
		StartLookups();
	}
	if (!strcmp(dialog->tag(), "Savedata")) {
		// Saves may have been deleted or imported there. update() recreates the views when the size is in.
		info_ = g_gameInfoCache->GetInfo(NULL, gamePath_, g_desiredFlags, &knownFlags_, GameInfoFlags::SAVEDATA_SIZE);
	}
	UITwoPaneBaseDialogScreen::dialogFinished(dialog, result);
}

// Both panes use isHomebrew_, and which is created first depends on orientation.
void GameScreen::BeforeCreateViews() {
	isHomebrew_ = info_ && info_->region == GameRegion::HOMEBREW;
}

void GameScreen::CreateContentViews(UI::ViewGroup *parent) {
	if (!info_) {
		// Shouldn't happen
		return;
	}

	const bool portrait = GetDeviceOrientation() == DeviceOrientation::Portrait;

	auto di = GetI18NCategory(I18NCat::DIALOG);
	auto ga = GetI18NCategory(I18NCat::GAME);

	// Information in the top left.
	// Back button to the bottom left.
	// Scrolling action menu to the right.
	using namespace UI;

	Margins actionMenuMargins(0, 12, 12, 0);

	ScrollView *leftScroll = new ScrollView(ORIENT_VERTICAL, new LinearLayoutParams(1.0f, Margins(0)));

	LinearLayout *leftColumn = new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT));
	leftColumn->SetPadding(Margins(12, 12, 12, 12));

	leftScroll->Add(leftColumn);

	parent->Add(leftScroll);

	const bool fileTypeSupportCRC = FileTypeSupportsCRC(info_->fileType);
	const bool fileTypeHasIcon = FileTypeHasIcon(info_->fileType);

	// Need an explicit size here because homebrew uses screenshots as icons.
	LinearLayout *mainGameInfo;
	if (portrait) {
		mainGameInfo = new LinearLayout(ORIENT_VERTICAL);
		leftColumn->Add(new Spacer(8.0f));
		if (fileTypeHasIcon && !(info_->icon.dataLoaded && info_->icon.data.empty())) {
			leftColumn->Add(new GameImageView(gamePath_, GameInfoFlags::ICON, new LinearLayoutParams(144 * 2, 80 * 2, UI::Margins(0))));
		}
		leftColumn->Add(mainGameInfo);
	} else {
		mainGameInfo = new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(1.0f));
		ViewGroup *badgeHolder = new LinearLayout(ORIENT_HORIZONTAL);
		if (fileTypeHasIcon && !(info_->icon.dataLoaded && info_->icon.data.empty())) {
			badgeHolder->Add(new GameImageView(gamePath_, GameInfoFlags::ICON, new LinearLayoutParams(144 * 2, 80 * 2, UI::Margins(0))));
		}
		badgeHolder->Add(mainGameInfo);
		leftColumn->Add(badgeHolder);
	}
	mainGameInfo->SetSpacing(3.0f);

	if (pmf_player_available() && fileTypeHasIcon && (knownFlags_ & GameInfoFlags::ICON1_PMF) && !info_->icon1pmf.empty()) {
		std::string pmfData;
		{
			std::lock_guard<std::mutex> guard(info_->lock);
			pmfData = info_->icon1pmf;
		}

		if (!pmfData.empty()) {
			leftColumn->Add(new PMFView(gamePath_, pmfData, new LinearLayoutParams(144 * 2, 80 * 2, UI::Margins(0, 10))));
		}
	}

	std::vector<GameDBInfo> dbInfos;
	const bool inGameDB = g_gameDB.GetGameInfos(info_->id_version, &dbInfos);

	// Show the game ID title below the icon. The top title will be from the DB.
	std::string title = info_->GetTitle();

	if (knownFlags_ & GameInfoFlags::PARAM_SFO) {
		TextView* tvTitle = mainGameInfo->Add(new TextView(title, ALIGN_LEFT | FLAG_WRAP_TEXT, false, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
		tvTitle->SetShadow(true);

		std::string regionID = ReplaceAll(info_->id_version, "_", " v");
		if (!regionID.empty()) {
			regionID += ": ";
		}

		if (info_->region != GameRegion::UNKNOWN) {
			regionID += GameRegionToString(info_->region);
		} else {
			regionID += IdentifiedFileTypeToString(info_->fileType);
		}

		TextView *tvID = mainGameInfo->Add(new TextView(regionID, ALIGN_LEFT | FLAG_WRAP_TEXT, true, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
		tvID->SetShadow(true);

		if (!info_->errorString.empty()) {
			mainGameInfo->Add(new NoticeView(NoticeLevel::WARN, info_->errorString, ""));
		}

		// Add information about extra memory (used by some mods).
		auto keys = info_->GetParamSFO().GetKeys();
		for (auto &iter : keys) {
			if (iter == "MEMSIZE") {
				mainGameInfo->Add(new TextView(iter + StringFromFormat(": %d", info_->GetParamSFO().GetValueInt(iter))))->SetTextSize(UI::TextSize::Small);
			}
			// We already show the version elsewhere.
			// else if (iter == "DISC_VERSION") {
			// 	mainGameInfo->Add(new TextView(iter + ": " + info_->GetParamSFO().GetValueString(iter)));
			// }
		}
	}

	LinearLayout *infoLayout = new LinearLayout(ORIENT_VERTICAL, new AnchorLayoutParams(10, 200, NONE, NONE));
	leftColumn->Add(infoLayout);

	if (info_->fileType == IdentifiedFileType::PSP_UMD_VIDEO_ISO && !lookupTask_ && lookupsStarted_ && lookups_.umdVideoVSHPath.empty()) {
		auto er = GetI18NCategory(I18NCat::ERRORS);
		leftColumn->Add(new NoticeView(NoticeLevel::INFO, ApplySafeSubstitutions(er->T("PSP firmware version %1 or later must be installed to play UMD video"), UMD_VIDEO_MIN_FIRMWARE), ""));
		leftColumn->Add(new Choice(di->T("More info"), ImageID("I_LINK_OUT_QUESTION"), new LinearLayoutParams(WRAP_CONTENT, WRAP_CONTENT)))->OnClick.Add([](UI::EventParams &e) {
			System_LaunchUrl(LaunchUrlType::BROWSER_URL, "https://www.ppsspp.org/docs/reference/umd-video/");
		});
	}

	// There's no Play button then, so say why.
	if (!lookups_.ps1FirmwareProblem.empty()) {
		leftColumn->Add(new NoticeView(NoticeLevel::INFO, lookups_.ps1FirmwareProblem, ""));
	}

	if ((knownFlags_ & GameInfoFlags::UNCOMPRESSED_SIZE) && (knownFlags_ & GameInfoFlags::SIZE)) {
		auto st = GetI18NCategory(I18NCat::STORE);  // Borrow the size string from here
		char temp[256];
		snprintf(temp, sizeof(temp), "%s: %s", st->T_cstr("Size"), NiceSizeFormat(info_->gameSizeOnDisk).c_str());
		if (info_->gameSizeUncompressed != info_->gameSizeOnDisk) {
			size_t len = strlen(temp);
			snprintf(temp + len, sizeof(temp) - len, " (%s: %s)", ga->T_cstr("Uncompressed"), NiceSizeFormat(info_->gameSizeUncompressed).c_str());
		}
		TextView *tvGameSize = mainGameInfo->Add(new TextView(temp, ALIGN_LEFT, true, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
		tvGameSize->SetShadow(true);
	}

	// Most game discs carry a firmware updater, which holds files we'd like to have, like the fonts.
	if ((knownFlags_ & GameInfoFlags::BUNDLED_UPDATE_INFO) && info_->bundledUpdate.present) {
		char temp[256];
		snprintf(temp, sizeof(temp), "%s: %s", ga->T_cstr("Firmware update on disc"), info_->bundledUpdate.Describe().c_str());
		TextView *tvUpdate = mainGameInfo->Add(new TextView(temp, ALIGN_LEFT, true, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
		tvUpdate->SetShadow(true);
	}

	if ((knownFlags_ & GameInfoFlags::SAVEDATA_SIZE)) {
		char temp[256];
		if (info_->saveDataSize > 0) {
			snprintf(temp, sizeof(temp), "%s: %s", ga->T_cstr("SaveData"), NiceSizeFormat(info_->saveDataSize).c_str());
			TextView *tvSaveDataSize = infoLayout->Add(new TextView(temp, ALIGN_LEFT, true, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
			tvSaveDataSize->SetShadow(true);
		}
		if (info_->installDataSize > 0) {
			snprintf(temp, sizeof(temp), "%s: %1.2f %s", ga->T_cstr("InstallData"), (float)(info_->installDataSize) / 1024.f / 1024.f, ga->T_cstr("MB"));
			TextView *tvInstallDataSize = infoLayout->Add(new TextView(temp, ALIGN_LEFT, true, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
			tvInstallDataSize->SetShadow(true);
		}
	}

	ClickableTextView *path = infoLayout->Add(new ClickableTextView(GetFriendlyPath(gamePath_), ALIGN_LEFT | FLAG_WRAP_TEXT, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
	path->SetShadow(true);
	path->SetTextSize(UI::TextSize::Small);
#ifdef _DEBUG
	path->OnClick.Add([](UI::EventParams &e) {
		TextView *view = dynamic_cast<TextView *>(e.v);
		if (view) {
			System_CopyStringToClipboard(view->GetText());
		}
		auto di = GetI18NCategory(I18NCat::DIALOG);
		g_OSD.Show(OSDType::MESSAGE_INFO, ApplySafeSubstitutions(di->T("Copied to clipboard: %1"), view->GetText()), 0.0f, "copyToClip");
	});
#endif

	std::string timeStr;
	if (g_Config.TimeTracker().GetPlayedTimeString(info_->id, &timeStr)) {
		LinearLayout *timeHoriz = infoLayout->Add(new LinearLayout(ORIENT_HORIZONTAL));

		TextView *tvPlayTime = timeHoriz->Add(new TextView(timeStr, ALIGN_LEFT, true, new LinearLayoutParams(0.0f, Gravity::G_VCENTER)));
		tvPlayTime->SetShadow(true);
		tvPlayTime->SetText(timeStr);

		auto di = GetI18NCategory(I18NCat::DIALOG);
		Choice *btnResetTime = timeHoriz->Add(new Choice(di->T("Reset"), new LinearLayoutParams(0.0f, Gravity::G_VCENTER)));
		btnResetTime->SetRoundCorners();
		btnResetTime->OnClick.Add([this, ga, timeStr, title](UI::EventParams &) {
			auto di = GetI18NCategory(I18NCat::DIALOG);
			auto gta = GetI18NCategory(I18NCat::GAME);
			std::string id = info_->id;
			std::string questionText(ga->T("Are you sure you want to reset the played time counter?"));
			questionText += "\n";
			questionText += timeStr;
			screenManager()->push(
				new UI::MessagePopupScreen(title, questionText, di->T("Reset"), di->T("Cancel"), [this, id](bool reset) {
				if (reset) {
					g_Config.TimeTracker().Reset(id);
					RecreateViews();
				}
			}));
		});
	}

	LinearLayout *crcHoriz = infoLayout->Add(new LinearLayout(ORIENT_HORIZONTAL));

	if (fileTypeSupportCRC) {
		if (Reporting::HasCRC(gamePath_)) {
			auto rp = GetI18NCategory(I18NCat::REPORTING);
			uint32_t crcVal = Reporting::RetrieveCRC(gamePath_);
			std::string crc = StringFromFormat("%08X", crcVal);

			// CRC button makes sense.
			TextView *tvCRC = crcHoriz->Add(new TextView(ReplaceAll(rp->T("FeedbackCRCValue", "Disc CRC: %1"), "%1", crc), ALIGN_LEFT, true, new LinearLayoutParams(0.0, Gravity::G_VCENTER)));
			tvCRC->SetShadow(true);

			if (System_GetPropertyBool(SYSPROP_HAS_TEXT_CLIPBOARD)) {
				Choice *tvCRCCopy = crcHoriz->Add(new Choice(ImageID("I_FILE_COPY"), new LinearLayoutParams(0.0, Gravity::G_VCENTER)));
				tvCRCCopy->SetRoundCorners();
				tvCRCCopy->OnClick.Add([this](UI::EventParams &) {
					auto di = GetI18NCategory(I18NCat::DIALOG);
					u32 crc = Reporting::RetrieveCRC(gamePath_);
					char buffer[16];
					snprintf(buffer, sizeof(buffer), "%08X", crc);
					System_CopyStringToClipboard(buffer);
					// Success indication. Not worth a translatable string.
					g_OSD.Show(OSDType::MESSAGE_INFO, ApplySafeSubstitutions(di->T("Copied to clipboard: %1"), buffer), 0.0f, "copyToClip");
				});
			}

			// Let's check the CRC in the game database, looking up the ID and also matching the crc.
			std::vector<GameDBInfo> dbInfos;
			if ((knownFlags_ & GameInfoFlags::PARAM_SFO) && g_gameDB.GetGameInfos(info_->id_version, &dbInfos)) {
				bool found = false;
				for (const auto &dbInfo : dbInfos) {
					if (dbInfo.crc == crcVal) {
						found = true;
					}
				}
				if (found) {
					NoticeView *tvVerified = infoLayout->Add(new NoticeView(NoticeLevel::INFO, ga->T("ISO OK according to the ReDump project"), "", new LinearLayoutParams(WRAP_CONTENT, WRAP_CONTENT)));
					tvVerified->SetLevel(NoticeLevel::SUCCESS);
					tvVerified->SetRoundCorners();
				}
			}
		} else if (!isHomebrew_) {
			if ((knownFlags_ & GameInfoFlags::PARAM_SFO) && !inGameDB) {
				// tvVerified_->SetText(ga->T("Game ID unknown - not in the ReDump database"));
				// tvVerified_->SetVisibility(UI::V_VISIBLE);
				// tvVerified_->SetLevel(NoticeLevel::WARN);
			} else if ((knownFlags_ & GameInfoFlags::UNCOMPRESSED_SIZE) && info_->gameSizeUncompressed != 0) {  // don't do this check if info_ still pending
				bool found = false;
				for (auto &dbInfo : dbInfos) {
					// TODO: Doesn't take CSO/CHD into account.
					if (info_->gameSizeUncompressed == dbInfo.size) {
						found = true;
					}
				}
				if (!found) {
					// tvVerified_->SetText(ga->T("File size incorrect, bad or modified ISO"));
					// tvVerified_->SetVisibility(UI::V_VISIBLE);
					// tvVerified_->SetLevel(NoticeLevel::ERROR);
					// INFO_LOG(Log::Loader, "File size %d not matching game DB", (int)info_->gameSizeUncompressed);
				}

				NoticeView *tvVerified = infoLayout->Add(new NoticeView(NoticeLevel::INFO, ga->T("Click \"Calculate CRC\" to verify ISO"), "", new LinearLayoutParams(WRAP_CONTENT, WRAP_CONTENT)));
				tvVerified->SetVisibility(UI::V_VISIBLE);
				tvVerified->SetLevel(NoticeLevel::INFO);
				tvVerified->SetRoundCorners();
			}
		}
	}

	// An installed game update replaces the disc's executable, so it's worth saying so here -
	// otherwise there's nothing in the UI to explain why a patched game is running.
	const InstalledGameUpdate &installedUpdate = lookups_.installedUpdate;
	if (lookups_.hasInstalledUpdate) {
		infoLayout->Add(new ItemHeader(ga->T("Game update")));
		std::string updateLine = installedUpdate.title;
		if (!installedUpdate.appVer.empty()) {
			const std::string version = ApplySafeSubstitutions(ga->T("Version %1"), installedUpdate.appVer);
			updateLine = updateLine.empty() ? version : updateLine + " - " + version;
		}
		if (updateLine.empty()) {
			updateLine = ga->T("Installed");
		}
		updateLine += " - " + NiceSizeFormat(installedUpdate.sizeOnDisk);
		infoLayout->Add(new TextView(updateLine, ALIGN_LEFT, true))->SetBullet(true);
		infoLayout->Add(new TextView(GetFriendlyPath(installedUpdate.folder), ALIGN_LEFT | FLAG_WRAP_TEXT, true))->SetBullet(true);
	}

	// Show plugin info_, if any. Later might add checkboxes.
	const std::vector<HLEPlugins::PluginInfo> &plugins = lookups_.plugins;
	if (!plugins.empty()) {
		auto sy = GetI18NCategory(I18NCat::SYSTEM);
		infoLayout->Add(new ItemHeader(sy->T("Plugins")));
		for (const auto &plugin : plugins) {
			infoLayout->Add(new TextView(plugin.name, ALIGN_LEFT, true))->SetBullet(true);
		}
	}

	infoLayout->Add(new GameImageView(gamePath_, GameInfoFlags::PIC0, new LinearLayoutParams(UI::Margins(0))));

	if (GamePacker::IsBusy()) {
		leftColumn->Add(new Spacer(PACK_BAR_HEIGHT));
	}
}

void GameScreen::CreateSettingsViews(UI::ViewGroup *rightColumn, bool inPopup) {
	using namespace UI;

	auto di = GetI18NCategory(I18NCat::DIALOG);
	auto ga = GetI18NCategory(I18NCat::GAME);

	const bool fileTypeSupportCRC = FileTypeSupportsCRC(info_->fileType);
	const bool portrait = GetDeviceOrientation() == DeviceOrientation::Portrait;
	const Path ps1PBPPath = !inGame_ ? PS1PBPPath(gamePath_, info_->fileType) : Path();

	ChoiceGroupList *rightColumnItems = rightColumn->Add(new ChoiceGroupList());
	rightColumnItems->SetSpacing(12.0f);

	// UMD Video plays in the XMB, with the disc in the drive.
	const Path vshPath = info_->fileType == IdentifiedFileType::PSP_UMD_VIDEO_ISO ? lookups_.umdVideoVSHPath : Path();
	if (!inGame_ && ((FileTypeIsPlayable(info_->fileType) && lookups_.ps1FirmwareProblem.empty()) || !vshPath.empty())) {
		Choice *play = rightColumnItems->Add(new ChoiceGroup())->Add(new Choice(ga->T("Play"), ImageID("I_PLAY")));
		play->OnClick.Add([this, vshPath, ps1PBPPath](UI::EventParams &e) {
			if (!ps1PBPPath.empty()) {
				LaunchPS1PBP(screenManager(), this, ps1PBPPath, info_->GetTitle());
			} else if (vshPath.empty()) {
				screenManager()->switchScreen(new EmuScreen(gamePath_));
			} else {
				screenManager()->switchScreen(new EmuScreen(vshPath, gamePath_, true));
			}
		});
		// The file is being read, and maybe about to be replaced.
		play->SetEnabled(!GamePacker::IsPacking(gamePath_));
	}
	if (!ps1PBPPath.empty()) {
		std::unique_ptr<FileLoader> loader(ConstructFileLoader(ps1PBPPath));
		std::vector<PS1PBPDisc> discs;
		std::string error;
		if (GetPS1PBPDiscs(loader.get(), &discs, &error) && discs.size() > 1) {
			Choice *selectDisc = rightColumnItems->Add(new ChoiceGroup())->Add(new Choice(ga->T("Select Disc"), ImageID("I_UMD")));
			selectDisc->OnClick.Add([this, ps1PBPPath](UI::EventParams &) {
				LaunchPS1PBP(screenManager(), this, ps1PBPPath, info_->GetTitle());
			});
		}
	}

	// Only added if something ends up in it.
	ChoiceGroup *choices = new ChoiceGroup();

	if (!info_->id.empty() && !inGame_) {
		if (info_->hasConfig) {
			// Only show the Game Settings button here if the game has a config. Always showing it
			// is confusing since it'll just control the global settings.
			Choice *btnGameSettings = choices->Add(new Choice(ga->T("Game Settings"), ImageID("I_GEAR")));
			btnGameSettings->OnClick.Handle(this, &GameScreen::OnGameSettings);

			Choice *btnDeleteGameConfig = choices->Add(new Choice(ga->T("Delete Game Config"), ImageID("I_TRASHCAN")));
			btnDeleteGameConfig->OnClick.Handle(this, &GameScreen::OnDeleteConfig);
		} else {
			Choice *btnCreateGameConfig = choices->Add(new Choice(ga->T("Create Game Config"), ImageID("I_GEAR_STAR")));
			btnCreateGameConfig->OnClick.Handle(this, &GameScreen::OnCreateConfig);
		}
	}

	if (g_Config.bEnableCheats) {
		auto pa = GetI18NCategory(I18NCat::PAUSE);
		choices->Add(new Choice(pa->T("Cheats"), ImageID("I_CHEAT")))->OnClick.Add([this](UI::EventParams &e) {
			screenManager()->push(new CwCheatScreen(gamePath_));
		});
	}

	const bool packing = GamePacker::IsPacking(gamePath_);
	if (fileTypeSupportCRC && !isHomebrew_ && !Reporting::HasCRC(gamePath_) && !packing) {
		choices->Add(new Choice(ga->T("Calculate CRC"), ImageID("I_CHECKMARK")))->OnClick.Add([this](UI::EventParams &) {
			Reporting::QueueCRC(gamePath_);
			CRC32string = "...";  // signal that we're waiting for it. Kinda ugly.
		});
	}
	if (choices->GetNumSubviews() > 0) {
		rightColumnItems->Add(choices);
	} else {
		delete choices;
	}

	packBarShown_ = GamePacker::IsBusy();
	if (packBarShown_) {
		rightColumnItems->Add(new Spacer(PACK_BAR_HEIGHT));
	}
}

void GameScreen::DrawForeground(UIContext &dc) {
	GamePacker::Status status;
	if (!GamePacker::GetStatus(&status)) {
		return;
	}
	auto ga = GetI18NCategory(I18NCat::GAME);

	const Bounds &screen = root_ ? root_->GetBounds() : dc.GetBounds();
	const Bounds bar(screen.x, screen.y2() - PACK_BAR_HEIGHT, screen.w, PACK_BAR_HEIGHT);
	dc.FillRect(UI::Drawable(0xE0202020), bar);
	const Bounds track = bar.Inset(8.0f, 8.0f);
	dc.FillRect(UI::Drawable(0x30FFFFFF), track);
	Bounds fill = track;
	fill.w *= status.progress;
	dc.FillRect(dc.GetTheme().itemFocusedStyle.background, fill);

	std::string text = status.label + StringFromFormat("  %d%%", (int)(status.progress * 100.0f));
	if (status.aborting) {
		text += "  " + std::string(ga->T("Cancelling..."));
	} else if (status.etaSeconds >= 0.0) {
		const int seconds = (int)(status.etaSeconds + 0.5);
		std::string eta = seconds >= 3600 ? StringFromFormat("%d:%02d:%02d", seconds / 3600, (seconds / 60) % 60, seconds % 60) : StringFromFormat("%d:%02d", seconds / 60, seconds % 60);
		text += "  " + ApplySafeSubstitutions(ga->T("PackTimeLeft", "~%1 left"), eta);
	}
	dc.SetFontScale(0.8f, 0.8f);
	dc.DrawTextRectSqueeze(dc.GetTheme().uiFont, text, track.Inset(8.0f, 0.0f), 0xFFFFFFFF, ALIGN_CENTER);
	dc.SetFontScale(1.0f, 1.0f);
}

void GameScreen::CreateContextMenu(UI::ViewGroup *parent) {
	using namespace UI;

	auto di = GetI18NCategory(I18NCat::DIALOG);
	auto ga = GetI18NCategory(I18NCat::GAME);

	// The groups are only added if something ends up in them.
	auto addGroup = [parent](ChoiceGroup *group) {
		if (group->GetNumSubviews() > 0) {
			parent->Add(group);
		} else {
			delete group;
		}
	};

	ChoiceGroup *links = new ChoiceGroup();

	// The report site only has PSP games.
	const bool isPSPGame = FileTypeSupportsCRC(info_->fileType) || info_->fileType == IdentifiedFileType::PSP_DISC_DIRECTORY;
	if (isPSPGame && !isHomebrew_ && !info_->id.empty()) {
		const std::string url = "https://report.ppsspp.org/release/" + info_->id;
		links->Add(new Choice(ga->T("Compatibility reports"), ImageID("I_LINK_OUT")))->OnClick.Add([url](UI::EventParams &e) {
			System_LaunchUrl(LaunchUrlType::BROWSER_URL, url);
		});
	}

	if (System_GetPropertyBool(SYSPROP_CAN_SHOW_FILE)) {
		links->Add(new Choice(di->T("Show in folder"), ImageID("I_FOLDER")))->OnClick.Add([this](UI::EventParams &e) {
			System_ShowFileInFolder(gamePath_);
		});
	}

	if (System_GetPropertyBool(SYSPROP_HAS_DEEP_LINKS)) {
		Choice *btnCopyDeepLink = links->Add(new Choice(di->T("Copy deep link"), ImageID("I_FILE_COPY")));
		btnCopyDeepLink->OnClick.Add([this](UI::EventParams &e) {
			auto di = GetI18NCategory(I18NCat::DIALOG);
			const std::string deepLink = gamePath_.ToString();
			copyDeepLinkForPath(deepLink);
			// Success indication. Not worth a translatable string.
			g_OSD.Show(OSDType::MESSAGE_INFO, ApplySafeSubstitutions(di->T("Copied to clipboard: %1"), deepLink), 0.0f, "copyToClip");
		});
	}

	addGroup(links);

	ChoiceGroup *saveOptions = new ChoiceGroup();

	if (info_->saveDataSize || info_->installDataSize) {
		auto sa = GetI18NCategory(I18NCat::SAVEDATA);
		saveOptions->Add(new Choice(sa->T("Savedata Manager"), ImageID("I_FILE_SAVE")))->OnClick.Add([this](UI::EventParams &e) {
			screenManager()->push(new SavedataScreen(gamePath_));
		});
	}
	if (info_->saveDataSize && CanShareFiles()) {
		auto sa = GetI18NCategory(I18NCat::SAVEDATA);
		saveOptions->Add(new Choice(sa->T("Export all saves for this game"), ImageID("I_SHARE")))->OnClick.Add([this](UI::EventParams &e) {
			ExportAllGameSavesForGame(info_.get());
		});
	}
	// Not from under a running game.
	if (info_->saveDataSize && !inGame_) {
		Choice *btnDeleteSaveData = new Choice(ga->T("Delete Save Data"), ImageID("I_TRASHCAN"));
		saveOptions->Add(btnDeleteSaveData)->OnClick.Handle(this, &GameScreen::OnDeleteSaveData);
	}
	if (!inGame_ && lookups_.hasInstalledUpdate) {
		Choice *btnDeleteUpdate = saveOptions->Add(new Choice(ga->T("Delete game update"), ImageID("I_TRASHCAN")));
		btnDeleteUpdate->OnClick.Handle(this, &GameScreen::OnDeleteGameUpdate);
	}
	addGroup(saveOptions);

	ChoiceGroup *systemOptions = new ChoiceGroup();

	if (info_->pic1.texture) {
		Choice *btnSetBackground = systemOptions->Add(new Choice(ga->T("Use background as UI background"), ImageID("I_DISPLAY")));
		btnSetBackground->OnClick.Handle(this, &GameScreen::OnSetBackground);
	}

	if ((knownFlags_ & GameInfoFlags::PARAM_SFO) && System_GetPropertyBool(SYSPROP_CAN_CREATE_SHORTCUT)) {
		systemOptions->Add(new Choice(ga->T("Create Shortcut"), ImageID("I_SHORTCUT")))->OnClick.Add([this](UI::EventParams &e) {
			GameInfoFlags hasFlags;
			std::shared_ptr<GameInfo> info_ = g_gameInfoCache->GetInfo(NULL, gamePath_, GameInfoFlags::PARAM_SFO, &hasFlags);
			if (hasFlags & GameInfoFlags::PARAM_SFO) {
				System_CreateGameShortcut(gamePath_, info_->GetTitle());
				g_OSD.Show(OSDType::MESSAGE_SUCCESS, GetI18NCategory(I18NCat::GAME)->T("Desktop shortcut created"), 2.0f);
			}
		});
	}
	// TODO: This is synchronous, bad!
	if (!inGame_ && g_recentFiles.ContainsFile(gamePath_.ToString())) {
		Choice *removeButton = systemOptions->Add(new Choice(ga->T("Remove From Recent"), ImageID("I_UNPIN")));
		removeButton->OnClick.Add([this](UI::EventParams &e) {
			g_recentFiles.Remove(gamePath_.ToString());
			System_PostUIMessage(UIMessage::GAME_SELECTED, "");
			// We're under the context menu, so close in update() once it's gone.
			gameRemoved_ = true;
		});
	}

	// Most discs carry a firmware updater, and the firmware inside it is what our flash0 wants.
	// Not while a game is running, though - installing wipes the NAND the running game has mounted.
	if (!inGame_ && (knownFlags_ & GameInfoFlags::BUNDLED_UPDATE_INFO) && info_->bundledUpdate.present) {
		auto iz = GetI18NCategory(I18NCat::INSTALLZIP);
		Choice *btnInstallFirmware = systemOptions->Add(new Choice(iz->T("Install PSP firmware update"), ImageID("I_FOLDER_UPLOAD")));
		const BundledUpdateInfo update = info_->bundledUpdate;
		btnInstallFirmware->OnClick.Add([this, update](UI::EventParams &e) {
			screenManager()->push(new InstallUpdateScreen(gamePath_, update.title, update.archiveSize));
		});
	}

	addGroup(systemOptions);

	ChoiceGroup *gameHandling = new ChoiceGroup();

	if (GamePacker::IsPacking(gamePath_)) {
		gameHandling->Add(new Choice(di->T("Cancel"), ImageID("I_STOP")))->OnClick.Add([](UI::EventParams &) {
			GamePacker::Abort();
		});
	} else if (!inGame_ && !isHomebrew_ && FileTypeSupportsCRC(info_->fileType)) {
		// Homebrew and PS1 EBOOTs aren't disc images.
		const GamePacker::Container packContainer = GamePacker::DetectContainer(gamePath_, nullptr);
		if (packContainer != GamePacker::Container::None) {
			Choice *compress = gameHandling->Add(new Choice(ga->T("Compress game"), ImageID("I_UMD")));
			compress->OnClick.Add([this, packContainer](UI::EventParams &) {
				screenManager()->push(new GamePackPopupScreen(gamePath_, packContainer));
			});
			// Not while the CRC is read, another game is compressed, or a game runs (it could be this one).
			compress->SetEnabled(GamePacker::CanStart() && CRC32string != "...");
		}
	}

	// Don't want to be able to delete the game while it's running, or being compressed.
	if (!inGame_ && !GamePacker::IsPacking(gamePath_)) {
		Choice *deleteChoice = gameHandling->Add(new Choice(ga->T("Delete Game"), ImageID("I_WARNING")));
		deleteChoice->OnClick.Handle(this, &GameScreen::OnDeleteGame);
	}
	addGroup(gameHandling);
}

void GameScreen::OnDeleteGameUpdate(UI::EventParams &e) {
	if (!lookups_.hasInstalledUpdate) {
		return;
	}
	const InstalledGameUpdate &installedUpdate = lookups_.installedUpdate;
	auto di = GetI18NCategory(I18NCat::DIALOG);
	auto ga = GetI18NCategory(I18NCat::GAME);

	std::string prompt(ga->T("DeleteConfirmGameUpdate", "Do you really want to remove the installed update?\nThe game will go back to running the version on the disc."));
	prompt += "\n\n";
	// Say exactly what disappears - for a digital game the folder holds the game itself, so only
	// the update's executable goes.
	prompt += GetFriendlyPath(installedUpdate.sharesFolderWithGame ? installedUpdate.pbootPath : installedUpdate.folder);

	const bool trashAvailable = System_GetPropertyBool(SYSPROP_HAS_TRASH_BIN);
	const InstalledGameUpdate update = installedUpdate;
	screenManager()->push(
		new UI::MessagePopupScreen(ga->T("Delete game update"), prompt, trashAvailable ? di->T("Move to trash") : di->T("Delete"), di->T("Cancel"),
			[this, update](bool yes) {
		if (!yes) {
			return;
		}
		if (!DeleteInstalledGameUpdate(update)) {
			auto er = GetI18NCategory(I18NCat::ERRORS);
			g_OSD.Show(OSDType::MESSAGE_ERROR, er->T("Failed to delete the game update"));
		}
		RecreateViews();
	}));
}

void GameScreen::OnCreateConfig(UI::EventParams &e) {
	if (!info_->Ready(GameInfoFlags::PARAM_SFO)) {
		return;
	}
	g_Config.CreateGameConfig(info_->id);
	g_Config.SaveGameConfig(info_->id, info_->GetTitle());
	info_->hasConfig = true;

	screenManager()->topScreen()->RecreateViews();
}

std::string_view GameScreen::GetTitle() const {
	if (!info_->Ready(GameInfoFlags::PARAM_SFO)) {
		return "";
	}

	// Don't look up homebrew in the database, sometimes they take IDs from games.
	if (info_->fileType != IdentifiedFileType::PSP_PBP_DIRECTORY) {
		if (knownFlags_ & GameInfoFlags::PARAM_SFO) {
			titleCache_ = info_->GetDBTitle();
		}
	} else {
		titleCache_ = info_->GetTitle();
	}
	return titleCache_;
}

void GameScreen::OnDeleteConfig(UI::EventParams &e) {
	auto di = GetI18NCategory(I18NCat::DIALOG);
	const bool trashAvailable = System_GetPropertyBool(SYSPROP_HAS_TRASH_BIN);
	screenManager()->push(
		new UI::MessagePopupScreen(di->T("Delete"), di->T("DeleteConfirmGameConfig", "Do you really want to delete the settings for this game?"),
			trashAvailable ? di->T("Move to trash") : di->T("Delete"), di->T("Cancel"), [this](bool result) {
		if (!result) {
			return;
		}
		std::shared_ptr<GameInfo> info = g_gameInfoCache->GetInfo(nullptr, gamePath_, GameInfoFlags::PARAM_SFO);
		if (!info->Ready(GameInfoFlags::PARAM_SFO)) {
			return;
		}
		g_Config.DeleteGameConfig(info->id);
		info->hasConfig = false;
		RecreateViews();
	}));
}

void GameScreen::OnGameSettings(UI::EventParams &e) {
	std::shared_ptr<GameInfo> info_ = g_gameInfoCache->GetInfo(NULL, gamePath_, GameInfoFlags::PARAM_SFO);
	if (info_ && info_->Ready(GameInfoFlags::PARAM_SFO)) {
		// The cache has already replaced the ID of homebrew with a generated one.
		screenManager()->push(new GameSettingsScreen(gamePath_, info_->id, true));
	}
}

void GameScreen::OnDeleteSaveData(UI::EventParams &e) {
	std::shared_ptr<GameInfo> info_ = g_gameInfoCache->GetInfo(NULL, gamePath_, GameInfoFlags::PARAM_SFO | GameInfoFlags::SIZE);
	if (info_) {
		// Check that there's any savedata to delete
		if (info_->saveDataSize) {
			const bool trashAvailable = System_GetPropertyBool(SYSPROP_HAS_TRASH_BIN);
			auto di = GetI18NCategory(I18NCat::DIALOG);
			Path gamePath = gamePath_;
			screenManager()->push(
				new UI::MessagePopupScreen(di->T("Delete"), di->T("DeleteConfirmAll", "Do you really want to delete all\nyour save data for this game?"), trashAvailable ? di->T("Move to trash") : di->T("Delete"), di->T("Cancel"),
					[this, gamePath](bool yes) {
				if (yes) {
					std::shared_ptr<GameInfo> info_ = g_gameInfoCache->GetInfo(NULL, gamePath, GameInfoFlags::PARAM_SFO);
					info_->DeleteAllSaveData();
					info_->saveDataSize = 0;
					info_->installDataSize = 0;
					RecreateViews();
				}
			}));
		}
	}
}

void GameScreen::OnDeleteGame(UI::EventParams &e) {
	std::shared_ptr<GameInfo> info_ = g_gameInfoCache->GetInfo(NULL, gamePath_, GameInfoFlags::PARAM_SFO);
	if (info_->Ready(GameInfoFlags::PARAM_SFO)) {
		auto di = GetI18NCategory(I18NCat::DIALOG);
		auto ga = GetI18NCategory(I18NCat::GAME);
		std::string prompt;
		prompt = di->T("DeleteConfirmGame", "Do you really want to delete this game\nfrom your device? You can't undo this.");
		prompt += "\n\n" + GetFriendlyPath(gamePath_);
		const bool trashAvailable = System_GetPropertyBool(SYSPROP_HAS_TRASH_BIN);
		Path gamePath = gamePath_;
		screenManager()->push(
			new UI::MessagePopupScreen(ga->T("Delete Game"), prompt, trashAvailable ? di->T("Move to trash") : di->T("Delete"), di->T("Cancel"),
				[this, gamePath](bool yes) {
			if (yes) {
				std::shared_ptr<GameInfo> info_ = g_gameInfoCache->GetInfo(NULL, gamePath, GameInfoFlags::PARAM_SFO);
				if (!info_->Delete()) {
					// Not every file type can be deleted from here, and a delete can fail.
					g_OSD.Show(OSDType::MESSAGE_ERROR, GetI18NCategory(I18NCat::SYSTEM)->T("Failed"), GetFriendlyPath(gamePath));
					return;
				}
				g_gameInfoCache->Clear();
				g_recentFiles.Remove(gamePath.c_str());
				// We're under this popup (and maybe the context menu), so close in update() once they're gone.
				gameRemoved_ = true;
			}
		}));
	}
}

void GameScreen::OnSetBackground(UI::EventParams &e) {
	auto ga = GetI18NCategory(I18NCat::GAME);
	std::shared_ptr<GameInfo> info = g_gameInfoCache->GetInfo(nullptr, gamePath_, GameInfoFlags::PIC1);
	if (!info->Ready(GameInfoFlags::PIC1)) {
		return;
	}

	GameInfoTex *pic = nullptr;
	if (info->pic1.dataLoaded && info->pic1.data.size()) {
		pic = &info->pic1;
	}

	if (pic) {
		const Path bgPng = GetSysDirectory(DIRECTORY_SYSTEM) / "background.png";
		File::WriteStringToFile(false, pic->data, bgPng);
	}

	// Reinitializes the UI background.
	UIBackgroundShutdown();
}
