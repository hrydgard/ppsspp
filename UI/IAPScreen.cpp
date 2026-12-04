// The Buy PPSSPP Gold screen. On iOS with IAP it sells Gold in the app, elsewhere it sends the user to where
// Gold is sold for their platform (the Play Store, or the website).

#include "Common/System/System.h"
#include "Common/System/Request.h"
#include "Common/Data/Text/I18n.h"
#include "Common/System/OSD.h"
#include "Common/Render/DrawBuffer.h"
#include "UI/IAPScreen.h"
#include "UI/OnScreenDisplay.h"
#include "UI/MiscViews.h"

std::string_view IAPScreen::GetTitle() const {
	if (System_GetPropertyBool(SYSPROP_APP_GOLD)) {
		return "PPSSPP Gold";
	}
	auto mm = GetI18NCategory(I18NCat::MAINMENU);
	return mm->T("Buy PPSSPP Gold");
}

void IAPScreen::CreateContentViews(UI::ViewGroup *parent) {
	using namespace UI;
	const bool bought = System_GetPropertyBool(SYSPROP_APP_GOLD);
	auto di = GetI18NCategory(I18NCat::DIALOG);

	ViewGroup *leftColumnItems = parent->Add(new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, Margins(12, 0, 12, 12))));
	leftColumnItems->Add(new Spacer(35.0f));

	ViewGroup *appTitle = new LinearLayout(ORIENT_HORIZONTAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT));
	appTitle->Add(new ShinyIcon(ImageID("I_ICON_GOLD"), new LinearLayoutParams(64, 64, Margins(24, 0, 24, 0))));
	appTitle->Add(new TextView("PPSSPP Gold", new LinearLayoutParams(1.0f, Gravity::G_VCENTER)));

	leftColumnItems->Add(appTitle);
	if (!bought) {
		leftColumnItems->Add(new Spacer(30.0f));
		leftColumnItems->Add(new TextView(di->T("GoldOverview1", "Buy PPSSPP Gold to support development!")))->SetAlign(FLAG_WRAP_TEXT);
		leftColumnItems->Add(new Spacer(10.0f));
		leftColumnItems->Add(new TextView(di->T("GoldOverview2", "It helps sustain development!")))->SetAlign(FLAG_WRAP_TEXT);
	} else {
		leftColumnItems->Add(new Spacer(30.0f));
		leftColumnItems->Add(new TextView(di->T("GoldThankYou", "Thank you for supporting the PPSSPP project!")))->SetAlign(FLAG_WRAP_TEXT);
		leftColumnItems->Add(new Spacer(10.0f));
		leftColumnItems->Add(new TextView(di->T("GoldOverview2", "It helps sustain development!")))->SetAlign(FLAG_WRAP_TEXT);
	}

	leftColumnItems->Add(new Spacer(30.0f));
	leftColumnItems->Add(new TextView("Henrik Rydgård"));
	leftColumnItems->Add(new TextView("(hrydgard)"));
}

static void ShowIAPFailure(IAPFailure reason, bool restore) {
	auto di = GetI18NCategory(I18NCat::DIALOG);
	switch (reason) {
	case IAPFailure::CANCELLED:
		break;
	case IAPFailure::DEFERRED:
		g_OSD.Show(OSDType::MESSAGE_INFO, di->T("PurchaseDeferred", "The purchase is waiting for approval. Gold will unlock once it's approved."), 5.0f);
		break;
	case IAPFailure::DISABLED:
		g_OSD.Show(OSDType::MESSAGE_ERROR, di->T("PurchasesDisabled", "In-app purchases are turned off on this device."), 5.0f);
		break;
	case IAPFailure::BUSY:
		g_OSD.Show(OSDType::MESSAGE_WARNING, di->T("PurchaseBusy", "A purchase is already in progress."), 3.0f);
		break;
	default:
		if (restore) {
			g_OSD.Show(OSDType::MESSAGE_ERROR, di->T("RestoreFailed", "Couldn't restore the purchase. Please try again later."), 5.0f);
		} else {
			g_OSD.Show(OSDType::MESSAGE_ERROR, di->T("PurchaseFailed", "The purchase didn't go through. Please try again later."), 5.0f);
		}
		break;
	}
}

