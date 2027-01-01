#if __has_include("replay/CourseContinuation.h")
#include "CoursePlaySession.h"
#include "replay/CourseContinuation.h"
#define ASOBMASHOW_HAS_COURSE_CONTINUATION 1
#else
#define ASOBMASHOW_HAS_COURSE_CONTINUATION 0
#endif

#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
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

#if ASOBMASHOW_HAS_COURSE_CONTINUATION

GaugeStateSnapshot gauge(float current, GaugeType adopted) {
  GaugeStateSnapshot value;
  value.gaugeType = adopted;
  value.selectedGaugeType = GaugeType::Hard;
  value.gaugeAutoShiftLowerBound = GaugeType::Easy;
  value.gaugeProfile = GaugeProfile::Standard;
  value.gaugeAutoShift = GaugeAutoShiftMode::Continue;
  value.currentGauge = current;
  for (std::size_t index = 0; index < value.gaugeValues.size(); ++index) {
    value.gaugeValues[index] = current + static_cast<float>(index);
    value.gaugeSurvivalFailed[index] = index == 5;
  }
  value.gaugeValues[static_cast<std::size_t>(gaugeTypeIndex(adopted))] =
      current;
  return value;
}

bool sameGauge(const GaugeStateSnapshot &left,
               const GaugeStateSnapshot &right) {
  return left.gaugeType == right.gaugeType &&
         left.selectedGaugeType == right.selectedGaugeType &&
         left.gaugeAutoShiftLowerBound == right.gaugeAutoShiftLowerBound &&
         left.gaugeProfile == right.gaugeProfile &&
         left.gaugeAutoShift == right.gaugeAutoShift &&
         left.currentGauge == right.currentGauge &&
         left.gaugeValues == right.gaugeValues &&
         left.gaugeSurvivalFailed == right.gaugeSurvivalFailed;
}

replay::ReplaySetup setup(int keyMode, char shaDigit) {
  replay::ReplaySetup value;
  value.chart.md5 = std::string(32, shaDigit);
  value.chart.sha256 = std::string(64, shaDigit);
  value.chart.keyMode = keyMode;
  value.longNoteMode = 1;
  value.initialGaugeType = GaugeType::Hard;
  value.gaugeProfile = GaugeProfile::Standard;
  value.gaugeAutoShift = GaugeAutoShiftMode::Continue;
  value.gaugeAutoShiftLowerBound = GaugeType::Easy;
  return value;
}

replay::CourseContinuationState initialState(std::size_t totalStages = 2) {
  const replay::CourseContinuationStart start{
      .totalStages = totalStages,
      .initialGauge = gauge(75.0F, GaugeType::Hard),
      .constraints = {.beatorajaConstraintIds = {4, 9},
                      .longNoteMode = 1},
  };
  const auto outcome = replay::startCourseContinuation(start);
  expect(outcome.ready(), "valid course continuation start is accepted");
  return outcome.state.value_or(replay::CourseContinuationState{});
}

replay::CourseStageCompletion completion(std::size_t stageIndex,
                                         std::int64_t score,
                                         std::int64_t maximumScore,
                                         int combo, int maximumCombo,
                                         float currentGauge, int keyMode,
                                         char shaDigit,
                                         std::int64_t restMicros) {
  return {
      .stageIndex = stageIndex,
      .score = score,
      .maximumScore = maximumScore,
      .combo = combo,
      .maximumCombo = maximumCombo,
      .gauge = gauge(currentGauge, GaugeType::Hard),
      .adoptedGauge = GaugeType::Hard,
      .restMicrosAfterStage = restMicros,
      .setup = setup(keyMode, shaDigit),
  };
}

