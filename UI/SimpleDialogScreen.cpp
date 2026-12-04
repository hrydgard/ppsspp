#include "Common/UI/ScrollView.h"
#include "Common/Data/Text/I18n.h"
#include "UI/SimpleDialogScreen.h"
#include "Common/UI/PopupScreens.h"
#include "Common/UI/ScreenManager.h"
#include "UI/MiscViews.h"

ViewLayoutMode UISimpleBaseDialogScreen::LayoutMode() const {
	return (flags_ & SimpleDialogFlags::ContentsCanScroll) ? ViewLayoutMode::IgnoreBottomInset : ViewLayoutMode::ApplyInsets;
}

void UISimpleBaseDialogScreen::CreateViews() {
	using namespace UI;

	const bool portrait = GetDeviceOrientation() == DeviceOrientation::Portrait;

	root_ = new LinearLayout(ORIENT_VERTICAL, new LayoutParams(FILL_PARENT, FILL_PARENT));

	TopBarFlags topBarFlags = portrait ? TopBarFlags::Portrait : TopBarFlags::Default;
	if (flags_ & SimpleDialogFlags::CustomContextMenu) {
		topBarFlags |= TopBarFlags::ContextMenuButton;
	}

	TopBar *topBar = root_->Add(new TopBar(*screenManager()->getUIContext(), topBarFlags, GetTitle(), GetTitleIcon(), new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, Margins(12, 12, 12, 0))));
	if (flags_ & SimpleDialogFlags::CustomContextMenu) {
		View *menuButton = topBar->GetContextMenuButton();
		topBar->OnContextMenuClick.Add([this, menuButton](UI::EventParams &e) {
			this->screenManager()->push(new PopupCallbackScreen([this](UI::ViewGroup *parent) {
				CreateContextMenu(parent);
			}, menuButton));
		});
	}

	if (flags_ & SimpleDialogFlags::ContentsCanScroll) {
		ScrollView *scroll = new ScrollView(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, FILL_PARENT, 1.0f));
		LinearLayout *contents = new LinearLayoutList(ORIENT_VERTICAL, new LinearLayoutParams(Margins(0, 0, portrait ? 0 : 12, 0)));
		contents->SetSpacing(0);
		CreateDialogViews(contents);
		scroll->Add(contents);
		root_->Add(scroll);
	} else {
		CreateDialogViews(root_);
	}
}

ViewLayoutMode UITwoPaneBaseDialogScreen::LayoutMode() const {
	const bool portrait = GetDeviceOrientation() == DeviceOrientation::Portrait;
	if (portrait) {
		if ((flags_ & TwoPaneFlags::SettingsCanScroll) && !(flags_ & TwoPaneFlags::SettingsToTheRight)) {
			return ViewLayoutMode::IgnoreBottomInset;
		} else {
			return ViewLayoutMode::ApplyInsets;
		}
	} else {
		return ViewLayoutMode::ApplyInsets;
	}
}

