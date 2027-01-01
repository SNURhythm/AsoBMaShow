#include "../i18n/Localization.h"
#include "ChartFilterSortPanelView.h"

#include "../scene/play/RhythmState.h"
#include "../GameplayKeyMode.h"
#include "../settings/BuiltInNotes.h"
#include "../view/Button.h"
#include "../view/ClearLampColors.h"
#include "../view/DropdownView.h"
#include "../view/IconText.h"
#include "../view/TextInputBox.h"
#include "../view/TextView.h"
#include "../view/AppTheme.h"
#include "../rendering/ResponsiveUi.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace {

constexpr uint32_t kIconCaretUp = 0xf0d8;
constexpr uint32_t kIconCaretDown = 0xf0d7;
constexpr uint32_t kIconSquare = 0xf0c8;
constexpr uint32_t kIconSquareCheck = 0xf14a;

float filterRowHeight() {
  return rendering::compactMenuCanvasActive ? rendering::compactTouchTarget
                                            : 42.0f;
}

struct ClearMarkFilterDefinition {
  const char *label;
  int rank;
};

constexpr ClearMarkFilterDefinition kClearMarkFilters[] = {
    {"MAX", kClearTypeMaxRank},
    {"PERFECT", kClearTypePerfectRank},
    {"FULL COMBO", kClearTypeFullComboRank},
    {"EXH-CLEAR", kClearTypeExHardClearRank},
    {"H-CLEAR", kClearTypeHardClearRank},
    {"CLEAR", kClearTypeNormalClearRank},
    {"E-CLEAR", kClearTypeEasyClearRank},
    {"A-CLEAR", kClearTypeAssistedEasyClearRank},
    {"LIGHT ASSIST", kClearTypeLightAssistedEasyClearRank},
    {"FAILED", kClearTypeFailedRank},
    {"NO PLAY", kNoClearTypeRank},
};

void styleActionButton(Button *button, TextView *text, bool enabled,
                       View::ThemeColorProvider normal,
                       View::ThemeColorProvider hover,
                       View::ThemeColorProvider pressed,
                       View::ThemeColorProvider border) {
  if (button == nullptr || text == nullptr) {
    return;
  }
  button->setCornerRadius(app_theme::controlRadius());
  if (enabled) {
    button->setThemedBackgroundColors(normal, hover, pressed);
    button->setThemedBorderColors(
        [border] { return app_theme::withAlpha(border(), 150); },
        [border] { return app_theme::withAlpha(border(), 190); },
        [border] { return app_theme::withAlpha(border(), 220); });
    text->setThemedColor([normal] { return app_theme::textOn(normal()); });
  } else {
    button->setThemedBackgroundColors(
        app_theme::panelSubtle, app_theme::panelSubtle, app_theme::panelSubtle);
    button->setThemedBorderColors(app_theme::hairlineSubtle,
                                  app_theme::hairlineSubtle,
                                  app_theme::hairlineSubtle);
    text->setThemedColor(app_theme::textMuted);
  }
}

void styleOptionButton(Button *button, TextView *text, bool selected) {
  if (selected) {
    styleActionButton(button, text, true, app_theme::primaryAction,
                      app_theme::primaryActionHover,
                      app_theme::primaryActionPressed,
                      app_theme::accentBorderStrong);
  } else {
    styleActionButton(button, text, true, app_theme::control,
                      app_theme::controlHover, app_theme::controlPressed,
                      app_theme::hairlineStrong);
  }
}

void configureSortGridCell(View *view) {
  if (view == nullptr) {
    return;
  }
  view->setHeight(42.0f);
  view->setWidth(160.0f);
  view->setFlexGrow(0.0f);
  view->setFlexBasis(160.0f);
  view->setFlexShrink(0.0f);
}

void configureSortGridContent(View *view) {
  if (view == nullptr) {
    return;
  }
  view->setHeight(42.0f);
  view->setWidth(160.0f);
  view->setFlexGrow(0.0f);
  view->setFlexBasis(160.0f);
  view->setFlexShrink(0.0f);
}

void setDisplayed(View *view, bool displayed) {
  if (view == nullptr) {
    return;
  }
  view->setVisible(displayed);
  view->setDisplay(displayed ? YGDisplayFlex : YGDisplayNone);
}

