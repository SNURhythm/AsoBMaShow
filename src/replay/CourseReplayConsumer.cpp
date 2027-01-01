#include "CourseReplayConsumer.h"

#include "../CourseConstraintUtils.h"
#include "../CoursePlaySession.h"
#include "../ResultClearLamp.h"

#include <algorithm>
#include <numeric>
#include <utility>

namespace replay {
namespace {

CourseReplayConsumerOutcome failure(
    CourseReplayConsumerState state, std::string diagnostic,
    CourseReplayContextOutcome context = {}) {
  return {.state = state,
          .context = std::move(context),
          .diagnostic = std::move(diagnostic)};
}

result_persistence::ModernChartResult chartResultForStage(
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
  result.resultFingerprint =
      result_persistence::modernResultFingerprint(result);
  return result;
}

result_persistence::ModernCourseStageResult stageResultForChart(
    int stageIndex,
    const result_persistence::ModernChartResult &chartResult) {
  return {
      .stageIndex = stageIndex,
      .score = chartResult.score,
      .keyMode = chartResult.keyMode,
      .adoptedGaugeType = chartResult.adoptedGaugeType,
      .adoptedGaugeHistory = chartResult.adoptedGaugeHistory,
      .judgementTiming = chartResult.judgementTiming,
  };
}

bool finalGaugeAgrees(
    const ReplayPlaybackMaterializationOutcome &materialized) noexcept {
  return materialized.judgedResult && materialized.finalGaugeState &&
         materialized.finalGaugeState->gaugeType ==
             materialized.judgedResult->adoptedGaugeType &&
         materialized.finalGaugeState->currentGauge ==
             materialized.judgedResult->score.finalGauge;
}

std::int64_t completedPrefixMaximumScore(
    const result_persistence::ModernCourseResult &result) noexcept {
  std::int64_t value = 0;
  for (const auto &stage : result.stages) {
    value += stage.score.maxScore;
  }
  return value;
}

std::optional<result_persistence::ModernCourseResult>
rebuildJudgedCourseResult(
    const result_persistence::ModernCourseResult &saved,
    std::vector<result_persistence::ModernCourseStageResult> stages,
    int endingCombo,
    std::string &diagnostic) {
  const bool completeCourse = stages.size() == saved.entryFacts.size();
  const auto totalNotes = std::accumulate(
      saved.entryFacts.begin(), saved.entryFacts.end(), std::int64_t{0},
      [](std::int64_t sum, const auto &entry) { return sum + entry.totalNotes; });
  const bool fullCombo = completeCourse && totalNotes > 0 &&
      stages.back().score.maxCombo >= totalNotes &&
      // Beatoraja empty POOR can reset the surviving course combo without
      // changing the maximum or the BAD/MISS combo-break counters.
      (saved.provenance.ruleset.id != "beatoraja" || endingCombo >= totalNotes) &&
      std::all_of(stages.begin(), stages.end(), [](const auto &stage) {
        return stage.score.comboBreak == 0;
      });
  // A stage achievement is not the course's gauge result.
  const auto &last = stages.back();
  const int baseRank = last.score.clearType >= kClearTypeFullComboRank
      ? clearTypeToRank(clearTypeForGauge(last.adoptedGaugeType,
            last.score.finalGauge, false, saved.gaugeProfile))
      : last.score.clearType;
  const int clearType = completeCourse
      ? clear_policy::fullComboRankForPlayback(baseRank, fullCombo, saved.provenance.playback)
      : kClearTypeFailedRank;
  result_persistence::ModernCourseResultCapture capture{
      .attemptId = saved.attemptId,
      .courseKey = saved.courseKey,
      .legacyCourseId = saved.legacyCourseId,
      .courseName = saved.courseName,
      .courseGroupName = saved.courseGroupName,
      .constraintJson = saved.constraintJson,
      .requestedPlayOption = saved.requestedPlayOption,
      .assistOption = saved.assistOption,
      .initialGaugeType = saved.initialGaugeType,
      .gaugeProfile = saved.gaugeProfile,
      .gaugeAutoShift = saved.gaugeAutoShift,
      .gaugeAutoShiftLowerBound = saved.gaugeAutoShiftLowerBound,
      .longNoteMode = saved.longNoteMode,
      .clearType = clearType,
      .stages = std::move(stages),
      .entryFacts = saved.entryFacts,
      .playedAtUnixMillis = saved.playedAtUnixMillis,
  };
  auto judged =
      result_persistence::captureModernCourseResult(capture, diagnostic);
  if (judged) {
    const int effective = result_clear_lamp::effectiveRank(*judged);
    judged->clearType = effective == result_clear_lamp::effectiveRank(saved)
        ? saved.clearType : effective;
    judged->resultFingerprint = result_persistence::modernResultFingerprint(*judged);
    judged->resultId = saved.resultId;
  }
  return judged;
}

std::shared_ptr<CourseReplayData> makeCompatibilityCourse(
    const VerifiedCourseReplay &verified,
    std::vector<CourseReplayStageData> stages) {
  const auto &result = verified.result;
  std::vector<CourseReplayEntryFacts> entryFacts;
  entryFacts.reserve(result.entryFacts.size());
  for (const auto &entry : result.entryFacts) {
    entryFacts.push_back({.totalNotes = entry.totalNotes,
                          .playLengthMicros = entry.playLengthMicros});
  }
  return std::make_shared<CourseReplayData>(CourseReplayData{
      // This is a memory-only adapter, not a legacy replay row identifier.
      .id = 0,
      .courseId = result.legacyCourseId,
      .courseKey = result.courseKey,
      .courseName = result.courseName,
      .courseGroupName = result.courseGroupName,
      .constraintJson = result.constraintJson,
      .requestedPlayOption = result.requestedPlayOption,
      .assistOption = result.assistOption,
      .initialGaugeType = result.initialGaugeType,
      .gaugeProfile = result.gaugeProfile,
      .gaugeAutoShift = result.gaugeAutoShift,
      .gaugeAutoShiftLowerBound = result.gaugeAutoShiftLowerBound,
      .longNoteMode = result.longNoteMode,
      .finalScore = result.finalScore,
      .maxCombo = result.maxCombo,
      .finalGauge = result.finalGauge,
      .clearType = result.clearType,
      .completedCharts = result.completedCharts,
      .totalCharts = result.totalCharts,
      .stages = std::move(stages),
      .entryFacts = std::move(entryFacts),
      .provenance = result.provenance,
  });
}

ReplayData retryStageSetup(const ReplayData &stage) {
  // Copy only preparation and play-start inputs. The watched replay may also
  // be held by a result screen, so its buffers cannot be moved or cleared.
  return {.consumerIdentityCompatible = stage.consumerIdentityCompatible,
          .playbackRuleset = stage.playbackRuleset,
          .playbackPolicy = stage.playbackPolicy,
          .playbackGaugeProfile = stage.playbackGaugeProfile,
          .chartMeta = stage.chartMeta,
          .randomSeed = stage.randomSeed,
          .randomPrng = stage.randomPrng,
          .randomValues = stage.randomValues,
          .playOption = stage.playOption,
          .playOptionSeed = stage.playOptionSeed,
          .playOption2 = stage.playOption2,
          .playOption2Seed = stage.playOption2Seed,
          .laneShufflePattern1P = stage.laneShufflePattern1P,
          .laneShufflePattern2P = stage.laneShufflePattern2P,
          .assistOption = stage.assistOption,
          .initialGaugeType = stage.initialGaugeType,
          .gaugeAutoShift = stage.gaugeAutoShift,
          .gaugeAutoShiftLowerBound = stage.gaugeAutoShiftLowerBound,
          .initialLaneCoverPercent = stage.initialLaneCoverPercent,
          .initialLaneCoverEnabled = stage.initialLaneCoverEnabled,
          .hasInitialLaneCoverState = stage.hasInitialLaneCoverState,
          .initialCoverState = stage.initialCoverState,
          .provenance = stage.provenance};
}

} // namespace

std::shared_ptr<CoursePlaySession> makeCourseReplayLaunchSession(
    CourseReplayConsumerOutcome outcome, CourseReplayLaunchMode mode,
    bool renderTouchPoints, bool renderGhosts) {
  if (!outcome.ready() || outcome.charts.size() !=
                              outcome.replayData->stages.size()) {
    return nullptr;
  }

  auto replayData = std::move(outcome.replayData);
  auto session = std::make_shared<CoursePlaySession>();
  session->courseId = replayData->courseId;
  session->courseKey = replayData->courseKey;
  session->courseName = replayData->courseName;
  session->courseGroupName = replayData->courseGroupName;
  session->constraintJson = replayData->constraintJson;
  const auto &savedResult = outcome.context.verified->result;
  session->entries.resize(std::max(replayData->entryFacts.size(),
                                   replayData->stages.size()));
  for (std::size_t index = 0; index < replayData->stages.size(); ++index) {
    session->entries[index].meta = replayData->stages[index].replay.chartMeta;
  }
  for (std::size_t index = 0; index < replayData->entryFacts.size(); ++index) {
    session->entries[index].meta.TotalNotes =
        replayData->entryFacts[index].totalNotes;
    session->entries[index].meta.PlayLength =
        replayData->entryFacts[index].playLengthMicros;
  }
  session->snapshotRulesetFromReplay(replayData->stages.front().replay);
  const CourseConstraintSettings constraintSettings =
      courseConstraintSettingsFromJson(replayData->constraintJson);
  session->gaugeType = replayData->initialGaugeType;
  session->gaugeProfile = replayData->gaugeProfile;
  session->gaugeAutoShift = replayData->gaugeAutoShift;
  session->gaugeAutoShiftLowerBound =
      replayData->gaugeAutoShiftLowerBound;
  session->longNoteMode = replayData->longNoteMode;
  session->constraints = constraintSettings.rules;
  session->requestedPlayOption = replayData->requestedPlayOption;
  session->requestedPlayOption2 = savedResult.provenance.player2.option;
  session->doublePlayFlip = savedResult.provenance.doublePlayFlip;
  session->assistOption = replayData->assistOption;
  session->autoKeySound = false;
  session->preparedCourseCharts = std::move(outcome.charts);
  session->replayTouchVisualizationEnabled = renderTouchPoints;
  session->replayGhostRenderingEnabled = renderGhosts;
  if (mode == CourseReplayLaunchMode::Watch) {
    session->courseReplayPlayback = true;
    session->modernCourseAttemptId = savedResult.attemptId;
    session->modernCoursePlayedAtUnixMillis = savedResult.playedAtUnixMillis;
    session->courseReplayData = std::move(replayData);
  } else {
    session->courseReplayPlayback = false;
    session->courseRetrySameData = std::make_shared<CourseReplayData>();
    auto &setups = session->courseRetrySameData->stages;
    setups.reserve(replayData->stages.size());
    for (const auto &stage : replayData->stages) {
      setups.push_back({.replay = retryStageSetup(stage.replay)});
    }
  }
  return session;
}

CourseReplayConsumer::CourseReplayConsumer(
    CourseReplayConsumerDependencies dependencies)
    : dependencies_(std::move(dependencies)) {}

CourseReplayConsumerOutcome CourseReplayConsumer::load(
    const ModernCourseResultRecord &listedRecord,
    const std::vector<std::filesystem::path> &completedChartPaths,
    std::atomic_bool &cancelled) const noexcept {
  try {
    std::string diagnostic;
    const auto &listedResult = listedRecord.result;
    if (cancelled.load() || !dependencies_.parseBaseChart ||
        !dependencies_.loadContext || !dependencies_.prepareChart ||
        !dependencies_.materializeStage ||
        !result_persistence::validateModernCourseResult(listedResult,
                                                        diagnostic) ||
        completedChartPaths.size() != listedResult.stages.size() ||
        completedChartPaths.empty()) {
      return failure(CourseReplayConsumerState::InvalidRequest,
                     diagnostic.empty()
                         ? "Course replay consumer request is incomplete."
                         : std::move(diagnostic));
    }

    std::vector<std::unique_ptr<bms_parser::Chart>> parsedCharts;
    ParsedCourseReplayFacts parsedFacts;
    parsedCharts.reserve(completedChartPaths.size());
    parsedFacts.stages.reserve(completedChartPaths.size());
    for (std::size_t index = 0; index < completedChartPaths.size(); ++index) {
      if (completedChartPaths[index].empty()) {
        return failure(CourseReplayConsumerState::InvalidRequest,
                       "A selected course chart path is empty.");
      }
      const auto &savedStage = listedResult.stages[index];
      const ReplayChartIdentity savedIdentity{
          .md5 = savedStage.score.chartMd5,
          .sha256 = savedStage.score.chartSha256,
          .keyMode = savedStage.keyMode,
      };
      auto chart = dependencies_.parseBaseChart(
          completedChartPaths[index], savedIdentity,
          savedStage.score.provenance, cancelled, diagnostic);
      if (!chart || cancelled.load()) {
        return failure(CourseReplayConsumerState::ChartUnavailable,
                       diagnostic.empty()
                           ? "A selected course chart could not be parsed."
                           : std::move(diagnostic));
      }
      const auto expectedLongNoteMode =
          result_persistence::replaySetupLongNoteMode(
              listedResult.stages[index].score);
      if (!expectedLongNoteMode) {
        return failure(CourseReplayConsumerState::InvalidRequest,
                       "A saved course stage has no unique replay setup.");
      }
      parsedFacts.stages.push_back(makeParsedCourseReplayStageFacts(
          chart->Meta, *expectedLongNoteMode,
          chartContainsUndefinedLongNote(*chart)));
      parsedCharts.push_back(std::move(chart));
    }

    auto context = dependencies_.loadContext(listedResult.attemptId,
                                             parsedFacts);
    if (!context.replayAvailable() || !context.verified) {
      return failure(CourseReplayConsumerState::ReplayUnavailable,
                     context.diagnostic.empty() ? "Course replay is unavailable."
                                                : context.diagnostic,
                     std::move(context));
    }
    if (context.verified->result != listedResult) {
      return failure(CourseReplayConsumerState::StaleResult,
                     "The selected course result changed while loading.",
                     std::move(context));
    }

    const VerifiedCourseReplay &verified = *context.verified;
    if (verified.document.playback.stages.size() != parsedCharts.size() ||
        verified.document.timeBounds.size() != parsedCharts.size() ||
        verified.stageSources.size() != parsedCharts.size()) {
      return failure(CourseReplayConsumerState::ReplayUnavailable,
                     "Verified course replay has an inconsistent stage shape.",
                     std::move(context));
    }

    std::vector<CourseReplayStageData> compatibilityStages;
    std::vector<CourseReplayMaterializedStage> materializedStages;
    std::vector<result_persistence::ModernCourseStageResult> judgedStages;
    compatibilityStages.reserve(parsedCharts.size());
    materializedStages.reserve(parsedCharts.size());
    judgedStages.reserve(parsedCharts.size());
    std::optional<CourseContinuationState> continuation;
    ReplayPlaybackCarryState carry;
    const auto constraintSettings =
        courseConstraintSettingsFromJson(verified.result.constraintJson);
    carry.courseJudgement = constraintSettings.rules.judgement;
    bool staleResult = false;

    for (std::size_t index = 0; index < parsedCharts.size(); ++index) {
      const auto &savedStage = verified.result.stages[index];
      const auto &stagePlayback = verified.document.playback.stages[index];
      const auto expectedLongNoteMode =
          result_persistence::replaySetupLongNoteMode(savedStage.score);
      if (!expectedLongNoteMode) {
        return failure(CourseReplayConsumerState::InvalidRequest,
                       "A saved course stage has no unique replay setup.",
                       std::move(context));
      }
      // The context has verified the saved branch and BRD setup. Apply it
      // to the exact chart that supplied the identity and undefined-LN facts.
      auto &prepared = parsedCharts[index];
      if (cancelled.load() ||
          !dependencies_.prepareChart(*prepared, stagePlayback.setup,
                                      savedStage.score.provenance, cancelled,
                                      diagnostic) ||
          cancelled.load()) {
        return failure(CourseReplayConsumerState::SetupUnavailable,
                       diagnostic.empty()
                           ? "A course replay stage setup could not be reproduced."
                           : std::move(diagnostic),
                       std::move(context));
      }

      const auto preparedFacts = makeParsedCourseReplayStageFacts(
          prepared->Meta, *expectedLongNoteMode,
          stagePlayback.setup.hasUndefinedLongNotes);
      const ReplayChartIdentity savedIdentity{
          .md5 = savedStage.score.chartMd5,
          .sha256 = savedStage.score.chartSha256,
          .keyMode = savedStage.keyMode,
      };
      if (compareReplayChartIdentity(preparedFacts.chart, savedIdentity) !=
              ReplayChartMatch::Match ||
          preparedFacts.longNoteMode != *expectedLongNoteMode) {
        return failure(CourseReplayConsumerState::PreparedStageMismatch,
                       "A prepared course stage differs from its saved result.",
                       std::move(context));
      }

      const ReplayChartDocument stageDocument{
          .playback = stagePlayback,
          .timeBounds = verified.document.timeBounds[index],
      };
      const auto savedChartResult =
          chartResultForStage(verified.result, index);
      carry.courseGaugeProfile = isObsoleteRulesetDescriptor(stagePlayback.setup.ruleset)
                                     ? std::optional(constraintSettings.gaugeProfile)
                                     : std::nullopt;
      auto materialized = dependencies_.materializeStage(
          stageDocument, savedChartResult, *prepared, carry);
      if (!materialized.playable() || !materialized.consumerIdentityCompatible ||
          !materialized.judgedResult ||
          !materialized.initialGaugeState || !materialized.finalGaugeState) {
        return failure(CourseReplayConsumerState::MaterializationFailed,
                       materialized.diagnostic.empty()
                           ? "Course replay stage could not produce playback data."
                           : std::move(materialized.diagnostic),
                       std::move(context));
      }
      const bool stageStale = !materialized.matched();
      staleResult = staleResult || stageStale;
      materialized.replayData->staleResult = stageStale;
      if (!finalGaugeAgrees(materialized)) {
        return failure(CourseReplayConsumerState::ResultMismatch,
                       "Course replay stage gauge differs from its judged result.",
                       std::move(context));
      }

      if (!continuation) {
        const auto started = startCourseContinuation(
            {.totalStages = verified.result.stages.size(),
             .initialGauge = *materialized.initialGaugeState,
             .constraints = {
                 .beatorajaConstraintIds =
                     beatorajaCourseConstraintIdsFromJson(
                         verified.result.constraintJson),
                 .longNoteMode = verified.result.longNoteMode,
             }});
        if (!started.ready()) {
          return failure(CourseReplayConsumerState::ContinuationFailed,
                         "Course replay continuation could not start.",
                         std::move(context));
        }
        continuation = *started.state;
      }

      auto playbackSetup = stagePlayback.setup;
      playbackSetup.gaugeProfile = materialized.initialGaugeState->gaugeProfile;
      const auto advanced = advanceCourseContinuation(
          *continuation,
          {.stageIndex = index,
           .score = materialized.judgedResult->score.score,
           .maximumScore = materialized.judgedResult->score.maxScore,
           .combo = materialized.endingCombo,
           .maximumCombo = materialized.judgedResult->score.maxCombo,
           .gauge = *materialized.finalGaugeState,
           .adoptedGauge = materialized.judgedResult->adoptedGaugeType,
           .restMicrosAfterStage =
               verified.document.playback.restMicrosAfterStage[index],
           .setup = playbackSetup});
      if (!advanced.advanced()) {
        return failure(CourseReplayConsumerState::ContinuationFailed,
                       "Course replay carried state is inconsistent.",
                       std::move(context));
      }
      continuation = *advanced.state;
      carry.gauge = continuation->gauge;
      carry.combo = continuation->combo;
      carry.maximumCombo = continuation->maximumCombo;
      judgedStages.push_back(stageResultForChart(
          static_cast<int>(index), *materialized.judgedResult));
      materializedStages.push_back(
          {.initialGaugeState = *materialized.initialGaugeState,
           .finalGaugeState = *materialized.finalGaugeState,
           .judgedResult = *materialized.judgedResult,
           .endingCombo = materialized.endingCombo});
      // Reopening a prepared chart must follow the verified selection.
      // The original path remains part of the authenticated result.
      materialized.replayData->chartMeta.BmsPath = completedChartPaths[index];
      compatibilityStages.push_back(
          {.replay = std::move(*materialized.replayData),
           .restMicrosAfterStage =
               verified.document.playback.restMicrosAfterStage[index]});
    }

    if (!continuation || !continuation->complete()) {
      return failure(CourseReplayConsumerState::ContinuationFailed,
                     "Course replay continuation did not complete.",
                     std::move(context));
    }
    if (continuation->score != verified.result.finalScore ||
        continuation->maximumScore !=
            completedPrefixMaximumScore(verified.result) ||
        continuation->maximumCombo != verified.result.maxCombo ||
        continuation->gauge.currentGauge != verified.result.finalGauge) {
      staleResult = true;
    }

    auto judgedCourse = rebuildJudgedCourseResult(
        verified.result, std::move(judgedStages), continuation->combo, diagnostic);
    if (!judgedCourse) {
      return failure(CourseReplayConsumerState::MaterializationFailed,
                     diagnostic.empty()
                         ? "Materialized course result could not be rebuilt."
                         : std::move(diagnostic),
                     std::move(context));
    }
    const auto courseAgreement =
        result_persistence::compareModernCourseResultFacts(
            verified.result, *judgedCourse);
    if (!courseAgreement.agrees()) {
      staleResult = true;
    }

    auto replayData =
        makeCompatibilityCourse(verified, std::move(compatibilityStages));
    replayData->staleResult = staleResult;
    if (verified.result.gaugeProfile != GaugeProfile::CourseDefault) {
      replayData->gaugeProfile = continuation->gauge.gaugeProfile;
    }
    replayData->finalScore = judgedCourse->finalScore;
    replayData->maxCombo = judgedCourse->maxCombo;
    replayData->finalGauge = judgedCourse->finalGauge;
    replayData->clearType = result_clear_lamp::effectiveRank(*judgedCourse);
    return {.state = CourseReplayConsumerState::Ready,
            .context = std::move(context),
            .charts = std::move(parsedCharts),
            .materializedStages = std::move(materializedStages),
            .replayData = std::move(replayData),
            .continuation = std::move(continuation),
            .diagnostic = staleResult ? "Saved course result differs from replay judging."
                                      : std::string{}};
  } catch (...) {
    return failure(CourseReplayConsumerState::MaterializationFailed,
                   "Course replay preparation failed.");
  }
}

} // namespace replay
