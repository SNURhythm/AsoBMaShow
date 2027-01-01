#include "../i18n/Localization.h"
#include "IrRankingModal.h"

#include "IrRankingService.h"
#include "IrRankingTableViewport.h"
#include "../rendering/common.h"
#include "../targets.h"
#include "../view/Button.h"
#include "../view/ClearLampColors.h"
#include "../view/IconText.h"
#include "../view/OverlayPortal.h"
#include "../view/RecyclerView.h"
#include "../view/TextView.h"
#include "../view/AppTheme.h"

#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
#include "../iOSNatives.hpp"
#endif

#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <utility>

namespace ir {
namespace {

constexpr const char *kFont = app_theme::font;
constexpr uint32_t kIconXmark = 0xf00d;
constexpr int kPanelMaximumWidth = 1180;
constexpr int kPanelMaximumHeight = 840;
constexpr int kPanelMargin = 24;
constexpr float kRankingRowHorizontalPadding = 12.0F;
constexpr float kRankingColumnGap = 10.0F;
constexpr float kRankColumnWidth = 58.0F;
constexpr float kScoreColumnWidth = 152.0F;
constexpr float kRateColumnWidth = 86.0F;
constexpr float kLampColumnWidth = 174.0F;
constexpr float kCompactLampColumnWidth = 92.0F;
constexpr float kBadPointsColumnWidth = 62.0F;
constexpr float kMaxComboColumnWidth = 88.0F;
constexpr float kAchievedColumnWidth = 172.0F;

struct SafeInsets {
  int top = 0;
  int left = 0;
  int bottom = 0;
  int right = 0;
};

SafeInsets safeInsets() {
  SafeInsets result;
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  const auto normalized = GetIOSSafeAreaInsetsNormalized();
  result.top = static_cast<int>(std::lround(
      normalized.top * static_cast<float>(rendering::window_height)));
  result.left = static_cast<int>(std::lround(
      normalized.left * static_cast<float>(rendering::window_width)));
  result.bottom = static_cast<int>(std::lround(
      normalized.bottom * static_cast<float>(rendering::window_height)));
  result.right = static_cast<int>(std::lround(
      normalized.right * static_cast<float>(rendering::window_width)));
#endif
  return result;
}

TextView *makeText(int size, TextView::TextAlign align = TextView::LEFT) {
  auto *text = new TextView(kFont, size);
  text->setAlign(align);
  text->setVAlign(TextView::MIDDLE);
  text->setOverflow(TextView::TextOverflow::Hidden);
  text->setThemedColor(app_theme::textPrimary);
  return text;
}

void addRegionRule(View *region, Edge edge = Edge::Bottom) {
  auto *rule = new View();
  rule->setPositionType(YGPositionTypeAbsolute);
  rule->setPosition(Edge::Left, 0)->setPosition(edge, 0);
  rule->setWidthPercent(100)->setHeight(1);
  rule->setThemedBackgroundColor(app_theme::hairline);
  region->addView(rule);
}

TextView *makeRankingLampBadge() {
  auto *lamp = makeText(15, TextView::CENTER);
  lamp->setWidth(kLampColumnWidth)->setHeight(32);
  lamp->setCornerRadius(0);
  return lamp;
}

TextView *makeScoreDetailLampBadge() {
  auto *lamp = makeRankingLampBadge();
  configureIrRankingDetailLampBadge(*lamp);
  return lamp;
}

Button *makeActionButton(const i18n::Text &label, int width,
                         std::function<void()> action) {
  auto *button = new Button();
  auto *text = makeText(19, TextView::CENTER);
  text->setLocalizedText(label);
  button->setContentView(text);
  button->setWidth(width)->setHeight(48)->setFlexShrink(0);
  button->setCornerRadius(app_theme::controlRadius());
  button->setThemedBackgroundColors(app_theme::control, app_theme::controlHover,
                                    app_theme::controlPressed);
  button->setThemedBorderColors(app_theme::hairlineStrong,
                                app_theme::accentBorderStrong,
                                app_theme::accentBorderStrong);
  button->setStyledBorderWidth(1);
  button->setOnClickListener(std::move(action));
  return button;
}

Button *makeIconActionButton(uint32_t codepoint,
                             std::function<void()> action) {
  auto *button = new Button();
  auto *icon = new TextView(ui_icons::kFontAwesomeSolidPath, 22);
  icon->setText(ui_icons::textForCodepoint(codepoint));
  icon->setAlign(TextView::CENTER);
  icon->setVAlign(TextView::MIDDLE);
  icon->setThemedColor(app_theme::textPrimary);
  button->setContentView(icon);
  button->setWidth(48)->setHeight(48)->setFlexShrink(0);
  button->setCornerRadius(app_theme::controlRadius());
  button->setThemedBackgroundColors(app_theme::control, app_theme::controlHover,
                                    app_theme::controlPressed);
  button->setThemedBorderColors(app_theme::hairlineStrong,
                                app_theme::accentBorderStrong,
                                app_theme::accentBorderStrong);
  button->setStyledBorderWidth(1);
  button->setOnClickListener(std::move(action));
  return button;
}

View *makeMetricCardWithValue(i18n::Text label, TextView *&value,
                              TextView *valueView) {
  auto *card = new View();
  card->setFlex(1.0F)->setMinWidth(0);
  card->setFlexDirection(FlexDirection::Column);
  card->setPadding(Edge::All, 10);
  card->setGap(4);
  addRegionRule(card, Edge::Top);
  auto *caption = makeText(14);
  caption->setLocalizedText(label);
  caption->setThemedColor(app_theme::textMuted);
  value = valueView;
  card->addView(caption);
  card->addView(value);
  return card;
}

View *makeMetricCard(i18n::Text label, TextView *&value, int valueSize = 22) {
  return makeMetricCardWithValue(std::move(label), value, makeText(valueSize));
}

class ModalScrim final : public View {
public:
  explicit ModalScrim(std::function<void()> requestClose)
      : requestClose_(std::move(requestClose)) {}

private:
  bool handleEventsImpl(SDL_Event &event) override {
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.repeat == 0 &&
        (event.key.key == SDLK_ESCAPE ||
         event.key.key == SDLK_AC_BACK)) {
      requestClose_();
    }
    return false;
  }

