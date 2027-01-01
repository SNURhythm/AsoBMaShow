#include "scene/ResultPresentationModel.h"
#include "ResultShareText.h"
#include "CoursePlaySession.h"
#include "i18n/Localization.h"
#include "replay/ChartReplayPersistence.h"
#include "scene/ResultPhotoExportPresentation.h"
#include "scene/ResultSkinFailurePresentation.h"
#include "scene/ResultSkinApplicationOverlays.h"
#include "scene/ResultSkinLayering.h"
#include "scene/ResultTouchControls.h"

#include "rendering/UniformCache.h"
#include "scene/ResultGaugeHistory.h"
#include "scene/play/GameplayGaugeTypes.h"
#include "skin/DefaultSkin.h"
#include "view/Button.h"
#include "view/ImageView.h"
#include "view/ClearLampColors.h"
#include "view/TextView.h"
#include "view/UiTheme.h"

#include <bgfx/bgfx.h>

#include <chrono>
#include <filesystem>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rendering {
bgfx::VertexLayout PosTexCoord0Vertex::ms_decl;
bgfx::VertexLayout PosColorVertex::ms_decl;
bgfx::VertexLayout PosTexVertex::ms_decl;
int window_width = design_width;
int window_height = design_height;
int render_width = design_width;
int render_height = design_height;
float widthScale = 1.0f;
float heightScale = 1.0f;
float ui_scale_x = 1.0f;
float ui_scale_y = 1.0f;
int ui_offset_x = 0;
int ui_offset_y = 0;
int ui_view_width = design_width;
int ui_view_height = design_height;
} // namespace rendering

void SceneManager::changeScene(const std::string &, bool) {}

namespace {
int failures = 0;

void expect(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
  }
}

bool sameColor(const Color &left, const Color &right) {
  return left.r == right.r && left.g == right.g && left.b == right.b &&
         left.a == right.a;
}

const TextView *textView(View *root, std::string_view name) {
  return root == nullptr ? nullptr
                         : dynamic_cast<const TextView *>(
                               root->findViewByName(std::string(name)));
}

std::vector<std::string> descendantTexts(const View &root) {
  std::vector<std::string> result;
  const auto collect = [&result](const auto &self, const View &view) -> void {
    if (const auto *text = dynamic_cast<const TextView *>(&view)) {
      result.push_back(text->getText());
    }
    for (const View *child : const_cast<View &>(view).getChildren()) {
      self(self, *child);
    }
  };
  collect(collect, root);
  return result;
}

ResultLocalPresentationOptions localOptions();

std::unique_ptr<View>
buildPresentationLayout(const ResultPresentationModel &model, int width = 1920,
                        int height = 1080, bool showControls = false) {
  // Let bgfx reclaim text textures from previous layouts in this headless test.
  bgfx::frame();
  rendering::window_width = width;
  rendering::window_height = height;
  rendering::render_width = width;
  rendering::render_height = height;
  rendering::ui_view_width = width;
  rendering::ui_view_height = height;

  auto root = std::make_unique<View>(0, 0, width, height);
  ResultSkinData skinData{};
  skinData.showControls = showControls;
  skinData.showTimingAnalytics = true;
  skinData.showResultGraph = true;
  skinData.presentation = &model;
  DefaultSkin skin;
  skin.buildLayout("Result", root.get(), &skinData);
  root->applyYogaLayout();
  return root;
}

std::unique_ptr<View> buildLegacyLayout(const bms_parser::ChartMeta &meta,
                                        const RhythmState &state) {
  rendering::window_width = rendering::design_width;
  rendering::window_height = rendering::design_height;
  rendering::render_width = rendering::design_width;
  rendering::render_height = rendering::design_height;
  rendering::ui_view_width = rendering::design_width;
  rendering::ui_view_height = rendering::design_height;

  auto root = std::make_unique<View>(0, 0, rendering::design_width,
                                     rendering::design_height);
  ResultSkinData skinData{&state, &meta, nullptr};
  skinData.showControls = false;
  skinData.playModeLabel = "R-RANDOM";
  skinData.laneOrderLabel = "123S4567";
  skinData.difficultyLabel = "★12";
  skinData.previousBest = localOptions().previousBest;
  DefaultSkin skin;
  skin.buildLayout("Result", root.get(), &skinData);
  root->applyYogaLayout();
  return root;
}

ResultComparisonCard currentOnlyCard(std::string title, std::string value,
                                     Color accent = ui_theme::textPrimary()) {
  return {
      .title = std::move(title),
      .current = {.label = "CURRENT",
                  .value = std::move(value),
                  .detail = {},
                  .accent = accent},
  };
}

const ResultInfoTile *findInfo(const ResultPresentationModel &model,
                               std::string_view label) {
  for (const auto &tile : model.infoTiles) {
    if (tile.label == label) {
      return &tile;
    }
  }
  return nullptr;
}

const ResultJudgementRow *findJudgement(const ResultPresentationModel &model,
                                        std::string_view label) {
  for (const auto &row : model.judgements) {
    if (row.label == label) {
      return &row;
    }
  }
  return nullptr;
}

bms_parser::ChartMeta localMeta() {
  bms_parser::ChartMeta meta;
  meta.Title = "Local Result";
  meta.Artist = "Local Artist";
  meta.TotalNotes = 1'000;
  meta.TotalLongNotes = 120;
  meta.PlayLevel = 12.0;
  meta.Bpm = 150.0;
  meta.MinBpm = 120.0;
  meta.MaxBpm = 180.0;
  meta.Rank = 2;
  meta.KeyMode = 7;
  meta.PlayLength = 95'000'000;
  meta.TotalLength = 100'000'000;
  return meta;
}

RhythmState localState() {
  RhythmState state(nullptr, false);
  state.judgeCount[PGreat] = 800;
  state.judgeCount[Great] = 100;
  state.judgeCount[Good] = 50;
  state.judgeCount[Bad] = 20;
  state.judgeCount[Poor] = 10;
  state.judgeCount[Kpoor] = 5;
  state.judgementFastSlowCount[PGreat] = {.fast = 380, .slow = 420};
  state.judgementFastSlowCount[Great] = {.fast = 40, .slow = 60};
  state.judgementFastSlowCount[Good] = {.fast = 20, .slow = 30};
  state.judgementFastSlowCount[Bad] = {.fast = 8, .slow = 12};
  state.judgementFastSlowCount[Poor] = {.fast = 4, .slow = 6};
  state.judgementFastSlowCount[Kpoor] = {.fast = 0, .slow = 0};
  state.fastCount = 452;
  state.slowCount = 528;
  state.maxCombo = 700;
  state.comboBreak = 30;
  state.gaugeType = GaugeType::Normal;
  state.selectedGaugeType = GaugeType::Normal;
  state.currentGauge = 82.5F;
  state.gaugeValues[gaugeTypeIndex(GaugeType::Normal)] = 82.5F;
  state.gaugeHistory = {20.0F, 60.0F, 82.5F};
  state.gaugeHistoryFor(GaugeType::Normal) = state.gaugeHistory;
  return state;
}

ResultLocalPresentationOptions localOptions() {
  return {
      .playModeLabel = "R-RANDOM",
      .laneOrderLabel = "123S4567",
      .difficultyLabel = "★12",
      .previousBest =
          ResultPreviousBestData{
              .score = 1'600,
              .maxScore = 2'000,
              .maxCombo = 650,
              .comboBreak = 35,
              .finalGauge = 76.0F,
              .clearType = kClearTypeEasyClearRank,
              .createdAt = "2026-07-18T12:34:56Z",
          },
  };
}

ir::IrRemoteScore remoteScore() {
  return {
      .remoteUserId = 42,
      .game = "bms-7k",
      .remoteScoreId = "remote-score",
      .remoteChartId = "remote-chart",
      .chartMd5 = std::string(32, 'a'),
      .chartSha256 = std::string(64, 'b'),
      .title = "Remote Result",
      .artist = "Remote Artist",
      .service = "Bokutachi",
      .difficulty = "ANOTHER",
      .level = "12",
      .levelNumber = 12.7,
      .noteCount = 1'000,
      .score = 1'800,
      .lampRank = kClearTypeNormalClearRank,
      .timeAchievedUnixMillis = 1'700'000'000'123LL,
      .timeAddedUnixMillis = 1'700'000'100'123LL,
      .judgements =
          {.pGreat = 850, .great = 100, .good = 25, .bad = 15, .poor = 10},
      .timing = {.earlyPGreat = 400,
                 .latePGreat = 450,
                 .earlyGreat = 40,
                 .lateGreat = 60,
                 .earlyGood = 10,
                 .lateGood = 15,
                 .earlyBad = 5,
                 .lateBad = 10,
                 .earlyPoor = 4,
                 .latePoor = 6},
      .fast = 459,
      .slow = 541,
      .maxCombo = 800,
      .badPoints = 25,
      .finalGauge = 82.5F,
      .gaugeHistory = {20.0F, std::nullopt, 0.0F, 100.0F, 82.5F},
      .random = "RANDOM",
      .gauge = "NORMAL",
      .inputDevice = "KEYBOARD",
      .client = "AsoBMaShow",
  };
}

