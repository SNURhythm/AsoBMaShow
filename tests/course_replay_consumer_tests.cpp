// The conditional keeps the red contract buildable before production exists.
#if __has_include("replay/CourseReplayConsumer.h")
#include "replay/CourseReplayConsumer.h"
#include "CoursePlaySession.h"
#define ASOBMASHOW_HAS_COURSE_REPLAY_CONSUMER 1
#else
#define ASOBMASHOW_HAS_COURSE_REPLAY_CONSUMER 0
#endif

#include <atomic>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace {

int failures = 0;

void expect(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
  }
}

#if ASOBMASHOW_HAS_COURSE_REPLAY_CONSUMER

using namespace replay;

std::string repeated(char value, std::size_t count) {
  return std::string(count, value);
}

ScoreProvenance provenance(char hash, int keyMode) {
  ScoreProvenanceBuildInput input;
  input.chartMeta.MD5 = repeated(hash, 32);
  input.chartMeta.SHA256 = repeated(hash, 64);
  input.chartMeta.KeyMode = keyMode;
  input.chartMeta.Rank = 2;
  input.chartMeta.TotalNotes = 5;
  input.chartMeta.HasTotal = true;
  input.chartMeta.Total = 200.0;
  input.longNoteMode = 1;
  input.sourceJudgeRank = 2;
  input.effectiveJudgeWindows = {
      {PGreat, {-10'000, 10'000}}, {Great, {-30'000, 30'000}},
      {Good, {-75'000, 75'000}},   {Bad, {-200'000, 200'000}},
      {Kpoor, {-1'000'000, 0}},
  };
  input.totalNotes = 5;
  input.authoredGaugeTotal = 200.0;
  input.effectiveGaugeTotal = 200.0;
  input.gaugeType = GaugeType::Hard;
  input.gaugeAutoShift = GaugeAutoShiftMode::Continue;
  input.gaugeAutoShiftLowerBound = GaugeType::Easy;
  input.inputDevices = {InputDeviceCategory::Keyboard};
  return makeScoreProvenance(input);
}

result_persistence::ModernCourseStageResult stage(int index, char hash,
                                                   int keyMode,
                                                   int maximumCombo,
                                                   float gauge) {
  result_persistence::ModernCourseStageResult value;
  value.stageIndex = index;
  value.score.chartPath = "library/stage-" + std::to_string(index) + ".bms";
  value.score.chartMd5 = repeated(hash, 32);
  value.score.chartSha256 = repeated(hash, 64);
  value.score.chartTitle = "Stage";
  value.score.chartArtist = "Artist";
  value.score.longNoteMode = 0;
  value.score.score = 7;
  value.score.maxScore = 10;
  value.score.maxCombo = maximumCombo;
  value.score.comboBreak = 1;
  value.score.pGreat = 3;
  value.score.great = 1;
  value.score.good = 1;
  value.score.finalGauge = gauge;
  value.score.clearType = kClearTypeHardClearRank;
  value.score.provenance = provenance(hash, keyMode);
  value.keyMode = keyMode;
  value.adoptedGaugeType = GaugeType::Hard;
  value.adoptedGaugeHistory = {80.0F, gauge};
  return value;
}

