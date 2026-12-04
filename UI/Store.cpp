// Copyright (c) 2014- PPSSPP Project.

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
#include <functional>

#include "Common/UI/Screen.h"
#include "Common/UI/Context.h"
#include "Common/UI/ViewGroup.h"
#include "Common/UI/IconCache.h"
#include "Common/UI/Notice.h"
#include "Common/UI/PopupScreens.h"
#include "Common/UI/ScrollView.h"
#include "Common/UI/ScreenManager.h"
#include "Common/Render/DrawBuffer.h"

#include "Common/Log.h"
#include "Common/Data/Text/I18n.h"
#include "Common/Data/Format/JSONReader.h"
#include "Common/StringUtils.h"
#include "Common/Net/NetBuffer.h"
#include "Core/Config.h"
#include "Core/System.h"
#include "Core/Util/GameManager.h"
#include "Core/Util/PathUtil.h"
#include "UI/EmuScreen.h"
#include "UI/Store.h"
#include "UI/MiscViews.h"

static std::string StoreBaseUrl() {
	const char *scheme = System_GetPropertyBool(SYSPROP_SUPPORTS_HTTPS) ? "https://" : "http://";
	const char *host = g_Config.bDevStore ? "dev-store.ppsspp.org/" : "store.ppsspp.org/";
	return std::string(scheme) + host;
}

// baseUrl is assumed to have a trailing slash, and not contain any subdirectories.
std::string ResolveUrl(const std::string &baseUrl, const std::string &url) {
	if (url.empty()) {
		return baseUrl;
	} else if (url[0] == '/') {
		return baseUrl + url.substr(1);
	} else if (startsWith(url, "http://") || startsWith(url, "https://")) {
		return url;
	} else {
		// Huh.
		return baseUrl + url;
	}
}

class HttpImageFileView : public UI::View {
public:
	HttpImageFileView(const std::string &path, UI::ImageSizeMode sizeMode = UI::IS_DEFAULT, UI::LayoutParams *layoutParams = nullptr)
		: UI::View(layoutParams), path_(path), sizeMode_(sizeMode) {

		if (g_iconCache.MarkPending(path_)) {
			const char *acceptMime = "image/png, image/jpeg, image/*; q=0.9, */*; q=0.8";
			g_DownloadManager.StartDownload(path_, Path(), http::RequestFlags::ProgressBar | http::RequestFlags::ProgressBarDelayed, acceptMime, "", [](http::Request &download) {
				// Can't touch 'this' in this function! Don't use captures!
				std::string path = download.url();
				if (download.ResultCode() == 200) {
					std::string data;
					download.buffer().TakeAll(&data);
					if (!data.empty()) {
						g_iconCache.InsertIcon(path, IconFormat::PNG, std::move(data));
					} else {
						g_iconCache.CancelPending(path);
					}
				} else {
					g_iconCache.CancelPending(path);
				}
			});
		}
	}

	void GetContentDimensions(const UIContext &dc, float &w, float &h) const override;
	void Draw(UIContext &dc) override;
	std::string DescribeText() const override { return ""; }

	void SetColor(uint32_t color) { color_ = color; }
	void SetFixedSize(float fixW, float fixH) { fixedSizeW_ = fixW; fixedSizeH_ = fixH; }
	void SetCanBeFocused(bool can) { canFocus_ = can; }

	bool CanBeFocused() const override { return false; }

	const std::string &GetFilename() const { return path_; }

private:
	bool canFocus_ = false;
	std::string path_;  // Also the icon cache key.
	uint32_t color_ = 0xFFFFFFFF;
	UI::ImageSizeMode sizeMode_;
	float fixedSizeW_ = 0.0f;
	float fixedSizeH_ = 0.0f;
};

void HttpImageFileView::GetContentDimensions(const UIContext &dc, float &w, float &h) const {
	switch (sizeMode_) {
	case UI::IS_FIXED:
		w = fixedSizeW_;
		h = fixedSizeH_;
		break;
	case UI::IS_DEFAULT:
	default:
	{
		int width, height;
		if (g_iconCache.GetDimensions(path_, &width, &height)) {
			w = width;
			h = height;
		} else {
			w = 16;
			h = 16;
		}
		break;
	}
	}
}