TextView *makePanelLabel(const i18n::Text &text) {
  auto *label = new TextView(app_theme::font, 20);
  label->setLocalizedText(text);
  label->setThemedColor(app_theme::textSecondary);
  label->setHeight(28);
  return label;
}

View *makePanelOptionRow(float height = 42.0f) {
  auto *row = new View();
  row->setFlexDirection(FlexDirection::Row);
  row->setAlignItems(YGAlignStretch);
  row->setGap(8);
  row->setHeight(height);
  return row;
}

Button *makeCheckboxButton(const i18n::Text &label, TextView **iconOut,
                           TextView **textOut) {
  auto *button = new Button(0, 0, 118, 42);
  auto *content = new View();
  content->setFlexDirection(FlexDirection::Row);
  content->setAlignItems(YGAlignCenter);
  content->setJustifyContent(YGJustifyCenter);
  content->setPadding(Edge::Left, 8);
  content->setPadding(Edge::Right, 8);
  content->setGap(6);
  auto *icon = new TextView(ui_icons::kFontAwesomeSolidPath, 14);
  icon->setAlign(TextView::CENTER);
  icon->setVAlign(TextView::MIDDLE);
  icon->setWidth(16);
  auto *text = new TextView(app_theme::font, 14);
  text->setLocalizedText(label);
  text->setAlign(TextView::LEFT);
  text->setVAlign(TextView::MIDDLE);
  text->setOverflow(TextView::TextOverflow::Hidden);
  text->setMinWidth(0);
  text->setFlex(1.0f);
  content->addView(icon);
  content->addView(text);
  button->setContentView(content);
  button->setStyledBorderWidth(1);
  button->setCornerRadius(app_theme::controlRadius());
  button->setWidth(118);
  button->setHeight(42);
  button->setFlexShrink(0.0f);
  if (iconOut != nullptr) {
    *iconOut = icon;
  }
  if (textOut != nullptr) {
    *textOut = text;
  }
  return button;
}

std::string optionalStringId(const std::optional<std::string> &value) {
  return value.has_value() ? *value : std::string();
}

std::optional<std::string> optionalStringFromId(const std::string &id) {
  if (id.empty()) {
    return std::nullopt;
  }
  return id;
}

std::string optionalIntId(const std::optional<int> &rank) {
  return rank.has_value() ? std::to_string(*rank) : std::string();
}

std::optional<int> optionalIntFromId(const std::string &id) {
  if (id.empty()) {
    return std::nullopt;
  }
  return std::stoi(id);
}

std::vector<DropdownView::Option> keyModeOptions() {
  std::vector<DropdownView::Option> options;
  options.push_back({.id = "", .label = i18n::message("library.filter.key_mode.all.label")});
  for (const int mode : built_in_notes::kModes) {
    options.push_back({.id = std::to_string(mode), .label = gameplay::keyModeLabel(mode)});
  }
  return options;
}

std::vector<DropdownView::Option> clearMarkOptions() {
  std::vector<DropdownView::Option> options;
  options.push_back({.id = "", .label = i18n::message("library.filter.clear_mark.all.label")});
  for (const auto &filter : kClearMarkFilters) {
    options.push_back({
        .id = std::to_string(filter.rank),
        .label = filter.label,
        .leadingColor = clearLampColorForRank(filter.rank),
    });
  }
  return options;
}

std::vector<DropdownView::Option> scoreRankOptions() {
  std::vector<DropdownView::Option> options;
  options.push_back({.id = "", .label = i18n::message("library.filter.score_rank.all.label")});
  constexpr std::array<const char *, 10> kScoreRankLabels = {
      "MAX", "MAX -", "AAA", "AA", "A", "B", "C", "D", "E", "F"};
  for (const char *rank : kScoreRankLabels) {
    options.push_back({.id = rank, .label = rank});
  }
  return options;
}

std::vector<DropdownView::Option>
difficultyOptions(const std::vector<DifficultyLevelInfo> &levels) {
  std::vector<DropdownView::Option> options;
  options.push_back({.id = "", .label = i18n::message("library.filter.difficulty.all.label")});
  for (const auto &level : levels) {
    options.push_back({.id = level.level, .label = level.level});
  }
  return options;
}

std::optional<int>
effectiveClearMarkRank(const ChartFilterPanelView::State &state) {
  if (state.effectiveClearMarkRank.has_value()) {
    return state.effectiveClearMarkRank;
  }
  return state.filters.clearMarkRank;
}

} // namespace