result_persistence::ModernCourseResult savedResult() {
  result_persistence::ModernCourseResultCapture capture{
      .attemptId = "123e4567-e89b-42d3-a456-426614174000",
      .courseKey = "course:v1:" + repeated('c', 64),
      .legacyCourseId = 42,
      .courseName = "Consumer Course",
      .courseGroupName = "Tests",
      .constraintJson = R"(["no_speed","gauge_7k"])",
      .requestedPlayOption = "NORMAL",
      .assistOption = "OFF",
      .initialGaugeType = GaugeType::Hard,
      .gaugeProfile = GaugeProfile::Standard,
      .gaugeAutoShift = GaugeAutoShiftMode::Continue,
      .gaugeAutoShiftLowerBound = GaugeType::Easy,
      .longNoteMode = 1,
      .clearType = kClearTypeFailedRank,
      .stages = {stage(0, 'a', 7, 4, 76.0F),
                 stage(1, 'b', 14, 8, 62.5F)},
      .entryFacts = {{.totalNotes = 5, .playLengthMicros = 1'000'000},
                     {.totalNotes = 5, .playLengthMicros = 2'000'000},
                     {.totalNotes = 5, .playLengthMicros = 3'000'000}},
      .playedAtUnixMillis = 1'700'000'000'456LL,
  };
  std::string diagnostic;
  auto result = result_persistence::captureModernCourseResult(capture,
                                                               diagnostic);
  expect(result.has_value(), "consumer result fixture captures");
  if (!result) {
    return {};
  }
  result->resultId = 17;
  return *result;
}

ReplaySetup setup(const result_persistence::ModernCourseResult &result,
                  std::size_t index) {
  const auto &saved = result.stages[index];
  ReplaySetup value;
  value.chart = {.md5 = saved.score.chartMd5,
                 .sha256 = saved.score.chartSha256,
                 .keyMode = saved.keyMode};
  value.longNoteMode =
      result_persistence::replaySetupLongNoteMode(saved.score).value_or(-1);
  value.player1.option = result.requestedPlayOption;
  value.assistOption = result.assistOption;
  value.initialGaugeType = result.initialGaugeType;
  value.gaugeProfile = result.gaugeProfile;
  value.gaugeAutoShift = result.gaugeAutoShift;
  value.gaugeAutoShiftLowerBound = result.gaugeAutoShiftLowerBound;
  value.ruleset = saved.score.provenance.ruleset;
  value.playback = saved.score.provenance.playback;
  value.candidateSelection =
      saved.score.provenance.stages.front().candidateSelection;
  value.judgeWindowScalePercent =
      saved.score.provenance.judgeWindowScalePercent;
  return value;
}

ReplayCourseDocument document(
    const result_persistence::ModernCourseResult &result) {
  ReplayCourseDocument value;
  for (std::size_t index = 0; index < result.stages.size(); ++index) {
    value.playback.stages.push_back({.setup = setup(result, index)});
    value.playback.restMicrosAfterStage.push_back(index == 0 ? 1'000'000 : 0);
    value.timeBounds.push_back({.completionSongTimeMicros = 5'000'000});
  }
  return value;
}

std::unique_ptr<bms_parser::Chart> chartFor(
    const result_persistence::ModernCourseStageResult &stage) {
  auto chart = std::make_unique<bms_parser::Chart>();
  chart->Meta.BmsPath = stage.score.chartPath;
  chart->Meta.MD5 = stage.score.chartMd5;
  chart->Meta.SHA256 = stage.score.chartSha256;
  chart->Meta.KeyMode = stage.keyMode;
  // A chart without any long-note objects legitimately keeps the parser's
  // undefined mode even when gameplay used the saved fallback mode.
  chart->Meta.LnMode = 0;
  chart->Meta.TotalNotes = 5;
  return chart;
}

result_persistence::ModernChartResult chartResultFor(
    const result_persistence::ModernCourseResult &course,
    std::size_t index) {
  const auto &stage = course.stages[index];
  result_persistence::ModernChartResult result{
      .attemptId = course.attemptId,
      .score = stage.score,
      .keyMode = stage.keyMode,
      .adoptedGaugeType = stage.adoptedGaugeType,
      .adoptedGaugeHistory = stage.adoptedGaugeHistory,
      .judgementTiming = stage.judgementTiming,
      .playedAtUnixMillis = course.playedAtUnixMillis,
  };
  result.resultFingerprint = result_persistence::modernResultFingerprint(result);
  return result;
}

