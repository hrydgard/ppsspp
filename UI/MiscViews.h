#pragma once

#include "Common/Common.h"
#include "Common/UI/View.h"
#include "UI/ViewGroup.h"
#include "UI/GameInfoCache.h"
#include "UI/BackgroundAudio.h"

// Compound view, showing a text with an icon.
class TextWithImage : public UI::LinearLayout {
public:
	TextWithImage(ImageID imageID, std::string_view text, UI::LinearLayoutParams *layoutParams = nullptr);
};

// Compound view, showing a copyable string.
class CopyableText : public UI::LinearLayout {
public:
	CopyableText(ImageID imageID, std::string_view text, UI::LinearLayoutParams *layoutParams = nullptr);
};

enum class TopBarFlags {
	Default = 0,
	Portrait = 1,
	ContextMenuButton = 2,
	NoBackButton = 4,
	DropShadowTitle = 8,
};
ENUM_CLASS_BITOPS(TopBarFlags);

class TopBar : public UI::LinearLayout {
public:
	// The context is needed to get the theme for the background.
	TopBar(const UIContext &ctx, TopBarFlags flags, std::string_view title, UI::LayoutParams *layoutParams = nullptr)
		: TopBar(ctx, flags, title, ImageID::invalid(), layoutParams) {}
	// titleIcon, if valid, goes between the back button and the title.
	TopBar(const UIContext &ctx, TopBarFlags flags, std::string_view title, ImageID titleIcon, UI::LayoutParams *layoutParams = nullptr);
	UI::View *GetBackButton() const { return backButton_; }
	UI::View *GetContextMenuButton() const { return contextMenuButton_; }

	UI::Event OnContextMenuClick;

private:
	UI::Choice *backButton_ = nullptr;
	UI::Choice *contextMenuButton_ = nullptr;
};

class ShinyIcon : public UI::ImageView {
public:
	ShinyIcon(ImageID atlasImage, UI::LayoutParams *layoutParams = 0) : UI::ImageView(atlasImage, "", layoutParams) {}
	void Draw(UIContext &dc) override;
	void SetAnimated(bool anim) { animated_ = anim; }
private:
	bool animated_ = true;
};

// The icon of the game, for showing that settings are game-specific.
UI::View *CreateGameIconView(const Path &gamePath, UI::LayoutParams *layoutParams);

// Title at the top of a scrolling pane of settings. May later include a back button, but currently doesn't.
// The gamePath_ is used to draw the icon of the game who's settings are currently being edited.
// settingsCategory is used to build the help URL.
class PaneTitleBar : public UI::LinearLayout {
public:
	PaneTitleBar(const Path &gamePath, std::string_view title, const std::string_view settingsCategory, UI::LayoutParams *layoutParams = nullptr);

private:
	Path gamePath_;
};

class GameImageView : public UI::InertView {
public:
	GameImageView(const Path &gamePath, GameInfoFlags image, UI::LayoutParams *layoutParams = 0)
		: InertView(layoutParams), image_(image), gamePath_(gamePath) {
	}

	void GetContentDimensions(const UIContext &dc, float &w, float &h) const override;
	void Draw(UIContext &dc) override;
	std::string DescribeText() const override { return ""; }

private:
	GameInfoTex *GetTex(std::shared_ptr<GameInfo> info) const;

	Path gamePath_;
	GameInfoFlags image_;
};

class GameInfoBGView : public UI::InertView {
public:
	GameInfoBGView(const Path &gamePath, UI::LayoutParams *layoutParams) : InertView(layoutParams), gamePath_(gamePath) {}

	void Draw(UIContext &dc) override;
	std::string DescribeText() const override { return ""; }
	void SetColor(uint32_t c) { color_ = c; }

protected:
	Path gamePath_;
	uint32_t color_ = 0xFFC0C0C0;
};

class SettingHint : public UI::TextView {
public:
	// If setting is null, it's a "global hint", used outside of ChoiceGroups, usually after one.
	SettingHint(std::string_view text, UI::View *setting);
	std::string DescribeText() const override { return setting_ ? setting_->DescribeText() : ""; }  // So that descriptions show up in searches under their parent views
	void Draw(UIContext &dc) override;
private:
	UI::View *setting_;
};

UI::View *AddRotationPicker(ScreenManager *screenManager, UI::ViewGroup *parent, bool text);

class SearchBar : public UI::InertView {
public:
	SearchBar(UI::LayoutParams *params);
	void Draw(UIContext &dc) override;

	bool Touch(const TouchInput &input) override;
	void SetSearchFilter(std::string_view filter) {
		searchFilter_ = filter;
	}
	void GetContentDimensions(const UIContext &dc, float &w, float &h) const override;

	UI::Event OnCancel;
private:
	std::string searchFilter_ = "N/A";
};

enum class SearchState {
	MATCH,
	MISMATCH,
	PENDING,
};

struct ViewSearch {
	SearchBar *searchBar;
	std::string searchFilter;
	std::vector<SearchState> searchStates;
	bool searchPending;

	void ApplySearchFilter(UI::ViewGroup *viewGroup, bool setKeyboardFocus);
	bool Key(UI::ViewGroup *viewGroup, const KeyInput &input);
};

struct PMFPlayer;
namespace Draw {
class DrawContext;
class Texture;
}

// Decodes a PMF video (like a game's ICON1.PMF) into a texture, looping.
class PMFVideoTexture {
public:
	explicit PMFVideoTexture(std::string data);
	~PMFVideoTexture();

	bool IsValid() const { return player_ != nullptr; }
	// Whether the PMF has sound muxed in. Then the game list plays it, and the video follows it
	// (see BackgroundAudio::PreviewVideoTime).
	bool HasAudio() const { return hasAudio_; }
	// Played through once (Update then loops).
	bool ReachedEnd() const;
	int Width() const { return width_; }
	int Height() const { return height_; }

	// Returns the frame to show at the given time, or nullptr if none is decoded yet.
	Draw::Texture *Update(Draw::DrawContext *draw, double timeSeconds);
	// Draws the frame the last Update returned, stretched over bounds. Nothing if there's none.
	void DrawFrame(UIContext &dc, const Bounds &bounds);
	void DeviceLost();

private:
	std::string data_;
	std::vector<u8> frame_;
	Draw::Texture *curFrame_ = nullptr;
	PMFPlayer *player_ = nullptr;
	bool hasAudio_ = false;
	int width_ = 0;
	int height_ = 0;
};

class HintView : public UI::TextView {
public:
	HintView(std::string_view str, UI::LayoutParams *layoutParams = nullptr) : TextView(str, FLAG_WRAP_TEXT, false, layoutParams) {
		using namespace UI;
		layoutParams_->width = FILL_PARENT;
		layoutParams_->height = WRAP_CONTENT;
		SetTextSize(TextSize::Small);
		SetPadding(Margins(12));
		SetFrame(true);
	}
};
