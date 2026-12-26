#include <algorithm>
#include <sstream>
#include <cstring>

#include "Common/UI/PopupScreens.h"
#include "Common/UI/ViewGroup.h"
#include "Common/UI/Context.h"
#include "Common/UI/Root.h"
#include "Common/UI/Notice.h"
#include "Common/UI/ScreenManager.h"
#include "Common/StringUtils.h"
#include "Common/Data/Text/I18n.h"
#include "Common/System/System.h"
#include "Common/System/Request.h"
#include "Common/System/Display.h"
#include "Common/Math/curves.h"
#include "Common/Render/DrawBuffer.h"

namespace UI {

static void TextToImage(std::string_view buttonText, ImageID *image) {
	auto di = GetI18NCategory(I18NCat::DIALOG);
	if (buttonText == di->T("Delete") || buttonText == di->T("Move to trash")) {
		*image = ImageID("I_TRASHCAN");
	} else if (buttonText == di->T("Back")) {
		*image = ImageID("I_CHEVRON_LEFT");
	} else if (buttonText == di->T("Add")) {
		*image = ImageID("I_PLUS");
	} else if (buttonText == di->T("OK") || buttonText == di->T("Yes")) {
		*image = ImageID("I_CHECKMARK");
	} else if (buttonText == di->T("Cancel") || buttonText == di->T("No")) {
		*image = ImageID("I_CANCEL");
	} else if (buttonText == di->T("Exit")) {
		*image = ImageID("I_EXIT");
	} else if (buttonText == di->T("More info")) {
		*image = ImageID("I_LINK_OUT_QUESTION");
	} else {
		*image = ImageID();
	}
}

PopupScreen::PopupScreen(std::string_view title, std::string_view button1, std::string_view button2)
	: title_(title), button1_(button1), button2_(button2) {
	// Auto-assign images. A bit hack to have this here.
	if (!button1.empty()) {
		TextToImage(button1, &button1Image_);
	}
	if (!button2.empty()) {
		TextToImage(button2, &button2Image_);
	}

	alpha_ = 0.0f;  // inherited
}

bool PopupScreen::touch(const TouchInput &touch) {
	if (!box_ || (touch.flags & TouchInputFlags::DOWN) == 0) {
		// Handle down-presses here.
		UIDialogScreen::touch(touch);
		return false;
	}

	// Extra bounds to avoid closing the dialog while trying to aim for something
	// near the edge. Now that we only close on actual down-events, we can shrink
	// this border a bit. It's smaller vertically, to stay well inside RootMargins().
	if (!box_->GetBounds().Expand(30.0f, 16.0f).Contains(touch.x, touch.y)) {
		TriggerFinish(DR_CANCEL);
	}

	return UIDialogScreen::touch(touch);
}

bool PopupScreen::key(const KeyInput &key) {
	if (key.flags & KeyInputFlags::DOWN) {
		if ((key.keyCode == NKCODE_ENTER || key.keyCode == NKCODE_NUMPAD_ENTER) && defaultButton_ && EnterTriggersDefault() && finishFrame_ < 0) {
			UI::EventParams e{};
			defaultButton_->OnClick.Trigger(e);
			return true;
		}
	}

	return UIDialogScreen::key(key);
}

ScreenRenderFlags PopupScreen::render(ScreenRenderMode mode) {
	// Here rather than in update(), which only the top screen gets: a popup can be under another one.
	UpdateBoxLayout();
	return UIDialogScreen::render(mode);
}

void PopupScreen::update() {
	UIDialogScreen::update();

	if (defaultButton_)
		defaultButton_->SetEnabled(CanComplete(DR_OK));

	float animatePos = 1.0f;

	++frames_;
	if (finishFrame_ >= 0) {
		float leadOut = bezierEaseInOut((frames_ - finishFrame_) * (1.0f / (float)FRAMES_LEAD_OUT));
		animatePos = 1.0f - leadOut;

		if (frames_ >= finishFrame_ + FRAMES_LEAD_OUT) {
			// Actual finish happens here.
			screenManager()->finishDialog(this, finishResult_);
		}
	} else if (frames_ < FRAMES_LEAD_IN) {
		float leadIn = bezierEaseInOut(frames_ * (1.0f / (float)FRAMES_LEAD_IN));
		animatePos = leadIn;
	}

	if (animatePos < 1.0f) {
		alpha_ = animatePos;
		scale_.x = 0.9f + animatePos * 0.1f;
		scale_.y = 0.9f + animatePos * 0.1f;

		if (hasPopupOrigin_) {
			float xoff = popupOrigin_.x - g_display.dp_xres / 2;
			float yoff = popupOrigin_.y - g_display.dp_yres / 2;

			// Pull toward the origin a bit.
			translation_.x = xoff * (1.0f - animatePos) * 0.2f;
			translation_.y = yoff * (1.0f - animatePos) * 0.2f;
		} else {
			translation_.y = -g_display.dp_yres * (1.0f - animatePos) * 0.2f;
		}
	} else {
		alpha_ = 1.0f;
		scale_.x = 1.0f;
		scale_.y = 1.0f;
		translation_.x = 0.0f;
		translation_.y = 0.0f;
	}
}

void PopupScreen::PositionBox(AnchorLayoutParams *params, const Bounds &layoutBounds) {
	float y = (layoutBounds.h - RootMargins().vert()) * 0.5f + offsetY_;
	Centering vCentering = Centering::Vertical;
	if (alignTop_) {
		if (GetDeviceOrientation() == DeviceOrientation::Landscape) {
			y = 0;
		} else {
			// In portrait, we need some space.
			y = 200;
		}
		vCentering = Centering::None;
	}

	const float popupWidth = PopupWidth();
	params->width = popupWidth;
	params->height = FillVertical() ? layoutBounds.h - 30 : WRAP_CONTENT;
	params->top = y;
	params->bottom = NONE;
	// NOTE: We purely use the popup width here to decide the type of layout, instead of the device orientation.
	if (layoutBounds.w < popupWidth + 50) {
		params->left = 10;
		params->right = 10;
		params->centering = vCentering;
	} else {
		params->left = (layoutBounds.w - RootMargins().horiz()) * 0.5f;
		params->right = NONE;
		params->centering = vCentering | Centering::Horizontal;
	}
}

void PopupScreen::UpdateBoxLayout() {
	if (!box_) {
		return;
	}
	PositionBox(boxParams_, GetLayoutBounds(*screenManager()->getUIContext()));
	// Since we scale a bit, make the dropshadow bleed past the edges.
	box_->SetDropShadowExpand(std::max(g_display.dp_xres, g_display.dp_yres));
}

void PopupScreen::SetPopupOrigin(const UI::View *view) {
	hasPopupOrigin_ = true;
	popupOrigin_ = view->GetBounds().Center();
}

void PopupScreen::TriggerFinish(DialogResult result) {
	// Touches outside the box and Enter still reach us during the fade-out. Completing twice fires OnChange
	// twice, and the first one may already have made the parent delete the view the second one calls into.
	if (finishFrame_ >= 0) {
		return;
	}
	if (CanComplete(result)) {
		ignoreInput_ = true;
		finishFrame_ = frames_;
		finishResult_ = result;

		OnCompleted(result);
	}
	// Inform UI that popup close to hide OSK (if visible)
	System_NotifyUIEvent(UIEventNotification::POPUP_CLOSED);
}

void PopupScreen::CreateViews() {
	using namespace UI;
	UIContext &dc = *screenManager()->getUIContext();

	// This places the actual popup in the center of the screen.
	AnchorLayout *anchor = new AnchorLayout(new LayoutParams(FILL_PARENT, FILL_PARENT));
	anchor->Overflow(false);
	root_ = anchor;

	// Box is the actual popup shape. UpdateBoxLayout() positions it.
	boxParams_ = new AnchorLayoutParams(WRAP_CONTENT, WRAP_CONTENT);
	box_ = root_->Add(new LinearLayout(ORIENT_VERTICAL, boxParams_));
	UpdateBoxLayout();

	box_->SetBG(dc.GetTheme().popupStyle.background);
	box_->SetHasDropShadow(hasDropShadow_);
	box_->SetRadiusFactor(1.44f);
	box_->SetSpacing(12.0f);
	box_->SetPadding(Margins(12));

	if (!title_.empty()) {
		View *title = new PopupHeader(title_);
		box_->Add(title);
	}

	if (!notificationString_.empty()) {
		box_->Add(new NoticeView(notificationLevel_, notificationString_, "", new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, Margins(8, 4))))->SetWrapText(true);
	}