GaugeStateSnapshot gauge(float current) {
  GaugeStateSnapshot value;
  value.gaugeType = GaugeType::Hard;
  value.selectedGaugeType = GaugeType::Hard;
  value.gaugeAutoShiftLowerBound = GaugeType::Easy;
  value.gaugeProfile = GaugeProfile::Standard;
  value.gaugeAutoShift = GaugeAutoShiftMode::Continue;
  value.currentGauge = current;
  value.gaugeValues.fill(current);
  return value;
}

struct ConsumerHarness {
  ModernCourseResultRecord listed{.result = savedResult()};
  ReplayCourseDocument replay = document(listed.result);
  std::vector<std::string> calls;
  std::vector<const bms_parser::Chart *> parsed;
  bool contextReady = true;
  bool cancelSetup = false;
  bool changeIdentity = false;
  bool disagreeingCarriedGauge = false;
  bool disagreeingStageResult = false;
  bool perfectCourse = false;
  std::optional<int> finalComboOverride;
  CourseJudgementConstraint expectedJudgement = CourseJudgementConstraint::None;
  std::optional<GaugeProfile> expectedCourseProfile;
  std::optional<GaugeProfile> resolvedProfile;

  CourseReplayConsumer makeConsumer() {
    return CourseReplayConsumer({
        .parseBaseChart = [this](const std::filesystem::path &path,
                                 const ReplayChartIdentity &identity,
                                 const ScoreProvenance &provenance,
                                 std::atomic_bool &, std::string &) {
          const std::size_t index = path.filename() == "stage-0.bms" ? 0 : 1;
          calls.push_back("parse-" + std::to_string(index));
          expect(identity.sha256 ==
                     listed.result.stages[index].score.chartSha256 &&
                     provenance ==
                         listed.result.stages[index].score.provenance,
                 "consumer parses each stage on its saved random branch");
          auto chart = chartFor(listed.result.stages[index]);
          parsed.push_back(chart.get());
          return chart;
        },
        .loadContext = [this](std::string_view attemptId,
                              const ParsedCourseReplayFacts &facts) {
          calls.emplace_back("context");
          expect(attemptId == listed.result.attemptId &&
                     facts.stages.size() == listed.result.stages.size() &&
                     facts.stages[0].chart.sha256 ==
                         listed.result.stages[0].score.chartSha256 &&
                     facts.stages[1].chart.keyMode ==
                         listed.result.stages[1].keyMode,
                 "consumer supplies the exact parsed completed prefix");
          if (!contextReady) {
            return CourseReplayContextOutcome{
                .state = CourseReplayContextState::FileMissing,
                .result = listed.result,
            };
          }
          VerifiedCourseReplay verified{
              .result = listed.result,
              .document = replay,
              .stageSources = {ReplayStageDecodeSource::AsoExtension,
                               ReplayStageDecodeSource::AsoExtension},
          };
          return CourseReplayContextOutcome{
              .state = CourseReplayContextState::Ready,
              .result = listed.result,
              .verified = std::move(verified),
          };
        },
        .prepareChart = [this](bms_parser::Chart &chart,
                               const ReplaySetup &stageSetup,
                               const ScoreProvenance &stageProvenance,
                               std::atomic_bool &cancelled, std::string &) {
          const std::size_t index = &chart == parsed[0] ? 0 : 1;
          calls.push_back("prepare-" + std::to_string(index));
          expect(stageSetup == replay.playback.stages[index].setup &&
                     stageProvenance ==
                         listed.result.stages[index].score.provenance &&
                     &chart == parsed[index] && chart.Meta.SHA256 ==
                         listed.result.stages[index].score.chartSha256,
                 "consumer prepares each stage from verified setup only");
          if (cancelSetup) cancelled.store(true);
          if (changeIdentity) chart.Meta.SHA256 = std::string(64, 'f');
          return true;
        },
        .materializeStage = [this](
                                const ReplayChartDocument &stageDocument,
                                const result_persistence::ModernChartResult &saved,
                                const bms_parser::Chart &,
                                const ReplayPlaybackCarryState &carry) {
          const std::size_t index = saved.score.chartSha256.front() == 'a' ? 0 : 1;
          calls.push_back("materialize-" + std::to_string(index));
          expect(stageDocument.playback == replay.playback.stages[index],
                 "consumer materializes only verified raw stage input");
          if (index == 0) {
            expect(!carry.gauge.has_value() && carry.combo == 0 &&
                       carry.maximumCombo == 0,
                   "first stage starts without invented carried state");
          } else {
            expect(carry.gauge.has_value() &&
                       carry.gauge->currentGauge == 76.0F &&
                       carry.combo == (perfectCourse ? 5 : 3) &&
                       carry.maximumCombo == (perfectCourse ? 5 : 4),
                   "second stage receives the shared continuation state");
          }
          expect(carry.courseJudgement == expectedJudgement &&
                     carry.courseGaugeProfile == expectedCourseProfile,
                 "course judging preserves constraints while rejudging old rules");
          ReplayPlaybackMaterializationOutcome outcome{
              .state = disagreeingStageResult
                           ? ReplayPlaybackMaterializationState::ResultMismatch
                           : ReplayPlaybackMaterializationState::Matched,
              .judgedResult = saved,
              .initialGaugeState = index == 0
                                       ? std::optional(gauge(80.0F))
                                       : carry.gauge,
              .finalGaugeState = gauge(
                  index == 0 ? 76.0F
                             : (disagreeingCarriedGauge ? 50.0F : 62.5F)),
              .endingCombo = index + 1 == listed.result.stages.size() && finalComboOverride
                                 ? *finalComboOverride
                                 : perfectCourse ? static_cast<int>((index + 1) * 5)
                                           : (index == 0 ? 3 : 0),
              .replayData = std::make_shared<ReplayData>(),
          };
          if (disagreeingStageResult) {
            outcome.judgedResult->score.pGreat = 2;
            outcome.judgedResult->score.great = 2;
            outcome.judgedResult->score.score = 6;
            outcome.judgedResult->resultFingerprint =
                result_persistence::modernResultFingerprint(*outcome.judgedResult);
          }
          const auto profile = resolvedProfile ? resolvedProfile : expectedCourseProfile;
          if (profile) {
            outcome.initialGaugeState->gaugeProfile = *profile;
            outcome.finalGaugeState->gaugeProfile = *profile;
          }
          return outcome;
        },
    });
  }
};