ChartFilterPanelView::ChartFilterPanelView(Callbacks callbacks, OverlayPortal *portal)
    : ScrollView(), callbacks(std::move(callbacks)), overlayPortal(portal) {
  // Reserve room for the search row and chart list even in short landscape
  // windows. Controls retain their touch sizes inside the scrolling content.
  YGNodeStyleSetMaxHeightPercent(getNode(), 50.0f);
  setMinHeight(0);
  setFlexShrink(1.0f);
  setVisible(false);
  setHeight(0);
  content = new View();
  content->setFlexDirection(FlexDirection::Column);
  content->setAlignItems(YGAlignStretch);
  content->setGap(10);
  buildStaticContent();
  setContentView(content);
}

void ChartFilterPanelView::buildStaticContent() {
  auto configureDropdown = [](DropdownView *dropdown) {
    if (dropdown == nullptr) {
      return;
    }
    dropdown->setHeight(filterRowHeight());
  };

  content->addView(makePanelLabel(i18n::message("library.filter_sort.key_mode.label")));
  keyModeRow = makePanelOptionRow();
  keyModeDropdown = new DropdownView({
      .onOpenChanged = [this](bool open) {
        if (callbacks.onKeyModeDropdownChanged) callbacks.onKeyModeDropdownChanged(open);
      },
      .onOptionSelected = [this](const std::string &id) {
        if (callbacks.onKeyModeChanged) callbacks.onKeyModeChanged(optionalIntFromId(id));
      },
  }, overlayPortal);
  configureDropdown(keyModeDropdown);
  keyModeRow->addView(keyModeDropdown);
  content->addView(keyModeRow);

  clearMarkLabel = makePanelLabel(i18n::message("library.filter_sort.clear_mark.label"));
  content->addView(clearMarkLabel);
  clearMarkRow = makePanelOptionRow();
  clearMarkDropdown = new DropdownView({
      .onOpenChanged =
          [this](bool open) {
            if (callbacks.onClearMarkDropdownChanged) {
              callbacks.onClearMarkDropdownChanged(open);
            }
          },
      .onOptionSelected =
          [this](const std::string &id) {
            if (callbacks.onClearMarkChanged) {
              callbacks.onClearMarkChanged(optionalIntFromId(id));
            }
          },
  }, overlayPortal);
  configureDropdown(clearMarkDropdown);
  clearMarkRow->addView(clearMarkDropdown);
  clearMarkOrAboveButton = makeCheckboxButton(i18n::message("library.filter_sort.above.label"), &clearMarkOrAboveIcon,
                                              &clearMarkOrAboveText);
  clearMarkOrAboveButton->setOnClickListener([this]() {
    if (!currentState.filters.clearMarkRank.has_value()) {
      return;
    }
    const bool next = !currentState.filters.clearMarkOrAbove;
    if (callbacks.onClearMarkRangeChanged) {
      callbacks.onClearMarkRangeChanged(next, false);
    }
  });
  clearMarkRow->addView(clearMarkOrAboveButton);
  clearMarkOrBelowButton = makeCheckboxButton(i18n::message("library.filter_sort.below.label"), &clearMarkOrBelowIcon,
                                              &clearMarkOrBelowText);
  clearMarkOrBelowButton->setOnClickListener([this]() {
    if (!currentState.filters.clearMarkRank.has_value()) {
      return;
    }
    const bool next = !currentState.filters.clearMarkOrBelow;
    if (callbacks.onClearMarkRangeChanged) {
      callbacks.onClearMarkRangeChanged(false, next);
    }
  });
  clearMarkRow->addView(clearMarkOrBelowButton);
  content->addView(clearMarkRow);

  content->addView(makePanelLabel(i18n::message("library.filter_sort.score_rank.label")));
  scoreRankRow = makePanelOptionRow();
  scoreRankDropdown = new DropdownView({
      .onOpenChanged =
          [this](bool open) {
            if (callbacks.onScoreRankDropdownChanged) {
              callbacks.onScoreRankDropdownChanged(open);
            }
          },
      .onOptionSelected =
          [this](const std::string &id) {
            if (callbacks.onScoreRankChanged) {
              callbacks.onScoreRankChanged(optionalStringFromId(id));
            }
          },
  }, overlayPortal);
  configureDropdown(scoreRankDropdown);
  scoreRankRow->addView(scoreRankDropdown);
  scoreRankOrAboveButton = makeCheckboxButton(i18n::message("library.filter_sort.above.label"), &scoreRankOrAboveIcon,
                                              &scoreRankOrAboveText);
  scoreRankOrAboveButton->setOnClickListener([this]() {
    if (!currentState.filters.scoreRank.has_value()) {
      return;
    }
    const bool next = !currentState.filters.scoreRankOrAbove;
    if (callbacks.onScoreRankRangeChanged) {
      callbacks.onScoreRankRangeChanged(next, false);
    }
  });
  scoreRankRow->addView(scoreRankOrAboveButton);
  scoreRankOrBelowButton = makeCheckboxButton(i18n::message("library.filter_sort.below.label"), &scoreRankOrBelowIcon,
                                              &scoreRankOrBelowText);
  scoreRankOrBelowButton->setOnClickListener([this]() {
    if (!currentState.filters.scoreRank.has_value()) {
      return;
    }
    const bool next = !currentState.filters.scoreRankOrBelow;
    if (callbacks.onScoreRankRangeChanged) {
      callbacks.onScoreRankRangeChanged(false, next);
    }
  });
  scoreRankRow->addView(scoreRankOrBelowButton);
  content->addView(scoreRankRow);

  bpmRangeLabel = makePanelLabel(i18n::message("library.filter_sort.bpm_range.label"));
  content->addView(bpmRangeLabel);
  auto *bpmRow = makePanelOptionRow(48);
  auto makeBpmLabel = [](const i18n::Text &label) {
    auto *text = new TextView(app_theme::font, 18);
    text->setLocalizedText(label);
    text->setThemedColor(app_theme::textSecondary);
    text->setWidth(44);
    text->setVAlign(TextView::MIDDLE);
    return text;
  };
  bpmMinBox = new TextInputBox(app_theme::font, 24);
  bpmMinBox->setHeight(48);
  bpmMinBox->setFlex(1);
  bpmMinBox->setThemedBackgroundColor(app_theme::mainMenuSurface);
  bpmMinBox->setCornerRadius(app_theme::controlRadius());
  bpmMinBox->setThemedBorderColor(app_theme::hairlineSubtle);
  bpmMinBox->setBorderWidth(1);
  bpmMinBox->setVAlign(TextView::MIDDLE);
  bpmMinBox->setThemedColor(app_theme::textPrimary);
  bpmMinBox->onTextChanged([this](const std::string &text) {
    if (callbacks.onBpmMinChanged) {
      callbacks.onBpmMinChanged(text);
    }
  });
  bpmMinBox->onSubmit([this](const std::string &text) {
    if (callbacks.onBpmMinChanged) {
      callbacks.onBpmMinChanged(text);
    }
  });

  bpmMaxBox = new TextInputBox(app_theme::font, 24);
  bpmMaxBox->setHeight(48);
  bpmMaxBox->setFlex(1);
  bpmMaxBox->setThemedBackgroundColor(app_theme::mainMenuSurface);
  bpmMaxBox->setCornerRadius(app_theme::controlRadius());
  bpmMaxBox->setThemedBorderColor(app_theme::hairlineSubtle);
  bpmMaxBox->setBorderWidth(1);
  bpmMaxBox->setVAlign(TextView::MIDDLE);
  bpmMaxBox->setThemedColor(app_theme::textPrimary);
  bpmMaxBox->onTextChanged([this](const std::string &text) {
    if (callbacks.onBpmMaxChanged) {
      callbacks.onBpmMaxChanged(text);
    }
  });
  bpmMaxBox->onSubmit([this](const std::string &text) {
    if (callbacks.onBpmMaxChanged) {
      callbacks.onBpmMaxChanged(text);
    }
  });

  bpmRow->addView(makeBpmLabel(i18n::message("library.filter.bpm.min.label")));
  bpmRow->addView(bpmMinBox);
  bpmRow->addView(makeBpmLabel(i18n::message("library.filter.bpm.max.label")));
  bpmRow->addView(bpmMaxBox);
  content->addView(bpmRow);

  difficultyContent = new View();
  difficultyContent->setFlexDirection(FlexDirection::Column);
  difficultyContent->setAlignItems(YGAlignStretch);
  difficultyContent->setGap(8);
  difficultyContent->setVisible(false);
  difficultyContent->setHeight(0);
  difficultyContent->addView(makePanelLabel(i18n::message("library.filter_sort.difficulty_range.label")));
  difficultyRow = makePanelOptionRow();
  difficultyMinDropdown = new DropdownView({
      .onOpenChanged =
          [this](bool open) {
            if (callbacks.onDifficultyDropdownChanged) {
              callbacks.onDifficultyDropdownChanged(true, open);
            }
          },
      .onOptionSelected =
          [this](const std::string &id) {
            if (callbacks.onDifficultyMinChanged) {
              callbacks.onDifficultyMinChanged(optionalStringFromId(id));
            }
          },
  }, overlayPortal);
  configureDropdown(difficultyMinDropdown);
  difficultyMaxDropdown = new DropdownView({
      .onOpenChanged =
          [this](bool open) {
            if (callbacks.onDifficultyDropdownChanged) {
              callbacks.onDifficultyDropdownChanged(false, open);
            }
          },
      .onOptionSelected =
          [this](const std::string &id) {
            if (callbacks.onDifficultyMaxChanged) {
              callbacks.onDifficultyMaxChanged(optionalStringFromId(id));
            }
          },
  }, overlayPortal);
  configureDropdown(difficultyMaxDropdown);
  difficultyRow->addView(difficultyMinDropdown);
  difficultyRow->addView(difficultyMaxDropdown);
  difficultyContent->addView(difficultyRow);
  content->addView(difficultyContent);
}