void testContiguousMixedSetupCourseCarriesEveryStateFact() {
  auto state = initialState();
  const auto first = replay::advanceCourseContinuation(
      state, completion(0, 120, 200, 4, 7, 68.0F, 7, 'a',
                        replay::kReplayLimits.maxCourseRestMicros));
  expect(first.advanced(), "first contiguous course stage advances");
  if (!first.state) {
    return;
  }
  expect(first.state->nextStageIndex == 1 && first.state->totalStages == 2,
         "stage index and total stage count advance exactly once");
  expect(first.state->score == 120 && first.state->maximumScore == 200,
         "course score and maximum score are accumulated");
  expect(first.state->combo == 4 && first.state->maximumCombo == 7,
         "ending combo and course maximum combo are carried");
  expect(sameGauge(first.state->gauge,
                   gauge(68.0F, GaugeType::Hard)) &&
             first.state->adoptedGauge == GaugeType::Hard,
         "all gauge values, failures, selection, and adoption are carried");
  expect(first.state->restMicrosAfterStage.size() == 1 &&
             first.state->restMicrosAfterStage.front() ==
                 replay::kReplayLimits.maxCourseRestMicros,
         "inclusive maximum course rest is retained");
  expect(first.state->stageSetups.size() == 1 &&
             first.state->stageSetups.front().has_value() &&
             first.state->stageSetups.front()->chart.keyMode == 7 &&
             first.state->constraints.beatorajaConstraintIds ==
                 std::vector<int>({4, 9}),
         "constraints and first-stage setup remain explicit");

  const auto second = replay::advanceCourseContinuation(
      *first.state, completion(1, 330, 400, 0, 9, 55.0F, 14, 'b', 0));
  expect(second.advanced() && second.state && second.state->complete(),
         "second contiguous stage completes the course");
  if (second.state) {
    expect(second.state->score == 450 &&
               second.state->maximumScore == 600 &&
               second.state->combo == 0 &&
               second.state->maximumCombo == 9,
           "second stage updates aggregate score and carried combo");
    expect(second.state->stageSetups.size() == 2 &&
               second.state->stageSetups[1].has_value() &&
               second.state->stageSetups[1]->chart.keyMode == 14,
           "mixed per-stage replay setup is preserved in order");
  }
}

void testResultContinuationAdvancesWithoutReplaySetup() {
  const auto initial = initialState();
  auto stage = completion(0, 120, 200, 4, 7, 68.0F, 7, 'a', 0);
  stage.setup.reset();

  const auto advanced = replay::advanceCourseContinuation(initial, stage);
  expect(advanced.advanced() && advanced.state,
         "result state advances when a key mode has no BRD setup");
  if (!advanced.state) {
    return;
  }
  expect(advanced.state->score == 120 &&
             advanced.state->maximumScore == 200 &&
             advanced.state->combo == 4 &&
             advanced.state->maximumCombo == 7 &&
             sameGauge(advanced.state->gauge,
                       gauge(68.0F, GaugeType::Hard)),
         "score, combo, and gauge facts remain independent from replay setup");
  expect(advanced.state->stageSetups.size() == 1 &&
             !advanced.state->stageSetups.front().has_value(),
         "the absent replay setup remains explicit in stage order");
}

void testAuthoredLongNoteModePreservesFirstAndLaterLiveCarry() {
  for (const int authoredMode : {2, 3}) {
    for (const std::size_t affectedStage : {std::size_t{0}, std::size_t{1}}) {
      for (const bool retainReplaySetup : {false, true}) {
        auto current = initialState(3);
        if (affectedStage == 1) {
          const auto previous = replay::advanceCourseContinuation(
              current, completion(0, 120, 200, 3, 5, 74.0F, 7, 'a', 0));
          expect(previous.advanced(), "preceding ordinary stage advances");
          if (!previous.state) {
            continue;
          }
          current = *previous.state;
        }
        auto stage = completion(affectedStage, 120, 200, 7, 9, 60.0F,
                                7, 'b', 0);
        stage.setup->longNoteMode = authoredMode;
        if (!retainReplaySetup) {
          stage.setup.reset();
        }
        const auto advanced = replay::advanceCourseContinuation(current, stage);
        expect(advanced.advanced() && advanced.state,
               "authored CN/HCN advances with selected LN, independently of replay availability");
        if (!advanced.state) {
          continue;
        }
        CoursePlaySession session;
        session.entries.resize(3);
        session.currentIndex = affectedStage + 1;
        session.longNoteMode = 1;
        session.adoptModernCourseContinuation(*advanced.state);
        const auto carried = session.courseCarriedGauge();
        expect(carried && sameGauge(*carried, stage.gauge) &&
                   carried->currentGauge == 60.0F &&
                   session.courseCarriedCombo() == 7,
               "the next stage receives exact completed live gauges and combo");
        expect(advanced.state->constraints.longNoteMode == 1 &&
                   advanced.state->stageSetups.back().has_value() == retainReplaySetup,
               "selected fallback and absent replay remain distinct from authored interpretation");
        if (retainReplaySetup) {
          expect(advanced.state->stageSetups.back()->longNoteMode == authoredMode,
                 "retained setup preserves authored effective mode");
        }
      }
    }
  }
}