void testCourseStageDetailsPreservePerChartFacts() {
  CoursePlaySession session;
  bms_parser::ChartMeta first{.Title = "First", .TotalNotes = 10};
  bms_parser::ChartMeta second{.Title = "Second", .TotalNotes = 5};
  session.entries = {{first}, {second}, {{.Title = "Unplayed"}}};
  RhythmState state(nullptr, false);
  state.judgeCount[PGreat] = 4;
  state.judgeCount[Great] = 2;
  state.maxCombo = 5;
  state.currentGauge = 72.5F;
  state.gaugeHistory = {100.0F, 72.5F};
  state.stagePassedNotes = first.TotalNotes;
  session.completedResults.emplace_back(first, state);
  state.judgeCount[Great] = 0;
  state.currentGauge = 0.0F;
  state.gaugeHistory = {72.5F, 0.0F};
  state.stagePassedNotes = 2;
  state.judgeCount[PGreat] = 1;
  state.judgeCount[Bad] = 1;
  session.completedResults.emplace_back(second, state);
  const auto stages = makeCourseStagePresentations(session);
  expect(stages.size() == 3 && stages[0].title == "First" &&
             stages[1].title == "Second" && !stages[2].result,
         "course details retain order and distinguish unplayed charts");
  expect(stages[0].result->score == 10 && stages[0].result->maxScore == 20 &&
             !stages[0].result->maxCombo &&
             gradeCard(*stages[0].result)->rate == "50.00%" &&
             stages[0].result->finalGauge == 72.5F &&
             stages[1].result->finalGauge == 0.0F &&
             stages[0].result->gaugeSeries.front().points.back() == 72.5F &&
             stages[1].result->gaugeSeries.front().points.back() == 0.0F,
         "each chart uses its own EX achievement and gauge, including failure");
  expect(stages[0].result->badPoints == 0 && stages[1].result->badPoints == 4,
         "a failed stage includes its three unplayed notes, excluding later stages");
  session.modernCourseResultBrowsing = true;
  const auto old = makeCourseStagePresentations(session);
  expect(!old[1].result->badPoints && old[1].observedMisses == 1 &&
             old[1].result->historicalBadPointsUnavailable,
         "historical BP cannot be recovered from observed misses");
  session.completedResults[1].recalledBadPoints = 4;
  session.completedResults[1].state.stagePassedNotes = second.TotalNotes;
  const auto restored = makeCourseStagePresentations(session);
  expect(restored[1].result->badPoints == 4 && !restored[1].observedMisses,
         "saved stage BP takes precedence over any display fallback");
}

void testLocalNormalParity() {
  const bms_parser::ChartMeta meta = localMeta();
  const RhythmState state = localState();
  auto options = localOptions();
  options.previousLampBest = ResultPreviousBestData{
      .score = 1'200,
      .maxScore = 2'000,
      .maxCombo = 500,
      .comboBreak = 80,
      .finalGauge = 100.0F,
      .clearType = kClearTypeHardClearRank,
      .createdAt = "2026-07-17T12:34:56Z",
  };

  bms_parser::Chart chart;
  chart.Meta = meta;
  const std::span<const ReplayData> noAttempts;
  options.timingAnalytics.emplace(chart, noAttempts, 2);

  const ResultPresentationModel model =
      makeLocalResultPresentation(meta, state, std::move(options));

  expect(model.title == "Local Result" && model.artist == "Local Artist",
         "local header title and artist are preserved");
  expect(model.difficulty == "★12 / LV 12" && model.playtype == "7K1S",
         "local difficulty and key mode are presentation-ready");
  expect(model.score == 1'700 && model.maxScore == 2'000,
         "local score and maximum are preserved");
  expect(model.lampRank == kClearTypeNormalClearRank &&
             model.finalGauge == 82.5F && model.maxCombo == 700 &&
             model.comboBreak == 30,
         "local lamp, gauge, combo, and BREAK are preserved");
  expect(!model.badPoints.has_value(),
         "local BREAK is not relabeled as provider BP");

  expect(hasGradeCard(model), "complete local score has a grade card");
  const auto grade = gradeCard(model);
  expect(grade && grade->grade == "AA" && grade->rate == "85.00%" &&
             sameColor(grade->accent, ui_theme::scoreRankColor("AA")),
         "local grade card preserves grade, rate, and semantic color");

  expect(model.scoreComparison &&
             model.scoreComparison->title == "SCORE COMPARISON" &&
             model.scoreComparison->target &&
             model.scoreComparison->target->label == "BEST" &&
             model.scoreComparison->target->value == "1600" &&
             model.scoreComparison->target->detail == "AA" &&
             model.scoreComparison->current.label == "CURRENT" &&
             model.scoreComparison->current.value == "1700" &&
             model.scoreComparison->current.detail == "MAX 2000" &&
             model.scoreComparison->delta == "DELTA +100",
         "local score comparison text matches DefaultSkin");
  expect(model.lampComparison && model.lampComparison->target &&
             model.lampComparison->target->value == "HARD CLEAR" &&
             model.lampComparison->target->detail == "GAUGE 100.0%" &&
             model.lampComparison->current.value == "NORMAL CLEAR" &&
             model.lampComparison->current.detail == "GAUGE 82.5%" &&
             sameColor(model.lampComparison->current.accent,
                       clearLampColorForRank(kClearTypeNormalClearRank)),
         "local lamp comparison uses the best lamp rather than best score");
  expect(model.comboComparison && model.comboComparison->target &&
             model.comboComparison->target->value == "650" &&
             model.comboComparison->target->detail == "BREAK 35" &&
             model.comboComparison->current.value == "700" &&
             model.comboComparison->current.detail == "BREAK 30" &&
             model.comboComparison->delta == "COMBO +50 / BREAK -5",
         "local combo comparison text matches DefaultSkin");
  expect(hasComboBreakCard(model),
         "complete local combo and BREAK have their comparison card");

  expect(model.infoTiles.size() == 6,
         "local information grid keeps all six existing tiles");
  const auto *nextGrade = findInfo(model, "NEXT GRADE");
  const auto *totalNotes = findInfo(model, "TOTAL NOTES");
  const auto *bpm = findInfo(model, "BPM");
  const auto *judgeRank = findInfo(model, "JUDGE RANK");
  const auto *duration = findInfo(model, "DURATION");
  const auto *playMode = findInfo(model, "PLAY MODE");
  expect(nextGrade && nextGrade->value == "AAA" && nextGrade->detail == "-78",
         "local next-grade value is preserved");
  expect(totalNotes && totalNotes->value == "1000" &&
             totalNotes->detail == "120 LN",
         "local note totals are preserved");
  expect(bpm && bpm->value == "120-180(150)",
         "local variable BPM values are preserved");
  expect(judgeRank && judgeRank->value == "NORMAL",
         "local judge rank is preserved");
  expect(duration && duration->value == "1:35" &&
             duration->detail == "BGA 1:40",
         "local duration and BGA duration are preserved");
  expect(playMode && playMode->value == "R-RANDOM" &&
             playMode->detail == "123S4567",
         "local play mode and lane order are preserved");

  expect(hasJudgementCard(model) && model.judgements.size() == 6,
         "local judgement card keeps all six rows");
  const auto *pGreat = findJudgement(model, "PGREAT");
  const auto *poor = findJudgement(model, "POOR");
  const auto *kPoor = findJudgement(model, "KPOOR");
  expect(pGreat && pGreat->total == 800 && pGreat->early == 380 &&
             pGreat->late == 420 && sameColor(pGreat->color, ui_theme::cyan()),
         "local PGREAT total and timing values are preserved");
  expect(poor && poor->total == 10 && poor->early == 4 && poor->late == 6,
         "local POOR total and timing values are preserved");
  expect(kPoor && kPoor->total == 5 && kPoor->early == 0 && kPoor->late == 0,
         "local KPOOR remains present with explicit timing zeros");
  expect(model.comboBreak ==
             state.judgeCount.at(Bad) + state.judgeCount.at(Poor),
         "local BREAK is BAD plus POOR and excludes KPOOR");
  expect(model.fast == 452 && model.slow == 528,
         "local FAST and SLOW totals are preserved");
  expect(timingRows(model).size() == 6,
         "local timing rows remain present for every judgement");

  expect(hasGaugeCard(model) && model.gaugeSeries.size() == 1 &&
             model.gaugeSeries.front().label == "NORMAL" &&
             model.gaugeSeries.front().clearRank == kClearTypeNormalClearRank &&
             model.gaugeSeries.front().points ==
                 std::vector<std::optional<float>>({20.0F, 60.0F, 82.5F}),
         "local normal gauge graph keeps its values and colored label");
  expect(model.timingAnalytics.has_value() &&
             model.timingAnalytics->abandonedAttempts() == 2,
         "local timing analytics model is preserved");
  expect(!model.readOnlyIrUploaded,
         "local presentation is not marked as read-only IR");
}

void testLocalPacemakerAndRecallParity() {
  const auto meta = localMeta();
  const auto state = localState();
  auto options = localOptions();
  options.pacemaker = ResultPacemakerData{
      .label = "AAA",
      .targetScore = 1'725,
      .delta = -25,
      .usesReplayProgression = true,
  };

  const auto model = makeLocalResultPresentation(meta, state, options);
  expect(model.scoreComparison && model.scoreComparison->title == "PACEMAKER" &&
             model.scoreComparison->target &&
             model.scoreComparison->target->label == "AAA" &&
             model.scoreComparison->target->value == "1725" &&
             model.scoreComparison->target->detail == "PACEMAKER GHOST" &&
             model.scoreComparison->current.label == "CURRENT" &&
             model.scoreComparison->delta == "PACEMAKER -25",
         "recalled local results retain pacemaker and current labels");

  options.previousBest.reset();
  const auto firstWithTarget = makeLocalResultPresentation(meta, state, options);
  expect(firstWithTarget.scoreComparison && firstWithTarget.scoreComparison->target &&
             firstWithTarget.scoreComparison->target->value == "1725" &&
             firstWithTarget.scoreComparison->delta == "PACEMAKER -25",
         "the pacemaker remains a valid target before the first personal best");
  options.pacemaker.reset();
  const auto noPrevious = makeLocalResultPresentation(meta, state, options);
  const auto *nextGrade = findInfo(noPrevious, "NEXT GRADE");
  const auto showsNoPlay = [](const std::optional<ResultComparisonCard> &card) {
    return card && card->target && card->target->label == "BEST" &&
           card->target->value == "NO PLAY" && card->target->detail.empty();
  };
  expect(showsNoPlay(noPrevious.scoreComparison) &&
             showsNoPlay(noPrevious.lampComparison) &&
             showsNoPlay(noPrevious.comboComparison),
         "first play keeps the best column without inventing previous results");
  expect(noPrevious.scoreComparison &&
             noPrevious.scoreComparison->current.value == "1700" &&
             noPrevious.scoreComparison->delta == "DELTA --" &&
             noPrevious.comboComparison &&
             noPrevious.comboComparison->delta == "COMBO -- / BREAK --",
         "first play keeps the current score and marks unavailable differences");
  expect(nextGrade && nextGrade->value == "AAA" && nextGrade->detail == "78 to go",
         "first play still shows the points needed for the next grade");
}

