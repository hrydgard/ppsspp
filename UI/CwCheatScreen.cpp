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

#include "ppsspp_config.h"
#include "ext/xxhash.h"
#include "Common/UI/UI.h"
#include "Common/UI/PopupScreens.h"

#include "Common/Data/Text/I18n.h"
#include "Common/Data/Encoding/Utf8.h"
#include "Common/File/FileUtil.h"
#include "Common/Net/HTTPClient.h"
#include "Common/StringUtils.h"
#include "Common/Thread/Promise.h"
#include "Common/Thread/ThreadManager.h"
#include "Common/System/System.h"
#include "Common/System/Request.h"
#include "Common/UI/ScreenManager.h"
#include "Core/System.h"
#include "Core/Config.h"
#include "Core/CwCheat.h"
#include "Core/MIPS/JitCommon/JitCommon.h"
#undef new
#ifdef SYSTEM_RAPIDJSON
#include <rapidjson/document.h>
#else
#include "ext/rapidjson/include/rapidjson/document.h"
#endif
#include "Common/DbgNew.h"
#include "UI/GameInfoCache.h"
#include "UI/CwCheatScreen.h"
#include "UI/MiscViews.h"

static const int FILE_CHECK_FRAME_INTERVAL = 53;

constexpr char g_cheatDBListUrl[] = "https://metadata.ppsspp.org/cheats.json";

static Path GetGlobalCheatFilePath() {
	return GetSysDirectory(DIRECTORY_CHEATS) / "cheat.db";
}

// Shows what a cheat does: each operation next to the lines it comes from.
class CheatInfoScreen : public UI::PopupScreen {
public:
	CheatInfoScreen(const CheatFileInfo &info) : UI::PopupScreen(info.name, T(I18NCat::DIALOG, "Back")), info_(info) {
		// Each line becomes several views, so extremely long cheats would run out of memory.
		if (info_.lines.size() > MAX_LINES) {
			info_.lines.resize(MAX_LINES);
			truncated_ = true;
		}
	}

	const char *tag() const override { return "CheatInfo"; }

protected:
	UI::Size PopupWidth() const override { return 900; }
	bool ShowButtons() const override { return true; }

	void CreatePopupContents(UI::ViewGroup *parent) override {
		using namespace UI;

		// With a game running, addresses say where they are, and writes into code show the instructions.
		std::vector<CheatDisasmLine> disasm;
		if (PSP_IsInited()) {
			const CheatDisasmContext context = CheatDisasmContextForGame();
			disasm = DisassembleCheat(info_.lines, info_.format, &context);
		} else {
			disasm = DisassembleCheat(info_.lines, info_.format);
		}

		// The weight gives the list what's left of the popup after the title and buttons, so it scrolls.
		ScrollView *scroll = parent->Add(new ScrollView(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, 1.0f)));
		LinearLayout *content = scroll->Add(new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
		content->SetSpacing(4.0f);

		const char *prefix = info_.format == CheatCodeFormat::PSPAR ? "_M" : "_L";
		for (const CheatDisasmLine &line : disasm) {
			LinearLayout *row = content->Add(new LinearLayout(ORIENT_HORIZONTAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));

			std::string raw;
			for (int i = line.firstLine; i < line.firstLine + line.numLines && i < (int)info_.lines.size(); i++) {
				if (!raw.empty()) {
					raw += '\n';
				}
				raw += StringFromFormat("%s 0x%08X 0x%08X", prefix, info_.lines[i].part1, info_.lines[i].part2);
			}
			TextView *rawView = row->Add(new TextView(raw, new LinearLayoutParams(270.0f, WRAP_CONTENT)));
			rawView->SetTextSize(TextSize::Small);
			rawView->SetTextColor(0x90FFFFFF);

			LinearLayout *right = row->Add(new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, 1.0f, Margins(line.depth * 24, 0, 0, 0))));
			right->Add(new TextView(line.text, FLAG_WRAP_TEXT, false, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
			for (const std::string &where : line.where) {
				TextView *whereView = right->Add(new TextView(where, FLAG_WRAP_TEXT, true, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, Margins(16, 0, 0, 0))));
				whereView->SetTextColor(0xB0FFFFFF);
			}
			for (const std::string &note : line.notes) {
				TextView *noteView = right->Add(new TextView(note, FLAG_WRAP_TEXT, true, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, Margins(16, 0, 0, 0))));
				noteView->SetTextColor(0xFFFFD080);
			}
		}
		if (truncated_) {
			content->Add(new TextView("..."));
		}
	}