  std::function<void()> requestClose_;
};

class RankingRowView final : public View {
public:
  RankingRowView() {
    setFlexDirection(FlexDirection::Column);
    setAlignItems(YGAlignStretch);
    setPadding(Edge::Left, kRankingRowHorizontalPadding);
    setPadding(Edge::Right, kRankingRowHorizontalPadding);
    setPadding(Edge::Top, 5);
    setPadding(Edge::Bottom, 5);
    setGap(2);

    primary_ = new View();
    primary_->setFlexDirection(FlexDirection::Row);
    primary_->setAlignItems(YGAlignCenter);
    primary_->setGap(kRankingColumnGap);
    primary_->setFlex(1);

    rank_ = makeText(18, TextView::CENTER);
    rank_->setWidth(kRankColumnWidth);
    player_ = makeText(19);
    player_->setFlex(1);
    score_ = makeText(17, TextView::RIGHT);
    score_->setWidth(kScoreColumnWidth);
    rate_ = makeText(17, TextView::RIGHT);
    rate_->setWidth(kRateColumnWidth);
    lamp_ = makeRankingLampBadge();
    badPoints_ = makeText(17, TextView::RIGHT);
    badPoints_->setWidth(kBadPointsColumnWidth);
    combo_ = makeText(17, TextView::RIGHT);
    combo_->setWidth(kMaxComboColumnWidth);
    time_ = makeText(15, TextView::RIGHT);
    time_->setWidth(kAchievedColumnWidth);
    primary_->addView(rank_);
    primary_->addView(player_);
    primary_->addView(score_);
    primary_->addView(rate_);
    primary_->addView(lamp_);
    primary_->addView(badPoints_);
    primary_->addView(combo_);
    primary_->addView(time_);
    addView(primary_);
    addRegionRule(this);
  }

  void bind(const IrRankingRowPresentation &row) {
    rank_->setText(row.rankText);
    player_->setText(row.playerText);
    score_->setText(row.scoreText);
    rate_->setText(row.rateText);
    std::string lampLabel = row.lampText;
    if (row.compact && lampLabel.ends_with(" CLEAR")) lampLabel.resize(lampLabel.size() - 6);
    lamp_->setText(lampLabel);
    lamp_->setAutoFitText(true);
    badPoints_->setText(row.badPointsText);
    combo_->setText(row.maxComboText);
    time_->setText(row.achievementTimeText);
    const Color lampColor = clearLampColorForRank(row.clearType);
    lamp_->setBackgroundColor(lampColor);
    lamp_->setColor(app_theme::sdl(app_theme::textOn(lampColor)));
    setBackgroundColor(row.highlighted
                           ? app_theme::withAlpha(app_theme::cyan(), 42)
                           : app_theme::panelSubtle());
    player_->setThemedColor(row.highlighted ? app_theme::cyan
                                            : app_theme::textPrimary);

    primary_->setGap(row.compact ? 8 : kRankingColumnGap);
    score_->setWidth(row.compact ? 120 : kScoreColumnWidth);
    rate_->setWidth(row.compact ? 70 : kRateColumnWidth);
    badPoints_->setWidth(row.compact ? 44 : kBadPointsColumnWidth);
    combo_->setWidth(row.compact ? 68 : kMaxComboColumnWidth);
    time_->setWidth(row.compact ? 140 : kAchievedColumnWidth);
    lamp_->setWidth(row.compact ? kCompactLampColumnWidth : kLampColumnWidth);
    applyYogaLayout();
  }

private:
  View *primary_ = nullptr;
  TextView *rank_ = nullptr;
  TextView *player_ = nullptr;
  TextView *score_ = nullptr;
  TextView *rate_ = nullptr;
  TextView *lamp_ = nullptr;
  TextView *badPoints_ = nullptr;
  TextView *combo_ = nullptr;
  TextView *time_ = nullptr;
};

TextView *makeHeaderLabel(i18n::Text label, TextView::TextAlign align) {
  auto *text = makeText(14, align);
  text->setLocalizedText(label);
  text->setThemedColor(app_theme::textMuted);
  return text;
}

class RankingTableHeaderView final : public View {
public:
  RankingTableHeaderView() {
    setFlexDirection(FlexDirection::Row);
    setAlignItems(YGAlignCenter);
    setPadding(Edge::Left, kRankingRowHorizontalPadding);
    setPadding(Edge::Right, kRankingRowHorizontalPadding);
    setGap(kRankingColumnGap);
    setHeight(34);
    setFlexShrink(0);
    setThemedBackgroundColor(app_theme::fieldInk);
    setCornerRadius(app_theme::controlRadius());

    rank_ = makeHeaderLabel(i18n::message("ir.ranking.table.rank.label"), TextView::CENTER);
    rank_->setWidth(kRankColumnWidth);
    player_ = makeHeaderLabel(i18n::message("ir.ranking.table.player.label"), TextView::LEFT);
    player_->setFlex(1);
    score_ = makeHeaderLabel(i18n::message("ir.ranking.table.ex_score.label"), TextView::RIGHT);
    score_->setWidth(kScoreColumnWidth);
    rate_ = makeHeaderLabel(i18n::message("ir.ranking.table.ex_rate.label"), TextView::RIGHT);
    rate_->setWidth(kRateColumnWidth);
    lamp_ = makeHeaderLabel(i18n::message("ir.ranking.table.lamp.label"), TextView::CENTER);
    lamp_->setWidth(kLampColumnWidth);
    badPoints_ = makeHeaderLabel("BP", TextView::RIGHT);
    badPoints_->setWidth(kBadPointsColumnWidth);
    combo_ = makeHeaderLabel(i18n::message("ir.ranking.table.max_combo.label"), TextView::RIGHT);
    combo_->setWidth(kMaxComboColumnWidth);
    time_ = makeHeaderLabel(i18n::message("ir.ranking.table.achieved.label"), TextView::RIGHT);
    time_->setWidth(kAchievedColumnWidth);

    addView(rank_);
    addView(player_);
    addView(score_);
    addView(rate_);
    addView(lamp_);
    addView(badPoints_);
    addView(combo_);
    addView(time_);
  }