void HttpImageFileView::Draw(UIContext &dc) {
	if (HasFocus()) {
		dc.FillRect(dc.GetTheme().itemFocusedStyle.background, bounds_.Expand(3));
	}

	// TODO: involve sizemode
	Draw::Texture *texture = g_iconCache.BindIconTexture(&dc, path_);

	if (texture) {
		float tw = texture->Width();
		float th = texture->Height();

		float x = bounds_.x;
		float y = bounds_.y;
		float w = bounds_.w;
		float h = bounds_.h;

		if (tw / th < w / h) {
			float nw = h * tw / th;
			x += (w - nw) / 2.0f;
			w = nw;
		} else {
			float nh = w * th / tw;
			y += (h - nh) / 2.0f;
			h = nh;
		}

		dc.Flush();
		dc.GetDrawContext()->BindTexture(0, texture);
		dc.Draw()->Rect(x, y, w, h, color_);
		dc.Flush();
		dc.RebindTexture();
	} else {
		// draw a black rectangle to represent the missing image.
		dc.FillRect(UI::Drawable(0x7F000000), GetBounds());
	}
}

// This is the entry in a list. Does not have install buttons and so on.
class ProductItemView : public UI::StickyChoice {
public:
	ProductItemView(const StoreEntry &entry, UI::LayoutParams *layoutParams = 0)
		: UI::StickyChoice(entry.name, "", layoutParams), entry_(entry) {}

	StoreEntry GetEntry() const { return entry_; }

private:
	const StoreEntry entry_;
};

// This is a "details" view of a game. Lets you install it.
class ProductView : public UI::LinearLayout {
public:
	ProductView(const StoreEntry &entry, ScreenManager *screenManager)
		: LinearLayout(ORIENT_VERTICAL), entry_(entry), screenManager_(screenManager) {
		CreateViews();
	}

	void Update() override;

	UI::Event OnClickLaunch;

private:
	void CreateViews();
	void OnInstall(UI::EventParams &e);
	void OnCancel(UI::EventParams &e);
	void OnLaunchClick(UI::EventParams &e);

	bool IsGameInstalled() const {
		return g_GameManager.IsGameInstalled(entry_.file);
	}
	std::string DownloadURL() const;

	StoreEntry entry_;
	ScreenManager *screenManager_;
	UI::Choice *uninstallButton_ = nullptr;
	UI::Choice *installButton_ = nullptr;
	UI::Choice *launchButton_ = nullptr;
	UI::Choice *cancelButton_ = nullptr;
	bool wasInstalled_ = false;
	GameManagerState lastState_ = GameManagerState::IDLE;
};