private:
	static constexpr size_t MAX_LINES = 500;

	CheatFileInfo info_;
	bool truncated_ = false;
};

struct CheatDatabaseDownloadInfo {
	std::string name;
	std::string maintainer;
	std::string url;
};

// Use rapidjson to parse the cheat database list.
std::vector<CheatDatabaseDownloadInfo> ParseJson(std::string_view json) {
	rapidjson::Document d;
	d.Parse(json.data(), json.size());

	std::vector<CheatDatabaseDownloadInfo> downloads;

	if (d.HasParseError()) {
		ERROR_LOG(Log::CwCheats, "Failed to parse cheat database list: %.*s", STR_VIEW(json));
		return downloads;
	}
	if (!d.IsObject()) {
		ERROR_LOG(Log::CwCheats, "1");
		return downloads;
	}
	if (!d.HasMember("databases") || !d["databases"].IsArray()) {
		ERROR_LOG(Log::CwCheats, "databases is not an array");
		return downloads;
	}

	const auto& dbs = d["databases"];
	for (auto& db : dbs.GetArray()) {
		if (!db.IsObject())
			continue;
		CheatDatabaseDownloadInfo info;
		if (!db.HasMember("name") || !db["name"].IsString())
			continue;
		info.name = db["name"].GetString();
		if (!db.HasMember("maintainer") || !db["maintainer"].IsString())
			continue;
		info.maintainer = db["maintainer"].GetString();
		if (!db.HasMember("url") || !db["url"].IsString())
			continue;
		info.url = db["url"].GetString();
		downloads.push_back(info);
	}
	return downloads;
}

class CwCheatDownloadPopupScreen : public UI::PopupScreen {
public:
	CwCheatDownloadPopupScreen();

	void CreatePopupContents(UI::ViewGroup *parent) override;
	void update() override;

	const char *tag() const override { return "CwCheatDownloadScreen"; }

	const std::string &ChosenUrl() const { return chosenUrl_; }

private:
	std::shared_ptr<http::Request> cheatsRequest_;
	std::string chosenUrl_;
	std::vector<CheatDatabaseDownloadInfo> cheatDbs_;
};

CwCheatDownloadPopupScreen::CwCheatDownloadPopupScreen() : PopupScreen(T(I18NCat::CWCHEATS, "Download cheat database"), T(I18NCat::DIALOG, "Back")) {
	cheatsRequest_ = g_DownloadManager.StartDownload(g_cheatDBListUrl, Path(), http::RequestFlags::KeepInMemory, nullptr, "cheatdblist");
}

void CwCheatDownloadPopupScreen::update() {
	UI::PopupScreen::update();
	if (cheatsRequest_ && cheatsRequest_->Done()) {
		std::string data;
		cheatsRequest_->buffer().TakeAll(&data);
		cheatDbs_ = ParseJson(data);
		cheatsRequest_.reset();
		RecreateViews();
	}
}

void CwCheatDownloadPopupScreen::CreatePopupContents(UI::ViewGroup *parent) {
	using namespace UI;
	auto cw = GetI18NCategory(I18NCat::CWCHEATS);

	// The list of databases is downloaded, so it can be longer than the screen.
	ScrollView *scroll = parent->Add(new ScrollView(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, 1.0f)));
	PopupChoiceGroupList *content = scroll->Add(new PopupChoiceGroupList());
	content->SetSpacing(12.0f);

	if (File::Exists(GetGlobalCheatFilePath())) {
		content->Add(new ChoiceGroup())->Add(new NoticeView(NoticeLevel::WARN, cw->T("A cheat database already exists. Downloading a new one will overwrite it."), ""));
	}

	ChoiceGroup *dbs = content->Add(new ChoiceGroup());

	for (auto &db : cheatDbs_) {
		dbs->Add(new Choice(db.name + " - " + db.maintainer, ImageID("I_DOWNLOAD")))->OnClick.Add([this, url = db.url](UI::EventParams &) {
			INFO_LOG(Log::CwCheats, "Chosen cheat database URL: %s", url.c_str());
			chosenUrl_ = url;
			TriggerFinish(DialogResult::DR_OK);
		});
	}
}

