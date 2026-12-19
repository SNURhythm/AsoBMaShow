#pragma once

#include "../ChartRecordFilters.h"
#include "../i18n/Localization.h"
#include "../repositories/ChartRepository.h"
#include "../view/View.h"
#include "../view/ScrollView.h"

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <vector>

class Button;
class DropdownView;
class TextInputBox;
class TextView;
class OverlayPortal;

class ChartFilterPanelView : public ScrollView {
public:
  struct State {
    ChartRecordFilters filters;
    std::string bpmMinText;
    std::string bpmMaxText;
    bool clearMarkFilterVisible = true;
    std::optional<int> effectiveClearMarkRank;
    bool keyModeDropdownOpen = false;
    bool clearMarkDropdownOpen = false;
    bool scoreRankDropdownOpen = false;
    bool difficultyRangeEnabled = false;
    bool difficultyMinDropdownOpen = false;
    bool difficultyMaxDropdownOpen = false;
    std::vector<DifficultyLevelInfo> difficultyLevels;
  };

  struct Callbacks {
    std::function<void(std::optional<int>)> onKeyModeChanged;
    std::function<void(bool)> onKeyModeDropdownChanged;
    std::function<void(std::optional<int>)> onClearMarkChanged;
    std::function<void(std::optional<std::string>)> onScoreRankChanged;
    std::function<void(const std::string &)> onBpmMinChanged;
    std::function<void(const std::string &)> onBpmMaxChanged;
    std::function<void(std::optional<std::string>)> onDifficultyMinChanged;
    std::function<void(std::optional<std::string>)> onDifficultyMaxChanged;
    std::function<void(bool)> onClearMarkDropdownChanged;
    std::function<void(bool)> onScoreRankDropdownChanged;
    std::function<void(bool, bool)> onClearMarkRangeChanged;
    std::function<void(bool, bool)> onScoreRankRangeChanged;
    std::function<void(bool, bool)> onDifficultyDropdownChanged;
  };

  explicit ChartFilterPanelView(Callbacks callbacks, OverlayPortal *portal = nullptr);

  void refresh(const State &state, bool open);
  [[nodiscard]] TextInputBox *focusedInput() const;

private:
  Callbacks callbacks;
  OverlayPortal *overlayPortal = nullptr;
  View *content = nullptr;
  State currentState;
  View *keyModeRow = nullptr;
  DropdownView *keyModeDropdown = nullptr;
  TextView *clearMarkLabel = nullptr;
  View *clearMarkRow = nullptr;
  View *scoreRankRow = nullptr;
  DropdownView *clearMarkDropdown = nullptr;
  DropdownView *scoreRankDropdown = nullptr;
  Button *clearMarkOrAboveButton = nullptr;
  TextView *clearMarkOrAboveIcon = nullptr;
  TextView *clearMarkOrAboveText = nullptr;
  Button *clearMarkOrBelowButton = nullptr;
  TextView *clearMarkOrBelowIcon = nullptr;
  TextView *clearMarkOrBelowText = nullptr;
  Button *scoreRankOrAboveButton = nullptr;
  TextView *scoreRankOrAboveIcon = nullptr;
  TextView *scoreRankOrAboveText = nullptr;
  Button *scoreRankOrBelowButton = nullptr;
  TextView *scoreRankOrBelowIcon = nullptr;
  TextView *scoreRankOrBelowText = nullptr;
  DropdownView *difficultyMinDropdown = nullptr;
  DropdownView *difficultyMaxDropdown = nullptr;
  TextInputBox *bpmMinBox = nullptr;
  TextInputBox *bpmMaxBox = nullptr;
  View *difficultyContent = nullptr;
  View *difficultyRow = nullptr;
  float lastRowHeight = -1.0f;

  void onLayout() override;
  bool handleEventsImpl(SDL_Event &event) override;
  void buildStaticContent();
  void refreshLayoutDensity();
  void refreshDropdowns(const State &state);
  void refreshRangeButtons(const State &state);
  [[nodiscard]] float preferredHeight(const State &state) const;
};

class ChartSortPanelView : public View {
public:
  struct State {
    ChartRecordSortState sort;
    bool difficultySortEnabled = false;
  };

  struct Callbacks {
    std::function<void(ChartRecordSortCriterion)> onSortChanged;
  };

  explicit ChartSortPanelView(Callbacks callbacks);

  void refresh(const State &state, bool open);

private:
  struct SortOptionDefinition {
    const char *labelKey = "";
    ChartRecordSortCriterion criterion = ChartRecordSortCriterion::Default;
  };

  inline static constexpr std::array<SortOptionDefinition, 8> kSortOptions = {{
      {.labelKey = "library.sort.default.label", .criterion = ChartRecordSortCriterion::Default},
      {.labelKey = "library.sort.clear_mark.label", .criterion = ChartRecordSortCriterion::ClearMark},
      {.labelKey = "library.sort.rate.label", .criterion = ChartRecordSortCriterion::Rate},
      {.labelKey = "library.sort.title.label", .criterion = ChartRecordSortCriterion::Title},
      {.labelKey = "library.sort.min_bpm.label", .criterion = ChartRecordSortCriterion::MinBpm},
      {.labelKey = "library.sort.max_bpm.label", .criterion = ChartRecordSortCriterion::MaxBpm},
      {.labelKey = "library.sort.main_bpm.label", .criterion = ChartRecordSortCriterion::MainBpm},
      {.labelKey = "library.sort.difficulty.label", .criterion = ChartRecordSortCriterion::Difficulty},
  }};

  struct SortButton {
    View *cell = nullptr;
    Button *button = nullptr;
    TextView *text = nullptr;
    TextView *icon = nullptr;
    i18n::Text label;
    ChartRecordSortCriterion criterion = ChartRecordSortCriterion::Default;
  };

  Callbacks callbacks;
  std::vector<SortButton> sortButtons;
  std::vector<View *> sortGridRows;
  View *difficultySortCell = nullptr;
  Button *difficultySortButton = nullptr;
  bool difficultySortEnabled = false;
  float lastSortGridWidth = -1.0f;

  void onLayout() override;
  void buildContent();
  void refreshButtons(const State &state);
  void syncSortGridColumnWidths();
};