void ProductView::CreateViews() {
	using namespace UI;
	Clear();

	if (!entry_.iconURL.empty()) {
		Add(new HttpImageFileView(ResolveUrl(StoreBaseUrl(), entry_.iconURL), IS_FIXED))->SetFixedSize(144, 88);
	}
	Add(new TextView(entry_.name))->SetBig(true);
	Add(new TextView(entry_.author));

	auto st = GetI18NCategory(I18NCat::STORE);
	auto di = GetI18NCategory(I18NCat::DIALOG);
	wasInstalled_ = IsGameInstalled();
	bool isDownloading = g_GameManager.IsDownloading(DownloadURL());

	LinearLayout *firstButtonRow = Add(new LinearLayout(ORIENT_HORIZONTAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));

	if (!wasInstalled_) {
		launchButton_ = nullptr;
		LinearLayout *progressDisplay = new LinearLayout(ORIENT_HORIZONTAL);
		installButton_ = progressDisplay->Add(new Choice(st->T("Install"), ImageID("I_DOWNLOAD"), new LinearLayoutParams(WRAP_CONTENT, ITEM_HEIGHT)));
		installButton_->OnClick.Handle(this, &ProductView::OnInstall);
		installButton_->SetHighlighted(true);
		uninstallButton_ = nullptr;

		Add(progressDisplay);
	} else {
		installButton_ = nullptr;
		launchButton_ = firstButtonRow->Add(new Choice(st->T("Launch Game"), ImageID("I_PLAY"), new LinearLayoutParams(WRAP_CONTENT, ITEM_HEIGHT)));
		launchButton_->OnClick.Handle(this, &ProductView::OnLaunchClick);
		launchButton_->SetHighlighted(true);
		uninstallButton_ = firstButtonRow->Add(new Choice(st->T("Uninstall"), ImageID("I_TRASHCAN"), new LinearLayoutParams(WRAP_CONTENT, ITEM_HEIGHT)));
		uninstallButton_->OnClick.Add([this, st](UI::EventParams &e) {
			UI::ConfirmAction(screenManager_, st->T("Uninstall"), [file = entry_.file] {
				g_GameManager.UninstallGameOnThread(file);
			});
		});
		// Add(new TextView(st->T("Installed")));  // Not really needed
	}

	cancelButton_ = firstButtonRow->Add(new Choice(di->T("Cancel"), ImageID("I_CANCEL"), new LinearLayoutParams(WRAP_CONTENT, ITEM_HEIGHT)));
	cancelButton_->OnClick.Handle(this, &ProductView::OnCancel);
	cancelButton_->SetVisibility(isDownloading ? V_VISIBLE : V_GONE);

	// Add star rating, comments etc?
	Add(new HintView(entry_.description));

	LinearLayout *secondButtonRow = Add(new LinearLayout(ORIENT_HORIZONTAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));

	if (!entry_.license.empty()) {
		Add(new TextView(StringFromFormat("%s: %s", st->T_cstr("License"), entry_.license.c_str()), 0, true, new LinearLayoutParams(0.0, Gravity::G_VCENTER)));
		Choice *infoButton = secondButtonRow->Add(new Choice(di->T("More info"), ImageID("I_INFO"), new LinearLayoutParams(WRAP_CONTENT, ITEM_HEIGHT, Gravity::G_VCENTER)));
		infoButton->OnClick.Add([this](UI::EventParams) {
			std::string url = StringFromFormat("https://www.ppsspp.org/docs/reference/homebrew-store-distribution/#%s", entry_.file.c_str());
			System_LaunchUrl(LaunchUrlType::BROWSER_URL, url.c_str());
		});
	}

	if (!entry_.websiteURL.empty()) {
		// Display in a few different ways depending on the URL
		size_t slashes = std::count(entry_.websiteURL.begin(), entry_.websiteURL.end(), '/');
		std::string buttonText;
		if (slashes == 2) {
			// Just strip https and show the URL.
			std::string_view name = StripPrefix("https://", entry_.websiteURL);
			name = StripPrefix("http://", name);
			if (name.size() < entry_.websiteURL.size()) {
				buttonText = name;
			}
		}
		if (buttonText.empty()) {
			// Fall back
			buttonText = st->T("Website");
		}
		Choice *linkButton = secondButtonRow->Add(new Choice(buttonText, ImageID("I_LINK_OUT"), new LinearLayoutParams(WRAP_CONTENT, ITEM_HEIGHT)));
		linkButton->OnClick.Add([this](UI::EventParams) {
			System_LaunchUrl(LaunchUrlType::BROWSER_URL, entry_.websiteURL.c_str());
		});
	}

	const float size = entry_.size / (1024.f * 1024.f);
	Add(new TextView(StringFromFormat("%s: %.2f %s", st->T_cstr("Size"), size, st->T_cstr("MB")), 0, true));

	SetRoundCorners();
}

void ProductView::Update() {
	// Installing or uninstalling is the only thing that changes it, so don't hit the disk every frame.
	const GameManagerState state = g_GameManager.GetState();
	if (state != lastState_) {
		lastState_ = state;
		if (state == GameManagerState::IDLE && wasInstalled_ != IsGameInstalled()) {
			CreateViews();
		}
	}
	if (installButton_) {
		installButton_->SetEnabled(g_GameManager.GetState() == GameManagerState::IDLE);
	}
	if (uninstallButton_) {
		uninstallButton_->SetEnabled(g_GameManager.GetState() == GameManagerState::IDLE);
	}
	if (g_GameManager.GetState() != GameManagerState::DOWNLOADING) {
		if (cancelButton_)
			cancelButton_->SetVisibility(UI::V_GONE);
	}
	if (launchButton_)
		launchButton_->SetEnabled(g_GameManager.GetState() == GameManagerState::IDLE);
	ViewGroup::Update();
}