	CreatePopupContents(box_);
	root_->Recurse([](View *view) {
		view->SetPopupStyle(true);
	});

	root_->SetDefaultFocusView(box_);

	if (ShowButtons() && !button1_.empty()) {
		// And the two buttons at the bottom.
		LinearLayout *buttonRow = new LinearLayout(ORIENT_HORIZONTAL, new LinearLayoutParams(200, WRAP_CONTENT));
		buttonRow->SetSpacing(12);
		// Adjust button order to the platform default.
		if (System_GetPropertyBool(SYSPROP_OK_BUTTON_LEFT)) {
			defaultButton_ = buttonRow->Add(new Choice(button1_, button1Image_, new LinearLayoutParams(1.0f)));
			defaultButton_->OnClick.Handle<UIScreen>(this, &UIScreen::OnOK);
			if (!button2_.empty()) {
				buttonRow->Add(new Choice(button2_, button2Image_, new LinearLayoutParams(1.0f)))->OnClick.Handle<UIScreen>(this, &UIScreen::OnCancel);
			}
		} else {
			if (!button2_.empty()) {
				buttonRow->Add(new Choice(button2_, button2Image_, new LinearLayoutParams(1.0f)))->OnClick.Handle<UIScreen>(this, &UIScreen::OnCancel);
			}
			defaultButton_ = buttonRow->Add(new Choice(button1_, button1Image_, new LinearLayoutParams(1.0f)));
			defaultButton_->OnClick.Handle<UIScreen>(this, &UIScreen::OnOK);
		}

		// The buttons have margins between them, so round them all.
		for (int i = 0; i < buttonRow->GetNumSubviews(); i++) {
			buttonRow->GetViewByIndex(i)->SetRoundCorners(RoundCorners::All);
		}
		box_->Add(buttonRow);
	}

	// Rounds the top of the header and the bottom of the last view, to match the box.
	box_->SetRoundCorners(RoundCorners::All);
}

void MessagePopupScreen::CreatePopupContents(UI::ViewGroup *parent) {
	using namespace UI;
	UIContext &dc = *screenManager()->getUIContext();

	// Scrolls when the message is taller than the screen, so the buttons below stay on it.
	ScrollView *scroll = parent->Add(new ScrollView(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, 1.0f)));
	LinearLayout *content = scroll->Add(new LinearLayout(ORIENT_VERTICAL));
	content->SetSpacing(12.0f);

	std::vector<std::string_view> messageLines;
	SplitString(message_, '\n', messageLines);
	for (auto lineOfText : messageLines) {
		content->Add(new UI::TextView(lineOfText, ALIGN_LEFT | ALIGN_VCENTER | FLAG_WRAP_TEXT, false));
	}
}

void MessagePopupScreen::OnCompleted(DialogResult result) {
	if (callback_) {
		callback_(result == DR_OK);
	}
}

void ConfirmAction(ScreenManager *screenManager, std::string_view actionName, std::function<void()> onConfirm) {
	auto di = GetI18NCategory(I18NCat::DIALOG);
	std::string_view question = di->T("ConfirmAction", "Are you sure you want to do this?\nYou can't undo it.");
	screenManager->push(new MessagePopupScreen(actionName, question, actionName, di->T("Cancel"), [onConfirm](bool confirmed) {
		if (confirmed) {
			onConfirm();
		}
	}));
}

ListPopupScreen::~ListPopupScreen() {}

void ListPopupScreen::CreatePopupContents(UI::ViewGroup *parent) {
	using namespace UI;

	// The weight makes the list take what's left of the popup after the header and buttons, and scroll.
	listView_ = parent->Add(new ListView(&adaptor_, hidden_, icons_, new LinearLayoutParams(1.0f)));
	listView_->SetShadows(false);
	const UIContext &dc = *screenManager()->getUIContext();
	const Drawable &popupBg = dc.GetTheme().popupStyle.background;
	const bool canUseCornerMask = dc.GetTheme().choiceRoundRadius > 0.0f &&
		popupBg.type == DRAW_SOLID_COLOR &&
		(popupBg.color & 0xFF000000) == 0xFF000000;
	// Corner mask only blends cleanly on opaque solid-color popup backgrounds.
	listView_->SetCornerMask(canUseCornerMask);
	listView_->OnChoice.Handle(this, &ListPopupScreen::OnListChoice);
}

void ListPopupScreen::OnListChoice(UI::EventParams &e) {
	adaptor_.SetSelected(e.a);
	if (callback_)
		callback_(adaptor_.GetSelected());
	TriggerFinish(DR_OK);
	OnChoice.Dispatch(e);
}

void AbstractContextMenuScreen::PositionBox(AnchorLayoutParams *ap, const Bounds &layoutBounds) {
	PopupScreen::PositionBox(ap, layoutBounds);
	if (!sourceView_) {
		// No menu-like arrangement
		return;
	}

	// Hacky: Override the position to look like a popup menu.
	ap->centering = Centering::None;
	// The source view's bounds are in screen coordinates, the anchors are relative to our root.
	const Bounds content = GetContentBounds(*screenManager()->getUIContext());
	const Bounds &source = sourceView_->GetBounds();
	// TODO: Some more robust check here...
	if (source.x2() > g_display.dp_xres - 300) {
		ap->left = NONE;
		// NOTE: Right here is not distance from the left, but distance from the right. Doh.
		ap->right = content.x2() - source.x2();
	} else {
		ap->left = source.x - content.x;
		ap->right = NONE;
	}
	ap->top = source.y2() - content.y + 12.0f;
	ap->bottom = NONE;
}