void ChartFilterPanelView::refresh(const State &state, bool open) {
  currentState = state;
  if (!open) {
    bpmMinBox->endEditing();
    bpmMaxBox->endEditing();
    currentState.keyModeDropdownOpen = false;
    currentState.clearMarkDropdownOpen = false;
    currentState.scoreRankDropdownOpen = false;
    currentState.difficultyMinDropdownOpen = false;
    currentState.difficultyMaxDropdownOpen = false;
  }
  const bool validMin = chart_record_filters::parseBpmLimit(state.bpmMinText).valid;
  const bool validMax = chart_record_filters::parseBpmLimit(state.bpmMaxText).valid;
  bpmRangeLabel->setLocalizedText(i18n::message(validMin && validMax
      ? "library.filter_sort.bpm_range.label" : "library.filter_sort.bpm_invalid.label"));
  bpmRangeLabel->setThemedColor(validMin && validMax ? app_theme::textSecondary : app_theme::coral);
  bpmMinBox->setThemedBorderColor(validMin ? app_theme::hairlineSubtle : app_theme::coral);
  bpmMaxBox->setThemedBorderColor(validMax ? app_theme::hairlineSubtle : app_theme::coral);
  if (bpmMinBox != nullptr && bpmMinBox->getText() != state.bpmMinText) {
    bpmMinBox->setEditingText(state.bpmMinText);
  }
  if (bpmMaxBox != nullptr && bpmMaxBox->getText() != state.bpmMaxText) {
    bpmMaxBox->setEditingText(state.bpmMaxText);
  }
  refreshDropdowns(currentState);
  refreshRangeButtons(state);
  setVisible(open);
  setDisplay(open ? YGDisplayFlex : YGDisplayNone);
  setZIndex(open ? 100 : 0);
  refreshLayoutDensity();
}