void IAPScreen::CreateSettingsViews(UI::ViewGroup *rightColumnItems, bool inPopup) {
	using namespace UI;

	auto di = GetI18NCategory(I18NCat::DIALOG);
	auto mm = GetI18NCategory(I18NCat::MAINMENU);

	ChoiceGroupList *groupList = rightColumnItems->Add(new ChoiceGroupList(new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT)));

	const bool bought = System_GetPropertyBool(SYSPROP_APP_GOLD);
	if (!bought) {
		ImageID image;
		if (useIAP_) {
			image = ImageID("I_LOGO_APP_STORE");
		} else {
#if PPSSPP_PLATFORM(ANDROID)
			image = ImageID("I_LOGO_PLAY_STORE");
#else
			image = ImageID("I_LINK_OUT");
#endif
		}
		std::string buyText(mm->T("Buy PPSSPP Gold"));
		if (useIAP_) {
			const std::string price = System_GetProperty(SYSPROP_IAP_GOLD_PRICE);
			if (!price.empty()) {
				buyText += " (" + price + ")";
			}
		}
		Choice *buyButton = groupList->Add(new ChoiceGroup())->Add(new Choice(buyText, image));
		buyButton->SetIconRight(ImageID("I_ICON_GOLD"), 0.5f);
		buyButton->SetShine(true);
		buyButton->SetHighlighted(true);
		buyButton->OnClick.Add([this](UI::EventParams &) {
			INFO_LOG(Log::System, "Showing purchase UI...");
			if (!useIAP_) {
				LaunchPlayStoreOrWebsiteGold();
				return;
			}
			// Taken outside view creation, so that the answer isn't dropped if the views are recreated meanwhile.
			System_IAPMakePurchase(GetRequesterToken(), "org.ppsspp.gold", [this](std::string_view responseString, int intValue) {
				INFO_LOG(Log::System, "PPSSPP Gold purchase successful!");
				auto di = GetI18NCategory(I18NCat::DIALOG);
				g_OSD.Show(OSDType::MESSAGE_SUCCESS, di->T("GoldThankYou", "Thank you for supporting the PPSSPP project!"), 3.0f);
				RecreateViews();
			}, [](int responseValue) {
				WARN_LOG(Log::System, "Purchase failed or cancelled: %d", responseValue);
				ShowIAPFailure((IAPFailure)responseValue, false);
			});
		});
	}

	// Without IAP or the Play Store, the buy button already opens the website.
#if PPSSPP_PLATFORM(ANDROID)
	const bool showMoreInfo = true;
#else
	const bool showMoreInfo = useIAP_;
#endif
	if (!showMoreInfo) {
		return;
	}

	ChoiceGroup *moreInfoGroup = groupList->Add(new ChoiceGroup());

	Choice *moreInfo = moreInfoGroup->Add(new Choice(di->T("More info"), ImageID("I_LINK_OUT")));
	moreInfo->OnClick.Add([](UI::EventParams &) {
#if PPSSPP_PLATFORM(IOS)
		System_LaunchUrl(LaunchUrlType::BROWSER_URL, "https://www.ppsspp.org/buygold_ios");
#else
		System_LaunchUrl(LaunchUrlType::BROWSER_URL, "https://www.ppsspp.org/buygold");
#endif
	});

	// Once Gold is unlocked, there's nothing left to restore.
	if (useIAP_ && !bought) {
		// Put the restore purchases button in the bottom right corner in landscape. It's rarely useful, but needed.
		Choice *restorePurchases = moreInfoGroup->Add(new Choice(di->T("Restore purchase")));
		restorePurchases->OnClick.Add([this, restorePurchases](UI::EventParams &) {
			restorePurchases->SetEnabled(false);
			INFO_LOG(Log::System, "Requesting purchase restore");
			// RecreateViews() re-enables the button.
			System_IAPRestorePurchases(GetRequesterToken(), [this](std::string_view responseString, int) {
				auto di = GetI18NCategory(I18NCat::DIALOG);
				if (System_GetPropertyBool(SYSPROP_APP_GOLD)) {
					INFO_LOG(Log::System, "Successfully restored purchases!");
					g_OSD.Show(OSDType::MESSAGE_SUCCESS, di->T("GoldThankYou", "Thank you for supporting the PPSSPP project!"), 3.0f);
				} else {
					INFO_LOG(Log::System, "Restore finished, but there was nothing to restore");
					g_OSD.Show(OSDType::MESSAGE_INFO, di->T("No previous purchase found"), 3.0f);
				}
				RecreateViews();
			}, [this](int responseValue) {
				WARN_LOG(Log::System, "Failed restoring purchases: %d", responseValue);
				ShowIAPFailure((IAPFailure)responseValue, true);
				RecreateViews();
			});
		});
	}
}

void LaunchPlayStoreOrWebsiteGold() {
#if PPSSPP_PLATFORM(ANDROID)
	if (System_GetPropertyBool(SYSPROP_USE_APP_STORE)) {
		System_LaunchUrl(LaunchUrlType::BROWSER_URL, "market://details?id=org.ppsspp.ppssppgold");
		return;
	}
#elif PPSSPP_PLATFORM(IOS_APP_STORE)
	System_LaunchUrl(LaunchUrlType::BROWSER_URL, "https://www.ppsspp.org/buygold_ios");
	return;
#endif
	System_LaunchUrl(LaunchUrlType::BROWSER_URL, "https://www.ppsspp.org/buygold");
}