CwCheatScreen::CwCheatScreen(const Path &gamePath)
	: UITwoPaneBaseDialogScreen(gamePath, TwoPaneFlags::Default) {
}

CwCheatScreen::~CwCheatScreen() {
	delete engine_;
}

bool CwCheatScreen::WantsTextInput() const {
	// We don't want to pop a software keyboard on the cheat screen, just for type-to-search.
	return !System_GetPropertyBool(SYSPROP_KEYBOARD_IS_SOFT);
}

bool CwCheatScreen::TryLoadCheatInfo() {
	std::shared_ptr<GameInfo> info = g_gameInfoCache->GetInfo(nullptr, gamePath_, GameInfoFlags::PARAM_SFO);
	if (!info->Ready(GameInfoFlags::PARAM_SFO)) {
		return false;
	}
	// The cache has already replaced the ID of homebrew with a generated one.
	const std::string &gameID = info->id;

	if (!engine_ || gameID != gameID_) {
		gameID_ = gameID;
		delete engine_;
		engine_ = new CWCheatEngine(gameID_);
		engine_->CreateCheatFile();
	}

	// We won't parse this, just using it to detect changes to the file.
	std::string str;
	if (File::ReadTextFileToString(engine_->CheatFilename(), &str)) {
		fileCheckHash_ = XXH3_64bits(str.c_str(), str.size());
	}
	fileCheck_.reset();
	fileCheckCounter_ = 0;

	fileInfo_ = engine_->FileInfo(&parseErrors_);

	// Let's also trigger a reload, in case it changed.
	g_Config.bReloadCheats = true;
	return true;
}

void CwCheatScreen::BeforeCreateViews() {
	TryLoadCheatInfo();  // in case the info is already in cache.
}

bool CwCheatScreen::key(const KeyInput &input) {
	if (search_.Key(cheatList_, input)) {
		// This will eat up the ESC key, which is used to cancel searches.
		return true;
	}

	return UITwoPaneBaseDialogScreen::key(input);
}

void CwCheatScreen::dialogFinished(const Screen *dialog, DialogResult result) {
	if (auto downloadScreen = dynamic_cast<const CwCheatDownloadPopupScreen *>(dialog)) {
		if (result != DR_OK || downloadScreen->ChosenUrl().empty()) {
			return;
		}
		if (downloadRequest_) {
			ERROR_LOG(Log::CwCheats, "Download already in progress, ignoring new download request.");
			return;
		}
		INFO_LOG(Log::CwCheats, "Starting download of cheat database from %s", downloadScreen->ChosenUrl().c_str());
		downloadRequest_ = g_DownloadManager.StartDownload(downloadScreen->ChosenUrl(), GetGlobalCheatFilePath(), http::RequestFlags::ProgressBar, nullptr, "cheatdbdownload");
	} else {
		UITwoPaneBaseDialogScreen::dialogFinished(dialog, result);
	}
}

void CwCheatScreen::CreateSettingsViews(UI::ViewGroup *leftColumn, bool inPopup) {
	using namespace UI;
	auto cw = GetI18NCategory(I18NCat::CWCHEATS);
	auto di = GetI18NCategory(I18NCat::DIALOG);
	auto mm = GetI18NCategory(I18NCat::MAINMENU);

	ChoiceGroupList *groups = leftColumn->Add(new ChoiceGroupList());
	//leftColumn->Add(new Choice(cw->T("Add Cheat")))->OnClick.Handle(this, &CwCheatScreen::OnAddCheat);
	ChoiceGroup *importGroup = groups->Add(new ChoiceGroup(cw->T("Import Cheats")));

	importGroup->Add(new Choice(cw->T("Download cheat database")))->OnClick.Add([this](UI::EventParams &) {
		screenManager()->push(new CwCheatDownloadPopupScreen());
	});

	Path cheatPath = GetGlobalCheatFilePath();

	std::string root = GetSysDirectory(DIRECTORY_MEMSTICK_ROOT).ToString();

	std::string title = ApplySafeSubstitutions(cw->T("Import from %1"), "PSP/Cheats/cheat.db");

	importGroup->Add(new Choice(title))->OnClick.Handle(this, &CwCheatScreen::OnImportCheat);
	importGroup->Add(new Choice(mm->T("Browse"), ImageID("I_FOLDER_OPEN")))->OnClick.Handle(this, &CwCheatScreen::OnImportBrowse);

	ChoiceGroup *optionsGroup = groups->Add(new ChoiceGroup(di->T("Options")));
	Choice *searchChoice = optionsGroup->Add(new Choice(di->T("Search"), ImageID("I_SEARCH")));
	searchChoice->OnClick.Add([this, searchChoice, screenManager = screenManager(), token = GetRequesterToken()](UI::EventParams &) {
		auto di = GetI18NCategory(I18NCat::DIALOG);
		AskForInput(screenManager, token, searchChoice, di->T("Search"), [this](const std::string &text, bool success) {
			if (!success) {
				return;
			}
			search_.searchFilter = text;
			search_.ApplySearchFilter(cheatList_, false);
		});
	});
#if !defined(MOBILE_DEVICE)
	optionsGroup->Add(new Choice(cw->T("Edit Cheat File")))->OnClick.Handle(this, &CwCheatScreen::OnEditCheatFile);
#endif
	optionsGroup->Add(new Choice(di->T("Disable All")))->OnClick.Handle(this, &CwCheatScreen::OnDisableAll);
	optionsGroup->Add(new PopupSliderChoice(&g_Config.iCwCheatRefreshIntervalMs, 1, 1000, 77, cw->T("Refresh interval"), 1, screenManager()))->SetFormat(di->T("%d ms"));
}