  void bind(int width) {
    const bool compact = useCompactIrRankingColumns(width);
    setGap(compact ? 8 : kRankingColumnGap);
    score_->setWidth(compact ? 120 : kScoreColumnWidth);
    rate_->setWidth(compact ? 70 : kRateColumnWidth);
    badPoints_->setWidth(compact ? 44 : kBadPointsColumnWidth);
    combo_->setWidth(compact ? 68 : kMaxComboColumnWidth);
    time_->setWidth(compact ? 140 : kAchievedColumnWidth);
    lamp_->setWidth(compact ? kCompactLampColumnWidth : kLampColumnWidth);
    applyYogaLayout();
  }

private:
  TextView *rank_ = nullptr;
  TextView *player_ = nullptr;
  TextView *score_ = nullptr;
  TextView *rate_ = nullptr;
  TextView *lamp_ = nullptr;
  TextView *badPoints_ = nullptr;
  TextView *combo_ = nullptr;
  TextView *time_ = nullptr;
};

} // namespace

struct IrRankingModal::Impl {
  OverlayPortal &portal;
  IrRankingService &service;
  IrRankingModalModel model;
  ModalScrim *root = nullptr;
  View *panel = nullptr;
  TextView *headerTitle = nullptr;
  TextView *chartTitle = nullptr;
  TextView *fetchedAt = nullptr;
  Button *refreshButton = nullptr;
  Button *closeButton = nullptr;
  View *comparisonCard = nullptr;
  TextView *comparison = nullptr;
  TextView *status = nullptr;
  TextView *detail = nullptr;
  Button *retryButton = nullptr;
  View *rankingTabs = nullptr;
  Button *topTab = nullptr;
  Button *nearbyTab = nullptr;
  std::array<float, 2> tabScrollOffsets{};
  std::array<bool, 2> tabVisited{};
  RankingTableViewport *rankingTable = nullptr;
  RankingTableHeaderView *tableHeader = nullptr;
  RecyclerView<IrChartRankingEntry> *list = nullptr;
  TextView *paginationStatus = nullptr;
  ModalScrim *scoreDetailRoot = nullptr;
  View *scoreDetailPanel = nullptr;
  TextView *scoreDetailTitle = nullptr;
  TextView *scoreDetailScore = nullptr;
  TextView *scoreDetailRate = nullptr;
  TextView *scoreDetailLamp = nullptr;
  View *scoreDetailJudgements = nullptr;
  TextView *scoreDetailJudgementUnavailable = nullptr;
  TextView *scoreDetailKpoorNote = nullptr;
  std::array<TextView *, 6> scoreDetailJudgementLabels{};
  std::array<TextView *, 3> scoreDetailJudgementHeadings{};
  std::array<TextView *, 5> scoreDetailTotals{};
  std::array<TextView *, 5> scoreDetailEarly{};
  std::array<TextView *, 5> scoreDetailLate{};
  TextView *scoreDetailBadPoints = nullptr;
  TextView *scoreDetailMaxCombo = nullptr;
  TextView *scoreDetailAchievementTime = nullptr;
  std::shared_ptr<const IrChartRanking> visibleRanking;
  bool open = false;
  bool closeRequested = false;
  bool scoreDetailOpen = false;
  int layoutWidth = 0;
  int layoutHeight = 0;
  SafeInsets layoutSafe;
  std::uint64_t languageRevision = 0;

  Impl(OverlayPortal &portalValue, IrRankingService &serviceValue)
      : portal(portalValue), service(serviceValue) {
    build();
  }

  ~Impl() {
    closeNow();
    delete root;
    delete scoreDetailRoot;
  }

  void requestClose() {
    closeRequested = true;
    if (root != nullptr) {
      root->setVisible(false);
    }
  }