void testAuthoredModeAllowanceRetainsSetupValidation() {
  const auto current = initialState();
  for (const int invalidMode : {-1, 4, 99}) {
    auto stage = completion(0, 120, 200, 7, 9, 60.0F, 7, 'b', 0);
    stage.setup->longNoteMode = invalidMode;
    const auto rejected = replay::advanceCourseContinuation(current, stage);
    expect(rejected.issue == replay::CourseContinuationIssue::Setup && !rejected.state,
           "unknown effective long-note modes cannot enter continuation");
  }
  for (int mismatch = 0; mismatch < 4; ++mismatch) {
    auto stage = completion(0, 120, 200, 7, 9, 60.0F, 7, 'b', 0);
    stage.setup->longNoteMode = 2;
    if (mismatch == 0) {
      stage.setup->initialGaugeType = GaugeType::Normal;
    } else if (mismatch == 1) {
      stage.setup->gaugeProfile = static_cast<GaugeProfile>(99);
    } else if (mismatch == 2) {
      stage.setup->gaugeAutoShift = GaugeAutoShiftMode::None;
    } else {
      stage.setup->gaugeAutoShiftLowerBound = GaugeType::Normal;
    }
    const auto rejected = replay::advanceCourseContinuation(current, stage);
    expect(rejected.issue == replay::CourseContinuationIssue::Setup && !rejected.state,
           "authored LN allowance does not relax gauge/profile/auto-shift agreement");
  }
}

void testDefaultCourseGaugeFollowsTheStageKeyMode() {
  auto state = initialState();
  state.constraints.beatorajaConstraintIds = {4};
  state.gauge.gaugeProfile = GaugeProfile::Course7Keys;
  auto stage = completion(0, 120, 200, 4, 7, 68.0F, 7, 'a', 0);
  stage.setup->ruleset = RulesetDescriptor::For(GameplayRuleset::Beatoraja);
  stage.gauge.gaugeProfile = stage.setup->gaugeProfile = GaugeProfile::Course7Keys;
  const auto first = replay::advanceCourseContinuation(state, stage);
  expect(first.ready(), "default course accepts resolved 7-key gauge");
  if (!first.state) return;
  for (const auto [keys, profile] : {
           std::pair{5, GaugeProfile::Course5Keys},
           std::pair{9, GaugeProfile::Course9Keys},
           std::pair{24, GaugeProfile::Course24Keys}}) {
    auto next = completion(1, 130, 200, 5, 8, 60.0F, keys, 'b', 0);
    next.setup->ruleset = stage.setup->ruleset;
    next.gauge.gaugeProfile = next.setup->gaugeProfile = profile;
    const auto result = replay::advanceCourseContinuation(*first.state, next);
    expect(result.ready() && sameGauge(result.state->gauge, next.gauge) &&
               result.state->stageSetups.front() == stage.setup &&
               result.state->stageSetups.back() == next.setup,
           "mixed-key defaults retain both resolved stage setups");
    auto fixed = *first.state;
    fixed.constraints.beatorajaConstraintIds.push_back(9);
    expect(!replay::advanceCourseContinuation(fixed, next).ready(),
           "explicit 7-key constraint cannot follow a different default");
    next.gauge.gaugeProfile = GaugeProfile::Course7Keys;
    expect(!replay::advanceCourseContinuation(*first.state, next).ready(),
           "resolved setup must match the completed gauge");
  }
}