void testLocalGasGaugeOrder() {
  const auto meta = localMeta();
  auto state = localState();
  state.gaugeAutoShift = GaugeAutoShiftMode::BestClear;
  state.gaugeAutoShiftLowerBound = GaugeType::Easy;
  state.gaugeType = GaugeType::Hard;
  for (int index = 0; index < static_cast<int>(kGaugeTypeCount); ++index) {
    state.gaugeHistoryFor(gaugeTypeAtIndex(index)) = {
        static_cast<float>(index), static_cast<float>(index + 10)};
  }

  const auto model = makeLocalResultPresentation(meta, state, localOptions());
  const std::vector<std::string> expectedLabels{"HARD", "HAZARD", "EX-HARD",
                                                "NORMAL", "EASY"};
  expect(model.gaugeSeries.size() == expectedLabels.size(),
         "GAS exposes the existing candidate count");
  for (std::size_t index = 0;
       index < model.gaugeSeries.size() && index < expectedLabels.size();
       ++index) {
    expect(model.gaugeSeries[index].label == expectedLabels[index],
           "GAS keeps the existing cycle order and label");
  }
  expect(!model.gaugeSeries.empty() &&
             model.gaugeSeries.front().label == "HARD" &&
             model.gaugeSeries.front().clearRank == kClearTypeHardClearRank &&
             model.gaugeSeries.front().points.front() == 3.0F,
         "GAS first series is the final adopted gauge with its colored rank");

  std::size_t selected = 0;
  for (std::size_t expected = 1; expected < model.gaugeSeries.size();
       ++expected) {
    selected =
        result_gauge_history::nextSeriesIndex(model.gaugeSeries, selected);
    expect(selected == expected,
           "presentation GAS selection advances in model series order");
    const auto graph =
        result_gauge_history::graphFor(model.gaugeSeries, selected);
    expect(graph && graph->seriesIndex == selected && graph->label &&
               graph->label->text == expectedLabels[expected] &&
               sameColor(graph->label->background,
                         clearLampColorForRank(
                             *model.gaugeSeries[expected].clearRank)),
           "presentation GAS selection keeps the selected label and color");
  }
  expect(result_gauge_history::nextSeriesIndex(model.gaugeSeries, selected) ==
             0,
         "presentation GAS selection wraps to the adopted gauge");
}

void testSceneAndExporterShareInitialGaugeChoice() {
  const auto meta = localMeta();
  auto state = localState();
  state.gaugeAutoShift = GaugeAutoShiftMode::BestClear;
  state.gaugeAutoShiftLowerBound = GaugeType::Easy;
  state.gaugeType = GaugeType::Hard;
  for (int index = 0; index < static_cast<int>(kGaugeTypeCount); ++index) {
    state.gaugeHistoryFor(gaugeTypeAtIndex(index)) = {
        static_cast<float>(index), static_cast<float>(index + 10)};
  }

  const auto model = makeLocalResultPresentation(meta, state, localOptions());
  const auto localSeries = result_gauge_history::seriesFor(state);
  const auto sceneChoice = result_gauge_history::graphFor(model.gaugeSeries, 0);
  const auto exporterChoice = result_gauge_history::graphFor(localSeries, 0);
  expect(model.gaugeSeries == localSeries && sceneChoice && exporterChoice &&
             sceneChoice->seriesIndex == exporterChoice->seriesIndex &&
             sceneChoice->label && exporterChoice->label &&
             sceneChoice->label->text == exporterChoice->label->text &&
             sameColor(sceneChoice->label->background,
                       exporterChoice->label->background) &&
             sceneChoice->geometry.segmentCount() ==
                 exporterChoice->geometry.segmentCount() &&
             sceneChoice->geometry.markerIndices.size() ==
                 exporterChoice->geometry.markerIndices.size(),
         "scene model and photo exporter adapter share one initial graph choice");
}

void testLocalFailedFullComboAndCourseOverrides() {
  const auto meta = localMeta();
  auto failed = localState();
  failed.currentGauge = 0.0F;
  failed.gaugeValues[gaugeTypeIndex(failed.gaugeType)] = 0.0F;
  auto options = localOptions();
  const auto failedModel = makeLocalResultPresentation(meta, failed, options);
  expect(failedModel.lampRank == kClearTypeFailedRank &&
             failedModel.lampComparison &&
             failedModel.lampComparison->current.value == "FAILED" &&
             failedModel.finalGauge == 0.0F,
         "failed local result keeps failed lamp and explicit zero gauge");

  options.currentClearLabelOverride = "FULL COMBO";
  options.currentClearRankOverride = kClearTypeFullComboRank;
  const auto fullCombo =
      makeLocalResultPresentation(meta, localState(), options);
  expect(fullCombo.lampRank == kClearTypeFullComboRank &&
             fullCombo.lampComparison &&
             fullCombo.lampComparison->current.value == "FULL COMBO" &&
             sameColor(fullCombo.lampComparison->current.accent,
                       clearLampColorForRank(kClearTypeFullComboRank)),
         "full-combo recall keeps its overridden label, rank, and color");

  options.currentClearLabelOverride = "NO PLAY";
  options.currentClearRankOverride = kNoClearTypeRank;
  const auto stage = makeLocalResultPresentation(meta, localState(), options);
  expect(stage.lampRank == kNoClearTypeRank && stage.lampComparison &&
             stage.lampComparison->current.value == "NO PLAY",
         "saved course stage keeps NO PLAY presentation");

  options.headerDifficultyLabelOverride = "COURSE";
  options.currentClearLabelOverride = "FULL COMBO";
  options.currentClearRankOverride = kClearTypeFullComboRank;
  const auto courseFinal =
      makeLocalResultPresentation(meta, localState(), options);
  expect(courseFinal.difficulty == "COURSE" && courseFinal.lampComparison &&
             courseFinal.lampComparison->current.value == "FULL COMBO",
         "saved course final keeps course header and final lamp");
  const auto uniformRoot = buildPresentationLayout(courseFinal);
  const auto *keyModeText = textView(uniformRoot.get(), "playtype");
  expect(keyModeText && keyModeText->getText() == "7K1S",
         "uniform course renders its keymode in the result header");
  auto mixedMeta = meta;
  mixedMeta.KeyMode = 0;
  const auto mixed = makeLocalResultPresentation(mixedMeta, localState(), options);
  const auto mixedRoot = buildPresentationLayout(mixed);
  expect(!mixed.playtype && !mixedRoot->findViewByName("playtype"),
         "mixed course omits the keymode header instead of showing a fallback");
}

void testFullyPopulatedRemotePresentation() {
  const auto model = makeRemoteResultPresentation(remoteScore());

  expect(model.title == "Remote Result" && model.artist == "Remote Artist" &&
             model.difficulty == "ANOTHER" && model.playtype == "7K1S",
         "remote header uses canonical title, artist, difficulty, and game");
  expect(model.achievedAtUnixMillis == 1'700'000'000'123LL &&
             model.service == "Bokutachi" && model.client == "AsoBMaShow" &&
             model.inputDevice == "KEYBOARD" && model.random == "RANDOM" &&
             model.gaugeType == "NORMAL",
         "remote metadata is copied without provider JSON parsing");
  expect(model.score == 1'800 && model.maxScore == 2'000 && hasGradeCard(model),
         "positive note count enables remote max score and grade");
  const auto grade = gradeCard(model);
  expect(grade && grade->grade == "AAA" && grade->rate == "90.00%" &&
             sameColor(grade->accent, ui_theme::scoreRankColor("AAA")),
         "remote EX rate, grade, and color are deterministic");
  expect(model.scoreComparison && !model.scoreComparison->target &&
             model.scoreComparison->current.value == "1800" &&
             model.scoreComparison->current.detail == "MAX 2000" &&
             !model.scoreComparison->delta,
         "remote score card has no inferred comparison target");
  expect(model.lampRank == kClearTypeNormalClearRank && model.lampComparison &&
             !model.lampComparison->target &&
             model.lampComparison->current.value == "NORMAL CLEAR" &&
             model.lampComparison->current.detail == "GAUGE 82.5%" &&
             sameColor(model.lampComparison->current.accent,
                       clearLampColorForRank(kClearTypeNormalClearRank)),
         "remote lamp uses known local label and color mapping");
  expect(model.maxCombo == 800 && model.comboBreak == 25 &&
             model.badPoints == 25 && hasComboBreakCard(model) &&
             model.comboComparison && !model.comboComparison->target &&
             model.comboComparison->current.value == "800" &&
             model.comboComparison->current.detail == "BREAK 25",
         "remote combo, derived BREAK, and separately labeled BP are present");
  const auto *bp = findInfo(model, "BP");
  expect(bp && bp->value == "25", "remote bad points remain labeled BP");

  expect(hasJudgementCard(model) && model.judgements.size() == 5,
         "remote judgement card requires and contains all five totals");
  expect(!findJudgement(model, "KPOOR"),
         "remote presentation never creates KPOOR");
  const auto *pGreat = findJudgement(model, "P-GREAT");
  expect(pGreat && pGreat->total == 850 && pGreat->early == 400 &&
             pGreat->late == 450 && sameColor(pGreat->color, ui_theme::cyan()),
         "remote P-GREAT total, timing pair, and color are mapped once");
  expect(timingRows(model).size() == 5,
         "fully populated remote score has five timing rows");
  expect(model.fast == 459 && model.slow == 541,
         "remote FAST and SLOW totals remain supplied values");

  expect(model.finalGauge == 82.5F && hasGaugeCard(model) &&
             model.gaugeSeries.size() == 1 &&
             model.gaugeSeries.front().label == "NORMAL" &&
             model.gaugeSeries.front().clearRank == kClearTypeNormalClearRank &&
             model.gaugeSeries.front().points == remoteScore().gaugeHistory &&
             !model.gaugeSeries.front().points[1].has_value(),
         "remote gauge card preserves null segments and supplied label");
  const auto graph = result_gauge_history::graphFor(model.gaugeSeries, 0);
  expect(graph && graph->geometry.stripCount == 2 &&
             graph->geometry.segmentCount() == 2 &&
             graph->geometry.points[1].index == 2 &&
             graph->geometry.points[2].index == 3 &&
             graph->geometry.points[3].index == 4,
         "remote null history preserves separate strips with adjacent segments");
  expect(!model.timingAnalytics.has_value(),
         "remote presentation never creates replay timing analytics");
  expect(model.readOnlyIrUploaded,
         "remote presentation is explicitly read-only and uploaded");
}