  void build() {
    panel = new View();
    root = new ModalScrim([this]() { requestClose(); });
    root->setPositionType(YGPositionTypeAbsolute);
    root->setPosition(Edge::Left, 0);
    root->setPosition(Edge::Top, 0);
    root->setFlexDirection(FlexDirection::Column);
    root->setAlignItems(YGAlignCenter);
    root->setJustifyContent(YGJustifyCenter);
    root->setThemedBackgroundColor(app_theme::scrim);

    panel->setFlexDirection(FlexDirection::Column);
    panel->setAlignItems(YGAlignStretch);
    panel->setPadding(Edge::All, 18);
    panel->setGap(8);
    panel->setThemedBackgroundColor(app_theme::panelStrong);
    panel->setCornerRadius(app_theme::panelRadius());
    panel->setThemedBorderColor(app_theme::hairlineStrong);
    panel->setBorderWidth(1);
    panel->setThemedShadow(app_theme::shadow, app_theme::kModalShadow);

    auto *header = new View();
    header->setFlexDirection(FlexDirection::Row);
    header->setAlignItems(YGAlignCenter);
    header->setGap(10);
    header->setHeight(52);
    header->setFlexShrink(0);
    headerTitle = new TextView(app_theme::boldFont, 26, TextView::FontWeight::Bold);
    headerTitle->setVAlign(TextView::MIDDLE);
    headerTitle->setOverflow(TextView::TextOverflow::Hidden);
    headerTitle->setMinWidth(0);
    headerTitle->setThemedColor(app_theme::textPrimary);
    headerTitle->setLocalizedText(i18n::message("ir.ranking.bokutachi_ranking.label"));
    headerTitle->setFlex(1);
    fetchedAt = makeText(15, TextView::RIGHT);
    fetchedAt->setThemedColor(app_theme::textMuted);
    fetchedAt->setWidth(220);
    refreshButton = makeActionButton(i18n::message("ir.ranking.refresh.label"), 112, [this]() { refresh(); });
    closeButton =
        makeIconActionButton(kIconXmark, [this]() { requestClose(); });
    header->addView(headerTitle);
    header->addView(closeButton);
    addRegionRule(header);
    panel->addView(header);

    chartTitle = makeText(21);
    chartTitle->setThemedColor(app_theme::textSecondary);
    chartTitle->setHeight(32);
    chartTitle->setFlexShrink(0);
    panel->addView(chartTitle);

    comparisonCard = new View();
    comparisonCard->setHeight(42);
    comparisonCard->setFlexShrink(0);
    comparisonCard->setPadding(Edge::Left, 14);
    comparisonCard->setPadding(Edge::Right, 14);
    addRegionRule(comparisonCard);
    comparison = makeText(17);
    comparisonCard->addView(comparison);
    panel->addView(comparisonCard);

    status = makeText(21, TextView::CENTER);
    status->setWrap(true);
    status->setHeight(64);
    status->setFlexShrink(0);
    panel->addView(status);
    detail = makeText(16, TextView::CENTER);
    detail->setWrap(true);
    detail->setThemedColor(app_theme::textSecondary);
    detail->setHeight(54);
    detail->setFlexShrink(0);
    panel->addView(detail);
    retryButton = makeActionButton(i18n::message("ir.ranking.retry.label"), 140, [this]() { refresh(); });
    retryButton->setAlignSelf(YGAlignCenter);
    panel->addView(retryButton);

    rankingTabs = new View();
    rankingTabs->setFlexDirection(FlexDirection::Row);
    rankingTabs->setGap(8);
    rankingTabs->setFlexShrink(0);
    topTab = makeActionButton(i18n::message("ir.ranking.top_tab.label"), 160,
                              [this]() { selectTab(IrRankingTab::Top); });
    nearbyTab = makeActionButton(i18n::message("ir.ranking.nearby_tab.label"), 160,
                                 [this]() { selectTab(IrRankingTab::Nearby); });
    for (auto *tab : {topTab, nearbyTab}) {
      tab->setFlex(1)->setMinWidth(0);
      rankingTabs->addView(tab);
    }
    panel->addView(rankingTabs);

    rankingTable = new RankingTableViewport();
    rankingTable->setFlexDirection(FlexDirection::Column);
    rankingTable->setAlignItems(YGAlignStretch);
    rankingTable->setFlexGrow(1);
    rankingTable->setFlexShrink(1);
    rankingTable->setFlexBasis(0);
    rankingTable->setMinHeight(0);
    auto *tableContent = new View();
    tableContent->setFlexDirection(FlexDirection::Column);
    tableContent->setAlignItems(YGAlignStretch);
    tableContent->setGap(0);
    rankingTable->setContentView(tableContent);
    tableHeader = new RankingTableHeaderView();
    tableContent->addView(tableHeader);

    list = new RecyclerView<IrChartRankingEntry>(
        [](const auto &left, const auto &right) {
          return left.rank == right.rank && left.playerName == right.playerName;
        });
    list->setFlexGrow(1);
    list->setFlexShrink(1);
    list->setFlexBasis(0);
    list->setMinHeight(0);
    list->itemHeight = 60;
    list->reserveScrollbarGutter = true;
    list->clearBackgroundColor();
    list->setBorderWidth(0);
    list->onCreateView = [](const auto &) { return new RankingRowView(); };
    list->onBind = [this](View *view, const auto &, int index, bool) {
      auto *row = dynamic_cast<RankingRowView *>(view);
      if (row != nullptr) {
        row->bind(model.row(index, view->getWidth()));
      }
    };
    list->onSelected = [this](const auto &, int index) {
      showScoreDetails(index);
    };
    tableContent->addView(list);
    panel->addView(rankingTable);
    paginationStatus = makeText(15, TextView::CENTER);
    paginationStatus->setThemedColor(app_theme::textMuted);
    paginationStatus->setWrap(true);
    paginationStatus->setHeight(44);
    paginationStatus->setFlexShrink(0);
    paginationStatus->setDisplay(YGDisplayNone);
    panel->addView(paginationStatus);
    auto *actionFooter = new View();
    actionFooter->setFlexDirection(FlexDirection::Row);
    actionFooter->setAlignItems(YGAlignCenter);
    actionFooter->setGap(12)->setHeight(60)->setFlexShrink(0);
    fetchedAt->setFlex(1)->setMinWidth(0);
    fetchedAt->setAlign(TextView::LEFT);
    actionFooter->addView(fetchedAt);
    actionFooter->addView(refreshButton);
    addRegionRule(actionFooter, Edge::Top);
    panel->addView(actionFooter);
    root->addView(panel);
    root->setVisible(false);
    buildScoreDetail();
  }

