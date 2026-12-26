#include <algorithm>
#include <cmath>
#include <mutex>

#include "Common/Input/InputState.h"
#include "Common/Input/KeyCodes.h"
#include "Common/Render/DrawBuffer.h"
#include "Common/Render/TextureAtlas.h"
#include "Common/Data/Encoding/Utf8.h"
#include "Common/Data/Text/I18n.h"
#include "Common/UI/UI.h"
#include "Common/UI/View.h"
#include "Common/UI/ViewGroup.h"
#include "Common/UI/Context.h"
#include "Common/UI/Tween.h"
#include "Common/UI/Root.h"
#include "Common/GPU/thin3d.h"
#include "Common/System/Request.h"
#include "Common/System/System.h"
#include "Common/TimeUtil.h"
#include "Common/StringUtils.h"
#include "Common/Log.h"

namespace UI {

static constexpr float MIN_TEXT_SCALE = 0.8f;
static constexpr float MAX_ITEM_SIZE = 65535.0f;

void MeasureBySpec(Size sz, float contentDim, MeasureSpec spec, float *measured) {
	if (sz == WRAP_CONTENT) {
		if (spec.type == UNSPECIFIED)
			*measured = contentDim;
		else if (spec.type == AT_MOST)
			*measured = contentDim < spec.size ? contentDim : spec.size;
		else if (spec.type == EXACTLY)
			*measured = spec.size;
	} else if (sz == FILL_PARENT) {
		// UNSPECIFIED may have a minimum size of the parent.  Let's use it to fill.
		if (spec.type == UNSPECIFIED)
			*measured = std::max(spec.size, contentDim);
		else
			*measured = spec.size;
	} else if (spec.type == EXACTLY || (spec.type == AT_MOST && sz > spec.size)) {
		*measured = spec.size;
	} else {
		*measured = sz;
	}
}

void ApplyBoundBySpec(float &bound, MeasureSpec spec) {
	switch (spec.type) {
	case AT_MOST:
		bound = bound < spec.size ? bound : spec.size;
		break;
	case EXACTLY:
		bound = spec.size;
		break;
	case UNSPECIFIED:
		break;
	}
}

void ApplyBoundsBySpec(Bounds &bounds, MeasureSpec horiz, MeasureSpec vert) {
	ApplyBoundBySpec(bounds.w, horiz);
	ApplyBoundBySpec(bounds.h, vert);
}

void Event::Add(std::function<void(EventParams&)> func) {
	_dbg_assert_(!func_);
	func_ = func;
}

void Event::Trigger(EventParams &e) {
	if (!func_) {
		return;
	}
	EventTriggered(this, e);
}

void Event::Dispatch(EventParams &e) {
	if (func_)
		func_(e);
}

Event::~Event() {
	RemoveQueuedEventsByEvent(this);
}

View::~View() {
	if (HasFocus()) {
		// The view with focus was destroyed.
		SetFocusedView(nullptr, FocusFlags::CAUSE_VIEW_REMOVED);
	}
	RemoveQueuedEventsByView(this);

	// Could use unique_ptr, but then we have to include tween everywhere.
	for (UI::Tween *tween : tweens_)
		delete tween;
}

void View::Update() {
	for (size_t i = 0; i < tweens_.size(); ++i) {
		Tween *tween = tweens_[i];
		if (!tween->Finished()) {
			tween->Apply(this);
		} else if (!tween->Persists()) {
			tweens_.erase(tweens_.begin() + i);
			i--;
			delete tween;
		}
	}
}

void View::Measure(const UIContext &dc, MeasureSpec horiz, MeasureSpec vert) {
	float contentW = 0.0f, contentH = 0.0f;
	GetContentDimensionsBySpec(dc, horiz, vert, contentW, contentH);
	MeasureBySpec(layoutParams_->width, contentW, horiz, &measuredWidth_);
	MeasureBySpec(layoutParams_->height, contentH, vert, &measuredHeight_);
}

void View::GetContentDimensions(const UIContext &dc, float &w, float &h) const {
	// Default values
	w = 10.0f;
	h = 10.0f;
}

void View::GetContentDimensionsBySpec(const UIContext &dc, MeasureSpec horiz, MeasureSpec vert, float &w, float &h) const {
	GetContentDimensions(dc, w, h);
}

void View::Query(float x, float y, std::vector<View *> &list) {
	if (bounds_.Contains(x, y)) {
		list.push_back(this);
	}
}

std::string View::DescribeLog() const {
	return StringFromFormat("%0.1f,%0.1f %0.1fx%0.1f", bounds_.x, bounds_.y, bounds_.w, bounds_.h);
}

void View::PersistData(PersistStatus status, std::string anonId, PersistMap &storage) {
	// Remember if this view was a focused view.
	std::string tag = Tag();
	if (tag.empty()) {
		tag = anonId;
	}

	const std::string focusedKey = "ViewFocused::" + tag;
	switch (status) {
	case UI::PERSIST_SAVE:
		if (HasFocus()) {
			storage[focusedKey].resize(1);
		}
		break;
	case UI::PERSIST_RESTORE:
		if (storage.find(focusedKey) != storage.end()) {
			SetFocus(UI::FocusFlags::CAUSE_RESTORE);
		}
		break;
	}

	for (int i = 0; i < (int)tweens_.size(); ++i) {
		tweens_[i]->PersistData(status, tag + "/" + StringFromInt(i), storage);
	}
}

Point2D View::GetFocusPosition(FocusMove dir) const {
	// The +2/-2 is some extra fudge factor to cover for views sitting right next to each other.
	// Distance zero yields strange results otherwise.
	switch (dir) {
	case FocusMove::LEFT: return Point2D(bounds_.x + 2, bounds_.centerY());
	case FocusMove::RIGHT: return Point2D(bounds_.x2() - 2, bounds_.centerY());
	case FocusMove::UP: return Point2D(bounds_.centerX(), bounds_.y + 2);
	case FocusMove::DOWN: return Point2D(bounds_.centerX(), bounds_.y2() - 2);

	default:
		return bounds_.Center();
	}
}

Point2D CollapsibleHeader::GetFocusPosition(FocusMove dir) const {
	// Bias the focus position to the left.
	switch (dir) {
	case FocusMove::UP: return Point2D(bounds_.x + 50, bounds_.y + 2);
	case FocusMove::DOWN: return Point2D(bounds_.x + 50, bounds_.y2() - 2);
	default:
		return View::GetFocusPosition(dir);
	}
}

bool View::SetFocus(FocusFlags cause) {
	if (IsFocusMovementEnabled()) {
		if (CanBeFocused()) {
			SetFocusedView(this, cause);
			return true;
		}
	}
	return false;
}

Clickable::Clickable(LayoutParams *layoutParams)
	: View(layoutParams) {
	// We set the colors later once we have a UIContext.
	bgColor_ = AddTween(new CallbackColorTween(0.1f));
	bgColor_->Persist();
}

void View::DrawFocusOutline(UIContext &dc, float radius) const {
	dc.Draw()->DrawRoundRect(bounds_, radius, dc.GetTheme().itemFocusedStyle.background.color, RoundRectStyle::OutlineThin, roundCorners_);
}

void Clickable::DrawBG(UIContext &dc, const Style &style, float radius) {
	if (style.background.type == DRAW_SOLID_COLOR) {
		if (time_now_d() - bgColorLast_ >= 0.25f) {
			bgColor_->Reset(style.background.color);
		} else if (bgColor_->CurrentValue() != style.background.color) {
			bgColor_->Divert(style.background.color, down_ ? 0.05f : 0.1f);
		}
		bgColorLast_ = time_now_d();
		dc.FillRoundRect(Drawable(bgColor_->CurrentValue()), bounds_, radius, roundCorners_);
	} else {
		dc.FillRoundRect(style.background, bounds_, radius, roundCorners_);
	}
	if (highlighted_) {
		dc.Draw()->DrawRoundRect(bounds_, radius, 0xFFFFFFFF, RoundRectStyle::OutlineThin, roundCorners_);
	}
	// Disabled items can be focused (to read them), but keep their disabled background.
	if (HasFocus() && !IsEnabled()) {
		DrawFocusOutline(dc, radius);
	}
}

void Clickable::ClickInternal() {
	UI::EventParams e{};
	e.v = this;
	if (hasAutoResult_) {
		e.bubbleResult = autoResult_;
	}
	OnClick.Trigger(e);
};

void Clickable::FocusChanged(FocusFlags focusFlags) {
	if (focusFlags & FocusFlags::LOST_FOCUS) {
		down_ = false;
		dragging_ = false;
	}
}

bool Clickable::Touch(const TouchInput &input) {
	bool contains = bounds_.Contains(input.x, input.y);

	if (!IsEnabled()) {
		dragging_ = false;
		down_ = false;
		// A tap on a disabled item doesn't click it, but the app gets to say why it's disabled.
		if ((input.flags & TouchInputFlags::MOUSE) && (input.buttons & 1) == 0) {
			return contains;
		}
		if (input.flags & TouchInputFlags::DOWN) {
			disabledTap_ = contains;
		}
		if (input.flags & TouchInputFlags::UP) {
			if (disabledTap_ && contains && !(input.flags & TouchInputFlags::CANCEL)) {
				NotifyDisabledActivation(this);
			}
			disabledTap_ = false;
		}
		return contains;
	}
	disabledTap_ = false;

	// Ignore buttons other than the left one.
	if ((input.flags & TouchInputFlags::MOUSE) && (input.buttons & 1) == 0) {
		return contains;
	}

	if (input.flags & TouchInputFlags::DOWN) {
		if (bounds_.Contains(input.x, input.y)) {
			if (IsFocusMovementEnabled()) {
				// Can this even happen? Touch cancels focus movement.
				SetFocusedView(this, UI::FocusFlags::CAUSE_OTHER);
			}
			dragging_ = true;
			down_ = true;
		} else {
			down_ = false;
			dragging_ = false;
		}
	} else if (input.flags & TouchInputFlags::MOVE) {
		if (dragging_)
			down_ = bounds_.Contains(input.x, input.y);
	}
	if (input.flags & TouchInputFlags::UP) {
		if ((input.flags & TouchInputFlags::CANCEL) == 0 && dragging_ && bounds_.Contains(input.x, input.y)) {
			ClickInternal();
		}
		down_ = false;
		downCountDown_ = 0;
		dragging_ = false;
	}
	return contains;
}

static bool MatchesKeyDef(const std::vector<InputMapping> &defs, const KeyInput &key) {
	// In addition to the actual search, we need to do another search where we replace the device ID with "ANY".
	return
		std::find(defs.begin(), defs.end(), InputMapping(key.deviceId, key.keyCode)) != defs.end() ||
		std::find(defs.begin(), defs.end(), InputMapping(DEVICE_ID_ANY, key.keyCode)) != defs.end();
}

// TODO: O/X confirm preference for xperia play?

bool IsDPadKey(const KeyInput &key) {
	if (dpadKeys.empty()) {
		return key.keyCode >= NKCODE_DPAD_UP && key.keyCode <= NKCODE_DPAD_RIGHT;
	} else {
		return MatchesKeyDef(dpadKeys, key);
	}
}

bool IsAcceptKey(const KeyInput &key) {
	_dbg_assert_(!confirmKeys.empty());
	return MatchesKeyDef(confirmKeys, key);
}

bool IsEscapeKey(const KeyInput &key) {
	_dbg_assert_(!cancelKeys.empty());
	return MatchesKeyDef(cancelKeys, key);
}

// Corresponds to Triangle
bool IsInfoKey(const KeyInput &key) {
	_dbg_assert_(!infoKeys.empty());
	return MatchesKeyDef(infoKeys, key);
}

bool IsTabLeftKey(const KeyInput &key) {
	_dbg_assert_(!tabLeftKeys.empty());
	return MatchesKeyDef(tabLeftKeys, key);
}

bool IsTabRightKey(const KeyInput &key) {
	_dbg_assert_(!tabRightKeys.empty());
	return MatchesKeyDef(tabRightKeys, key);
}

bool Clickable::Key(const KeyInput &key) {
	if (!HasFocus() && key.deviceId != DEVICE_ID_MOUSE) {
		down_ = false;
		return false;
	}
	// TODO: Replace most of Update with this.

	bool ret = false;
	if (key.flags & KeyInputFlags::DOWN) {
		if (IsAcceptKey(key)) {
			down_ = true;
			ret = true;
		}
	}
	if (key.flags & KeyInputFlags::UP) {
		if (IsAcceptKey(key)) {
			if (down_) {
				ClickInternal();
				down_ = false;
				ret = true;
			}
		} else if (down_ && IsEscapeKey(key)) {
			down_ = false;
		}
	}
	return ret;
}

bool StickyChoice::Touch(const TouchInput &touch) {
	bool contains = bounds_.Contains(touch.x, touch.y);
	if (!IsEnabled()) {
		down_ = false;
		return contains;
	}

	// Ignore buttons other than the left one.
	if ((touch.flags & TouchInputFlags::MOUSE) && (touch.buttons & 1) == 0) {
		return contains;
	}

	if (touch.flags & TouchInputFlags::DOWN) {
		if (contains) {
			dragging_ = true;
		}
	}
	if (touch.flags & TouchInputFlags::UP) {
		if (dragging_ && contains && !(touch.flags & TouchInputFlags::CANCEL)) {
			if (IsFocusMovementEnabled()) {
				// Can this even happen? Touch cancels focus movement.
				SetFocusedView(this, UI::FocusFlags::CAUSE_OTHER);
			}
			ClickInternal();
			dragging_ = false;
			down_ = true;
			return true;
		}
		dragging_ = false;
	}
	return false;
}

bool StickyChoice::Key(const KeyInput &key) {
	if (!HasFocus()) {
		return false;
	}

	// TODO: Replace most of Update with this.
	if (key.flags & KeyInputFlags::DOWN) {
		if (IsAcceptKey(key)) {
			down_ = true;
			// Choice::ClickInternal plays the sound.
			ClickInternal();
			return true;
		}
	}
	return false;
}

void StickyChoice::FocusChanged(FocusFlags focusFlags) {
	// Override Clickable's FocusChanged to do nothing.
}

Item::Item(LayoutParams *layoutParams) : InertView(layoutParams) {
	if (!layoutParams) {
		layoutParams_->width = FILL_PARENT;
		layoutParams_->height = WRAP_CONTENT;
	}
}

void Item::GetContentDimensions(const UIContext &dc, float &w, float &h) const {
	w = 0.0f;
	h = 0.0f;
}

void ClickableItem::GetContentDimensions(const UIContext &dc, float &w, float &h) const {
	w = 0.0f;
	h = ITEM_HEIGHT;
}

ClickableItem::ClickableItem(LayoutParams *layoutParams) : Clickable(layoutParams) {
	if (!layoutParams) {
		// The default LayoutParams assigned by View::View defaults to WRAP_CONTENT/WRAP_CONTENT.
		if (layoutParams_->width == WRAP_CONTENT)
			layoutParams_->width = FILL_PARENT;
	}
}

void ClickableItem::Draw(UIContext &dc) {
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

	DrawBG(dc, style, dc.GetTheme().choiceRoundRadius);
}

static constexpr float HINT_PADDING_X = 12.0f;
static constexpr float HINT_PADDING_BOTTOM = 8.0f;
// How far the hint is pulled up into the bottom padding of the item's title row,
// tightening the space between the title and the hint.
static constexpr float HINT_TITLE_OVERLAP = 8.0f;

void ClickableItem::Measure(const UIContext &dc, MeasureSpec horiz, MeasureSpec vert) {
	Clickable::Measure(dc, horiz, vert);
	hintHeight_ = 0.0f;
	if (hintText_.empty()) {
		return;
	}
	float availWidth = measuredWidth_ - HintIndent() - HINT_PADDING_X;
	if (availWidth <= 0.0f) {
		availWidth = MAX_ITEM_SIZE;
	}
	float w, h;
	dc.MeasureTextRect(dc.GetTheme().uiFontTiny, 1.0f, 1.0f, hintText_, availWidth, &w, &h, FLAG_WRAP_TEXT);
	hintHeight_ = h + HINT_PADDING_BOTTOM - HINT_TITLE_OVERLAP;
	measuredHeight_ += hintHeight_;
}

void ClickableItem::DrawHint(UIContext &dc, const Style &style) const {
	if (hintText_.empty()) {
		return;
	}
	dc.SetFontScale(1.0f, 1.0f);
	const float textHeight = hintHeight_ - HINT_PADDING_BOTTOM + HINT_TITLE_OVERLAP;
	const float indent = HintIndent();
	Bounds hintBounds(bounds_.x + indent, bounds_.y2() - HINT_PADDING_BOTTOM - textHeight, bounds_.w - indent - HINT_PADDING_X, textHeight);
	dc.DrawTextRect(dc.GetTheme().uiFontTiny, hintText_, hintBounds, style.fgColor, ALIGN_TOPLEFT | FLAG_WRAP_TEXT);
}

float ClickableItem::HintIndent() const {
	return HINT_PADDING_X;
}

void Choice::ClickInternal() {
	ClickableItem::ClickInternal();
	UI::PlayUISound(UI::UISound::CONFIRM);
}

void Choice::GetContentDimensionsBySpec(const UIContext &dc, MeasureSpec horiz, MeasureSpec vert, float &w, float &h) const {
	MeasureWithTextPadding(dc, horiz, textPadding_, w, h);
}

// The text's left and right padding, the same in measuring and drawing so the text wraps the same.
void Choice::GetTextPadding(const UIContext &dc, float *left, float *right) const {
	// An image goes in a square slot on the left. It's ITEM_HEIGHT wide, rather than as wide as the
	// choice is tall, since the height isn't known yet when measuring.
	*left = image_.isValid() ? ITEM_HEIGHT : 12.0f;
	*right = 12.0f;
	if (rightIconImage_.isValid()) {
		float imgW, imgH;
		dc.Draw()->GetAtlas()->measureImage(rightIconImage_, &imgW, &imgH);
		*right = std::max(ITEM_HEIGHT, imgW);
	}
}

void Choice::MeasureWithTextPadding(const UIContext &dc, MeasureSpec horiz, const Padding &textPadding, float &w, float &h) const {
	float totalW = 0.0f;
	float totalH = 0.0f;
	if (!text_.empty() && !hideTitle_) {
		float paddingLeft, paddingRight;
		GetTextPadding(dc, &paddingLeft, &paddingRight);

		float availWidth = horiz.size - paddingLeft - paddingRight - textPadding.horiz();
		if (availWidth < 0.0f) {
			// Let it have as much space as it needs.
			availWidth = MAX_ITEM_SIZE;
		}
		if (horiz.type != EXACTLY && layoutParams_->width > 0.0f && availWidth > layoutParams_->width)
			availWidth = layoutParams_->width;
		float scale = dc.CalculateTextScale(dc.GetTheme().uiFont, text_, availWidth);
		float textW = 0.0f, textH = 0.0f;
		dc.MeasureTextRect(dc.GetTheme().uiFont, scale, scale, text_, availWidth, &textW, &textH, FLAG_WRAP_TEXT);
		textW += 4;  // We need a small fudge factor here, not sure why yet.
		totalH = std::max(totalH, textH);
		// The 24 added below covers 12 of padding on each side, so only add what the image slot takes beyond that.
		totalW += textW + paddingLeft - 12.0f;
	} else {
		if (image_.isValid()) {
			dc.Draw()->GetAtlas()->measureImage(image_, &w, &h);
			totalW = w * imgScale_ + 6;
			totalH = h * imgScale_;
		}
	}

	w = totalW + (text_.empty() ? 16 : 24);
	h = totalH + 16;
	h = std::max(h, ITEM_HEIGHT);
}

void Choice::Draw(UIContext &dc) {
	Style style = dc.GetTheme().itemStyle;
	if (HasFocus()) style = dc.GetTheme().itemFocusedStyle;
	if (down_) style = dc.GetTheme().itemDownStyle;
	if (!IsEnabled()) style = dc.GetTheme().itemDisabledStyle;

	DrawBG(dc, style, dc.GetTheme().choiceRoundRadius);

	const Bounds bounds = ContentBounds();

	if (image_.isValid() && text_.empty()) {
		dc.Draw()->DrawImageRotated(image_, bounds.centerX(), bounds.centerY(), imgScale_, imgRot_, style.fgColor, imgFlipH_);
		if (shine_) {
			Bounds b = Bounds::FromCenter(bounds.centerX(), bounds.centerY(), bounds.h * 0.4f);
			DrawIconShine(dc, b.Inset(5.0f, 5.0f), 0.65f, false);
		}
	} else if (!text_.empty() && !hideTitle_) {
		float paddingLeft, paddingRight;
		GetTextPadding(dc, &paddingLeft, &paddingRight);

		if (image_.isValid()) {
			// TODO: Use scale rotation and flip here as well (DrawImageRotated is always ALIGN_CENTER for now)
			dc.Draw()->DrawImage(image_, bounds.x + paddingLeft * 0.5f, bounds.centerY(), 1.0f, style.fgColor, ALIGN_CENTER);
		}

		float availWidth = bounds.w - (paddingLeft + paddingRight + textPadding_.horiz());
		Bounds textBounds(bounds.x + paddingLeft + textPadding_.left, bounds.y, availWidth, bounds.h);

		if (centered_) {
			// Centered in the same space it was measured in.
			dc.DrawTextRectSqueeze(dc.GetTheme().uiFont, text_, textBounds, style.fgColor, ALIGN_CENTER | FLAG_WRAP_TEXT | drawTextFlags_);
		} else {
			if (rightIconImage_.isValid()) {
				uint32_t col = rightIconKeepColor_ ? 0xffffffff : style.fgColor; // Don't apply theme to gold icon

				float iconX = bounds.x2() - paddingRight + ITEM_HEIGHT * 0.5f;

				if (shine_) {
					Bounds b = Bounds::FromCenter(iconX, bounds.centerY(), bounds.h * 0.4f);
					DrawIconShine(dc, b.Inset(5.0f, 5.0f), 0.65f, false);
				}
				dc.Draw()->DrawImageRotated(rightIconImage_, iconX, bounds.centerY(), rightIconScale_, rightIconRot_, col, rightIconFlipH_);
			}
			dc.DrawTextRectSqueeze(dc.GetTheme().uiFont, text_, textBounds, style.fgColor, ALIGN_VCENTER | FLAG_WRAP_TEXT | drawTextFlags_);
		}
		dc.SetFontScale(1.0f, 1.0f);
	}

	DrawHint(dc, style);

	if (selected_) {
		dc.Draw()->DrawImage(ImageID("I_CHECKMARK"), bounds.x2() - 30, bounds.centerY(), 1.0f, style.fgColor, ALIGN_CENTER);
	}
}

// For choices and buttons that only have an icon.
static std::string_view DescribeIcon(ImageID image) {
	static const struct { ImageID image; std::string_view text; } icons[] = {
		{ImageID("I_CHEVRON_LEFT"), "Back"},
		{ImageID("I_CROSS"), "Dismiss"},
		{ImageID("I_EDIT_TEXT"), "Edit"},
		{ImageID("I_FILE_COPY"), "Copy to clipboard"},
		{ImageID("I_GEAR"), "Settings"},
		{ImageID("I_GRID"), "Grid"},
		{ImageID("I_INFO"), "More info"},
		{ImageID("I_ARROW_LEFT"), "Left"},
		{ImageID("I_ARROW_RIGHT"), "Right"},
		{ImageID("I_FOLDER_OPEN"), "Browse"},
		{ImageID("I_KEYBOARD"), "Keyboard"},
		{ImageID("I_LINK_OUT_QUESTION"), "Help"},
		{ImageID("I_MINUS"), "Decrease"},
		{ImageID("I_ROTATE_LEFT"), "Refresh"},
		{ImageID("I_THREE_DOTS"), "More"},
		{ImageID("I_MOVE"), "Move"},
		{ImageID("I_PLUS"), "Add"},
		{ImageID("I_RESIZE"), "Resize"},
		{ImageID("I_SEARCH"), "Search"},
		{ImageID("I_TRASHCAN"), "Delete"},
	};
	for (const auto &icon : icons) {
		if (image == icon.image) {
			return GetI18NCategory(I18NCat::DIALOG)->T(icon.text);
		}
	}
	return "";
}

std::string Choice::DescribeText() const {
	auto u = GetI18NCategory(I18NCat::UI_ELEMENTS);
	return ApplySafeSubstitutions(u->T("%1 choice"), text_.empty() ? DescribeIcon(image_) : text_);
}

std::string Choice::DescribeValue() const {
	if (!selected_) {
		return "";
	}
	return std::string(GetI18NCategory(I18NCat::UI_ELEMENTS)->T("Selected"));
}

InfoItem::InfoItem(std::string_view text, std::string_view rightText, LayoutParams *layoutParams)
	: Item(layoutParams), text_(text), rightText_(rightText) {
	// We set the colors later once we have a UIContext.
}

InfoItem::InfoItem(std::string_view text, int rightValue, LayoutParams *layoutParams)
	: InfoItem(text, std::to_string(rightValue), layoutParams) {}

void InfoItem::GetContentDimensionsBySpec(const UIContext &dc, MeasureSpec horiz, MeasureSpec vert, float &w, float &h) const {
	float w1, h1, w2, h2;

	if (rightText_.empty()) {
		// There's only one text, and that should wrap. Draw wraps it to any width we get, exact ones too.
		if (horiz.type != MeasureSpecType::UNSPECIFIED) {
			float availableWidth = horiz.size - 24;
			dc.MeasureTextRect(dc.GetTheme().uiFont, 1.0f, 1.0f, text_, availableWidth, &w, &h, FLAG_WRAP_TEXT);
		} else {
			dc.MeasureText(dc.GetTheme().uiFont, 1.0f, 1.0f, text_, &w, &h, 0);
		}
		h += 24;
		return;
	}

	dc.MeasureText(dc.GetTheme().uiFont, 1.0f, 1.0f, text_, &w1, &h1, 0);

	if (horiz.type != MeasureSpecType::UNSPECIFIED) {
		float availableWidth = horiz.size - w1 - 24;
		dc.MeasureTextRect(dc.GetTheme().uiFont, 1.0f, 1.0f, rightText_, availableWidth, &w2, &h2, FLAG_WRAP_TEXT);
	} else {
		dc.MeasureText(dc.GetTheme().uiFont, 1.0f, 1.0f, rightText_, &w2, &h2, 0);
	}

	// TODO: Make this more exact.
	w = 24 + w1 + w2;
	h = std::max(std::max(h1, h2), ITEM_HEIGHT);
}

void InfoItem::Draw(UIContext &dc) {
	Item::Draw(dc);

	const UI::Style &style = dc.GetTheme().itemStyle;

	dc.FillRoundRect(style.background, bounds_, dc.GetTheme().choiceRoundRadius, roundCorners_);
	if (HasFocus()) {
		DrawFocusOutline(dc, dc.GetTheme().choiceRoundRadius);
	}

	if (rightText_.empty()) {
		int paddingX = 12;
		Bounds padBounds = bounds_.Expand(-paddingX, 0);
		dc.DrawTextRect(dc.GetTheme().uiFont, text_, padBounds, style.fgColor, ALIGN_VCENTER | FLAG_WRAP_TEXT);
		return;
	}

	int paddingX = 12;
	Bounds padBounds = bounds_.Expand(-paddingX, 0);

	float leftWidth, leftHeight;
	dc.MeasureTextRect(dc.GetTheme().uiFont, 1.0f, 1.0f, text_, padBounds.w, &leftWidth, &leftHeight, ALIGN_VCENTER);

	dc.DrawTextRect(dc.GetTheme().uiFont, text_, padBounds, style.fgColor, ALIGN_VCENTER);

	// The info item should not look too clickable even if it has a background. Make the right side dimmed a little.
	Bounds rightBounds(padBounds.x + leftWidth, padBounds.y, padBounds.w - leftWidth, padBounds.h);
	dc.DrawTextRect(dc.GetTheme().uiFont, rightText_, rightBounds, alphaMul(style.fgColor, 0.75f), ALIGN_VCENTER | ALIGN_RIGHT | FLAG_WRAP_TEXT);
}

std::string InfoItem::DescribeText() const {
	auto u = GetI18NCategory(I18NCat::UI_ELEMENTS);
	return ApplySafeSubstitutions(u->T("%1: %2"), text_, rightText_);
}

ItemHeader::ItemHeader(std::string_view text, LayoutParams *layoutParams)
	: Item(layoutParams), text_(text) {
	layoutParams_->width = FILL_PARENT;
	layoutParams_->height = 44;
}

void ItemHeader::Draw(UIContext &dc) {
	const FontStyle &fontStyle = large_ ? dc.GetTheme().uiFont : dc.GetTheme().uiFontSmall;

	const UI::Style &style = dc.GetTheme().itemStyle;
	dc.FillRoundRect(style.background, bounds_, dc.GetTheme().choiceRoundRadius, roundCorners_);
	dc.DrawText(fontStyle, text_, bounds_.x + 12, bounds_.centerY(), style.fgColor, ALIGN_LEFT | ALIGN_VCENTER);
	dc.Draw()->DrawImageCenterTexel(dc.GetTheme().whiteImage, bounds_.x, bounds_.y2()-2, bounds_.x2(), bounds_.y2(), style.fgColor);
}

void ItemHeader::GetContentDimensionsBySpec(const UIContext &dc, MeasureSpec horiz, MeasureSpec vert, float &w, float &h) const {
	float availWidth = layoutParams_->width;
	if (availWidth < 0) {
		// If there's no size, let's grow as big as we want.
		availWidth = horiz.size == 0 ? MAX_ITEM_SIZE : horiz.size;
	}
	ApplyBoundBySpec(availWidth, horiz);
	dc.MeasureTextRect(dc.GetTheme().uiFontSmall, 1.0f, 1.0f, text_, availWidth, &w, &h, ALIGN_LEFT | ALIGN_VCENTER);
}

std::string ItemHeader::DescribeText() const {
	auto u = GetI18NCategory(I18NCat::UI_ELEMENTS);
	return ApplySafeSubstitutions(u->T("%1 heading"), text_);
}

PopupHeader::PopupHeader(std::string_view text, LayoutParams *layoutParams)
	: Item(layoutParams), text_(text) {
	layoutParams_->width = FILL_PARENT;
	layoutParams_->height = 44;
}

void PopupHeader::GetContentDimensionsBySpec(const UIContext &dc, MeasureSpec horiz, MeasureSpec vert, float &w, float &h) const {
	float availWidth = layoutParams_->width;
	if (availWidth < 0) {
		// If there's no size, let's grow as big as we want.
		availWidth = horiz.size == 0 ? MAX_ITEM_SIZE : horiz.size;
	}
	ApplyBoundBySpec(availWidth, horiz);
	dc.MeasureTextRect(dc.GetTheme().uiFontBig, 1.0f, 1.0f, text_, availWidth, &w, &h, ALIGN_LEFT | ALIGN_VCENTER);
}

void PopupHeader::Draw(UIContext &dc) {
	const float availableWidth = bounds_.w;

	float tw, th;
	dc.MeasureText(dc.GetTheme().uiFontBig, 1.0f, 1.0f, text_, &tw, &th, 0);

	float sineWidth = std::max(0.0f, (tw - availableWidth)) / 2.0f;

	float tx = 0;
	if (availableWidth < tw) {
		float overageRatio = 1.5f * availableWidth * 1.0f / tw;
		tx -= (1.0f + sin(time_now_d() * overageRatio)) * sineWidth;
		Bounds tb = bounds_;
		tb.x = bounds_.x;
		tb.w = bounds_.w;
		dc.PushScissor(tb);
	}

	// Header background
	dc.FillRoundRect(dc.GetTheme().popupTitleStyle.background, bounds_, dc.GetTheme().choiceRoundRadius, roundCorners_);
	// Header title text
	dc.DrawText(dc.GetTheme().uiFontBig, text_, bounds_.x + tx, bounds_.centerY(), dc.GetTheme().popupTitleStyle.fgColor, ALIGN_LEFT | ALIGN_VCENTER);

	// Underline. Skipping it with the new style.
	// dc.Draw()->DrawImageCenterTexel(dc.GetTheme().whiteImage, bounds_.x, bounds_.y2()-2, bounds_.x2(), bounds_.y2(), dc.GetTheme().popupTitleStyle.fgColor);

	if (availableWidth < tw) {
		dc.PopScissor();
	}
}

std::string PopupHeader::DescribeText() const {
	auto u = GetI18NCategory(I18NCat::UI_ELEMENTS);
	return ApplySafeSubstitutions(u->T("%1 heading"), text_);
}

CollapsibleHeader::CollapsibleHeader(bool *toggle, std::string_view text, LayoutParams *layoutParams)
	: CheckBox(toggle, text, "", layoutParams) {
	layoutParams_->width = FILL_PARENT;
	layoutParams_->height = 40;
}

void CollapsibleHeader::Draw(UIContext &dc) {
	Style style = dc.GetTheme().collapsibleHeaderStyle;
	if (HasFocus()) style = dc.GetTheme().itemFocusedStyle;
	if (down_) style = dc.GetTheme().itemDownStyle;
	if (!IsEnabled()) style = dc.GetTheme().itemDisabledStyle;

	DrawBG(dc, style, dc.GetTheme().choiceRoundRadius);

	float xoff = 37.0f;

	dc.DrawText(dc.GetTheme().uiFontSmall, text_, bounds_.x + 6 + xoff, bounds_.centerY(), style.fgColor, ALIGN_LEFT | ALIGN_VCENTER);
	if (underline_) {
		dc.Draw()->DrawImageCenterTexel(dc.GetTheme().whiteImage, bounds_.x, bounds_.y2() - 2, bounds_.x2(), bounds_.y2(), style.fgColor);
	}
	if (hasSubItems_) {
		dc.Draw()->DrawImageRotated(ImageID("I_ARROW"), bounds_.x + 20.0f, bounds_.y + 20.0f, 1.0f, *toggle_ ? -M_PI / 2 : M_PI, style.fgColor);
	}
}

void CollapsibleHeader::GetContentDimensionsBySpec(const UIContext &dc, MeasureSpec horiz, MeasureSpec vert, float &w, float &h) const {
	float availWidth = layoutParams_->width;
	if (availWidth < 0) {
		// If there's no size, let's grow as big as we want.
		availWidth = horiz.size == 0 ? MAX_ITEM_SIZE : horiz.size;
	}
	ApplyBoundBySpec(availWidth, horiz);
	dc.MeasureTextRect(dc.GetTheme().uiFontSmall, 1.0f, 1.0f, text_, availWidth, &w, &h, ALIGN_LEFT | ALIGN_VCENTER);
}

void CollapsibleHeader::GetContentDimensions(const UIContext &dc, float &w, float &h) const {
	View::GetContentDimensions(dc, w, h);
}

void BorderView::Draw(UIContext &dc) {
	Color color = 0xFFFFFFFF;
	if (style_ == BorderStyle::HEADER_FG)
		color = dc.GetTheme().headerStyle.fgColor;
	else if (style_ == BorderStyle::ITEM_DOWN_BG)
		color = dc.GetTheme().itemDownStyle.background.color;

	if (borderFlags_ & BORDER_TOP)
		dc.Draw()->DrawImageCenterTexel(dc.GetTheme().whiteImage, bounds_.x, bounds_.y, bounds_.x2(), bounds_.y + size_, color);
	if (borderFlags_ & BORDER_LEFT)
		dc.Draw()->DrawImageCenterTexel(dc.GetTheme().whiteImage, bounds_.x, bounds_.y, bounds_.x + size_, bounds_.y2(), color);
	if (borderFlags_ & BORDER_BOTTOM)
		dc.Draw()->DrawImageCenterTexel(dc.GetTheme().whiteImage, bounds_.x, bounds_.y2() - size_, bounds_.x2(), bounds_.y2(), color);
	if (borderFlags_ & BORDER_RIGHT)
		dc.Draw()->DrawImageCenterTexel(dc.GetTheme().whiteImage, bounds_.x2() - size_, bounds_.y, bounds_.x2(), bounds_.y2(), color);
}

void BorderView::GetContentDimensionsBySpec(const UIContext &dc, MeasureSpec horiz, MeasureSpec vert, float &w, float &h) const {
	Bounds bounds(0, 0, layoutParams_->width, layoutParams_->height);
	if (bounds.w < 0) {
		// If there's no size, let's grow as big as we want.
		bounds.w = horiz.size == 0 ? MAX_ITEM_SIZE : horiz.size;
	}
	if (bounds.h < 0) {
		bounds.h = vert.size == 0 ? MAX_ITEM_SIZE : vert.size;
	}
	ApplyBoundsBySpec(bounds, horiz, vert);
	// If we have vertical borders, grow to width so they're spaced apart.
	w = (borderFlags_ & BORDER_VERT) != 0 ? bounds.w : 0;
	h = (borderFlags_ & BORDER_HORIZ) != 0 ? bounds.h : 0;
}

void CheckBox::Toggle() {
	if (toggle_) {
		*toggle_ = !(*toggle_);
		UI::PlayUISound(*toggle_ ? UI::UISound::TOGGLE_ON : UI::UISound::TOGGLE_OFF);
	}
}

bool CheckBox::Toggled() const {
	if (toggle_)
		return *toggle_;
	return false;
}

void CheckBox::ClickInternal() {
	Clickable::ClickInternal();
	Toggle();
}

void CheckBox::Draw(UIContext &dc) {
	Style style = dc.GetTheme().itemStyle;
	if (!IsEnabled()) {
		style = dc.GetTheme().itemDisabledStyle;
	}
	// A focused disabled checkbox keeps its disabled look, DrawBG outlines it.
	const bool focused = HasFocus() && IsEnabled();
	ImageID image = Toggled() ? dc.GetTheme().checkOn : dc.GetTheme().checkOff;

	// In image mode, light up instead of showing a checkbox.
	if (imageID_.isValid()) {
		image = imageID_;
		if (Toggled()) {
			if (focused) {
				style = dc.GetTheme().itemDownStyle;
			} else {
				style = dc.GetTheme().itemFocusedStyle;
			}
		} else {
			if (focused) {
				style = dc.GetTheme().itemDownStyle;
			} else {
				style = dc.GetTheme().itemStyle;
			}
		}

		if (down_) {
			style.background.color = lightenColor(style.background.color);
		}

	} else {
		if (focused) {
			style = dc.GetTheme().itemFocusedStyle;
		}
		if (down_) {
			style = dc.GetTheme().itemDownStyle;
		}
	}


	DrawBG(dc, style, dc.GetTheme().choiceRoundRadius);

	float imageW, imageH;
	dc.Draw()->MeasureImage(image, &imageW, &imageH);

	const int paddingX = 12;
	// Padding right of the checkbox image too.
	const float availWidth = bounds_.w - paddingX * 2 - imageW - paddingX;

	const Bounds bounds = ContentBounds();
	if (!text_.empty()) {
		Bounds textBounds(bounds.x + paddingX, bounds.y, availWidth, bounds.h);
		dc.DrawTextRectSqueeze(dc.GetTheme().uiFont, text_, textBounds, style.fgColor, ALIGN_VCENTER | FLAG_WRAP_TEXT);
	}
	dc.Draw()->DrawImage(image, bounds.x2() - paddingX, bounds.centerY(), 1.0f, style.fgColor, ALIGN_RIGHT | ALIGN_VCENTER);
	DrawHint(dc, style);
	dc.SetFontScale(1.0f, 1.0f);
}

std::string CheckBox::DescribeText() const {
	auto u = GetI18NCategory(I18NCat::UI_ELEMENTS);
	std::string text = ApplySafeSubstitutions(u->T("%1 checkbox"), text_);
	if (!smallText_.empty()) {
		text += "\n" + smallText_;
	}
	return text;
}

std::string CheckBox::DescribeValue() const {
	auto di = GetI18NCategory(I18NCat::DIALOG);
	return std::string(Toggled() ? di->T("Enabled") : di->T("Disabled"));
}

void CheckBox::GetContentDimensions(const UIContext &dc, float &w, float &h) const {
	GetContentDimensionsBySpec(dc, MeasureSpec(UNSPECIFIED), MeasureSpec(UNSPECIFIED), w, h);
}

void CheckBox::GetContentDimensionsBySpec(const UIContext &dc, MeasureSpec horiz, MeasureSpec vert, float &w, float &h) const {
	ImageID image = Toggled() ? dc.GetTheme().checkOn : dc.GetTheme().checkOff;
	if (imageID_.isValid()) {
		image = imageID_;
	}

	float imageW, imageH;
	dc.Draw()->MeasureImage(image, &imageW, &imageH);

	const int paddingX = 12;

	if (imageID_.isValid()) {
		w = imageW + paddingX * 2;
		h = std::max(imageH, ITEM_HEIGHT);
		return;
	}

	// The width we'll be laid out, and so drawn, with. Measuring against bounds_ instead used the previous
	// layout's width, which is 0 before the first one.
	float width = layoutParams_->width;
	if (width < 0.0f) {
		width = horiz.type == UNSPECIFIED ? 0.0f : horiz.size;
	} else {
		ApplyBoundBySpec(width, horiz);
	}

	// Padding right of the checkbox image too. Same as in Draw.
	float availWidth = width - paddingX * 2 - imageW - paddingX;
	if (availWidth <= 0.0f) {
		// Let it have as much space as it needs.
		availWidth = MAX_ITEM_SIZE;
	}

	float textW = 0.0f;
	if (!text_.empty()) {
		float scale = dc.CalculateTextScale(dc.GetTheme().uiFont, text_, availWidth);

		float actualHeight;
		dc.MeasureTextRect(dc.GetTheme().uiFont, scale, scale, text_, availWidth, &textW, &actualHeight, ALIGN_VCENTER | FLAG_WRAP_TEXT);
		h = std::max(actualHeight, ITEM_HEIGHT);
	} else {
		h = std::max(imageH, ITEM_HEIGHT);
	}
	w = width > 0.0f ? width : textW + paddingX * 3 + imageW;
}

BitCheckBox::BitCheckBox(uint32_t *bitfield, uint32_t bit, std::string_view text, std::string_view smallText, LayoutParams *layoutParams)
	: CheckBox(nullptr, text, smallText, layoutParams), bitfield_(bitfield), bit_(bit) {
	_dbg_assert_msg_(bit != 0, "bit is a mask, not a bit index");
}

void BitCheckBox::Toggle() {
	if (bitfield_) {
		*bitfield_ = *bitfield_ ^ bit_;
		if (*bitfield_ & bit_) {
			UI::PlayUISound(UI::UISound::TOGGLE_ON);
		} else {
			UI::PlayUISound(UI::UISound::TOGGLE_OFF);
		}
	}
}

bool BitCheckBox::Toggled() const {
	if (bitfield_)
		return (bit_ & *bitfield_) == bit_;
	return false;
}

void Button::GetContentDimensions(const UIContext &dc, float &w, float &h) const {
	ImageID imageId;
	if (imageFunc_) {
		imageId = imageFunc_();
	} else {
		imageId = imageID_;
	}

	if (imageId.isValid()) {
		dc.Draw()->GetAtlas()->measureImage(imageId, &w, &h);
	} else {
		w = 0.0f;
		h = 0.0f;
	}

	if (!text_.empty() && !ignoreText_) {
		float width = 0.0f;
		float height = 0.0f;
		dc.MeasureText(dc.GetTheme().uiFont, 1.0f, 1.0f, text_, &width, &height);

		w += width;
		if (imageId.isValid()) {
			w += paddingW_;
		}
		h = std::max(h, height);
	}

	// Add some internal padding to not look totally ugly
	w += paddingW_;
	h += paddingH_;

	w *= scale_;
	h *= scale_;
}

std::string Button::DescribeText() const {
	auto u = GetI18NCategory(I18NCat::UI_ELEMENTS);
	return ApplySafeSubstitutions(u->T("%1 button"), GetText().empty() ? DescribeIcon(imageID_) : GetText());
}

void Button::ClickInternal() {
	Clickable::ClickInternal();
	UI::PlayUISound(UI::UISound::CONFIRM);
}

void Button::Draw(UIContext &dc) {
	Style style = dc.GetTheme().itemStyle;

	if (HasFocus()) style = dc.GetTheme().itemFocusedStyle;
	if (down_) style = dc.GetTheme().itemDownStyle;
	if (!IsEnabled()) style = dc.GetTheme().itemDisabledStyle;

	// dc.Draw()->DrawImage4Grid(style.image, bounds_.x, bounds_.y, bounds_.x2(), bounds_.y2(), style.bgColor);
	DrawBG(dc, style, dc.GetTheme().choiceRoundRadius * 0.5f);  // Smaller radius since button is smaller than choice.

	float tw, th;
	dc.MeasureText(dc.GetTheme().uiFont, 1.0f, 1.0f, text_, &tw, &th);
	tw *= scale_;
	th *= scale_;

	ImageID imageId;
	if (imageFunc_) {
		imageId = imageFunc_();
	} else {
		imageId = imageID_;
	}

	if (tw > bounds_.w || imageId.isValid()) {
		dc.PushScissor(bounds_);
	}
	dc.SetFontScale(scale_, scale_);
	if (imageId.isValid() && (ignoreText_ || text_.empty())) {
		dc.Draw()->DrawImage(imageId, bounds_.centerX(), bounds_.centerY(), scale_, style.fgColor, ALIGN_CENTER);
	} else if (!text_.empty()) {
		float textX = bounds_.centerX();
		if (imageId.isValid()) {
			const AtlasImage *img = dc.Draw()->GetAtlas()->getImage(imageId);
			if (img) {
				dc.Draw()->DrawImage(imageId, bounds_.centerX() - tw / 2 - 5, bounds_.centerY(), 1.0f, style.fgColor, ALIGN_CENTER);
				textX += img->w / 2.0f;
			}
		}
		dc.DrawText(dc.GetTheme().uiFont, text_, textX, bounds_.centerY(), style.fgColor, ALIGN_CENTER);
	}
	dc.SetFontScale(1.0f, 1.0f);

	if (tw > bounds_.w || imageId.isValid()) {
		dc.PopScissor();
	}
}

void RadioButton::GetContentDimensionsBySpec(const UIContext &dc, MeasureSpec horiz, MeasureSpec vert, float &w, float &h) const {
	// Padding on both sides, and between the radio image and the text.
	const float decorationW = paddingW_ * 3.0f + radioRadius_ * 2.0f;
	float textW = 0.0f, textH = 0.0f;
	if (!text_.empty()) {
		float availWidth = horiz.size - decorationW;
		if (horiz.type == UNSPECIFIED || availWidth <= 0.0f) {
			availWidth = MAX_ITEM_SIZE;
		}
		dc.MeasureTextRect(dc.GetTheme().uiFont, 1.0f, 1.0f, text_, availWidth, &textW, &textH, FLAG_WRAP_TEXT);
	}
	w = textW + decorationW;
	// Same height as a CheckBox, taller if the text wraps.
	h = std::max(std::max(textH + 16.0f, radioRadius_ * 2), ITEM_HEIGHT);
}

void RadioButton::GetContentDimensions(const UIContext &dc, float &w, float &h) const {
	GetContentDimensionsBySpec(dc, MeasureSpec(UNSPECIFIED), MeasureSpec(UNSPECIFIED), w, h);
}

std::string RadioButton::DescribeText() const {
	auto u = GetI18NCategory(I18NCat::UI_ELEMENTS);
	return ApplySafeSubstitutions(u->T("%1 radio button"), text_);
}

std::string RadioButton::DescribeValue() const {
	auto di = GetI18NCategory(I18NCat::DIALOG);
	return std::string(*value_ == thisButtonValue_ ? di->T("Enabled") : "");
}

void RadioButton::ClickInternal() {
	Clickable::ClickInternal();
	UI::PlayUISound(UI::UISound::CONFIRM);
	*value_ = thisButtonValue_;
}

void RadioButton::Draw(UIContext &dc) {
	Style style = dc.GetTheme().itemStyle;

	bool checked = *value_ == thisButtonValue_;

	if (HasFocus()) style = dc.GetTheme().itemFocusedStyle;
	if (down_) style = dc.GetTheme().itemDownStyle;
	if (!IsEnabled()) style = dc.GetTheme().itemDisabledStyle;

	DrawBG(dc, style, dc.GetTheme().choiceRoundRadius);

	const Bounds bounds = ContentBounds();

	const ImageID image(checked ? "I_RADIO_SELECTED" : "I_RADIO_EMPTY");
	dc.Draw()->DrawImage(image, bounds.x + paddingW_ + radioRadius_, bounds.centerY(), 1.0f, style.fgColor, ALIGN_CENTER);

	if (!text_.empty()) {
		const float textX = bounds.x + paddingW_ * 2.0f + radioRadius_ * 2.0f;
		const Bounds textBounds(textX, bounds.y, bounds.x2() - paddingW_ - textX, bounds.h);
		dc.DrawTextRect(dc.GetTheme().uiFont, text_, textBounds, style.fgColor, ALIGN_LEFT | ALIGN_VCENTER | FLAG_WRAP_TEXT);
	}

	DrawHint(dc, style);
}

ImageView::ImageView(ImageID atlasImage, const std::string &text, LayoutParams *layoutParams)
	: InertView(layoutParams), text_(text), atlasImage_(atlasImage) {}

ImageView::ImageView(std::function<ImageID()> func, LayoutParams *layoutParams)
	: InertView(layoutParams), func_(func) {}

void ImageView::GetContentDimensions(const UIContext &dc, float &w, float &h) const {
	ImageID id = func_ ? func_() : atlasImage_;
	dc.Draw()->GetAtlas()->measureImage(id, &w, &h);
	w *= scale_;
	h *= scale_;
	// TODO: involve sizemode
}

void ImageView::Draw(UIContext &dc) {
	ImageID id = func_ ? func_() : atlasImage_;
	const AtlasImage *img = dc.Draw()->GetAtlas()->getImage(id);
	if (img) {
		// TODO: involve sizemode
		float scale = bounds_.w / img->w;
		dc.Draw()->DrawImage(id, bounds_.x, bounds_.y, scale, 0xFFFFFFFF, ALIGN_TOPLEFT);
	}
}

const float bulletOffset = 25;

void SimpleTextView::GetContentDimensions(const UIContext &dc, float &w, float &h) const {
	dc.MeasureText(*ComputeStyle(dc), 1.0f, 1.0f, text_, &w, &h, 0);
}

void SimpleTextView::Draw(UIContext &dc) {
	uint32_t textColor = dc.GetTheme().itemStyle.fgColor;
	dc.DrawText(*ComputeStyle(dc), text_, bounds_.x, bounds_.y, textColor, 0);
}

const FontStyle *SimpleTextView::ComputeStyle(const UIContext &dc) const {
	if (small_) {
		return &dc.GetTheme().uiFontSmall;
	} else if (big_) {
		return &dc.GetTheme().uiFontBig;
	} else {
		return &dc.GetTheme().uiFont;
	}
}

const FontStyle *GetTextStyle(const UIContext &dc, TextSize size) {
	const FontStyle *style = &dc.GetTheme().uiFont;
	switch (size) {
	case TextSize::Tiny:
		style = &dc.GetTheme().uiFontTiny;
		break;
	case TextSize::Small:
		style = &dc.GetTheme().uiFontSmall;
		break;
	case TextSize::Big:
		style = &dc.GetTheme().uiFontBig;
		break;
	default:
		break;
	}
	_dbg_assert_(style->sizePts > 0);
	return style;
}

void TextView::GetContentDimensionsBySpec(const UIContext &dc, MeasureSpec horiz, MeasureSpec vert, float &w, float &h) const {
	float availWidth = layoutParams_->width;
	if (availWidth < 0) {
		// If there's no size, let's grow as big as we want.
		availWidth = horiz.size == 0 ? MAX_ITEM_SIZE : horiz.size;
	}
	ApplyBoundBySpec(availWidth, horiz);
	if (bullet_) {
		availWidth -= bulletOffset;
	}
	availWidth -= pad_.horiz();
	const FontStyle *style = GetTextStyle(dc, textSize_);
	float measuredW;
	float measuredH;
	dc.MeasureTextRect(*style, 1.0f, 1.0f, text_, availWidth, &measuredW, &measuredH, textAlign_);
	w = measuredW;
	h = measuredH + pad_.vert();
	if (bullet_) {
		w += bulletOffset;
	}
}

TextView *TextView::SetWordWrap() {
	textAlign_ = (TextFlags)((u32)textAlign_ | FLAG_WRAP_TEXT); return this;
}

void TextView::Draw(UIContext &dc) {
	uint32_t textColor = hasTextColor_ ? textColor_ : (popupStyle_ ? dc.GetTheme().popupStyle.fgColor : dc.GetTheme().infoStyle.fgColor);
	if (!(textColor & 0xFF000000))
		return;

	bool clip = false;
	if (measuredWidth_ > bounds_.w || measuredHeight_ > bounds_.h)
		clip = true;
	if (bounds_.w < 0 || bounds_.h < 0 || !clip_) {
		// We have a layout but, but try not to screw up rendering.
		// TODO: Fix properly.
		clip = false;
	}
	if (clip) {
		dc.Flush();
		dc.PushScissor(bounds_);
	}
	if (frame_) {
		dc.Draw()->DrawRoundRect(bounds_, dc.GetTheme().choiceRoundRadius, textColor, RoundRectStyle::OutlineThin);
	}
	// In case it's been made focusable.
	if (HasFocus()) {
		DrawFocusOutline(dc, dc.GetTheme().choiceRoundRadius);
	}

	const FontStyle *style = GetTextStyle(dc, textSize_);

	Bounds textBounds = bounds_;

	if (bullet_) {
		float radius = 7.0f;
		dc.Flush();
		dc.BeginNoTex();
		dc.Draw()->FillCircle(textBounds.x + radius, textBounds.centerY(), radius, 20, textColor);
		dc.Flush();
		dc.Begin();
		textBounds.x += bulletOffset;
		textBounds.w -= bulletOffset;
	}

	textBounds = textBounds.Inset(pad_.left, pad_.top, pad_.right, pad_.bottom);

	int textFlags = textAlign_;
	if (shadow_ && !(textAlign_ & FLAG_DYNAMIC_ASCII)) {
		textFlags |= FLAG_DROP_SHADOW;
	} else if (shadow_) {
		// Old-fashioned double-draw shadow.
		uint32_t shadowColor = 0x80000000;
		dc.DrawTextRect(*style, text_, textBounds.Offset(1.0f, 1.0f), shadowColor, textFlags);
	}

	dc.DrawTextRect(*style, text_, textBounds, textColor, textFlags);
	if (clip) {
		dc.PopScissor();
	}
}

bool ClickableTextView::Touch(const TouchInput &input) {
	bool contains = bounds_.Contains(input.x, input.y);

	// Ignore buttons other than the left one.
	if ((input.flags & TouchInputFlags::MOUSE) && (input.buttons & 1) == 0) {
		return contains;
	}

	if (input.flags & TouchInputFlags::DOWN) {
		if (bounds_.Contains(input.x, input.y)) {
			if (IsFocusMovementEnabled()) {
				// Can this even happen? Touch cancels focus movement.
				SetFocusedView(this, UI::FocusFlags::CAUSE_OTHER);
			}
			dragging_ = true;
			down_ = true;
		} else {
			down_ = false;
			dragging_ = false;
		}
	} else if (input.flags & TouchInputFlags::MOVE) {
		if (dragging_)
			down_ = bounds_.Contains(input.x, input.y);
	}
	if (input.flags & TouchInputFlags::UP) {
		if ((input.flags & TouchInputFlags::CANCEL) == 0 && dragging_ && bounds_.Contains(input.x, input.y)) {
			EventParams e{};
			e.v = this;
			OnClick.Trigger(e);
		}
		down_ = false;
		dragging_ = false;
	}
	return contains;
}

bool ClickableTextView::Key(const KeyInput &key) {
	if (!HasFocus() && key.deviceId != DEVICE_ID_MOUSE) {
		down_ = false;
		return false;
	}
	// TODO: Replace most of Update with this.

	bool ret = false;
	if (key.flags & KeyInputFlags::DOWN) {
		if (IsAcceptKey(key)) {
			down_ = true;
			ret = true;
		}
	}
	if (key.flags & KeyInputFlags::UP) {
		if (IsAcceptKey(key)) {
			if (down_) {
				EventParams e{};
				e.v = this;
				OnClick.Trigger(e);
				down_ = false;
				ret = true;
			}
		} else if (down_ && IsEscapeKey(key)) {
			down_ = false;
		}
	}
	return ret;
}

TextEdit::TextEdit(std::string_view text, std::string_view title, std::string_view placeholderText, LayoutParams *layoutParams)
  : View(layoutParams), text_(text), title_(title), undo_(text), placeholderText_(placeholderText),
    textColor_(0xFFFFFFFF), maxLen_(255), padding_(8, 8) {
	caret_ = (int)text_.size();
}

void TextEdit::FocusChanged(FocusFlags focusFlags) {
	if (focusFlags & FocusFlags::GOT_FOCUS) {
		System_NotifyUIEvent(UIEventNotification::TEXT_GOTFOCUS);
	}
	if (focusFlags & FocusFlags::LOST_FOCUS) {
		System_NotifyUIEvent(UIEventNotification::TEXT_LOSTFOCUS);
	}
}

std::string TextEdit::TextToDisplay(int end) const {
	if (!passwordMasking_) {
		return text_.substr(0, end);
	}
	int numChars = 0;
	for (int i = 0; i < end; u8_inc(text_.c_str(), &i)) {
		numChars++;
	}
	return std::string(numChars, '*');
}

void TextEdit::Draw(UIContext &dc) {
	Bounds textBounds = bounds_.Inset(padding_.left, padding_.top, padding_.right, padding_.bottom);


	// TODO: make background themeable?
	dc.FillRoundRect(HasFocus() ? UI::Drawable(0x80000000) : UI::Drawable(0x30000000), bounds_, dc.GetTheme().choiceRoundRadius * 0.5f);
	dc.PushScissor(textBounds);
	Bounds origTextBounds = textBounds;
	uint32_t textColor = popupStyle_ ? dc.GetTheme().popupStyle.fgColor : dc.GetTheme().infoStyle.fgColor;
	float textX = textBounds.x;
	float w, h;

	textBounds.x = textX - scrollPos_;

	const std::string textToDisplay = TextToDisplay((int)text_.size());

	if (text_.empty()) {
		if (placeholderText_.size()) {
			uint32_t c = textColor & 0x50FFFFFF;
			dc.DrawTextRect(dc.GetTheme().uiFont, placeholderText_, origTextBounds, c, ALIGN_CENTER);
		}
	} else {
		dc.DrawTextRect(dc.GetTheme().uiFont, textToDisplay, textBounds, textColor, ALIGN_VCENTER | ALIGN_LEFT | align_);
	}

	// Hack to find the caret position. Might want to find a better way...
	dc.MeasureText(dc.GetTheme().uiFont, 1.0f, 1.0f, TextToDisplay(caret_), &w, &h, ALIGN_VCENTER | ALIGN_LEFT | align_);
	float caretX = w - scrollPos_;
	if (caretX > origTextBounds.w) {
		scrollPos_ += caretX - origTextBounds.w;
	}
	if (caretX < 0) {
		scrollPos_ += caretX;
	}
	caretX += textX;
	dc.FillRect(UI::Drawable(textColor), Bounds(caretX - 1, origTextBounds.y, 3, origTextBounds.h));

	if (selectAtX_ >= 0) {
		caret_ = -1;
		for (int i = 0; i <= text_.size(); ) {
			dc.MeasureText(dc.GetTheme().uiFont, 1.0f, 1.0f, TextToDisplay(i), &w, &h, ALIGN_VCENTER | ALIGN_LEFT | align_);
			float charX = w - scrollPos_;
			if (charX >= selectAtX_ - 3) {
				caret_ = i;
				break;
			}
			if (i >= text_.size()) {
				break;
			}
			u8_inc(text_.c_str(), &i);
		}
		if (caret_ == -1) {
			caret_ = (int)text_.size();
		}
		selectAtX_ = -1;
	}
	if (caret_ < 0 || caret_ > text_.size()) {
		ERROR_LOG(Log::UI, "Caret position out of bounds: %d (text length %d)", caret_, (int)text_.size());
		caret_ = (int)text_.size();
	}

	dc.PopScissor();
}

void TextEdit::GetContentDimensions(const UIContext &dc, float &w, float &h) const {
	dc.MeasureText(dc.GetTheme().uiFont, 1.0f, 1.0f, !text_.empty() ? text_ : "Wj", &w, &h, align_);
	w += padding_.horiz();
	h += padding_.vert();
}

std::string TextEdit::DescribeText() const {
	auto u = GetI18NCategory(I18NCat::UI_ELEMENTS);
	return ApplySafeSubstitutions(u->T("%1 text field"), TextToDisplay((int)text_.size()));
}

// Handles both windows and unix line endings.
static std::string FirstLine(const std::string &text) {
	size_t pos = text.find("\r\n");
	if (pos != std::string::npos) {
		return text.substr(0, pos);
	}
	pos = text.find('\n');
	if (pos != std::string::npos) {
		return text.substr(0, pos);
	}
	return text;
}

void TextEdit::OpenInputDialog() {
	System_InputBoxGetString(inputDialogToken_, title_, text_, passwordMasking_, [this](std::string_view value, int) {
		text_ = value;
		if (text_.size() > maxLen_) {
			// Don't cut a UTF-8 character in half.
			int len = 0;
			while (len < (int)text_.size()) {
				int next = len;
				u8_inc(text_.c_str(), &next);
				if (next > (int)maxLen_) {
					break;
				}
				len = next;
			}
			text_.resize(len);
		}
		caret_ = (int)text_.size();
		scrollPos_ = 0;
		EventParams e{};
		e.v = this;
		OnTextChange.Trigger(e);
	});
}

bool TextEdit::Touch(const TouchInput &touch) {
	if (touch.flags & TouchInputFlags::DOWN) {
		if (bounds_.Contains(touch.x, touch.y)) {
			SetFocusedView(this, UI::FocusFlags::CAUSE_FORCED, true);
			if (inputDialogToken_ >= 0) {
				OpenInputDialog();
				return true;
			}
			Bounds textBounds = bounds_.Inset(padding_.left, padding_.top, padding_.right, padding_.bottom);
			if (textBounds.Contains(touch.x, touch.y)) {
				int relativeX = touch.x - textBounds.x + scrollPos_;
				selectAtX_ = relativeX;
			}
			return true;
		}
	}
	return false;
}

void TextEdit::MoveLeft() {
	if (caret_ > 0) {
		u8_dec(text_.c_str(), &caret_);
	}
}

void TextEdit::MoveRight() {
	if (caret_ < (int)text_.size()) {
		u8_inc(text_.c_str(), &caret_);
	}
}

bool TextEdit::Backspace() {
	if (caret_ > 0) {
		int begCaret = caret_;
		u8_dec(text_.c_str(), &begCaret);
		undo_ = text_;
		text_.erase(text_.begin() + begCaret, text_.begin() + caret_);
		caret_ = begCaret;
		return true;
	}
	return false;
}

// Deletes back to the start of the previous word, skipping any spaces in front of the caret first.
bool TextEdit::BackspaceWord() {
	if (caret_ <= 0) {
		return false;
	}
	int begCaret = caret_;
	// UTF-8 continuation bytes are never spaces, so checking single bytes is safe.
	while (begCaret > 0 && text_[begCaret - 1] == ' ') {
		begCaret--;
	}
	while (begCaret > 0 && text_[begCaret - 1] != ' ') {
		begCaret--;
	}
	undo_ = text_;
	text_.erase(text_.begin() + begCaret, text_.begin() + caret_);
	caret_ = begCaret;
	return true;
}

bool TextEdit::Key(const KeyInput &input) {
	if (!HasFocus())
		return false;
	if (inputDialogToken_ >= 0 && (input.flags & KeyInputFlags::DOWN) && IsAcceptKey(input)) {
		OpenInputDialog();
		return true;
	}
	bool textChanged = false;
	// Process hardcoded navigation keys. These aren't chars.
	if (input.flags & KeyInputFlags::DOWN) {
		switch (input.keyCode) {
		case NKCODE_DPAD_LEFT:  // ASCII left arrow
			MoveLeft();
			break;
		case NKCODE_DPAD_RIGHT: // ASCII right arrow
			MoveRight();
			break;
		case NKCODE_MOVE_HOME:
		case NKCODE_PAGE_UP:
			caret_ = 0;
			break;
		case NKCODE_MOVE_END:
		case NKCODE_PAGE_DOWN:
			caret_ = (int)text_.size();
			break;
		case NKCODE_FORWARD_DEL:
			if (caret_ < (int)text_.size()) {
				int endCaret = caret_;
				u8_inc(text_.c_str(), &endCaret);
				undo_ = text_;
				text_.erase(text_.begin() + caret_, text_.begin() + endCaret);
				textChanged = true;
			}
			break;
		case NKCODE_DEL:
		{
			// Ctrl+Backspace deletes a word, or Option+Backspace on Apple platforms.
#if PPSSPP_PLATFORM(MAC) || PPSSPP_PLATFORM(IOS)
			const KeyInputFlags wordMod = KeyInputFlags::ModAlt;
#else
			const KeyInputFlags wordMod = KeyInputFlags::ModCtrl;
#endif
			if ((input.flags & wordMod) ? BackspaceWord() : Backspace()) {
				textChanged = true;
			}
			break;
		}
		case NKCODE_ENTER:
		case NKCODE_NUMPAD_ENTER:
			{
				EventParams e{};
				e.v = this;
				e.s = text_;
				OnEnter.Trigger(e);
				break;
			}
		case NKCODE_BACK:
		case NKCODE_ESCAPE:
			return false;
		default:
			break;
		}

		if (input.flags & KEY_MOD_SHORTCUT) {
			switch (input.keyCode) {
			case NKCODE_C:
				// Just copy the entire text contents, until we get selection support.
				System_CopyStringToClipboard(text_);
				break;
			case NKCODE_V:
				{
					std::string clipText = System_GetProperty(SYSPROP_CLIPBOARD_TEXT);
					clipText = FirstLine(clipText);
					if (clipText.size()) {
						// Until we get selection, replace the whole text
						undo_ = text_;
						text_.clear();
						caret_ = 0;

						size_t maxPaste = maxLen_ - text_.size();
						if (clipText.size() > maxPaste) {
							// Keep the whole characters that fit.
							int end = 0;
							while (true) {
								int next = end;
								u8_inc(clipText.c_str(), &next);
								if ((size_t)next > maxPaste) {
									break;
								}
								end = next;
							}
							clipText = clipText.substr(0, end);
						}
						InsertAtCaret(clipText.c_str());
						textChanged = true;
					}
				}
				break;
			case NKCODE_Z:
				if (text_ != undo_) {
					text_ = undo_;
					textChanged = true;
				}
				break;
			default:
				break;
			}
		}

		if (caret_ < 0) {
			caret_ = 0;
		}
		if (caret_ > (int)text_.size()) {
			caret_ = (int)text_.size();
		}
	}

	// Process chars.
	if (input.flags & KeyInputFlags::CHAR) {
		const int unichar = input.keyCode;
		if (unichar >= 0x20 && !(input.flags & KeyInputFlags::ModCtrl)) {  // Ignore control characters.
			// Insert it! (todo: do it with a string insert)
			char buf[8];
			buf[u8_wc_toutf8(buf, unichar)] = '\0';
			if (strlen(buf) + text_.size() <= maxLen_) {
				undo_ = text_;
				InsertAtCaret(buf);
				textChanged = true;
			}
		}
	}

	if (textChanged) {
		UI::EventParams e{};
		e.v = this;
		OnTextChange.Trigger(e);
	}
	return true;
}

void TextEdit::InsertAtCaret(const char *text) {
	_dbg_assert_(caret_ >= 0 && caret_ <= (int)text_.size());
	size_t len = strlen(text);
	// The on-screen keyboard comes straight here.
	if (text_.size() + len > maxLen_) {
		return;
	}
	for (size_t i = 0; i < len; i++) {
		text_.insert(text_.begin() + caret_, text[i]);
		caret_++;
	}
}

void ProgressBar::GetContentDimensions(const UIContext &dc, float &w, float &h) const {
	dc.MeasureText(dc.GetTheme().uiFont, 1.0f, 1.0f, "  100%  ", &w, &h);
}

void ProgressBar::Draw(UIContext &dc) {
	char temp[32];
	snprintf(temp, sizeof(temp), "%d%%", (int)(progress_ * 100.0f));
	// The track, then the part that's done.
	const float radius = dc.GetTheme().choiceRoundRadius;
	dc.FillRoundRect(dc.GetTheme().itemStyle.background, bounds_, radius, roundCorners_);
	if (progress_ > 0.0f) {
		Bounds done = bounds_;
		done.w = std::max(bounds_.w * progress_, std::min(bounds_.w, radius * 2.0f));
		dc.FillRoundRect(dc.GetTheme().itemFocusedStyle.background, done, radius, roundCorners_);
	}
	dc.DrawTextRect(dc.GetTheme().uiFont, temp, bounds_, 0xFFFFFFFF, ALIGN_CENTER);
}

std::string ProgressBar::DescribeText() const {
	auto u = GetI18NCategory(I18NCat::UI_ELEMENTS);
	float percent = progress_ * 100.0f;
	return ApplySafeSubstitutions(u->T("Progress: %1%"), StringFromInt((int)percent));
}

void Spinner::GetContentDimensions(const UIContext &dc, float &w, float &h) const {
	w = 48;
	h = 48;
}

void Spinner::Draw(UIContext &dc) {
	if (!(color_ & 0xFF000000))
		return;
	double t = time_now_d() * 1.3;
	float angle = (float)fmod(t, M_PI * 2.0);

	if (!images_) {
		// Simple.
		dc.BeginNoTex();
		dc.Draw()->CircleSegment(bounds_.centerX(), bounds_.centerY(), bounds_.radius(), 3.0f, 20.0f, angle, angle + PI * 3.0f / 2.0f, dc.GetTheme().itemStyle.fgColor, 0.0f);
		dc.Flush();
		dc.Begin();
		dc.RebindTexture();
		return;
	}

	float r = bounds_.w * 0.5f;
	float da = (M_PI * 2.0f) / numImages_;
	for (int i = 0; i < numImages_; i++) {
		float a = angle + i * da;
		float x = cosf(a) * r;
		float y = sinf(a) * r;
		dc.Draw()->DrawImage(images_[i], bounds_.centerX() + x, bounds_.centerY() + y, 1.0f, color_, ALIGN_CENTER);
	}
}

bool TriggerButton::Touch(const TouchInput &input) {
	bool contains = bounds_.Contains(input.x, input.y);
	if (input.flags & TouchInputFlags::DOWN) {
		if (contains) {
			down_ |= 1 << input.id;
		}
	}

	if (input.flags & TouchInputFlags::MOVE) {
		if (contains)
			down_ |= 1 << input.id;
		else
			down_ &= ~(1 << input.id);
	}

	if (input.flags & TouchInputFlags::UP) {
		down_ &= ~(1 << input.id);
	}

	if (down_ != 0) {
		*bitField_ |= bit_;
	} else {
		*bitField_ &= ~bit_;
	}

	return contains;
}

void TriggerButton::Draw(UIContext &dc) {
	dc.Draw()->DrawImage(imageBackground_, bounds_.centerX(), bounds_.centerY(), 1.0f, 0xFFFFFFFF, ALIGN_CENTER);
	dc.Draw()->DrawImage(imageForeground_, bounds_.centerX(), bounds_.centerY(), 1.0f, 0xFFFFFFFF, ALIGN_CENTER);
}

void TriggerButton::GetContentDimensions(const UIContext &dc, float &w, float &h) const {
	dc.Draw()->GetAtlas()->measureImage(imageBackground_, &w, &h);
}

void SliderKeyRepeat::Start(InputKeyCode key) {
	key_ = key;
	startTime_ = time_now_d();
	lastTime_ = startTime_;
	accum_ = 0.0;
}

int SliderKeyRepeat::Update(int numSteps) {
	if (key_ == NKCODE_UNKNOWN) {
		return 0;
	}
	// Starts at startRate steps per second and doubles every doublingTime seconds, up to a rate
	// that crosses the whole range in two seconds.
	const double delay = 0.3;
	const double startRate = 6.0;
	const double doublingTime = 0.6;
	const double now = time_now_d();
	const double held = now - startTime_ - delay;
	if (held <= 0.0) {
		lastTime_ = now;
		return 0;
	}
	const double maxRate = std::max(startRate, numSteps * 0.5);
	const double rate = std::min(maxRate, startRate * pow(2.0, held / doublingTime));
	accum_ += rate * (now - lastTime_);
	lastTime_ = now;
	const int steps = (int)accum_;
	accum_ -= steps;
	return steps;
}

bool Slider::Key(const KeyInput &input) {
	if (HasFocus() && (input.flags & KeyInputFlags::DOWN) && !(input.flags & KeyInputFlags::IS_REPEAT)) {
		// The focus code sends its own repeats of a held key (without IS_REPEAT). We repeat it ourselves.
		if (repeat_.IsHeld(input.keyCode)) {
			return true;
		}
		if (ApplyKey(input.keyCode)) {
			Clamp();
			repeat_.Start(input.keyCode);
			return true;
		}
		return false;
	} else if ((input.flags & KeyInputFlags::UP) && repeat_.IsHeld(input.keyCode)) {
		repeat_.Stop();
		return false;
	} else {
		return false;
	}
}

bool Slider::ApplyKey(InputKeyCode keyCode) {
	SnapToFixed();
	
	if (numFixedChoices_) {
		// Find the current one.
		int curIndex = -1;
		for (int i = 0; i < numFixedChoices_; i++) {
			if (*value_ == fixedChoices_[i]) {
				curIndex = i;
			}
		}
		switch (keyCode) {
		case NKCODE_DPAD_LEFT:
		case NKCODE_MINUS:
		case NKCODE_NUMPAD_SUBTRACT:
		case NKCODE_PAGE_UP:
			if (curIndex >= 1) {
				*value_ = fixedChoices_[curIndex - 1];
			}
			break;
		case NKCODE_DPAD_RIGHT:
		case NKCODE_PLUS:
		case NKCODE_NUMPAD_ADD:
		case NKCODE_PAGE_DOWN:
			if (curIndex < numFixedChoices_ - 1) {
				*value_ = fixedChoices_[curIndex + 1];
			}
			break;
		case NKCODE_MOVE_HOME:
			*value_ = fixedChoices_[0];
			break;
		case NKCODE_MOVE_END:
			*value_ = fixedChoices_[numFixedChoices_ - 1];
			break;
		default:
			return false;
		}
	} else {
		switch (keyCode) {
		case NKCODE_DPAD_LEFT:
		case NKCODE_MINUS:
		case NKCODE_NUMPAD_SUBTRACT:
			*value_ -= step_;
			break;
		case NKCODE_DPAD_RIGHT:
		case NKCODE_PLUS:
		case NKCODE_NUMPAD_ADD:
			*value_ += step_;
			break;
		case NKCODE_PAGE_UP:
			*value_ -= step_ * 10;
			break;
		case NKCODE_PAGE_DOWN:
			*value_ += step_ * 10;
			break;
		case NKCODE_MOVE_HOME:
			*value_ = minValue_;
			break;
		case NKCODE_MOVE_END:
			*value_ = maxValue_;
			break;
		default:
			return false;
		}
	}

	// So the handler doesn't see a value past the ends.
	Clamp();
	EventParams params{};
	params.v = this;
	params.a = (uint32_t)(*value_);
	params.f = (float)(*value_);
	OnChange.Trigger(params);
	return true;
}

bool Slider::Touch(const TouchInput &input) {
	// Calling it afterwards, so dragging_ hasn't been set false yet when checking it above.
	bool contains = Clickable::Touch(input);

	if (dragging_) {
		float relativeX = (input.x - (bounds_.x + paddingLeft_)) / (bounds_.w - paddingLeft_ - paddingRight_);
		*value_ = floorf(relativeX * (maxValue_ - minValue_) + minValue_ + 0.5f);
		Clamp();
		EventParams params{};
		params.v = this;
		params.a = (uint32_t)(*value_);
		params.f = (float)(*value_);
		OnChange.Trigger(params);
	}

	// Cancel any key repeat.
	repeat_.Stop();
	return contains;
}

void Slider::Clamp() {
	if (*value_ < minValue_) *value_ = minValue_;
	else if (*value_ > maxValue_) *value_ = maxValue_;

	// Clamp the value to be a multiple of the nearest step (e.g. if step == 5, value == 293, it'll round down to 290).
	*value_ = *value_ - fmodf(*value_, step_);

	// If it's a fixed set, snap it.
	SnapToFixed();
}

void Slider::Draw(UIContext &dc) {
	bool focus = HasFocus();
	uint32_t sliderColor;

	if (dragging_) {
		sliderColor = popupStyle_ ? dc.GetTheme().popupSliderFocusedColor : dc.GetTheme().itemDownStyle.fgColor;
	} else if (focus) {
		sliderColor = popupStyle_ ? dc.GetTheme().popupSliderFocusedColor : dc.GetTheme().itemFocusedStyle.fgColor;
	} else {
		sliderColor = popupStyle_ ? dc.GetTheme().popupSliderColor : dc.GetTheme().itemStyle.fgColor;
	}

	float knobX = ((float)(*value_) - minValue_) / (maxValue_ - minValue_) * (bounds_.w - paddingLeft_ - paddingRight_) + (bounds_.x + paddingLeft_);
	dc.FillRect(Drawable(sliderColor), Bounds(bounds_.x + paddingLeft_, bounds_.centerY() - 2, knobX - (bounds_.x + paddingLeft_), 4));
	dc.FillRect(Drawable(0xFF808080), Bounds(knobX, bounds_.centerY() - 2, (bounds_.x + bounds_.w - paddingRight_ - knobX), 4));
	dc.Draw()->DrawImage(dc.GetTheme().sliderKnob, knobX, bounds_.centerY(), 1.0f, sliderColor, ALIGN_CENTER);
	char temp[64];
	if (showPercent_)
		snprintf(temp, sizeof(temp), "%d%%", *value_);
	else
		snprintf(temp, sizeof(temp), "%d", *value_);
	dc.DrawText(dc.GetTheme().uiFont, temp, bounds_.x2() - 22, bounds_.centerY(), sliderColor, ALIGN_CENTER | FLAG_DYNAMIC_ASCII);
}

std::string Slider::DescribeText() const {
	if (showPercent_)
		return StringFromFormat("%d%% / %d%%", *value_, maxValue_);
	return StringFromFormat("%d / %d", *value_, maxValue_);
}

void Slider::Update() {
	View::Update();
	const int numSteps = numFixedChoices_ ? (int)numFixedChoices_ : (maxValue_ - minValue_) / step_;
	const int steps = repeat_.Update(numSteps);
	for (int i = 0; i < steps; i++) {
		ApplyKey(repeat_.Key());
		Clamp();
	}
}

void Slider::SnapToFixed() {
	if (!numFixedChoices_) {
		return;
	}

	int val = *value_;
	// Find the closest value.
	int minDist = 999999999;
	int best = -1;
	for (int i = 0; i < numFixedChoices_; i++) {
		int dist = val - fixedChoices_[i];
		if (dist < 0)
			dist = -dist;
		if (dist < minDist) {
			minDist = dist;
			best = i;
		}
	}

	if (best >= 0) {
		*value_ = fixedChoices_[best];
	}
}

void Slider::GetContentDimensions(const UIContext &dc, float &w, float &h) const {
	// TODO
	w = 100;
	h = 50;
}

bool SliderFloat::Key(const KeyInput &input) {
	if (HasFocus() && (input.flags & KeyInputFlags::DOWN) && !(input.flags & KeyInputFlags::IS_REPEAT)) {
		// See Slider::Key.
		if (repeat_.IsHeld(input.keyCode)) {
			return true;
		}
		if (ApplyKey(input.keyCode)) {
			Clamp();
			repeat_.Start(input.keyCode);
			return true;
		}
		return false;
	} else if ((input.flags & KeyInputFlags::UP) && repeat_.IsHeld(input.keyCode)) {
		repeat_.Stop();
		return false;
	} else {
		return false;
	}
}

bool SliderFloat::ApplyKey(InputKeyCode keyCode) {
	switch (keyCode) {
	case NKCODE_DPAD_LEFT:
	case NKCODE_MINUS:
	case NKCODE_NUMPAD_SUBTRACT:
		*value_ -= (maxValue_ - minValue_) / 50.0f;
		break;
	case NKCODE_DPAD_RIGHT:
	case NKCODE_PLUS:
	case NKCODE_NUMPAD_ADD:
		*value_ += (maxValue_ - minValue_) / 50.0f;
		break;
	case NKCODE_PAGE_UP:
		*value_ -= (maxValue_ - minValue_) / 5.0f;
		break;
	case NKCODE_PAGE_DOWN:
		*value_ += (maxValue_ - minValue_) / 5.0f;
		break;
	case NKCODE_MOVE_HOME:
		*value_ = minValue_;
		break;
	case NKCODE_MOVE_END:
		*value_ = maxValue_;
		break;
	default:
		return false;
	}

	_dbg_assert_(!my_isnanorinf(*value_));

	Clamp();
	EventParams params{};
	params.v = this;
	params.a = (uint32_t)(*value_);
	params.f = (float)(*value_);
	OnChange.Trigger(params);
	return true;
}

bool SliderFloat::Touch(const TouchInput &input) {
	bool contains = Clickable::Touch(input);
	if (dragging_) {
		float relativeX = (input.x - (bounds_.x + paddingLeft_)) / (bounds_.w - paddingLeft_ - paddingRight_);
		*value_ = (relativeX * (maxValue_ - minValue_) + minValue_);
		Clamp();
		EventParams params{};
		params.v = this;
		params.a = (uint32_t)(*value_);
		params.f = (float)(*value_);
		OnChange.Trigger(params);
	}

	// Cancel any key repeat.
	repeat_.Stop();
	return contains;
}

void SliderFloat::Clamp() {
	_dbg_assert_(!my_isnanorinf(*value_));
	if (wholeNumbers_)
		*value_ = roundf(*value_);
	if (*value_ < minValue_)
		*value_ = minValue_;
	else if (*value_ > maxValue_)
		*value_ = maxValue_;
}

void SliderFloat::Draw(UIContext &dc) {
	bool focus = HasFocus();
	uint32_t sliderColor;

	if (down_) {
		sliderColor = popupStyle_ ? dc.GetTheme().popupSliderFocusedColor : dc.GetTheme().itemDownStyle.fgColor;
	} else if (focus) {
		sliderColor = popupStyle_ ? dc.GetTheme().popupSliderFocusedColor : dc.GetTheme().itemFocusedStyle.fgColor;
	} else {
		sliderColor = popupStyle_ ? dc.GetTheme().popupSliderColor : dc.GetTheme().itemStyle.fgColor;
	}

	float knobX = (*value_ - minValue_) / (maxValue_ - minValue_) * (bounds_.w - paddingLeft_ - paddingRight_) + (bounds_.x + paddingLeft_);
	dc.FillRect(Drawable(sliderColor), Bounds(bounds_.x + paddingLeft_, bounds_.centerY() - 2, knobX - (bounds_.x + paddingLeft_), 4));
	dc.FillRect(Drawable(0xFF808080), Bounds(knobX, bounds_.centerY() - 2, (bounds_.x + bounds_.w - paddingRight_ - knobX), 4));
	dc.Draw()->DrawImage(dc.GetTheme().sliderKnob, knobX, bounds_.centerY(), 1.0f, sliderColor, ALIGN_CENTER);
	char temp[64];
	snprintf(temp, sizeof(temp), wholeNumbers_ ? "%0.0f" : "%0.2f", *value_);
	dc.DrawText(dc.GetTheme().uiFont, temp, bounds_.x2() - 22, bounds_.centerY(), sliderColor, ALIGN_CENTER);
}

std::string SliderFloat::DescribeText() const {
	return StringFromFormat(wholeNumbers_ ? "%0.0f / %0.0f" : "%0.2f / %0.2f", *value_, maxValue_);
}

void SliderFloat::Update() {
	View::Update();
	// ApplyKey steps by a 50th of the range.
	const int steps = repeat_.Update(50);
	for (int i = 0; i < steps; i++) {
		ApplyKey(repeat_.Key());
		Clamp();
	}
}

void SliderFloat::GetContentDimensions(const UIContext &dc, float &w, float &h) const {
	// TODO
	w = 100;
	h = 50;
}

void Spacer::Draw(UIContext &dc) {
	View::Draw(dc);
	if (drawAsSeparator_) {
		dc.FillRect(UI::Drawable(dc.GetTheme().itemDownStyle.background.color), bounds_);
	}
}

void DrawIconShine(UIContext &dc, const Bounds &bounds, float shine, bool animated) {
	static const float radius[6] = { 0.5f, 0.6f, 0.7f, 0.8f, 0.9f, 1.0f };
	static const float startAngle[6] = { 0.3f, 0.5f, 0.1f, 0.9f, 0.7f, 0.4f };
	static const float arcLength[6] = { 0.45f, 0.2f, 0.6f, 0.7f, 0.3f, 0.5f };
	static const float speed[6] = { 0.4f, -0.9f, 0.2f, -0.6f, 0.7f, -0.1f };
	if (animated) {
		dc.Flush();
		dc.BeginNoTex();

		const double t = time_now_d();
		const int x = bounds.centerX();
		const int y = bounds.centerY();
		for (int i = 0; i < 6; i++) {
			float radius = (i * 0.1f + 0.4f) * 1.3f;
			float alpha = (5 - i) * (1.0f / 9.0f);

			float angle = fmod(startAngle[i] + t * speed[i] * 0.7f, 1.0) * 2 * PI;
			dc.Draw()->CircleSegment(x, y, radius * bounds.w, 4.0f, 64.0f, angle, angle + arcLength[i] * 2 * PI, colorAlpha(0xFF3EC5FF, alpha * shine), 0.0f);
		}

		dc.Flush();
		dc.Begin();
	}
	const AtlasImage *img = dc.Draw()->GetAtlas()->getImage(ImageID("I_DROP_SHADOW"));
	if (img) {
		float scale = bounds.w / img->w;
		dc.Draw()->DrawImage(ImageID("I_DROP_SHADOW"), bounds.centerX(), bounds.centerY(), scale * 1.7f, colorAlpha(0xFF3EC5FF, 0.75f * shine), ALIGN_CENTER);
	}
	dc.Flush();
}

}  // namespace