void CwCheatScreen::CreateContentViews(UI::ViewGroup *parent) {
	using namespace UI;
	auto cw = GetI18NCategory(I18NCat::CWCHEATS);
	auto di = GetI18NCategory(I18NCat::DIALOG);
	auto mm = GetI18NCategory(I18NCat::MAINMENU);

	UI::LinearLayout *rightSide = parent->Add(new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, FILL_PARENT, 0.5f)));
	search_.searchFilter.clear();
	search_.searchBar = rightSide->Add(new SearchBar(new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
	search_.searchBar->OnCancel.Add([this](UI::EventParams &) {
		search_.searchFilter.clear();
		search_.ApplySearchFilter(cheatList_, false);
	});

	UI::ScrollView *rightScroll = rightSide->Add(new ScrollView(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, FILL_PARENT, 1.0f)));
	rightScroll->SetTag("CwCheats");
	rightScroll->RememberPosition(&g_Config.fCwCheatScrollPosition);

	LinearLayout *rightColumn = new LinearLayoutList(ORIENT_VERTICAL, new LinearLayoutParams(200, FILL_PARENT));
	rightColumn->SetSpacing(0.0f);
	rightScroll->Add(rightColumn);

	cheatList_ = rightColumn;

	if (!errorMessage_.empty()) {
		rightColumn->Add(new NoticeView(errorLevel_, errorMessage_, errorDetails_));
		rightColumn->Add(new Spacer(8.0f));
	}

	if (!parseErrors_.empty()) {
		// Cheats with a bad line are left out of the list, so say why.
		const size_t maxShown = 5;
		std::string details;
		for (size_t i = 0; i < parseErrors_.size() && i < maxShown; i++) {
			if (i > 0) {
				details += '\n';
			}
			details += parseErrors_[i];
		}
		if (parseErrors_.size() > maxShown) {
			details += "\n...";
		}
		rightColumn->Add(new NoticeView(NoticeLevel::WARN, cw->T("Some lines in the cheat file could not be read"), details));
		rightColumn->Add(new Spacer(8.0f));
	}

	rightColumn->Add(new ItemHeader(cw->T("Cheats")));

	bool prevIsTitle = false;
	CheckBox *prev = nullptr;
	for (size_t i = 0; i < fileInfo_.size(); ++i) {
		std::string_view text;
		if (fileInfo_[i].IsTitle(&text)) {
			// Title.
			TextView *titleView = rightColumn->Add(new TextView(text, new LinearLayoutParams(WRAP_CONTENT, WRAP_CONTENT, UI::Margins(8, 8, 8, 0))));
			titleView->SetTextSize(UI::TextSize::Big);
			titleView->SetAlwaysVisibleInSearch(true);
			prevIsTitle = true;
			prev = nullptr;
		} else if (fileInfo_[i].IsPostComment(&text)) {
			if (prev) {
				// A cheat's comment lines go in its checkbox.
				std::string hint = prev->GetHintText();
				if (!hint.empty()) {
					hint += '\n';
				}
				hint += text;
				prev->SetHintText(hint);
			} else {
				rightColumn->Add(new SettingHint(text, nullptr));
			}
			prevIsTitle = false;
		} else if (!fileInfo_[i].hasCode) {
			// A note, like "...Empty..." under a heading. Toggling it would do nothing.
			rightColumn->Add(new SettingHint(fileInfo_[i].name, nullptr));
			prev = nullptr;
			prevIsTitle = false;
		} else {
			// Regular cheat code.
			if (!prevIsTitle) {
				rightColumn->Add(new Spacer(8.0f));
			}
			LinearLayout *row = rightColumn->Add(new LinearLayout(ORIENT_HORIZONTAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
			CheckBox *checkBox = row->Add(new CheckBox(&fileInfo_[i].enabled, fileInfo_[i].name, "", new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, 1.0f)));
			checkBox->OnClick.Add([=](UI::EventParams &) {
				OnCheckBox((int)i);
			});
			Choice *infoButton = row->Add(new Choice(ImageID("I_INFO"), new LinearLayoutParams(WRAP_CONTENT, WRAP_CONTENT, Gravity::G_VCENTER)));
			infoButton->OnClick.Add([this, i](UI::EventParams &) {
				screenManager()->push(new CheatInfoScreen(fileInfo_[i]));
			});
			row->SetRoundCorners();
			prev = checkBox;
			prevIsTitle = false;
		}
	}
}

std::string_view CwCheatScreen::GetTitle() const {
	auto cw = GetI18NCategory(I18NCat::CWCHEATS);
	return cw->T("Cheats");
}

void CwCheatScreen::update() {
	if (gameID_.empty()) {
		if (TryLoadCheatInfo()) {
			RecreateViews();
		}
	}

	// Check if the file has changed. If it has, we'll reload. The read happens on a worker thread,
	// since it can be slow (Android content URIs).
	if (fileCheck_ && fileCheck_->done) {
		if (fileCheck_->read && fileCheck_->hash != fileCheckHash_) {
			// This will update the hash.
			RecreateViews();
		}
		fileCheck_.reset();
		fileCheckCounter_ = 0;
	} else if (!fileCheck_ && fileCheckCounter_++ >= FILE_CHECK_FRAME_INTERVAL && engine_) {
		fileCheck_ = std::make_shared<FileCheck>();
		g_threadManager.EnqueueTask(new IndependentTask(TaskType::IO_BLOCKING, TaskPriority::LOW,
			[check = fileCheck_, path = engine_->CheatFilename()]() {
			std::string str;
			check->read = File::ReadTextFileToString(path, &str);
			if (check->read) {
				check->hash = XXH3_64bits(str.c_str(), str.size());
			}
			check->done = true;
		}));
	}

	if (downloadRequest_ && downloadRequest_->Done()) {
		if (!downloadRequest_->Failed()) {
			INFO_LOG(Log::CwCheats, "Cheat database downloaded successfully to %s.", GetGlobalCheatFilePath().ToVisualString().c_str());
			RecreateViews();
		} else {
			ERROR_LOG(Log::CwCheats, "Failed to download cheat database");
		}
		downloadRequest_.reset();
	}

	UIBaseDialogScreen::update();
}

void CwCheatScreen::onFinish(DialogResult result) {
	if (result != DR_BACK) // This only works for BACK here.
		return;

	if (mipsr4k.jit) {
		mipsr4k.jit->ClearCache();
	}
}

void CwCheatScreen::OnDisableAll(UI::EventParams &params) {
	// Disable all the switches.
	for (auto &info : fileInfo_) {
		info.enabled = false;
	}

	if (!RebuildCheatFile(INDEX_ALL)) {
		// Probably the file was modified outside PPSSPP, refresh.
		// TODO: Report error.
		RecreateViews();
	}
}

void CwCheatScreen::OnAddCheat(UI::EventParams &params) {
	TriggerFinish(DR_OK);
	g_Config.bReloadCheats = true;
}

void CwCheatScreen::OnEditCheatFile(UI::EventParams &params) {
	g_Config.bReloadCheats = true;
	if (mipsr4k.jit) {
		mipsr4k.jit->ClearCache();
	}
	if (engine_) {
		File::OpenFileInEditor(engine_->CheatFilename());
	}
}

static char *GetLineNoNewline(char *temp, int sz, FILE *fp) {
	char *line = fgets(temp, sz, fp);
	if (!line)
		return nullptr;
	// fgets() doesn't stop at embedded NUL bytes, so a "line" starting with one would
	// otherwise make strlen() return 0 here, and `end` would point before the buffer.
	if (line[0] == '\0')
		return line;

	// If the last character is \n, just make it the terminator.
	char *end = line + strlen(line) - 1;
	if (*end == '\n')
		*end = '\0';
	return line;
}

void CwCheatScreen::ImportAndReport(const Path &cheatFile) {
	int cheatCount = 0;
	if (!ImportCheats(cheatFile, &cheatCount)) {
		// Show an error message?
		if (!File::Exists(cheatFile)) {
			auto er = GetI18NCategory(I18NCat::ERRORS);
			errorMessage_ = ApplySafeSubstitutions(er->T("File not found: %1"), "");
			errorLevel_ = NoticeLevel::WARN;
		} else {
			auto di = GetI18NCategory(I18NCat::DIALOG);
			errorMessage_ = di->T("LoadingFailed");
			errorLevel_ = NoticeLevel::ERROR;
		}
		errorDetails_ = GetFriendlyPath(cheatFile);
	} else if (cheatCount == 0) {
		auto cw = GetI18NCategory(I18NCat::CWCHEATS);
		// Show an error message?
		errorLevel_ = NoticeLevel::INFO;
		errorMessage_ = cw->T("No new cheats found for this game");
		errorDetails_.clear();
	} else {
		auto cw = GetI18NCategory(I18NCat::CWCHEATS);
		// Show a success message?
		errorLevel_ = NoticeLevel::SUCCESS;
		errorMessage_ = ApplySafeSubstitutions(cw->T("Added %1 cheats for this game"), cheatCount);
		errorDetails_ = GetFriendlyPath(cheatFile);
	}
	g_Config.bReloadCheats = true;
	RecreateViews();
}

void CwCheatScreen::OnImportBrowse(UI::EventParams &params) {
	System_BrowseForFile(GetRequesterToken(), "Open cheat DB file", BrowseFileType::DB, [this](std::string_view value, int) {
		if (value.empty()) {
			return;
		}
		Path path(value);
		INFO_LOG(Log::CwCheats, "Attempting to load cheats from: '%s'", path.ToVisualString().c_str());
		int cheatsFound = 0;
		ImportAndReport(path);
	});
}

void CwCheatScreen::OnImportCheat(UI::EventParams &params) {
	const Path importPath = GetGlobalCheatFilePath();
	ImportAndReport(importPath);
}

bool CwCheatScreen::ImportCheats(const Path &cheatFile, int *cheatsFound) {
	if (gameID_.length() != 9 || !engine_) {
		WARN_LOG(Log::CwCheats, "CWCHEAT: Incorrect ID(%s) - can't import cheats.", gameID_.c_str());
		return false;
	}

	FILE *in = File::OpenCFile(cheatFile, "rt");
	if (!in) {
		WARN_LOG(Log::CwCheats, "Unable to open %s\n", cheatFile.c_str());
		return false;
	}

	std::string gameID = StringFromFormat("_S %s-%s", gameID_.substr(0, 4).c_str(), gameID_.substr(4).c_str());

	std::vector<std::string> title;
	std::vector<std::string> newList;

	char linebuf[2048]{};
	bool parseGameEntry = false;
	bool parseCheatEntry = false;

	(*cheatsFound) = 0;
	while (in && !feof(in)) {
		char *line = GetLineNoNewline(linebuf, sizeof(linebuf), in);

		if (!line) {
			continue;
		}

		if (line[0] == '_' && line[1] == 'S') {
			parseGameEntry = gameID == line;
			parseCheatEntry = false;
		} else if (parseGameEntry && line[0] == '_' && line[1] == 'C') {
			// Test if cheat already exists. A malformed/truncated line (e.g. just
			// "_C" or "_C0" with no name) is shorter than 4 chars - substr(4) would
			// throw std::out_of_range, uncaught here, crashing the whole app.
			std::string lineStr(line);
			parseCheatEntry = lineStr.size() < 4 || !HasCheatWithName(lineStr.substr(4));
		}

		if (!parseGameEntry) {
			if (newList.size() > 0) {
				// Only parse the first matching game entry.
				break;
			} else {
				// Haven't yet found a matching game entry, continue parsing.
				continue;
			}
		}

		if (line[0] == '_' && (line[1] == 'S' || line[1] == 'G') && title.size() < 2) {
			title.push_back(line);
		} else if (parseCheatEntry && ((line[0] == '_' && (line[1] == 'C' || line[1] == 'L' || line[1] == 'M')) || line[0] == '/' || line[0] == '#')) {
			newList.push_back(line);
			// Only the name lines count, the rest are a cheat's codes and comments.
			if (line[0] == '_' && line[1] == 'C') {
				(*cheatsFound)++;
			}
		}
	}
	fclose(in);

	std::string title2;
	// Hmm, this probably gets confused about BOMs?
	FILE *inTitle2 = File::OpenCFile(engine_->CheatFilename(), "rt");
	if (inTitle2) {
		char temp[2048];
		char *line = GetLineNoNewline(temp, sizeof(temp), inTitle2);
		if (line)
			title2 = line;
		fclose(inTitle2);
	}

	FILE *append = File::OpenCFile(engine_->CheatFilename(), "at");
	if (!append) {
		return false;
	}

	if (title2.size() == 0 || title2[0] != '_' || title2[1] != 'S') {
		for (int i = (int)title.size(); i > 0; i--) {
			newList.insert(newList.begin(), title[i - 1]);
		}
	}

	NOTICE_LOG(Log::Common, "Imported %u lines from %s.\n", (int)newList.size(), cheatFile.c_str());
	if (newList.size() != 0) {
		fputc('\n', append);
	}

	for (int i = 0; i < (int)newList.size(); i++) {
		fprintf(append, "%s", newList[i].c_str());
		if (i < (int)newList.size() - 1) {
			fputc('\n', append);
		}
	}
	fclose(append);
	return true;
}

void CwCheatScreen::OnCheckBox(int index) {
	if (!RebuildCheatFile(index)) {
		// TODO: Report error.  Let's reload the file, presumably it changed.
		RecreateViews();
	}
}

bool CwCheatScreen::HasCheatWithName(const std::string &name) {
	for (const auto &existing : fileInfo_) {
		if (name == existing.name) {
			return true;
		}
	}

	return false;
}

bool CwCheatScreen::RebuildCheatFile(int index) {
	if (!engine_)
		return false;
	FILE *in = File::OpenCFile(engine_->CheatFilename(), "rt");
	if (!in)
		return false;

	// In case lines were edited while we weren't looking, reload them.
	std::vector<std::string> lines;
	for (; !feof(in); ) {
		char temp[2048];
		char *line = GetLineNoNewline(temp, sizeof(temp), in);
		if (!line)
			break;

		lines.push_back(line);
	}
	fclose(in);

	auto updateLine = [&](const CheatFileInfo &info) {
		// Line numbers start with one, not zero.
		size_t lineIndex = info.lineNum - 1;
		if (lines.size() > lineIndex) {
			auto &line = lines[lineIndex];
			// This is the one to change.  Let's see if it matches - maybe the file changed.
			bool isCheatDef = line.find("_C") != line.npos;
			bool hasCheatName = !info.name.empty() && line.find(info.name) != line.npos;
			if (!isCheatDef || !hasCheatName) {
				return false;
			}

			line = (info.enabled ? "_C1 " : "_C0 ") + info.name;
			return true;
		}
		return false;
	};

	if (index == INDEX_ALL) {
		for (const auto &info : fileInfo_) {
			// Bail out if any don't match with no changes.
			if (!updateLine(info)) {
				return false;
			}
		}
	} else {
		if (!updateLine(fileInfo_[index])) {
			return false;
		}
	}

	FILE *out = File::OpenCFile(engine_->CheatFilename(), "wt");
	if (!out) {
		return false;
	}

	for (size_t i = 0; i < lines.size(); ++i) {
		fprintf(out, "%s", lines[i].c_str());
		if (i != lines.size() - 1)
			fputc('\n', out);
	}
	fclose(out);

	// Don't force an auto-reload, though.
	std::string str;
	if (File::ReadTextFileToString(engine_->CheatFilename(), &str)) {
		uint64_t newHash = XXH3_64bits(str.c_str(), str.size());
		fileCheckHash_ = newHash;
	}
	fileCheck_.reset();

	// Cheats will need to be reparsed now.
	g_Config.bReloadCheats = true;
	return true;
}