void testInvalidTransitionsLeaveThePriorStateUntouched() {
  const auto state = initialState();

  auto outOfOrder = completion(1, 1, 2, 0, 0, 70.0F, 7, 'a', 0);
  const auto order = replay::advanceCourseContinuation(state, outOfOrder);
  expect(order.issue == replay::CourseContinuationIssue::StageOrder &&
             !order.state,
         "an out-of-order stage is rejected instead of inserted");

  auto excessiveRest = completion(
      0, 1, 2, 0, 0, 70.0F, 7, 'a',
      replay::kReplayLimits.maxCourseRestMicros + 1);
  const auto rest = replay::advanceCourseContinuation(state, excessiveRest);
  expect(rest.issue == replay::CourseContinuationIssue::Rest && !rest.state,
         "rest above the shared limit is rejected instead of clamped");

  auto invalidGauge = completion(0, 1, 2, 0, 0, 70.0F, 7, 'a', 0);
  invalidGauge.gauge.gaugeValues[0] =
      std::numeric_limits<float>::quiet_NaN();
  const auto gauges = replay::advanceCourseContinuation(state, invalidGauge);
  expect(gauges.issue == replay::CourseContinuationIssue::Gauge &&
             !gauges.state,
         "a malformed per-gauge value rejects the transition");
}

void testContinuationTrustsStructurallyValidatedStageSetup() {
  const auto state = initialState(1);
  auto stage = completion(0, 1, 2, 0, 0, 70.0F, 7, 'a', 0);
  stage.setup->chart = {};
  const auto advanced = replay::advanceCourseContinuation(state, stage);
  expect(advanced.advanced() && advanced.state,
         "continuation compares carried setup without repeating codec checks");
}

void testScoreOverflowAndCompletedCourseCannotAdvance() {
  auto state = initialState();
  state.score = std::numeric_limits<std::int64_t>::max() - 2;
  state.maximumScore = std::numeric_limits<std::int64_t>::max() - 2;
  const auto overflow = replay::advanceCourseContinuation(
      state, completion(0, 3, 3, 0, 0, 70.0F, 7, 'a', 0));
  expect(overflow.issue == replay::CourseContinuationIssue::Overflow &&
             !overflow.state,
         "aggregate score arithmetic fails closed on overflow");

  state = initialState(1);
  const auto completed = replay::advanceCourseContinuation(
      state, completion(0, 1, 2, 0, 0, 70.0F, 7, 'a', 0));
  expect(completed.advanced() && completed.state && completed.state->complete(),
         "one-stage course reaches complete state");
  if (completed.state) {
    const auto extra = replay::advanceCourseContinuation(
        *completed.state, completion(1, 1, 2, 0, 0, 70.0F, 7, 'b', 0));
    expect(extra.issue == replay::CourseContinuationIssue::Complete &&
               !extra.state,
           "a completed course cannot accept another stage");
  }
}

void testCompletedStageRestUsesTheSameValidatedStateTransition() {
  const auto initial = initialState();
  const auto first = replay::advanceCourseContinuation(
      initial, completion(0, 12, 20, 3, 4, 68.0F, 7, 'a', 0));
  expect(first.advanced() && first.state,
         "a live stage may advance before its result-screen rest is known");
  if (!first.state) {
    return;
  }

  const auto updated = replay::recordCourseContinuationRest(
      *first.state, 0, replay::kReplayLimits.maxCourseRestMicros);
  expect(updated.advanced() && updated.state &&
             updated.state->restMicrosAfterStage ==
                 std::vector<std::int64_t>{
                     replay::kReplayLimits.maxCourseRestMicros} &&
             updated.state->score == first.state->score &&
             sameGauge(updated.state->gauge, first.state->gauge),
         "exact bounded rest replaces only the completed stage rest fact");

  const auto wrongStage = replay::recordCourseContinuationRest(
      *first.state, 1, 1);
  expect(wrongStage.issue == replay::CourseContinuationIssue::StageOrder &&
             !wrongStage.state,
         "rest cannot be attached to an uncompleted stage");

  const auto excessive = replay::recordCourseContinuationRest(
      *first.state, 0, replay::kReplayLimits.maxCourseRestMicros + 1);
  expect(excessive.issue == replay::CourseContinuationIssue::Rest &&
             !excessive.state,
         "live rest uses the same upper bound and is never clamped");
}