  void buildScoreDetail() {
    scoreDetailPanel = new View();
    scoreDetailRoot =
        new ModalScrim([this]() { hideScoreDetails(); });
    scoreDetailRoot->setPositionType(YGPositionTypeAbsolute);
    scoreDetailRoot->setPosition(Edge::Left, 0);
    scoreDetailRoot->setPosition(Edge::Top, 0);
    scoreDetailRoot->setFlexDirection(FlexDirection::Column);
    scoreDetailRoot->setAlignItems(YGAlignCenter);
    scoreDetailRoot->setJustifyContent(YGJustifyCenter);
    scoreDetailRoot->setThemedBackgroundColor(app_theme::scrim);

    scoreDetailPanel->setFlexDirection(FlexDirection::Column);
    scoreDetailPanel->setAlignItems(YGAlignStretch);
    scoreDetailPanel->setPadding(Edge::All, 18);
    scoreDetailPanel->setGap(12);
    scoreDetailPanel->setThemedBackgroundColor(app_theme::panelStrong);
    scoreDetailPanel->setCornerRadius(app_theme::panelRadius());
    scoreDetailPanel->setThemedBorderColor(app_theme::hairlineStrong);
    scoreDetailPanel->setBorderWidth(1);
    scoreDetailPanel->setThemedShadow(app_theme::shadow, app_theme::kModalShadow);

    auto *detailHeader = new View();
    detailHeader->setFlexDirection(FlexDirection::Row);
    detailHeader->setAlignItems(YGAlignCenter);
    detailHeader->setGap(10)->setHeight(52)->setFlexShrink(0);
    scoreDetailTitle = new TextView(app_theme::boldFont, 25, TextView::FontWeight::Bold);
    scoreDetailTitle->setVAlign(TextView::MIDDLE);
    scoreDetailTitle->setOverflow(TextView::TextOverflow::Hidden);
    scoreDetailTitle->setMinWidth(0);
    scoreDetailTitle->setThemedColor(app_theme::textPrimary);
    scoreDetailTitle->setFlex(1);
    detailHeader->addView(scoreDetailTitle);
    detailHeader->addView(
        makeIconActionButton(kIconXmark, [this]() { hideScoreDetails(); }));

    const auto makeMetricRow = [] {
      auto *row = new View();
      row->setFlexDirection(FlexDirection::Row);
      row->setAlignItems(YGAlignStretch);
      row->setGap(10)->setFlexShrink(0);
      return row;
    };
    auto *summary = makeMetricRow();
    summary->setHeight(82);
    summary->addView(makeMetricCard(i18n::message("ir.ranking.score_detail.ex_score.label"), scoreDetailScore));
    summary->addView(makeMetricCard(i18n::message("ir.ranking.score_detail.rate.label"), scoreDetailRate));
    summary->addView(makeMetricCardWithValue(
        i18n::message("ir.ranking.score_detail.lamp.label"), scoreDetailLamp, makeScoreDetailLampBadge()));

    scoreDetailJudgements = new View();
    scoreDetailJudgements->setFlexDirection(FlexDirection::Column);
    scoreDetailJudgements->setAlignItems(YGAlignStretch);
    scoreDetailJudgements->setHeight(230);
    scoreDetailJudgements->setFlexShrink(0);
    scoreDetailJudgements->setGap(2);
    scoreDetailJudgements->setPadding(Edge::All, 4);
    scoreDetailJudgements->setThemedBackgroundColor(app_theme::fieldInk);
    scoreDetailJudgements->setCornerRadius(app_theme::controlRadius());

    const auto makeJudgementHeaderCell = [] {
      auto *cell = makeText(14, TextView::RIGHT);
      cell->setThemedColor(app_theme::textMuted);
      return cell;
    };
    auto *judgementHeader = new View();
    judgementHeader->setFlexDirection(FlexDirection::Row);
    judgementHeader->setAlignItems(YGAlignCenter);
    judgementHeader->setHeight(30)->setFlexShrink(0);
    judgementHeader->setPadding(Edge::Left, 10);
    judgementHeader->setPadding(Edge::Right, 10);
    auto *judgementHeading = makeText(14);
    judgementHeading->setLocalizedText(i18n::message("ir.ranking.score_detail.judgment.label"));
    judgementHeading->setThemedColor(app_theme::textMuted);
    judgementHeading->setWidth(152);
    scoreDetailJudgementLabels[0] = judgementHeading;
    auto *totalHeading = makeJudgementHeaderCell();
    totalHeading->setLocalizedText(i18n::message("ir.ranking.score_detail.total.label"));
    scoreDetailJudgementHeadings[0] = totalHeading;
    auto *earlyHeading = makeJudgementHeaderCell();
    earlyHeading->setLocalizedText(i18n::message("ir.ranking.score_detail.early.label"));
    earlyHeading->setThemedColor(app_theme::fastFeedback);
    scoreDetailJudgementHeadings[1] = earlyHeading;
    auto *lateHeading = makeJudgementHeaderCell();
    lateHeading->setLocalizedText(i18n::message("ir.ranking.score_detail.late.label"));
    lateHeading->setThemedColor(app_theme::slowFeedback);
    scoreDetailJudgementHeadings[2] = lateHeading;
    judgementHeader->addView(judgementHeading);
    judgementHeader->addView(totalHeading);
    judgementHeader->addView(earlyHeading);
    judgementHeader->addView(lateHeading);
    scoreDetailJudgements->addView(judgementHeader);

    const auto makeJudgementRow =
        [this](i18n::Text label, std::size_t index,
               View::ThemeColorProvider labelColor) {
          auto *row = new View();
          row->setFlexDirection(FlexDirection::Row);
          row->setAlignItems(YGAlignCenter);
          row->setHeight(36)->setFlexShrink(0);
          row->setPadding(Edge::Left, 10);
          row->setPadding(Edge::Right, 10);
          row->setThemedBackgroundColor(app_theme::panelSubtle);

          auto *name = makeText(16);
          name->setLocalizedText(label);
          name->setThemedColor(std::move(labelColor));
          name->setWidth(152);
          scoreDetailJudgementLabels[index + 1] = name;
          scoreDetailTotals[index] = makeText(17, TextView::RIGHT);
          scoreDetailEarly[index] = makeText(17, TextView::RIGHT);
          scoreDetailEarly[index]->setThemedColor(app_theme::fastFeedback);
          scoreDetailLate[index] = makeText(17, TextView::RIGHT);
          scoreDetailLate[index]->setThemedColor(app_theme::slowFeedback);
          row->addView(name);
          row->addView(scoreDetailTotals[index]);
          row->addView(scoreDetailEarly[index]);
          row->addView(scoreDetailLate[index]);
          scoreDetailJudgements->addView(row);
        };
    makeJudgementRow("PGREAT", 0, app_theme::cyan);
    makeJudgementRow("GREAT", 1, app_theme::lime);
    makeJudgementRow("GOOD", 2, app_theme::amber);
    makeJudgementRow("BAD", 3, [] { return Color(255, 132, 96, 255); });
    makeJudgementRow("POOR", 4, app_theme::coral);

    scoreDetailJudgementUnavailable = makeText(17, TextView::CENTER);
    scoreDetailJudgementUnavailable->setLocalizedText(
        i18n::message("ir.ranking.score_detail.judgement_breakdown_unavailable_from_bokutachi_rankings.message"));
    scoreDetailJudgementUnavailable->setWrap(true);
    scoreDetailJudgementUnavailable->setHeight(88);
    scoreDetailJudgementUnavailable->setFlexShrink(0);
    scoreDetailJudgementUnavailable->setPadding(Edge::All, 12);
    scoreDetailJudgementUnavailable->setThemedColor(app_theme::textSecondary);
    scoreDetailJudgementUnavailable->setThemedBackgroundColor(
        app_theme::panelSubtle);
    scoreDetailJudgementUnavailable->setCornerRadius(app_theme::controlRadius());

    scoreDetailKpoorNote = makeText(14, TextView::CENTER);
    scoreDetailKpoorNote->setLocalizedText(
        i18n::message("ir.ranking.score_detail.judgements.kpoor_unavailable_notice"));
    scoreDetailKpoorNote->setWrap(true);
    scoreDetailKpoorNote->setHeight(32);
    scoreDetailKpoorNote->setFlexShrink(0);
    scoreDetailKpoorNote->setThemedColor(app_theme::textMuted);

    auto *metadata = makeMetricRow();
    metadata->setHeight(82);
    metadata->addView(makeMetricCard("BP", scoreDetailBadPoints));
    metadata->addView(makeMetricCard(i18n::message("ir.ranking.score_detail.max_combo.label"), scoreDetailMaxCombo));
    metadata->addView(
        makeMetricCard(i18n::message("ir.ranking.score_detail.achieved.label"), scoreDetailAchievementTime, 16));

    addRegionRule(detailHeader);
    scoreDetailPanel->addView(detailHeader);
    scoreDetailPanel->addView(summary);
    scoreDetailPanel->addView(scoreDetailJudgements);
    scoreDetailPanel->addView(scoreDetailJudgementUnavailable);
    scoreDetailPanel->addView(scoreDetailKpoorNote);
    scoreDetailPanel->addView(metadata);
    scoreDetailRoot->addView(scoreDetailPanel);
    scoreDetailRoot->setVisible(false);
  }

