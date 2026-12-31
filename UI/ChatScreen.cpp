#include <ctype.h>
#include "ppsspp_config.h"

#include "Common/UI/Root.h"
#include "Common/UI/Context.h"
#include "Common/UI/View.h"
#include "Common/UI/ViewGroup.h"
#include "Common/UI/ScrollView.h"
#include "Common/UI/ScreenManager.h"
#include "Common/UI/UI.h"

#include "Common/Data/Text/I18n.h"
#include "Common/File/FileUtil.h"  // For the localtime_r shim on Windows.
#include "Common/Data/Encoding/Utf8.h"
#include "Common/System/Request.h"
#include "Core/Config.h"
#include "Core/System.h"
#include "Core/HLE/proAdhoc.h"
#include "UI/ChatScreen.h"
#include "UI/PopupScreens.h"

// The chat might be gone by the time a text input dialog calls back, so this doesn't touch the ChatMenu.
static void SendChatMessage(std::string_view message) {
	sendChat(message);
	if (g_Config.bCloseChatAfterSend) {
		System_PostUIMessage(UIMessage::CLOSE_CHAT_SCREEN);
	}
}

void ChatMenu::CreateContents(UI::ViewGroup *parent) {
	using namespace UI;
	auto n = GetI18NCategory(I18NCat::NETWORKING);
	LinearLayout *outer = new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, 400));
	scroll_ = outer->Add(new ScrollView(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, FILL_PARENT, 1.0)));
	// The newest message is always at the bottom, also when there are only a few.
	scroll_->SetAlignOpposite(true);
	LinearLayout *bottom = outer->Add(new LinearLayout(ORIENT_HORIZONTAL, new LayoutParams(FILL_PARENT, WRAP_CONTENT)));

	chatButton_ = nullptr;
	chatEdit_ = nullptr;
	chatVert_ = nullptr;

	if (System_GetPropertyInt(SYSPROP_DEVICE_TYPE) == DEVICE_TYPE_DESKTOP) {
		// We have direct keyboard input.
		chatEdit_ = bottom->Add(new TextEdit("", n->T("Chat message"), n->T("Chat Here"), new LinearLayoutParams(1.0, Gravity::G_VCENTER)));
		chatEdit_->SetPadding(Margins(12, 16));
		Choice *send = bottom->Add(new Choice(ImageID("I_SEND"), new LinearLayoutParams(WRAP_CONTENT, WRAP_CONTENT)));
		send->OnClick.Handle(this, &ChatMenu::OnSubmitMessage);
		send->SetImageScale(0.8f);
		chatEdit_->OnEnter.Handle(this, &ChatMenu::OnSubmitMessage);
	} else {
		// If we have a native input box, like on Android, or at least we can do a popup text input with our UI...
		chatButton_ = bottom->Add(new Choice(n->T("Chat message"), new LayoutParams(FILL_PARENT, WRAP_CONTENT)));
		chatButton_->OnClick.Handle(this, &ChatMenu::OnAskForChatMessage);
		chatButton_->SetRoundCorners();
	}

	if (g_Config.bEnableQuickChat) {
		LinearLayout *quickChat = outer->Add(new LinearLayout(ORIENT_HORIZONTAL, new LayoutParams(FILL_PARENT, WRAP_CONTENT)));
		for (int i = 0; i < 5; i++) {
			std::string name = std::to_string(i + 1);
			Button *qc = quickChat->Add(new Button(name, new LinearLayoutParams(1.0)));
			qc->OnClick.Add([i](UI::EventParams &e) {
				SendChatMessage(g_Config.sQuickChat[i]);
			});
		}
		quickChat->SetRoundCorners();
	}
	chatVert_ = scroll_->Add(new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
	chatVert_->SetSpacing(0);
	parent->Add(outer);
}