std::string ProductView::DownloadURL() const {
	if (entry_.downloadURL.empty()) {
		// Construct the URL.
		return StoreBaseUrl() + "files/" + entry_.file + ".zip";
	} else {
		// Use the provided URL, for external hosting.
		return entry_.downloadURL;
	}
}

void ProductView::OnInstall(UI::EventParams &e) {
	std::string fileUrl = DownloadURL();
	if (installButton_) {
		installButton_->SetEnabled(false);
	}
	if (cancelButton_) {
		cancelButton_->SetVisibility(UI::V_VISIBLE);
	}
	INFO_LOG(Log::System, "Triggering install of '%s'", fileUrl.c_str());
	g_GameManager.DownloadAndInstall(fileUrl);
}

void ProductView::OnCancel(UI::EventParams &e) {
	g_GameManager.CancelDownload();
}

void ProductView::OnLaunchClick(UI::EventParams &e) {
	if (g_GameManager.GetState() != GameManagerState::IDLE) {
		// Button should have been disabled. Just a safety check.
		return;
	}

	Path pspGame = GetSysDirectory(DIRECTORY_GAME);
	Path path = pspGame / entry_.file;
	UI::EventParams e2{};
	e2.v = e.v;
	e2.s = path.ToString();
	// Insta-update - here we know we are already on the right thread.
	OnClickLaunch.Trigger(e2);
}

StoreScreen::StoreScreen() : UITwoPaneBaseDialogScreen(Path(), TwoPaneFlags::SettingsCanScroll | TwoPaneFlags::ContentsCanScroll | TwoPaneFlags::SettingsOnlyInPortrait) {
	lang_ = g_Config.sLanguageIni;
	StartListingDownload();
}

void StoreScreen::StartListingDownload() {
	loading_ = true;
	connectionError_ = false;

	std::string indexPath = StoreBaseUrl() + "index.json";
	const char *acceptMime = "application/json, */*; q=0.8";
	listing_ = g_DownloadManager.StartDownload(indexPath, Path(), http::RequestFlags::ProgressBar | http::RequestFlags::ProgressBarDelayed, acceptMime);
}

StoreScreen::~StoreScreen() {
	if (listing_) {
		listing_->Cancel();
	}
	if (image_) {
		image_->Cancel();
	}
}

// Handle async download tasks
void StoreScreen::update() {
	UIBaseDialogScreen::update();

	if (listing_.get() && listing_->Done()) {
		resultCode_ = listing_->ResultCode();
		if (listing_->ResultCode() == 200) {
			std::string listingJson;
			listing_->buffer().TakeAll(&listingJson);
			// printf("%s\n", listingJson.c_str());
			loading_ = false;
			connectionError_ = false;

			ParseListing(listingJson);
			RecreateViews();		} else {
			// Failed to contact store. Don't do anything.
			ERROR_LOG(Log::IO, "Download failed : error code %d", resultCode_);
			connectionError_ = true;
			loading_ = false;
			RecreateViews();
		}

		// Forget the listing.
		listing_.reset();
	}
}