UI::ViewGroup *AbstractContextMenuScreen::AddScrollingContents(UI::ViewGroup *parent) {
	// The weight lets the scroll view shrink to the space left below the top of the menu.
	ScrollView *scroll = parent->Add(new ScrollView(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, 1.0f)));
	scroll->SetShadows(false);
	LinearLayout *contents = scroll->Add(new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
	// The same spacing as the popup box itself.
	contents->SetSpacing(12.0f);
	return contents;
}

PopupContextMenuScreen::PopupContextMenuScreen(const ContextMenuItem *items, size_t itemCount, I18NCat category, UI::View *sourceView)
	: AbstractContextMenuScreen(sourceView), items_(items), itemCount_(itemCount), category_(category)
{
	enabled_.resize(itemCount, true);
	SetPopupOrigin(sourceView);
}

void PopupContextMenuScreen::CreatePopupContents(UI::ViewGroup *parent) {
	auto category = GetI18NCategory(category_);
	ViewGroup *contents = AddScrollingContents(parent);

	for (size_t i = 0; i < itemCount_; i++) {
		Choice *choice;
		if (items_[i].imageID) {
			choice = new Choice(category->T(items_[i].text), ImageID(items_[i].imageID));
		} else {
			choice = new Choice(category->T(items_[i].text));
		}
		contents->Add(choice);
		if (enabled_[i]) {
			choice->OnClick.Add([=](EventParams &p) {
				TriggerFinish(DR_OK);
				p.a = (uint32_t)i;
				OnChoice.Dispatch(p);
			});
		} else {
			choice->SetEnabled(false);
		}
	}
}

PopupCallbackScreen::PopupCallbackScreen(std::function<void(UI::ViewGroup *)> createViews, UI::View *sourceView) : AbstractContextMenuScreen(sourceView), createViews_(createViews) {
	if (sourceView) {
		SetPopupOrigin(sourceView);
	}
}

// Menu items can be nested in groups (like ChoiceGroup).
static void SetAutoResultRecursive(ViewGroup *group, DialogResult result) {
	for (int i = 0; i < group->GetNumSubviews(); i++) {
		View *view = group->GetViewByIndex(i);
		if (view->IsViewGroup()) {
			SetAutoResultRecursive(static_cast<ViewGroup *>(view), result);
		} else {
			view->SetAutoResult(result);
		}
	}
}

void PopupCallbackScreen::CreatePopupContents(ViewGroup *parent) {
	ViewGroup *contents = AddScrollingContents(parent);
	createViews_(contents);
	SetAutoResultRecursive(contents, DialogResult::DR_OK);
}

static std::string ChopTitle(std::string_view title) {
	size_t pos = title.find('\n');
	if (pos != title.npos) {
		return std::string(title.substr(0, pos));
	}
	return std::string(title);
}

PopupMultiChoice::PopupMultiChoice(int *value, std::string_view text, const char **choices, int minVal, int numChoices,
	I18NCat category, ScreenManager *screenManager, UI::LayoutParams *layoutParams)
	: AbstractChoiceWithValueDisplay(text, layoutParams), value_(value), choices_(choices), minVal_(minVal), numChoices_(numChoices), category_(category), screenManager_(screenManager) {
	if (choices) {
		// If choices is nullptr, we're being called from PopupMultiChoiceDynamic where value doesn't yet point to anything valid.
		if (*value >= numChoices + minVal)
			*value = numChoices + minVal - 1;
		if (*value < minVal)
			*value = minVal;
		UpdateText();
	}
	OnClick.Handle(this, &PopupMultiChoice::HandleClick);
}

void PopupMultiChoice::HandleClick(UI::EventParams &e) {
	if (!callbackExecuted_ && preOpenCallback_) {
		preOpenCallback_(this);
		callbackExecuted_ = true;
	}
	RefreshChoices();

	restoreFocus_ = HasFocus();

	std::vector<std::string> choices;
	for (int i = 0; i < numChoices_; i++) {
		choices.push_back(std::string(TranslateChoice(i)));
	}

	ListPopupScreen *popupScreen = new ListPopupScreen(ChopTitle(text_), choices, *value_ - minVal_, [this](int num) {ChoiceCallback(num);});
	popupScreen->SetHiddenChoices(hidden_);
	popupScreen->SetChoiceIcons(icons_);
	popupScreen->SetDefault(default_);
	if (e.v)
		popupScreen->SetPopupOrigin(e.v);
	screenManager_->push(popupScreen);
}

void PopupMultiChoice::Update() {
	UpdateText();
}

std::string_view PopupMultiChoice::TranslateChoice(int index) const {
	// Choices like plain numbers have no translation, and looking them up would just spam the log.
	const I18NCat category = untranslated_.find(index) != untranslated_.end() ? I18NCat::NONE : category_;
	return T(category, choices_[index]);
}

void PopupMultiChoice::UpdateText() {
	if (!choices_)
		return;
	int index = *value_ - minVal_;
	if (index < 0 || index >= numChoices_) {
		valueText_ = "(invalid choice)";  // Shouldn't happen. Should be no need to translate this.
	} else {
		if (choices_[index]) {
			std::string text(TranslateChoice(index));
			if (default_ == index) {
				auto di = GetI18NCategory(I18NCat::DIALOG);
				text = ApplySafeSubstitutions("%1 (%2)", text, di->T("Default"));
			}
			valueText_ = std::move(text);
		} else {
			valueText_.clear();
		}
	}
}

void PopupMultiChoice::ChoiceCallback(int num) {
	if (num != -1) {
		_assert_(value_ != nullptr);

		*value_ = num + minVal_;
		UpdateText();

		UI::EventParams e{};
		e.v = this;
		e.a = num;
		e.b = PostChoiceCallback(num);
		OnChoice.Trigger(e);

		if (restoreFocus_) {
			SetFocusedView(this, FocusFlags::CAUSE_SCREEN_CHANGE);
		}
	}
}

std::string PopupMultiChoice::ValueText(bool *shadow) const {
	*shadow = false;
	return valueText_;
}

PopupSliderChoice::PopupSliderChoice(int *value, int minValue, int maxValue, int defaultValue, std::string_view text, ScreenManager *screenManager, std::string_view units, LayoutParams *layoutParams)
	: AbstractChoiceWithValueDisplay(text, layoutParams), value_(value), minValue_(minValue), maxValue_(maxValue), defaultValue_(defaultValue), step_(1), units_(units), screenManager_(screenManager) {
	fmt_ = "%d";
	OnClick.Handle(this, &PopupSliderChoice::HandleClick);
}