void UITwoPaneBaseDialogScreen::CreateViews() {
	using namespace UI;

	const bool portrait = GetDeviceOrientation() == DeviceOrientation::Portrait;

	auto di = GetI18NCategory(I18NCat::DIALOG);

	BeforeCreateViews();

	auto createContentViews = [this, portrait](UI::ViewGroup *parent) {
		if (flags_ & TwoPaneFlags::ContentsCanScroll) {
			int scrollMargin = (!portrait && (flags_ & TwoPaneFlags::NoTopbarInLandscape)) ? 0 : 8;

			Margins margins(8, scrollMargin, 8, 0);
			if (flags_ & TwoPaneFlags::SettingsToTheRight) {
				// If settings are in context menu, we want to avoid double margins on the sides.
				margins.left = 0;
				if (portrait) {
					margins.right = 0;
				}
			} else {
				margins.right = 0;
			}

			ScrollView *contentScroll = new ScrollView(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, FILL_PARENT, 1.0f, margins));
			parent->Add(contentScroll);
			CreateContentViews(contentScroll);
		} else {
			CreateContentViews(parent);
		}
	};

	if (portrait) {
		// Portrait layout is just a vertical stack.
		LinearLayout *root = new LinearLayout(ORIENT_VERTICAL, new LayoutParams(FILL_PARENT, FILL_PARENT));

		TopBarFlags topBarFlags = TopBarFlags::Portrait;
		if (flags_ & (TwoPaneFlags::SettingsInContextMenu | TwoPaneFlags::CustomContextMenu)) {
			topBarFlags |= TopBarFlags::ContextMenuButton;
		}
		if (flags_ & TwoPaneFlags::DropShadowTitle) {
			topBarFlags |= TopBarFlags::DropShadowTitle;
		}
		if (flags_ & TwoPaneFlags::NoBackButton) {
			topBarFlags |= TopBarFlags::NoBackButton;
		}
		TopBar *topBar = root->Add(new TopBar(*screenManager()->getUIContext(), topBarFlags, GetTitle(), GetTitleIcon(), new LinearLayoutParams(0.0f, Margins(12, 12, 12, 0))));
		root->SetSpacing(0);
		if (!(flags_ & TwoPaneFlags::SettingsOnlyInPortrait)) {
			createContentViews(root);
			if ((flags_ & TwoPaneFlags::SpaceBetweenPanesInPortrait) && !(flags_ & TwoPaneFlags::SettingsInContextMenu)) {
				root->Add(new Spacer(12.0f));
			}
		}

		if (flags_ & (TwoPaneFlags::SettingsInContextMenu | TwoPaneFlags::CustomContextMenu)) {
			View *menuButton = topBar->GetContextMenuButton();
			topBar->OnContextMenuClick.Add([this, menuButton](UI::EventParams &e) {
				this->screenManager()->push(new PopupCallbackScreen([this](UI::ViewGroup *parent) {
					if (flags_ & TwoPaneFlags::CustomContextMenu) {
						CreateContextMenu(parent);
					} else {
						CreateSettingsViews(parent, true);
					}
				}, menuButton));
			});
		}
		if (!(flags_ & TwoPaneFlags::SettingsInContextMenu)) {
			LinearLayout *settingsPane;
			if (flags_ & TwoPaneFlags::SettingsCanScroll) {
				settingsPane = new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT));
				settingsPane->SetSpacing(0.0f);
				ScrollView *settingsScroll = new ScrollView(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, FILL_PARENT, 1.0f));
				settingsScroll->Add(settingsPane);
				root->Add(settingsScroll);
			} else {
				settingsPane = new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, 0.0f));
				settingsPane->SetSpacing(0.0f);
				root->Add(settingsPane);
			}
			CreateSettingsViews(settingsPane, false);
		}
		root_ = root;
	} else {
		LinearLayout *root = new LinearLayout(ORIENT_VERTICAL, new LayoutParams(FILL_PARENT, FILL_PARENT));
		std::string title(GetTitle());
		TopBarFlags topBarFlags = portrait ? TopBarFlags::Portrait : TopBarFlags::Default;
		if (flags_ & TwoPaneFlags::CustomContextMenu) {
			topBarFlags |= TopBarFlags::ContextMenuButton;
		}
		if (flags_ & TwoPaneFlags::DropShadowTitle) {
			topBarFlags |= TopBarFlags::DropShadowTitle;
		}
		if (flags_ & TwoPaneFlags::NoBackButton) {
			topBarFlags |= TopBarFlags::NoBackButton;
		}
		TopBar *topBar = nullptr;
		if (!(flags_ & TwoPaneFlags::NoTopbarInLandscape)) {
			topBar = root->Add(new TopBar(*screenManager()->getUIContext(), topBarFlags, title, GetTitleIcon(), new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, Margins(12, 12, 12, 12))));
		}
		root->SetSpacing(0);

		if ((flags_ & TwoPaneFlags::CustomContextMenu) && topBar) {
			View *menuButton = topBar->GetContextMenuButton();
			topBar->OnContextMenuClick.Add([this, menuButton](UI::EventParams &e) {
				this->screenManager()->push(new PopupCallbackScreen([this](UI::ViewGroup *parent) {
					CreateContextMenu(parent);
				}, menuButton));
			});
		}
		LinearLayout *columns = new LinearLayout(ORIENT_HORIZONTAL, new LinearLayoutParams(FILL_PARENT, FILL_PARENT, 1.0f));
		root->Add(columns);

		// root_->Add(new TopBar(*screenManager()->getUIContext(), portrait, GetTitle(), new LayoutParams(FILL_PARENT, FILL_PARENT)));
		ScrollView *settingsScroll = new ScrollView(ORIENT_VERTICAL, new LinearLayoutParams(SettingsWidth(), FILL_PARENT, 0.0f, Margins(0, 0, 0, 0)));
		LinearLayout *settingsPane = new LinearLayout(ORIENT_VERTICAL, new LinearLayoutParams(FILL_PARENT, Margins(0, 8, 0, 0)));
		settingsPane->SetSpacing(0.0f);

		if ((flags_ & TwoPaneFlags::NoTopbarInLandscape) && !(flags_ & TwoPaneFlags::NoBackButton)) {
			// We still need a back button.
			Choice *backButton = settingsPane->Add(new Choice(di->T("Back"), ImageID("I_CHEVRON_LEFT"), new LinearLayoutParams(FILL_PARENT, WRAP_CONTENT, Margins(12, 0, 12, 0))));
			backButton->OnClick.Handle<UIScreen>(this, &UIScreen::OnBack);
			backButton->SetRoundCorners();
			settingsPane->Add(new Spacer(8.0f));
		}
		CreateSettingsViews(settingsPane, false);
		// settingsPane->Add(new BorderView(BORDER_BOTTOM, BorderStyle::HEADER_FG, 2.0f, new LayoutParams(FILL_PARENT, 40.0f)));
		settingsScroll->Add(settingsPane);

		if (flags_ & TwoPaneFlags::SettingsToTheRight) {
			createContentViews(columns);
			columns->Add(settingsScroll);
		} else {
			columns->Add(settingsScroll);
			createContentViews(columns);
		}

		root_ = root;
	}
}