void ChartFilterPanelView::onLayout() {
  if (difficultyMaxDropdown != nullptr && lastRowHeight != filterRowHeight()) {
    refreshLayoutDensity();
  }
  ScrollView::onLayout();
}

bool ChartFilterPanelView::handleEventsImpl(SDL_Event &event) {
  // ScrollView does not forward outside presses to its content, but portal
  // popups still need them to dismiss before another control handles the press.
  for (auto *dropdown : {keyModeDropdown, clearMarkDropdown, scoreRankDropdown,
                         difficultyMinDropdown, difficultyMaxDropdown}) {
    dropdown->dismissOnOutsidePress(event);
  }
  return ScrollView::handleEventsImpl(event);
}

void ChartFilterPanelView::refreshLayoutDensity() {
  View::LayoutBatchScope batch;
  lastRowHeight = filterRowHeight();
  for (auto *row : {keyModeRow, clearMarkRow, scoreRankRow, difficultyRow}) {
    row->setHeight(lastRowHeight);
  }
  for (auto *dropdown : {keyModeDropdown, clearMarkDropdown, scoreRankDropdown,
                         difficultyMinDropdown, difficultyMaxDropdown}) {
    dropdown->setHeight(lastRowHeight);
    // Keep compact triggers shrinkable; the popup retains its preferred width.
    dropdown->setTriggerWidth(rendering::compactMenuCanvasActive
                                  ? DropdownView::kDefaultWidth : 0.0f);
  }
  for (auto *button : {clearMarkOrAboveButton, clearMarkOrBelowButton,
                       scoreRankOrAboveButton, scoreRankOrBelowButton}) {
    button->setHeight(lastRowHeight);
  }
  const bool showDifficulty = currentState.difficultyRangeEnabled &&
                              !currentState.difficultyLevels.empty();
  difficultyContent->setHeight(showDifficulty ? 36.0f + lastRowHeight : 0.0f);
  const float height = getVisible() ? preferredHeight(currentState) : 0.0f;
  content->setHeight(height);
  setHeight(height);
  refreshContentLayout();
}