PopupSliderChoice::PopupSliderChoice(int *value, int minValue, int maxValue, int defaultValue, std::string_view text, int step, ScreenManager *screenManager, std::string_view units, LayoutParams *layoutParams)
	: AbstractChoiceWithValueDisplay(text, layoutParams), value_(value), minValue_(minValue), maxValue_(maxValue), defaultValue_(defaultValue), step_(step), units_(units), screenManager_(screenManager) {
	fmt_ = "%d";
	OnClick.Handle(this, &PopupSliderChoice::HandleClick);
}

void PopupSliderChoice::SetFormat(std::string_view fmt) {
	fmt_ = fmt;
	if (units_.empty()) {
		if (startsWith(fmt_, "%d ")) {
			units_ = fmt_.substr(3);
		}
	}
}

PopupSliderChoiceFloat::PopupSliderChoiceFloat(float *value, float minValue, float maxValue, float defaultValue, std::string_view text, ScreenManager *screenManager, std::string_view units, LayoutParams *layoutParams)
	: AbstractChoiceWithValueDisplay(text, layoutParams), value_(value), minValue_(minValue), maxValue_(maxValue), defaultValue_(defaultValue), step_(1.0f), units_(units), screenManager_(screenManager) {
	_dbg_assert_(maxValue > minValue);
	fmt_ = "%2.2f";
	OnClick.Handle(this, &PopupSliderChoiceFloat::HandleClick);
}

PopupSliderChoiceFloat::PopupSliderChoiceFloat(float *value, float minValue, float maxValue, float defaultValue, std::string_view text, float step, ScreenManager *screenManager, std::string_view units, LayoutParams *layoutParams)
	: AbstractChoiceWithValueDisplay(text, layoutParams), value_(value), minValue_(minValue), maxValue_(maxValue), defaultValue_(defaultValue), step_(step), units_(units), screenManager_(screenManager) {
	_dbg_assert_(step > 0.0f);
	_dbg_assert_(maxValue > minValue);
	fmt_ = "%2.2f";
	OnClick.Handle(this, &PopupSliderChoiceFloat::HandleClick);
}

void PopupSliderChoiceFloat::SetFormat(std::string_view fmt) {
	fmt_ = fmt;
	if (units_.empty()) {
		if (startsWith(fmt_, "%f ")) {
			units_ = fmt_.substr(3);
		}
	}
}

void PopupSliderChoice::HandleClick(EventParams &e) {
	restoreFocus_ = HasFocus();

	SliderPopupScreen *popupScreen = new SliderPopupScreen(value_, minValue_, maxValue_, defaultValue_, ChopTitle(text_), step_, units_, liveUpdate_);
	if (!negativeLabel_.empty())
		popupScreen->SetNegativeDisable(negativeLabel_);
	popupScreen->RestrictChoices(fixedChoices_, numFixedChoices_);
	popupScreen->OnChange.Handle(this, &PopupSliderChoice::HandleChange);
	if (e.v)
		popupScreen->SetPopupOrigin(e.v);
	screenManager_->push(popupScreen);
}

void PopupSliderChoice::HandleChange(EventParams &e) {
	const bool popupOpen = e.b != 0;
	e.v = this;
	OnChange.Trigger(e);

	// A live update comes while the popup is open, and taking focus then would move it out of the popup.
	if (restoreFocus_ && !popupOpen) {
		SetFocusedView(this, FocusFlags::CAUSE_SCREEN_CHANGE);
	}
}

// Accepts exactly one conversion, which has to be one of the given ones (with flags, width and precision).
static bool IsValidNumberFormatString(std::string_view s, std::string_view conversions) {
	if (s.empty())
		return false;
	size_t percentCount = 0;
	for (size_t i = 0; i < s.size(); i++) {
		if (s[i] != '%') {
			continue;
		}
		i++;
		if (i < s.size() && s[i] == '%') {
			// An escaped % sign.
			continue;
		}
		while (i < s.size() && std::string_view("-+ #0123456789.").find(s[i]) != std::string_view::npos) {
			i++;
		}
		if (i >= s.size() || conversions.find(s[i]) == std::string_view::npos) {
			return false;
		}
		percentCount++;
	}
	return percentCount == 1;
}

std::string PopupSliderChoice::ValueText(bool *shadow) const {
	*shadow = false;
	// Always good to have space for Unicode.
	char temp[256];
	temp[0] = '\0';
	if (zeroLabel_.size() && *value_ == 0) {
		truncate_cpy(temp, zeroLabel_);
	} else if (negativeLabel_.size() && *value_ < 0) {
		truncate_cpy(temp, negativeLabel_);
	} else {
		// Would normally be dangerous to have user-controlled format strings!
		// However, let's check that there's exactly one conversion, and that it's an integer one.
		// Also, these strings are from translations, which are kinda-fixed (though can be modified in theory).
		if (IsValidNumberFormatString(fmt_, "diuxX")) {
			snprintf(temp, sizeof(temp), fmt_.c_str(), *value_);
		} else {
			truncate_cpy(temp, "(translation error)");
		}
	}
	return std::string(temp);
}

void PopupSliderChoiceFloat::HandleClick(EventParams &e) {
	restoreFocus_ = HasFocus();

	SliderFloatPopupScreen *popupScreen = new SliderFloatPopupScreen(value_, minValue_, maxValue_, defaultValue_, ChopTitle(text_), step_, units_, liveUpdate_);
	popupScreen->OnChange.Handle(this, &PopupSliderChoiceFloat::HandleChange);
	popupScreen->SetWholeNumbers(wholeNumbers_);
	popupScreen->SetHasDropShadow(hasDropShadow_);
	if (e.v)
		popupScreen->SetPopupOrigin(e.v);
	screenManager_->push(popupScreen);
}

void PopupSliderChoiceFloat::HandleChange(EventParams &e) {
	e.v = this;
	OnChange.Trigger(e);

	if (restoreFocus_) {
		SetFocusedView(this, FocusFlags::CAUSE_SCREEN_CHANGE);
	}
}

std::string PopupSliderChoiceFloat::ValueText(bool *shadow) const {
	*shadow = false;
	char temp[256];
	temp[0] = '\0';
	if (zeroLabel_.size() && *value_ == 0.0f) {
		truncate_cpy(temp, zeroLabel_);
	} else if (IsValidNumberFormatString(fmt_, "fFeEgG")) {
		snprintf(temp, sizeof(temp), fmt_.c_str(), *value_);
	} else {
		snprintf(temp, sizeof(temp), "%0.2f", *value_);
	}
	return temp;
}

// The nearest multiple of step below (dir < 0) or above value. The slider itself moves in
// steps of one, so the value is often between two.
static int NextStep(int value, int step, int dir) {
	if (step <= 1) {
		return value + dir;
	}
	const int below = (int)floor((double)value / step) * step;
	if (dir < 0) {
		return below == value ? value - step : below;
	}
	return below + step;
}