void ChatMenu::CreateSubviews(const Bounds &screenBounds) {
	using namespace UI;

	float width = 550.0f;
	// Distance from the screen edges.
	const float edge = 12.0f;

	switch (g_Config.iChatScreenPosition) {
	case 0:
		box_ = new LinearLayout(ORIENT_VERTICAL, new AnchorLayoutParams(width, WRAP_CONTENT, edge, NONE, NONE, edge));
		break;
	case 1:
		box_ = new LinearLayout(ORIENT_VERTICAL, new AnchorLayoutParams(width, WRAP_CONTENT, screenBounds.centerX(), NONE, NONE, edge, Centering::Horizontal));
		break;
	case 2:
		box_ = new LinearLayout(ORIENT_VERTICAL, new AnchorLayoutParams(width, WRAP_CONTENT, NONE, NONE, edge, edge));
		break;
	case 3:
		box_ = new LinearLayout(ORIENT_VERTICAL, new AnchorLayoutParams(width, WRAP_CONTENT, edge, edge, NONE, NONE));
		break;
	case 4:
		box_ = new LinearLayout(ORIENT_VERTICAL, new AnchorLayoutParams(width, WRAP_CONTENT, screenBounds.centerX(), edge, NONE, NONE, Centering::Horizontal));
		break;
	case 5:
		box_ = new LinearLayout(ORIENT_VERTICAL, new AnchorLayoutParams(width, WRAP_CONTENT, NONE, edge, edge, NONE));
		break;
	default:
		box_ = nullptr;
		break;
	}

	if (box_) {
		Add(box_);
		box_->SetBG(UI::Drawable(0x99303030));
		box_->SetHasDropShadow(false);
		box_->SetPadding(Margins(8));
		box_->SetRoundCorners();

		auto n = GetI18NCategory(I18NCat::NETWORKING);
		// White, since the box has a fixed dark background.
		TextView *title = box_->Add(new TextView(std::string(n->T("Chat")) + ": " + g_Config.sNickName, ALIGN_LEFT, false, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
		title->SetTextColor(0xFFFFFFFF);

		CreateContents(box_);
	}

	UpdateChat();
}

void ChatMenu::OnSubmitMessage(UI::EventParams &e) {
	std::string chat = chatEdit_->GetText();
	chatEdit_->SetText("");
	chatEdit_->SetFocus(UI::FocusFlags::CAUSE_FORCED);
	SendChatMessage(chat);
}

void ChatMenu::OnAskForChatMessage(UI::EventParams &e) {
	auto n = GetI18NCategory(I18NCat::NETWORKING);

	using namespace UI;

	if (System_GetPropertyBool(SYSPROP_HAS_TEXT_INPUT_DIALOG)) {
		System_InputBoxGetString(token_, n->T("Chat"), "", false, [](std::string_view value, int) {
			SendChatMessage(value);
		});
	} else {
		// We need to pop up a UI inputbox.
		messageTemp_.clear();
		TextEditPopupScreen *popupScreen = new TextEditPopupScreen(&messageTemp_, "", n->T("Chat message"), 256);
		if (System_GetPropertyBool(SYSPROP_KEYBOARD_IS_SOFT)) {
			popupScreen->SetAlignTop(true);
		}
		popupScreen->OnChange.Add([=](UI::EventParams &e) {
			SendChatMessage(messageTemp_);
		});
		popupScreen->SetPopupOrigin(chatButton_);
		screenManager_->push(popupScreen);
	}
}

void ChatMenu::UpdateChat() {
	using namespace UI;
	if (chatVert_ != nullptr) {
		chatVert_->Clear(); //read Access violation is proadhoc.cpp use NULL_->Clear() pointer?
		std::vector<ChatLogEntry> chatLog = getChatLog();
		for (const auto &entry : chatLog) {
			const std::string &i = entry.text;
			uint32_t namecolor = 0x29B6F6;
			uint32_t textcolor = 0xFFFFFF;
			uint32_t infocolor = 0xFDD835;
			uint32_t timecolor = 0x9E9E9E;

			std::string name = g_Config.sNickName;
			std::string displayname = i.substr(0, i.find(':'));
			
			if (name.substr(0, 8) == displayname) {
				namecolor = 0xE53935;
			}

			std::string timestamp;
			if (g_Config.bChatTimestamps) {
				char buf[16];
				tm localTime;
				localtime_r(&entry.timestamp, &localTime);
				if (strftime(buf, sizeof(buf), "%H:%M ", &localTime)) {
					timestamp = buf;
				}
			}

			if (i.length() <= displayname.length() || i[displayname.length()] != ':') {
				// Info line - no name to color separately, so the timestamp can just go in the text.
				TextView *v = chatVert_->Add(new TextView(timestamp + i, ALIGN_LEFT | FLAG_WRAP_TEXT, true, new LayoutParams(FILL_PARENT, WRAP_CONTENT)));
				v->SetTextColor(0xFF000000 | infocolor);
			} else {
				LinearLayout *line = chatVert_->Add(new LinearLayout(ORIENT_HORIZONTAL, new LayoutParams(FILL_PARENT, FILL_PARENT)));
				line->SetSpacing(0.0f);
				if (!timestamp.empty()) {
					TextView *timeView = line->Add(new TextView(timestamp, ALIGN_LEFT, true, new LinearLayoutParams(WRAP_CONTENT, WRAP_CONTENT, 0.0f)));
					timeView->SetTextColor(0xFF000000 | timecolor);
				}
				TextView *nameView = line->Add(new TextView(displayname, ALIGN_LEFT, true, new LinearLayoutParams(WRAP_CONTENT, WRAP_CONTENT, 0.0f)));
				nameView->SetTextColor(0xFF000000 | namecolor);

				std::string chattext = i.substr(displayname.length());
				TextView *chatView = line->Add(new TextView(chattext, ALIGN_LEFT | FLAG_WRAP_TEXT, true, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, 1.0f)));
				chatView->SetTextColor(0xFF000000 | textcolor);
			}
		}
		toBottom_ = true;
	}
}

void ChatMenu::Update() {
	AnchorLayout::Update();
	if (scroll_ && toBottom_) {
		toBottom_ = false;
		scroll_->ScrollToBottom();
	}

	if (chatChangeID_ != GetChatChangeID()) {
		chatChangeID_ = GetChatChangeID();
		UpdateChat();
	}

// TODO: This check looks outdated.
#if PPSSPP_PLATFORM(WINDOWS) && !PPSSPP_PLATFORM(UWP)
	// Could remove the fullscreen check here, it works now.
	auto n = GetI18NCategory(I18NCat::NETWORKING);
	if (promptInput_ && g_Config.bBypassOSKWithKeyboard && !g_Config.bFullScreen) {
		System_InputBoxGetString(token_, n->T("Chat"), n->T("Chat Here"), false, [](std::string_view value, int) {
			SendChatMessage(value);
		});
		promptInput_ = false;
	}
#endif
}

bool ChatMenu::SubviewFocused(UI::View *view) {
	if (!AnchorLayout::SubviewFocused(view))
		return false;

	promptInput_ = true;
	return true;
}

void ChatMenu::Close() {
	SetVisibility(UI::V_GONE);
}

bool ChatMenu::NeedsKey(const KeyInput &key) {
	const int code = key.keyCode;
	if ((code >= NKCODE_0 && code <= NKCODE_POUND) ||
		(code >= NKCODE_A && code <= NKCODE_PERIOD) ||
		(code >= NKCODE_GRAVE && code <= NKCODE_AT) ||
		(code >= NKCODE_NUMPAD_0 && code <= NKCODE_NUMPAD_RIGHT_PAREN) ||
		(code >= NKCODE_ZENKAKU_HANKAKU && code <= NKCODE_KANA) ||
		(code >= NKCODE_START_QUESTION && code <= NKCODE_RIGHTBRACE)) {
		return true;
	}

	switch (code) {
	case NKCODE_SPACE:
	case NKCODE_PLUS:
	case NKCODE_EXT_PIPE:
	case NKCODE_SYM:
	case NKCODE_PICTSYMBOLS:
	case NKCODE_SWITCH_CHARSET:
	case NKCODE_LANGUAGE_SWITCH:
	// Modifiers, for capital letters and pasting for example.
	case NKCODE_SHIFT_LEFT:
	case NKCODE_SHIFT_RIGHT:
	case NKCODE_CTRL_LEFT:
	case NKCODE_CTRL_RIGHT:
	case NKCODE_ALT_LEFT:
	case NKCODE_ALT_RIGHT:
	case NKCODE_META_LEFT:
	case NKCODE_META_RIGHT:
	case NKCODE_CAPS_LOCK:
	case NKCODE_NUM_LOCK:
	// Editing and navigation.
	case NKCODE_ENTER:
	case NKCODE_TAB:
	case NKCODE_DEL:
	case NKCODE_FORWARD_DEL:
	case NKCODE_DPAD_UP:
	case NKCODE_DPAD_DOWN:
	case NKCODE_DPAD_LEFT:
	case NKCODE_DPAD_RIGHT:
	case NKCODE_MOVE_HOME:
	case NKCODE_MOVE_END:
	case NKCODE_PAGE_UP:
	case NKCODE_PAGE_DOWN:
	case NKCODE_EXT_MOUSEBUTTON_1:
	case NKCODE_EXT_MOUSEWHEEL_UP:
	case NKCODE_EXT_MOUSEWHEEL_DOWN:
		return true;
	default:
		// The confirm button on a gamepad.
		return UI::IsAcceptKey(key);
	}
}