  void applyScoreDetailJudgementColumnLayout() {
    constexpr float kTableHorizontalPadding = 8.0f;
    constexpr float kRowHorizontalPadding = 20.0f;
    const auto columns = layoutIrRankingJudgementColumns(
        static_cast<float>(scoreDetailJudgements->getWidth()) -
        kTableHorizontalPadding - kRowHorizontalPadding);
    const auto fixWidth = [](View *cell, float width) {
      cell->setWidth(width);
      cell->setFlexGrow(0);
      cell->setFlexBasis(width);
      cell->setFlexShrink(0);
    };
    for (auto *label : scoreDetailJudgementLabels) {
      fixWidth(label, columns.labelWidth);
    }
    for (auto *heading : scoreDetailJudgementHeadings) {
      fixWidth(heading, columns.valueWidth);
    }
    for (std::size_t row = 0; row < scoreDetailTotals.size(); ++row) {
      fixWidth(scoreDetailTotals[row], columns.valueWidth);
      fixWidth(scoreDetailEarly[row], columns.valueWidth);
      fixWidth(scoreDetailLate[row], columns.valueWidth);
    }
  }

  void updateScoreDetailLayout(const SafeInsets &safe) {
    const auto geometry =
        layoutIrRankingPanel({.viewportWidth = rendering::window_width,
                              .viewportHeight = rendering::window_height,
                              .safeTop = safe.top,
                              .safeLeft = safe.left,
                              .safeBottom = safe.bottom,
                              .safeRight = safe.right,
                              .margin = 36,
                              .maximumWidth = 760,
                              .maximumHeight = 620});
    scoreDetailRoot->setSize(rendering::window_width, rendering::window_height);
    scoreDetailRoot->setPadding(Edge::Top, safe.top + 36);
    scoreDetailRoot->setPadding(Edge::Bottom, safe.bottom + 36);
    scoreDetailRoot->setPadding(Edge::Left, safe.left + 36);
    scoreDetailRoot->setPadding(Edge::Right, safe.right + 36);
    scoreDetailPanel->setWidth(static_cast<float>(geometry.width));
    scoreDetailPanel->setHeight(static_cast<float>(geometry.height));
    scoreDetailRoot->applyYogaLayout();
    applyScoreDetailJudgementColumnLayout();
    scoreDetailRoot->applyYogaLayout();
  }

  void hideScoreDetails() {
    portal.dismiss(scoreDetailRoot);
    scoreDetailRoot->setVisible(false);
    scoreDetailOpen = false;
  }

  void showScoreDetails(int index) {
    const auto detailValue = model.scoreDetail(index);
    if (!detailValue) {
      return;
    }
    hideScoreDetails();
    const auto &detail = *detailValue;
    scoreDetailTitle->setText(detail.rankText + "   " + detail.playerText);
    scoreDetailScore->setText(detail.scoreText);
    scoreDetailRate->setText(detail.rateText);
    scoreDetailLamp->setText(detail.lampText);
    const std::array totals{detail.totalPGreatText, detail.totalGreatText,
                            detail.totalGoodText, detail.totalBadText,
                            detail.totalPoorText};
    const std::array early{detail.earlyPGreatText, detail.earlyGreatText,
                           detail.earlyGoodText, detail.earlyBadText,
                           detail.earlyPoorText};
    const std::array late{detail.latePGreatText, detail.lateGreatText,
                          detail.lateGoodText, detail.lateBadText,
                          detail.latePoorText};
    for (std::size_t row = 0; row < totals.size(); ++row) {
      scoreDetailTotals[row]->setText(totals[row]);
      scoreDetailEarly[row]->setText(early[row]);
      scoreDetailLate[row]->setText(late[row]);
    }
    scoreDetailJudgements->setVisible(detail.judgementBreakdownAvailable);
    scoreDetailJudgements->setDisplay(
        detail.judgementBreakdownAvailable ? YGDisplayFlex : YGDisplayNone);
    scoreDetailJudgementUnavailable->setVisible(
        !detail.judgementBreakdownAvailable);
    scoreDetailJudgementUnavailable->setDisplay(
        detail.judgementBreakdownAvailable ? YGDisplayNone : YGDisplayFlex);
    scoreDetailBadPoints->setText(detail.badPointsText);
    scoreDetailMaxCombo->setText(detail.maxComboText);
    scoreDetailAchievementTime->setText(detail.achievementTimeText);
    const Color lampColor = clearLampColorForRank(detail.clearType);
    scoreDetailLamp->setBackgroundColor(lampColor);
    scoreDetailLamp->setColor(app_theme::sdl(app_theme::textOn(lampColor)));
    scoreDetailTitle->setThemedColor(
        detail.highlighted ? app_theme::cyan : app_theme::textPrimary);
    scoreDetailOpen = true;
    scoreDetailRoot->setVisible(true);
    updateScoreDetailLayout(safeInsets());
    portal.present(scoreDetailRoot);
  }