void SliderPopupScreen::OnDecrease(EventParams &params) {
	sliderValue_ = NextStep(sliderValue_, step_, -1);
	slider_->Clamp();
	changing_ = true;
	UpdateTextBox();
	changing_ = false;
	disabled_ = false;
}

void SliderPopupScreen::OnIncrease(EventParams &params) {
	sliderValue_ = NextStep(sliderValue_, step_, 1);
	slider_->Clamp();
	changing_ = true;
	UpdateTextBox();
	changing_ = false;
	disabled_ = false;
}

void SliderPopupScreen::OnSliderChange(EventParams &params) {
	changing_ = true;
	UpdateTextBox();
	changing_ = false;
	disabled_ = false;
}

void SliderPopupScreen::OnTextChange(EventParams &params) {
	if (!changing_) {
		sliderValue_ = atoi(edit_->GetText().c_str());
		disabled_ = false;
		slider_->Clamp();
	}
}

void SliderPopupScreen::UpdateTextBox() {
	char temp[128];
	snprintf(temp, sizeof(temp), "%d", sliderValue_);
	edit_->SetText(temp);
	if (liveUpdate_ && *value_ != sliderValue_) {
		*value_ = sliderValue_;
		EventParams e{};
		e.v = nullptr;
		e.a = *value_;
		e.b = 1;  // The popup is still open.
		OnChange.Trigger(e);
	}
}

void SliderPopupScreen::CreatePopupContents(UI::ViewGroup *parent) {
	using namespace UI;
	UIContext &dc = *screenManager()->getUIContext();

	sliderValue_ = *value_;
	if (disabled_ && sliderValue_ < 0)
		sliderValue_ = 0;

	LinearLayout *vert = parent->Add(new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(UI::Margins(10, 10))));
	slider_ = new Slider(&sliderValue_, minValue_, maxValue_, 1, new LinearLayoutParams(UI::Margins(10, 10)));
	slider_->OnChange.Handle(this, &SliderPopupScreen::OnSliderChange);
	slider_->RestrictChoices(fixedChoices_, numFixedChoices_);
	vert->Add(slider_);

	LinearLayout *lin = vert->Add(new LinearLayout(ORIENT_HORIZONTAL, new LinearLayoutParams(UI::Margins(10, 10))));
	Button *decrease = lin->Add(new Button("", ImageID("I_MINUS"), new LayoutParams(60.0f, 60.0f)));
	decrease->OnClick.Handle(this, &SliderPopupScreen::OnDecrease);
	Button *increase = lin->Add(new Button("", ImageID("I_PLUS"), new LayoutParams(60.0f, 60.0f)));
	increase->OnClick.Handle(this, &SliderPopupScreen::OnIncrease);

	edit_ = new TextEdit("", Title(), "", new LinearLayoutParams(1.0f));
	edit_->SetMaxLen(16);
	edit_->SetTextColor(dc.GetTheme().itemStyle.fgColor);
	edit_->SetTextAlign(FLAG_DYNAMIC_ASCII);
	edit_->OnTextChange.Handle(this, &SliderPopupScreen::OnTextChange);
	if (System_GetPropertyBool(SYSPROP_HAS_TEXT_INPUT_DIALOG) && System_GetPropertyBool(SYSPROP_KEYBOARD_IS_SOFT)) {
		edit_->SetUseInputDialog(GetRequesterToken());
	}
	changing_ = true;
	UpdateTextBox();
	changing_ = false;
	lin->Add(edit_);

	if (!units_.empty())
		lin->Add(new TextView(units_, new LinearLayoutParams(0.0f, Gravity::G_VCENTER)));

	if (defaultValue_ != NO_DEFAULT_FLOAT) {
		auto di = GetI18NCategory(I18NCat::DIALOG);
		Button *reset = lin->Add(new Button(di->T("Reset"), new LayoutParams(WRAP_CONTENT, 60.0f)));
		reset->OnClick.Add([=](UI::EventParams &) {
			sliderValue_ = defaultValue_;
			changing_ = true;
			UpdateTextBox();
			changing_ = false;
		});
	}

	if (!negativeLabel_.empty())
		vert->Add(new CheckBox(&disabled_, negativeLabel_));

	lin->SetRoundCorners();

	if (IsFocusMovementEnabled())
		UI::SetFocusedView(slider_, FocusFlags::CAUSE_SCREEN_CHANGE);
}

void SliderFloatPopupScreen::CreatePopupContents(UI::ViewGroup *parent) {
	using namespace UI;
	UIContext &dc = *screenManager()->getUIContext();

	sliderValue_ = *value_;
	LinearLayout *vert = parent->Add(new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(UI::Margins(10, 10))));
	slider_ = new SliderFloat(&sliderValue_, minValue_, maxValue_, new LinearLayoutParams(UI::Margins(10, 10)));
	slider_->OnChange.Handle(this, &SliderFloatPopupScreen::OnSliderChange);
	slider_->SetWholeNumbers(wholeNumbers_);
	if (wholeNumbers_) {
		slider_->Clamp();
	}
	vert->Add(slider_);

	LinearLayout *lin = vert->Add(new LinearLayout(ORIENT_HORIZONTAL, new LinearLayoutParams(UI::Margins(10, 10))));
	Button *decrease = lin->Add(new Button("", ImageID("I_MINUS"), new LayoutParams(60.0f, 60.0f)));
	decrease->OnClick.Handle(this, &SliderFloatPopupScreen::OnDecrease);
	Button *increase = lin->Add(new Button("", ImageID("I_PLUS"), new LayoutParams(60.0f, 60.0f)));
	increase->OnClick.Handle(this, &SliderFloatPopupScreen::OnIncrease);

	edit_ = new TextEdit("", Title(), "", new LinearLayoutParams(1.0f));
	edit_->SetMaxLen(16);
	edit_->SetTextColor(dc.GetTheme().itemStyle.fgColor);
	edit_->SetTextAlign(FLAG_DYNAMIC_ASCII);
	edit_->OnTextChange.Handle(this, &SliderFloatPopupScreen::OnTextChange);
	if (System_GetPropertyBool(SYSPROP_HAS_TEXT_INPUT_DIALOG) && System_GetPropertyBool(SYSPROP_KEYBOARD_IS_SOFT)) {
		edit_->SetUseInputDialog(GetRequesterToken());
	}
	changing_ = true;
	UpdateTextBox();
	changing_ = false;
	lin->Add(edit_);

	if (!units_.empty())
		lin->Add(new TextView(units_, new LinearLayoutParams(0.0f, Gravity::G_VCENTER)))->SetTextColor(dc.GetTheme().itemStyle.fgColor);

	if (defaultValue_ != NO_DEFAULT_FLOAT) {
		auto di = GetI18NCategory(I18NCat::DIALOG);
		Button *reset = lin->Add(new Button(di->T("Reset"), new LayoutParams(WRAP_CONTENT, 60.0f)));
		reset->OnClick.Add([=](UI::EventParams &) {
			sliderValue_ = defaultValue_;
			changing_ = true;
			UpdateTextBox();
			changing_ = false;
			if (liveUpdate_) {
				*value_ = defaultValue_;
			}
		});
		reset->SetRoundCorners();
	}
	lin->SetRoundCorners();

	// slider_ = parent->Add(new SliderFloat(&sliderValue_, minValue_, maxValue_, new LinearLayoutParams(UI::Margins(10, 5))));
	if (IsFocusMovementEnabled())
		UI::SetFocusedView(slider_, FocusFlags::CAUSE_SCREEN_CHANGE);
}