void ChartFilterPanelView::refreshDropdowns(const State &state) {
  keyModeDropdown->refresh({
      .selectedId = optionalIntId(state.filters.keyMode),
      .options = keyModeOptions(),
      .open = state.keyModeDropdownOpen,
  });
  keyModeRow->setZIndex(state.keyModeDropdownOpen ? 100 : 0);
  if (clearMarkDropdown != nullptr) {
    clearMarkDropdown->refresh({
        .selectedId = optionalIntId(state.filters.clearMarkRank),
        .options = clearMarkOptions(),
        .open = state.clearMarkFilterVisible && state.clearMarkDropdownOpen,
        .enabled = state.clearMarkFilterVisible,
    });
  }
  setDisplayed(clearMarkLabel, state.clearMarkFilterVisible);
  setDisplayed(clearMarkRow, state.clearMarkFilterVisible);
  if (clearMarkRow != nullptr) {
    clearMarkRow->setZIndex(
        state.clearMarkFilterVisible && state.clearMarkDropdownOpen ? 100 : 0);
  }
  const bool scoreRankEnabled =
      chart_record_filters::scoreRankFilterEnabled(
          effectiveClearMarkRank(state));
  if (scoreRankDropdown != nullptr) {
    scoreRankDropdown->refresh({
        .selectedId = optionalStringId(state.filters.scoreRank),
        .options = scoreRankOptions(),
        .open = scoreRankEnabled && state.scoreRankDropdownOpen,
        .enabled = scoreRankEnabled,
    });
  }
  if (scoreRankRow != nullptr) {
    scoreRankRow->setZIndex(scoreRankEnabled && state.scoreRankDropdownOpen
                                ? 100
                                : 0);
  }

  const bool showDifficulty =
      state.difficultyRangeEnabled && !state.difficultyLevels.empty();
  const bool difficultyDropdownOpen =
      showDifficulty &&
      (state.difficultyMinDropdownOpen || state.difficultyMaxDropdownOpen);
  if (difficultyContent != nullptr) {
    difficultyContent->setVisible(showDifficulty);
    difficultyContent->setZIndex(difficultyDropdownOpen ? 100 : 0);
  }
  if (difficultyRow != nullptr) {
    difficultyRow->setZIndex(difficultyDropdownOpen ? 100 : 0);
  }
  const auto options = difficultyOptions(state.difficultyLevels);
  if (difficultyMinDropdown != nullptr) {
    difficultyMinDropdown->refresh({
        .label = i18n::message("library.filter.difficulty.min.label"),
        .selectedId = optionalStringId(state.filters.difficultyMinLevel),
        .options = options,
        .open = showDifficulty && state.difficultyMinDropdownOpen,
    });
  }
  if (difficultyMaxDropdown != nullptr) {
    difficultyMaxDropdown->refresh({
        .label = i18n::message("library.filter.difficulty.max.label"),
        .selectedId = optionalStringId(state.filters.difficultyMaxLevel),
        .options = options,
        .open = showDifficulty && state.difficultyMaxDropdownOpen,
    });
  }
}