void StoreScreen::ParseListing(const std::string &json) {
	using namespace json;
	JsonReader reader(json.c_str(), json.size());
	if (!reader.ok() || !reader.root()) {
		ERROR_LOG(Log::IO, "Error parsing JSON from store");
		connectionError_ = true;
		RecreateViews();
		return;
	}
	const JsonGet root = reader.root();
	const JsonNode *entries = root.getArray("entries");
	if (entries) {
		entries_.clear();
		for (const JsonNode *pgame : entries->value) {
			JsonGet game = pgame->value;
			StoreEntry e{};
			e.type = ENTRY_PBPZIP;
			e.name = GetTranslatedString(game, "name");
			e.description = GetTranslatedString(game, "description", "");
			e.author = ReplaceAll(game.getStringOr("author", "?"), "&&", "&");  // Can't remove && in the JSON source data due to old app versions, so we do the opposite replacement here.
			e.size = game.getInt("size");
			e.downloadURL = game.getStringOr("download-url", "");
			e.iconURL = game.getStringOr("icon-url", "");
			e.contentRating = game.getInt("content-rating", 0);
			e.websiteURL = game.getStringOr("website-url", "");
			e.license = game.getStringOr("license", "");
#if PPSSPP_PLATFORM(IOS_APP_STORE)
			if (e.contentRating >= 100) {
				continue;
			}
#endif
			e.hidden = false;  // NOTE: Handling of the "hidden" flag is broken in old versions of PPSSPP. Do not use.
			const char *file = game.getStringOr("file", nullptr);
			if (!file)
				continue;
			// entry_.file gets joined onto DIRECTORY_GAME verbatim in OnLaunchClick()
			// (Path::operator/ does no ".." normalization); on platforms/builds where
			// the store index isn't fetched over HTTPS, a MITM'd or compromised
			// response could otherwise point "launch" at an arbitrary host path.
			// It's also uninstalled (deleted recursively) by name, so "." or "/" would be the
			// whole GAME directory.
			if (HasParentDirComponent(file) || !IsSafePathComponent(file))
				continue;
			e.file = file;
			entries_.push_back(e);
		}
	}
}

std::string_view StoreScreen::GetTitle() const {
	auto mm = GetI18NCategory(I18NCat::MAINMENU);
	return mm->T("Homebrew store");
}

void StoreScreen::BeforeCreateViews() {
	scrollItemView_ = nullptr;
	productPanel_ = nullptr;

	// Show the first game rather than an empty details pane.
	auto selected = std::find_if(entries_.begin(), entries_.end(), [this](const StoreEntry &entry) {
		return entry.name == lastSelectedName_;
	});
	if (selected == entries_.end()) {
		lastSelectedName_ = entries_.empty() ? "" : entries_[0].name;
	}
}