void testRemoteGradeAndPlaytypeDependencies() {
  auto remote = remoteScore();
  remote.noteCount = 0;
  remote.score = 0;
  const auto noNotes = makeRemoteResultPresentation(remote);
  expect(
      noNotes.score == 0 && !noNotes.maxScore && !hasGradeCard(noNotes) &&
          !gradeCard(noNotes) && !noNotes.scoreComparison,
      "missing positive note count removes max-dependent score presentation");

  remote = remoteScore();
  remote.game = "BMS-7K";
  expect(!makeRemoteResultPresentation(remote).playtype,
         "remote playtype is not inferred from a near-match game");
  remote.game = "bms-14k";
  expect(makeRemoteResultPresentation(remote).playtype == "14K",
         "exact bms-14k maps to the remote playtype");
}

void testRemoteJudgementAndTimingOmissions() {
  using Reset = void (*)(ir::IrRemoteJudgements &);
  const std::vector<Reset> resets{
      [](auto &v) { v.pGreat.reset(); }, [](auto &v) { v.great.reset(); },
      [](auto &v) { v.good.reset(); },   [](auto &v) { v.bad.reset(); },
      [](auto &v) { v.poor.reset(); },
  };
  for (const Reset reset : resets) {
    auto remote = remoteScore();
    reset(remote.judgements);
    const auto model = makeRemoteResultPresentation(remote);
    expect(!hasJudgementCard(model) && model.judgements.empty(),
           "one missing remote total removes the whole judgement card");
    expect(!findJudgement(model, "KPOOR"),
           "remote omission path never creates KPOOR");
  }

  auto remote = remoteScore();
  remote.timing.earlyPGreat.reset();
  const auto missingEarly = makeRemoteResultPresentation(remote);
  const auto *pGreat = findJudgement(missingEarly, "P-GREAT");
  expect(hasJudgementCard(missingEarly) && pGreat && !pGreat->early &&
             !pGreat->late && timingRows(missingEarly).size() == 4,
         "one missing timing side removes only that judgement timing row");
  expect(findJudgement(missingEarly, "GREAT") &&
             findJudgement(missingEarly, "GREAT")->early == 40 &&
             findJudgement(missingEarly, "GREAT")->late == 60,
         "other remote totals and timing rows remain intact");
}

void testRemoteIndependentOptionalCardsAndMetadata() {
  const auto full = makeRemoteResultPresentation(remoteScore());

  auto remote = remoteScore();
  remote.maxCombo.reset();
  const auto noCombo = makeRemoteResultPresentation(remote);
  expect(!noCombo.maxCombo && noCombo.comboBreak == 25 &&
             !hasComboBreakCard(noCombo) && noCombo.badPoints == 25 &&
             hasGaugeCard(noCombo),
         "missing combo removes only the combo/BREAK card");

  remote = remoteScore();
  remote.badPoints.reset();
  const auto noBp = makeRemoteResultPresentation(remote);
  expect(!noBp.badPoints && !findInfo(noBp, "BP") && !noBp.comboBreak &&
             !hasComboBreakCard(noBp) && hasGaugeCard(noBp),
         "missing BP removes its tile and unverifiable BREAK presentation");

  remote = remoteScore();
  remote.finalGauge.reset();
  const auto noFinalGauge = makeRemoteResultPresentation(remote);
  expect(!noFinalGauge.finalGauge && noFinalGauge.lampComparison &&
             noFinalGauge.lampComparison->current.detail.empty() &&
             hasGaugeCard(noFinalGauge) &&
             noFinalGauge.gaugeSeries == full.gaugeSeries,
         "missing final gauge leaves lamp and gauge history intact");

  remote = remoteScore();
  remote.gaugeHistory.clear();
  const auto noHistory = makeRemoteResultPresentation(remote);
  expect(noHistory.finalGauge == 82.5F && !hasGaugeCard(noHistory) &&
             noHistory.gaugeSeries.empty() && noHistory.gaugeType == "NORMAL",
         "missing gauge history removes only the graph card");

  remote = remoteScore();
  remote.gaugeHistory = {std::nullopt, std::nullopt, std::nullopt};
  const auto allNullHistory = makeRemoteResultPresentation(remote);
  expect(!hasGaugeCard(allNullHistory) &&
             allNullHistory.gaugeSeries.empty(),
         "all-null gauge history removes the graph card and geometry source");

  remote = remoteScore();
  remote.random.reset();
  const auto noRandom = makeRemoteResultPresentation(remote);
  expect(!noRandom.random && !findInfo(noRandom, "RANDOM") &&
             noRandom.service == full.service &&
             noRandom.client == full.client &&
             noRandom.inputDevice == full.inputDevice &&
             noRandom.gaugeType == full.gaugeType,
         "one missing metadata value removes only its tile");

  remote = remoteScore();
  remote.service.clear();
  const auto noService = makeRemoteResultPresentation(remote);
  expect(!noService.service && !findInfo(noService, "SERVICE") &&
             noService.client == "AsoBMaShow",
         "empty canonical service remains absent rather than a placeholder");
}

void testRemoteBreakUsesAuthoritativeBadPoints() {
  auto remote = remoteScore();
  remote.badPoints = 31;
  const auto authoritative = makeRemoteResultPresentation(remote);
  expect(authoritative.comboBreak == 31 && authoritative.comboComparison &&
             authoritative.comboComparison->current.detail == "BREAK 31",
         "remote BREAK uses authoritative BP instead of incomplete judgements");

  remote.badPoints.reset();
  const auto missing = makeRemoteResultPresentation(remote);
  expect(!missing.comboBreak && !hasComboBreakCard(missing),
         "remote BREAK is hidden when authoritative BP is unavailable");
}

void testRemoteMissingVersusExplicitZero() {
  auto remote = remoteScore();
  remote.judgements = {.pGreat = 0, .great = 0, .good = 0, .bad = 0, .poor = 0};
  remote.timing = {.earlyPGreat = 0,
                   .latePGreat = 0,
                   .earlyGreat = 0,
                   .lateGreat = 0,
                   .earlyGood = 0,
                   .lateGood = 0,
                   .earlyBad = 0,
                   .lateBad = 0,
                   .earlyPoor = 0,
                   .latePoor = 0};
  remote.fast = 0;
  remote.slow = 0;
  remote.maxCombo = 0;
  remote.badPoints = 0;
  remote.finalGauge = 0.0F;
  remote.gaugeHistory = {0.0F, std::nullopt};
  const auto zero = makeRemoteResultPresentation(remote);
  expect(zero.comboBreak == 0 && zero.badPoints == 0 && zero.maxCombo == 0 &&
             zero.finalGauge == 0.0F && zero.fast == 0 && zero.slow == 0,
         "explicit zero remote metrics remain present");
  expect(hasJudgementCard(zero) && hasComboBreakCard(zero) &&
             hasGaugeCard(zero) && timingRows(zero).size() == 5,
         "explicit zero dependencies still create their cards and rows");
  const auto *bad = findJudgement(zero, "BAD");
  expect(bad && bad->total == 0 && bad->early == 0 && bad->late == 0,
         "explicit zero judgement and timing values remain present");

  remote.judgements.bad.reset();
  const auto missing = makeRemoteResultPresentation(remote);
  expect(missing.comboBreak == 0 && hasComboBreakCard(missing) &&
             !hasJudgementCard(missing),
         "missing BAD does not discard separately supplied zero BP");
}

void testRemoteUnknownLampDoesNotInventPresentation() {
  auto remote = remoteScore();
  remote.lampRank = 999;
  const auto model = makeRemoteResultPresentation(remote);
  expect(!model.lampRank && !model.lampComparison &&
             model.gaugeSeries.size() == 1 &&
             !model.gaugeSeries.front().clearRank,
         "unknown remote lamp has no invented label, color, or graph rank");
}

