#pragma once

#include "ppsspp_config.h"
#include "Common/UI/UIScreen.h"

class ChatMenu : public UI::AnchorLayout {
public:
	ChatMenu(int token, const Bounds &screenBounds, ScreenManager *screenManager, UI::LayoutParams *lp = nullptr)
		: UI::AnchorLayout(lp), screenManager_(screenManager), token_(token) {
		CreateSubviews(screenBounds);
	}
	void Update() override;
	bool SubviewFocused(UI::View *view) override;

	void Close();

	// True if the chat needs the key, for typing or navigation, so it can't be used as a shortcut to close it.
	static bool NeedsKey(const KeyInput &key);

	bool Contains(float x, float y) const {
		if (box_)
			return box_->GetBounds().Contains(x, y);
		return false;
	}

private:
	void CreateSubviews(const Bounds &screenBounds);
	void CreateContents(UI::ViewGroup *parent);
	void UpdateChat();

	void OnAskForChatMessage(UI::EventParams &e);

	void OnSubmitMessage(UI::EventParams &e);

	UI::TextEdit *chatEdit_ = nullptr;
	UI::ScrollView *scroll_ = nullptr;
	UI::LinearLayout *chatVert_ = nullptr;
	UI::LinearLayout *box_ = nullptr;
	ScreenManager *screenManager_;

	int chatChangeID_ = 0;
	bool toBottom_ = true;
	bool promptInput_ = false;
	int token_;
	std::string messageTemp_;
	UI::Clickable *chatButton_ = nullptr;
};