// In portrait there's only the list, and picking a game opens a StoreProductScreen. In landscape,
// the game's details are shown next to the list.
void StoreScreen::CreateSettingsViews(UI::ViewGroup *parent, bool inPopup) {
	using namespace UI;

	const bool portrait = GetDeviceOrientation() == DeviceOrientation::Portrait;
	if (portrait && g_Config.bDevStore) {
		parent->Add(new NoticeView(NoticeLevel::WARN, "Developer store", "", new LinearLayoutParams(Margins(12, 0))));
	}
	if (connectionError_ || loading_) {
		if (portrait) {
			// There's no content pane to show it in.
			CreateStatusViews(parent);
		}
		return;
	}

	ChoiceGroup *scrollItemList = parent->Add(new ChoiceGroup("", new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
	scrollItemList->SetPadding(Margins(12, 0, 12, 0));

	if (portrait) {
		// Plain choices that open the game on its own screen, like links to settings pages.
		for (const StoreEntry &entry : entries_) {
			Choice *choice = scrollItemList->Add(new Choice(entry.name, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
			choice->SetIconRight(ImageID("I_CHEVRON_RIGHT"));
			choice->OnClick.Add([this, entry](UI::EventParams &) {
				lastSelectedName_ = entry.name;
				screenManager()->push(new StoreProductScreen(entry));
			});
		}
		return;
	}

	// The list keeps the game shown next to it selected.
	scrollItemView_ = scrollItemList;
	for (const StoreEntry &entry : entries_) {
		ProductItemView *item = scrollItemList->Add(new ProductItemView(entry, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
		item->OnClick.Handle(this, &StoreScreen::OnGameSelected);
		if (entry.name == lastSelectedName_) {
			item->Press();
		}
	}
}

void StoreScreen::CreateStatusViews(UI::ViewGroup *parent) {
	using namespace UI;
	auto st = GetI18NCategory(I18NCat::STORE);
	auto di = GetI18NCategory(I18NCat::DIALOG);
	LinearLayout *status = parent->Add(new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, Margins(12, 0))));
	status->Add(new TextView(loading_ ? std::string(st->T("Loading...")) : StringFromFormat("%s: %d", st->T_cstr("Connection Error"), resultCode_)));
	if (!loading_) {
		status->Add(new Button(di->T("Retry")))->OnClick.Handle(this, &StoreScreen::OnRetry);
	}
}

void StoreScreen::CreateContentViews(UI::ViewGroup *parent) {
	using namespace UI;

	// The content pane has no right margin of its own when the list is to its left (or below it).
	LinearLayout *content = new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, 0.0f, Gravity::G_TOPLEFT, Margins(0, 0, 12, 0)));
	parent->Add(content);

	if (g_Config.bDevStore) {
		content->Add(new NoticeView(NoticeLevel::WARN, "Developer store", ""));
	}

	if (connectionError_ || loading_) {
		CreateStatusViews(content);
		return;
	}

	// TODO: Similar apps, etc etc
	productPanel_ = content->Add(new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
	for (const StoreEntry &entry : entries_) {
		if (entry.name == lastSelectedName_) {
			ShowProduct(entry);
			break;
		}
	}
}

void StoreScreen::ShowProduct(const StoreEntry &entry) {
	productPanel_->Clear();
	ProductView *productView = productPanel_->Add(new ProductView(entry, screenManager()));
	productView->OnClickLaunch.Handle(this, &StoreScreen::OnGameLaunch);
}

ProductItemView *StoreScreen::GetSelectedItem() {
	if (!scrollItemView_) {
		return nullptr;
	}
	for (int i = 0; i < scrollItemView_->GetNumSubviews(); ++i) {
		ProductItemView *item = dynamic_cast<ProductItemView *>(scrollItemView_->GetViewByIndex(i));
		if (!item) {
			ERROR_LOG(Log::UI, "StoreScreen: Scroll item is not a ProductItemView");
			continue;
		}
		if (item->GetEntry().name == lastSelectedName_)
			return item;
	}

	return nullptr;
}

void StoreScreen::OnGameSelected(UI::EventParams &e) {
	ProductItemView *item = static_cast<ProductItemView *>(e.v);
	if (!item)
		return;

	ShowProduct(item->GetEntry());

	ProductItemView *previousItem = GetSelectedItem();
	if (previousItem && previousItem != item)
		previousItem->Release();
	lastSelectedName_ = item->GetEntry().name;
}

void StoreScreen::OnGameLaunch(UI::EventParams &e) {
	std::string path = e.s;
	screenManager()->switchScreen(new EmuScreen(Path(path)));
}

StoreProductScreen::StoreProductScreen(const StoreEntry &entry) : UISimpleBaseDialogScreen(Path(), SimpleDialogFlags::ContentsCanScroll), entry_(entry) {}

void StoreProductScreen::update() {
	UISimpleBaseDialogScreen::update();
	// In landscape, the store screen shows the game next to the list, so go back to it.
	if (!finishing_ && GetDeviceOrientation() != DeviceOrientation::Portrait) {
		finishing_ = true;
		TriggerFinish(DR_BACK);
	}
}

void StoreProductScreen::CreateDialogViews(UI::ViewGroup *parent) {
	using namespace UI;
	ProductView *productView = parent->Add(new ProductView(entry_, screenManager()));
	productView->ReplaceLayoutParams(new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, Margins(12, 0)));
	productView->OnClickLaunch.Add([this](UI::EventParams &e) {
		screenManager()->switchScreen(new EmuScreen(Path(e.s)));
	});
}

std::string_view StoreProductScreen::GetTitle() const {
	return T(I18NCat::MAINMENU, "Homebrew store");
}

void StoreScreen::OnRetry(UI::EventParams &e) {
	StartListingDownload();
	RecreateViews();
}

std::string StoreScreen::GetTranslatedString(const json::JsonGet json, const std::string &key, const char *fallback) const {
	json::JsonGet dict = json.getDict("en_US");
	if (dict && json.hasChild(lang_.c_str(), JSON_OBJECT)) {
		if (json.getDict(lang_.c_str()).hasChild(key.c_str(), JSON_STRING)) {
			dict = json.getDict(lang_.c_str());
		}
	}
	const char *str = nullptr;
	if (dict) {
		str = dict.getStringOr(key.c_str(), nullptr);
	}
	if (str) {
		return std::string(str);
	} else {
		return fallback ? fallback : "(error)";
	}
}