void testRemoteGaugeLabelAndLampFallbackSemantics() {
  auto remote = remoteScore();
  remote.lampRank = 999;
  remote.gauge = "NORMAL";
  const auto supplied = makeRemoteResultPresentation(remote);
  const auto suppliedGraph =
      result_gauge_history::graphFor(supplied.gaugeSeries, 0);
  expect(suppliedGraph && suppliedGraph->label &&
             suppliedGraph->label->text == "NORMAL" &&
             sameColor(suppliedGraph->label->background,
                       clearLampColorForRank(kClearTypeNormalClearRank)),
         "remote supplied gauge label is preserved with known gauge color");

  remote = remoteScore();
  remote.gauge.reset();
  const auto lampOnly = makeRemoteResultPresentation(remote);
  const auto lampGraph =
      result_gauge_history::graphFor(lampOnly.gaugeSeries, 0);
  expect(lampGraph && lampGraph->label &&
             lampGraph->label->text == "NORMAL CLEAR" &&
             sameColor(lampGraph->label->background,
                       clearLampColorForRank(kClearTypeNormalClearRank)),
         "known remote lamp supplies lamp semantics without inventing gauge");
}

void testLocalizedResultsKeepSemanticLayoutAndColors() {
  for (const auto language : {i18n::Language::English, i18n::Language::Korean,
                              i18n::Language::Japanese}) {
    i18n::setLanguage(language);
    for (const bool moreBreaks : {false, true}) {
      auto state = localState();
      state.comboBreak = moreBreaks ? 40 : 30;
      const auto model = makeLocalResultPresentation(localMeta(), state, localOptions());
      for (const bool legacy : {false, true}) {
        const auto root = legacy ? buildLegacyLayout(localMeta(), state)
                                 : buildPresentationLayout(model);
        for (const char *id : {"next-grade", "total-notes", "bpm", "judge-rank",
                              "duration", "play-mode"}) {
          expect(root->findViewByName(std::string("resultInfoTile:") + id) != nullptr,
                 "local result tile identities are independent of the display language");
        }
        const auto *label = textView(root.get(), "resultInfoLabel:play-mode");
        expect(label && label->getText() == i18n::tr("result.summary.play_mode.badge"),
               "stable play-mode identity still displays the selected translation");
        auto *laneRow = root->findViewByName("resultInfoDetail:play-mode");
        expect(laneRow && laneRow->getChildren().size() == 8,
               "translated play mode retains the per-symbol lane-order row");
        if (laneRow && laneRow->getChildren().size() == 8) {
          const auto *scratch = dynamic_cast<TextView *>(laneRow->getChildren()[3]);
          const auto expected = ui_theme::sdl(ui_theme::coral());
          expect(scratch && scratch->getText() == "S" &&
                     scratch->currentColor().r == expected.r &&
                     scratch->currentColor().g == expected.g &&
                     scratch->currentColor().b == expected.b,
                 "localized lane-order row preserves the distinct scratch color");
        }
        const auto *delta = textView(root.get(), "resultSummaryDelta:combo");
        const auto expected = ui_theme::sdl(moreBreaks ? ui_theme::amber() : ui_theme::lime());
        expect(delta && delta->currentColor().r == expected.r &&
                   delta->currentColor().g == expected.g && delta->currentColor().b == expected.b,
               "combo/break improvement colors use result facts in every language");
      }
    }
    const auto remote = makeRemoteResultPresentation(remoteScore());
    const auto root = buildPresentationLayout(remote);
    for (const char *id : {"total-notes", "bp", "service", "client", "input-device",
                          "random", "gauge-type", "level"}) {
      expect(root->findViewByName(std::string("resultInfoTile:") + id) != nullptr,
             "remote metadata keeps distinct stable tile identities in every language");
    }
  }
  i18n::setLanguage(i18n::Language::English);
}

void testLongResultHeaderFits() {
  auto model=makeLocalResultPresentation(localMeta(),localState(),localOptions());
  model.title=std::string(200,'W');
  model.artist=std::string(160,'A');
  for (int width : {720,1080,1920}) {
    const auto root=buildPresentationLayout(model,width,1080,true);
    const auto *header=root->findViewByName("resultHeader");
    const auto *title=root->findViewByName("title");
    auto *mode=root->findViewByName("playtype");
    auto *difficulty=root->findViewByName("difficulty");
    expect(title && mode && difficulty && title->getWidth()>0,
           "long result header retains all identity views");
    expect(title->getX()+title->getWidth()<=mode->getX() &&
               difficulty->getX()+difficulty->getWidth()<=header->getX()+header->getWidth(),
           "long result title stays bounded and leaves badges inside the header");
    const int titleWidth=title->getWidth();
    mode->setWidth(mode->getWidth()+20);
    difficulty->setWidth(difficulty->getWidth()+40);
    root->applyYogaLayout();
    expect(std::abs(title->getWidth()-(titleWidth-60))<=1,
           "title width follows both dynamic badge widths");
  }
}

void testExportArtworkReadyBeforeFirstRender() {
  const auto directory = std::filesystem::temp_directory_path() /
      ("result-artwork-" + std::to_string(
          std::chrono::steady_clock::now().time_since_epoch().count()));
  std::filesystem::create_directories(directory);
  const auto file = directory / "artwork.bmp";
  auto *surface = SDL_CreateSurface(8, 8, SDL_PIXELFORMAT_RGBA32);
  expect(surface != nullptr && SDL_SaveBMP(surface, file.string().c_str()),
         "create uncached result artwork fixture");
  SDL_DestroySurface(surface);
  auto meta = localMeta();
  meta.Folder = directory;
  const auto model = makeLocalResultPresentation(meta, localState(), localOptions());
  for (bool stageFile : {true, false}) {
    ImageView::dropAllCache();
    meta.StageFile = stageFile ? "artwork.bmp" : "";
    meta.Banner = stageFile ? "" : "artwork.bmp";
    ResultSkinData data{};
    data.meta = &meta;
    data.presentation = &model;
    data.showControls = false;
    data.loadArtworkSynchronously = true;
    View root(0, 0, 1920, 1080);
    DefaultSkin skin;
    skin.buildLayout("Result", &root, &data);
    const auto *artwork = dynamic_cast<ImageView *>(root.findViewByName("resultJacket"));
    expect(artwork && artwork->imageWidth() > 0 && artwork->imageHeight() > 0,
           "uncached export stage or banner is ready before the first render");
  }
  ImageView::dropAllCache();
  std::filesystem::remove_all(directory);
}

void testDefaultSkinLocalPresentationContract() {
  auto options = localOptions();
  bms_parser::Chart chart;
  chart.Meta = localMeta();
  const std::span<const ReplayData> noAttempts;
  options.timingAnalytics.emplace(chart, noAttempts, 2);
  const auto model = makeLocalResultPresentation(localMeta(), localState(),
                                                 std::move(options));
  const auto root = buildPresentationLayout(model, 1920, 1080, true);

  expect(textView(root.get(), "title") &&
             textView(root.get(), "title")->getText() == "Local Result" &&
             textView(root.get(), "difficulty") &&
             textView(root.get(), "artist"),
         "authoritative local presentation keeps existing header descendants");
  expect(root->findViewByName("resultJacket") &&
             root->findViewByName("resultArtworkPlaceholder") &&
             root->findViewByName("resultArtworkFrame")->getHeight() == 98,
         "result artwork spans the title and artist rows with a placeholder");
  expect(root->findViewByName("resultSummary") &&
             root->findViewByName("resultSummaryCard:grade") &&
             root->findViewByName("resultSummaryCard:score") &&
             root->findViewByName("resultSummaryCard:lamp") &&
             root->findViewByName("resultSummaryCard:combo") &&
             textView(root.get(), "grade") &&
             textView(root.get(), "grade")->getText() == "AA",
         "local presentation keeps the named grade and comparison cards");
  auto *gradeCardView = root->findViewByName("resultSummaryCard:grade");
  auto *scoreCardView = root->findViewByName("resultSummaryCard:score");
  auto *lampCardView = root->findViewByName("resultSummaryCard:lamp");
  auto *comboCardView = root->findViewByName("resultSummaryCard:combo");
  expect(
      gradeCardView && scoreCardView && lampCardView && comboCardView &&
          scoreCardView->getWidth() > gradeCardView->getWidth() &&
          scoreCardView->getWidth() > lampCardView->getWidth() &&
          std::abs(lampCardView->getWidth() - comboCardView->getWidth()) <= 1,
      "authoritative summary gives the current score a wider hero region");
  expect(root->findViewByName("resultInfoGrid") &&
             root->findViewByName("resultInfoTile:total-notes") &&
             textView(root.get(), "resultInfoLabel:total-notes") &&
             textView(root.get(), "TOTAL NOTES") &&
             root->findViewByName("resultInfoTile:play-mode") &&
             textView(root.get(), "PLAY MODE"),
         "local information values keep their names and gain semantic names");
  expect(
      root->findViewByName("detailsGrid") &&
          root->findViewByName("resultJudgementTile:pgreat") &&
          textView(root.get(), "pgreat") &&
          textView(root.get(), "pgreatFast") &&
          textView(root.get(), "pgreatSlow") &&
          root->findViewByName("resultJudgementTile:kpoor") &&
          textView(root.get(), "kpoor") && textView(root.get(), "break") &&
          textView(root.get(), "fast") && textView(root.get(), "slow"),
      "local judgement, KPOOR, BREAK, FAST, and SLOW names remain available");
  expect(root->findViewByName("graph") != nullptr,
         "local model gauge history keeps the graph in the skin view tree");
  expect(root->findViewByName("resultVisuals") &&
             root->findViewByName("timingAnalytics") &&
             root->findViewByName("backButton"),
         "local model keeps supplied replay analytics and current controls");

  auto noPreviousOptions = localOptions();
  noPreviousOptions.previousBest.reset();
  const auto noPreviousModel = makeLocalResultPresentation(
      localMeta(), localState(), std::move(noPreviousOptions));
  const auto noPreviousRoot = buildPresentationLayout(noPreviousModel);
  for (const std::string id : {"score", "lamp", "combo"}) {
    const auto prefix = "resultSummaryValueText:" + id;
    const auto *best = textView(noPreviousRoot.get(), prefix + ":target");
    const auto *current = textView(noPreviousRoot.get(), prefix + ":current");
    expect(best && best->getText() == "NO PLAY" && current && !current->getText().empty(),
           "first play renders NO PLAY alongside each current result");
  }
  expect(noPreviousRoot->findViewByName("resultSummaryDelta:score") &&
             noPreviousRoot->findViewByName("resultSummaryDelta:combo"),
         "first play keeps both comparison rows");
}