  void syncRankingHeader() {
    const int width = list->getVisibleItemWidth();
    if (width <= 0) {
      return;
    }
    tableHeader->setWidth(static_cast<float>(width));
    tableHeader->bind(width);
  }

  void updateLayout() {
    const SafeInsets safe = safeInsets();
    if (layoutWidth == rendering::window_width &&
        layoutHeight == rendering::window_height &&
        layoutSafe.top == safe.top && layoutSafe.left == safe.left &&
        layoutSafe.bottom == safe.bottom && layoutSafe.right == safe.right) {
      return;
    }
    layoutWidth = rendering::window_width;
    layoutHeight = rendering::window_height;
    layoutSafe = safe;
    const auto geometry =
        layoutIrRankingPanel({.viewportWidth = layoutWidth,
                              .viewportHeight = layoutHeight,
                              .safeTop = safe.top,
                              .safeLeft = safe.left,
                              .safeBottom = safe.bottom,
                              .safeRight = safe.right,
                              .margin = kPanelMargin,
                              .maximumWidth = kPanelMaximumWidth,
                              .maximumHeight = kPanelMaximumHeight});
    root->setSize(layoutWidth, layoutHeight);
    root->setPadding(Edge::Top, safe.top + kPanelMargin);
    root->setPadding(Edge::Bottom, safe.bottom + kPanelMargin);
    root->setPadding(Edge::Left, safe.left + kPanelMargin);
    root->setPadding(Edge::Right, safe.right + kPanelMargin);
    panel->setWidth(static_cast<float>(geometry.width));
    panel->setHeight(static_cast<float>(geometry.height));
    list->itemHeight = 60;
    fetchedAt->setVisible(!geometry.compact);
    fetchedAt->setDisplay(geometry.compact ? YGDisplayNone : YGDisplayFlex);
    root->applyYogaLayout();
    syncRankingHeader();
    root->applyYogaLayout();
    list->rebindVisibleItems();
    if (scoreDetailOpen) {
      updateScoreDetailLayout(safe);
    }
  }

  void refreshPresentation() {
    const auto &presentation = model.presentation();
    chartTitle->setText(presentation.chartTitle);
    fetchedAt->setLocalizedText(
        presentation.fetchedAtText.empty()
            ? i18n::Text{}
            : i18n::message("ir.ranking.fetched_at.message",
                            {{"timestamp", presentation.fetchedAtText}}));
    refreshButton->setEnabled(presentation.canRefresh);
    comparisonCard->setVisible(presentation.comparison.has_value());
    comparisonCard->setDisplay(presentation.comparison ? YGDisplayFlex
                                                       : YGDisplayNone);
    if (presentation.comparison) {
      comparison->setLocalizedText(formatIrLocalComparison(*presentation.comparison));
    }

    const bool showList = presentation.state == IrRankingModalState::Success;
    rankingTabs->setVisible(showList);
    rankingTabs->setDisplay(showList ? YGDisplayFlex : YGDisplayNone);
    topTab->setSelected(presentation.activeTab == IrRankingTab::Top);
    nearbyTab->setSelected(presentation.activeTab == IrRankingTab::Nearby);
    nearbyTab->setEnabled(presentation.hasNearbyRanking);
    for (auto *tab : {topTab, nearbyTab}) {
      tab->setThemedBackgroundColors(
          tab->isSelected() ? app_theme::controlPressed : app_theme::control,
          app_theme::controlHover, app_theme::controlPressed);
      tab->setThemedBorderColors(
          tab->isSelected() ? app_theme::accentBorderStrong : app_theme::hairlineStrong,
          app_theme::accentBorderStrong, app_theme::accentBorderStrong);
      tab->setStyledBorderWidth(tab->isSelected() ? 2 : 1);
    }
    status->setVisible(!showList);
    status->setDisplay(showList ? YGDisplayNone : YGDisplayFlex);
    status->setText(presentation.statusText);
    const bool showDetail = !showList && !presentation.detailText.empty();
    detail->setVisible(showDetail);
    detail->setDisplay(showDetail ? YGDisplayFlex : YGDisplayNone);
    detail->setText(presentation.detailText);
    retryButton->setVisible(presentation.canRetry);
    retryButton->setDisplay(presentation.canRetry ? YGDisplayFlex
                                                  : YGDisplayNone);
    retryButton->setEnabled(presentation.canRetry);
    rankingTable->setVisible(showList);
    rankingTable->setDisplay(showList ? YGDisplayFlex : YGDisplayNone);
    tableHeader->setVisible(showList);
    list->setVisible(showList);
    const bool showPaginationStatus =
        showList && !presentation.paginationStatusText.empty();
    paginationStatus->setText(presentation.paginationStatusText);
    paginationStatus->setVisible(showPaginationStatus);
    paginationStatus->setDisplay(showPaginationStatus ? YGDisplayFlex
                                                      : YGDisplayNone);

    if (showList && presentation.ranking != visibleRanking) {
      const bool preserveScroll = visibleRanking != nullptr;
      const auto previous = visibleRanking;
      visibleRanking = presentation.ranking;
      const auto retained = visibleRanking;
      // Keep the same player at the viewport's top when rows update.
      if (previous && list->itemHeight > 0 && !previous->entries.empty()) {
        const auto anchor = std::min(previous->entries.size() - 1,
            static_cast<std::size_t>(std::max(0.0, list->scrollOffset) / list->itemHeight));
        const auto &id = previous->entries[anchor].providerEntryId;
        if (!id.empty() && (anchor >= retained->entries.size() ||
                            retained->entries[anchor].providerEntryId != id)) {
          const auto found = std::ranges::find_if(retained->entries,
              [&](const auto &entry) { return entry.providerEntryId == id; });
          if (found != retained->entries.end()) {
            list->scrollOffset += (static_cast<float>(found - retained->entries.begin()) -
                                   static_cast<float>(anchor)) * list->itemHeight;
          }
        }
      }
      if (previous && list->selectedIndex >= 0 &&
          list->selectedIndex < static_cast<int>(previous->entries.size())) {
        const auto &id = previous->entries[static_cast<std::size_t>(list->selectedIndex)].providerEntryId;
        const auto selected = static_cast<std::size_t>(list->selectedIndex);
        if (!id.empty() && (selected >= retained->entries.size() ||
                            retained->entries[selected].providerEntryId != id)) {
          const auto found = std::ranges::find_if(retained->entries,
              [&](const auto &entry) { return entry.providerEntryId == id; });
          list->selectedIndex = found == retained->entries.end()
                                    ? -1 : static_cast<int>(found - retained->entries.begin());
        }
      }
      auto provider = [retained](int index) -> const IrChartRankingEntry & {
        return retained->entries[static_cast<std::size_t>(index)];
      };
      if (preserveScroll) {
        list->updateItemProvider(static_cast<int>(retained->entries.size()),
                                 std::move(provider));
      } else {
        list->setItemProvider(static_cast<int>(retained->entries.size()),
                              std::move(provider));
        if (presentation.activeTab == IrRankingTab::Nearby) {
          const auto own = std::ranges::find_if(retained->entries,
              [](const auto &entry) { return entry.currentUser; });
          if (own != retained->entries.end()) {
            list->scrollOffset = std::max(0.0f,
                static_cast<float>(own - retained->entries.begin()) - 4.0f) * list->itemHeight;
          }
        }
      }
    } else if (!showList) {
      visibleRanking.reset();
      list->clear();
    } else {
      list->rebindVisibleItems();
    }
    root->applyYogaLayout();
    if (showList) {
      syncRankingHeader();
      root->applyYogaLayout();
      list->rebindVisibleItems();
    }
  }

