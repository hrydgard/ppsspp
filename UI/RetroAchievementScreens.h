#pragma once

#include <cstdint>

#include "Common/File/Path.h"
#include "Common/UI/View.h"
#include "Common/UI/UIScreen.h"
#include "Common/UI/ViewGroup.h"
#include "Core/RetroAchievements.h"
#include "UI/BaseScreens.h"
#include "UI/TabbedDialogScreen.h"

#include "ext/rcheevos/include/rc_client.h"

// Lists the achievements and leaderboards for one game.
class RetroAchievementsListScreen : public UITabbedBaseDialogScreen {
public:
	RetroAchievementsListScreen(const Path &gamePath);
	~RetroAchievementsListScreen();
	const char *tag() const override { return "RetroAchievementsListScreen"; }

	void CreateTabs() override;
	void update() override;

protected:

private:
	void CreateLeaderboardsTab(UI::ViewGroup *viewGroup);
	void CreateStatisticsTab(UI::ViewGroup *viewGroup);

	// Points into rc_client's game data, so it's rebuilt when that changes (see Achievements::GameDataGeneration).
	rc_client_achievement_list_t *list_ = nullptr;
	int gameDataGeneration_ = 0;
};

// Lets you manage your account, and shows some achievement stats and stuff.
class RetroAchievementsSettingsScreen : public UITabbedBaseDialogScreen {
public:
	RetroAchievementsSettingsScreen(const Path &gamePath) : UITabbedBaseDialogScreen(gamePath) {}
	~RetroAchievementsSettingsScreen();
	const char *tag() const override { return "RetroAchievementsSettingsScreen"; }

	void CreateTabs() override;
	void sendMessage(UIMessage message, const char *value) override;

protected:

private:
	void CreateAccountTab(UI::ViewGroup *viewGroup);
	void CreateCustomizeTab(UI::ViewGroup *viewGroup);
	void CreateDeveloperToolsTab(UI::ViewGroup *viewGroup);

	std::string password_;
};

class RetroAchievementsLeaderboardScreen : public UITabbedBaseDialogScreen {
public:
	RetroAchievementsLeaderboardScreen(const Path &gamePath, int leaderboardID);
	~RetroAchievementsLeaderboardScreen();

	const char *tag() const override { return "RetroAchievementsLeaderboardScreen"; }

	void CreateTabs() override;

	void update() override;

protected:

private:
	void CreateLeaderboardTab(UI::LinearLayout *layout, const rc_client_leaderboard_t *leaderboard);
	void FetchEntries();
	void DropRequest();
	void Poll();

	int leaderboardID_;
	bool nearMe_ = false;
	int gameDataGeneration_ = 0;

	// Keep the fetched list alive and destroy in destructor.
	rc_client_leaderboard_entry_list_t *entryList_ = nullptr;

	rc_client_leaderboard_entry_list_t *pendingEntryList_ = nullptr;

	// The callback of a request owns this. We clear the pointer when we no longer want the reply.
	struct EntriesRequest {
		RetroAchievementsLeaderboardScreen *screen;
	};
	EntriesRequest *request_ = nullptr;
};

class UIContext;

enum class AchievementRenderStyle {
	LISTED,
	UNLOCKED,
	PROGRESS_INDICATOR,
	CHALLENGE_INDICATOR,
};

void MeasureAchievement(const UIContext &dc, const rc_client_achievement_t *achievement, AchievementRenderStyle style, float *w, float *h);
void RenderAchievement(UIContext &dc, const rc_client_achievement_t *achievement, AchievementRenderStyle style, const Bounds &bounds, float alpha, float startTime, float time_s, bool hasFocus);

class AchievementView : public UI::ClickableItem {
public:
	AchievementView(const rc_client_achievement_t *achievement, UI::LayoutParams *layoutParams = nullptr)
		: UI::ClickableItem(layoutParams), achievement_(achievement), gameDataGeneration_(Achievements::GameDataGeneration()) {
		layoutParams_->height = UI::WRAP_CONTENT;  // Override the standard Item fixed height.
	}

	void Draw(UIContext &dc) override;
	void GetContentDimensions(const UIContext &dc, float &w, float &h) const override;
private:
	void ClickInternal() override;
	// The achievement is freed with the game data. Its screen rebuilds the view, but a reset can free it
	// earlier in the same frame.
	const rc_client_achievement_t *Achievement() const {
		return gameDataGeneration_ == Achievements::GameDataGeneration() ? achievement_ : nullptr;
	}
	const rc_client_achievement_t *achievement_;
	int gameDataGeneration_;
};

class GameAchievementSummaryView : public UI::Item {
public:
	GameAchievementSummaryView(u32 subsetId, UI::LayoutParams *layoutParams = nullptr) : UI::Item(layoutParams), subsetId_(subsetId) {
		layoutParams_->height = UI::WRAP_CONTENT;  // Override the standard Item fixed height.
	}

	void Draw(UIContext &dc) override;
	void GetContentDimensionsBySpec(const UIContext &dc, UI::MeasureSpec horiz, UI::MeasureSpec vert, float &w, float &h) const override;
private:
	uint32_t subsetId_;
};

class LeaderboardSummaryView : public UI::ClickableItem {
public:
	LeaderboardSummaryView(const rc_client_leaderboard_t *leaderboard, UI::LayoutParams *layoutParams = nullptr)
		: UI::ClickableItem(layoutParams), leaderboard_(leaderboard), gameDataGeneration_(Achievements::GameDataGeneration()) {
		layoutParams_->height = UI::WRAP_CONTENT;  // Override the standard Item fixed height.
	}

	void Draw(UIContext &dc) override;
	void GetContentDimensions(const UIContext &dc, float &w, float &h) const override;

private:
	// As AchievementView::Achievement().
	const rc_client_leaderboard_t *Leaderboard() const {
		return gameDataGeneration_ == Achievements::GameDataGeneration() ? leaderboard_ : nullptr;
	}
	const rc_client_leaderboard_t *leaderboard_;
	int gameDataGeneration_;
};

class LeaderboardEntryView : public UI::Item {
public:
	LeaderboardEntryView(const rc_client_leaderboard_entry_t *entry, bool isCurrentUser, UI::LayoutParams *layoutParams = nullptr)
		: UI::Item(layoutParams), entry_(entry), isCurrentUser_(isCurrentUser) {
		layoutParams_->height = UI::WRAP_CONTENT;  // Override the standard Item fixed height.
	}

	void Draw(UIContext &dc) override;
	void GetContentDimensions(const UIContext &dc, float &w, float &h) const override;

private:
	const rc_client_leaderboard_entry_t *entry_;
	bool isCurrentUser_;
};