void testPortraitResultKeepsComparisonCardsReadable() {
  const auto model = makeLocalResultPresentation(localMeta(), localState(), localOptions());
  const auto root = buildPresentationLayout(model, 1080, 1920, true);
  const auto *grade = root->findViewByName("resultSummaryCard:grade");
  const auto *score = root->findViewByName("resultSummaryCard:score");
  const auto *lamp = root->findViewByName("resultSummaryCard:lamp");
  const auto *combo = root->findViewByName("resultSummaryCard:combo");
  expect(grade && score && lamp && combo, "portrait keeps all result comparisons");
  if (grade && score && lamp && combo) {
    expect(lamp->getY() >= grade->getY() + grade->getHeight(),
           "portrait stacks comparisons into two readable rows");
    expect(score->getWidth() >= 450 && combo->getWidth() >= 450,
           "portrait comparisons retain enough width for current and best scores");
    expect(combo->getX() + combo->getWidth() <= 1080,
           "portrait comparisons stay inside the viewport");
  }
}

void testPortraitResultTimingAndActionsFit() {
  auto options = localOptions();
  bms_parser::Chart chart;
  chart.Meta = localMeta();
  options.timingAnalytics.emplace(chart, std::span<const ReplayData>{}, 2);
  const auto model = makeLocalResultPresentation(localMeta(), localState(), std::move(options));
  for (const auto language : {i18n::Language::English, i18n::Language::Korean,
                              i18n::Language::Japanese}) {
    i18n::setLanguage(language);
    for (const int width : {720, 1080}) {
      const auto root = buildPresentationLayout(model, width, 1920, true);
      auto *details = root->findViewByName("detailsGrid");
      auto *timing = root->findViewByName("resultMetricTile:fast-slow");
      expect(timing && textView(timing, "fast") && textView(timing, "slow"),
             "FAST and SLOW retain both counts in a single result tile");
      if (timing) {
        expect(textView(timing, "fast")->getText() == "452" &&
                   textView(timing, "slow")->getText() == "528",
               "combined timing tile preserves each total independently");
      }
      for (auto *tile : details->getChildren()) {
        expect(tile->getY() + tile->getHeight() <= details->getY() + details->getHeight(),
               "every judgement and timing tile fits the portrait grid");
      }
      auto *actions = root->findViewByName("resultActions");
      auto *group = new View();
      group->setFlexDirection(FlexDirection::Row)->setFlexWrap(YGWrapWrap)->setGap(14);
      std::vector<Button *> buttons{dynamic_cast<Button *>(root->findViewByName("backButton"))};
      for (const char *key : {"result.gameplay.retry.label", "result.retry_same.label",
                              "result.rankings.label", "result.export_photo.label",
                              "result.select_section.label"}) {
        auto *button = new Button(0, 0, 232, 64);
        auto *label = new TextView("assets/fonts/notosanscjkjp.ttf", 24);
        label->setText(i18n::tr(key));
        button->setContentView(label);
        group->addView(button);
        buttons.push_back(button);
      }
      actions->addView(group);
      DefaultSkin::resizeResultLayout(root.get(), width, 1920);
      root->applyYogaLayout();
      for (const auto *button : buttons) {
        expect(button->getY() == buttons.front()->getY() && button->getWidth() >= 64,
               "all portrait result actions share one row with usable widths");
        if (button->getX() < actions->getX() ||
            button->getX() + button->getWidth() > actions->getX() + actions->getWidth()) {
          std::cerr << "Action overflow: language " << static_cast<int>(language)
                    << " viewport " << width << " button " << button->getX() << "+" << button->getWidth()
                    << " host " << actions->getX() << "+" << actions->getWidth() << '\n';
        }
        expect(button->getX() >= actions->getX() &&
                   button->getX() + button->getWidth() <= actions->getX() + actions->getWidth(),
               "autosized result buttons stay inside the portrait viewport");
      }
      // One pixel of safe inset plus nested Yoga rounding may leave two pixels.
      expect(buttons.front()->getX() == actions->getX() &&
                 std::abs(buttons.back()->getX() + buttons.back()->getWidth() -
                          actions->getX() - actions->getWidth()) <= 2,
             "portrait actions fill the parent width including nested groups");
      auto *visuals = root->findViewByName("resultVisuals");
      auto *gauge = root->findViewByName("graph");
      auto *analytics = root->findViewByName("timingAnalytics");
      expect(visuals->getHeight() < 450 && gauge->getHeight() >= 150 &&
                 analytics->getHeight() >= 236 &&
                 analytics->getY() >= gauge->getY() + gauge->getHeight() &&
                 analytics->getY() + analytics->getHeight() <=
                     visuals->getY() + visuals->getHeight(),
             "portrait graphs are compact while retaining readable analytics space");
      expect(buttons[1]->getWidth() < buttons.back()->getWidth(),
             "button widths follow label length rather than a fixed equal width");
      root->setSize(1920, 1080);
      DefaultSkin::resizeResultLayout(root.get(), 1920, 1080);
      root->applyYogaLayout();
      expect(buttons.front()->getHeight() == 64 &&
                 buttons.front()->getX() == actions->getX() &&
                 std::abs(buttons.back()->getX() + buttons.back()->getWidth() -
                          actions->getX() - actions->getWidth()) <= 1,
             "landscape actions retain their height and fill the parent width");
    }
  }
  i18n::setLanguage(i18n::Language::English);
}

void testReplayResultFitsWideCanvasWithoutControls() {
  const auto meta = localMeta();
  const auto state = localState();
  for (const auto dimensions : {std::pair{1920, 864}, std::pair{1080, 1920}}) {
    rendering::window_width = dimensions.first;
    rendering::window_height = dimensions.second;
    auto root = std::make_unique<View>(0, 0, dimensions.first, dimensions.second);
    ResultSkinData data{&state, &meta, nullptr};
    data.showControls = false;
    data.showTimingAnalytics = true;
    DefaultSkin skin;
    skin.buildLayout("Result", root.get(), &data);
    root->applyYogaLayout();
    auto *analytics = root->findViewByName("timingAnalytics");
    auto *gauge = root->findViewByName("graph");
    auto *title = root->findViewByName("title");
    expect(analytics && gauge,
           "video results reserve both gauge and timing analytics without action controls");
    expect(!root->findViewByName("resultActions"),
           "video result layout does not add interactive scene actions");
    expect(title && title->getY() >= 0,
           "exported result title stays inside the viewport");
    if (analytics && gauge) {
      expect(analytics->getY() >= 0 && analytics->getHeight() >= 236 &&
                 analytics->getY() + analytics->getHeight() <= dimensions.second,
             "exported timing analytics fits below the result header");
      if (dimensions.first > dimensions.second) {
        expect(analytics->getY() == gauge->getY() &&
                   analytics->getX() >= gauge->getX() + gauge->getWidth(),
               "wide video results share a row instead of overflowing vertically");
      }
    }
  }
}

void testDefaultSkinLegacyNullPresentationParity() {
  const auto meta = localMeta();
  const auto state = localState();
  const auto root = buildLegacyLayout(meta, state);

  expect(textView(root.get(), "title") && textView(root.get(), "artist") &&
             textView(root.get(), "difficulty") &&
             !root->findViewByName("playtype"),
         "legacy null presentation keeps the original result header");
  auto *summary = root->findViewByName("resultSummary");
  auto *gradePanel = root->findViewByName("resultSummaryCard:grade");
  auto *scorePanel = root->findViewByName("resultSummaryCard:score");
  auto *lampPanel = root->findViewByName("resultSummaryCard:lamp");
  auto *comboPanel = root->findViewByName("resultSummaryCard:combo");
  expect(summary && gradePanel && scorePanel &&
             summary->getChildren().size() == 4 &&
             gradePanel->getWidth() == 196 &&
             scorePanel->getWidth() > gradePanel->getWidth() && lampPanel &&
             comboPanel && lampPanel->getWidth() > gradePanel->getWidth() &&
             comboPanel->getWidth() > gradePanel->getWidth(),
         "legacy null presentation keeps fixed grade and comparison geometry");
  expect(
      root->findViewByName("resultInfoGrid") &&
          textView(root.get(), "NEXT GRADE") &&
          textView(root.get(), "TOTAL NOTES") && root->findViewByName("BPM") &&
          textView(root.get(), "JUDGE RANK") &&
          textView(root.get(), "DURATION") && textView(root.get(), "PLAY MODE"),
      "legacy null presentation retains every current information value");
  expect(textView(root.get(), "pgreat") && textView(root.get(), "kpoor") &&
             textView(root.get(), "break") && textView(root.get(), "fast") &&
             textView(root.get(), "slow") && root->findViewByName("graph"),
         "legacy null presentation retains judgements, metrics, and graph");

  auto emptyMeta = meta;
  emptyMeta.TotalNotes = 0;
  const auto emptyRoot = buildLegacyLayout(emptyMeta, state);
  expect(textView(emptyRoot.get(), "grade") &&
             textView(emptyRoot.get(), "grade")->getText().empty() &&
             textView(emptyRoot.get(), "resultGradeRate") &&
             textView(emptyRoot.get(), "resultGradeRate")->getText() == "0.00%",
         "legacy null presentation retains the zero-note grade panel");
}