  void selectTab(IrRankingTab tab) {
    const auto previousTab = static_cast<std::size_t>(model.presentation().activeTab);
    const float previousOffset = list->scrollOffset;
    if (!model.selectTab(tab)) return;
    tabScrollOffsets[previousTab] = previousOffset;
    tabVisited[previousTab] = true;
    hideScoreDetails();
    visibleRanking.reset();
    refreshPresentation();
    const auto selected = static_cast<std::size_t>(tab);
    if (tabVisited[selected]) {
      const float maximum = std::max(0.0f,
          static_cast<float>(list->size()) * list->itemHeight - list->getContentHeight());
      list->scrollOffset = std::clamp(tabScrollOffsets[selected], 0.0f, maximum);
      list->rebindVisibleItems();
    }
  }

  void openRequest(IrRankingRequest request, std::string title) {
    closeNow();
    refreshIrRankingModalLanguage(*root, *scoreDetailRoot, languageRevision);
    rankingTable->resetScroll();
    tabScrollOffsets = {};
    tabVisited = {};
    const std::uint64_t generation = service.open(request);
    const IrRankingSnapshot opened = service.snapshot();
    if (opened.generation == generation && opened.request) {
      request = *opened.request;
    } else {
      request.generation = generation;
    }
    model.open(std::move(request), std::move(title));
    open = true;
    closeRequested = false;
    root->setVisible(true);
    updateLayout();
    refreshPresentation();
    portal.present(root);
  }

  void refresh() {
    if (!open || !model.expectedRequest()) {
      return;
    }
    hideScoreDetails();
    IrRankingRequest request = *model.expectedRequest();
    const std::uint64_t generation = service.refresh(request);
    model.refresh(generation);
    refreshPresentation();
  }

  void update() {
    if (!open) {
      return;
    }
    if (closeRequested) {
      closeNow();
      return;
    }
    const bool languageChanged = languageRevision != i18n::revision();
    refreshIrRankingModalLanguage(*root, *scoreDetailRoot, languageRevision);
    updateLayout();
    if (model.apply(service.snapshot())) {
      refreshPresentation();
    }
    if (languageChanged && scoreDetailOpen) showScoreDetails(list->selectedIndex);
    const auto &presentation = model.presentation();
    if (presentation.canLoadNextPage && presentation.ranking &&
        shouldLoadNextIrRankingPage(
            presentation.entryCount, list->scrollOffset,
            static_cast<float>(list->getContentHeight()),
            list->itemHeight)) {
      (void)service.loadNextPage(presentation.generation);
    }
  }

  void closeNow() {
    hideScoreDetails();
    if (!open) {
      closeRequested = false;
      return;
    }
    service.close(model.presentation().generation);
    portal.dismiss(root);
    root->setVisible(false);
    open = false;
    closeRequested = false;
    visibleRanking.reset();
    list->clear();
  }
};

IrRankingModal::IrRankingModal(OverlayPortal &portal, IrRankingService &service)
    : impl_(std::make_unique<Impl>(portal, service)) {}

IrRankingModal::~IrRankingModal() = default;

void IrRankingModal::open(IrRankingRequest request, std::string chartTitle) {
  impl_->openRequest(std::move(request), std::move(chartTitle));
}

void IrRankingModal::update() { impl_->update(); }

void IrRankingModal::close() { impl_->closeNow(); }

bool IrRankingModal::isOpen() const { return impl_->open; }

} // namespace ir