void testConsumerOwnsOneVerifiedCoursePipelineAndContinuation() {
  ConsumerHarness harness;
  auto consumer = harness.makeConsumer();
  std::atomic_bool cancelled = false;
  const std::vector<std::filesystem::path> paths{
      "selected/stage-0.bms", "selected/stage-1.bms"};
  const auto loaded = consumer.load(harness.listed, paths, cancelled);
  expect(loaded.ready() && loaded.charts.size() == 2 &&
             loaded.materializedStages.size() == 2 &&
             loaded.materializedStages[0].finalGaugeState.currentGauge ==
                 76.0F &&
             loaded.materializedStages[1].initialGaugeState.currentGauge ==
                 76.0F &&
             loaded.replayData && !loaded.replayData->staleResult &&
             loaded.replayData->clearType == kClearTypeFailedRank &&
             loaded.replayData->stages.size() == 2 && loaded.continuation &&
             loaded.continuation->complete() &&
             loaded.continuation->score == harness.listed.result.finalScore &&
             loaded.continuation->maximumCombo ==
                 harness.listed.result.maxCombo &&
             loaded.continuation->gauge.currentGauge ==
                 harness.listed.result.finalGauge,
         "verified stages yield one carried-state-checked compatibility course");
  expect(loaded.replayData && loaded.replayData->entryFacts.size() == 3 &&
             loaded.replayData->entryFacts[0].totalNotes == 5 &&
             loaded.replayData->entryFacts[0].playLengthMicros == 1'000'000 &&
             loaded.replayData->entryFacts[1].totalNotes == 5 &&
             loaded.replayData->entryFacts[1].playLengthMicros == 2'000'000 &&
             loaded.replayData->entryFacts[2].totalNotes == 5 &&
             loaded.replayData->entryFacts[2].playLengthMicros == 3'000'000,
         "partial course export adapter preserves saved facts for every entry");
  expect(loaded.charts.size() == 2 && harness.parsed.size() == 2 &&
             loaded.charts[0].get() == harness.parsed[0] &&
             loaded.charts[1].get() == harness.parsed[1],
         "verified course launch retains the exact charts parsed for identity");
  expect(harness.calls ==
             std::vector<std::string>{"parse-0", "parse-1", "context",
                                      "prepare-0", "materialize-0",
                                      "prepare-1", "materialize-1"},
         "course consumer has one ordered parse/context/setup/judge pipeline");
}