void testLegacyPortraitResultMetricsFitWithoutDividers() {
  const auto root = buildLegacyLayout(localMeta(), localState());
  for (const auto dimensions : {std::pair{720, 1920}, std::pair{1920, 1080},
                                std::pair{1080, 1920}}) {
    root->setSize(dimensions.first, dimensions.second);
    DefaultSkin::resizeResultLayout(root.get(), dimensions.first, dimensions.second);
    root->applyYogaLayout();
    auto *grid = root->findViewByName("detailsGrid");
    expect(grid != nullptr, "legacy export has a statistics grid");
    if (!grid) continue;
    const bool portrait = dimensions.second > dimensions.first;
    for (auto *child : grid->getChildren()) {
      if (child->getName() == "resultSectionRule") {
        expect(child->getHeight() == 1 && child->getWidth() <= grid->getWidth(),
               "result section uses a contained horizontal rule");
        continue;
      }
      const bool metric = child->getName().starts_with("resultMetricTile:") ||
                          child->getName().starts_with("resultJudgementTile:");
      if (!metric) {
        expect(portrait ? child->getWidth() == 0 : child->getWidth() <= 1,
               "legacy result separators never occupy metric-card columns");
      } else {
        expect(child->getHeight() > 0 &&
                   child->getY() + child->getHeight() <= grid->getY() + grid->getHeight() + 1,
               "every legacy export statistic fits its reserved rows after rotation");
      }
    }
  }
}

void testDefaultSkinSparseRemoteOmitsUnsupportedViews() {
  auto remote = remoteScore();
  remote.game.clear();
  remote.artist.clear();
  remote.service.clear();
  remote.difficulty.reset();
  remote.level.reset();
  remote.noteCount = 0;
  remote.score = 0;
  remote.lampRank = 999;
  remote.judgements = {};
  remote.timing = {};
  remote.fast.reset();
  remote.slow.reset();
  remote.maxCombo.reset();
  remote.badPoints.reset();
  remote.finalGauge.reset();
  remote.gaugeHistory.clear();
  remote.random.reset();
  remote.gauge.reset();
  remote.inputDevice.reset();
  remote.client.reset();
  const auto model = makeRemoteResultPresentation(remote);
  const auto root = buildPresentationLayout(model);

  expect(textView(root.get(), "title") &&
             textView(root.get(), "title")->getText() == "Remote Result",
         "sparse remote result still renders its supplied title");
  expect(!root->findViewByName("resultSummary") &&
             !root->findViewByName("grade") &&
             !root->findViewByName("resultInfoGrid") &&
             !root->findViewByName("detailsGrid") &&
             !root->findViewByName("graph") &&
             !root->findViewByName("timingAnalytics"),
         "missing remote cards, grids, graph, and analytics consume no views");
  expect(!root->findViewByName("kpoor") &&
             !root->findViewByName("resultJudgementTile:kpoor"),
         "remote skin never fabricates KPOOR descendants");
  const auto texts = descendantTexts(*root);
  expect(std::ranges::none_of(texts,
                              [](const std::string &text) {
                                return text.find("--") != std::string::npos;
                              }),
         "sparse remote skin contains no placeholder dashes");
  expect(std::ranges::none_of(texts,
                              [](const std::string &text) {
                                return text == "0" || text == "0.0%" ||
                                       text == "0.00%";
                              }),
         "missing remote values do not become dummy zero text");
}

void testDefaultSkinSummaryCardsFlexWithoutAbsentSpace() {
  ResultPresentationModel one;
  one.title = "One Card";
  one.scoreComparison = currentOnlyCard("SCORE", "1234");
  const auto oneRoot = buildPresentationLayout(one, 1000, 1080);
  auto *oneRow = oneRoot->findViewByName("resultSummary");
  auto *oneCard = oneRoot->findViewByName("resultSummaryCard:score");
  expect(oneRow && oneCard && oneRow->getChildren().size() == 1 &&
             std::abs(oneCard->getWidth() - oneRow->getWidth()) <= 1,
         "one present summary card expands across the complete row");
  expect(!oneRoot->findViewByName("resultSummaryCard:grade") &&
             !oneRoot->findViewByName("resultSummaryCard:lamp") &&
             !oneRoot->findViewByName("resultSummaryCard:combo"),
         "absent summary cards add no descendant or width consumer");

  ResultPresentationModel three = one;
  three.lampComparison =
      currentOnlyCard("CLEAR LAMP", "NORMAL CLEAR", ui_theme::lime());
  three.comboComparison = currentOnlyCard("COMBO / BREAK", "700");
  const auto threeRoot = buildPresentationLayout(three, 1000, 1080);
  auto *threeRow = threeRoot->findViewByName("resultSummary");
  auto *score = threeRoot->findViewByName("resultSummaryCard:score");
  auto *lamp = threeRoot->findViewByName("resultSummaryCard:lamp");
  auto *combo = threeRoot->findViewByName("resultSummaryCard:combo");
  expect(threeRow && score && lamp && combo &&
             threeRow->getChildren().size() == 3 &&
             score->getWidth() > lamp->getWidth() &&
             std::abs(lamp->getWidth() - combo->getWidth()) <= 1 &&
             score->getWidth() < oneCard->getWidth(),
         "multiple present summary regions prioritize the score within available width");
}

void testDefaultSkinExplicitZerosAndMobileMetadataWrap() {
  auto remote = remoteScore();
  remote.score = 0;
  remote.judgements = {.pGreat = 0, .great = 0, .good = 0, .bad = 0, .poor = 0};
  remote.timing = {.earlyPGreat = 0,
                   .latePGreat = 0,
                   .earlyGreat = 0,
                   .lateGreat = 0,
                   .earlyGood = 0,
                   .lateGood = 0,
                   .earlyBad = 0,
                   .lateBad = 0,
                   .earlyPoor = 0,
                   .latePoor = 0};
  remote.fast = 0;
  remote.slow = 0;
  remote.maxCombo = 0;
  remote.badPoints = 0;
  remote.finalGauge = 0.0F;
  remote.gaugeHistory = {0.0F};
  const auto model = makeRemoteResultPresentation(remote);
  const auto root = buildPresentationLayout(model, 640, 885, true);

  expect(textView(root.get(), "grade") &&
             root->findViewByName("resultSummaryCard:combo") &&
             textView(root.get(), "BP") &&
             textView(root.get(), "BP")->getText() == "0" &&
             textView(root.get(), "pgreat") &&
             textView(root.get(), "pgreat")->getText() == "0" &&
             textView(root.get(), "pgreatFast") &&
             textView(root.get(), "pgreatFast")->getText() == "0" &&
             textView(root.get(), "break") &&
             textView(root.get(), "break")->getText() == "0" &&
             textView(root.get(), "fast") &&
             textView(root.get(), "fast")->getText() == "0" &&
             textView(root.get(), "slow") &&
             textView(root.get(), "slow")->getText() == "0",
         "explicit remote zeros remain rendered in every supplied card or row");
  expect(!root->findViewByName("kpoor"),
         "explicit remote zero totals still do not invent KPOOR");
  expect(!root->findViewByName("timingAnalytics"),
         "remote graph never creates replay analytics from supplied totals");

  auto *grid = root->findViewByName("resultInfoGrid");
  auto *first = root->findViewByName("resultInfoTile:total-notes");
  auto *last = root->findViewByName("resultInfoTile:level");
  expect(grid && first && last && last->getY() > first->getY(),
         "remote metadata tiles wrap to another row at mobile width");
  bool contained = grid != nullptr;
  if (grid != nullptr) {
    for (View *tile : grid->getChildren()) {
      contained = contained && tile->getX() >= grid->getContentX() &&
                  tile->getY() >= grid->getContentY() &&
                  tile->getX() + tile->getWidth() <=
                      grid->getContentX() + grid->getContentWidth() + 1 &&
                  tile->getY() + tile->getHeight() <=
                      grid->getContentY() + grid->getContentHeight() + 1;
    }
  }
  expect(contained,
         "wrapped metadata tiles stay within the responsive information grid");
  expect(textView(root.get(), "resultInfoLabel:service") &&
             textView(root.get(), "resultInfoLabel:input-device") &&
             textView(root.get(), "resultInfoLabel:gauge-type"),
         "remote metadata labels have deterministic semantic names");
}

