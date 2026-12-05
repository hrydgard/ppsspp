#pragma once

// The Buy PPSSPP Gold screen, on all platforms. With IAP (iOS) it sells Gold in the app, elsewhere its buy
// button goes to where Gold is sold for the platform (LaunchPlayStoreOrWebsiteGold).

#include "ppsspp_config.h"

#include "UI/BaseScreens.h"
#include "UI/SimpleDialogScreen.h"

class IAPScreen : public UITwoPaneBaseDialogScreen {
public:
	IAPScreen(bool useIAP) : UITwoPaneBaseDialogScreen(Path(), TwoPaneFlags::SettingsToTheRight | TwoPaneFlags::ContentsCanScroll), useIAP_(useIAP) {}
	void CreateSettingsViews(UI::ViewGroup *parent, bool inPopup) override;
	void CreateContentViews(UI::ViewGroup *parent) override;
	std::string_view GetTitle() const override;

	bool ReserveHiddenNavBar() const override { return true; }

	const char *tag() const override { return "IAP"; }
private:
	bool useIAP_ = false;
};

void LaunchPlayStoreOrWebsiteGold();