void testInPlacePreparationChecksCancellationAndIdentity() {
  for (const bool cancel : {true, false}) {
    ConsumerHarness harness;
    harness.cancelSetup = cancel;
    harness.changeIdentity = !cancel;
    auto consumer = harness.makeConsumer();
    std::atomic_bool cancelled = false;
    const std::vector<std::filesystem::path> paths{
        "selected/stage-0.bms", "selected/stage-1.bms"};
    const auto loaded = consumer.load(harness.listed, paths, cancelled);
    expect(loaded.state == (cancel ? CourseReplayConsumerState::SetupUnavailable
                                   : CourseReplayConsumerState::PreparedStageMismatch) &&
               loaded.charts.empty() && !loaded.replayData &&
               harness.calls.back() == "prepare-0",
           "cancelled or changed chart stops before materialization");
  }
}

void testReplayFailureStopsBeforeSetupAndProducesNoAdapter() {
  ConsumerHarness harness;
  harness.contextReady = false;
  auto consumer = harness.makeConsumer();
  std::atomic_bool cancelled = false;
  const std::vector<std::filesystem::path> paths{
      "selected/stage-0.bms", "selected/stage-1.bms"};
  const auto loaded = consumer.load(harness.listed, paths, cancelled);
  expect(loaded.state == CourseReplayConsumerState::ReplayUnavailable &&
             !loaded.ready() && loaded.charts.empty() && !loaded.replayData &&
             loaded.replayState() == ReplayState::Missing &&
             harness.calls ==
                 std::vector<std::string>{"parse-0", "parse-1", "context"},
         "missing course BRD stops before setup, judging, and adapters");
}

void testMaterializedCarriedStateDriftRejectsPlayback() {
  ConsumerHarness harness;
  harness.disagreeingCarriedGauge = true;
  auto consumer = harness.makeConsumer();
  std::atomic_bool cancelled = false;
  const std::vector<std::filesystem::path> paths{
      "selected/stage-0.bms", "selected/stage-1.bms"};
  const auto loaded = consumer.load(harness.listed, paths, cancelled);
  expect(!loaded.ready() && !loaded.replayData &&
             loaded.state == CourseReplayConsumerState::ResultMismatch &&
             !loaded.diagnostic.empty(),
         "carried gauge disagreement rejects every course replay consumer");
}

void testStageResultDriftProducesStaleCourseLaunchAdapters() {
  for (const auto mode : {CourseReplayLaunchMode::Watch,
                          CourseReplayLaunchMode::RetrySame}) {
    ConsumerHarness harness;
    harness.disagreeingStageResult = true;
    auto consumer = harness.makeConsumer();
    std::atomic_bool cancelled = false;
    const std::vector<std::filesystem::path> paths{
        "selected/stage-0.bms", "selected/stage-1.bms"};
    auto loaded = consumer.load(harness.listed, paths, cancelled);
    expect(loaded.state == CourseReplayConsumerState::Ready &&
               loaded.ready() && loaded.replayData,
           "reproducible stage drift yields a course adapter");
    expect(loaded.replayData && loaded.replayData->staleResult &&
               loaded.replayData->finalScore == 12 &&
               loaded.context.verified->result.finalScore == 14 &&
               loaded.continuation->score == 12,
           "stale course uses judged facts without replacing historical facts");
    expect(makeCourseReplayLaunchSession(std::move(loaded), mode, true, true) != nullptr,
           "Watch and Retry Same can launch reproducible historical course input");
  }
}