void ChartFilterPanelView::refreshRangeButtons(const State &state) {
  auto refreshButton = [](Button *button, TextView *icon, TextView *text,
                          bool enabled, bool selected) {
    if (icon != nullptr) {
      icon->setText(ui_icons::textForCodepoint(selected ? kIconSquareCheck
                                                        : kIconSquare));
      if (selected) {
        icon->setThemedColor(
            [] { return app_theme::textOn(app_theme::primaryAction()); });
      } else {
        icon->setThemedColor(app_theme::textMuted);
      }
    }
    styleActionButton(
        button, text, enabled,
        selected ? app_theme::primaryAction : app_theme::control,
        selected ? app_theme::primaryActionHover : app_theme::controlHover,
        selected ? app_theme::primaryActionPressed : app_theme::controlPressed,
        selected ? app_theme::accentBorderStrong : app_theme::hairlineStrong);
  };

  const bool clearEnabled = state.filters.clearMarkRank.has_value();
  refreshButton(clearMarkOrAboveButton, clearMarkOrAboveIcon,
                clearMarkOrAboveText, clearEnabled,
                clearEnabled && state.filters.clearMarkOrAbove);
  refreshButton(clearMarkOrBelowButton, clearMarkOrBelowIcon,
                clearMarkOrBelowText, clearEnabled,
                clearEnabled && !state.filters.clearMarkOrAbove &&
                    state.filters.clearMarkOrBelow);

  const bool scoreEnabled =
      chart_record_filters::scoreRankFilterEnabled(
          effectiveClearMarkRank(state)) &&
      state.filters.scoreRank.has_value();
  refreshButton(scoreRankOrAboveButton, scoreRankOrAboveIcon,
                scoreRankOrAboveText, scoreEnabled,
                scoreEnabled && state.filters.scoreRankOrAbove);
  refreshButton(scoreRankOrBelowButton, scoreRankOrBelowIcon,
                scoreRankOrBelowText, scoreEnabled,
                scoreEnabled && !state.filters.scoreRankOrAbove &&
                    state.filters.scoreRankOrBelow);
}

float ChartFilterPanelView::preferredHeight(const State &state) const {
  constexpr float kBaseHeight = 366.0f;
  constexpr float kClearMarkGroupHeight = 90.0f;
  const float rowGrowth = filterRowHeight() - 42.0f;
  float height = kBaseHeight + 3.0f * rowGrowth;
  if (!state.clearMarkFilterVisible) {
    height -= kClearMarkGroupHeight + rowGrowth;
  }
  if (state.difficultyRangeEnabled && !state.difficultyLevels.empty()) {
    height += 78.0f + rowGrowth;
  }
  return std::max(0.0f, height);
}

ChartSortPanelView::ChartSortPanelView(Callbacks callbacks)
    : View(), callbacks(std::move(callbacks)) {
  setFlexDirection(FlexDirection::Column);
  setAlignItems(YGAlignStretch);
  setGap(10);
  setVisible(false);
  setHeight(0);
  buildContent();
}

void ChartSortPanelView::buildContent() {
  addView(makePanelLabel(i18n::message("library.filter_sort.sort.label")));
  View *row = nullptr;
  size_t index = 0;
  auto addGridCell = [&](View *cell) {
    if (index % 3 == 0) {
      row = makePanelOptionRow();
      sortGridRows.push_back(row);
      addView(row);
    }
    if (row != nullptr) {
      row->addView(cell);
    }
    ++index;
  };
  auto makeSortCell = [](View *content) {
    auto *cell = new View();
    cell->setFlexDirection(FlexDirection::Row);
    cell->setAlignItems(YGAlignStretch);
    configureSortGridCell(cell);
    configureSortGridContent(content);
    cell->addView(content);
    return cell;
  };
  auto makeSortButton = [this, makeSortCell](const i18n::Text &label,
                                             ChartRecordSortCriterion criterion) {
    auto *button = new Button(0, 0, 160, 42);
    auto *content = new View();
    content->setFlexDirection(FlexDirection::Row);
    content->setAlignItems(YGAlignCenter);
    content->setJustifyContent(YGJustifyCenter);
    content->setGap(6);
    auto *text = new TextView(app_theme::font, 14);
    text->setLocalizedText(label);
    text->setAlign(TextView::CENTER);
    text->setVAlign(TextView::MIDDLE);
    text->setMinWidth(0);
    auto *icon = new TextView(ui_icons::kFontAwesomeSolidPath, 13);
    icon->setText("");
    icon->setAlign(TextView::CENTER);
    icon->setVAlign(TextView::MIDDLE);
    icon->setWidth(16);
    content->addView(text);
    content->addView(icon);
    button->setContentView(content);
    button->setStyledBorderWidth(1);
    button->setCornerRadius(app_theme::controlRadius());
    button->setHeight(42);
    button->setOnClickListener([this, criterion]() {
      if (criterion == ChartRecordSortCriterion::Difficulty &&
          !difficultySortEnabled) {
        return;
      }
      if (callbacks.onSortChanged) {
        callbacks.onSortChanged(criterion);
      }
    });
    auto *cell = makeSortCell(button);
    SortButton item{
        .cell = cell,
        .button = button,
        .text = text,
        .icon = icon,
        .label = label,
        .criterion = criterion,
    };
    sortButtons.push_back(item);
    return item;
  };

  for (const auto &option : kSortOptions) {
    const SortButton sortButton =
        makeSortButton(i18n::message(option.labelKey), option.criterion);
    if (option.criterion == ChartRecordSortCriterion::Difficulty) {
      difficultySortCell = sortButton.cell;
      difficultySortButton = sortButton.button;
    }
    addGridCell(sortButton.cell);
  }
  setDisplayed(difficultySortCell, false);
  setDisplayed(difficultySortButton, false);
}