void testResultTouchControlsHideAndRestorePresentation() {
  const ResultTouchControlAvailability availability{
      .back = true, .retry = true, .retrySame = true, .rankings = true,
      .exportPhoto = true, .share = true, .selectSection = true, .next = false};
  const auto visible = makeResultTouchControlPresentation(
      {.skinSelected = true, .hidden = false},
      availability);
  expect(visible.showsControls && !visible.capturesRestoreTouch &&
             visible.actions == std::vector<ResultTouchControlAction>{
                                    ResultTouchControlAction::Back,
                                    ResultTouchControlAction::Retry,
                                    ResultTouchControlAction::RetrySame,
                                    ResultTouchControlAction::Rankings,
                                    ResultTouchControlAction::ExportPhoto,
                                    ResultTouchControlAction::Share,
                                    ResultTouchControlAction::SelectSection,
                                    ResultTouchControlAction::Hide},
         "selected touch result skins expose the built-in actions and Hide");

  const auto course = makeResultTouchControlPresentation(
      {.skinSelected = true}, {.back = true, .courseDetails = true});
  expect(course.actions == std::vector<ResultTouchControlAction>{
             ResultTouchControlAction::Back, ResultTouchControlAction::CourseDetails,
             ResultTouchControlAction::Hide},
         "custom course skins retain access to the application chart breakdown");

  const auto hidden = makeResultTouchControlPresentation(
      {.skinSelected = true, .hidden = true},
      availability);
  expect(!hidden.showsControls && hidden.capturesRestoreTouch &&
             hidden.actions.empty(),
         "hidden result touch controls consume one anywhere-touch to restore");

  const auto withoutVirtualController = makeResultTouchControlPresentation(
      {.skinSelected = true, .hidden = false}, availability);
  expect(withoutVirtualController.showsControls &&
             !withoutVirtualController.actions.empty(),
         "selected result skins expose touch controls without a virtual controller");
}

void testSelectedResultSkinDefersRootOverlaysUntilAfterSkin() {
  expect(!shouldRenderResultRootAfterSkin(false),
         "built-in results render their root layout before scene rendering");
  expect(shouldRenderResultRootAfterSkin(true),
         "selected result skins render root overlays after the skin");
}

void testSelectedResultSkinKeepsRequiredApplicationOverlays() {
  const auto selected = makeResultSkinApplicationOverlays(
      {.selectedSkin = true,
       .hasPersistenceResult = true,
       .courseStage = true,
       .savedResultBrowsing = false});
  expect(selected.showsPersistenceRecovery &&
             selected.buildsCourseExitConfirmation,
         "selected result skins retain save recovery and unsaved-course exit");

  const auto savedCourse = makeResultSkinApplicationOverlays(
      {.selectedSkin = true,
       .hasPersistenceResult = false,
       .courseStage = true,
       .savedResultBrowsing = true});
  expect(!savedCourse.showsPersistenceRecovery &&
             !savedCourse.buildsCourseExitConfirmation,
         "saved course browsing does not add application recovery overlays");
}

void testReplayNoticeOnlyForMissingExpectedFiles() {
  using enum replay::ChartReplayPersistenceState;
  auto chart = std::make_shared<replay::ChartReplayPersistenceAttempt>();
  std::optional<replay::ChartReplayPersistenceOutcome> outcome(std::in_place);
  outcome->state = SavedWithoutReplay;
  expect(!resultReplayUnavailable(chart, outcome),
         "intentional score-only saves have no replay warning");
  chart->replay.emplace();
  expect(resultReplayUnavailable(chart, outcome),
         "an attempted replay that did not attach is visible after a successful score save");
  outcome->state = PendingScore;
  expect(!resultReplayUnavailable(chart, outcome),
         "an unresolved score save never claims success");
  chart->result.attemptId = "chart-attempt";
  outcome->receipt = ModernChartStageReceipt{.attemptId = chart->result.attemptId,
                                              .resultId = 8, .createdAt = "now"};
  expect(resultReplayUnavailable(chart, outcome),
         "an unconfirmed score does not hide a missing chart replay");
  outcome->state = PendingAcknowledgement;
  expect(resultReplayUnavailable(chart, outcome),
         "pending acknowledgement keeps a separate missing replay warning");
  outcome->state = SavedWithReplay;
  outcome->replayAttached = true;
  expect(!resultReplayUnavailable(chart, outcome),
         "an attached chart replay needs no warning");

  std::optional<replay::CapturedCourseReplayAttempt> course(std::in_place);
  std::optional<replay::CourseResultPersistenceOutcome> courseOutcome(std::in_place);
  courseOutcome->state = replay::CourseResultPersistenceState::SavedWithoutReplay;
  expect(!resultReplayUnavailable(course, courseOutcome),
         "an intentional course omission also stays quiet");
  course->replay.emplace();
  expect(resultReplayUnavailable(course, courseOutcome),
         "a missing expected course replay receives the same notice");
  course->result.attemptId = "course-attempt";
  courseOutcome->state = replay::CourseResultPersistenceState::PendingScore;
  courseOutcome->receipt = ModernCourseStageReceipt{
      .attemptId = course->result.attemptId, .resultId = 7, .createdAt = "now"};
  expect(resultReplayUnavailable(course, courseOutcome),
         "pending course scores surface missing replay attachments independently");
  courseOutcome->state = replay::CourseResultPersistenceState::IntegrityConflict;
  expect(resultReplayUnavailable(course, courseOutcome),
         "a saved result with a score conflict still reports missing replay bytes");
  courseOutcome->receipt->attemptId = "other";
  expect(!resultReplayUnavailable(course, courseOutcome),
         "an unrelated receipt never claims this course was saved");
}

void testResultPhotoExportLabelsDoNotRequireNativeButton() {
  expect(resultPhotoExportLabel(ResultPhotoExportPresentation::Ready) ==
             "Export Photo" &&
             resultPhotoExportLabel(ResultPhotoExportPresentation::Saving) ==
                 "Saving..." &&
             resultPhotoExportLabel(ResultPhotoExportPresentation::Saved) ==
                 "Saved" &&
             resultPhotoExportLabel(ResultPhotoExportPresentation::Failed) ==
                 "Export Failed",
         "touch and native export controls share export status labels");
}

void testResultSkinFailureRestoresAUsableApplicationState() {
  const auto failure = makeResultSkinFailurePresentation(true);
  expect(failure.showNotice && failure.restoreTouchControls,
         "a result skin render failure visibly restores application controls");
  const auto model = makeLocalResultPresentation(localMeta(), localState(), localOptions());
  const auto root = buildPresentationLayout(model, 1280, 720, failure.restoreTouchControls);
  const auto *score = textView(root.get(), "resultSummaryValueText:score:current");
  const auto *pgreat = textView(root.get(), "pgreat");
  const auto graph = result_gauge_history::graphFor(model.gaugeSeries, 0);
  expect(score && score->getText() == "1700" && pgreat && pgreat->getText() == "800" &&
             root->findViewByName("graph") && root->findViewByName("backButton") &&
             graph && graph->geometry.points.size() == 3 &&
             graph->geometry.points.back().value == 82.5F,
         "fallback uses the original score, judgements, gauge samples and controls");
  const auto noFailure = makeResultSkinFailurePresentation(false);
  expect(!noFailure.showNotice && !noFailure.restoreTouchControls,
         "a healthy result skin has no failure presentation");
}
} // namespace

int main() {
  expect(makeResultShareText("Title", "Subtitle", "HARD CLEAR", "AAA") ==
             "Title Subtitle HARD CLEAR AAA\n#AsoBMaShow",
         "Share text follows the requested two-line format");
  expect(makeResultShareText("曲名", "", "FAILED", "B") ==
             "曲名 FAILED B\n#AsoBMaShow",
         "Share text preserves Unicode and omits empty subtitles");
  expect(makeResultShareText("Title\nline", " Sub\ttitle ", "", "") ==
             "Title line Sub title\n#AsoBMaShow",
         "Metadata whitespace cannot split the share summary line");
  bgfx::Init init;
  init.type = bgfx::RendererType::Noop;
  init.resolution.width = 64;
  init.resolution.height = 64;
  if (!bgfx::init(init)) {
    std::cerr << "FAIL: headless bgfx initialization failed\n";
    return 1;
  }
  ui_theme::setActiveMode(ui_theme::ThemeMode::Dark);
  testCourseStageDetailsPreservePerChartFacts();
  testLocalNormalParity();
  testLocalPacemakerAndRecallParity();
  testLocalGasGaugeOrder();
  testSceneAndExporterShareInitialGaugeChoice();
  testLocalFailedFullComboAndCourseOverrides();
  testFullyPopulatedRemotePresentation();
  testRemoteGradeAndPlaytypeDependencies();
  testRemoteJudgementAndTimingOmissions();
  testRemoteIndependentOptionalCardsAndMetadata();
  testRemoteBreakUsesAuthoritativeBadPoints();
  testRemoteMissingVersusExplicitZero();
  testRemoteUnknownLampDoesNotInventPresentation();
  testRemoteGaugeLabelAndLampFallbackSemantics();
  testLocalizedResultsKeepSemanticLayoutAndColors();
  testLongResultHeaderFits();
  testExportArtworkReadyBeforeFirstRender();
  testDefaultSkinLocalPresentationContract();
  testPortraitResultKeepsComparisonCardsReadable();
  testPortraitResultTimingAndActionsFit();
  testReplayResultFitsWideCanvasWithoutControls();
  testDefaultSkinLegacyNullPresentationParity();
  testLegacyPortraitResultMetricsFitWithoutDividers();
  testDefaultSkinSparseRemoteOmitsUnsupportedViews();
  testDefaultSkinSummaryCardsFlexWithoutAbsentSpace();
  testDefaultSkinExplicitZerosAndMobileMetadataWrap();
  testResultTouchControlsHideAndRestorePresentation();
  testSelectedResultSkinDefersRootOverlaysUntilAfterSkin();
  testSelectedResultSkinKeepsRequiredApplicationOverlays();
  testReplayNoticeOnlyForMissingExpectedFiles();
  testResultPhotoExportLabelsDoNotRequireNativeButton();
  testResultSkinFailureRestoresAUsableApplicationState();
  rendering::UniformCache::getInstance().destroyAll();
  bgfx::shutdown();
  if (failures != 0) {
    std::cerr << failures << " result presentation model test(s) failed\n";
    return 1;
  }
  std::cout << "Result presentation model tests passed\n";
  return 0;
}