void SliderFloatPopupScreen::OnDecrease(EventParams &params) {
	if (sliderValue_ > minValue_ && sliderValue_ < maxValue_) {
		sliderValue_ = step_ * floor((sliderValue_ / step_) + 0.5f);
	}
	sliderValue_ -= step_;
	slider_->Clamp();
	changing_ = true;
	UpdateTextBox();
	changing_ = false;
	if (liveUpdate_) {
		*value_ = sliderValue_;
	}
}

void SliderFloatPopupScreen::OnIncrease(EventParams &params) {
	if (sliderValue_ > minValue_ && sliderValue_ < maxValue_) {
		sliderValue_ = step_ * floor((sliderValue_ / step_) + 0.5f);
	}
	sliderValue_ += step_;
	slider_->Clamp();
	changing_ = true;
	UpdateTextBox();
	changing_ = false;
	if (liveUpdate_) {
		*value_ = sliderValue_;
	}
}

void SliderFloatPopupScreen::OnSliderChange(EventParams &params) {
	changing_ = true;
	UpdateTextBox();
	changing_ = false;
	if (liveUpdate_) {
		*value_ = sliderValue_;
	}
}

void SliderFloatPopupScreen::UpdateTextBox() {
	char temp[128];
	snprintf(temp, sizeof(temp), wholeNumbers_ ? "%0.0f" : "%0.3f", sliderValue_);
	edit_->SetText(temp);
}

void SliderFloatPopupScreen::OnTextChange(EventParams &params) {
	if (!changing_) {
		sliderValue_ = atof(edit_->GetText().c_str());
		slider_->Clamp();
		if (liveUpdate_) {
			*value_ = sliderValue_;
		}
	}
}

void SliderPopupScreen::OnCompleted(DialogResult result) {
	if (result == DR_OK) {
		*value_ = disabled_ ? -1 : sliderValue_;
		EventParams e{};
		e.v = nullptr;
		e.a = *value_;
		OnChange.Trigger(e);
	} else if (*value_ != originalValue_) {
		*value_ = originalValue_;
		EventParams e{};
		e.v = nullptr;
		e.a = *value_;
		OnChange.Trigger(e);
	}
}

void SliderFloatPopupScreen::OnCompleted(DialogResult result) {
	if (result == DR_OK) {
		*value_ = sliderValue_;
		EventParams e{};
		e.v = nullptr;
		e.a = (int)*value_;
		e.f = *value_;
		OnChange.Trigger(e);
	} else {
		*value_ = originalValue_;
	}
}

// General utility, if you don't want to use a choice with a string.
void AskForInput(ScreenManager *screenManager, RequesterToken token, UI::View *sourceView, std::string_view title, std::function<void(const std::string &, bool)> callback) {
	// Choose method depending on platform capabilities.
	if (System_GetPropertyBool(SYSPROP_HAS_TEXT_INPUT_DIALOG)) {
		System_InputBoxGetString(token, title, "", false, [callback](std::string_view enteredValue, int) {
			callback(SanitizeString(StripSpaces(enteredValue), StringRestriction::None, 0, 0), true);
		});
		return;
	}

	TextEditPopupScreen *popupScreen = new TextEditPopupScreen(nullptr, "", ChopTitle(title), -1);
	if (System_GetPropertyBool(SYSPROP_KEYBOARD_IS_SOFT)) {
		popupScreen->SetAlignTop(true);
	}
	popupScreen->OnChange.Add([callback, sourceView](EventParams &e) {
		callback(SanitizeString(StripSpaces(e.s), StringRestriction::None, 0, 0), true);
		if (sourceView) {
			SetFocusedView(sourceView, FocusFlags::CAUSE_SCREEN_CHANGE);
		}
	});
	if (sourceView)
		popupScreen->SetPopupOrigin(sourceView);
	screenManager->push(popupScreen);
}

PopupTextInputChoice::PopupTextInputChoice(RequesterToken token, std::string *value, std::string_view title, std::string_view placeholder, int maxLen, ScreenManager *screenManager, LayoutParams *layoutParams)
	: AbstractChoiceWithValueDisplay(title, layoutParams), screenManager_(screenManager), value_(value), placeHolder_(placeholder), maxLen_(maxLen), token_(token), restriction_(StringRestriction::None) {
	_dbg_assert_(value);
	OnClick.Handle(this, &PopupTextInputChoice::HandleClick);
}

void PopupTextInputChoice::HandleClick(EventParams &e) {
	restoreFocus_ = HasFocus();

	// Choose method depending on platform capabilities.
	if (System_GetPropertyBool(SYSPROP_HAS_TEXT_INPUT_DIALOG)) {
		System_InputBoxGetString(token_, text_, *value_, passwordMasking_, [this](std::string_view enteredValue, int) {
			*value_ = SanitizeString(StripSpaces(enteredValue), restriction_, minLen_, maxLen_);
			EventParams params{};
			params.v = this;
			OnChange.Trigger(params);
		});
		return;
	}

	TextEditPopupScreen *popupScreen = new TextEditPopupScreen(value_, placeHolder_, ChopTitle(text_), maxLen_);
	popupScreen->SetPasswordMasking(passwordMasking_);
	if (System_GetPropertyBool(SYSPROP_KEYBOARD_IS_SOFT)) {
		popupScreen->SetAlignTop(true);
	}
	popupScreen->OnChange.Add([this](EventParams &e) {
		*value_ = StripSpaces(SanitizeString(*value_, restriction_, minLen_, maxLen_));
		EventParams params{};
		params.v = this;
		params.s = *value_;
		OnChange.Trigger(params);
		if (restoreFocus_) {
			SetFocusedView(this, FocusFlags::CAUSE_SCREEN_CHANGE);
		}
	});
	if (e.v)
		popupScreen->SetPopupOrigin(e.v);
	screenManager_->push(popupScreen);
}

std::string PopupTextInputChoice::ValueText(bool *shadow) const {
	if (value_->empty()) {
		*shadow = true;
		return shadowText_;
	} else {
		*shadow = false;
		return *value_;
	}
}