void testCompleteFullComboCourseRetainsDerivedClearRank() {
  ConsumerHarness harness;
  harness.perfectCourse = true;
  auto &saved = harness.listed.result;
  saved.entryFacts.resize(2);
  saved.totalCharts = 2;
  saved.maxScore = 20;
  saved.finalScore = 20;
  saved.maxCombo = 10;
  saved.clearType = kClearTypeFullComboRank;
  for (std::size_t index = 0; index < saved.stages.size(); ++index) {
    auto &score = saved.stages[index].score;
    score.pGreat = 5;
    score.great = 0;
    score.good = 0;
    score.comboBreak = 0;
    score.maxCombo = static_cast<int>((index + 1) * 5);
    score.score = 10;
  }
  saved.resultFingerprint = result_persistence::modernResultFingerprint(saved);
  harness.replay = document(saved);
  auto consumer = harness.makeConsumer();
  std::atomic_bool cancelled = false;
  const auto loaded = consumer.load(harness.listed,
      {"selected/stage-0.bms", "selected/stage-1.bms"}, cancelled);
  expect(loaded.ready() && loaded.replayData && !loaded.replayData->staleResult &&
             loaded.replayData->clearType == kClearTypeMaxRank,
         "matching historical full course projects Max without stale drift");
  expect(loaded.context.verified && loaded.context.verified->result == saved &&
             saved.clearType == kClearTypeFullComboRank &&
             saved.resultFingerprint == result_persistence::modernResultFingerprint(saved),
         "course presentation promotion preserves authenticated historical facts");
}

void testEndingEmptyPoorPreservesCourseLamp() {
  for (const auto ruleset : {GameplayRuleset::Beatoraja, GameplayRuleset::LR2}) {
    for (const int keyMode : {5, 10, 9}) {
      ConsumerHarness harness;
      harness.perfectCourse = true;
      const bool broken = ruleset == GameplayRuleset::Beatoraja;
      harness.finalComboOverride = broken ? 0 : 10;
      auto &saved = harness.listed.result;
      saved.entryFacts.resize(2);
      saved.totalCharts = 2;
      saved.maxScore = saved.finalScore = 20;
      saved.maxCombo = 10;
      saved.clearType = broken ? kClearTypeHardClearRank : kClearTypeMaxRank;
      saved.provenance.ruleset = RulesetDescriptor::For(ruleset);
      for (std::size_t index = 0; index < saved.stages.size(); ++index) {
        auto &stage = saved.stages[index];
        stage.keyMode = keyMode;
        auto &score = stage.score;
        score.provenance.ruleset = saved.provenance.ruleset;
        score.pGreat = 5;
        score.great = score.good = score.comboBreak = 0;
        score.kPoor = index == 1 ? 1 : 0;
        score.maxCombo = static_cast<int>((index + 1) * 5);
        score.score = 10;
        score.clearType = index == 1 ? saved.clearType : kClearTypeMaxRank;
      }
      saved.resultFingerprint = result_persistence::modernResultFingerprint(saved);
      harness.replay = document(saved);
      auto consumer = harness.makeConsumer();
      std::atomic_bool cancelled = false;
      const auto loaded = consumer.load(harness.listed,
          {"selected/stage-0.bms", "selected/stage-1.bms"}, cancelled);
      expect(loaded.ready() && loaded.replayData && !loaded.replayData->staleResult &&
                 loaded.replayData->clearType == saved.clearType,
             "ending empty POOR preserves the course lamp without false stale drift");
    }
  }
}

