#pragma once

#include <string_view>
#include <functional>

#include "Common/UI/View.h"
#include "Common/UI/ViewGroup.h"
#include "Common/UI/Tween.h"

namespace UI {

class ChoiceStrip;
class ScrollView;

enum class TabHolderFlags {
	Default = 0,
	BackButton = 1,
	HorizontalOnlyIcons = 2,
	VerticalShowIcons = 4,
	Dashboard = 8,
};
ENUM_CLASS_BITOPS(TabHolderFlags);

class TabHolder : public LinearLayout {
public:
	TabHolder(Orientation orientation, float stripSize, TabHolderFlags flags, View *bannerView, std::function<void()> contextMenuCallback, LayoutParams *layoutParams = nullptr);

	template <class T>
	T *AddTab(std::string_view title, ImageID imageId, T *tabContents) {
		AddTabContents(title, imageId, tabContents);
		return tabContents;
	}
	void AddTabDeferred(std::string_view title, ImageID imageId, std::function<ViewGroup *()> createCb);
	void EnableTab(int tab, bool enabled);

	void AddBack(UIScreen *parent);
	// Moves the dashboard tab strip into the persistent top header row.
	void MoveDashboardTabsTo(LinearLayout *target);

	// Returns true if the tab wasn't created before (but is now).
	bool SetCurrentTab(int tab, bool skipTween = false);
	void SetInitialTab(int tab);

	int GetCurrentTab() const { return currentTab_; }
	std::string DescribeLog() const override { return "TabHolder: " + View::DescribeLog(); }

	void PersistData(PersistStatus status, std::string anonId, PersistMap &storage) override;

	void EnsureAllCreated();

	LinearLayout *Container() { return tabContainer_; }

	const std::vector<ViewGroup *> &GetTabContentViews() const {
		return tabs_;
	}
	bool EnsureTab(int index);  // return true if it actually created a tab.

	Event OnChangeTab;
	// A click on the tab that's already shown.
	Event OnReselectTab;

private:
	void AddTabContents(std::string_view title, ImageID imageId, ViewGroup *tabContents);
	void OnTabClick(EventParams &e);

	View *bannerView_ = nullptr;
	LinearLayout *tabContainer_ = nullptr;
	ChoiceStrip *tabStrip_ = nullptr;
	ScrollView *tabScroll_ = nullptr;
	ViewGroup *contents_ = nullptr;
	Orientation tabOrientation_ = ORIENT_HORIZONTAL;

	TabHolderFlags flags_ = TabHolderFlags::Default;
	int currentTab_ = 0;
	std::vector<ViewGroup *> tabs_;
	std::vector<AnchorTranslateTween *> tabTweens_;  // NOTE: The tweens are actually owned by the tabs.
	std::vector<std::function<ViewGroup *()>> createFuncs_;
};

class ChoiceStrip : public LinearLayout {
public:
	ChoiceStrip(Orientation orientation, LayoutParams *layoutParams = 0);

	void AddChoice(std::string_view title, ImageID imageId = ImageID::invalid());
	void AddChoice(ImageID buttonImage);

	int GetSelection() const { return selected_; }
	void SetSelection(int sel, bool triggerClick);

	void EnableChoice(int choice, bool enabled);

	bool Key(const KeyInput &input) override;

	void SetTopTabs(bool tabs) { topTabs_ = tabs; }
	void SetDashboardTabs(bool tabs) { dashboardTabs_ = tabs; }

	std::string DescribeLog() const override { return "ChoiceStrip: " + View::DescribeLog(); }
	std::string DescribeText() const override;

	Event OnChoice;

private:
	void OnChoiceClick(EventParams &e);

	std::vector<UI::StickyChoice *> choices_;
	int selected_ = 0;   // Can be controlled with L/R.
	bool topTabs_ = false;
	bool dashboardTabs_ = false;
};

}  // namespace