void testOverlongLiveRestDropsOnlyReplayAttachment() {
  const auto initial = initialState();
  const auto first = replay::advanceCourseContinuation(
      initial, completion(0, 12, 20, 3, 4, 68.0F, 7, 'a', 0));
  expect(first.advanced() && first.state,
         "a live stage advances before an overlong result-screen rest");
  if (!first.state) {
    return;
  }

  CoursePlaySession session;
  session.currentIndex = 0;
  session.modernCourseReplayStages.resize(1);
  session.modernCourseReplayStages.front().playback.emplace();
  session.adoptModernCourseContinuation(*first.state);

  const auto carriedGauge = session.carriedGauge;
  const int carriedCombo = session.carriedCombo;
  const bool recorded = session.recordRestMicrosAfterCurrentStage(
      replay::kReplayLimits.maxCourseRestMicros + 1);

  expect(!recorded,
         "rest beyond the BRD limit rejects only the replay attachment");
  expect(!session.modernCourseReplayStages.front().playback.has_value(),
         "the invalid BRD stage playback is discarded");
  expect(session.modernCourseContinuation.has_value(),
         "live course continuation survives invalid replay rest metadata");
  expect(session.carriedGauge.has_value() && carriedGauge.has_value() &&
             sameGauge(*session.carriedGauge, *carriedGauge) &&
             session.carriedCombo == carriedCombo,
         "live gauge and combo state remain available for the next stage");
}

void testResultSkinUsesCurrentOrLastCompletedStageProvenance() {
  CoursePlaySession session;
  session.entries.resize(3);
  session.completedResults.emplace_back(bms_parser::ChartMeta{},
                                        RhythmState(nullptr, false));
  session.completedResults.emplace_back(bms_parser::ChartMeta{},
                                        RhythmState(nullptr, false));

  ScoreProvenance first = ScoreProvenance::Legacy();
  first.player1.option = "RANDOM";
  first.player1.seed = 123;
  ScoreProvenance last = ScoreProvenance::Legacy();
  last.player1.option = "S-RANDOM";
  last.player1.seed = 456;
  session.recordStageProvenance(0, first);
  session.recordStageProvenance(1, last);

  session.currentIndex = 2;
  const ScoreProvenance *recovered =
      session.currentOrLastCompletedStageProvenance();
  expect(recovered != nullptr && recovered->player1.option == "S-RANDOM" &&
             recovered->player1.seed == 456,
         "course final results recover the last completed stage setup");

  session.currentIndex = 0;
  recovered = session.currentOrLastCompletedStageProvenance();
  expect(recovered != nullptr && recovered->player1.option == "RANDOM" &&
             recovered->player1.seed == 123,
         "course results prefer the current completed stage setup");
}

#endif

} // namespace

int main() {
#if ASOBMASHOW_HAS_COURSE_CONTINUATION
  testContiguousMixedSetupCourseCarriesEveryStateFact();
  testResultContinuationAdvancesWithoutReplaySetup();
  testAuthoredLongNoteModePreservesFirstAndLaterLiveCarry();
  testAuthoredModeAllowanceRetainsSetupValidation();
  testDefaultCourseGaugeFollowsTheStageKeyMode();
  testInvalidTransitionsLeaveThePriorStateUntouched();
  testContinuationTrustsStructurallyValidatedStageSetup();
  testScoreOverflowAndCompletedCourseCannotAdvance();
  testCompletedStageRestUsesTheSameValidatedStateTransition();
  testOverlongLiveRestDropsOnlyReplayAttachment();
  testResultSkinUsesCurrentOrLastCompletedStageProvenance();
#else
  expect(false, "CourseContinuation contract is not implemented");
#endif
  if (failures != 0) {
    std::cerr << failures << " course continuation test(s) failed\n";
    return 1;
  }
  std::cout << "course continuation tests passed\n";
  return 0;
}