void testCourseRetainsDefaultGaugeRequest() {
  ConsumerHarness harness;
  auto &saved = harness.listed.result;
  harness.resolvedProfile = GaugeProfile::CourseLR2;
  saved.gaugeProfile = GaugeProfile::CourseDefault;
  saved.constraintJson = "[]";
  saved.resultFingerprint = result_persistence::modernResultFingerprint(saved);
  harness.replay = document(saved);
  auto consumer = harness.makeConsumer();
  std::atomic_bool cancelled = false;
  const auto loaded = consumer.load(harness.listed,
      {"selected/stage-0.bms", "selected/stage-1.bms"}, cancelled);
  expect(loaded.ready() && loaded.replayData &&
             loaded.replayData->gaugeProfile == GaugeProfile::CourseDefault &&
             loaded.materializedStages.back().finalGaugeState.gaugeProfile ==
                 GaugeProfile::CourseLR2,
         "the last resolved stage cannot replace the default course request");
}

void testHistoricalCourseRetainsCurrentConstraintPolicy() {
  ConsumerHarness harness;
  harness.expectedJudgement = CourseJudgementConstraint::NoGood;
  harness.expectedCourseProfile = GaugeProfile::Course5Keys;
  harness.listed.result.constraintJson = R"(["no_good","gauge_5k"])";
  const RulesetDescriptor historical{"lr2", 3, "asobmashow-v1", "lr2-v1",
                                      "lr2-gauge-v1"};
  harness.listed.result.provenance.ruleset = historical;
  for (auto &stage : harness.listed.result.stages) {
    stage.score.provenance.ruleset = historical;
  }
  harness.listed.result.resultFingerprint =
      result_persistence::modernResultFingerprint(harness.listed.result);
  harness.replay = document(harness.listed.result);
  auto consumer = harness.makeConsumer();
  std::atomic_bool cancelled = false;
  const auto loaded = consumer.load(harness.listed,
      {"selected/stage-0.bms", "selected/stage-1.bms"}, cancelled);
  expect(loaded.ready() && loaded.replayData &&
             loaded.replayData->gaugeProfile == GaugeProfile::Course5Keys,
         "historical course profile is recovered from its recorded constraint");
}