void ChartSortPanelView::refresh(const State &state, bool open) {
  refreshButtons(state);
  setVisible(open);
  setDisplay(open ? YGDisplayFlex : YGDisplayNone);
  setZIndex(open ? 100 : 0);
  setHeight(open ? 184.0f : 0.0f);
}

void ChartSortPanelView::onLayout() { syncSortGridColumnWidths(); }

void ChartSortPanelView::refreshButtons(const State &state) {
  difficultySortEnabled = state.difficultySortEnabled;
  syncSortGridColumnWidths();
  for (const auto &item : sortButtons) {
    if (item.criterion == ChartRecordSortCriterion::Difficulty &&
        !difficultySortEnabled) {
      setDisplayed(item.cell, false);
      setDisplayed(item.button, false);
      continue;
    }
    setDisplayed(item.cell, true);
    setDisplayed(item.button, true);
    if (item.text != nullptr) {
      item.text->setLocalizedText(item.label);
    }

    const bool selected = item.criterion == state.sort.criterion;
    styleOptionButton(item.button, item.text, selected);
    if (item.icon == nullptr) {
      continue;
    }
    if (selected && item.criterion != ChartRecordSortCriterion::Default) {
      item.icon->setText(ui_icons::textForCodepoint(
          state.sort.direction == ChartRecordSortDirection::Ascending
              ? kIconCaretUp
              : kIconCaretDown));
      item.icon->setThemedColor(
          [] { return app_theme::textOn(app_theme::primaryAction()); });
    } else {
      item.icon->setText("");
      item.icon->setThemedColor(app_theme::textMuted);
    }
  }
}

void ChartSortPanelView::syncSortGridColumnWidths() {
  constexpr float kColumns = 3.0f;
  constexpr float kColumnGap = 8.0f;
  const float panelWidth = static_cast<float>(getWidth());
  if (!std::isfinite(panelWidth) || panelWidth <= 0.0f) {
    return;
  }

  const float columnWidth =
      std::max(0.0f, (panelWidth - kColumnGap * (kColumns - 1.0f)) / kColumns);
  if (std::abs(columnWidth - lastSortGridWidth) <= 0.5f) {
    return;
  }
  lastSortGridWidth = columnWidth;

  for (auto *row : sortGridRows) {
    if (row == nullptr) {
      continue;
    }
    row->setWidth(panelWidth);
    row->setFlexShrink(0.0f);
  }

  for (const auto &item : sortButtons) {
    if (item.cell != nullptr) {
      item.cell->setWidth(columnWidth);
      item.cell->setFlexGrow(0.0f);
      item.cell->setFlexBasis(columnWidth);
      item.cell->setFlexShrink(0.0f);
    }
    if (item.button != nullptr) {
      item.button->setWidth(columnWidth);
      item.button->setFlexGrow(0.0f);
      item.button->setFlexBasis(columnWidth);
      item.button->setFlexShrink(0.0f);
    }
  }
}