ViewGroup *CreateSoftKeyboard(TextEdit *edit, SoftKeyboardState *state) {
	ScrollView *scrollView = new ScrollView(ORIENT_HORIZONTAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT));

	LinearLayout *keyboard = scrollView->Add(new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(WRAP_CONTENT, WRAP_CONTENT)));
	// TODO: Make something a bit more international... Although we don't need that for domain names.
	static struct {
		std::string_view v; const char *tag;
	} kbRows[] = {
		{"1234567890", "A"},
		{"qwertyuiop", "L"},
		{"asdfghjkl", "L"},
		{"zxcvbnm,.-_", "L"},
		{"QWERTYUIOP", "U"},
		{"ASDFGHJKL", "U"},
		{"ZXCVBNM,.-_", "U"},
		{"@#$_&()/-+%", "S"},
		{"*\"':;!?[]", "S"},
		{"={}~<>|", "S"},
		{"", "A"},
	};
	static const float space[] = {
		0.0f, 10.0f, 20.0f, 30.0f, 10.0f, 20.0f, 30.0f, 10.0f, 20.0f, 30.0f, 30.0f,
	};

	static_assert(ARRAY_SIZE(kbRows) == ARRAY_SIZE(space));

	keyboard->SetSpacing(5.0f);
	for (int i = 0; i < ARRAY_SIZE(kbRows); i++) {
		LinearLayout *row = keyboard->Add(new LinearLayout(ORIENT_HORIZONTAL, new LinearLayoutParams(WRAP_CONTENT, WRAP_CONTENT)));
		row->SetSpacing(5.0f);
		row->Add(new Spacer(space[i]));
		row->SetTag(kbRows[i].tag);
		for (int j = 0; j < kbRows[i].v.length(); j++) {
			char c = kbRows[i].v[j];
			row->Add(new Button(StringFromFormat("%c", c), new LinearLayoutParams(40.0f, 50.0f)))->OnClick.Add([edit, c](EventParams &) {
				edit->InsertAtCaret(StringFromFormat("%c", c).c_str());
			});
		}

		bool visible = false;
		switch (kbRows[i].tag[0]) {
		case 'L': visible = (*state == SoftKeyboardState::Lower); break;
		case 'U': visible = (*state == SoftKeyboardState::Upper); break;
		case 'S': visible = (*state == SoftKeyboardState::Symbols); break;
		case 'A': visible = true; break;
		default: visible = false; break;
		}
		row->SetVisibility(visible ? V_VISIBLE : V_GONE);

		switch (i) {
		case 0:
			// Add backspace button at the end of the first row.
			row->Add(new Button("", ImageID("I_CHEVRON_LEFT"), new LinearLayoutParams(60.0f, 50.0f)))->OnClick.Add([edit](EventParams &) {
				edit->Backspace();
			});
			break;
		case 10:
			// Special keys.
			row->Add(new Button("Aa", new LinearLayoutParams(80.0f, 50.0f)))->OnClick.Add([keyboard, state](EventParams &) {
				*state = (SoftKeyboardState)((int)*state + 1);
				if (*state == SoftKeyboardState::MAX) {
					*state = SoftKeyboardState::Upper;
				}
				// Work through visibility.
				for (int i = 0; i < keyboard->GetNumSubviews(); i++) {
					LinearLayout *row = (LinearLayout *)keyboard->GetViewByIndex(i);
					switch (row->Tag()[0]) {
					case 'L': row->SetVisibility((*state == SoftKeyboardState::Lower) ? V_VISIBLE : V_GONE); break;
					case 'U': row->SetVisibility((*state == SoftKeyboardState::Upper) ? V_VISIBLE : V_GONE); break;
					case 'S': row->SetVisibility((*state == SoftKeyboardState::Symbols) ? V_VISIBLE : V_GONE); break;
					case 'A': row->SetVisibility(V_VISIBLE); break;
					default: row->SetVisibility(V_GONE); break;
					}
				}
			});

			row->Add(new Button("Space", new LinearLayoutParams(200.0f, 50.0f)))->OnClick.Add([edit](EventParams &) {
				edit->InsertAtCaret(" ");
			});
			row->Add(new Button("", ImageID("I_ARROW_LEFT"), new LinearLayoutParams(60.0f, 50.0f)))->OnClick.Add([edit](EventParams &) {
				edit->MoveLeft();
			});
			row->Add(new Button("", ImageID("I_ARROW_RIGHT"), new LinearLayoutParams(60.0f, 50.0f)))->OnClick.Add([edit](EventParams &) {
				edit->MoveRight();
			});
			break;
		}
	}
	return scrollView;
}

TextEditPopupScreen::TextEditPopupScreen(std::string *value, std::string_view placeholder, std::string_view title, int maxLen)
		: PopupScreen(title, T(I18NCat::DIALOG, "OK"), T(I18NCat::DIALOG, "Cancel")), value_(value), placeholder_(placeholder), maxLen_(maxLen) {
	if (!value_) {
		// Point it to our temporary.
		value_ = &textEditValue_;
	}
}


void TextEditPopupScreen::CreatePopupContents(UI::ViewGroup *parent) {
	using namespace UI;
	UIContext &dc = *screenManager()->getUIContext();

	textEditValue_ = *value_;
	LinearLayout *lin = parent->Add(new LinearLayout(ORIENT_HORIZONTAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));
	edit_ = new TextEdit(textEditValue_, Title(), placeholder_, new LinearLayoutParams(1.0f, Gravity::G_VCENTER, Margins(8)));
	edit_->SetMaxLen(maxLen_);
	edit_->SetTextColor(dc.GetTheme().popupStyle.fgColor);
	edit_->SetPasswordMasking(passwordMasking_);
	lin->Add(edit_);

	parent->Add(new Spacer(8.0f));

	keyboard_ = parent->Add(CreateSoftKeyboard(edit_, &kbState_));
	if (System_GetPropertyBool(SYSPROP_HAS_KEYBOARD)) {
		keyboard_->SetVisibility(V_GONE);
		lin->Add(new Spacer(5.0f));
		showKeyboardChoice_ = lin->Add(new Choice(ImageID("I_KEYBOARD"), new LinearLayoutParams(WRAP_CONTENT, WRAP_CONTENT)));
		showKeyboardChoice_->OnClick.Add([this](EventParams &) {
			keyboard_->SetVisibility(V_VISIBLE);
			showKeyboardChoice_->SetEnabled(false);
		});
	}

	UI::SetFocusedView(edit_, FocusFlags::CAUSE_SCREEN_CHANGE);
}

void TextEditPopupScreen::OnCompleted(DialogResult result) {
	if (result == DR_OK) {
		*value_ = StripSpaces(edit_->GetText());
		EventParams e{};
		e.v = edit_;
		e.s = *value_;
		OnChange.Trigger(e);
	}
}

