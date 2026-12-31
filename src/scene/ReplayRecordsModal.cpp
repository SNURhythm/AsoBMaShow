#include "../rendering/ResponsiveUi.h"
#include "../rendering/UiSafeArea.h"
#include "../view/ActionButtonContent.h"
#include "../i18n/Localization.h"
#include "ReplayRecordsModal.h"

#include "../PlayOptionUtils.h"
#include "../rendering/common.h"
#include "../view/BlockingOverlayView.h"
#include "../view/Button.h"
#include "../view/IconText.h"
#include "../view/ResultRecordListView.h"
#include "../view/ScrollView.h"
#include "../view/TextView.h"
#include "../view/AppTheme.h"
#include "../view/View.h"
#include "RemoteResultRecallController.h"
#include "../ReplayVideoExporter.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <string_view>
#include <utility>

namespace {

constexpr const char *kFontPath = app_theme::font;
constexpr uint32_t kIconXmark = 0xf00d;
constexpr uint32_t kIconFilter = 0xf0b0;
constexpr uint32_t kIconShare = 0xf1e0;
constexpr uint32_t kIconTrash = 0xf1f8;

struct ClearMarkFilterDefinition {
  const char *label;
  int rank;
};

constexpr ClearMarkFilterDefinition kDifficultyClearMarkFilters[] = {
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

TextView *makeText(i18n::Text text, int size,
                   View::ThemeColorProvider color) {
  auto *view = new TextView(size >= 26 ? app_theme::boldFont : kFontPath, size);
  view->setLocalizedText(text);
  view->setThemedColor(std::move(color));
  view->setVAlign(TextView::MIDDLE);
  view->setWrap(true);
  return view;
}

void styleThemedActionButton(Button *button, TextView *text, bool enabled,
                             View::ThemeColorProvider normal,
                             View::ThemeColorProvider hover,
                             View::ThemeColorProvider pressed,
                             View::ThemeColorProvider border) {
  if (button == nullptr || text == nullptr) {
    return;
  }
  button->setEnabled(enabled);
  button->setCornerRadius(app_theme::controlRadius());
  if (enabled) {
    button->setThemedBackgroundColors(normal, hover, pressed);
    button->setThemedBorderColors(
        [border] { return app_theme::withAlpha(border(), 150); },
        [border] { return app_theme::withAlpha(border(), 190); },
        [border] { return app_theme::withAlpha(border(), 220); });
    text->setThemedColor([normal] { return app_theme::textOn(normal()); });
    action_button::setIconColor(button, [normal] { return app_theme::textOn(normal()); });
  } else {
    button->setThemedBackgroundColors(
        app_theme::panelSubtle, app_theme::panelSubtle, app_theme::panelSubtle);
    button->setThemedBorderColors(app_theme::hairlineSubtle,
                                  app_theme::hairlineSubtle,
                                  app_theme::hairlineSubtle);
    text->setThemedColor(app_theme::textMuted);
    action_button::setIconColor(button, app_theme::textMuted);
  }
}

void styleOptionButton(Button *button, TextView *text, bool selected) {
  if (selected) {
    styleThemedActionButton(button, text, true, app_theme::primaryAction,
                            app_theme::primaryActionHover,
                            app_theme::primaryActionPressed,
                            app_theme::accentBorderStrong);
  } else {
    styleThemedActionButton(button, text, true, app_theme::control,
                            app_theme::controlHover, app_theme::controlPressed,
                            app_theme::hairlineStrong);
  }
}

TextView *makeModalLabel(const i18n::Text &text) {
  auto *label = new TextView(kFontPath, 20);
  label->setLocalizedText(text);
  label->setThemedColor(app_theme::textSecondary);
  label->setHeight(28);
  return label;
}

View *makeModalOptionRow(float height = 58.0f) {
  auto *row = new View();
  row->setFlexDirection(FlexDirection::Row);
  row->setAlignItems(YGAlignStretch);
  row->setGap(12);
  row->setHeight(height);
  return row;
}

Button *makeModalButton(const i18n::Text &label, int fontSize,
                        TextView **textOut = nullptr, uint32_t glyph = 0) {
  auto *button = new Button(0, 0, 160, glyph ? 72 : 58);
  auto *text = new TextView(kFontPath, fontSize);
  text->setLocalizedText(label);
  text->setAlign(TextView::CENTER);
  text->setVAlign(TextView::MIDDLE);
  button->setContentView(glyph ? action_button::makeContent(text, glyph) : text);
  button->setStyledBorderWidth(1);
  button->setCornerRadius(app_theme::controlRadius());
  if (textOut != nullptr) {
    *textOut = text;
  }
  return button;
}

Button *makeModalIconButton(uint32_t iconCodepoint, int fontSize,
                            TextView **textOut = nullptr) {
  auto *button = new Button(0, 0, 54, 54);
  auto *text = new TextView(ui_icons::kFontAwesomeSolidPath, fontSize);
  text->setText(ui_icons::textForCodepoint(iconCodepoint));
  text->setAlign(TextView::CENTER);
  text->setVAlign(TextView::MIDDLE);
  text->setOverflow(TextView::TextOverflow::Hidden);
  button->setContentView(text);
  button->setStyledBorderWidth(1);
  button->setCornerRadius(app_theme::controlRadius());
  if (textOut != nullptr) {
    *textOut = text;
  }
  return button;
}

Color modalPanelBorder() {
  return app_theme::hairlineStrong();
}

} // namespace

std::unique_ptr<ReplayRecordsModal>
ReplayRecordsModal::Create(View *parent,
                           ReplayRecordsModalCallbacks callbacks) {
  if (parent == nullptr) {
    return nullptr;
  }
  auto modal = std::unique_ptr<ReplayRecordsModal>(new ReplayRecordsModal());
  modal->callbacks_ = std::move(callbacks);

  const auto safe = rendering::uiSafeAreaInsets();
  const bool phone = rendering::compactMenuCanvasActive;
  const float kModalPanelWidth = phone ? std::min(760.0f,
      static_cast<float>(rendering::window_width - safe.left - safe.right - 24)) : 760.0f;
  const float kModalPanelHeight = phone ? std::min(660.0f,
      static_cast<float>(rendering::window_height - safe.top - safe.bottom - 24)) : 660.0f;
  constexpr float kModalPanelPadding = 22.0f;
  const float kModalContentWidth =
      kModalPanelWidth - kModalPanelPadding * 2.0f - 2.0f;
  const float kModalContentHeight = phone ? std::max(80.0f, kModalPanelHeight - 206) : 462.0f;

  auto *root = new BlockingOverlayView(0, 0, rendering::window_width,
                                       rendering::window_height);
  root->setPositionType(YGPositionTypeAbsolute);
  root->setPosition(Edge::Left, 0);
  root->setPosition(Edge::Top, 0);
  root->setZIndex(1000);
  root->setVisible(false);
  root->setFlexDirection(FlexDirection::Column);
  root->setAlignItems(YGAlignCenter);
  root->setJustifyContent(YGJustifyCenter);
  root->setThemedBackgroundColor(app_theme::scrim);

  auto *panel = new View();
  panel->setName("recordsPanel");
  panel->setWidth(kModalPanelWidth)
      ->setHeight(kModalPanelHeight)
      ->setFlexDirection(FlexDirection::Column)
      ->setAlignItems(YGAlignStretch)
      ->setGap(14)
      ->setPadding(Edge::All, kModalPanelPadding)
      ->setThemedBackgroundColor(app_theme::panelStrong)
      ->setCornerRadius(app_theme::panelRadius())
      ->setThemedShadow(app_theme::shadow, app_theme::kModalShadow)
      ->setThemedBorderColor(modalPanelBorder)
      ->setBorderWidth(1);

  auto *header = new View();
  header->setFlexDirection(FlexDirection::Row)
      ->setAlignItems(YGAlignCenter)
      ->setGap(10)
      ->setHeight(54);
  auto *title = new TextView(app_theme::boldFont, 42);
  title->setLocalizedText(i18n::message("records.records.label"));
  title->setThemedColor(app_theme::textPrimary);
  title->setHeight(54);
  title->setFlexGrow(1.0f);
  title->setFlexBasis(0.0f);
  title->setMinWidth(0.0f);
  header->addView(title);
  auto *shareButton = makeModalIconButton(kIconShare, 20,
                                          &modal->shareButtonText_);
  shareButton->setWidth(54);
  shareButton->setHeight(54);
  shareButton->setFlexShrink(0.0f);
  auto *deleteButton = makeModalIconButton(kIconTrash, 20,
                                           &modal->deleteButtonText_);
  deleteButton->setWidth(54);
  deleteButton->setHeight(54);
  deleteButton->setFlexShrink(0.0f);
  auto *filterButton = makeModalIconButton(kIconFilter, 20,
                                           &modal->filterButtonText_);
  filterButton->setWidth(54);
  filterButton->setHeight(54);
  filterButton->setFlexShrink(0.0f);
  auto *closeButton = makeModalIconButton(kIconXmark, 22,
                                          &modal->closeButtonText_);
  closeButton->setWidth(54);
  closeButton->setHeight(54);
  closeButton->setFlexShrink(0.0f);

  header->addView(filterButton);
  header->addView(closeButton);
  panel->addView(header);
  auto *headerRule = new View();
  headerRule->setPositionType(YGPositionTypeAbsolute);
  headerRule->setPosition(Edge::Top, 86);
  headerRule->setPosition(Edge::Left, kModalPanelPadding);
  headerRule->setPosition(Edge::Right, kModalPanelPadding);
  headerRule->setHeight(1)->setThemedBackgroundColor(app_theme::hairlineStrong);
  panel->addView(headerRule);

  auto *contentFrame = new View();
  contentFrame->setWidth(kModalContentWidth)
      ->setHeight(kModalContentHeight)
      ->setFlexShrink(0);
  panel->addView(contentFrame);

  auto *listContent = new View();
  listContent->setFlexDirection(FlexDirection::Column)
      ->setAlignItems(YGAlignStretch)
      ->setPositionType(YGPositionTypeAbsolute)
      ->setPosition(Edge::Left, 0)
      ->setPosition(Edge::Top, 0)
      ->setWidth(kModalContentWidth)
      ->setHeight(kModalContentHeight)
      ->setGap(10);
  auto *recordTools = new View();
  recordTools->setFlexDirection(FlexDirection::Row);
  recordTools->setHeight(54)->setFlexShrink(0)->setGap(8);
  auto *toolsSpace = new View();
  toolsSpace->setFlex(1);
  recordTools->addView(toolsSpace);
  recordTools->addView(shareButton);
  recordTools->addView(deleteButton);
  listContent->addView(recordTools);
  auto *list = new ResultRecordListView();
  list->setIrUploadAvailable(static_cast<bool>(modal->callbacks_.irUpload));
  list->onSelectionChanged = [raw = modal.get()](int idx) {
    raw->select(idx);
  };
  list->onIrUploadRequested =
      [raw = modal.get()](const ResultRecordSummary &record) {
        if (resultRecordActionTarget(record, ResultRecordAction::IrUpload) ==
                ResultRecordActionTarget::ModernChart &&
            record.modern.has_value()) {
          if (raw->callbacks_.irUpload) {
            raw->callbacks_.irUpload(*record.modern);
          }
        }
      };
  list->onIrStatusFeedbackRequested =
      [raw = modal.get()](const ResultRecordSummary &record) {
        if (raw->callbacks_.irStatusFeedback) {
          raw->callbacks_.irStatusFeedback(record.irState);
        }
      };
  list->setFlex(1);
  list->clearBackgroundColor();
  list->setThemedBorderColor(app_theme::hairline);
  list->setBorderWidth(0);
  listContent->addView(list);
  contentFrame->addView(listContent);

  auto *filterSortContent = new View();
  filterSortContent->setFlexDirection(FlexDirection::Column)
      ->setAlignItems(YGAlignStretch)
      ->setPositionType(YGPositionTypeAbsolute)
      ->setPosition(Edge::Left, 0)
      ->setPosition(Edge::Top, 0)
      ->setWidth(kModalContentWidth)
      ->setHeight(kModalContentHeight);
  filterSortContent->setVisible(false);

  constexpr float kFilterScrollRightPadding = 12.0f;
  const float kFilterContentWidth =
      kModalContentWidth - kFilterScrollRightPadding;
  auto *filterScroll = new ScrollView(0, 0,
                                      static_cast<int>(kModalContentWidth),
                                      static_cast<int>(kModalContentHeight));
  filterScroll->setWidth(kModalContentWidth);
  filterScroll->setHeight(kModalContentHeight);
  filterScroll->setContentPadding(Edge::Right, kFilterScrollRightPadding);

  auto *filterContent = new View();
  filterContent->setFlexDirection(FlexDirection::Column);
  filterContent->setAlignItems(YGAlignStretch);
  filterContent->setGap(10);
  filterContent->setWidth(kFilterContentWidth);

  auto makeFilterButton = [](const i18n::Text &label, int fontSize,
                             TextView **textOut) {
    auto *button = makeModalButton(label, fontSize, textOut);
    button->setHeight(46);
    button->setFlexGrow(1.0f);
    button->setFlexBasis(0.0f);
    button->setFlexShrink(1.0f);
    return button;
  };
  auto addFilterButton = [](View *&row, size_t &index, size_t columns,
                            Button *button, View *filterContent) {
    if (index % columns == 0) {
      row = makeModalOptionRow(46);
      filterContent->addView(row);
    }
    if (row != nullptr) {
      row->addView(button);
    }
    ++index;
  };

  filterContent->addView(makeModalLabel(i18n::message("records.clear_mark.label")));
  View *filterRow = nullptr;
  size_t filterIndex = 0;
  auto makeClearFilterButton = [&modal, &makeFilterButton](
                                   const i18n::Text &label,
                                   std::optional<int> rank,
                                   std::vector<replay_records_modal::ClearFilterButton> &out) {
    TextView *text = nullptr;
    auto *button = makeFilterButton(label, 15, &text);
    button->setOnClickListener([raw = modal.get(), rank]() {
      raw->filters_.clearMarkRank = rank;
      raw->applyFilters();
      raw->refreshFilterSortButtons();
    });
    out.push_back({.button = button, .text = text, .rank = rank});
    return button;
  };
  std::vector<replay_records_modal::ClearFilterButton> clearFilterButtons;
  addFilterButton(filterRow, filterIndex, 3,
                  makeClearFilterButton(i18n::message("records.all.label"), std::nullopt,
                                        clearFilterButtons),
                  filterContent);
  for (const auto &filter : kDifficultyClearMarkFilters) {
    if (filter.rank == kNoClearTypeRank) {
      continue;
    }
    addFilterButton(filterRow, filterIndex, 3,
                    makeClearFilterButton(filter.label, filter.rank,
                                          clearFilterButtons),
                    filterContent);
  }

  filterContent->addView(makeModalLabel(i18n::message("records.play_option.label")));
  filterRow = nullptr;
  filterIndex = 0;
  auto makePlayOptionFilterButton = [&modal, &makeFilterButton](
                                        const i18n::Text &label,
                                        std::optional<std::string> option,
                                        std::vector<replay_records_modal::OptionFilterButton>
                                            &out) {
    TextView *text = nullptr;
    auto *button = makeFilterButton(label, 14, &text);
    button->setOnClickListener([raw = modal.get(), option]() {
      raw->filters_.playOption =
          option.has_value()
              ? std::optional<std::string>(play_options::normalizePlayOption(
                    *option))
              : std::nullopt;
      raw->applyFilters();
      raw->refreshFilterSortButtons();
    });
    out.push_back({.button = button, .text = text, .option = option});
    return button;
  };
  std::vector<replay_records_modal::OptionFilterButton> playOptionFilterButtons;
  addFilterButton(filterRow, filterIndex, 4,
                  makePlayOptionFilterButton(i18n::message("records.all.label"), std::nullopt,
                                             playOptionFilterButtons),
                  filterContent);
  for (std::string_view option : play_options::kPlayOptions) {
    const std::string optionName(option);
    addFilterButton(filterRow, filterIndex, 4,
                    makePlayOptionFilterButton(optionName, optionName,
                                               playOptionFilterButtons),
                    filterContent);
  }

  filterContent->addView(makeModalLabel(i18n::message("records.score_rank.label")));
  filterRow = nullptr;
  filterIndex = 0;
  auto makeScoreRankFilterButton = [&modal, &makeFilterButton](
                                       const i18n::Text &label,
                                       std::optional<std::string> rank,
                                       std::vector<replay_records_modal::ScoreRankFilterButton>
                                           &out) {
    TextView *text = nullptr;
    auto *button = makeFilterButton(label, 16, &text);
    button->setOnClickListener([raw = modal.get(), rank]() {
      if (rank.has_value() && !raw->scoreRankFilterAvailable()) {
        return;
      }
      raw->filters_.scoreRank = rank;
      raw->applyFilters();
      raw->refreshFilterSortButtons();
    });
    out.push_back({.button = button, .text = text, .rank = rank});
    return button;
  };
  std::vector<replay_records_modal::ScoreRankFilterButton> scoreRankFilterButtons;
  addFilterButton(filterRow, filterIndex, 4,
                  makeScoreRankFilterButton(i18n::message("records.all.label"), std::nullopt,
                                            scoreRankFilterButtons),
                  filterContent);
  constexpr std::array<const char *, 10> kScoreRankFilterLabels = {
      "MAX", "MAX -", "AAA", "AA", "A", "B", "C", "D", "E", "F"};
  for (const char *rank : kScoreRankFilterLabels) {
    addFilterButton(filterRow, filterIndex, 4,
                    makeScoreRankFilterButton(rank, std::string(rank),
                                              scoreRankFilterButtons),
                    filterContent);
  }

  filterContent->addView(makeModalLabel(i18n::message("records.sort.label")));
  filterRow = nullptr;
  filterIndex = 0;
  auto makeSortButton = [&modal, &makeFilterButton](
                            const i18n::Text &label,
                            ReplayRecordSortCriterion criterion,
                            std::vector<replay_records_modal::SortButton> &out) {
    TextView *text = nullptr;
    auto *button = makeFilterButton(label, 16, &text);
    button->setOnClickListener([raw = modal.get(), criterion]() {
      raw->filters_.sort = criterion;
      raw->applyFilters();
      raw->refreshFilterSortButtons();
    });
    out.push_back({.button = button, .text = text, .criterion = criterion});
    return button;
  };
  std::vector<replay_records_modal::SortButton> sortButtons;
  addFilterButton(filterRow, filterIndex, 2,
                  makeSortButton(i18n::message("records.newest.label"), ReplayRecordSortCriterion::Newest,
                                 sortButtons),
                  filterContent);
  addFilterButton(filterRow, filterIndex, 2,
                  makeSortButton(i18n::message("records.clear_mark.label"),
                                 ReplayRecordSortCriterion::ClearMark,
                                 sortButtons),
                  filterContent);
  addFilterButton(filterRow, filterIndex, 2,
                  makeSortButton(i18n::message("records.score.label"), ReplayRecordSortCriterion::Score,
                                 sortButtons),
                  filterContent);
  addFilterButton(filterRow, filterIndex, 2,
                  makeSortButton(i18n::message("records.max_combo.label"),
                                 ReplayRecordSortCriterion::MaxCombo,
                                 sortButtons),
                  filterContent);

  filterScroll->setContentView(filterContent);
  filterSortContent->addView(filterScroll);
  contentFrame->addView(filterSortContent);

  const auto makeOptionsScrollable = [kModalContentWidth, kModalContentHeight](View *page) -> View * {
    page->setPositionType(YGPositionTypeRelative);
    page->setHeight(YGUndefined)->setWidth(kModalContentWidth);
    page->setJustifyContent(YGJustifyFlexStart);
    page->setVisible(true);
    auto *scroll = new ScrollView(0, 0, static_cast<int>(kModalContentWidth),
                                  static_cast<int>(kModalContentHeight));
    scroll->setPositionType(YGPositionTypeAbsolute);
    scroll->setPosition(Edge::Left, 0)->setPosition(Edge::Top, 0);
    scroll->setContentView(page);
    scroll->setVisible(false);
    return scroll;
  };
  auto *watchOptionsContent = new View();
  watchOptionsContent->setFlexDirection(FlexDirection::Column)
      ->setAlignItems(YGAlignStretch)
      ->setPositionType(YGPositionTypeAbsolute)
      ->setPosition(Edge::Left, 0)
      ->setPosition(Edge::Top, 0)
      ->setWidth(kModalContentWidth)
      ->setHeight(kModalContentHeight)
      ->setJustifyContent(YGJustifyCenter)
      ->setGap(12);
  watchOptionsContent->setVisible(false);

  watchOptionsContent->addView(makeModalLabel(i18n::message("records.watch_visualization.label")));
  auto *replayTouchRow = makeModalOptionRow(52.0f);
  auto *replayTouchLabel = makeModalLabel(i18n::message("records.touch_points.label"));
  replayTouchLabel->setWidth(180);
  replayTouchLabel->setHeight(52);
  replayTouchLabel->setVAlign(TextView::MIDDLE);
  auto *touchShowButton = makeModalButton(i18n::message("records.show.label"), 18,
                                          &modal->touchShowButtonText_);
  auto *touchHideButton = makeModalButton(i18n::message("records.hide.label"), 18,
                                          &modal->touchHideButtonText_);
  touchShowButton->setFlex(1);
  touchHideButton->setFlex(1);
  touchShowButton->setOnClickListener([raw = modal.get()]() {
    if (raw->exportInProgress_ || raw->selectedIsAutoPlay()) {
      return;
    }
    raw->replayPreferences_.renderTouchPoints = true;
    raw->saveReplayPreferences();
    raw->refreshExportOptionButtons();
  });
  touchHideButton->setOnClickListener([raw = modal.get()]() {
    if (raw->exportInProgress_ || raw->selectedIsAutoPlay()) {
      return;
    }
    raw->replayPreferences_.renderTouchPoints = false;
    raw->saveReplayPreferences();
    raw->refreshExportOptionButtons();
  });
  replayTouchRow->addView(replayTouchLabel);
  replayTouchRow->addView(touchShowButton);
  replayTouchRow->addView(touchHideButton);
  watchOptionsContent->addView(replayTouchRow);
  auto *replayGhostRow = makeModalOptionRow(52.0f);
  auto *replayGhostLabel = makeModalLabel(i18n::message("records.ghosts.label"));
  replayGhostLabel->setWidth(180);
  replayGhostLabel->setHeight(52);
  replayGhostLabel->setVAlign(TextView::MIDDLE);
  auto *ghostShowButton = makeModalButton(i18n::message("records.show.label"), 18,
                                          &modal->ghostShowButtonText_);
  auto *ghostHideButton = makeModalButton(i18n::message("records.hide.label"), 18,
                                          &modal->ghostHideButtonText_);
  ghostShowButton->setFlex(1);
  ghostHideButton->setFlex(1);
  ghostShowButton->setOnClickListener([raw = modal.get()]() {
    if (raw->exportInProgress_ || raw->selectedIsAutoPlay()) {
      return;
    }
    raw->replayPreferences_.renderGhosts = true;
    raw->saveReplayPreferences();
    raw->refreshExportOptionButtons();
  });
  ghostHideButton->setOnClickListener([raw = modal.get()]() {
    if (raw->exportInProgress_ || raw->selectedIsAutoPlay()) {
      return;
    }
    raw->replayPreferences_.renderGhosts = false;
    raw->saveReplayPreferences();
    raw->refreshExportOptionButtons();
  });
  replayGhostRow->addView(replayGhostLabel);
  replayGhostRow->addView(ghostShowButton);
  replayGhostRow->addView(ghostHideButton);
  watchOptionsContent->addView(replayGhostRow);
  auto addKeysoundRow = [raw = modal.get()](
                            View *parent, Button **autoButton,
                            TextView **autoText, Button **inputButton,
                            TextView **inputText) {
    auto *row = makeModalOptionRow();
    auto *label = makeModalLabel(i18n::message("records.keysound.label"));
    label->setWidth(180);
    label->setHeight(58);
    label->setVAlign(TextView::MIDDLE);
    *autoButton = makeModalButton(
        i18n::message("settings.controls.keysound.auto_timed.label"), 18, autoText);
    *inputButton = makeModalButton(
        i18n::message("settings.controls.keysound.input_trigger.label"), 18, inputText);
    (*autoButton)->setFlex(1);
    (*inputButton)->setFlex(1);
    (*autoButton)->setOnClickListener([raw]() {
      if (raw->operationInProgress() || raw->selectedIsAutoPlay()) return;
      raw->replayPreferences_.autoKeySound = true;
      raw->saveReplayPreferences();
      raw->refreshExportOptionButtons();
    });
    (*inputButton)->setOnClickListener([raw]() {
      if (raw->operationInProgress() || raw->selectedIsAutoPlay()) return;
      raw->replayPreferences_.autoKeySound = false;
      raw->saveReplayPreferences();
      raw->refreshExportOptionButtons();
    });
    row->addView(label);
    row->addView(*autoButton);
    row->addView(*inputButton);
    parent->addView(row);
  };
  addKeysoundRow(watchOptionsContent, &modal->keysoundAutoButton_,
                &modal->keysoundAutoButtonText_, &modal->keysoundInputButton_,
                &modal->keysoundInputButtonText_);
  watchOptionsContent = makeOptionsScrollable(watchOptionsContent);
  contentFrame->addView(watchOptionsContent);

  auto *exportOptionsContent = new View();
  exportOptionsContent->setFlexDirection(FlexDirection::Column)
      ->setAlignItems(YGAlignStretch)
      ->setPositionType(YGPositionTypeAbsolute)
      ->setPosition(Edge::Left, 0)
      ->setPosition(Edge::Top, 0)
      ->setWidth(kModalContentWidth)
      ->setHeight(kModalContentHeight)
      ->setJustifyContent(YGJustifyCenter)
      ->setGap(6);
  exportOptionsContent->setVisible(false);

  auto *fpsRow = makeModalOptionRow();
  auto *fpsLabel = makeModalLabel(i18n::message("records.frame_rate.label"));
  fpsLabel->setWidth(180);
  fpsLabel->setHeight(58);
  fpsLabel->setVAlign(TextView::MIDDLE);
  fpsRow->addView(fpsLabel);
  auto *fps60Button = makeModalButton("60 fps", 20, &modal->fps60ButtonText_);
  auto *fps120Button =
      makeModalButton("120 fps", 20, &modal->fps120ButtonText_);
  fps60Button->setFlex(1);
  fps120Button->setFlex(1);
  fps60Button->setOnClickListener([raw = modal.get()]() {
    if (raw->exportInProgress_) {
      return;
    }
    raw->replayPreferences_.exportFps = 60;
    raw->saveReplayPreferences();
    raw->refreshExportOptionButtons();
  });
  fps120Button->setOnClickListener([raw = modal.get()]() {
    if (raw->exportInProgress_) {
      return;
    }
    raw->replayPreferences_.exportFps = 120;
    raw->saveReplayPreferences();
    raw->refreshExportOptionButtons();
  });
  fpsRow->addView(fps60Button);
  fpsRow->addView(fps120Button);
  exportOptionsContent->addView(fpsRow);

  auto *resolutionRow = makeModalOptionRow();
  auto *resolutionLabel = makeModalLabel(i18n::message("records.resolution.label"));
  resolutionLabel->setWidth(180);
  resolutionLabel->setHeight(58);
  resolutionLabel->setVAlign(TextView::MIDDLE);
  resolutionRow->addView(resolutionLabel);
  auto *resolution1080Button = makeModalButton(
      "1080p", 20, &modal->resolution1080ButtonText_);
  auto *resolutionFullButton = makeModalButton(
      i18n::message("records.full_resolution.label"), 20, &modal->resolutionFullButtonText_);
  resolution1080Button->setFlex(1);
  resolutionFullButton->setFlex(1);
  resolution1080Button->setOnClickListener([raw = modal.get()]() {
    if (raw->exportInProgress_) {
      return;
    }
    raw->replayPreferences_.exportFullResolution = false;
    raw->saveReplayPreferences();
    raw->refreshExportOptionButtons();
  });
  resolutionFullButton->setOnClickListener([raw = modal.get()]() {
    if (raw->exportInProgress_) {
      return;
    }
    raw->replayPreferences_.exportFullResolution = true;
    raw->saveReplayPreferences();
    raw->refreshExportOptionButtons();
  });
  resolutionRow->addView(resolution1080Button);
  resolutionRow->addView(resolutionFullButton);
  exportOptionsContent->addView(resolutionRow);

  auto *resultRow = makeModalOptionRow();
  auto *resultLabel = makeModalLabel(i18n::message("records.result_screen.label"));
  resultLabel->setWidth(180);
  resultLabel->setHeight(58);
  resultLabel->setVAlign(TextView::MIDDLE);
  resultRow->addView(resultLabel);
  auto *resultIncludeButton = makeModalButton(
      i18n::message("records.include.label"), 20, &modal->resultIncludeButtonText_);
  auto *resultSkipButton =
      makeModalButton(i18n::message("records.skip.label"), 20, &modal->resultSkipButtonText_);
  resultIncludeButton->setFlex(1);
  resultSkipButton->setFlex(1);
  resultIncludeButton->setOnClickListener([raw = modal.get()]() {
    if (raw->exportInProgress_) {
      return;
    }
    raw->selectedExportIncludeResultScreen_ = true;
    raw->refreshExportOptionButtons();
  });
  resultSkipButton->setOnClickListener([raw = modal.get()]() {
    if (raw->exportInProgress_) {
      return;
    }
    raw->selectedExportIncludeResultScreen_ = false;
    raw->refreshExportOptionButtons();
  });
  resultRow->addView(resultIncludeButton);
  resultRow->addView(resultSkipButton);
  exportOptionsContent->addView(resultRow);

  auto *exportTouchRow = makeModalOptionRow();
  auto *exportTouchLabel = makeModalLabel(i18n::message("records.touch_points.label"));
  exportTouchLabel->setWidth(180);
  exportTouchLabel->setHeight(58);
  exportTouchLabel->setVAlign(TextView::MIDDLE);
  auto *exportTouchShowButton = makeModalButton(
      i18n::message("records.show.label"), 18, &modal->exportTouchShowButtonText_);
  auto *exportTouchHideButton = makeModalButton(
      i18n::message("records.hide.label"), 18, &modal->exportTouchHideButtonText_);
  exportTouchShowButton->setFlex(1);
  exportTouchHideButton->setFlex(1);
  exportTouchShowButton->setOnClickListener([raw = modal.get()]() {
    if (raw->exportInProgress_ || raw->selectedIsAutoPlay()) {
      return;
    }
    raw->replayPreferences_.renderTouchPoints = true;
    raw->saveReplayPreferences();
    raw->refreshExportOptionButtons();
  });
  exportTouchHideButton->setOnClickListener([raw = modal.get()]() {
    if (raw->exportInProgress_ || raw->selectedIsAutoPlay()) {
      return;
    }
    raw->replayPreferences_.renderTouchPoints = false;
    raw->saveReplayPreferences();
    raw->refreshExportOptionButtons();
  });
  exportTouchRow->addView(exportTouchLabel);
  exportTouchRow->addView(exportTouchShowButton);
  exportTouchRow->addView(exportTouchHideButton);
  exportOptionsContent->addView(exportTouchRow);

  auto *exportGhostRow = makeModalOptionRow();
  auto *exportGhostLabel = makeModalLabel(i18n::message("records.ghosts.label"));
  exportGhostLabel->setWidth(180);
  exportGhostLabel->setHeight(58);
  exportGhostLabel->setVAlign(TextView::MIDDLE);
  auto *exportGhostShowButton = makeModalButton(
      i18n::message("records.show.label"), 18, &modal->exportGhostShowButtonText_);
  auto *exportGhostHideButton = makeModalButton(
      i18n::message("records.hide.label"), 18, &modal->exportGhostHideButtonText_);
  exportGhostShowButton->setFlex(1);
  exportGhostHideButton->setFlex(1);
  exportGhostShowButton->setOnClickListener([raw = modal.get()]() {
    if (raw->exportInProgress_ || raw->selectedIsAutoPlay()) {
      return;
    }
    raw->replayPreferences_.renderGhosts = true;
    raw->saveReplayPreferences();
    raw->refreshExportOptionButtons();
  });
  exportGhostHideButton->setOnClickListener([raw = modal.get()]() {
    if (raw->exportInProgress_ || raw->selectedIsAutoPlay()) {
      return;
    }
    raw->replayPreferences_.renderGhosts = false;
    raw->saveReplayPreferences();
    raw->refreshExportOptionButtons();
  });
  exportGhostRow->addView(exportGhostLabel);
  exportGhostRow->addView(exportGhostShowButton);
  exportGhostRow->addView(exportGhostHideButton);
  exportOptionsContent->addView(exportGhostRow);
  addKeysoundRow(exportOptionsContent, &modal->exportKeysoundAutoButton_,
                &modal->exportKeysoundAutoButtonText_,
                &modal->exportKeysoundInputButton_,
                &modal->exportKeysoundInputButtonText_);
  exportOptionsContent = makeOptionsScrollable(exportOptionsContent);
  contentFrame->addView(exportOptionsContent);

  auto *exportProgressContent = new View();
  exportProgressContent->setFlexDirection(FlexDirection::Column)
      ->setAlignItems(YGAlignStretch)
      ->setJustifyContent(YGJustifyCenter)
      ->setPositionType(YGPositionTypeAbsolute)
      ->setPosition(Edge::Left, 0)
      ->setPosition(Edge::Top, 0)
      ->setWidth(kModalContentWidth)
      ->setHeight(kModalContentHeight)
      ->setGap(18);
  exportProgressContent->setVisible(false);

  auto *exportProgressMessageText = new TextView(kFontPath, 24);
  exportProgressMessageText->setLocalizedText(i18n::message("records.preparing_export.label"));
  exportProgressMessageText->setColor(
      app_theme::sdl(app_theme::textPrimary()));
  exportProgressMessageText->setHeight(38);
  exportProgressContent->addView(exportProgressMessageText);

  auto *exportProgressTrack = new View();
  exportProgressTrack->setWidth(kModalContentWidth)
      ->setHeight(24)
      ->setThemedBackgroundColor(app_theme::progressTrack)
      ->setCornerRadius(app_theme::controlRadius())
      ->setThemedBorderColor(app_theme::hairline)
      ->setBorderWidth(1);
  auto *exportProgressFill = new View();
  exportProgressFill->setWidth(0)->setHeight(20)->setBackgroundColor(
      app_theme::progressFill());
  exportProgressTrack->addView(exportProgressFill);
  exportProgressContent->addView(exportProgressTrack);

  auto *exportProgressPercentText = new TextView(kFontPath, 22);
  exportProgressPercentText->setText("0%");
  exportProgressPercentText->setColor(
      app_theme::sdl(app_theme::textSecondary()));
  exportProgressPercentText->setHeight(34);
  exportProgressPercentText->setAlign(TextView::RIGHT);
  exportProgressContent->addView(exportProgressPercentText);
  contentFrame->addView(exportProgressContent);

  auto *deleteConfirmationContent = new View();
  deleteConfirmationContent->setFlexDirection(FlexDirection::Column)
      ->setAlignItems(YGAlignStretch)
      ->setJustifyContent(YGJustifyCenter)
      ->setPositionType(YGPositionTypeAbsolute)
      ->setPosition(Edge::Left, 0)
      ->setPosition(Edge::Top, 0)
      ->setWidth(kModalContentWidth)
      ->setHeight(kModalContentHeight)
      ->setGap(20);
  deleteConfirmationContent->setVisible(false);

  auto *deleteQuestion = new TextView(kFontPath, 28);
  deleteQuestion->setLocalizedText(i18n::message("records.delete_brd_replay_file.label"));
  deleteQuestion->setThemedColor(app_theme::textPrimary);
  deleteQuestion->setAlign(TextView::CENTER);
  deleteQuestion->setHeight(44);
  deleteConfirmationContent->addView(deleteQuestion);

  auto *deleteDetail = new TextView(kFontPath, 20);
  deleteDetail->setLocalizedText(
      i18n::message("records.replay.delete_warning"));
  deleteDetail->setThemedColor(app_theme::textSecondary);
  deleteDetail->setAlign(TextView::CENTER);
  deleteDetail->setWrap(true);
  deleteDetail->setHeight(72);
  deleteConfirmationContent->addView(deleteDetail);

  auto *deleteConfirmationActions = makeModalOptionRow();
  deleteConfirmationActions->setJustifyContent(YGJustifyCenter);
  auto *deleteCancelButton =
      makeModalButton(i18n::message("records.cancel.label"), 20, &modal->deleteCancelButtonText_);
  auto *deleteConfirmButton =
      makeModalButton(i18n::message("records.delete_replay.label"), 18, &modal->deleteConfirmButtonText_);
  deleteCancelButton->setWidth(190);
  deleteConfirmButton->setWidth(210);
  deleteCancelButton->setOnClickListener(
      [raw = modal.get()]() { raw->cancelDeleteConfirmation(); });
  deleteConfirmButton->setOnClickListener([raw = modal.get()]() {
    if (raw->documentHandoffActive_ || raw->exportInProgress_ ||
        raw->resultRecallInProgress_ || raw->irUploadInProgress_) {
      return;
    }
    auto request = raw->deleteConfirmation_.confirm();
    if (!request) {
      return;
    }
    if (raw->deleteConfirmationContent_ != nullptr) {
      raw->deleteConfirmationContent_->setVisible(false);
    }
    raw->showListPage();
    if (raw->callbacks_.remove) {
      raw->callbacks_.remove(*request);
    }
  });
  styleThemedActionButton(
      deleteCancelButton, modal->deleteCancelButtonText_, true,
      app_theme::control, app_theme::controlHover, app_theme::controlPressed,
      app_theme::hairlineStrong);
  styleThemedActionButton(
      deleteConfirmButton, modal->deleteConfirmButtonText_, true,
      app_theme::warningAction, app_theme::warningActionHover,
      app_theme::warningActionPressed, app_theme::amber);
  deleteConfirmationActions->addView(deleteCancelButton);
  deleteConfirmationActions->addView(deleteConfirmButton);
  deleteConfirmationContent->addView(deleteConfirmationActions);
  deleteConfirmationContent = makeOptionsScrollable(deleteConfirmationContent);
  contentFrame->addView(deleteConfirmationContent);

  auto *footer = new View();
  footer->setFlexDirection(FlexDirection::Row);
  footer->setJustifyContent(YGJustifyFlexEnd);
  footer->setAlignItems(YGAlignStretch);
  footer->setGap(8);
  footer->setName("recordsFooter");
  footer->setHeight(72);
  footer->setFlexWrap(YGWrapNoWrap);
  footer->setFlexShrink(0);

  auto *watchButton = makeModalButton(i18n::message("records.watch.label"), 20, &modal->watchButtonText_, 0xf04b);
  auto *gbattleButton =
      makeModalButton("G-BATTLE", 18, &modal->gbattleButtonText_, 0xf11b);
  auto *resultButton =
      makeModalButton(i18n::message("records.view_result.label"), 18, &modal->resultButtonText_, 0xf201);
  auto *exportButton =
      makeModalButton(i18n::message("records.export_video.label"), 18, &modal->exportButtonText_, 0xf03d);

  closeButton->setBackAction();
  closeButton->setOnClickListener([raw = modal.get()]() {
    if (raw->operationInProgress()) {
      return;
    }
    raw->hide();
  });
  shareButton->setOnClickListener([raw = modal.get()]() {
    if (raw->operationInProgress() || !raw->selected_.has_value() ||
        raw->deleteConfirmation_.active()) {
      return;
    }
    const auto selection = replay::replayFileActionSelection(
        *raw->selected_, !raw->operationInProgress());
    if (!selection.request || !selection.shareVisible) {
      return;
    }
    if (raw->callbacks_.share) {
      raw->callbacks_.share(*selection.request);
    }
  });
  deleteButton->setOnClickListener([raw = modal.get()]() {
    if (raw->operationInProgress() || !raw->selected_.has_value()) {
      return;
    }
    raw->showDeleteConfirmation();
  });
  filterButton->setOnClickListener([raw = modal.get()]() {
    if (raw->exportInProgress_ || raw->resultRecallInProgress_ ||
        raw->irUploadInProgress_) {
      return;
    }
    if (raw->filterSortContent_ != nullptr &&
        raw->filterSortContent_->getVisible()) {
      raw->showListPage();
      if (raw->list_ != nullptr) {
        raw->list_->restoreSelection(raw->selectedIndex_);
      }
      raw->refreshActions();
      return;
    }
    raw->showFilterSortOptions();
  });
  watchButton->setOnClickListener([raw = modal.get()]() {
    if (raw->exportInProgress_ || raw->resultRecallInProgress_ ||
        raw->irUploadInProgress_) {
      return;
    }
    if (!raw->selected_.has_value()) {
      return;
    }
    const auto target = resultRecordActionTarget(
        *raw->selected_, ResultRecordAction::Watch);
    if (target == ResultRecordActionTarget::None) {
      return;
    }
    if (raw->watchOptionsContent_ != nullptr &&
        raw->watchOptionsContent_->getVisible()) {
      raw->dispatchWatch(*raw->selected_);
      return;
    }
    raw->title_->setLocalizedText(i18n::message("records.watch_options.label"));
    raw->listContent_->setVisible(false);
    raw->filterSortContent_->setVisible(false);
    raw->watchOptionsContent_->setVisible(true);
    raw->exportOptionsContent_->setVisible(false);
    raw->exportProgressContent_->setVisible(false);
    raw->deleteConfirmationContent_->setVisible(false);
    raw->refreshExportOptionButtons();
    raw->refreshActions();
    raw->root_->applyYogaLayoutFromRoot();
  });
  gbattleButton->setOnClickListener([raw = modal.get()]() {
    if (raw->exportInProgress_ || raw->resultRecallInProgress_ ||
        raw->irUploadInProgress_) {
      return;
    }
    if (!raw->selected_.has_value() ||
        resultRecordActionTarget(*raw->selected_,
                                 ResultRecordAction::GBattle) !=
            ResultRecordActionTarget::ModernChart) {
      return;
    }
    if (raw->selected_->modern.has_value() && raw->callbacks_.gbattle) {
      raw->callbacks_.gbattle(raw->record_, *raw->selected_->modern);
    }
  });
  resultButton->setOnClickListener([raw = modal.get()]() {
    if (raw->exportInProgress_ || raw->resultRecallInProgress_ ||
        raw->irUploadInProgress_ || !raw->selected_.has_value()) {
      return;
    }
    raw->dispatchResult(*raw->selected_);
  });
  exportButton->setOnClickListener([raw = modal.get()]() {
    if (raw->exportInProgress_ || raw->resultRecallInProgress_ ||
        raw->irUploadInProgress_) {
      return;
    }
    if (raw->watchOptionsContent_ != nullptr &&
        raw->watchOptionsContent_->getVisible()) {
      return;
    }
    if (raw->filterSortContent_ != nullptr &&
        raw->filterSortContent_->getVisible()) {
      return;
    }
    if (raw->exportOptionsContent_ != nullptr &&
        raw->exportOptionsContent_->getVisible()) {
      if (!raw->exportSelection_.has_value()) {
        return;
      }
      raw->dispatchExport(*raw->exportSelection_);
      return;
    }
    if (!raw->selected_.has_value() ||
        resultRecordActionTarget(*raw->selected_,
                                 ResultRecordAction::VideoExport) ==
            ResultRecordActionTarget::None) {
      return;
    }
    raw->showExportOptions();
  });
  footer->addView(watchButton);
  footer->addView(gbattleButton);
  footer->addView(resultButton);
  footer->addView(exportButton);
  panel->addView(footer);

  root->addView(panel);
  parent->addView(root);

  modal->root_ = root;
  modal->contentFrame_ = contentFrame;
  modal->listContent_ = listContent;
  modal->filterSortContent_ = filterSortContent;
  modal->watchOptionsContent_ = watchOptionsContent;
  modal->exportOptionsContent_ = exportOptionsContent;
  modal->exportProgressContent_ = exportProgressContent;
  modal->deleteConfirmationContent_ = deleteConfirmationContent;
  modal->exportProgressTrack_ = exportProgressTrack;
  modal->exportProgressFill_ = exportProgressFill;
  modal->title_ = title;
  modal->exportProgressMessageText_ = exportProgressMessageText;
  modal->exportProgressPercentText_ = exportProgressPercentText;
  modal->list_ = list;
  modal->watchButton_ = watchButton;
  modal->gbattleButton_ = gbattleButton;
  modal->resultButton_ = resultButton;
  modal->exportButton_ = exportButton;
  modal->shareButton_ = shareButton;
  modal->deleteButton_ = deleteButton;
  modal->deleteCancelButton_ = deleteCancelButton;
  modal->deleteConfirmButton_ = deleteConfirmButton;
  modal->filterButton_ = filterButton;
  modal->closeButton_ = closeButton;
  modal->fps60Button_ = fps60Button;
  modal->fps120Button_ = fps120Button;
  modal->resolution1080Button_ = resolution1080Button;
  modal->resolutionFullButton_ = resolutionFullButton;
  modal->resultIncludeButton_ = resultIncludeButton;
  modal->resultSkipButton_ = resultSkipButton;
  modal->touchShowButton_ = touchShowButton;
  modal->touchHideButton_ = touchHideButton;
  modal->ghostShowButton_ = ghostShowButton;
  modal->ghostHideButton_ = ghostHideButton;
  modal->exportTouchShowButton_ = exportTouchShowButton;
  modal->exportTouchHideButton_ = exportTouchHideButton;
  modal->exportGhostShowButton_ = exportGhostShowButton;
  modal->exportGhostHideButton_ = exportGhostHideButton;
  modal->clearFilterButtons_ = std::move(clearFilterButtons);
  modal->playOptionFilterButtons_ = std::move(playOptionFilterButtons);
  modal->scoreRankFilterButtons_ = std::move(scoreRankFilterButtons);
  modal->sortButtons_ = std::move(sortButtons);
  modal->refreshExportOptionButtons();
  modal->refreshActions();
  return modal;
}

ReplayRecordsModal::ReplayRecordsModal() = default;

ReplayRecordsModal::~ReplayRecordsModal() = default;

bool ReplayRecordsModal::isVisible() const noexcept {
  return root_ != nullptr && root_->getVisible();
}

void ReplayRecordsModal::showChart(const ChartMetaRecord &record) {
  if (root_ == nullptr) {
    return;
  }
  record_ = record;
  exportSelection_.reset();
  irUploadInProgress_ = false;
  deleteConfirmation_.cancel();
  clearSelection();
  if (callbacks_.loadPreferences) {
    replayPreferences_ = callbacks_.loadPreferences();
  }
  replayPreferences_.sanitize();
  filters_ = {};
  reloadRecords(false);
  if (title_ != nullptr) title_->setLocalizedText(i18n::message("records.records.label"));
  showListPage();
  setStatus({});
  resize(rendering::window_width, rendering::window_height);
  root_->setVisible(true);
  refreshFilterSortButtons();
  refreshExportOptionButtons();
  refreshActions();
  root_->applyYogaLayoutFromRoot();
}

void ReplayRecordsModal::hide() {
  if (root_ == nullptr) {
    return;
  }
  if (!canHide()) {
    return;
  }
  root_->setVisible(false);
  deleteConfirmation_.cancel();
  if (deleteConfirmationContent_ != nullptr) {
    deleteConfirmationContent_->setVisible(false);
  }
  clearSelection();
  exportSelection_.reset();
  if (watchButtonText_ != nullptr) watchButtonText_->setLocalizedText(i18n::message("records.watch.label"));
  if (gbattleButtonText_ != nullptr) gbattleButtonText_->setText("G-BATTLE");
  if (resultButtonText_ != nullptr) resultButtonText_->setLocalizedText(i18n::message("records.view_result.label"));
  if (exportButtonText_ != nullptr) exportButtonText_->setLocalizedText(i18n::message("records.export_video.label"));
  setStatus({});
}

void ReplayRecordsModal::resize(int width, int height) {
  if (root_ == nullptr) return;
  root_->setSize(width, height);
  const bool compact = rendering::compactMenuCanvasActive;
  View::LayoutBatchScope layoutBatch;
  const auto safe = rendering::uiSafeAreaInsets();
  root_->setPadding(Edge::Top, safe.top)->setPadding(Edge::Bottom, safe.bottom);
  root_->setPadding(Edge::Left, safe.left)->setPadding(Edge::Right, safe.right);
  auto *panel = root_->findViewByName("recordsPanel");
  const float panelWidth = std::max(200.0f, std::min(760.0f, float(width - safe.left - safe.right - 24)));
  const float panelHeight = std::max(200.0f, std::min(660.0f, float(height - safe.top - safe.bottom - 24)));
  // Yoga includes the panel border in its width. Match the footer's inner
  // width so all four compact actions and their gaps fit on the same row.
  const float contentWidth = panelWidth - 44 - 2;
  const float contentHeight = std::max(80.0f, panelHeight - (compact ? 206 : 198));
  auto *footer = root_->findViewByName("recordsFooter");
  footer->setHeight(72);
  footer->setFlexWrap(YGWrapNoWrap);
  panel->setWidth(panelWidth)->setHeight(panelHeight);
  contentFrame_->setWidth(contentWidth)->setHeight(contentHeight);
  for (auto *page : {listContent_, filterSortContent_, watchOptionsContent_,
                     exportOptionsContent_, exportProgressContent_, deleteConfirmationContent_}) {
    if (!page) continue;
    page->setWidth(contentWidth)->setHeight(contentHeight);
    if (auto *scroll = dynamic_cast<ScrollView *>(page)) {
      auto *options = scroll->getContentView();
      options->setWidth(contentWidth)->setMinHeight(compact ? 0 : contentHeight);
      options->setJustifyContent(compact ? YGJustifyFlexStart : YGJustifyCenter);
      const int optionHeight = compact ? rendering::compactTouchTarget : 58;
      for (auto *row : options->getChildren()) {
        if (row->getChildren().empty()) continue;
        row->setMinHeight(optionHeight);
        for (auto *child : row->getChildren())
          if (dynamic_cast<Button *>(child)) child->setHeight(optionHeight);
      }
      scroll->refreshContentLayout();
    }
    for (auto *child : page->getChildren()) {
      if (auto *scroll = dynamic_cast<ScrollView *>(child)) {
        scroll->setWidth(contentWidth)->setHeight(contentHeight);
        scroll->getContentView()->setWidth(contentWidth - 12);
        scroll->refreshContentLayout();
      }
    }
  }
  const bool watchOptions = watchOptionsContent_ && watchOptionsContent_->getVisible();
  const bool exportOptions = exportOptionsContent_ && exportOptionsContent_->getVisible();
  const std::array<float, 4> widths{watchOptions ? 160.0f : 124.0f, 144.0f,
                                  142.0f, exportOptions ? 160.0f : 142.0f};
  size_t index = 0;
  for (auto *button : {watchButton_, gbattleButton_, resultButton_, exportButton_}) {
    if (button) {
      button->setWidth(button->getVisible() ? (compact ? (contentWidth - 24) / 4 : widths[index]) : 0);
      button->setDisplay(button->getVisible() ? YGDisplayFlex : YGDisplayNone);
    }
    ++index;
  }
  if (exportProgressTrack_) exportProgressTrack_->setWidth(contentWidth);
}

bool ReplayRecordsModal::handleEvents(SDL_Event &event) {
  if (!isVisible()) {
    return true;
  }
  if (event.type == SDL_EVENT_KEY_DOWN && event.key.repeat == 0 &&
      event.key.key == SDLK_ESCAPE) {
    hide();
    return false;
  }
  return root_->handleEvents(event);
}

void ReplayRecordsModal::update() { updateTitleReset(); }

void ReplayRecordsModal::setStatus(i18n::Text text) {
  if (text.empty()) {
    titleResetPending_ = false;
    return;
  }
  showIrFeedback(text);
}

void ReplayRecordsModal::saveReplayPreferences() {
  if (callbacks_.savePreferences) callbacks_.savePreferences(replayPreferences_);
}

void ReplayRecordsModal::reloadRecords(bool preserveViewState) {
  std::optional<std::string> preferredStableKey =
      preserveViewState ? stableKey_ : std::nullopt;
  const float previousScrollOffset =
      preserveViewState && list_ != nullptr ? list_->scrollOffset : 0.0F;
  if (callbacks_.loadRecords) {
    records_ = callbacks_.loadRecords(record_);
  } else {
    records_.clear();
  }
  applyFilters(std::move(preferredStableKey));
  if (preserveViewState && list_ != nullptr) {
    list_->scrollOffset = previousScrollOffset;
    list_->rebindVisibleItems();
  }
}

void ReplayRecordsModal::refresh() {
  refreshFilterSortButtons();
  refreshExportOptionButtons();
  refreshActions();
}

void ReplayRecordsModal::setExportInProgress(bool inProgress) {
  exportInProgress_ = inProgress;
  refreshActions();
}

void ReplayRecordsModal::setResultRecallInProgress(bool inProgress) {
  resultRecallInProgress_ = inProgress;
  refreshActions();
}

void ReplayRecordsModal::setIrUploadInProgress(bool inProgress) {
  irUploadInProgress_ = inProgress;
  refreshActions();
}

void ReplayRecordsModal::setLoadInProgress(bool inProgress) {
  loadInProgress_ = inProgress;
  refreshActions();
}

void ReplayRecordsModal::setDocumentHandoffActive(bool active) {
  documentHandoffActive_ = active;
  refreshActions();
}

void ReplayRecordsModal::showExportProgress(const i18n::Text &title,
                                            const i18n::Text &message) {
  if (root_ == nullptr) {
    return;
  }
  showListPage();
  if (title_ != nullptr) title_->setLocalizedText(title);
  if (listContent_ != nullptr) listContent_->setVisible(false);
  if (filterSortContent_ != nullptr) filterSortContent_->setVisible(false);
  if (watchOptionsContent_ != nullptr) watchOptionsContent_->setVisible(false);
  if (exportOptionsContent_ != nullptr) exportOptionsContent_->setVisible(false);
  if (exportProgressContent_ != nullptr) exportProgressContent_->setVisible(true);
  if (deleteConfirmationContent_ != nullptr) {
    deleteConfirmationContent_->setVisible(false);
  }
  updateExportProgress(0.0, message);
  resize(rendering::window_width, rendering::window_height);
  root_->setVisible(true);
  refreshActions();
  root_->applyYogaLayoutFromRoot();
}

void ReplayRecordsModal::updateExportProgress(double fraction,
                                              const i18n::Text &message) {
  const double clamped = std::clamp(fraction, 0.0, 1.0);
  const int displayedPercent = static_cast<int>(std::lround(clamped * 100.0));
  if (exportProgressMessageText_ != nullptr) {
    exportProgressMessageText_->setLocalizedText(message);
  }
  if (exportProgressPercentText_ != nullptr) {
    exportProgressPercentText_->setText(std::to_string(displayedPercent) + "%");
  }
  if (exportProgressFill_ != nullptr) {
    exportProgressFill_->setWidthPercent(static_cast<float>(displayedPercent));
  }
  if (root_ != nullptr) {
    root_->applyYogaLayoutFromRoot();
  }
}

void ReplayRecordsModal::returnToList(const i18n::Text &status) {
  if (root_ == nullptr) {
    return;
  }
  if (title_ != nullptr) title_->setLocalizedText(i18n::message("records.records.label"));
  showListPage();
  exportSelection_.reset();
  if (list_ != nullptr) {
    list_->restoreSelection(selectedIndex_);
  }
  refreshActions();
  if (!status.empty()) {
    setStatus(status);
  }
  if (root_ != nullptr) {
    root_->applyYogaLayoutFromRoot();
  }
}

void ReplayRecordsModal::showIrFeedback(const i18n::Text &message) {
  if (title_ != nullptr) {
    title_->setLocalizedText(message);
  }
  titleResetPending_ = true;
  titleResetAt_ = SDL_GetTicks() + 1400;
  if (root_ != nullptr) {
    root_->applyYogaLayoutFromRoot();
  }
}

void ReplayRecordsModal::selectRecord(const ResultRecordSummary &record) {
  selected_ = record;
  stableKey_ = record.stableKey();
  selectedIndex_ = -1;
  refreshActions();
}

bool ReplayRecordsModal::activate(ReplayRecordsModalAction action) {
  if (!selected_.has_value()) {
    return false;
  }
  return dispatchAction(action, record_, *selected_, callbacks_);
}

bool ReplayRecordsModal::dispatchAction(
    ReplayRecordsModalAction action, const ChartMetaRecord &record,
    const ResultRecordSummary &summary,
    const ReplayRecordsModalCallbacks &callbacks) {
  if (action == ReplayRecordsModalAction::Watch) {
    const auto target =
        resultRecordActionTarget(summary, ResultRecordAction::Watch);
    if (target == ResultRecordActionTarget::ModernCourse &&
        summary.modernCourse.has_value()) {
      if (!callbacks.watchModernCourse) return false;
      callbacks.watchModernCourse(record, *summary.modernCourse);
      return true;
    }
    if (target == ResultRecordActionTarget::ModernChart &&
        summary.modern.has_value()) {
      if (!callbacks.watchModernChart) return false;
      callbacks.watchModernChart(record, *summary.modern);
      return true;
    }
    if (target == ResultRecordActionTarget::AutoPlay) {
      if (!callbacks.watchAutoPlay) return false;
      callbacks.watchAutoPlay(record);
      return true;
    }
    return false;
  }
  const auto target =
      resultRecordActionTarget(summary, ResultRecordAction::VideoExport);
  if (target == ResultRecordActionTarget::ModernCourse &&
      summary.modernCourse.has_value()) {
    if (!callbacks.exportModernCourse) return false;
    callbacks.exportModernCourse(*summary.modernCourse, {});
    return true;
  }
  if (target == ResultRecordActionTarget::ModernChart &&
      summary.modern.has_value()) {
    if (!callbacks.exportModernChart) return false;
    callbacks.exportModernChart(record, *summary.modern, {});
    return true;
  }
  if (target == ResultRecordActionTarget::AutoPlay) {
    if (!callbacks.exportAutoPlay) return false;
    callbacks.exportAutoPlay(record, {});
    return true;
  }
  return false;
}

void ReplayRecordsModal::select(int index) {
  clearSelection();
  if (index < 0 ||
      index >= static_cast<int>(visibleRecords_.size())) {
    refreshActions();
    return;
  }
  selectedIndex_ = index;
  selected_ = visibleRecords_[static_cast<std::size_t>(index)];
  stableKey_ = selected_->stableKey();
  refreshExportOptionButtons();
  refreshActions();
}

void ReplayRecordsModal::clearSelection() {
  selectedIndex_ = -1;
  selected_.reset();
  stableKey_.reset();
}

void ReplayRecordsModal::applyFilters(
    std::optional<std::string> preferredStableKey) {
  if (!preferredStableKey.has_value()) {
    preferredStableKey = stableKey_;
  }
  visibleRecords_ = replay_record_filters::apply(records_, filters_);
  if (list_ != nullptr) {
    list_->setResultRecords(visibleRecords_);
  }
  clearSelection();
  int restoreIndex = -1;
  if (preferredStableKey.has_value()) {
    for (std::size_t i = 0; i < visibleRecords_.size(); ++i) {
      if (visibleRecords_[i].stableKey() == *preferredStableKey) {
        restoreIndex = static_cast<int>(i);
        break;
      }
    }
  }
  if (restoreIndex >= 0) {
    selectedIndex_ = restoreIndex;
    selected_ = visibleRecords_[static_cast<std::size_t>(restoreIndex)];
    stableKey_ = selected_->stableKey();
    if (list_ != nullptr) {
      list_->restoreSelection(restoreIndex);
    }
  }
  refreshActions();
}

void ReplayRecordsModal::refreshActions() {
  const bool filterSortMode =
      filterSortContent_ != nullptr && filterSortContent_->getVisible();
  const bool watchOptionsMode =
      watchOptionsContent_ != nullptr && watchOptionsContent_->getVisible();
  const bool optionsMode =
      exportOptionsContent_ != nullptr && exportOptionsContent_->getVisible();
  const bool progressMode =
      exportProgressContent_ != nullptr && exportProgressContent_->getVisible();
  const bool deleteConfirmationMode =
      deleteConfirmationContent_ != nullptr &&
      deleteConfirmationContent_->getVisible();
  const bool modalOperationInProgress = operationInProgress();
  const auto fileActions =
      selected_.has_value()
          ? replay::replayFileActionSelection(
                *selected_, !modalOperationInProgress)
          : replay::ReplayFileActionSelection{};
  // Owners may omit a callback for an action they do not support.  Presenting
  // a control for an absent callback would look enabled but do nothing, so
  // suppress those controls entirely instead.
  const bool shareAvailable = static_cast<bool>(callbacks_.share);
  const bool removeAvailable = static_cast<bool>(callbacks_.remove);
  const bool recallAvailable =
      static_cast<bool>(callbacks_.recallModernChart) ||
      static_cast<bool>(callbacks_.recallModernCourse) ||
      static_cast<bool>(callbacks_.recallRemote);
  const bool watchVisible =
      selected_.has_value() && !filterSortMode && !deleteConfirmationMode &&
      !optionsMode && !progressMode &&
      resultRecordActionTarget(*selected_, ResultRecordAction::Watch) !=
          ResultRecordActionTarget::None;
  const bool gbattleVisible =
      selected_.has_value() && static_cast<bool>(callbacks_.gbattle) &&
      !filterSortMode && !watchOptionsMode &&
      !optionsMode && !progressMode && !deleteConfirmationMode &&
      resultRecordActionTarget(*selected_, ResultRecordAction::GBattle) ==
          ResultRecordActionTarget::ModernChart;
  const ResultRecordRecallActionState resultAction =
      resultRecordRecallActionState(
          selected_, !filterSortMode && !watchOptionsMode && !optionsMode &&
                         !progressMode && !deleteConfirmationMode,
          modalOperationInProgress);
  const bool resultVisible = recallAvailable && resultAction.visible;
  const bool exportVisible =
      selected_.has_value() && !filterSortMode && !watchOptionsMode &&
      !progressMode && !deleteConfirmationMode &&
      resultRecordActionTarget(*selected_, ResultRecordAction::VideoExport) !=
          ResultRecordActionTarget::None;

  if (closeButtonText_ != nullptr) {
    closeButtonText_->setText(ui_icons::textForCodepoint(kIconXmark));
  }
  if (filterButtonText_ != nullptr) {
    filterButtonText_->setText(ui_icons::textForCodepoint(kIconFilter));
  }
  if (shareButtonText_ != nullptr) {
    shareButtonText_->setText(ui_icons::textForCodepoint(kIconShare));
  }
  if (deleteButtonText_ != nullptr) {
    deleteButtonText_->setText(ui_icons::textForCodepoint(kIconTrash));
  }
  if (watchButtonText_ != nullptr && !loadInProgress_) {
    watchButtonText_->setLocalizedText(i18n::message("records.watch.label"));
  }
  if (gbattleButtonText_ != nullptr && !loadInProgress_) {
    gbattleButtonText_->setText("G-BATTLE");
  }
  if (resultButtonText_ != nullptr) {
    resultButtonText_->setLocalizedText(resultRecallInProgress_ ? i18n::message("records.loading.progress")
                                                       : i18n::message("records.view_result.label"));
  }
  if (exportButtonText_ != nullptr) {
    exportButtonText_->setLocalizedText(exportInProgress_ ? i18n::message("records.exporting.label")
                                                 : i18n::message("records.export_video.label"));
  }

  if (filterButton_ != nullptr) {
    const bool filterVisible =
        !watchOptionsMode && !optionsMode && !progressMode &&
        !deleteConfirmationMode;
    filterButton_->setVisible(filterVisible);
    filterButton_->setWidth(filterVisible ? 54.0f : 0.0f);
  }
  if (shareButton_ != nullptr) {
    const bool visible =
        shareAvailable && fileActions.shareVisible && !deleteConfirmationMode;
    shareButton_->setVisible(visible);
    shareButton_->setWidth(visible ? 54.0F : 0.0F);
  }
  if (deleteButton_ != nullptr) {
    const bool visible =
        removeAvailable && fileActions.deleteVisible && !deleteConfirmationMode;
    deleteButton_->setVisible(visible);
    deleteButton_->setWidth(visible ? 54.0F : 0.0F);
  }
  if (watchButton_ != nullptr) {
    const bool visible = watchVisible;
    watchButton_->setVisible(visible);
    watchButton_->setWidth(
        visible ? (watchOptionsMode ? 160.0F : 124.0F) : 0.0F);
  }
  if (gbattleButton_ != nullptr) {
    const bool visible = gbattleVisible;
    gbattleButton_->setVisible(visible);
    gbattleButton_->setWidth(visible ? 144.0F : 0.0F);
  }
  if (resultButton_ != nullptr) {
    const bool visible = resultVisible;
    resultButton_->setVisible(visible);
    resultButton_->setWidth(visible ? 142.0F : 0.0F);
  }
  if (exportButton_ != nullptr) {
    const bool visible = exportVisible;
    exportButton_->setVisible(visible);
    exportButton_->setWidth(
        visible ? (optionsMode ? 160.0F : 142.0F) : 0.0F);
  }

  styleThemedActionButton(closeButton_, closeButtonText_,
                          !modalOperationInProgress, app_theme::control,
                          app_theme::controlHover, app_theme::controlPressed,
                          app_theme::hairlineStrong);
  styleThemedActionButton(shareButton_, shareButtonText_,
                          shareAvailable && fileActions.shareVisible &&
                              fileActions.enabled && !deleteConfirmationMode,
                          app_theme::infoAction, app_theme::infoActionHover,
                          app_theme::infoActionPressed, app_theme::accentBorder);
  styleThemedActionButton(deleteButton_, deleteButtonText_,
                          removeAvailable && fileActions.deleteVisible &&
                              fileActions.enabled && !deleteConfirmationMode,
                          app_theme::warningAction, app_theme::warningActionHover,
                          app_theme::warningActionPressed, app_theme::amber);
  if (replay_record_filters::hasActiveCriteria(filters_) || filterSortMode) {
    styleThemedActionButton(
        filterButton_, filterButtonText_,
        !watchOptionsMode && !optionsMode && !progressMode &&
            !modalOperationInProgress,
        app_theme::primaryAction, app_theme::primaryActionHover,
        app_theme::primaryActionPressed, app_theme::accentBorderStrong);
  } else {
    styleThemedActionButton(
        filterButton_, filterButtonText_,
        !watchOptionsMode && !optionsMode && !progressMode &&
            !modalOperationInProgress,
        app_theme::control, app_theme::controlHover, app_theme::controlPressed,
        app_theme::hairlineStrong);
  }
  styleThemedActionButton(watchButton_, watchButtonText_,
                          watchVisible && !modalOperationInProgress,
                          app_theme::infoAction, app_theme::infoActionHover,
                          app_theme::infoActionPressed, app_theme::accentBorder);
  styleThemedActionButton(gbattleButton_, gbattleButtonText_,
                          gbattleVisible && !modalOperationInProgress,
                          app_theme::warningAction, app_theme::warningActionHover,
                          app_theme::warningActionPressed, app_theme::amber);
  styleThemedActionButton(resultButton_, resultButtonText_,
                          resultAction.enabled, app_theme::successAction,
                          app_theme::successActionHover,
                          app_theme::successActionPressed, app_theme::lime);
  styleThemedActionButton(exportButton_, exportButtonText_,
                          exportVisible && !modalOperationInProgress,
                          app_theme::violetAction, app_theme::violetActionHover,
                          app_theme::violetActionPressed,
                          app_theme::violetActionHover);

  if (rendering::compactMenuCanvasActive) resize(rendering::window_width, rendering::window_height);
  if (root_ != nullptr) {
    root_->applyYogaLayoutFromRoot();
  }
}

void ReplayRecordsModal::refreshFilterSortButtons() {
  for (const replay_records_modal::ClearFilterButton &item : clearFilterButtons_) {
    styleOptionButton(item.button, item.text,
                      item.rank == filters_.clearMarkRank);
  }
  for (const replay_records_modal::OptionFilterButton &item : playOptionFilterButtons_) {
    const std::optional<std::string> normalized =
        item.option.has_value()
            ? std::optional<std::string>(
                  play_options::normalizePlayOption(*item.option))
            : std::nullopt;
    styleOptionButton(item.button, item.text,
                      normalized == filters_.playOption);
  }
  for (const replay_records_modal::ScoreRankFilterButton &item : scoreRankFilterButtons_) {
    if (item.rank.has_value() && !scoreRankFilterAvailable()) {
      styleThemedActionButton(item.button, item.text, false, app_theme::control,
                              app_theme::controlHover, app_theme::controlPressed,
                              app_theme::hairlineStrong);
    } else {
      styleOptionButton(item.button, item.text,
                        item.rank == filters_.scoreRank);
    }
  }
  for (const replay_records_modal::SortButton &item : sortButtons_) {
    styleOptionButton(item.button, item.text,
                      item.criterion == filters_.sort);
  }
}

void ReplayRecordsModal::refreshExportOptionButtons() {
  const bool autoPlaySelection = selectedIsAutoPlay();
  const bool autoKeySound = autoPlaySelection || replayPreferences_.autoKeySound;
  styleOptionButton(keysoundAutoButton_, keysoundAutoButtonText_, autoKeySound);
  styleOptionButton(keysoundInputButton_, keysoundInputButtonText_, !autoKeySound);
  styleOptionButton(exportKeysoundAutoButton_, exportKeysoundAutoButtonText_, autoKeySound);
  styleOptionButton(exportKeysoundInputButton_, exportKeysoundInputButtonText_, !autoKeySound);
  keysoundInputButton_->setEnabled(!autoPlaySelection);
  exportKeysoundInputButton_->setEnabled(!autoPlaySelection);
  styleOptionButton(fps60Button_, fps60ButtonText_, replayPreferences_.exportFps == 60);
  styleOptionButton(fps120Button_, fps120ButtonText_, replayPreferences_.exportFps == 120);
  styleOptionButton(resolution1080Button_, resolution1080ButtonText_,
                    !replayPreferences_.exportFullResolution);
  styleOptionButton(resolutionFullButton_, resolutionFullButtonText_,
                    replayPreferences_.exportFullResolution);
  styleOptionButton(resultIncludeButton_, resultIncludeButtonText_,
                    selectedExportIncludeResultScreen_);
  styleOptionButton(resultSkipButton_, resultSkipButtonText_,
                    !selectedExportIncludeResultScreen_);
  if (autoPlaySelection) {
    styleThemedActionButton(touchShowButton_, touchShowButtonText_, false,
                            app_theme::control, app_theme::controlHover,
                            app_theme::controlPressed, app_theme::hairlineStrong);
    styleOptionButton(touchHideButton_, touchHideButtonText_, true);
    styleThemedActionButton(exportTouchShowButton_, exportTouchShowButtonText_,
                            false, app_theme::control, app_theme::controlHover,
                            app_theme::controlPressed, app_theme::hairlineStrong);
    styleOptionButton(exportTouchHideButton_, exportTouchHideButtonText_, true);
    styleThemedActionButton(ghostShowButton_, ghostShowButtonText_, false,
                            app_theme::control, app_theme::controlHover,
                            app_theme::controlPressed, app_theme::hairlineStrong);
    styleOptionButton(ghostHideButton_, ghostHideButtonText_, true);
    styleThemedActionButton(exportGhostShowButton_, exportGhostShowButtonText_,
                            false, app_theme::control, app_theme::controlHover,
                            app_theme::controlPressed, app_theme::hairlineStrong);
    styleOptionButton(exportGhostHideButton_, exportGhostHideButtonText_, true);
    return;
  }
  styleOptionButton(touchShowButton_, touchShowButtonText_,
                    replayPreferences_.renderTouchPoints);
  styleOptionButton(touchHideButton_, touchHideButtonText_,
                    !replayPreferences_.renderTouchPoints);
  styleOptionButton(exportTouchShowButton_, exportTouchShowButtonText_,
                    replayPreferences_.renderTouchPoints);
  styleOptionButton(exportTouchHideButton_, exportTouchHideButtonText_,
                    !replayPreferences_.renderTouchPoints);
  styleOptionButton(ghostShowButton_, ghostShowButtonText_,
                    replayPreferences_.renderGhosts);
  styleOptionButton(ghostHideButton_, ghostHideButtonText_,
                    !replayPreferences_.renderGhosts);
  styleOptionButton(exportGhostShowButton_, exportGhostShowButtonText_,
                    replayPreferences_.renderGhosts);
  styleOptionButton(exportGhostHideButton_, exportGhostHideButtonText_,
                    !replayPreferences_.renderGhosts);
}

void ReplayRecordsModal::showFilterSortOptions() {
  if (root_ == nullptr || filterSortContent_ == nullptr) {
    return;
  }
  if (title_ != nullptr) title_->setLocalizedText(i18n::message("records.filter_sort.label"));
  if (listContent_ != nullptr) listContent_->setVisible(false);
  filterSortContent_->setVisible(true);
  if (watchOptionsContent_ != nullptr) watchOptionsContent_->setVisible(false);
  if (exportOptionsContent_ != nullptr) exportOptionsContent_->setVisible(false);
  if (exportProgressContent_ != nullptr) exportProgressContent_->setVisible(false);
  if (deleteConfirmationContent_ != nullptr) {
    deleteConfirmationContent_->setVisible(false);
  }
  exportSelection_.reset();
  refreshFilterSortButtons();
  refreshActions();
  root_->applyYogaLayoutFromRoot();
}

void ReplayRecordsModal::showExportOptions() {
  if (root_ == nullptr || !selected_.has_value() ||
      resultRecordActionTarget(*selected_, ResultRecordAction::VideoExport) ==
          ResultRecordActionTarget::None) {
    return;
  }
  exportSelection_ = selected_;
  if (title_ != nullptr) title_->setLocalizedText(i18n::message("records.export_options.label"));
  if (listContent_ != nullptr) listContent_->setVisible(false);
  if (filterSortContent_ != nullptr) filterSortContent_->setVisible(false);
  if (watchOptionsContent_ != nullptr) watchOptionsContent_->setVisible(false);
  if (exportOptionsContent_ != nullptr) exportOptionsContent_->setVisible(true);
  if (exportProgressContent_ != nullptr) exportProgressContent_->setVisible(false);
  if (deleteConfirmationContent_ != nullptr) {
    deleteConfirmationContent_->setVisible(false);
  }
  selectedExportIncludeResultScreen_ = true;
  refreshExportOptionButtons();
  refreshActions();
  root_->applyYogaLayoutFromRoot();
}

void ReplayRecordsModal::showDeleteConfirmation() {
  if (!selected_.has_value() || documentHandoffActive_ || exportInProgress_ ||
      resultRecallInProgress_ || irUploadInProgress_) {
    return;
  }
  const auto selection =
      replay::replayFileActionSelection(*selected_, true);
  if (deleteConfirmationContent_ == nullptr ||
      !deleteConfirmation_.begin(selection)) {
    return;
  }
  if (title_ != nullptr) title_->setLocalizedText(i18n::message("records.confirm_replay_deletion.label"));
  if (listContent_ != nullptr) listContent_->setVisible(false);
  if (filterSortContent_ != nullptr) filterSortContent_->setVisible(false);
  if (watchOptionsContent_ != nullptr) watchOptionsContent_->setVisible(false);
  if (exportOptionsContent_ != nullptr) exportOptionsContent_->setVisible(false);
  if (exportProgressContent_ != nullptr) exportProgressContent_->setVisible(false);
  deleteConfirmationContent_->setVisible(true);
  refreshActions();
  root_->applyYogaLayoutFromRoot();
}

void ReplayRecordsModal::cancelDeleteConfirmation() {
  deleteConfirmation_.cancel();
  if (deleteConfirmationContent_ != nullptr) {
    deleteConfirmationContent_->setVisible(false);
  }
  showListPage();
  if (title_ != nullptr) title_->setLocalizedText(i18n::message("records.records.label"));
  if (list_ != nullptr) {
    list_->restoreSelection(selectedIndex_);
  }
  refreshActions();
  if (root_ != nullptr) {
    root_->applyYogaLayoutFromRoot();
  }
}

void ReplayRecordsModal::dispatchWatch(const ResultRecordSummary &summary) {
  const auto target =
      resultRecordActionTarget(summary, ResultRecordAction::Watch);
  if (target == ResultRecordActionTarget::ModernCourse &&
      summary.modernCourse.has_value()) {
    if (callbacks_.watchModernCourse) {
      callbacks_.watchModernCourse(record_, *summary.modernCourse);
    }
    return;
  }
  if (target == ResultRecordActionTarget::ModernChart &&
      summary.modern.has_value()) {
    if (callbacks_.watchModernChart) {
      callbacks_.watchModernChart(record_, *summary.modern);
    }
    return;
  }
  if (target == ResultRecordActionTarget::AutoPlay) {
    if (callbacks_.watchAutoPlay) {
      callbacks_.watchAutoPlay(record_);
    }
  }
}

void ReplayRecordsModal::dispatchExport(const ResultRecordSummary &summary) {
  const auto target =
      resultRecordActionTarget(summary, ResultRecordAction::VideoExport);
  if (target == ResultRecordActionTarget::None) {
    return;
  }
  ReplayVideoExportOptions options;
  options.fps = replayPreferences_.exportFps;
  options.autoKeySound = summary.autoPlay || replayPreferences_.autoKeySound;
  options.includeResultScreen = selectedExportIncludeResultScreen_;
  options.renderTouchPoints =
      summary.autoPlay ? false : replayPreferences_.renderTouchPoints;
  options.renderReplayGhosts =
      summary.autoPlay ? false : replayPreferences_.renderGhosts;
  if (!replayPreferences_.exportFullResolution) {
    options.height = 1080;
  }
  if (target == ResultRecordActionTarget::ModernCourse &&
      summary.modernCourse.has_value()) {
    if (callbacks_.exportModernCourse) {
      callbacks_.exportModernCourse(*summary.modernCourse, options);
    }
    return;
  }
  if (target == ResultRecordActionTarget::ModernChart &&
      summary.modern.has_value()) {
    if (callbacks_.exportModernChart) {
      callbacks_.exportModernChart(record_, *summary.modern, options);
    }
    return;
  }
  if (target == ResultRecordActionTarget::AutoPlay) {
    if (callbacks_.exportAutoPlay) {
      callbacks_.exportAutoPlay(record_, options);
    }
  }
}

void ReplayRecordsModal::dispatchResult(const ResultRecordSummary &summary) {
  const auto target =
      resultRecordActionTarget(summary, ResultRecordAction::ResultRecall);
  if (target == ResultRecordActionTarget::ModernCourse &&
      summary.modernCourse.has_value()) {
    if (callbacks_.recallModernCourse) {
      callbacks_.recallModernCourse(*summary.modernCourse,
                                    summary.capabilities.retrySame);
    }
    return;
  }
  if (target == ResultRecordActionTarget::ModernChart &&
      summary.modern.has_value()) {
    if (callbacks_.recallModernChart) {
      callbacks_.recallModernChart(record_, *summary.modern);
    }
    return;
  }
  const auto *remoteIdentity =
      std::get_if<IrRemoteRecordId>(&summary.identity);
  if (target != ResultRecordActionTarget::Remote ||
      remoteIdentity == nullptr || !stableKey_.has_value()) {
    return;
  }
  if (callbacks_.recallRemote) {
    callbacks_.recallRemote(*remoteIdentity, *stableKey_);
  }
}

void ReplayRecordsModal::showListPage() {
  if (title_ != nullptr) title_->setLocalizedText(i18n::message("records.records.label"));
  if (listContent_ != nullptr) listContent_->setVisible(true);
  if (filterSortContent_ != nullptr) filterSortContent_->setVisible(false);
  if (watchOptionsContent_ != nullptr) watchOptionsContent_->setVisible(false);
  if (exportOptionsContent_ != nullptr) exportOptionsContent_->setVisible(false);
  if (exportProgressContent_ != nullptr) exportProgressContent_->setVisible(false);
  if (deleteConfirmationContent_ != nullptr) {
    deleteConfirmationContent_->setVisible(false);
  }
}

bool ReplayRecordsModal::selectedIsAutoPlay() const {
  if (exportOptionsContent_ != nullptr &&
      exportOptionsContent_->getVisible() &&
      exportSelection_.has_value()) {
    return exportSelection_->autoPlay;
  }
  return selected_.has_value() && selected_->autoPlay;
}

bool ReplayRecordsModal::scoreRankFilterAvailable() const {
  return replay_record_filters::supportsScoreRankFilter(records_);
}

bool ReplayRecordsModal::operationInProgress() const noexcept {
  return exportInProgress_ || resultRecallInProgress_ || irUploadInProgress_ ||
         loadInProgress_ || documentHandoffActive_;
}

bool ReplayRecordsModal::canHide() const noexcept {
  return !operationInProgress();
}

void ReplayRecordsModal::updateTitleReset() {
  if (!titleResetPending_) {
    return;
  }
  if (irUploadInProgress_) {
    return;
  }
  if (SDL_GetTicks() < titleResetAt_) {
    return;
  }
  titleResetPending_ = false;
  if (root_ != nullptr && root_->getVisible() && title_ != nullptr) {
    const char *key = nullptr;
    if (listContent_ && listContent_->getVisible()) key = "records.records.label";
    else if (watchOptionsContent_ && watchOptionsContent_->getVisible()) key = "records.watch_options.label";
    else if (exportOptionsContent_ && exportOptionsContent_->getVisible()) key = "records.export_options.label";
    else if (filterSortContent_ && filterSortContent_->getVisible()) key = "records.filter_sort.label";
    else if (deleteConfirmationContent_ && deleteConfirmationContent_->getVisible()) key = "records.confirm_replay_deletion.label";
    if (key) title_->setLocalizedText(i18n::message(key));
    root_->applyYogaLayoutFromRoot();
  }
}