void testVerifiedLaunchAdaptersSeparateWatchFromRetrySame() {
  const std::vector<std::filesystem::path> paths{
      "selected/stage-0.bms", "selected/stage-1.bms"};

  ConsumerHarness watchHarness;
  auto watchConsumer = watchHarness.makeConsumer();
  std::atomic_bool cancelled = false;
  auto watchLoaded =
      watchConsumer.load(watchHarness.listed, paths, cancelled);
  expect(watchLoaded.ready() &&
             watchLoaded.context.verified->result.stages[0].score.chartPath ==
                 watchHarness.listed.result.stages[0].score.chartPath,
         "resolving a moved chart preserves the authenticated result path");
  auto watch = makeCourseReplayLaunchSession(
      std::move(watchLoaded), CourseReplayLaunchMode::Watch, true, true);
  expect(watch && watch->courseReplayPlayback && watch->courseReplayData &&
             !watch->courseRetrySameData &&
             watch->entries.size() == 3 &&
             watch->entries[0].meta.PlayLength == 1'000'000 &&
             watch->entries[1].meta.PlayLength == 2'000'000 &&
             watch->entries[2].meta.TotalNotes == 5 &&
             watch->entries[2].meta.PlayLength == 3'000'000 &&
             watch->preparedCourseCharts.size() == 2 &&
             watch->replayTouchVisualizationEnabled == true &&
             watch->replayGhostRenderingEnabled == true,
         "Watch adapter retains verified playback and prepared charts");
  expect(watch && watch->entries[0].meta.BmsPath == paths[0] &&
             watch->entries[1].meta.BmsPath == paths[1] &&
             watch->courseReplayData->stages[1].replay.chartMeta.BmsPath == paths[1],
         "Watch reopens moved charts from their verified current paths");
  expect(watch && watch->modernCourseAttemptId == watchHarness.listed.result.attemptId &&
             watch->modernCoursePlayedAtUnixMillis == watchHarness.listed.result.playedAtUnixMillis,
         "Watch adapter retains the saved history boundary");

  ConsumerHarness retryHarness;
  auto retryConsumer = retryHarness.makeConsumer();
  cancelled = false;
  auto retryLoaded =
      retryConsumer.load(retryHarness.listed, paths, cancelled);
  const auto watched = retryLoaded.replayData;
  auto &recorded = watched->stages[0].replay;
  recorded.playOptionSeed = 721;
  recorded.randomValues = {1, 2};
  recorded.laneShufflePattern2P = std::vector<int>{4, 3, 2, 1};
  recorded.events.resize(8);
  recorded.audioUpdates.resize(8);
  recorded.touchSamples.resize(8);
  recorded.laneCoverEvents.resize(8);
  auto retry = makeCourseReplayLaunchSession(
      std::move(retryLoaded), CourseReplayLaunchMode::RetrySame);
  expect(retry && !retry->courseReplayPlayback && !retry->courseReplayData &&
             retry->courseRetrySameData &&
             retry->courseRetrySameStageSetup(0) != nullptr &&
             retry->preparedCourseCharts.size() == 2,
         "Retry Same adapter keeps validated setup without replay playback");
  const auto *setup = retry ? retry->courseRetrySameStageSetup(0) : nullptr;
  expect(setup && setup->playOptionSeed == recorded.playOptionSeed &&
             setup->randomValues == recorded.randomValues &&
             setup->laneShufflePattern2P == recorded.laneShufflePattern2P &&
             setup->events.capacity() == 0 && setup->audioUpdates.capacity() == 0 &&
             setup->touchSamples.capacity() == 0 && setup->laneCoverEvents.capacity() == 0,
         "Retry Same retains pattern settings without holding playback buffers");
  expect(recorded.events.size() == 8 && recorded.audioUpdates.size() == 8 &&
             recorded.touchSamples.size() == 8 && recorded.laneCoverEvents.size() == 8,
         "a shared Watch replay keeps its original payload");
  expect(retry && retry->entries[0].meta.BmsPath == paths[0] &&
             retry->entries[1].meta.BmsPath == paths[1],
         "Retry Same reopens moved charts from their verified current paths");
  expect(retry && retry->modernCourseAttemptId.empty() &&
             retry->modernCoursePlayedAtUnixMillis == 0,
         "Retry Same starts a new attempt without inheriting the watched history boundary");
}

#endif

} // namespace

int main() {
#if ASOBMASHOW_HAS_COURSE_REPLAY_CONSUMER
  testConsumerOwnsOneVerifiedCoursePipelineAndContinuation();
  testInPlacePreparationChecksCancellationAndIdentity();
  testReplayFailureStopsBeforeSetupAndProducesNoAdapter();
  testMaterializedCarriedStateDriftRejectsPlayback();
  testStageResultDriftProducesStaleCourseLaunchAdapters();
  testCompleteFullComboCourseRetainsDerivedClearRank();
  testEndingEmptyPoorPreservesCourseLamp();
  testCourseRetainsDefaultGaugeRequest();
  testHistoricalCourseRetainsCurrentConstraintPolicy();
  testVerifiedLaunchAdaptersSeparateWatchFromRetrySame();
#else
  expect(false, "CourseReplayConsumer contract is not implemented");
#endif
  if (failures != 0) {
    std::cerr << failures << " course replay consumer test(s) failed\n";
    return 1;
  }
  std::cout << "course replay consumer tests passed\n";
  return 0;
}