void AbstractChoiceWithValueDisplay::GetContentDimensionsBySpec(const UIContext &dc, MeasureSpec horiz, MeasureSpec vert, float &w, float &h) const {
	bool shadow;
	const std::string valueText = DisplayedValueText(&shadow);
	int paddingX = 12;
	// Assume we want at least 20% of the size for the label, at a minimum. Same as in Draw.
	float availWidth = (horiz.size - paddingX * 2) * (ShowsTitle() ? 0.8f : 1.0f);
	if (availWidth < 0) {
		availWidth = 65535.0f;
	}
	float scale = CalculateValueScale(dc, valueText, availWidth);

	float valueW, valueH;
	dc.MeasureTextRect(dc.GetTheme().uiFont, scale, scale, valueText, availWidth, &valueW, &valueH, ALIGN_RIGHT | ALIGN_VCENTER | FLAG_WRAP_TEXT);

	// Leave the label the room Draw will, rather than going by textPadding_, which only Draw sets and so
	// is stale (or still zero) for a choice that hasn't been drawn at this width yet, like one scrolled out of view.
	Padding textPadding = textPadding_;
	if (ShowsTitle()) {
		textPadding.right = valueW + paddingX;
	}
	valueW += paddingX;
	MeasureWithTextPadding(dc, horiz, textPadding, w, h);

	w += valueW;
	// Fill out anyway if there's space.
	if (horiz.type == AT_MOST && w < horiz.size) {
		w = horiz.size;
	}
	h = std::max(h, valueH);
}

void AbstractChoiceWithValueDisplay::Draw(UIContext &dc) {
	Style style = dc.GetTheme().itemStyle;
	if (HasFocus()) {
		style = dc.GetTheme().itemFocusedStyle;
	}
	if (down_) {
		style = dc.GetTheme().itemDownStyle;
	}
	if (!IsEnabled()) {
		style = dc.GetTheme().itemDisabledStyle;
	}
	int paddingX = 12;

	bool shadow;
	const std::string valueText = DisplayedValueText(&shadow);

	// If there is a label, assume we want at least 20% of the size for it, at a minimum.
	u32 color = style.fgColor;
	if (shadow) {
		color = alphaMul(color, 0.4f);
	}

	if (ShowsTitle()) {
		float availWidth = (bounds_.w - paddingX * 2) * 0.8f;
		float scale = CalculateValueScale(dc, valueText, availWidth);

		float w, h;
		dc.MeasureTextRect(dc.GetTheme().uiFont, scale, scale, valueText, availWidth, &w, &h, ALIGN_RIGHT | ALIGN_VCENTER | FLAG_WRAP_TEXT);
		textPadding_.right = w + paddingX;

		Choice::Draw(dc);
		const Bounds bounds = ContentBounds();
		int imagePadding = 0;
		if (rightIconImage_.isValid()) {
			imagePadding = bounds.h;
		}
		dc.SetFontScale(scale, scale);
		Bounds valueBounds(bounds.x2() - textPadding_.right - imagePadding, bounds.y, w, bounds.h);
		dc.DrawTextRect(dc.GetTheme().uiFont, valueText, valueBounds,color, ALIGN_RIGHT | ALIGN_VCENTER | FLAG_WRAP_TEXT);
		dc.SetFontScale(1.0f, 1.0f);
	} else {
		Choice::Draw(dc);
		const Bounds bounds = ContentBounds();

		if (iconOnly_) {
			// In this case we only display the image of the choice. Useful for small buttons spawning a popup.
			dc.Draw()->DrawImageRotated(ValueImage(), bounds.centerX(), bounds.centerY(), imgScale_, imgRot_, style.fgColor, imgFlipH_);
			return;
		}

		// Scaled for the width it's drawn in, as measured.
		const Bounds valueBounds = bounds.Expand(-paddingX, 0.0f);
		float scale = CalculateValueScale(dc, valueText, valueBounds.w);
		dc.SetFontScale(scale, scale);
		dc.DrawTextRect(dc.GetTheme().uiFont, valueText, valueBounds, color, ALIGN_LEFT | ALIGN_VCENTER | FLAG_WRAP_TEXT);
		dc.SetFontScale(1.0f, 1.0f);
	}
}

std::string AbstractChoiceWithValueDisplay::DisplayedValueText(bool *shadow) const {
	std::string valueText = ValueText(shadow);
	if (passwordMasking_) {
		// Replace all characters with stars.
		memset(&valueText[0], '*', valueText.size());
	}
	return valueText;
}

std::string AbstractChoiceWithValueDisplay::DescribeValue() const {
	bool shadow;
	return DisplayedValueText(&shadow);
}

float AbstractChoiceWithValueDisplay::CalculateValueScale(const UIContext &dc, std::string_view valueText, float availWidth) const {
	float actualWidth, actualHeight;
	dc.MeasureTextRect(dc.GetTheme().uiFont, 1.0f, 1.0f, valueText, availWidth, &actualWidth, &actualHeight);
	if (actualWidth > availWidth) {
		return std::max(0.8f, availWidth / actualWidth);
	}
	return 1.0f;
}

std::string ChoiceWithValueDisplay::ValueText(bool *shadow) const {
	*shadow = false;
	auto category = GetI18NCategory(category_);
	std::ostringstream valueText;
	if (translateCallback_ && sValue_) {
		valueText << translateCallback_(sValue_->c_str());
	} else if (sValue_ != nullptr) {
		if (category)
			valueText << category->T(*sValue_);
		else
			valueText << *sValue_;
	} else if (iValue_ != nullptr) {
		valueText << *iValue_;
	}
	return valueText.str();
}

FileChooserChoice::FileChooserChoice(RequesterToken token, std::string *value, std::string_view text, BrowseFileType fileType, LayoutParams *layoutParams)
	: AbstractChoiceWithValueDisplay(text, layoutParams), value_(value) {
	OnClick.Add([=](UI::EventParams &) {
		System_BrowseForFile(token, text_, fileType, [=](std::string_view returnValue, int) {
			if (*value_ != returnValue) {
				*value = returnValue;
				UI::EventParams e{};
				e.s = *value;
				OnChange.Trigger(e);
			}
		});
	});
}

std::string FileChooserChoice::ValueText(bool *shadow) const {
	*shadow = false;
	if (value_->empty()) {
		auto di = GetI18NCategory(I18NCat::DIALOG);
		return std::string(di->T("Default"));
	}
	Path path(*value_);
	return path.GetFilename();
}

FolderChooserChoice::FolderChooserChoice(RequesterToken token, std::string *value, std::string_view text, LayoutParams *layoutParams)
	: AbstractChoiceWithValueDisplay(text, layoutParams), value_(value), token_(token) {
	OnClick.Add([=](UI::EventParams &) {
		System_BrowseForFolder(token_, text_, Path(*value), [=](std::string_view returnValue, int) {
			if (*value_ != returnValue) {
				*value = returnValue;
				UI::EventParams e{};
				e.s = *value;
				OnChange.Trigger(e);
			}
		});
	});
}

std::string FolderChooserChoice::ValueText(bool *shadow) const {
	*shadow = false;
	if (value_->empty()) {
		auto di = GetI18NCategory(I18NCat::DIALOG);
		return std::string(di->T("Default"));
	}
	Path path(*value_);
	return path.ToVisualString();
}

}  // namespace
