#include "../rendering/ResponsiveUi.h"
#include "../rendering/ResultGaugeGraphDrawing.h"
#include "../view/ProgressMotionView.h"
#include "../view/KomboFlameView.h"
#include "../view/GoalAchievementView.h"
#include "../goals/FolderGoalPresentation.h"
#include "../goals/GoalPacemaker.h"
#include "../LongNoteModeUtils.h"
#include "../view/AssignmentProgressView.h"
#include "../view/ActionButtonStyle.h"
#include "../i18n/Localization.h"
#include "ResultScene.h"
#include "ResultPlayMode.h"
#include "DecideSkin.h"
#include "../ir/IrSkinProvider.h"
#include "../BeatorajaScoreMetrics.h"
#include "../CourseConstraintUtils.h"
#include "../ArchiveFile.h"
#include "../CourseIdentity.h"
#include "../CoursePlaySession.h"
#include "../PlayOptionUtils.h"
#include "../ReplayClearMarkUtils.h"
#include "../ReplayResultStateBuilder.h"
#include "../repositories/ReplayRepository.h"
#include "../replay/CourseReplayConsumer.h"
#include "../replay/ReplayOption.h"
#include "../ResultBadPoints.h"
#include "../ResultImageExporter.h"
#include "../ResultShareText.h"
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
#include "../iOSNatives.hpp"
#endif
#include "../ResultContracts.h"
#include "../ResultPresentationUtils.h"
#include "../ScoreHistoryTime.h"
#include "../ResultReplayLanePattern.h"
#include "../repositories/ScoreRepository.h"
#include "../path.h"
#include "../practice/PracticeLaunchRequest.h"
#include "../practice/PracticeResultModel.h"
#include "../view/BlockingOverlayView.h"
#include "../view/Button.h"
#include "../view/ClearLampColors.h"
#include "../view/IconText.h"
#include "../view/OverlayPortal.h"
#include "../view/TextView.h"
#include "../view/ScrollView.h"
#include "../rendering/UiSafeArea.h"
#include "../view/AppTheme.h"
#include "play/GamePlayScene.h"
#include "play/Pacemaker.h"
#include "ChartViewerScene.h"
#include "PracticeAnalyticsPresentation.h"
#include "PracticeAnalyticsView.h"
#include "RemoteResultRecallController.h"
#include "ResultGaugeHistory.h"
#include "ResultSkinApplicationOverlays.h"
#include "ResultSkinLayering.h"
#include "ResultPhotoExportPresentation.h"
#include "ResultSkinFailurePresentation.h"
#include "ResultTouchControls.h"

#include <cmath>
#include <iomanip>
#include <sstream>
#include <vector>

#include "../rendering/Color.h"
#include "../rendering/SimpleBatchRenderer.h"
#include "../rendering/common.h"
#include "bgfx/bgfx.h"
#include "../skin/DefaultSkin.h"
#include "../skin/ResultSkinConfiguration.h"
#include "../skin/SkinTypes.h"
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
#include "../skin/GameplaySkinLifecycle.h"
#include "../skin/beatoraja/BgfxSkinTextureDevice.h"
#include "../skin/beatoraja/LuaSkinApplicationAudioBackend.h"
#include "../skin/beatoraja/ResultSkinSession.h"
#include "../skin/beatoraja/LuaSkinCurlHttpTransport.h"
#include "../PlatformOpen.h"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>

namespace {
long long nowMicros() {
  return std::chrono::duration_cast<std::chrono::microseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

std::int64_t nowUnixMillis() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

std::string_view persistenceAttemptId(const ResultCourseOptions &course,
                                      const ResultPersistenceOptions &save) {
  if (course.mode == ResultCourseMode::CourseResult && course.session) {
    if (course.session->modernCourseAttempt)
      return course.session->modernCourseAttempt->result.attemptId;
    return course.session->modernCourseAttemptId;
  }
  if (save.chartAttempt) return save.chartAttempt->result.attemptId;
  return {};
}

const char *persistenceContinueLabel(const result_persistence::SaveOutcome &outcome) {
  return outcome.durable() ? i18n::tr("result.continue.label")
                           : i18n::tr("result.continue_without_saving.label");
}

void applyModernCoursePersistencePresentation(
    CoursePlaySession &session, ResultPersistenceOptions &presentation) {
  const auto &outcome = *session.modernCoursePersistenceOutcome;
  result_persistence::SaveState presentationState =
      result_persistence::SaveState::Unstaged;
  switch (outcome.state) {
  case replay::CourseResultPersistenceState::SavedWithReplay:
  case replay::CourseResultPersistenceState::SavedWithoutReplay:
    presentationState = result_persistence::SaveState::Saved;
    session.courseScoreSaved = true;
    break;
  case replay::CourseResultPersistenceState::PendingScore:
    presentationState = result_persistence::SaveState::PendingScore;
    break;
  case replay::CourseResultPersistenceState::Retryable:
    presentationState = result_persistence::SaveState::Unstaged;
    break;
  case replay::CourseResultPersistenceState::InvalidAttempt:
    presentationState = result_persistence::SaveState::InvalidAttempt;
    break;
  case replay::CourseResultPersistenceState::IntegrityConflict:
    presentationState = session.modernCourseAttempt &&
                                outcome.durableResultFor(
                                    session.modernCourseAttempt->result.attemptId)
                            ? result_persistence::SaveState::PendingConflict
                            : result_persistence::SaveState::UnstagedConflict;
    break;
  }
  presentation.outcome = {
      .state = presentationState,
      .userMessage = outcome.saved()
                         ? std::string{}
                         : std::string(result_persistence::saveStateUserMessage(
                               presentationState)),
      .diagnostic = outcome.diagnostic.empty() ? session.modernCourseDiagnostic
                                               : outcome.diagnostic,
  };
}

std::optional<int> rankingBadPoints(const RhythmState &state, int totalNotes) {
  const auto count = [&](Judgement judgement) {
    const auto it = state.judgeCount.find(judgement);
    return it == state.judgeCount.end() ? 0 : it->second;
  };
  return result_bad_points::forStage(
      count(Bad), count(Poor), count(Kpoor), totalNotes, state.stagePassedNotes);
}

class ResultGaugeGraphView final : public View {
public:
  explicit ResultGaugeGraphView(std::vector<ResultGaugeSeries> series)
      : series(std::move(series)) {
    batch.setSubmitView(rendering::ui_view);
    updateGraph();
  }

  void selectNext() {
    const auto next = result_gauge_history::nextSeriesIndex(series, selectedIndex);
    if (selectedIndex == next) return;
    selectedIndex = next;
    updateGraph();
    ui::invalidate();
  }

  [[nodiscard]] std::size_t seriesCount() const { return series.size(); }

  [[nodiscard]] const std::optional<result_gauge_history::ResultGaugeGraph> &
  graph() const {
    return selectedGraph;
  }

protected:
  [[nodiscard]] bool requiresUiBatchBoundary() const noexcept override {
    return true;
  }

  void renderImpl(RenderContext &context) override {
    const auto &selectedGraph = graph();
    if (!selectedGraph.has_value() || getWidth() <= 0 || getHeight() <= 0) {
      return;
    }
    rendering::setScissorUI(context.scissor.x, context.scissor.y,
                            context.scissor.width, context.scissor.height);
    batch.begin(context.getTransformMatrix());
    drawResultGaugeGraphPrimitive(
        batch, *selectedGraph, static_cast<float>(getX()),
        static_cast<float>(getY()), static_cast<float>(getWidth()),
        static_cast<float>(getHeight()));
    batch.end();
  }

private:
  void updateGraph() {
    selectedGraph = result_gauge_history::graphFor(series, selectedIndex);
  }

  std::vector<ResultGaugeSeries> series;
  std::size_t selectedIndex = 0;
  std::optional<result_gauge_history::ResultGaugeGraph> selectedGraph;
  rendering::SimpleBatchRenderer batch;
};

int totalNotesForCourse(const CoursePlaySession &session) {
  int total = 0;
  const size_t count =
      std::max(session.entries.size(), session.completedResults.size());
  for (size_t i = 0; i < count; ++i) {
    if (i < session.completedResults.size()) {
      total += std::max(0, session.completedResults[i].meta.TotalNotes);
    } else {
      total += std::max(0, session.entries[i].meta.TotalNotes);
    }
  }
  return total;
}

SkinGameplayGraphState
courseGraphPaddingForEntry(const CoursePlayEntry &entry, GaugeType gaugeType) {
  const std::int64_t playLength = std::max(0LL, entry.meta.PlayLength);
  const std::uint64_t judgementSeconds = skinGameplayGraphSecondCount(playLength);
  const std::size_t distributionSize =
      skinGameplayGraphDistributionSize(judgementSeconds);
  const std::uint64_t gaugeSamples =
      static_cast<std::uint64_t>(playLength) / 500'000U + 1U;

  auto chart = std::make_shared<SkinGameplayChartGraphState>();
  chart->normalDistribution.assign(
      distributionSize == 0 ? 0 : distributionSize + 1, {});
  chart->judgementDistributionSeconds = judgementSeconds;
  chart->distributionOmitted = distributionSize == 0;

  auto dynamic = std::make_shared<SkinGameplayDynamicGraphState>();
  dynamic->judgementDistribution.assign(distributionSize, {});
  dynamic->earlyLateDistribution.assign(distributionSize, {});
  dynamic->distributionOmitted = chart->distributionOmitted;
  dynamic->gaugeHistoryOmitted = gaugeSamples > kSkinMaximumGaugeGraphSamples;
  dynamic->gaugeType = gaugeType;
  for (auto &history : dynamic->gaugeHistories) {
    history.assign(dynamic->gaugeHistoryOmitted
                       ? 0 : static_cast<std::size_t>(gaugeSamples), 0.0F);
  }
  return {.chart = std::move(chart), .dynamic = std::move(dynamic)};
}

SkinGameplayGraphState courseGameplayGraphForSession(
    const CoursePlaySession &session, const RhythmState &courseState) {
  const int gaugeType = gaugeTypeIndex(courseState.gaugeType);
  bool needsLegacyGaugeHistory = false;
  std::vector<SkinGameplayGraphState> stages;
  stages.reserve(session.entries.size());
  for (const auto &stage : session.completedResults) {
    auto graph = stage.gameplayGraph;
    if (graph.chart == nullptr) {
      auto chart = std::make_shared<SkinGameplayChartGraphState>();
      chart->judgementDistributionSeconds =
          skinGameplayGraphSecondCount(stage.meta.PlayLength);
      chart->distributionOmitted = true;
      graph.chart = std::move(chart);
    }
    if (graph.dynamic == nullptr) {
      graph.dynamic = std::make_shared<SkinGameplayDynamicGraphState>();
    }
    if (gaugeType >= 0 &&
        static_cast<std::size_t>(gaugeType) < graph.dynamic->gaugeHistories.size() &&
        !graph.dynamic->gaugeHistoryOmitted &&
        graph.dynamic->gaugeHistories[gaugeType].empty() &&
        !stage.state.gaugeHistory.empty()) {
      needsLegacyGaugeHistory = true;
    }
    stages.push_back(std::move(graph));
  }
  for (std::size_t index = session.completedResults.size();
       index < session.entries.size(); ++index) {
    stages.push_back(
        courseGraphPaddingForEntry(session.entries[index], session.gaugeType));
  }

  if (needsLegacyGaugeHistory) {
    // A partial sampled trace is not usable alongside an event-history fallback.
    // Merge chart/gauge metadata without samples, then use the complete durable
    // course history below. Retain explicit omission and oversized-trace flags.
    for (auto &stage : stages) {
      auto dynamic =
          std::make_shared<SkinGameplayDynamicGraphState>(*stage.dynamic);
      for (auto &history : dynamic->gaugeHistories) {
        dynamic->gaugeHistoryOmitted = dynamic->gaugeHistoryOmitted ||
                                      history.size() > kSkinMaximumGaugeGraphSamples;
        history.clear();
      }
      stage.dynamic = std::move(dynamic);
    }
  }

  SkinGameplayGraphState combined = combineSkinGameplayGraphStates(stages);
  if (combined.chart == nullptr || combined.dynamic == nullptr) {
    return combined;
  }

  auto chart = std::make_shared<SkinGameplayChartGraphState>(*combined.chart);
  const auto courseDurationMicros = skinGameplayGraphDurationMicros(*chart);
  const auto lastBpm = std::find_if(
      chart->bpmSeries.rbegin(), chart->bpmSeries.rend(),
      [](const SkinBpmGraphPoint &point) { return point.emitsGraphPoint; });
  if (courseDurationMicros && lastBpm != chart->bpmSeries.rend() &&
      lastBpm->chartTimeMicros < *courseDurationMicros) {
    auto continuation = *lastBpm;
    continuation.chartTimeMicros = *courseDurationMicros;
    continuation.emitsGraphPoint = true;
    continuation.synthetic = true;
    chart->bpmSeries.push_back(continuation);
  }

  auto dynamic =
      std::make_shared<SkinGameplayDynamicGraphState>(*combined.dynamic);
  if (gaugeType >= 0 &&
      static_cast<std::size_t>(gaugeType) < dynamic->gaugeHistories.size()) {
    const std::size_t gaugeIndex = static_cast<std::size_t>(gaugeType);
    if (!dynamic->gaugeHistoryOmitted &&
        (needsLegacyGaugeHistory || dynamic->gaugeHistories[gaugeIndex].empty()) &&
        !courseState.gaugeHistory.empty()) {
      // Padding can make the combined log nonempty even when a played stage
      // has only durable history. Use the complete aggregate fallback, not a
      // partial sampled log. A legacy result has no exact 500 ms log. Keep
      // the available state history, but do not attach stage offsets whose
      // sample coordinates cannot match it.
      dynamic->gaugeHistories[gaugeIndex].clear();
      copySkinGameplayGaugeHistoryForDisplay(
          *dynamic, dynamic->gaugeHistories, courseState.gaugeHistory,
          courseState.gaugeType);
      dynamic->gaugeHistorySections.clear();
    } else if (!dynamic->gaugeHistoryOmitted) {
      // SkinGaugeGraphObject concatenates each stage's 500 ms gauge log.
      // `combined` already has exactly those samples, including the source's
      // zero-filled entries for unplayed stages; only add its cumulative
      // stage offsets for the white separators.
      dynamic->gaugeHistorySections.clear();
      std::size_t sectionEnd = 0;
      for (const auto &stage : stages) {
        if (stage.dynamic != nullptr) {
          sectionEnd += stage.dynamic->gaugeHistories[gaugeIndex].size();
        }
        dynamic->gaugeHistorySections.push_back(sectionEnd);
      }
    }
  }
  dynamic->gaugeType = courseState.gaugeType;
  for (auto stage = stages.rbegin(); stage != stages.rend(); ++stage) {
    if (stage->dynamic == nullptr || !stage->dynamic->gaugeSupported) {
      continue;
    }
    dynamic->gaugeMinimum = stage->dynamic->gaugeMinimum;
    dynamic->gaugeMaximum = stage->dynamic->gaugeMaximum;
    dynamic->gaugeBorder = stage->dynamic->gaugeBorder;
    dynamic->gaugeSupported = true;
    break;
  }
  combined.chart = std::move(chart);
  combined.dynamic = std::move(dynamic);
  return combined;
}

long long totalPlayLengthForCourse(const CoursePlaySession &session) {
  long long total = 0;
  for (const auto &entry : session.entries) {
    total += std::max(0LL, entry.meta.PlayLength);
  }
  return total;
}

bms_parser::ChartMeta
courseResultMetaForSession(const CoursePlaySession &session) {
  std::vector<int> keyModes;
  keyModes.reserve(session.entries.size());
  for (const auto &entry : session.entries) keyModes.push_back(entry.meta.KeyMode);
  auto meta = result_presentation::courseResultMeta(
      session.courseName, session.courseGroupName, session.entries.size(),
      totalNotesForCourse(session), totalPlayLengthForCourse(session), keyModes);
  meta.LnMode = normalizeChartLongNoteModeValue(session.longNoteMode);
  if (const auto *currentMeta = session.currentMeta(); currentMeta != nullptr) {
    // CourseResult keeps the current SongData for chart properties.
    meta.Bpm = currentMeta->Bpm;
    meta.MinBpm = currentMeta->MinBpm;
    meta.MaxBpm = currentMeta->MaxBpm;
    meta.Difficulty = currentMeta->Difficulty;
    meta.Rank = currentMeta->Rank;
    meta.RankType = currentMeta->RankType;
    meta.BmsPath = currentMeta->BmsPath;
    meta.Folder = currentMeta->Folder;
    meta.StageFile = currentMeta->StageFile;
    meta.BackBmp = currentMeta->BackBmp;
    meta.Banner = currentMeta->Banner;
    meta.TotalLongNotes = currentMeta->TotalLongNotes;
    meta.TotalBackSpinNotes = currentMeta->TotalBackSpinNotes;
  } else if (!session.completedResults.empty()) {
    const auto &lastMeta = session.completedResults.back().meta;
    // CourseResult keeps the current SongData for chart properties.
    meta.Bpm = lastMeta.Bpm;
    meta.MinBpm = lastMeta.MinBpm;
    meta.MaxBpm = lastMeta.MaxBpm;
    meta.Difficulty = lastMeta.Difficulty;
    meta.Rank = lastMeta.Rank;
    meta.RankType = lastMeta.RankType;
    meta.BmsPath = lastMeta.BmsPath;
    meta.Folder = lastMeta.Folder;
    meta.StageFile = lastMeta.StageFile;
    meta.BackBmp = lastMeta.BackBmp;
    meta.Banner = lastMeta.Banner;
    meta.TotalLongNotes = lastMeta.TotalLongNotes;
    meta.TotalBackSpinNotes = lastMeta.TotalBackSpinNotes;
  }
  return meta;
}

void appendMissingCourseGaugeHistory(RhythmState &state,
                                     const CoursePlaySession &session,
                                     std::size_t startIndex) {
  if (state.gaugeHistory.size() > kSkinMaximumGaugeGraphSamples) return;
  std::size_t additionalSamples = 0;
  for (std::size_t index = startIndex; index < session.entries.size(); ++index) {
    const long long playLength =
        std::max(0LL, session.entries[index].meta.PlayLength);
    const std::uint64_t samples =
        static_cast<std::uint64_t>(playLength) / 500'000U + 1U;
    if (samples > kSkinMaximumGaugeGraphSamples - state.gaugeHistory.size() -
                      additionalSamples) return;
    additionalSamples += static_cast<std::size_t>(samples);
  }
  state.gaugeHistory.reserve(state.gaugeHistory.size() + additionalSamples);
  state.gaugeHistory.insert(state.gaugeHistory.end(), additionalSamples, 0.0F);
}

RhythmState courseResultStateForSession(const CoursePlaySession &session) {
  RhythmState aggregate(nullptr, false);
  aggregate.configureGauge(session.gaugeType, session.gaugeAutoShift,
                           session.gaugeProfile,
                           session.gaugeAutoShiftLowerBound);
  if (session.courseCarriedGauge() != nullptr) {
    aggregate.restoreGaugeState(*session.courseCarriedGauge());
  }

  aggregate.resetJudgeCounts();
  aggregate.comboBreak = 0;
  aggregate.maxCombo = session.courseMaximumCombo();
  aggregate.fastCount = 0;
  aggregate.slowCount = 0;
  aggregate.gaugeHistory.clear();
  aggregate.stagePassedNotes = session.resultPassedNotes();

  for (const auto &result : session.completedResults) {
    aggregate.assistClearMark |= result.state.assistClearMark;
    aggregate.lightAssistClearMark |= result.state.lightAssistClearMark;
    for (int i = 0; i < JudgementCount; ++i) {
      aggregate.addJudgeCountFrom(result.state, static_cast<Judgement>(i));
    }
    aggregate.comboBreak += result.state.comboBreak;
    aggregate.fastCount += result.state.fastCount;
    aggregate.slowCount += result.state.slowCount;
    aggregate.gaugeHistory.insert(aggregate.gaugeHistory.end(),
                                  result.state.gaugeHistory.begin(),
                                  result.state.gaugeHistory.end());
  }
  appendMissingCourseGaugeHistory(aggregate, session,
                                  session.completedResults.size());

  if (!session.completedResults.empty()) {
    aggregate.combo = session.courseCarriedCombo();
  }
  if (session.completedResults.size() < session.entries.size()) {
    aggregate.currentGauge = 0.0f;
    aggregate.gaugeValues[gaugeTypeIndex(aggregate.gaugeType)] = 0.0f;
    aggregate.gaugeSurvivalFailed[gaugeTypeIndex(aggregate.gaugeType)] = true;
  }
  return aggregate;
}

int courseResultClearTypeForSession(const CoursePlaySession &session,
                                    const RhythmState &resultState,
                                    const ScoreProvenance &provenance) {
  const bms_parser::ChartMeta courseMeta = courseResultMetaForSession(session);
  const bool fullCombo = result_presentation::isFullComboCourseResult(
      static_cast<int>(session.completedResults.size()),
      static_cast<int>(session.entries.size()), session.entries.size(),
      resultState, courseMeta);
  const int derivedRank = fullCombo
      ? resultState.completedClearTypeRank(courseMeta.TotalNotes, provenance.playback)
      : clear_policy::capRankForPlayback(resultState.getClearTypeRank(), provenance.playback);
  return session.finalClearTypeForPresentation(derivedRank);
}

} // namespace

ResultScene::ResultScene(
    ApplicationContext &context, const bms_parser::ChartMeta &meta,
    const RhythmState &state, const ScoreProvenance &attemptProvenance,
    const ReplayData *replay, ResultPersistenceOptions persistenceOptions,
    const ReplayData *retrySource, ResultPracticeOptions practiceOptions,
    bool autoPlayResult, ResultCourseOptions courseOptions,
    std::string pacemakerTarget,
    std::unique_ptr<bms_parser::Chart> ownedReusableRetryChart,
    bms_parser::Chart *reusableRetryChart,
    std::optional<ResultPacemakerData> pacemakerOverride,
    const ReplayData *analyticsSource,
    std::optional<std::string> modernReplayAttemptId, bool retrySameAllowed,
    ResultTableContext tableContext, SkinGameplayGraphState gameplayGraph,
    std::optional<std::int64_t> currentScorePlayedAtUnixMillis,
    bool guidedAccessReminderSkipped,
    std::optional<ResultPacemakerData> customSkinTargetOverride,
    std::optional<int> previousIrRank, ReplayWatchOptions watchOptions)
    : Scene(context),
      source(LocalResultSource{
          .meta = meta,
          .resultState = state,
          .attemptProvenance = attemptProvenance,
          .presentationReplay = replay != nullptr
                                    ? std::optional<ReplayData>(*replay)
                                : std::nullopt,
          .retryData =
              retrySource != nullptr
                  ? std::optional<ReplayData>(*retrySource)
                  : (replay != nullptr ? std::optional<ReplayData>(*replay)
                                       : std::nullopt),
          .analyticsData = analyticsSource != nullptr
                  ? std::optional<ReplayData>(*analyticsSource)
                  : std::nullopt,
          .persistenceOptions = persistenceOptions,
          .practiceOptions = std::move(practiceOptions),
          .watchOptions = watchOptions,
          .courseOptions = std::move(courseOptions),
          .tableContext = std::move(tableContext),
          .ownedReusableRetryChart = std::move(ownedReusableRetryChart),
          .pacemakerTarget = pacemaker::normalizeTargetId(
              pacemakerTarget.empty() ? context.settings.selectedPacemakerTarget
                  : pacemakerTarget),
          .pacemakerOverride = std::move(pacemakerOverride),
          .customSkinTargetOverride = std::move(customSkinTargetOverride),
          .modernReplayAttemptId = modernReplayAttemptId,
          .currentScoreDateUnixSeconds =
              currentScorePlayedAtUnixMillis &&
                      *currentScorePlayedAtUnixMillis > 0
                  ? std::optional<std::int64_t>(
                        *currentScorePlayedAtUnixMillis / 1'000)
                  : (persistenceOptions.chartAttempt != nullptr &&
                             persistenceOptions.chartAttempt->result
                                     .playedAtUnixMillis > 0
                         ? std::optional<std::int64_t>(
                               persistenceOptions.chartAttempt->result
                                   .playedAtUnixMillis /
                               1'000)
                         : std::nullopt),
          .gameplayGraph = std::move(gameplayGraph),
          .replayResult = replay == nullptr && retrySource != nullptr &&
                          !modernReplayAttemptId.has_value(),
          .retrySameAllowed = retrySameAllowed,
          .autoPlayResult = autoPlayResult ||
              (retrySource != nullptr && retrySource->autoPlay),
          .guidedAccessReminderSkipped = guidedAccessReminderSkipped,
      }), resultSkinPreviousIrRank(previousIrRank) {
  auto &local = *localSource();
  initializeGoalPacemaker();
  local.replayResult = local.replayResult && !local.practiceOptions.enabled &&
                       local.courseOptions.mode == ResultCourseMode::None;
  local.reusableRetryChart = local.ownedReusableRetryChart != nullptr
                                 ? local.ownedReusableRetryChart.get()
                                 : reusableRetryChart;
  const auto *sourceChart = local.modernReplayAttemptId ? local.reusableRetryChart : nullptr;
  if (const auto &session = local.courseOptions.session;
      isCourseStageResult() && session && session->modernCourseResultBrowsing &&
      session->currentIndex < session->ownedResultBrowseCharts.size()) {
    sourceChart = session->ownedResultBrowseCharts[session->currentIndex].get();
  }
  local.historicalNoteCount = sourceChart && sourceChart->Meta.TotalNotes != local.meta.TotalNotes;
  if (local.historicalNoteCount) {
    local.retrySameAllowed = false;
    local.reusableRetryChart = nullptr;
  }
  if ((local.gameplayGraph.chart == nullptr ||
       local.gameplayGraph.dynamic == nullptr) &&
      local.reusableRetryChart != nullptr && local.analyticsData.has_value()) {
    local.gameplayGraph = replay_result::BuildSkinGameplayGraphState(
        *local.reusableRetryChart, *local.analyticsData, local.resultState);
  }
  if (auto chartSession = context.chartRepository.OpenSession()) {
    const std::array<std::filesystem::path, 1> paths{local.meta.BmsPath};
    const auto records = chartSession->SelectChartMetaByPaths(paths);
    if (records.status == ChartMetaPathBatchReadStatus::Loaded &&
        !records.records.empty()) {
      local.chartHasDocument = records.records.front().hasDocument;
      local.songReviewFavorite = records.records.front().songReviewFavorite;
    }
  }
  const auto display = resultPlayModeDisplayLabel(local);
  local.playModeLabel = display.mode;
  local.laneOrderLabel = display.laneOrder;
  if (local.courseOptions.session != nullptr) {
    const auto courseDisplay = play_options::formatPlayModeDisplayLabel(
        local.meta, local.courseOptions.session->playOption,
        local.courseOptions.session->playOptionSeed,
        local.courseOptions.session->playOption2,
        local.courseOptions.session->playOption2Seed);
    local.playModeLabel =
        courseDisplay.mode.empty() ? "COURSE" : courseDisplay.mode;
    local.laneOrderLabel = courseDisplay.laneOrder;
  }
  const bool staleChartReplay = local.replayResult &&
      local.retryData.has_value() && local.retryData->staleResult;
  const auto *courseSession = local.courseOptions.session.get();
  const bool staleCourseReplay = courseSession != nullptr &&
      courseSession->courseReplayPlayback &&
      courseSession->courseReplayData != nullptr &&
      courseSession->courseReplayData->staleResult;
  if (local.historicalNoteCount || staleChartReplay || staleCourseReplay) {
    if (!local.playModeLabel.empty()) local.playModeLabel += " · ";
    local.playModeLabel += local.historicalNoteCount
        ? i18n::tr("result.replay.historical_count")
        : i18n::tr("result.replay.stale_label");
  }
  if (isCourseStageResult()) {
    const int clearRank = result_presentation::courseStageClearRank(
        local.resultState, local.meta, local.attemptProvenance.playback);
    local.currentClearLabelOverride = clearTypeRankToLabel(clearRank);
    local.currentClearRankOverride = clearRank;
  } else if (isCourseFinalResult()) {
    local.headerDifficultyLabelOverride = "COURSE";
    const auto &session = *local.courseOptions.session;
    const int clearRank = courseResultClearTypeForSession(
        session, local.resultState, local.attemptProvenance);
    local.currentClearLabelOverride = clearTypeRankToLabel(clearRank);
    local.currentClearRankOverride = clearRank;
  } else {
    const int clearRank = local.resultState.completedClearTypeRank(
        local.meta.TotalNotes, local.attemptProvenance.playback);
    if (clearRank != local.resultState.getClearTypeRank()) {
      local.currentClearLabelOverride = clearTypeRankToLabel(clearRank);
      local.currentClearRankOverride = clearRank;
    }
  }
  rebuildLocalPresentation();
  skin = std::make_unique<DefaultSkin>();
}

ResultScene::ResultScene(ApplicationContext &context,
                         ResultRemoteOptions remote)
    : Scene(context), source(makeResultRemoteSource(std::move(remote))) {
  skin = std::make_unique<DefaultSkin>();
}

ResultScene::~ResultScene() = default;

bool ResultScene::startSelectedResultSkin() {
#if !ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  return false;
#else
  resultSkinActivationFailed = false;
  const auto appendDiagnostic =
      [this](const skin::SkinEntryId &entry, std::string revisionDigest,
             std::string configurationDigest,
             skin::SkinDiagnostic diagnostic) noexcept {
        if (!context.skinDiagnosticHistory) {
          return;
        }
        try {
          const auto luaLine = diagnostic.source && diagnostic.source->line != 0
                                   ? std::optional<std::uint32_t>(
                                         diagnostic.source->line)
                                   : std::nullopt;
          context.skinDiagnosticHistory->append({
              .entry = entry,
              .revisionDigest = std::move(revisionDigest),
              .configurationDigest = std::move(configurationDigest),
              .phase = skin::SkinDiagnosticPhase::Session,
              .diagnostic = std::move(diagnostic),
              .luaLine = luaLine,
              .frameSerial = std::nullopt,
          });
        } catch (...) {
        }
      };
  if (!context.gameplaySkinLifecycle || !context.skinStorageRoots ||
      !context.skinResourcePreparationService ||
      !context.skinLiveResourceCounters) {
    return false;
  }
  const auto profileId =
      skin::makeSkinProfileId(context.profileManager.activeProfile().id);
  if (!profileId) return false;
  const int skinType = isCourseFinalResult() ? 15 : 7;
  auto acquisition =
      context.gameplaySkinLifecycle->acquireForSkinType(skinType, false);
  if (acquisition.disposition !=
          skin::GameplaySkinAcquisitionDisposition::Ready ||
      !acquisition.request) {
    if (acquisition.disposition ==
            skin::GameplaySkinAcquisitionDisposition::Failed &&
        acquisition.failure) {
      resultSkinActivationFailed = true;
      const auto &failure = *acquisition.failure;
      appendDiagnostic(failure.entry.value_or(skin::SkinEntryId{}),
                       failure.revisionDigest, failure.configurationDigest,
                       failure.diagnostic);
    }
    return false;
  }
  const auto entry = acquisition.request->activation.entry;
  const auto revisionDigest =
      acquisition.request->activation.revision.revision().lowercaseSha256;
  const auto configurationDigest =
      acquisition.request->activation.configurationDigest;
  auto created = skin::ResultSkinSession::create(
      std::move(acquisition.request->activation),
      {.expectedSkinType = skinType,
       .profileId = *profileId,
       .storageRoots = *context.skinStorageRoots,
       .resourcePreparation = *context.skinResourcePreparationService,
       .initialData = makeResultSkinData(),
       .textureDevice = std::make_shared<skin::BgfxSkinTextureDevice>(),
       .builtinImageReader = archive_file::readFileBounded,
       .audioBackend = skin::createLuaSkinApplicationAudioBackend(
           context.systemAudio(), [this] {
             return context.settings.audioVideo.audio.masterVolume;
           }, {}, context.skinLiveResourceCounters),
       .liveResourceCounters = context.skinLiveResourceCounters,
       .captureLegacyInputGeneration = [this] {
         auto generation = context.inputDeviceRegistry.legacyInputGeneration(
             rendering::render_width, rendering::render_height);
         if (komboOwnsInput()) {
           const auto sequence = generation.sequence;
           generation = {};
           generation.sequence = sequence;
           generation.drawableWidth = rendering::render_width;
           generation.drawableHeight = rendering::render_height;
         }
         return generation;
       },
       .safetyPolicy = skin::SkinSafetyPolicy(acquisition.request->safetyLevel),
       .httpTransport = skin::createLuaSkinProductionHttpTransport(),
       .openBrowser = [this](std::string_view url) {
         if (komboOwnsInput() || context.replayVideoExportActive.load(std::memory_order_acquire) ||
             context.rendererAccess.exportRequested() ||
             !context.inputDeviceRegistry.hasCurrentLegacyPressEdge()) return false;
         std::string error;
         return platform_open::openExternalUrl(url, error);
       }});
  for (auto &diagnostic : created.diagnostics) {
    appendDiagnostic(entry, revisionDigest, configurationDigest,
                     std::move(diagnostic));
  }
  if (!created.session) {
    resultSkinActivationFailed = true;
    return false;
  }
  resultSkinSession = std::move(created.session);
  resultSkinEntry = entry;
  resultSkinRevisionDigest = revisionDigest;
  resultSkinConfigurationDigest = configurationDigest;
  if (resultSkinStartedMicros == 0) resultSkinStartedMicros = resultTimerMicros();
  return true;
#endif
}

LocalResultSource *ResultScene::localSource() noexcept {
  return std::get_if<LocalResultSource>(&source);
}

const LocalResultSource *ResultScene::localSource() const noexcept {
  return std::get_if<LocalResultSource>(&source);
}

RemoteResultSource *ResultScene::remoteSource() noexcept {
  return std::get_if<RemoteResultSource>(&source);
}

const RemoteResultSource *ResultScene::remoteSource() const noexcept {
  return std::get_if<RemoteResultSource>(&source);
}

bool ResultScene::isCourseStageResult() const {
  const auto *local = localSource();
  return local != nullptr &&
         local->courseOptions.mode == ResultCourseMode::Stage &&
         local->courseOptions.session != nullptr;
}

bool ResultScene::isCourseFinalResult() const {
  const auto *local = localSource();
  return local != nullptr &&
         local->courseOptions.mode == ResultCourseMode::CourseResult &&
         local->courseOptions.session != nullptr;
}

void ResultScene::initializeGoalPacemaker() {
  auto *local = localSource();
  if (local == nullptr || local->pacemakerOverride || local->autoPlayResult ||
      local->practiceOptions.enabled || isCourseStageResult() || isCourseFinalResult() ||
      pacemaker::normalizeTargetId(local->pacemakerTarget) != pacemaker::kTargetGoal) {
    return;
  }
  const auto *replay = local->presentationReplay ? &*local->presentationReplay
      : local->retryData ? &*local->retryData : nullptr;
  std::string error;
  // Resolve once when recalling the result; live attempts supply their frozen override.
  local->pacemakerGoalTarget = chart_goals::loadPacemakerTarget(
      context.scoreRepository, local->meta,
      replay ? replay->chartMeta.LnMode : local->meta.LnMode,
      context.settings.selectedPacemakerGoalId, error);
}

std::optional<ResultPacemakerData>
ResultScene::pacemakerDataForCurrentResult() const {
  const auto *local = localSource();
  if (local == nullptr) {
    return std::nullopt;
  }
  if (isCourseStageResult() || isCourseFinalResult()) {
    return std::nullopt;
  }
  if (local->pacemakerOverride.has_value()) {
    return local->pacemakerOverride;
  }
  return result_presentation::pacemakerDataForResult(
      local->meta, local->resultState, local->pacemakerTarget,
      local->previousBest, nullptr,
      local->pacemakerGoalTarget ? &*local->pacemakerGoalTarget : nullptr);
}

ResultSkinData ResultScene::makeResultSkinData() const {
  const auto *local = localSource();
  const auto *remote = remoteSource();
  ResultSkinData data = {
      local == nullptr ? nullptr : &local->resultState,
      local == nullptr ? nullptr : &local->meta,
      &context,
  };
  data.configuration = makeResultSkinConfiguration(context.settings);
  data.configuration->irAccountName = context.irAccountNameSnapshot();
  data.playerName = context.profileManager.activeProfile().displayName;
  data.irOnline = !context.irAccountNameSnapshot().empty();
  const auto rows = ir::rankingWindow(resultSkinRanking.entries,
      resultSkinRanking.nearbyEntries, resultSkinRanking.nearbyOffset,
      resultSkinRankingOffset, 10, !resultSkinRankingOffsetManuallyChosen);
  data.irRankingEntries.assign(rows.begin(), rows.end());
  data.irRankingEntryStart = resultSkinRankingOffset;
  data.irCurrentUserRank = resultSkinRanking.currentUserRank;
  data.irPreviousUserRank = resultSkinPreviousIrRank;
  data.irTotalPlayers = resultSkinRanking.totalPlayers;
  data.irClearCounts = resultSkinRanking.clearCounts;
  data.irRankingOffset = resultSkinRankingOffset;
  data.irSubmissionTimerMicros = resultSkinSubmissionTimers.startedMicros;
  if (remote != nullptr) {
    data.presentation = &remote->presentation;
    data.playModeLabel = remote->presentation.playtype.value_or("");
    data.difficultyLabel = remote->score.difficulty.value_or("");
    data.playLevelOverride = remote->score.levelNumber
                                 ? std::optional<float>(static_cast<float>(
                                       *remote->score.levelNumber))
                                 : std::nullopt;
    if (remote->score.game == "bms-7k") {
      data.keyModeOverride = 7;
    } else if (remote->score.game == "bms-14k") {
      data.keyModeOverride = 14;
    }
    if (remote->score.difficulty) {
      if (*remote->score.difficulty == "BEGINNER") data.difficultyOverride = 1;
      else if (*remote->score.difficulty == "NORMAL") data.difficultyOverride = 2;
      else if (*remote->score.difficulty == "HYPER") data.difficultyOverride = 3;
      else if (*remote->score.difficulty == "ANOTHER") data.difficultyOverride = 4;
      else if (*remote->score.difficulty == "INSANE") data.difficultyOverride = 5;
    }
    if (remote->score.gauge) {
      if (*remote->score.gauge == "ASSIST EASY") data.gaugeTypeOverride = GaugeType::AssistedEasy;
      else if (*remote->score.gauge == "EASY") data.gaugeTypeOverride = GaugeType::Easy;
      else if (*remote->score.gauge == "NORMAL") data.gaugeTypeOverride = GaugeType::Normal;
      else if (*remote->score.gauge == "HARD") data.gaugeTypeOverride = GaugeType::Hard;
      else if (*remote->score.gauge == "EX-HARD") data.gaugeTypeOverride = GaugeType::ExHard;
      else if (*remote->score.gauge == "HAZARD") data.gaugeTypeOverride = GaugeType::Hazard;
    }
    if (remote->presentation.random) {
      data.laneOrderLabel = *remote->presentation.random;
      const std::size_t separator = data.laneOrderLabel.find(" / ");
      const std::string_view player1(data.laneOrderLabel.data(),
                                     separator == std::string::npos
                                         ? data.laneOrderLabel.size()
                                         : separator);
      data.replayRandomOption1P =
          replay::projectedBeatorajaReplayOptionIndex(player1);
      if (separator != std::string::npos) {
        const std::string_view player2(data.laneOrderLabel.data() + separator + 3,
                                       data.laneOrderLabel.size() - separator - 3);
        data.replayRandomOption2P =
            replay::projectedBeatorajaReplayOptionIndex(player2);
      }
    }
    data.chartMd5 = remote->score.chartMd5;
    data.chartSha256 = remote->score.chartSha256;
    return data;
  }
  if (local == nullptr) {
    return data;
  }
  data.tableName = local->tableContext.tableName;
  data.tableLevel = local->tableContext.tableLevel;
  data.playModeLabel = local->playModeLabel;
  data.laneOrderLabel = local->laneOrderLabel;
  data.difficultyLabel = local->difficultyLabel;
  data.headerDifficultyLabelOverride = local->headerDifficultyLabelOverride;
  if (local->autoPlayResult) {
    data.currentClearLabelOverride = "AUTO PLAY";
  } else if (local->currentClearLabelOverride.has_value()) {
    data.currentClearLabelOverride = local->currentClearLabelOverride;
  }
  data.currentClearRankOverride = local->currentClearRankOverride;
  data.currentScoreDateUnixSeconds = local->currentScoreDateUnixSeconds;
  data.autoPlayResult = local->autoPlayResult;
  data.courseResult = isCourseFinalResult();
  if (local->courseOptions.session != nullptr) {
    data.courseMode = true;
    data.courseStageIndex = local->courseOptions.session->currentIndex;
    data.courseStageCount = local->courseOptions.session->entries.size();
    data.courseTitles = local->courseOptions.session->beatorajaSkinStageTitles();
    if (isCourseFinalResult()) {
      data.courseTitle = local->courseOptions.session->courseName;
    }
  }
  data.previousBest = local->previousBest;
  data.previousLampBest = local->previousLampBest;
  data.pacemaker = local->customSkinTargetOverride
                       ? local->customSkinTargetOverride
                       : pacemakerDataForCurrentResult();
  data.playerHistory = local->playerHistory;
  data.presentation = &local->presentation;
  data.gameplayGraph = local->gameplayGraph;
  data.chartHasDocument = local->chartHasDocument;
  data.songReviewFavorite = local->songReviewFavorite;
  if (local->skinTimingStatisticsPrepared) {
    data.timingAverageMillis = local->skinTimingAverageMillis;
    data.timingStandardDeviationMillis =
        local->skinTimingStandardDeviationMillis;
    data.averageJudgeMicros = local->skinAverageJudgeMicros;
    data.timingDistribution = local->skinTimingDistribution;
  }
  const ReplayData *setupReplay = local->presentationReplay
                                      ? &*local->presentationReplay
                                      : (local->retryData ? &*local->retryData
                                                          : nullptr);
  if (setupReplay != nullptr) {
    data.replayKeyMode = setupReplay->chartMeta.KeyMode;
    data.replayRandomOption1P = replay::projectedBeatorajaReplayOptionIndex(
        setupReplay->playOption.value_or("NORMAL"));
    if (setupReplay->chartMeta.IsDP) {
      data.replayRandomOption2P =
          replay::projectedBeatorajaReplayOptionIndex(
              setupReplay->playOption2.value_or("NORMAL"));
    }
    data.replayDoublePlayOption =
        setupReplay->provenance.doublePlayFlip ? 1 : 0;
    data.replayLaneShufflePattern1P = setupReplay->laneShufflePattern1P;
    data.replayLaneShufflePattern2P = setupReplay->laneShufflePattern2P;
    if (!data.replayLaneShufflePattern1P) {
      data.replayLaneShufflePattern1P = resultReplayLanePattern(
          setupReplay->chartMeta, setupReplay->playOption,
          setupReplay->playOptionSeed, 0);
    }
    if (!data.replayLaneShufflePattern2P && setupReplay->chartMeta.IsDP) {
      data.replayLaneShufflePattern2P = resultReplayLanePattern(
          setupReplay->chartMeta, setupReplay->playOption2,
          setupReplay->playOption2Seed, 1);
    }
  } else if (local->practiceOptions.enabled) {
    const auto &practice = local->practiceOptions;
    data.replayKeyMode = local->meta.KeyMode;
    data.replayRandomOption1P = replay::projectedBeatorajaReplayOptionIndex(
        practice.playOption.value_or("NORMAL"));
    if (local->meta.IsDP) {
      data.replayRandomOption2P =
          replay::projectedBeatorajaReplayOptionIndex(
              practice.playOption2.value_or("NORMAL"));
    }
    data.replayDoublePlayOption =
        local->attemptProvenance.doublePlayFlip ? 1 : 0;
    data.replayLaneShufflePattern1P = resultReplayLanePattern(
        local->meta, practice.playOption, practice.playOptionSeed, 0);
    if (local->meta.IsDP) {
      data.replayLaneShufflePattern2P = resultReplayLanePattern(
          local->meta, practice.playOption2, practice.playOption2Seed, 1);
    }
  } else if (!isCourseFinalResult()) {
    const auto &provenance = local->attemptProvenance;
    const std::optional<std::string> player1Option{provenance.player1.option};
    const std::optional<std::string> player2Option{provenance.player2.option};
    data.replayKeyMode = local->meta.KeyMode;
    data.replayRandomOption1P =
        replay::projectedBeatorajaReplayOptionIndex(
            local->attemptProvenance.player1.option);
    if (local->meta.IsDP) {
      data.replayRandomOption2P =
          replay::projectedBeatorajaReplayOptionIndex(
              local->attemptProvenance.player2.option);
    }
    data.replayDoublePlayOption = provenance.doublePlayFlip ? 1 : 0;
    data.replayLaneShufflePattern1P = resultReplayLanePattern(
        local->meta, player1Option, provenance.player1.seed, 0);
    if (local->meta.IsDP) {
      data.replayLaneShufflePattern2P = resultReplayLanePattern(
          local->meta, player2Option, provenance.player2.seed, 1);
    }
  } else if (isCourseFinalResult() && local->courseOptions.session != nullptr) {
    const auto &session = *local->courseOptions.session;
    const bool hasReplayBackedSetup =
        session.playOption.has_value() || session.playOptionSeed.has_value() ||
        session.playOption2.has_value() || session.playOption2Seed.has_value();
    const ScoreProvenance *stageProvenance =
        hasReplayBackedSetup
            ? nullptr
            : session.currentOrLastCompletedStageProvenance();
    const std::optional<std::string> player1Option =
        stageProvenance == nullptr
            ? session.playOption
            : std::optional<std::string>{stageProvenance->player1.option};
    const std::optional<long long> player1Seed =
        stageProvenance == nullptr ? session.playOptionSeed
                                   : std::optional<long long>{
                                         stageProvenance->player1.seed};
    const std::optional<std::string> player2Option =
        stageProvenance == nullptr
            ? session.playOption2
            : std::optional<std::string>{stageProvenance->player2.option};
    const std::optional<long long> player2Seed =
        stageProvenance == nullptr ? session.playOption2Seed
                                   : std::optional<long long>{
                                         stageProvenance->player2.seed};
    data.replayRandomOption1P = replay::projectedBeatorajaReplayOptionIndex(
        player1Option.value_or("NORMAL"));
    data.replayDoublePlayOption =
        (stageProvenance == nullptr ? local->attemptProvenance.doublePlayFlip
                                    : stageProvenance->doublePlayFlip)
            ? 1
            : 0;
    if (const auto *currentMeta = session.currentMeta(); currentMeta != nullptr) {
      data.replayKeyMode = currentMeta->KeyMode;
      data.keyModeOverride = currentMeta->KeyMode;
      if (currentMeta->IsDP) {
        data.replayRandomOption2P =
            replay::projectedBeatorajaReplayOptionIndex(
                player2Option.value_or("NORMAL"));
      }
      data.replayLaneShufflePattern1P = resultReplayLanePattern(
          *currentMeta, player1Option, player1Seed, 0);
      if (currentMeta->IsDP) {
        data.replayLaneShufflePattern2P = resultReplayLanePattern(
            *currentMeta, player2Option, player2Seed, 1);
      }
    }
  }
  return data;
}

void ResultScene::rebuildLocalPresentation(
    std::optional<practice::ResultModel> analyticsModel) {
  auto *local = localSource();
  if (local == nullptr) {
    return;
  }
  local->presentation = makeLocalResultPresentation(
      local->meta, local->resultState,
      {.playModeLabel = local->playModeLabel,
       .laneOrderLabel = local->laneOrderLabel,
       .difficultyLabel = local->difficultyLabel,
       .headerDifficultyLabelOverride = local->headerDifficultyLabelOverride,
       .currentClearLabelOverride =
           local->autoPlayResult ? std::optional<std::string>("AUTO PLAY")
                                        : local->currentClearLabelOverride,
       .currentClearRankOverride = local->currentClearRankOverride,
       .previousBest = local->previousBest,
       .previousLampBest = local->previousLampBest,
       .pacemaker = pacemakerDataForCurrentResult(),
       .timingAnalytics = std::move(analyticsModel)});
  if (const auto &session = local->courseOptions.session;
      session && session->modernCourseResultBrowsing) {
    const auto index = session->currentIndex;
    local->presentation.historicalBadPointsUnavailable = isCourseFinalResult()
        ? session->recalledResultPassedNotes.has_value()
        : index >= session->completedResults.size() ||
              !session->completedResults[index].recalledBadPoints;
  }
}

bool ResultScene::persistModernCourseResult() {
  auto *local = localSource();
  if (local == nullptr || !isCourseFinalResult() ||
      local->courseOptions.session == nullptr ||
      local->courseOptions.savedResultBrowsing ||
      local->courseOptions.session->courseReplayPlayback) {
    return false;
  }
  auto &session = *local->courseOptions.session;
  if (session.modernCourseAttemptId.empty()) {
    session.modernCourseDiagnostic =
        "Modern course completion has no durable attempt identity.";
    session.modernCoursePersistenceOutcome =
        replay::CourseResultPersistenceOutcome{
            .state = replay::CourseResultPersistenceState::InvalidAttempt,
            .diagnostic = session.modernCourseDiagnostic};
    applyModernCoursePersistencePresentation(session,
                                             local->persistenceOptions);
    return true;
  }

  // Once a live course has entered the modern capture path, every terminal
  // outcome is owned here. In particular, incomplete capture must not fall
  // through to the legacy course score/replay writers below.
  if (session.modernCourseStageResults.empty()) {
    session.modernCourseDiagnostic =
        "Modern course completion capture contains no stages.";
  }

  if (!session.modernCourseAttempt.has_value()) {
    if (session.modernCourseStageResults.size() !=
            session.completedResults.size() ||
        session.modernCourseReplayStages.size() !=
            session.modernCourseStageResults.size()) {
      session.modernCourseDiagnostic =
          "Modern course completion capture is not contiguous.";
    } else {
      if (!course_identity::isCanonicalKey(session.courseKey)) {
        session.courseKey = course_identity::makeCourseKey(session);
      }
      if (session.modernCoursePlayedAtUnixMillis <= 0) {
        session.modernCoursePlayedAtUnixMillis = nowUnixMillis();
      }
      std::atomic_bool preparationCancelled = false;
      std::string diagnostic;
      auto entryFacts = play_options::prepareCourseEntryFacts(
          session, preparationCancelled, diagnostic);
      if (!entryFacts.has_value()) {
        session.modernCourseDiagnostic = std::move(diagnostic);
        session.modernCoursePersistenceOutcome =
            replay::CourseResultPersistenceOutcome{
                .state = replay::CourseResultPersistenceState::InvalidAttempt,
                .diagnostic = session.modernCourseDiagnostic};
        applyModernCoursePersistencePresentation(session,
                                                 local->persistenceOptions);
        return true;
      }
      const int courseLongNoteMode =
          normalizeChartLongNoteModeValue(session.longNoteMode);
      result_persistence::ModernCourseResultCapture resultCapture{
          .attemptId = session.modernCourseAttemptId,
          .courseKey = session.courseKey,
          .legacyCourseId = session.courseId,
          .courseName = session.courseName,
          .courseGroupName = session.courseGroupName,
          .constraintJson = session.constraintJson,
          .requestedPlayOption = session.requestedPlayOption,
          .assistOption = assist_options::normalize(session.assistOption),
          .initialGaugeType = session.gaugeType,
          .gaugeProfile = session.gaugeProfile,
          .gaugeAutoShift = session.gaugeAutoShift,
          .gaugeAutoShiftLowerBound = session.gaugeAutoShiftLowerBound,
          .longNoteMode = courseLongNoteMode,
          .clearType = courseResultClearTypeForSession(
              session, local->resultState, local->attemptProvenance),
          .stages = session.modernCourseStageResults,
          .entryFacts = std::move(*entryFacts),
          .playedAtUnixMillis = session.modernCoursePlayedAtUnixMillis,
      };
      auto result = result_persistence::captureModernCourseResult(resultCapture,
                                                                  diagnostic);
      if (result) {
        replay::CourseReplayCapture replayCapture{
            .result = std::move(*result),
            .stages = session.modernCourseReplayStages,
            .constraints =
                {
                    .beatorajaConstraintIds =
                        beatorajaCourseConstraintIdsFromJson(
                            session.constraintJson),
                    .longNoteMode = courseLongNoteMode,
                },
        };
        session.modernCourseAttempt =
            replay::captureCourseReplayAttempt(replayCapture, diagnostic);
      }
      if (!session.modernCourseAttempt.has_value()) {
        session.modernCourseDiagnostic =
            diagnostic.empty() ? "Modern course result capture failed."
                               : std::move(diagnostic);
      } else if (!diagnostic.empty()) {
        if (!session.modernCourseDiagnostic.empty()) {
          session.modernCourseDiagnostic += "; ";
        }
        session.modernCourseDiagnostic += diagnostic;
      }
    }
  }

  if (!session.modernCourseAttempt.has_value()) {
    session.modernCoursePersistenceOutcome =
        replay::CourseResultPersistenceOutcome{
            .state = replay::CourseResultPersistenceState::InvalidAttempt,
            .diagnostic = session.modernCourseDiagnostic};
  } else {
    session.modernCoursePersistenceOutcome =
        context.persistModernCourse(*session.modernCourseAttempt);
  }
  if (session.modernCoursePlayedAtUnixMillis > 0) {
    local->currentScoreDateUnixSeconds =
        session.modernCoursePlayedAtUnixMillis / 1'000;
  }
  const auto &outcome = *session.modernCoursePersistenceOutcome;
  applyModernCoursePersistencePresentation(session, local->persistenceOptions);
  SDL_Log("Modern course persistence state=%d diagnostic=%s",
          static_cast<int>(outcome.state),
          local->persistenceOptions.outcome.diagnostic.c_str());
  return true;
}

void ResultScene::loadPreviousBest() {
  auto *local = localSource();
  if (local == nullptr || local->previousBestLoaded) {
    return;
  }
  const auto &persistenceOptions = local->persistenceOptions;
  local->previousBestLoaded = true;
  local->previousBest.reset();
  local->previousLampBest.reset();

  std::optional<std::string> beforeCreatedAt;
  std::optional<std::string> beforeAttemptId = local->modernReplayAttemptId;
  if ((local->modernReplayAttemptId || local->replayResult) &&
      local->currentScoreDateUnixSeconds) {
    const auto time = scoreHistoryTime(*local->currentScoreDateUnixSeconds * 1000);
    if (!time.empty()) beforeCreatedAt = time;
  }
  if (persistenceOptions.chartAttempt != nullptr &&
      persistenceOptions.chartOutcome.has_value() &&
      persistenceOptions.chartOutcome->durable()) {
    beforeAttemptId = persistenceOptions.chartAttempt->result.attemptId;
    const auto time = scoreHistoryTime(
        persistenceOptions.chartAttempt->result.playedAtUnixMillis);
    if (!time.empty()) beforeCreatedAt = time;
  } else if (local->replayResult && local->retryData.has_value()) {
    beforeAttemptId = local->retryData->resultAttemptId;
    if (!local->retryData->createdAt.empty()) {
      beforeCreatedAt = local->retryData->createdAt;
    }
    // An undated replay cannot establish a previous-record boundary.
    if (!beforeAttemptId && !beforeCreatedAt) return;
  }
  if (const auto &session = local->courseOptions.session;
      session != nullptr && !session->modernCourseAttemptId.empty() &&
      (session->modernCourseResultBrowsing ||
       session->modernCoursePlayedAtUnixMillis > 0)) {
    beforeAttemptId = session->modernCourseAttemptId;
    const auto time = scoreHistoryTime(session->modernCoursePlayedAtUnixMillis);
    if (!time.empty()) beforeCreatedAt = time;
  }

  const auto best = isCourseFinalResult()
                        ? context.scoreRepository.LoadBestCourseScore(
                              *local->courseOptions.session, beforeCreatedAt,
                              beforeAttemptId)
                        : context.scoreRepository.LoadBestScore(
                              local->meta, beforeCreatedAt, std::nullopt, 0,
                              beforeAttemptId, /*includeImported=*/false);
  if (best.has_value()) {
    local->previousBest =
        result_presentation::previousBestDataFromSnapshot(*best);
  }
  const auto bestLamp = isCourseFinalResult()
                           ? context.scoreRepository.LoadBestCourseClearScore(
                                 *local->courseOptions.session, beforeCreatedAt,
                                 beforeAttemptId)
                           : context.scoreRepository.LoadBestClearScore(
                                 local->meta, beforeCreatedAt, std::nullopt, 0,
                                 beforeAttemptId);
  if (bestLamp.has_value()) {
    local->previousLampBest =
        result_presentation::previousBestDataFromSnapshot(*bestLamp);
  }
}

void ResultScene::loadDifficultyLabel() {
  auto *local = localSource();
  if (local == nullptr) {
    return;
  }
  if (isCourseFinalResult()) {
    local->difficultyLabel = i18n::tr("result.course.label");
    return;
  }
  local->difficultyLabel = result_presentation::difficultyLabelForChart(
      context.chartRepository, local->meta);
}

void ResultScene::loadPlayerHistory() {
  auto *local = localSource();
  if (local == nullptr || local->playerHistory.has_value()) return;
  const PlayerScoreHistorySnapshot snapshot =
      context.scoreRepository.LoadPlayerScoreHistory();
  local->playerHistory = ResultPlayerHistoryData{
      .playCount = snapshot.playCount,
      .clearCount = snapshot.clearCount,
      .judgementCounts = snapshot.judgementCounts,
      .playDurationSeconds = snapshot.playDurationSeconds};
}

bool ResultScene::persistenceDecisionRequired() const {
  const auto *local = localSource();
  return local != nullptr &&
         local->persistenceOptions.outcome.requiresUserDecision(
             local->persistenceOptions.chartAttempt != nullptr,
             local->persistenceContinueChosen);
}

std::optional<practice::ResultModel>
ResultScene::makeTimingAnalyticsModel() const {
  const auto *local = localSource();
  if (local == nullptr || local->reusableRetryChart == nullptr ||
      isCourseStageResult() || isCourseFinalResult()) {
    return std::nullopt;
  }
  std::span<const ReplayData> completedAttempts;
  std::size_t abandonedAttempts = 0;
  std::array<ReplayData, 1> singleAttempt;
  if (local->practiceOptions.session != nullptr) {
    completedAttempts = local->practiceOptions.session->completedAttempts();
    abandonedAttempts = local->practiceOptions.session->abandonedAttemptCount();
  } else if (local->analyticsData.has_value()) {
    singleAttempt.front() = *local->analyticsData;
    completedAttempts = singleAttempt;
  } else if (local->presentationReplay.has_value()) {
    singleAttempt.front() = *local->presentationReplay;
    singleAttempt.front().autoPlay =
        singleAttempt.front().autoPlay || local->autoPlayResult;
    completedAttempts = singleAttempt;
  } else if (local->retryData.has_value()) {
    singleAttempt.front() = *local->retryData;
    singleAttempt.front().autoPlay =
        singleAttempt.front().autoPlay || local->autoPlayResult;
    completedAttempts = singleAttempt;
  }
  if (completedAttempts.empty()) {
    return std::nullopt;
  }

  return practice::ResultModel(*local->reusableRetryChart, completedAttempts,
                               abandonedAttempts);
}

void ResultScene::addTimingAnalytics(
    std::optional<practice::ResultModel> analyticsModel) {
  View *host = rootLayout == nullptr
          ? nullptr
          : rootLayout->findViewByName("timingAnalytics");
  if (rootLayout == nullptr || !analyticsModel.has_value()) {
    if (host != nullptr) {
      host->setDisplay(YGDisplayNone);
    }
    return;
  }

  if (host == nullptr) {
    host = new View();
    host->setName("timingAnalytics");
    host->setWidthPercent(100.0f);
    host->setHeight(practice_analytics_presentation::kPreferredAnalyticsHeight);
    host->setMinHeight(
        practice_analytics_presentation::kMinimumAnalyticsHeight);
    host->setFlexShrink(1.0f);
    host->setFlexDirection(FlexDirection::Column);
    host->setAlignItems(YGAlignStretch);
    View *actionSibling = nullptr;
    for (View *child : rootLayout->getChildren()) {
      if (child != nullptr &&
          (child->getName() == "resultActions" ||
           child->findViewByName("resultActions") != nullptr)) {
        actionSibling = child;
        break;
      }
    }
    if (actionSibling != nullptr) {
      rootLayout->insertViewBefore(host, actionSibling);
    } else {
      rootLayout->addView(host);
    }
  }

  timingAnalyticsView = new PracticeAnalyticsView(std::move(*analyticsModel));
  host->addView(timingAnalyticsView);
}

void ResultScene::addResultPersistenceStatus() {
  auto *local = localSource();
  if (local == nullptr || rootLayout == nullptr) {
    return;
  }
  const auto &persistenceOptions = local->persistenceOptions;

  normalResultActions = rootLayout->findViewByName("resultActions");
  const bool hasPersistenceResult =
      persistenceOptions.chartAttempt != nullptr ||
      !persistenceOptions.outcome.userMessage.empty();
  if (!hasPersistenceResult) {
    return;
  }

  auto *status = new View();
  status->setName("resultPersistenceStatus");
  status->setWidthPercent(100.0f);
  status->setPadding(Edge::All, 18);
  status->setFlexDirection(FlexDirection::Column);
  status->setAlignItems(YGAlignCenter);
  status->setGap(14);
  status->setBackgroundColor(app_theme::resultPanelStrong());
  status->setCornerRadius(app_theme::panelRadius());
  status->setBorderColor(app_theme::withAlpha(app_theme::coral(), 180));
  status->setBorderWidth(1);
  status->setShadow(app_theme::cardShadow(), app_theme::kCardShadow);

  persistenceStatusMessage = new TextView(app_theme::font, 20);
  persistenceStatusMessage->setText(persistenceOptions.outcome.userMessage);
  persistenceStatusMessage->setColor(app_theme::sdl(app_theme::textPrimary()));
  persistenceStatusMessage->setAlign(TextView::CENTER);
  persistenceStatusMessage->setWrap(true);
  persistenceStatusMessage->setWidthPercent(100.0f);
  persistenceStatusMessage->setHeight(58);
  status->addView(persistenceStatusMessage);

  auto *actions = new View();
  actions->setFlexDirection(FlexDirection::Row);
  actions->setAlignItems(YGAlignCenter);
  actions->setJustifyContent(YGJustifyCenter);
  actions->setFlexWrap(YGWrapWrap);
  actions->setGap(14);

  const auto makeButton = [](const std::string &label, Color normal,
                             Color hover, Color pressed, Color border,
                             std::function<void()> onClick) {
    auto *button = new Button();
    auto *text = new TextView(app_theme::font, 22);
    text->setText(label);
    text->setAlign(TextView::CENTER);
    text->setVAlign(TextView::MIDDLE);
    text->setColor(app_theme::sdl(app_theme::textOn(normal)));
    button->setContentView(text);
    button->setOnClickListener(std::move(onClick));
    button->setSize(292, 60);
    button->setCornerRadius(app_theme::controlRadius());
    button->setBackgroundColors(normal, hover, pressed);
    button->setBorderColors(app_theme::withAlpha(border, 150),
                            app_theme::withAlpha(border, 190),
                            app_theme::withAlpha(border, 220));
    button->setStyledBorderWidth(1);
    return button;
  };

  persistenceRetryButton = makeButton(
      i18n::tr("result.retry_save.label"), app_theme::primaryAction(), app_theme::primaryActionHover(),
      app_theme::primaryActionPressed(), app_theme::cyan(),
      [this]() { retryResultPersistence(); });
  const bool courseRetryable =
      isCourseFinalResult() && local->courseOptions.session != nullptr &&
      local->courseOptions.session->modernCourseAttempt.has_value() &&
      local->courseOptions.session->modernCoursePersistenceOutcome
          .has_value() &&
      local->courseOptions.session->modernCoursePersistenceOutcome->retryable();
  persistenceRetryButton->setEnabled(courseRetryable ||
                                     (persistenceOptions.chartAttempt != nullptr &&
                                      persistenceOptions.outcome.retryable()));
  actions->addView(persistenceRetryButton);
  persistenceDetailsButton = makeButton(
      i18n::tr("result.show_details.label"), app_theme::infoAction(), app_theme::infoActionHover(),
      app_theme::infoActionPressed(), app_theme::accentBorder(), [this]() {
        const auto *current = localSource();
        if (current == nullptr || persistenceDetailsModalRoot == nullptr) {
          return;
        }
        const auto attemptId = persistenceAttemptId(current->courseOptions,
                                                    current->persistenceOptions);
        const auto details = result_persistence::saveConflictDetails(
            current->persistenceOptions.outcome, attemptId);
        if (!details.has_value()) {
          return;
        }
        if (persistenceDetailsStateText != nullptr) {
          persistenceDetailsStateText->setText(i18n::tr("result.save_state.prefix") + details->state);
        }
        if (persistenceDetailsReasonText != nullptr) {
          persistenceDetailsReasonText->setText(i18n::tr("result.reason.label") + details->reason);
        }
        if (persistenceDetailsReferenceText != nullptr) {
          auto references = i18n::message("result.save_conflict.attempt_id",
              {{"id", details->attemptId.empty()
                          ? i18n::message("result.save_conflict.unavailable")
                          : i18n::Text(details->attemptId)}});
          if (details->replayId.has_value()) {
            references = i18n::message("result.save_conflict.replay_id",
                {{"attempt", references}, {"id", std::to_string(*details->replayId)}});
          }
          persistenceDetailsReferenceText->setLocalizedText(references);
        }
        persistenceDetailsModalRoot->setSize(rendering::window_width,
                                             rendering::window_height);
        persistenceDetailsModalRoot->setVisible(true);
        persistenceDetailsModalRoot->applyYogaLayout();
      });
  const auto attemptId = persistenceAttemptId(local->courseOptions, persistenceOptions);
  const bool hasConflictDetails = result_persistence::saveConflictDetails(
                                      persistenceOptions.outcome, attemptId)
          .has_value();
  persistenceDetailsButton->setVisible(hasConflictDetails);
  persistenceDetailsButton->setDisplay(hasConflictDetails ? YGDisplayFlex
                                                           : YGDisplayNone);
  actions->addView(persistenceDetailsButton);
  auto *continueButton = makeButton(
      persistenceContinueLabel(persistenceOptions.outcome), app_theme::warningAction(),
      app_theme::warningActionHover(), app_theme::warningActionPressed(),
      app_theme::coral(), [this]() { continueWithoutSaving(); });
  persistenceContinueText = static_cast<TextView *>(continueButton->getContentView());
  actions->addView(continueButton);
  status->addView(actions);

  if (normalResultActions != nullptr) {
    rootLayout->insertViewBefore(status, normalResultActions);
  } else {
    rootLayout->addView(status);
  }
  resultPersistenceStatus = status;

  persistenceDetailsModalRoot = new BlockingOverlayView(
      0, 0, rendering::window_width, rendering::window_height);
  persistenceDetailsModalRoot->setPositionType(YGPositionTypeAbsolute);
  persistenceDetailsModalRoot->setOnNavigationBack([this] { persistenceDetailsModalRoot->setVisible(false); });
  persistenceDetailsModalRoot->setPosition(Edge::Left, 0);
  persistenceDetailsModalRoot->setPosition(Edge::Top, 0);
  persistenceDetailsModalRoot->setZIndex(2200);
  persistenceDetailsModalRoot->setVisible(false);
  persistenceDetailsModalRoot->setFlexDirection(FlexDirection::Column);
  persistenceDetailsModalRoot->setAlignItems(YGAlignCenter);
  persistenceDetailsModalRoot->setJustifyContent(YGJustifyCenter);
  persistenceDetailsModalRoot->setBackgroundColor(app_theme::scrim());

  auto *modalPanel = new View();
  const float modalWidth = std::max(
      320.0F,
      std::min(760.0F, static_cast<float>(rendering::window_width) - 64.0F));
  const float modalHeight = std::max(
      420.0F,
      std::min(600.0F, static_cast<float>(rendering::window_height) - 64.0F));
  modalPanel->setWidth(modalWidth)
      ->setHeight(modalHeight)
      ->setFlexDirection(FlexDirection::Column)
      ->setAlignItems(YGAlignStretch)
      ->setGap(14)
      ->setPadding(Edge::All, 24)
      ->setBackgroundColor(app_theme::panelStrong())
      ->setCornerRadius(app_theme::panelRadius())
      ->setShadow(app_theme::shadow(), app_theme::kModalShadow)
      ->setBorderColor(app_theme::hairline())
      ->setBorderWidth(1);

  auto *modalTitle = new TextView(app_theme::boldFont, 30);
  modalTitle->setText(i18n::tr("result.save_conflict_details.label"));
  modalTitle->setColor(app_theme::sdl(app_theme::textPrimary()));
  modalTitle->setHeight(42);
  modalPanel->addView(modalTitle);

  auto *modalIntroduction = new TextView(app_theme::font, 18);
  modalIntroduction->setLocalizedText(
      i18n::message("result.save_conflict.explanation"));
  modalIntroduction->setColor(app_theme::sdl(app_theme::textSecondary()));
  modalIntroduction->setWrap(true);
  modalIntroduction->setHeight(50);
  modalPanel->addView(modalIntroduction);

  persistenceDetailsStateText =
      new TextView(app_theme::font, 20);
  persistenceDetailsStateText->setColor(app_theme::sdl(app_theme::textPrimary()));
  persistenceDetailsStateText->setWrap(true);
  persistenceDetailsStateText->setHeight(34);
  modalPanel->addView(persistenceDetailsStateText);

  persistenceDetailsReasonText =
      new TextView(app_theme::font, 18);
  persistenceDetailsReasonText->setColor(
      app_theme::sdl(app_theme::textPrimary()));
  persistenceDetailsReasonText->setWrap(true);
  persistenceDetailsReasonText->setMinHeight(130);
  persistenceDetailsReasonText->setFlexGrow(1);
  persistenceDetailsReasonText->setFlexShrink(1);
  modalPanel->addView(persistenceDetailsReasonText);

  persistenceDetailsReferenceText =
      new TextView(app_theme::font, 17);
  persistenceDetailsReferenceText->setColor(
      app_theme::sdl(app_theme::textMuted()));
  persistenceDetailsReferenceText->setWrap(true);
  persistenceDetailsReferenceText->setHeight(66);
  modalPanel->addView(persistenceDetailsReferenceText);

  auto *modalFooter = new View();
  modalFooter->setFlexDirection(FlexDirection::Row);
  modalFooter->setJustifyContent(YGJustifyFlexEnd);
  modalFooter->setHeight(60);
  modalFooter->setFlexShrink(0);
  auto *closeButton = makeButton(
      i18n::tr("result.close.label"), app_theme::infoAction(), app_theme::infoActionHover(),
      app_theme::infoActionPressed(), app_theme::accentBorder(), [this]() {
        if (persistenceDetailsModalRoot != nullptr) {
          persistenceDetailsModalRoot->setVisible(false);
        }
      });
  closeButton->setSize(160, 60);
  modalFooter->addView(closeButton);
  modalPanel->addView(modalFooter);

  persistenceDetailsModalRoot->addView(modalPanel);
  viewportLayout->addView(persistenceDetailsModalRoot);
}

ir::IrResultPresentation ResultScene::makeIrResultPresentation() const {
  const auto *local = localSource();
  if (local == nullptr) {
    return {};
  }
  ir::IrDriverCapabilities capabilities;
  if (const auto driver = context.irDrivers.find(ir::kTachiProviderId)) {
    capabilities = driver->capabilities();
  }
  ir::IrProviderSettings settings;
  if (const auto found =
          context.settings.irProviders.find(std::string(ir::kTachiProviderId));
      found != context.settings.irProviders.end()) {
    settings = found->second;
  }
  ir::IrAttemptStatusSnapshot snapshot;
  if (local->persistenceOptions.irSubmission && context.irSubmissionService) {
    snapshot = context.irSubmissionService->statusForDisplay(
        ir::kTachiProviderId,
        local->persistenceOptions.irSubmission->attemptId);
  }
  std::optional<ir::BuildDraftOutcome> draftOutcome;
  if (local->persistenceOptions.irSubmission) {
    draftOutcome = context.irDrivers.buildDraft(
        ir::kTachiProviderId, *local->persistenceOptions.irSubmission);
  }
  return ir::makeIrResultPresentation(
      {.providerId = std::string(ir::kTachiProviderId),
       .providerDisplayName = "Bokutachi",
       .capabilities = capabilities,
       .settings = std::move(settings),
       .saveOutcome = local->persistenceOptions.outcome,
       .submission = local->persistenceOptions.irSubmission,
       .draftOutcome = std::move(draftOutcome),
       .snapshot = std::move(snapshot)});
}

void ResultScene::addIrResultStatus() {
  if (localSource() == nullptr || rootLayout == nullptr ||
      irResultStatus != nullptr) {
    return;
  }
  normalResultActions = rootLayout->findViewByName("resultActions");

  auto *status = new View();
  status->setName("irResultStatus");
  status->setWidthPercent(100.0F);
  status->setHeight(72.0F);
  status->setMinHeight(72.0F);
  status->setFlexShrink(0.0F);
  status->setPadding(Edge::Top, 8.0F);
  status->setPadding(Edge::Bottom, 8.0F);
  status->setPadding(Edge::Left, 14.0F);
  status->setPadding(Edge::Right, 14.0F);
  status->setFlexDirection(FlexDirection::Row);
  status->setAlignItems(YGAlignCenter);
  status->setGap(16.0F);
  status->setBackgroundColor(app_theme::resultPanelStrong());
  status->setCornerRadius(app_theme::panelRadius());
  status->setBorderColor(app_theme::hairlineStrong());
  status->setBorderWidth(1);

  auto *copy = new View();
  copy->setFlexDirection(FlexDirection::Column);
  copy->setFlex(1.0F);
  copy->setMinWidth(0.0F);
  copy->setGap(2.0F);
  irResultStatusText = new TextView(app_theme::font, 20);
  irResultStatusText->setColor(app_theme::sdl(app_theme::textPrimary()));
  irResultStatusText->setWrap(true);
  irResultStatusText->setWidthPercent(100.0F);
  copy->addView(irResultStatusText);
  irResultDetailText = new TextView(app_theme::font, 16);
  irResultDetailText->setColor(app_theme::sdl(app_theme::textSecondary()));
  irResultDetailText->setWrap(true);
  irResultDetailText->setWidthPercent(100.0F);
  copy->addView(irResultDetailText);
  status->addView(copy);

  const auto makeAction = [](const std::string &label, const Color &accent,
                             std::function<void()> action) {
    auto *button = new Button(0, 0, 196, 52);
    auto *text = new TextView(app_theme::font, 19);
    text->setText(label);
    text->setAlign(TextView::CENTER);
    text->setVAlign(TextView::MIDDLE);
    text->setColor(app_theme::sdl(app_theme::textPrimary()));
    button->setContentView(text);
    button->setSize(196, 52);
    button->setCornerRadius(app_theme::controlRadius());
    button->setBackgroundColors(app_theme::withAlpha(accent, 72),
                                app_theme::withAlpha(accent, 104),
        app_theme::withAlpha(accent, 136));
    button->setBorderColors(app_theme::withAlpha(accent, 170),
                            app_theme::withAlpha(accent, 210), accent);
    button->setStyledBorderWidth(1);
    button->setOnClickListener(std::move(action));
    return button;
  };
  irResultSubmitButton =
      makeAction(i18n::tr("result.submit.label"), app_theme::cyan(), [this]() { submitIrResult(); });
  status->addView(irResultSubmitButton);
  irResultRetryButton =
      makeAction(i18n::tr("result.ir.retry.label"), app_theme::lime(), [this]() { retryIrResult(); });
  status->addView(irResultRetryButton);

  status->setDisplay(YGDisplayNone);
  status->setVisible(false);
  if (normalResultActions != nullptr) {
    rootLayout->insertViewBefore(status, normalResultActions);
  } else {
    rootLayout->addView(status);
  }
  irResultStatus = status;
}

void ResultScene::updateIrResultPresentation(bool force) {
  auto *local = localSource();
  if (local == nullptr) {
    return;
  }
  const ir::IrResultPresentation presentation = makeIrResultPresentation();
  if (!force && local->irObservedSnapshotInitialized &&
      presentation.snapshotRevision == local->irObservedSnapshotRevision) {
    return;
  }
  local->irObservedSnapshotInitialized = true;
  local->irObservedSnapshotRevision = presentation.snapshotRevision;
  if (irResultStatus == nullptr) {
    addIrResultStatus();
  }
  if (irResultStatus == nullptr) {
    return;
  }

  irResultStatus->setVisible(presentation.visible);
  irResultStatus->setDisplay(presentation.visible ? YGDisplayFlex
                                                  : YGDisplayNone);
  if (!presentation.visible) {
    if (rootLayout != nullptr) {
      rootLayout->applyYogaLayout();
    }
    return;
  }

  if (auto *visuals = rootLayout->findViewByName("resultVisuals")) {
    visuals->setMinHeight(176.0F);
  }
  if (irResultStatusText != nullptr) {
    irResultStatusText->setText(presentation.providerDisplayName + " · " +
                                presentation.statusText);
  }
  if (irResultDetailText != nullptr) {
    irResultDetailText->setText(local->irActionDiagnostic.empty()
                                    ? presentation.detailText
                                    : local->irActionDiagnostic);
  }
  if (irResultSubmitButton != nullptr) {
    irResultSubmitButton->setVisible(presentation.showSubmit);
    irResultSubmitButton->setDisplay(presentation.showSubmit ? YGDisplayFlex
                                                             : YGDisplayNone);
    irResultSubmitButton->setEnabled(presentation.canSubmit);
  }
  if (irResultRetryButton != nullptr) {
    irResultRetryButton->setVisible(presentation.canRetry);
    irResultRetryButton->setDisplay(presentation.canRetry ? YGDisplayFlex
                                                          : YGDisplayNone);
  }
  if (rootLayout != nullptr) {
    rootLayout->applyYogaLayout();
  }
}

void ResultScene::submitIrResult() {
  auto *local = localSource();
  if (local == nullptr) {
    return;
  }
  const ir::IrResultPresentation presentation = makeIrResultPresentation();
  if (!presentation.canSubmit || !local->persistenceOptions.irSubmission) {
    return;
  }
  if (!context.irSubmissionService) {
    local->irActionDiagnostic = i18n::tr("result.ir_submission_service_unavailable.message");
    updateIrResultPresentation(true);
    return;
  }
  const auto draft = context.irDrivers.buildDraft(
      ir::kTachiProviderId, *local->persistenceOptions.irSubmission);
  if (draft.status != ir::BuildDraftStatus::Built || !draft.draft) {
    local->irActionDiagnostic =
        draft.diagnostic.empty() ? i18n::tr("result.result_failed_prepared_ir.message")
                             : ir::sanitizeDiagnostic(draft.diagnostic);
    updateIrResultPresentation(true);
    return;
  }
  const auto enqueued =
      context.irSubmissionService->enqueueManual(*draft.draft);
  if (enqueued.status == ir::IrOutboxInsertStatus::Inserted ||
      enqueued.status == ir::IrOutboxInsertStatus::AlreadyExists ||
      enqueued.status == ir::IrOutboxInsertStatus::AlreadySubmitted) {
    local->irActionDiagnostic.clear();
  } else {
    local->irActionDiagnostic =
        enqueued.diagnostic.empty()
            ? i18n::tr("result.result_failed_added_submission_queue.message")
            : ir::sanitizeDiagnostic(enqueued.diagnostic);
  }
  updateIrResultPresentation(true);
}

void ResultScene::retryIrResult() {
  auto *local = localSource();
  if (local == nullptr) {
    return;
  }
  const ir::IrResultPresentation presentation = makeIrResultPresentation();
  if (!presentation.canRetry || presentation.rowId <= 0) {
    return;
  }
  if (!context.irSubmissionService) {
    local->irActionDiagnostic = i18n::tr("result.ir_submission_service_unavailable.message");
    updateIrResultPresentation(true);
    return;
  }
  const auto retried = context.irSubmissionService->retry(presentation.rowId);
  if (retried.status == ir::IrOutboxMutationStatus::Updated) {
    local->irActionDiagnostic.clear();
  } else {
    local->irActionDiagnostic =
        retried.diagnostic.empty()
            ? i18n::tr("result.submission_failed_scheduled_retry.message")
            : ir::sanitizeDiagnostic(retried.diagnostic);
  }
  updateIrResultPresentation(true);
}

void ResultScene::retryResultPersistence() {
  auto *local = localSource();
  if (local == nullptr) {
    return;
  }
  if (isCourseFinalResult() && local->courseOptions.session != nullptr &&
      local->courseOptions.session->modernCourseAttempt.has_value() &&
      local->courseOptions.session->modernCoursePersistenceOutcome
          .has_value() &&
      local->courseOptions.session->modernCoursePersistenceOutcome
          ->retryable()) {
    (void)persistModernCourseResult();
    loadPreviousBest();
    local->playerHistory.reset();
    loadPlayerHistory();
    rebuildLocalPresentation(makeTimingAnalyticsModel());
    defer(
        [this]() {
          refreshResultSummary();
          updateResultPersistencePresentation();
          return true;
        },
        0, true);
    return;
  }
  if (local->persistenceOptions.chartAttempt == nullptr ||
      !local->persistenceOptions.outcome.retryable()) {
    return;
  }
  auto &persistenceOptions = local->persistenceOptions;

  local->persistenceContinueChosen = false;
  std::vector<ir::IrOutboxDraft> automaticDrafts;
  if (persistenceOptions.irSubmission) {
    automaticDrafts = context.irDrivers.buildAutomaticDrafts(
        context.settings.irProviders, *persistenceOptions.irSubmission);
  }
  persistenceOptions.chartOutcome = context.persistModernChart(
      *persistenceOptions.chartAttempt, automaticDrafts);
  persistenceOptions.outcome =
      chartResultPersistencePresentation(*persistenceOptions.chartOutcome);
  if (persistenceOptions.chartOutcome->durable() &&
      !automaticDrafts.empty() &&
      context.irSubmissionService) {
    context.irSubmissionService->notifyOutboxChanged();
  }
  SDL_Log("Result persistence retry state=%d diagnostic=%s",
          static_cast<int>(persistenceOptions.outcome.state),
          persistenceOptions.outcome.diagnostic.c_str());
  local->previousBestLoaded = false;
  loadPreviousBest();
  if (persistenceOptions.chartOutcome->durable()) {
    local->playerHistory.reset();
    loadPlayerHistory();
  }
  rebuildLocalPresentation(makeTimingAnalyticsModel());
  defer(
      [this]() {
        refreshResultSummary();
        updateResultPersistencePresentation();
        updateIrResultPresentation(true);
        prepareKomboProgress();
        prepareGoalAchievement();
        return true;
      },
      0, true);
}

void ResultScene::continueWithoutSaving() {
  auto *local = localSource();
  if (local == nullptr) {
    return;
  }
  local->persistenceContinueChosen = true;
  updateResultPersistencePresentation();
}

void ResultScene::updateResultPersistencePresentation() {
  auto *local = localSource();
  if (local == nullptr) {
    return;
  }
  const bool decisionRequired = persistenceDecisionRequired();
  if (resultTouchControlsOverlay != nullptr &&
      resultTouchControlsDecisionRequired != decisionRequired) {
    resultTouchControlsOverlay->setVisible(false);
    resultTouchControlsOverlay->setDisplay(YGDisplayNone);
    resultTouchControlsOverlay = nullptr;
    resultTouchControlsPanel = nullptr;
    resultTouchControlsRestore = nullptr;
    resultTouchExportPhotoText = nullptr;
    buildResultTouchControls();
  }
  if (normalResultActions != nullptr) {
    normalResultActions->setVisible(!decisionRequired);
    normalResultActions->setDisplay(decisionRequired ? YGDisplayNone
                                                     : YGDisplayFlex);
  }
  const auto &save = local->persistenceOptions;
  const auto &course = local->courseOptions;
  const bool missingReplay =
      resultReplayUnavailable(save.chartAttempt, save.chartOutcome) ||
      (isCourseFinalResult() && !course.savedResultBrowsing && course.session &&
       resultReplayUnavailable(course.session->modernCourseAttempt,
                               course.session->modernCoursePersistenceOutcome));
  if (auto *existing = rootLayout ? rootLayout->findViewByName("resultReplayNotice")
                                  : nullptr) {
    existing->setVisible(missingReplay);
    existing->setDisplay(missingReplay ? YGDisplayFlex : YGDisplayNone);
  } else if (missingReplay && rootLayout) {
    auto *notice = new TextView(app_theme::boldFont, 22);
    notice->setName("resultReplayNotice");
    notice->setLocalizedText(i18n::message("result.replay.unavailable"));
    notice->setAlign(TextView::CENTER);
    notice->setVAlign(TextView::MIDDLE);
    notice->setWidthPercent(100)->setHeight(40)->setFlexShrink(0);
    notice->setThemedBackgroundColor(app_theme::panelStrong);
    notice->setThemedColor(app_theme::amber);
    if (normalResultActions) rootLayout->insertViewBefore(notice, normalResultActions);
    else rootLayout->addView(notice);
  }
  if (resultPersistenceStatus != nullptr) {
    resultPersistenceStatus->setVisible(decisionRequired);
    resultPersistenceStatus->setDisplay(decisionRequired ? YGDisplayFlex
                                                         : YGDisplayNone);
  }
  if (persistenceStatusMessage != nullptr) {
    persistenceStatusMessage->setText(
        local->persistenceOptions.outcome.userMessage);
  }
  if (persistenceContinueText != nullptr) {
    persistenceContinueText->setText(persistenceContinueLabel(save.outcome));
  }
  if (persistenceRetryButton != nullptr) {
    const bool courseRetryable =
        isCourseFinalResult() && local->courseOptions.session != nullptr &&
        local->courseOptions.session->modernCourseAttempt.has_value() &&
        local->courseOptions.session->modernCoursePersistenceOutcome
            .has_value() &&
        local->courseOptions.session->modernCoursePersistenceOutcome
            ->retryable();
    persistenceRetryButton->setEnabled(
        courseRetryable || (local->persistenceOptions.chartAttempt != nullptr &&
                            local->persistenceOptions.outcome.retryable()));
  }
  const auto attemptId =
      persistenceAttemptId(local->courseOptions, local->persistenceOptions);
  const bool hasConflictDetails =
      result_persistence::saveConflictDetails(local->persistenceOptions.outcome,
                                              attemptId)
          .has_value();
  if (persistenceDetailsButton != nullptr) {
    const bool showDetails = decisionRequired && hasConflictDetails;
    persistenceDetailsButton->setVisible(showDetails);
    persistenceDetailsButton->setDisplay(showDetails ? YGDisplayFlex
                                                     : YGDisplayNone);
  }
  if ((!decisionRequired || !hasConflictDetails) &&
      persistenceDetailsModalRoot != nullptr) {
    persistenceDetailsModalRoot->setVisible(false);
  }
  if (rootLayout != nullptr) {
    rootLayout->applyYogaLayout();
  }
}

void ResultScene::refreshResultSummary() {
  if (rootLayout == nullptr || skin == nullptr) {
    return;
  }
  View *summary = rootLayout->findViewByName("resultSummary");
  if (summary == nullptr) {
    return;
  }
  ResultSkinData data = makeResultSkinData();
  skin->rebuildLayoutSection("ResultSummary", summary, &data);
  rootLayout->applyYogaLayout();
}

void ResultScene::addRetryButtons() {
  auto *local = localSource();
  if (local == nullptr || rootLayout == nullptr) {
    return;
  }

  View *actionHost = rootLayout->findViewByName("resultActions");
  if (actionHost == nullptr) {
    actionHost = rootLayout;
  }

  if (auto *back = dynamic_cast<Button *>(actionHost->findViewByName("backButton"))) {
    if (auto *label = dynamic_cast<TextView *>(back->getContentView())) {
      action_button::applyStyle(back, label, app_theme::ActionCategory::Neutral);
    }
  }
  auto retryRow = new View();
  retryRow->setFlexDirection(FlexDirection::Row);
  retryRow->setAlignItems(YGAlignCenter);
  retryRow->setJustifyContent(YGJustifyCenter);
  retryRow->setFlexWrap(YGWrapWrap);
  retryRow->setGap(14);

  auto makeButton = [this](const std::string &label, bool samePattern,
                           bool replay, Color normal, Color hover,
                           Color pressed, Color border) {
    auto button = new Button();
    auto text = new TextView(app_theme::boldFont, 24);
    text->setText(label);
    text->setAlign(TextView::CENTER);
    text->setVAlign(TextView::MIDDLE);
    text->setColor(app_theme::sdl(app_theme::textOn(normal)));
    button->setContentView(text);
    button->setOnClickListener([this, samePattern, replay]() {
      if (replay) {
        startReplay();
      } else {
        startRetry(samePattern);
      }
    });
    button->setSize(232, 64);
    button->setCornerRadius(app_theme::controlRadius());
    button->setBackgroundColors(normal, hover, pressed);
    button->setBorderColors(app_theme::withAlpha(border, 150),
                            app_theme::withAlpha(border, 190),
                            app_theme::withAlpha(border, 220));
    button->setStyledBorderWidth(1);
    return button;
  };

  if (local->replayResult) {
    retryRow->addView(makeButton(i18n::tr("result.replay.label"), true, true, app_theme::infoAction(),
                                 app_theme::infoActionHover(),
                                 app_theme::infoActionPressed(),
                                 app_theme::cyan()));
  } else if (local->practiceOptions.enabled) {
    retryRow->addView(
        makeButton(i18n::tr("result.gameplay.retry.label"), true, false, app_theme::primaryAction(),
                                 app_theme::primaryActionHover(),
                   app_theme::primaryActionPressed(), app_theme::cyan()));
  } else {
    const bool canRetrySame =
        local->retrySameAllowed && local->retryData.has_value()
            ? play_options::hasSamePatternRandomization(*local->retryData)
            : (local->retrySameAllowed &&
               play_options::hasSamePatternRandomization(local->meta));
    retryRow->addView(
        makeButton(i18n::tr("result.gameplay.retry.label"), !canRetrySame, false, app_theme::primaryAction(),
                                 app_theme::primaryActionHover(),
                   app_theme::primaryActionPressed(), app_theme::cyan()));
    if (canRetrySame) {
      retryRow->addView(
          makeButton(i18n::tr("result.retry_same.label"), true, false, app_theme::successAction(),
                                   app_theme::successActionHover(),
                     app_theme::successActionPressed(), app_theme::lime()));
    }
  }

  rankingsButton = new Button();
  auto *rankingsText = new TextView(app_theme::font, 24);
  rankingsText->setText(i18n::tr("result.rankings.label"));
  rankingsText->setAlign(TextView::CENTER);
  rankingsText->setVAlign(TextView::MIDDLE);
  rankingsText->setColor(
      app_theme::sdl(app_theme::textOn(app_theme::infoAction())));
  rankingsButton->setContentView(rankingsText);
  rankingsButton->setOnClickListener([this]() { openRankings(); });
  rankingsButton->setSize(232, 64);
  rankingsButton->setCornerRadius(app_theme::controlRadius());
  rankingsButton->setBackgroundColors(app_theme::infoAction(),
                                       app_theme::infoActionHover(),
                                       app_theme::infoActionPressed());
  rankingsButton->setBorderColors(app_theme::withAlpha(app_theme::cyan(), 150),
      app_theme::withAlpha(app_theme::cyan(), 190),
      app_theme::withAlpha(app_theme::cyan(), 220));
  rankingsButton->setStyledBorderWidth(1);
  retryRow->addView(rankingsButton);
  refreshRankingsButton();

  exportPhotoButton = new Button();
  exportPhotoButtonText = new TextView(app_theme::font, 24);
  exportPhotoButtonText->setText(i18n::tr("result.export_photo.label"));
  exportPhotoButtonText->setAlign(TextView::CENTER);
  exportPhotoButtonText->setVAlign(TextView::MIDDLE);
  exportPhotoButtonText->setColor(
      app_theme::sdl(app_theme::textOn(app_theme::violetAction())));
  exportPhotoButton->setContentView(exportPhotoButtonText);
  exportPhotoButton->setOnClickListener([this]() { exportPhoto(); });
  exportPhotoButton->setSize(232, 64);
  exportPhotoButton->setCornerRadius(app_theme::controlRadius());
  exportPhotoButton->setBackgroundColors(app_theme::violetAction(),
                                         app_theme::violetActionHover(),
                                         app_theme::violetActionPressed());
  exportPhotoButton->setBorderColors(
      app_theme::withAlpha(app_theme::violetActionHover(), 150),
      app_theme::withAlpha(app_theme::violetActionHover(), 190),
      app_theme::withAlpha(app_theme::violetActionHover(), 220));
  exportPhotoButton->setStyledBorderWidth(1);
  if (local->autoPlayResult) {
    exportPhotoButtonText->setLocalizedText(i18n::message("records.auto_play.label"));
    exportPhotoButton->setOnClickListener([]() {});
    exportPhotoButton->setBackgroundColors(
        app_theme::control(), app_theme::control(), app_theme::control());
    exportPhotoButton->setBorderColors(app_theme::hairlineSubtle(),
                                       app_theme::hairlineSubtle(),
                                       app_theme::hairlineSubtle());
  }
  retryRow->addView(exportPhotoButton);
  if (TARGET_PLATFORM == iOS || TARGET_PLATFORM == Android) {
    retryRow->addView(makeShareButton());
  }

  practiceSectionButton = new Button();
  practiceSectionButton->setName("resultPracticeSectionButton");
  practiceSectionButtonText =
      new TextView(app_theme::font, 22);
  practiceSectionButtonText->setText(i18n::tr("result.select_section.label"));
  practiceSectionButtonText->setAlign(TextView::CENTER);
  practiceSectionButtonText->setVAlign(TextView::MIDDLE);
  practiceSectionButton->setContentView(practiceSectionButtonText);
  practiceSectionButton->setOnClickListener(
      [this]() { practiceThisSection(); });
  practiceSectionButton->setSize(280, 64);
  practiceSectionButton->setCornerRadius(app_theme::controlRadius());
  retryRow->addView(practiceSectionButton);
  if (timingAnalyticsView) {
    timingAnalyticsView->setSectionSelectionListener([this]() { updatePracticeSectionAction(); });
  }
  updatePracticeSectionAction();
  actionHost->addView(retryRow);
}

void ResultScene::buildResultTouchControls() {
  if (rootLayout == nullptr || resultTouchControlsOverlay != nullptr) {
    return;
  }
  ResultTouchControlAvailability availability{.back = true};
  const auto *local = localSource();
  const auto *remote = remoteSource();
  if (local != nullptr) {
    if (isCourseStageResult()) {
      availability.next = true;
      availability.exportPhoto = !local->autoPlayResult;
    } else if (isCourseFinalResult()) {
      availability.courseDetails = local->courseOptions.session != nullptr;
      const auto &course = local->courseOptions;
      availability.replay = course.session != nullptr &&
                             course.session->courseReplayData != nullptr &&
                             !course.session->courseReplayData->stages.empty();
      availability.retrySame = course.session != nullptr &&
                              course.session->modernCourseResultBrowsing &&
                              course.session->modernCourseRetrySameAllowed;
      availability.exportPhoto = !local->autoPlayResult;
    } else {
      availability.replay = local->replayResult;
      availability.retry = !local->replayResult;
      availability.retrySame = !local->replayResult &&
                              local->retrySameAllowed &&
                              (local->retryData.has_value()
                                   ? play_options::hasSamePatternRandomization(
                                         *local->retryData)
                                   : play_options::hasSamePatternRandomization(
                                         local->meta));
      availability.rankings = true;
      availability.exportPhoto = !local->autoPlayResult;
      // A selected skin does not build the native timing-section picker.
      // Do not expose an action that cannot produce a practice request.
      availability.selectSection = false;
    }
  } else if (remote != nullptr) {
    availability.rankings = remote->rankingQuery.has_value();
    availability.exportPhoto = true;
  }
  if (persistenceDecisionRequired()) {
    availability.retry = false;
    availability.retrySame = false;
    availability.replay = false;
    availability.next = false;
  }
  availability.share = availability.exportPhoto &&
      (TARGET_PLATFORM == iOS || TARGET_PLATFORM == Android);
  resultTouchControlsDecisionRequired = persistenceDecisionRequired();

  const auto presentation = makeResultTouchControlPresentation(
      {.skinSelected = true,
       .hidden = resultTouchControlsHidden},
      availability);
  if (!presentation.showsControls && !presentation.capturesRestoreTouch) {
    return;
  }

  auto *overlay = new View();
  overlay->setName("resultTouchControlsOverlay");
  overlay->setPositionType(YGPositionTypeAbsolute);
  overlay->setPosition(Edge::Left, 0);
  overlay->setPosition(Edge::Top, 0);
  overlay->setWidth(static_cast<float>(rendering::window_width));
  overlay->setHeight(static_cast<float>(rendering::window_height));
  overlay->setZIndex(1900);

  auto *panel = new View();
  panel->setName("resultTouchControlsPanel");
  panel->setPositionType(YGPositionTypeAbsolute);
  panel->setPosition(Edge::Left, 12.0F);
  panel->setPosition(Edge::Right, 12.0F);
  panel->setPosition(Edge::Bottom, 12.0F);
  panel->setFlexDirection(FlexDirection::Row);
  panel->setAlignItems(YGAlignCenter);
  panel->setJustifyContent(YGJustifyCenter);
  panel->setFlexWrap(YGWrapWrap);
  panel->setGap(8.0F);
  panel->setPadding(Edge::All, 8.0F);
  panel->setCornerRadius(app_theme::controlRadius());
  panel->setBackgroundColor(app_theme::panelSubtle());

  const auto addAction = [this, panel, local](
                             ResultTouchControlAction action) {
    std::string label;
    Color accent = app_theme::cyan();
    std::function<void()> callback;
    bool enabled = true;
    switch (action) {
    case ResultTouchControlAction::Back:
      label = i18n::tr("result.back.label");
      callback = [this]() {
        const auto *current = localSource();
        if (current != nullptr && isCourseStageResult() &&
            !current->courseOptions.savedResultBrowsing) {
          showCourseExitConfirmation();
        } else {
          exitResult();
        }
      };
      break;
    case ResultTouchControlAction::Retry:
      label = i18n::tr("result.gameplay.retry.label");
      accent = app_theme::primaryAction();
      callback = [this, local]() {
        if (local == nullptr) return;
        const bool canRetrySame = local->retrySameAllowed &&
                                  (local->retryData.has_value()
                                       ? play_options::hasSamePatternRandomization(
                                             *local->retryData)
                                       : play_options::hasSamePatternRandomization(
                                             local->meta));
        startRetry(local->practiceOptions.enabled || !canRetrySame);
      };
      break;
    case ResultTouchControlAction::RetrySame:
      label = i18n::tr("result.retry_same.label");
      accent = app_theme::successAction();
      callback = [this]() {
        if (isCourseFinalResult()) {
          startModernCourseRetrySame();
        } else {
          startRetry(true);
        }
      };
      break;
    case ResultTouchControlAction::Replay:
      label = i18n::tr("result.replay.label");
      accent = app_theme::infoAction();
      callback = [this]() {
        if (isCourseFinalResult()) {
          startCourseReplay();
        } else {
          startReplay();
        }
      };
      break;
    case ResultTouchControlAction::Rankings:
      label = i18n::tr("result.rankings.label");
      accent = app_theme::infoAction();
      callback = [this]() { openRankings(); };
      enabled = rankingsAvailable();
      break;
    case ResultTouchControlAction::Share:
      label = i18n::tr("result.share.label");
      accent = app_theme::violetAction();
      callback = [this]() { exportPhoto(true); };
      break;
    case ResultTouchControlAction::ExportPhoto:
      label = i18n::tr("result.export.label");
      accent = app_theme::violetAction();
      callback = [this]() { exportPhoto(); };
      break;
    case ResultTouchControlAction::SelectSection:
      label = i18n::tr("result.section.label");
      accent = app_theme::successAction();
      callback = [this]() { practiceThisSection(); };
      break;
    case ResultTouchControlAction::Next:
      label = i18n::tr("result.next.label");
      accent = app_theme::successAction();
      callback = [this]() { continueCourse(); };
      break;
    case ResultTouchControlAction::CourseDetails:
      label = i18n::tr("result.course.details.label");
      callback = [this]() { showCourseDetails(); };
      break;
    case ResultTouchControlAction::Hide:
      label = i18n::tr("result.hide.label");
      accent = app_theme::textSecondary();
      callback = [this]() { setResultTouchControlsHidden(true); };
      break;
    }
    auto *button = new Button();
    auto *text = new TextView(app_theme::font, 18);
    text->setText(label);
    text->setAlign(TextView::CENTER);
    text->setVAlign(TextView::MIDDLE);
    text->setColor(app_theme::sdl(app_theme::textPrimary()));
    if (action == ResultTouchControlAction::ExportPhoto) {
      resultTouchExportPhotoText = text;
    }
    button->setContentView(text);
    button->setSize(142, 48);
    button->setCornerRadius(app_theme::controlRadius());
    button->setBackgroundColors(app_theme::control(),
                                app_theme::controlHover(),
                                app_theme::controlPressed());
    button->setBorderColors(app_theme::withAlpha(accent, 140),
                            app_theme::withAlpha(accent, 190), accent);
    button->setStyledBorderWidth(1);
    button->setEnabled(enabled);
    button->setOnClickListener([this, callback = std::move(callback)] {
      if (!resultModalOpen()) callback();
    });
    panel->addView(button);
  };
  for (const auto action : presentation.actions) {
    addAction(action);
  }
  overlay->addView(panel);

  auto *restore = new Button();
  restore->setName("resultTouchControlsRestore");
  restore->setPositionType(YGPositionTypeAbsolute);
  restore->setPosition(Edge::Left, 0);
  restore->setPosition(Edge::Top, 0);
  restore->setWidth(static_cast<float>(rendering::window_width));
  restore->setHeight(static_cast<float>(rendering::window_height));
  restore->setBackgroundColors(Color(0, 0, 0, 0), Color(0, 0, 0, 0),
                               Color(0, 0, 0, 0));
  restore->setOnClickListener([this]() {
    if (!resultModalOpen()) setResultTouchControlsHidden(false);
  });
  restore->setVisible(presentation.capturesRestoreTouch);
  restore->setDisplay(presentation.capturesRestoreTouch ? YGDisplayFlex
                                                         : YGDisplayNone);
  overlay->addView(restore);

  resultTouchControlsOverlay = overlay;
  resultTouchControlsPanel = panel;
  resultTouchControlsRestore = restore;
  viewportLayout->addView(overlay);
}

void ResultScene::setResultTouchControlsHidden(bool hidden) {
  resultTouchControlsHidden = hidden;
  if (resultTouchControlsPanel == nullptr || resultTouchControlsRestore == nullptr) {
    return;
  }
  resultTouchControlsPanel->setVisible(!hidden);
  resultTouchControlsPanel->setDisplay(hidden ? YGDisplayNone : YGDisplayFlex);
  resultTouchControlsRestore->setVisible(hidden);
  resultTouchControlsRestore->setDisplay(hidden ? YGDisplayFlex
                                                : YGDisplayNone);
  if (rootLayout != nullptr) {
    rootLayout->applyYogaLayout();
  }
}

void ResultScene::handleResultSkinRenderFailure() {
#if !ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  return;
#else
  if (rootLayout == nullptr) {
    return;
  }
  const bool renderFailed = resultSkinRuntimeFailed_;
  SDL_Log(renderFailed ? "Result skin rendering failed; restoring application controls."
                       : "Result skin could not start; showing application controls.");
  resultSkinSession.reset();
  resultSkinFadeoutStartedMillis.reset();
  resultSkinMouseCapture.reset();
  resultSkinTouchCaptures.clear();
  const auto presentation = makeResultSkinFailurePresentation(true);
  if (presentation.restoreTouchControls) {
    setResultTouchControlsHidden(false);
  }
  if (!presentation.showNotice || resultSkinFailureNotice != nullptr) {
    return;
  }

  auto *notice = new View();
  notice->setName("resultSkinFailureNotice");
  notice->setPositionType(YGPositionTypeAbsolute);
  notice->setPosition(Edge::Left, 24.0F);
  notice->setPosition(Edge::Right, 24.0F);
  notice->setPosition(Edge::Top, 24.0F);
  notice->setFlexDirection(FlexDirection::Row);
  notice->setAlignItems(YGAlignCenter);
  notice->setJustifyContent(YGJustifySpaceBetween);
  notice->setPadding(Edge::All, 16.0F);
  notice->setGap(16.0F);
  notice->setCornerRadius(app_theme::panelRadius());
  notice->setBackgroundColor(app_theme::resultPanelStrong());
  notice->setBorderColor(app_theme::withAlpha(app_theme::coral(), 210));
  notice->setBorderWidth(1);
  notice->setZIndex(2300);

  auto *message = new TextView(app_theme::font, 18);
  message->setText(renderFailed
                       ? i18n::tr("result.result_skin_stopped_rendering_application_controls_restored.message")
                       : i18n::tr("result.result_skin_failed_start_application_controls_available.message"));
  message->setColor(app_theme::sdl(app_theme::textPrimary()));
  message->setWrap(true);
  message->setFlexGrow(1.0F);
  notice->addView(message);

  auto *back = new Button();
  auto *backText = new TextView(app_theme::font, 18);
  backText->setText(i18n::tr("result.back.label"));
  backText->setAlign(TextView::CENTER);
  backText->setVAlign(TextView::MIDDLE);
  backText->setColor(app_theme::sdl(app_theme::textOn(app_theme::primaryAction())));
  back->setContentView(backText);
  back->setSize(128, 48);
  back->setCornerRadius(app_theme::controlRadius());
  back->setBackgroundColors(app_theme::primaryAction(),
                            app_theme::primaryActionHover(),
                            app_theme::primaryActionPressed());
  back->setOnClickListener([this]() {
    const auto *current = localSource();
    if (current != nullptr && isCourseStageResult() &&
        !current->courseOptions.savedResultBrowsing) {
      showCourseExitConfirmation();
    } else {
      exitResult();
    }
  });
  notice->addView(back);

  resultSkinFailureNotice = notice;
  rootLayout->addView(notice);
  rootLayout->applyYogaLayout();
#endif
}

void ResultScene::appendResultSkinRenderDiagnostics() {
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  if (!resultSkinSession) return;
  auto diagnostics = resultSkinSession->takeLastDiagnostics();
  if (!context.skinDiagnosticHistory) return;
  for (auto &diagnostic : diagnostics) {
    try {
      context.skinDiagnosticHistory->append({
          .entry = resultSkinEntry,
          .revisionDigest = resultSkinRevisionDigest,
          .configurationDigest = resultSkinConfigurationDigest,
          .phase = skin::SkinDiagnosticPhase::Session,
          .diagnostic = std::move(diagnostic),
          .luaLine = std::nullopt,
          .frameSerial = context.currentFrame});
    } catch (...) {
    }
  }
#endif
}

void ResultScene::addRemoteButtons() {
  const auto *remote = remoteSource();
  if (remote == nullptr || rootLayout == nullptr) {
    return;
  }
  const auto actions =
      remoteResultSceneActions(remote->rankingQuery.has_value());
  View *actionHost = rootLayout->findViewByName("resultActions");
  if (actionHost == nullptr) {
    actionHost = rootLayout;
  }
  auto *row = new View();
  row->setFlexDirection(FlexDirection::Row);
  row->setAlignItems(YGAlignCenter);
  row->setJustifyContent(YGJustifyCenter);
  row->setFlexWrap(YGWrapWrap);
  row->setGap(14);

  const auto makeButton = [](const std::string &label, const Color &normal,
                             const Color &hover, const Color &pressed,
                             const Color &border,
                             std::function<void()> action) {
    auto *button = new Button();
    auto *text = new TextView(app_theme::font, 24);
    text->setText(label);
    text->setAlign(TextView::CENTER);
    text->setVAlign(TextView::MIDDLE);
    text->setColor(app_theme::sdl(app_theme::textOn(normal)));
    button->setContentView(text);
    button->setOnClickListener(std::move(action));
    button->setSize(232, 64);
    button->setCornerRadius(app_theme::controlRadius());
    button->setBackgroundColors(normal, hover, pressed);
    button->setBorderColors(app_theme::withAlpha(border, 150),
                            app_theme::withAlpha(border, 190),
                            app_theme::withAlpha(border, 220));
    button->setStyledBorderWidth(1);
    return button;
  };

  if (actions.rankings) {
    rankingsButton =
        makeButton(i18n::tr("result.rankings.label"), app_theme::infoAction(),
                   app_theme::infoActionHover(), app_theme::infoActionPressed(),
                   app_theme::cyan(), [this]() { openRankings(); });
    rankingsButton->setEnabled(rankingsAvailable());
    row->addView(rankingsButton);
  }

  if (actions.exportPhoto) {
    exportPhotoButtonText = new TextView(app_theme::font, 24);
    exportPhotoButtonText->setText(i18n::tr("result.export_photo.label"));
    exportPhotoButtonText->setAlign(TextView::CENTER);
    exportPhotoButtonText->setVAlign(TextView::MIDDLE);
    exportPhotoButtonText->setColor(
        app_theme::sdl(app_theme::textOn(app_theme::violetAction())));
    exportPhotoButton = makeButton(
        i18n::tr("result.export_photo.label"), app_theme::violetAction(), app_theme::violetActionHover(),
        app_theme::violetActionPressed(), app_theme::violetActionHover(),
        [this]() { exportPhoto(); });
    exportPhotoButton->setContentView(exportPhotoButtonText);
    row->addView(exportPhotoButton);
    if (TARGET_PLATFORM == iOS || TARGET_PLATFORM == Android) {
      row->addView(makeShareButton());
    }
  }
  actionHost->addView(row);
}

void ResultScene::addRemoteIrStatus() {
  const auto *remote = remoteSource();
  if (remote == nullptr || rootLayout == nullptr || irResultStatus != nullptr) {
    return;
  }
  const auto actions =
      remoteResultSceneActions(remote->rankingQuery.has_value());
  if (!actions.readOnlyIrUploaded) {
    return;
  }
  normalResultActions = rootLayout->findViewByName("resultActions");
  auto *status = new View();
  status->setName("irResultStatus");
  status->setWidthPercent(100.0F);
  status->setHeight(72.0F);
  status->setMinHeight(72.0F);
  status->setFlexShrink(0.0F);
  status->setPadding(Edge::All, 12.0F);
  status->setFlexDirection(FlexDirection::Row);
  status->setAlignItems(YGAlignCenter);
  status->setGap(12.0F);
  status->setBackgroundColor(app_theme::resultPanelStrong());
  status->setCornerRadius(app_theme::panelRadius());
  status->setBorderColor(app_theme::withAlpha(app_theme::lime(), 170));
  status->setBorderWidth(1);

  auto *irLabel = new TextView(app_theme::font, 20);
  irLabel->setName("remoteIrLabel");
  irLabel->setText("IR");
  irLabel->setColor(app_theme::sdl(app_theme::lime()));
  irLabel->setWidth(28.0F);
  irLabel->setHeight(32.0F);
  status->addView(irLabel);

  auto *check = new TextView(ui_icons::kFontAwesomeSolidPath, 18);
  check->setName("remoteIrUploadedCheck");
  check->setText(ui_icons::textForCodepoint(0xf00c));
  check->setColor(app_theme::sdl(app_theme::lime()));
  check->setWidth(24.0F);
  check->setHeight(32.0F);
  status->addView(check);

  irResultStatusText = new TextView(app_theme::font, 20);
  irResultStatusText->setText(i18n::tr("result.bokutachi_uploaded.label"));
  irResultStatusText->setColor(app_theme::sdl(app_theme::textPrimary()));
  irResultStatusText->setFlex(1.0F);
  irResultStatusText->setHeight(32.0F);
  status->addView(irResultStatusText);

  irResultDetailText = new TextView(app_theme::font, 16);
  irResultDetailText->setName("remoteIrReadOnlyStatus");
  irResultDetailText->setText(i18n::tr("result.read_only_synchronized_result.label"));
  irResultDetailText->setColor(app_theme::sdl(app_theme::textSecondary()));
  irResultDetailText->setWidth(240.0F);
  irResultDetailText->setHeight(28.0F);
  status->addView(irResultDetailText);

  if (normalResultActions != nullptr) {
    rootLayout->insertViewBefore(status, normalResultActions);
  } else {
    rootLayout->addView(status);
  }
  irResultStatus = status;
}

bool ResultScene::rankingsAvailable() const {
  if (context.irRankingService == nullptr) {
    return false;
  }
  const auto *remote = remoteSource();
  const auto *local = localSource();
  if (local != nullptr && (isCourseStageResult() || isCourseFinalResult())) {
    return false;
  }
  const std::string providerId = remote == nullptr
      ? ir::firstEnabledRankingProvider(context.settings.irProviders,
                                         context.irDrivers).value_or("")
      : remote->providerId;
  const auto driver = context.irDrivers.find(providerId);
  const auto settings = context.settings.irProviders.find(providerId);
  if (driver == nullptr || !driver->capabilities().chartRankings ||
      settings == context.settings.irProviders.end() ||
      !settings->second.enabled) {
    return false;
  }
  if (remote != nullptr) {
    const auto configuredOrigin =
        ir::normalizeServerOrigin(settings->second.serverOrigin);
    return remote->rankingQuery.has_value() && configuredOrigin.has_value() &&
           *configuredOrigin == remote->serverOrigin;
  }
  return local != nullptr &&
         ir::makeBokutachiRankingQuery(local->meta).value.has_value();
}

void ResultScene::refreshRankingsButton() {
  if (rankingsButton != nullptr) {
    rankingsButton->setEnabled(rankingsAvailable());
  }
}

void ResultScene::requestSelectedResultSkinRankings() {
  if (!rankingsAvailable() || context.irRankingService == nullptr) return;
  const auto *remote = remoteSource();
  const auto *local = localSource();
  if (remote != nullptr && remote->rankingQuery) {
    resultSkinRankingRequest = ir::IrRankingRequest{
        .profileId = context.profileManager.activeProfile().id,
        .providerId = remote->providerId,
        .serverOrigin = remote->serverOrigin,
        .chart = *remote->rankingQuery};
  } else if (local != nullptr) {
    const auto query = ir::makeBokutachiRankingQuery(local->meta);
    const auto providerId = ir::firstEnabledRankingProvider(
        context.settings.irProviders, context.irDrivers);
    if (!query.value || !providerId) return;
    const auto &settings = context.settings.irProviders.at(*providerId);
    resultSkinRankingRequest = ir::IrRankingRequest{
        .profileId = context.profileManager.activeProfile().id,
        .providerId = *providerId,
        .serverOrigin = settings.serverOrigin,
        .chart = *query.value};
  }
  if (resultSkinRankingRequest) {
    const auto key = ir::makeIrRankingCacheKey(*resultSkinRankingRequest);
    if (!key.value) {
      resultSkinRankingRequest.reset();
      return;
    }
    resultSkinRankingRequest->serverOrigin = key.value->serverOrigin;
    resultSkinRankingRequest->chart.chartSha256 = key.value->chartSha256;
    resultSkinRankingGeneration =
        context.irRankingService->open(*resultSkinRankingRequest);
    resultSkinRankingRevision = 0;
  }
}

void ResultScene::updateSelectedResultSkinRankings() {
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  if (!resultSkinSession || !context.irRankingService ||
      !resultSkinRankingRequest) return;
  const auto *local = localSource();
  if (local != nullptr && local->persistenceOptions.irSubmission &&
      context.irSubmissionService) {
    const auto status = context.irSubmissionService->status(
        ir::kTachiProviderId, local->persistenceOptions.irSubmission->attemptId);
    if (resultSkinSubmissionTimers.observe(
            status, std::max(0LL, resultTimerMicros() - resultSkinStartedMicros))) {
      resultSkinRankingRefreshPending = true;
    }
  }
  const bool modalOpen = rankingsModal && rankingsModal->isOpen();
  if (resultSkinRankingRefreshPending && !modalOpen) {
    resultSkinRankingGeneration =
        context.irRankingService->refresh(*resultSkinRankingRequest);
    resultSkinRankingRevision = 0;
    resultSkinRankingRefreshPending = false;
  }
  auto snapshot = context.irRankingService->snapshot();
  const auto &expected = *resultSkinRankingRequest;
  const bool matches = snapshot.request &&
      snapshot.request->profileId == expected.profileId &&
      snapshot.request->providerId == expected.providerId &&
      snapshot.request->serverOrigin == expected.serverOrigin &&
      snapshot.request->chart == expected.chart;
  // The native rankings modal owns pagination while open. Observe its matching
  // request without starting background page loads or replacing it.
  if (!matches || snapshot.state == ir::IrRankingSnapshotState::Closed ||
      snapshot.state == ir::IrRankingSnapshotState::Cancelled) {
    if (!modalOpen) {
      resultSkinRankingGeneration =
          context.irRankingService->open(expected);
      resultSkinRankingRevision = 0;
    }
    return;
  }
  if (snapshot.generation != resultSkinRankingGeneration) {
    if (!modalOpen) return;
    resultSkinRankingGeneration = snapshot.generation;
    resultSkinRankingRevision = 0;
  }
  // A completed page can arrive during the re-read below, or an older
  // request can stop blocking pagination without publishing a revision.
  if (!modalOpen && snapshot.state == ir::IrRankingSnapshotState::Succeeded &&
      snapshot.ranking && snapshot.ranking->nextPageToken &&
      !snapshot.loadingNextPage && !snapshot.paginationBlocked &&
      context.irRankingService->loadNextPage(snapshot.generation)) {
    snapshot = context.irRankingService->snapshot();
  }
  if (snapshot.revision == resultSkinRankingRevision) return;
  resultSkinRankingRevision = snapshot.revision;
  resultSkinRanking = result_skin_ir::projectRanking(snapshot);
  if (resultSkinPendingRankingPosition && resultSkinRanking.totalPlayers &&
      *resultSkinRanking.totalPlayers > 0) {
    setResultSkinRankingPosition(*resultSkinPendingRankingPosition);
  } else if (!resultSkinRankingOffsetManuallyChosen && resultSkinRanking.currentUserRank) {
    resultSkinRankingOffset = result_skin_ir::automaticRankingOffset(resultSkinRanking);
  }
#endif
}

void ResultScene::openRankings() {
  if (resultModalOpen()) return;
  if (!rankingsAvailable() || rankingOverlayPortal == nullptr ||
      context.irRankingService == nullptr) {
    refreshRankingsButton();
    return;
  }
  const auto *remote = remoteSource();
  const auto *local = localSource();
  const std::string providerId = remote == nullptr
      ? ir::firstEnabledRankingProvider(context.settings.irProviders,
                                         context.irDrivers).value_or("")
      : remote->providerId;
  std::optional<ir::IrChartQuery> chartQuery;
  std::string serverOrigin;
  std::string title;
  std::optional<ir::IrLocalComparison> comparison;
  if (remote != nullptr) {
    chartQuery = remote->rankingQuery;
    serverOrigin = remote->serverOrigin;
    title = remote->score.title.empty() ? i18n::tr("result.synchronized_chart.label")
                                        : remote->score.title;
    comparison = ir::IrLocalComparison{
        .label = i18n::tr("result.play.label"),
        .score = remote->score.score,
        .maxScore = result_contract::maximumScoreForNotes(
                        remote->score.noteCount)
                        .value_or(0),
        .clearType = remote->score.lampRank,
        .badPoints = remote->score.badPoints,
        .maxCombo = remote->score.maxCombo,
    };
  } else if (local != nullptr) {
    const auto query = ir::makeBokutachiRankingQuery(local->meta);
    const auto settings = context.settings.irProviders.find(providerId);
    if (query.value && settings != context.settings.irProviders.end()) {
      chartQuery = *query.value;
      serverOrigin = settings->second.serverOrigin;
      title = local->meta.Title.empty() ? i18n::tr("result.completed_chart.label") : local->meta.Title;
      comparison = ir::IrLocalComparison{
          .label = i18n::tr("result.play.label"),
          .score = local->resultState.getScore(),
          .maxScore = result_contract::maximumScoreForNotes(
                          local->meta.TotalNotes)
                          .value_or(0),
          .clearType = local->currentClearRankOverride.value_or(
              local->resultState.getClearTypeRank()),
          .badPoints = rankingBadPoints(local->resultState, local->meta.TotalNotes),
          .maxCombo = local->resultState.maxCombo,
      };
    }
  }
  if (!chartQuery.has_value() || serverOrigin.empty()) {
    refreshRankingsButton();
    return;
  }
  if (!rankingsModal) {
    rankingsModal = std::make_unique<ir::IrRankingModal>(
        *rankingOverlayPortal, *context.irRankingService);
  }
  rankingsModal->open({.profileId = context.profileManager.activeProfile().id,
       .providerId = providerId,
       .serverOrigin = serverOrigin,
       .chart = *chartQuery,
       .localComparison = std::move(comparison)},
      std::move(title));
  if (rankingsModal->isOpen()) beginResultModal();
}

void ResultScene::showCourseDetails() {
  const auto *local = localSource();
  if (local == nullptr || local->courseOptions.session == nullptr ||
      rootLayout == nullptr) return;
  if (courseDetailsModalRoot != nullptr) {
    courseDetailsModalRoot->setVisible(true);
    return;
  }
  courseDetailsModalRoot = new BlockingOverlayView(
      0, 0, rendering::window_width, rendering::window_height);
  courseDetailsModalRoot->setPositionType(YGPositionTypeAbsolute);
  courseDetailsModalRoot->setOnNavigationBack([this] { courseDetailsModalRoot->setVisible(false); });
  courseDetailsModalRoot->setPosition(Edge::Left, 0);
  courseDetailsModalRoot->setPosition(Edge::Top, 0);
  courseDetailsModalRoot->setZIndex(2300);
  courseDetailsModalRoot->setFlexDirection(FlexDirection::Column);
  courseDetailsModalRoot->setAlignItems(YGAlignCenter);
  courseDetailsModalRoot->setJustifyContent(YGJustifyCenter);
  courseDetailsModalRoot->setBackgroundColor(app_theme::scrim());

  auto *panel = new View();
  panel->setName("courseDetailsPanel");
  panel->setSize(std::min(900, rendering::window_width - 32),
                 std::max(1, rendering::window_height - 32));
  panel->setFlexDirection(FlexDirection::Column);
  panel->setAlignItems(YGAlignStretch);
  panel->setPadding(Edge::All, 20);
  panel->setGap(12);
  panel->setCornerRadius(app_theme::panelRadius());
  panel->setBackgroundColor(app_theme::panelStrong());
  const auto label = [](const std::string &text, int size, Color color) {
    auto *view = new TextView(app_theme::font, size);
    view->setText(text);
    view->setColor(app_theme::sdl(color));
    view->setHeight(size + 12);
    view->setFlexShrink(0);
    view->setOverflow(TextView::TextOverflow::Marquee);
    return view;
  };
  panel->addView(label(i18n::tr("result.course.details.label"), 28,
                       app_theme::textPrimary()));
  if (const auto grade = gradeCard(local->presentation)) {
    panel->addView(label(std::string(i18n::tr("result.course.achievement.label")) + ": " +
                            grade->rate + "  ·  " + grade->grade,
                        22, app_theme::cyan()));
  }
  auto *scroll = new ScrollView();
  scroll->setFlex(1);
  scroll->setMinHeight(0);
  auto *content = new View();
  content->setFlexDirection(FlexDirection::Column);
  content->setAlignItems(YGAlignStretch);
  content->setGap(16);
  auto stages = makeCourseStagePresentations(*local->courseOptions.session);
  for (std::size_t index = 0; index < stages.size(); ++index) {
    auto &stage = stages[index];
    auto *row = new View();
    row->setFlexDirection(FlexDirection::Column);
    row->setAlignItems(YGAlignStretch);
    row->setFlexShrink(0);
    row->setPadding(Edge::All, 12);
    row->setGap(6);
    row->setBackgroundColor(app_theme::resultBackdrop());
    row->setCornerRadius(app_theme::controlRadius());
    row->addView(label(std::to_string(index + 1) + ". " + stage.title, 22,
                       app_theme::textPrimary()));
    if (stage.result) {
      const auto &result = *stage.result;
      const auto grade = gradeCard(result);
      row->addView(label(
          std::string(i18n::tr("result.course.achievement.label")) + ": " +
              (grade ? grade->rate : "—") + "  ·  EX " +
              std::to_string(result.score.value_or(0)) + " / " +
              std::to_string(result.maxScore.value_or(0)),
          20, app_theme::cyan()));
      std::ostringstream gauge;
      gauge << std::fixed << std::setprecision(1)
            << result.finalGauge.value_or(0.0F);
      const auto bp = result.badPoints ? std::to_string(*result.badPoints)
          : stage.observedMisses ? "≥" + std::to_string(*stage.observedMisses) : "—";
      row->addView(label(
          "BP " + bp +
              "  ·  " + result.gaugeType.value_or("GAUGE") + " " + gauge.str() + "%",
          18, app_theme::textSecondary()));
      if (!result.gaugeSeries.empty()) {
        auto *graph = new ResultGaugeGraphView(std::move(stage.result->gaugeSeries));
        graph->setHeight(100);
        graph->setFlexShrink(0);
        row->addView(graph);
      }
    } else {
      row->addView(label(i18n::tr("result.course.not_played.label"), 20,
                         app_theme::textMuted()));
    }
    content->addView(row);
  }
  scroll->setContentView(content);
  panel->addView(scroll);
  auto *close = new Button();
  auto *closeText = label(i18n::tr("result.close.label"), 22,
                           app_theme::textPrimary());
  closeText->setAlign(TextView::CENTER);
  closeText->setVAlign(TextView::MIDDLE);
  close->setContentView(closeText);
  close->setHeight(52);
  close->setFlexShrink(0);
  close->setBackgroundColors(app_theme::infoAction(), app_theme::infoActionHover(),
                              app_theme::infoActionPressed());
  close->setCornerRadius(app_theme::controlRadius());
  close->setOnClickListener([this]() { courseDetailsModalRoot->setVisible(false); });
  panel->addView(close);
  courseDetailsModalRoot->addView(panel);
  viewportLayout->addView(courseDetailsModalRoot);
  rootLayout->applyYogaLayout();
}

void ResultScene::addCourseButtons() {
  auto *local = localSource();
  if (local == nullptr || rootLayout == nullptr) {
    return;
  }
  const auto &courseOptions = local->courseOptions;

  View *actionHost = rootLayout->findViewByName("resultActions");
  if (actionHost == nullptr) {
    actionHost = rootLayout;
  }

  auto makeButton = [](const std::string &label, Color normal, Color hover,
                       Color pressed, Color border,
                       std::function<void()> onClick) {
    auto *button = new Button();
    auto *text = new TextView(app_theme::font, 24);
    text->setText(label);
    text->setAlign(TextView::CENTER);
    text->setVAlign(TextView::MIDDLE);
    text->setColor(app_theme::sdl(app_theme::textOn(normal)));
    button->setContentView(text);
    button->setOnClickListener(std::move(onClick));
    button->setSize(232, 64);
    button->setCornerRadius(app_theme::controlRadius());
    button->setBackgroundColors(normal, hover, pressed);
    button->setBorderColors(app_theme::withAlpha(border, 150),
                            app_theme::withAlpha(border, 190),
                            app_theme::withAlpha(border, 220));
    button->setStyledBorderWidth(1);
    return std::pair<Button *, TextView *>(button, text);
  };

  if (isCourseFinalResult() && courseOptions.session != nullptr) {
    auto [detailsButton, ignoredText] = makeButton(
        i18n::tr("result.course.details.label"), app_theme::infoAction(),
        app_theme::infoActionHover(), app_theme::infoActionPressed(),
        app_theme::cyan(), [this]() { showCourseDetails(); });
    (void)ignoredText;
    actionHost->addView(detailsButton);
  }

  if (isCourseStageResult()) {
    auto [nextButton, ignoredText] = makeButton(
        i18n::tr("result.next.label"), app_theme::successAction(), app_theme::successActionHover(),
        app_theme::successActionPressed(), app_theme::lime(),
        [this]() { continueCourse(); });
    (void)ignoredText;
    actionHost->addView(nextButton);
  }

  if (isCourseFinalResult() && courseOptions.session != nullptr &&
      courseOptions.session->courseReplayData != nullptr &&
      !courseOptions.session->courseReplayData->stages.empty()) {
    auto [replayButton, ignoredText] =
        makeButton(i18n::tr("result.replay.label"), app_theme::infoAction(),
                   app_theme::infoActionHover(), app_theme::infoActionPressed(),
                   app_theme::cyan(), [this]() { startCourseReplay(); });
    (void)ignoredText;
    actionHost->addView(replayButton);
  }

  if (isCourseFinalResult() && courseOptions.session != nullptr &&
      courseOptions.session->modernCourseResultBrowsing &&
      courseOptions.session->modernCourseRetrySameAllowed) {
    auto [retrySameButton, ignoredText] =
        makeButton(i18n::tr("result.retry_same.label"), app_theme::successAction(),
                   app_theme::successActionHover(),
                   app_theme::successActionPressed(), app_theme::lime(),
                   [this]() { startModernCourseRetrySame(); });
    (void)ignoredText;
    actionHost->addView(retrySameButton);
  }

  auto [photoButton, photoText] =
      makeButton(i18n::tr("result.export_photo.label"), app_theme::violetAction(),
      app_theme::violetActionHover(), app_theme::violetActionPressed(),
      app_theme::violetActionHover(), [this]() { exportPhoto(); });
  exportPhotoButton = photoButton;
  exportPhotoButtonText = photoText;
  actionHost->addView(exportPhotoButton);
  if (TARGET_PLATFORM == iOS || TARGET_PLATFORM == Android) {
    actionHost->addView(makeShareButton());
  }

  if (auto *backButton =
          dynamic_cast<Button *>(rootLayout->findViewByName("backButton"));
      backButton != nullptr) {
    backButton->setOnClickListener([this]() {
      const auto *local = localSource();
      if (local == nullptr) {
        return;
      }
      if (isCourseStageResult()) {
        if (local->courseOptions.savedResultBrowsing) {
          exitResult();
        } else {
          showCourseExitConfirmation();
        }
      } else {
        exitResult();
      }
    });
  }
}

void ResultScene::buildCourseExitConfirmation() {
  const auto *local = localSource();
  if (local == nullptr) {
    return;
  }
  const auto &courseOptions = local->courseOptions;
  if (!isCourseStageResult() || courseOptions.savedResultBrowsing ||
      rootLayout == nullptr) {
    return;
  }

  auto *overlay = new BlockingOverlayView();
  overlay->setName("courseExitConfirmation");
  overlay->setOnNavigationBack([this] { hideCourseExitConfirmation(); });
  overlay->setPositionType(YGPositionTypeAbsolute);
  overlay->setPosition(Edge::Left, 0);
  overlay->setPosition(Edge::Top, 0);
  overlay->setWidth(static_cast<float>(rendering::window_width));
  overlay->setHeight(static_cast<float>(rendering::window_height));
  overlay->setFlexDirection(FlexDirection::Column);
  overlay->setAlignItems(YGAlignCenter);
  overlay->setJustifyContent(YGJustifyCenter);
  overlay->setBackgroundColor(app_theme::scrim());
  overlay->setZIndex(2400);

  auto *panel = new View();
  panel->setWidth(560);
  panel->setPadding(Edge::All, 26);
  panel->setFlexDirection(FlexDirection::Column);
  panel->setAlignItems(YGAlignStretch);
  panel->setGap(18);
  panel->setBackgroundColor(app_theme::resultPanelStrong());
  panel->setCornerRadius(app_theme::panelRadius());
  panel->setBorderColor(app_theme::withAlpha(app_theme::coral(), 180));
  panel->setBorderWidth(1);
  panel->setShadow(app_theme::cardShadow(), app_theme::kCardShadow);

  auto *title = new TextView(app_theme::boldFont, 30);
  title->setText(i18n::tr("result.leave_course.label"));
  title->setColor(app_theme::sdl(app_theme::textPrimary()));
  title->setAlign(TextView::CENTER);
  title->setHeight(42);
  panel->addView(title);

  auto *message = new TextView(app_theme::font, 20);
  message->setText(i18n::tr("result.course_progress_will_lost.message"));
  message->setColor(app_theme::sdl(app_theme::textSecondary()));
  message->setAlign(TextView::CENTER);
  message->setHeight(32);
  panel->addView(message);

  auto *row = new View();
  row->setFlexDirection(FlexDirection::Row);
  row->setAlignItems(YGAlignCenter);
  row->setJustifyContent(YGJustifyCenter);
  row->setGap(14);

  auto makeModalButton = [](const std::string &label, Color normal, Color hover,
                            Color pressed, Color border,
                            std::function<void()> onClick) {
    auto *button = new Button();
    auto *text = new TextView(app_theme::font, 22);
    text->setText(label);
    text->setAlign(TextView::CENTER);
    text->setVAlign(TextView::MIDDLE);
    text->setColor(app_theme::sdl(app_theme::textOn(normal)));
    button->setContentView(text);
    button->setOnClickListener(std::move(onClick));
    button->setSize(208, 58);
    button->setCornerRadius(app_theme::controlRadius());
    button->setBackgroundColors(normal, hover, pressed);
    button->setBorderColors(app_theme::withAlpha(border, 150),
                            app_theme::withAlpha(border, 190),
                            app_theme::withAlpha(border, 220));
    button->setStyledBorderWidth(1);
    return button;
  };

  row->addView(
      makeModalButton(i18n::tr("result.cancel.label"), app_theme::control(), app_theme::controlHover(),
      app_theme::controlPressed(), app_theme::hairlineSubtle(),
      [this]() { hideCourseExitConfirmation(); }));
  row->addView(makeModalButton(i18n::tr("result.back_menu.label"), app_theme::warningAction(),
                               app_theme::warningActionHover(),
                               app_theme::warningActionPressed(),
      app_theme::coral(), [this]() { exitResult(); }));
  panel->addView(row);
  overlay->addView(panel);
  overlay->setVisible(false);
  courseExitConfirmation = overlay;
  viewportLayout->addView(overlay);
}

void ResultScene::showCourseExitConfirmation() {
  if (courseExitConfirmation != nullptr && !resultModalOpen()) {
    courseExitConfirmation->setVisible(true);
    beginResultModal();
    viewportLayout->applyYogaLayout();
  }
}

void ResultScene::hideCourseExitConfirmation() {
  if (courseExitConfirmation != nullptr) {
    courseExitConfirmation->setVisible(false);
    resultTimerMicros();
    viewportLayout->applyYogaLayout();
  }
}

bool ResultScene::recordCourseStageRestTime() {
  auto *local = localSource();
  if (local == nullptr || !isCourseStageResult() ||
      local->courseStageRestRecorded ||
      local->courseOptions.session == nullptr ||
      local->courseOptions.savedResultBrowsing ||
      local->courseOptions.session->courseReplayPlayback ||
      local->courseStageResultShownMicros <= 0) {
    return true;
  }

  local->courseStageRestRecorded = true;
  return local->courseOptions.session->recordRestMicrosAfterCurrentStage(
      nowMicros() - local->courseStageResultShownMicros);
}

Button *ResultScene::makeShareButton() {
  auto *button = new Button();
  auto *label = new TextView(app_theme::font, 24);
  label->setText(i18n::tr("result.share.label"));
  label->setAlign(TextView::CENTER);
  label->setVAlign(TextView::MIDDLE);
  label->setColor(app_theme::sdl(app_theme::textOn(app_theme::violetAction())));
  button->setContentView(label);
  button->setSize(160, 64);
  button->setCornerRadius(app_theme::controlRadius());
  button->setBackgroundColors(app_theme::violetAction(),
      app_theme::violetActionHover(), app_theme::violetActionPressed());
  button->setOnClickListener([this]() { exportPhoto(true); });
  button->setEnabled(localSource() == nullptr || !localSource()->autoPlayResult);
  return button;
}

void ResultScene::exportPhoto(bool share) {
  const auto *local = localSource();
  const auto *remote = remoteSource();
  if ((local != nullptr && local->autoPlayResult) || resultPhotoExportInProgress) {
    return;
  }

  if (local == nullptr && remote == nullptr) {
    return;
  }

  resultPhotoExportInProgress = true;
  if (!share) setResultPhotoExportPresentation(ResultPhotoExportPresentation::Saving);
  const auto &presentation = local != nullptr ? local->presentation : remote->presentation;
  const auto grade = gradeCard(presentation);
  const std::string shareText = makeResultShareText(
      presentation.title, local != nullptr ? local->meta.SubTitle : "",
      presentation.lampComparison ? presentation.lampComparison->current.value : "",
      grade ? grade->grade : "");
  const auto exportImage = [&](const result_image_export::ExportOptions &options) {
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
    if (resultSkinSession) {
      auto skinData = makeResultSkinData();
      skinData.showControls = false;
      const long long elapsedMillis =
          std::max(0LL, (resultTimerMicros() - resultSkinStartedMicros) / 1000LL);
      const auto renderSkin =
          [this, &skinData, elapsedMillis](RenderContext &renderContext) {
            if (resultSkinSession->requiresRuntimeStringRefresh(skinData) &&
                !resultSkinSession->refreshRuntimeStrings(skinData)) {
              appendResultSkinRenderDiagnostics();
              return false;
            }
            const bool rendered = resultSkinSession->renderForExport(
                renderContext, skinData, ++resultSkinFrameSerial, elapsedMillis);
            appendResultSkinRenderDiagnostics();
            return rendered;
          };
      return ResultImageExporter::ExportSkin(
          context, presentation.title, renderSkin, options);
    } else
#endif
    if (remote != nullptr) {
      return ResultImageExporter::Export(context, remote->presentation, options);
    } else {
      const std::optional<ResultPacemakerData> pacemaker =
          pacemakerDataForCurrentResult();
      const auto analyticsModel = timingAnalyticsView
          ? std::make_optional(timingAnalyticsView->selectedModel())
          : makeTimingAnalyticsModel();
      return ResultImageExporter::Export(
          context, local->meta, local->resultState, local->playModeLabel,
          local->laneOrderLabel, local->difficultyLabel, local->previousBest,
          local->previousLampBest,
          local->currentClearLabelOverride, local->currentClearRankOverride,
          local->headerDifficultyLabelOverride, pacemaker, analyticsModel, options);
    }
  };
  const auto result = share ? ResultImageExporter::Share(shareText, exportImage)
                            : exportImage({});
  resultPhotoExportInProgress = false;
  if (share) {
    if (!result.success) {
      SDL_Log("Result sharing failed: %s", result.message.c_str());
      SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,
          i18n::tr("result.share.label"), result.message.c_str(), nullptr);
    }
    return;
  }

  if (result.success) {
    setResultPhotoExportPresentation(ResultPhotoExportPresentation::Saved);
    SDL_Log("Result image exported: %s (%s)",
            fspath_to_utf8(result.outputPath).c_str(), result.message.c_str());
  } else {
    setResultPhotoExportPresentation(ResultPhotoExportPresentation::Failed);
    SDL_Log("Result image export failed: %s (%s)", result.message.c_str(),
            fspath_to_utf8(result.outputPath).c_str());
  }
  if (rootLayout != nullptr) {
    rootLayout->applyYogaLayout();
  }

  defer(
      [this]() {
        if (!resultPhotoExportInProgress) {
          setResultPhotoExportPresentation(ResultPhotoExportPresentation::Ready);
          if (rootLayout != nullptr) {
            rootLayout->applyYogaLayout();
          }
        }
        return true;
      },
      result.success ? 1800 : 1400, true);
}

void ResultScene::setResultPhotoExportPresentation(
    ResultPhotoExportPresentation presentation) {
  const std::string label(resultPhotoExportLabel(presentation));
  if (exportPhotoButtonText != nullptr) {
    exportPhotoButtonText->setText(label);
  }
  if (resultTouchExportPhotoText != nullptr) {
    resultTouchExportPhotoText->setText(label);
  }
}

void ResultScene::showRetryFailure(bool sourceUnavailable) {
  if (rootLayout == nullptr) return;
  if (retryFailureNotice == nullptr) {
    retryFailureNotice = new TextView(app_theme::font, 20);
    retryFailureNotice->setPositionType(YGPositionTypeAbsolute);
    retryFailureNotice->setPosition(Edge::Left, 24.0F);
    retryFailureNotice->setPosition(Edge::Right, 24.0F);
    retryFailureNotice->setPosition(Edge::Top, 24.0F);
    retryFailureNotice->setPadding(Edge::All, 16.0F);
    retryFailureNotice->setAlign(TextView::CENTER);
    retryFailureNotice->setWrap(true);
    retryFailureNotice->setCornerRadius(app_theme::panelRadius());
    retryFailureNotice->setThemedColor(app_theme::textPrimary);
    retryFailureNotice->setBackgroundColor(app_theme::resultPanelStrong());
    retryFailureNotice->setBorderColor(app_theme::withAlpha(app_theme::coral(), 210));
    retryFailureNotice->setBorderWidth(1);
    retryFailureNotice->setZIndex(2300);
    rootLayout->addView(retryFailureNotice);
  }
  retryFailureNotice->setText(
      sourceUnavailable ? i18n::tr("gameplay.retry_source_unavailable.message")
                        : i18n::tr("gameplay.retry_audio_failed.message"));
  rootLayout->applyYogaLayout();
}

void ResultScene::continueCourse() {
  auto *local = localSource();
  if (local == nullptr) {
    return;
  }
  auto session = local->courseOptions.session;
  if (!isCourseStageResult() || session == nullptr ||
      local->courseTransitionStarted) {
    return;
  }
  local->courseTransitionStarted = true;
  (void)recordCourseStageRestTime();

  if (local->courseOptions.savedResultBrowsing) {
    if (session->currentIndex + 1 >= session->completedResults.size()) {
      showCourseResult();
      return;
    }
    ++session->currentIndex;
    showSavedCourseStage();
    return;
  }

  if (session->courseReplayPlayback) {
    if (!session->hasNextCourseReplayStage()) {
      showCourseResult();
      return;
    }

    session->currentIndex++;
    startCourseReplayStage(session);
    return;
  }

  const float finalGauge = session->courseCarriedGauge() != nullptr
                               ? session->courseCarriedGauge()->currentGauge
                               : local->resultState.currentGauge;
  if (!session->hasNextChart() || finalGauge <= 0.0f) {
    showCourseResult();
    return;
  }

  session->currentIndex++;
  const bms_parser::ChartMeta *nextMeta = session->currentMeta();
  if (nextMeta == nullptr || nextMeta->BmsPath.empty()) {
    showCourseResult();
    return;
  }

  if (session->directoryAutoplay && session->currentIndex > 0 &&
      resumeDirectoryDecide(context, local->practiceOptions.returnScene, session,
                            local->guidedAccessReminderSkipped)) {
    return;
  }

  std::atomic_bool parseCancelled = false;
  const ReplayData *retrySetup =
      session->courseRetrySameStageSetup(session->currentIndex);
  std::unique_ptr<bms_parser::Chart> nextChart =
      session->takePreparedCourseChart(session->currentIndex);
  const bool prepared = nextChart != nullptr;
  if (nextChart == nullptr) {
    try {
      nextChart = retrySetup != nullptr
                      ? play_options::prepareReplayChart(
                            nextMeta->BmsPath, *retrySetup, parseCancelled)
                      : play_options::parseChart(nextMeta->BmsPath,
                                                 parseCancelled, "course");
    } catch (const std::exception &e) {
      SDL_Log("Course parse failed %s: %s",
              fspath_to_utf8(nextMeta->BmsPath).c_str(), e.what());
      archive_file::appendDebugLogLine(
          "Course parse exception: " + fspath_to_utf8(nextMeta->BmsPath) +
          ": " + e.what());
      showCourseResult();
      return;
    }
  }
  if (nextChart == nullptr || parseCancelled ||
      (!retrySetup && !play_options::matchesSelectedChart(nextMeta->SHA256, *nextChart))) {
    showCourseResult();
    return;
  }
  // Keep the prepared chart and stage options intact until audio is ready.
  context.jukebox.stop();
  const auto media = context.jukebox.loadChart(*nextChart, true, parseCancelled);
  if (!media.success || parseCancelled) {
    if (prepared)
      session->preparedCourseCharts[session->currentIndex] = std::move(nextChart);
    --session->currentIndex;
    local->courseTransitionStarted = false;
    showRetryFailure(false);
    return;
  }
  play_options::PlayOptionReplayInfo playInfo;
  if (retrySetup != nullptr) {
    session->applyReplayStagePlayOptions(*retrySetup);
    playInfo = {.option = retrySetup->playOption,
                .seed = retrySetup->playOptionSeed,
                .option2 = retrySetup->playOption2,
                .seed2 = retrySetup->playOption2Seed};
  } else {
    applyCourseConstraintsToChart(*nextChart, session->constraints);
    playInfo = play_options::applySelectedPlayOptions(
        *nextChart, session->requestedPlayOption,
        session->requestedPlayOption2, session->doublePlayFlip);
    applyEffectiveLongNoteModeToChart(*nextChart, session->longNoteMode);
    session->playOption = playInfo.option;
    session->playOptionSeed = playInfo.seed;
    session->playOption2 = playInfo.option2;
    session->playOption2Seed = playInfo.seed2;
  }

  StartOptions nextOptions =
      retrySetup != nullptr
          ? makeCourseRetrySameStageStartOptions(session, *retrySetup)
          : StartOptions{};
  if (retrySetup == nullptr) {
    nextOptions.startPosition = 0;
    nextOptions.autoKeySound = session->autoKeySound;
    nextOptions.autoPlay = session->autoPlay;
    nextOptions.gaugeType = session->gaugeType;
    nextOptions.gaugeProfile = session->gaugeProfile;
    nextOptions.gaugeAutoShift = session->gaugeAutoShift;
    nextOptions.gaugeAutoShiftLowerBound =
        session->gaugeAutoShiftLowerBound;
    nextOptions.playOption = playInfo.option;
    nextOptions.playOptionSeed = playInfo.seed;
    nextOptions.playOption2 = playInfo.option2;
    nextOptions.playOption2Seed = playInfo.seed2;
    nextOptions.doublePlayFlip = nextChart->Meta.IsDP && session->doublePlayFlip;
    nextOptions.longNoteMode = session->longNoteMode;
    nextOptions.assistOption = session->assistOption;
    nextOptions.playback = course_rules::kRequiredPlaybackRate;
    nextOptions.clubMode = local->attemptProvenance.clubMode;
    nextOptions.courseSession = session;
    nextOptions.courseConstraints = session->constraints;
    nextOptions.ruleset = session->ruleset;
    nextOptions.requiredRulesetDescriptor = session->rulesetDescriptor;
    nextOptions.ownsChart = true;
  }
  nextOptions.returnScene = local->practiceOptions.returnScene;
  nextOptions.guidedAccessReminderSkipped = local->guidedAccessReminderSkipped;

  context.sceneManager->changeScene(
      std::make_unique<GamePlayScene>(context, std::move(nextChart),
                                      std::move(nextOptions)),
      false);
}

void ResultScene::showSavedCourseStage() {
  auto *local = localSource();
  if (local == nullptr) {
    return;
  }
  auto session = local->courseOptions.session;
  if (session == nullptr ||
      session->currentIndex >= session->completedResults.size()) {
    exitResult();
    return;
  }
  const auto &result = session->completedResults[session->currentIndex];
  const ReplayData *stageReplay = nullptr;
  bms_parser::Chart *replayChart = nullptr;
  ScoreProvenance provenance = ScoreProvenance::Legacy();
  if (session->modernCourseResultBrowsing) {
    if (session->currentIndex >= session->stageProvenance.size() ||
        !session->stageProvenance[session->currentIndex].has_value()) {
      exitResult();
      return;
    }
    provenance = *session->stageProvenance[session->currentIndex];
    stageReplay = session->resultBrowseStageReplay(session->currentIndex);
    replayChart = session->resultBrowseReplayChart(session->currentIndex);
    if (stageReplay != nullptr) {
      session->applyReplayStagePlayOptions(*stageReplay);
    }
  } else {
    if (session->courseReplayData == nullptr ||
        session->currentIndex >= session->courseReplayData->stages.size()) {
      exitResult();
      return;
    }
    const auto &replay =
        session->courseReplayData->stages[session->currentIndex].replay;
    session->applyReplayStagePlayOptions(replay);
    stageReplay = &replay;
    provenance = replay.provenance;
  }
  context.sceneManager->changeScene(
      std::make_unique<ResultScene>(
          context, result.meta, result.state, provenance, stageReplay,
          ResultPersistenceOptions{}, nullptr,
          ResultPracticeOptions{
              .returnScene = local->practiceOptions.returnScene},
          false,
          ResultCourseOptions{.mode = ResultCourseMode::Stage,
                              .session = session,
                              .savedResultBrowsing = true},
          std::string{}, std::unique_ptr<bms_parser::Chart>{}, replayChart,
          std::nullopt, stageReplay, std::nullopt, true, ResultTableContext{},
          result.gameplayGraph, session->modernCoursePlayedAtUnixMillis,
          local->guidedAccessReminderSkipped),
      false);
}

void ResultScene::showCourseResult() {
  auto *local = localSource();
  if (local == nullptr) {
    return;
  }
  auto session = local->courseOptions.session;
  if (session == nullptr) {
    exitResult();
    return;
  }

  bms_parser::ChartMeta courseMeta = courseResultMetaForSession(*session);
  RhythmState courseState = courseResultStateForSession(*session);
  context.sceneManager->changeScene(
      std::make_unique<ResultScene>(
          context, courseMeta, courseState, session->aggregateProvenance(),
          nullptr, ResultPersistenceOptions{}, nullptr,
          ResultPracticeOptions{
              .returnScene = local->practiceOptions.returnScene},
          false,
          ResultCourseOptions{.mode = ResultCourseMode::CourseResult,
                              .session = session,
                              .savedResultBrowsing =
                                  local->courseOptions.savedResultBrowsing},
          std::string{}, std::unique_ptr<bms_parser::Chart>{}, nullptr,
          std::nullopt, nullptr, std::nullopt, true, ResultTableContext{},
          courseGameplayGraphForSession(*session, courseState),
          session->modernCoursePlayedAtUnixMillis,
          local->guidedAccessReminderSkipped),
      false);
}

void ResultScene::startRetry(bool samePattern) {
  auto *local = localSource();
  if (local == nullptr) {
    return;
  }
  if (local->historicalNoteCount) samePattern = false;
  const std::optional<practice::Configuration> practiceConfiguration =
      local->practiceOptions.session != nullptr
          ? std::optional<practice::Configuration>(
                local->practiceOptions.session->configuration())
          : std::nullopt;
  const audio::PlaybackRate retryPlayback =
      resultRetryPlayback(local->attemptProvenance, practiceConfiguration);
  const auto retryPracticeSession =
      freshPracticeSessionForRetry(local->practiceOptions.session);
  ReplayData retrySource;
  if (local->retryData.has_value()) {
    retrySource = *local->retryData;
  } else {
    retrySource.chartMeta = local->meta;
    retrySource.randomSeed = local->meta.RandomSeed;
    retrySource.randomPrng = local->meta.RandomPrng;
    retrySource.randomValues = local->meta.RandomValues;
    if (local->modernReplayAttemptId) {
      // A result without a BRD has an unmodified display chart. Restore
      // the saved setup before applying it to a fresh copy for play.
      const auto &saved = local->attemptProvenance;
      retrySource.provenance = saved;
      retrySource.playOption = saved.player1.option;
      retrySource.playOptionSeed = saved.player1.seed;
      retrySource.playOption2 = saved.player2.option;
      retrySource.playOption2Seed = saved.player2.seed;
      retrySource.initialGaugeType = saved.gaugeType;
      retrySource.gaugeAutoShift = saved.gaugeAutoShift;
      retrySource.gaugeAutoShiftLowerBound = saved.gaugeAutoShiftLowerBound;
      retrySource.assistOption = saved.assistOption;
    }
  }
  if (local->practiceOptions.enabled) {
    retrySource.playOption = local->practiceOptions.playOption;
    retrySource.playOptionSeed = local->practiceOptions.playOptionSeed;
    retrySource.playOption2 = local->practiceOptions.playOption2;
    retrySource.playOption2Seed = local->practiceOptions.playOption2Seed;
    retrySource.assistOption = local->practiceOptions.assistOption;
    retrySource.initialGaugeType = practiceConfiguration.has_value()
            ? practiceConfiguration->gaugeType
            : local->practiceOptions.gaugeType;
    retrySource.gaugeAutoShift = local->practiceOptions.gaugeAutoShift;
    retrySource.gaugeAutoShiftLowerBound =
        local->practiceOptions.gaugeAutoShiftLowerBound;
  }

  defer(
      [this, retrySource, samePattern, practiceConfiguration, retryPlayback,
       retryPracticeSession]() {
        auto *local = localSource();
        if (local == nullptr) {
          return true;
        }
        std::atomic_bool parseCancelled = false;
        // A session-backed retry opens the skin practice menu again. That
        // menu owns applying its filters, flip, and player modifiers, so it
        // must always receive a pristine chart rather than the completed,
        // already-mutated attempt.
        const bool sessionBackedPracticeRetry = retryPracticeSession != nullptr;
        const bool recalled = local->modernReplayAttemptId.has_value();
        const bool reuseCurrentPattern =
            samePattern && !sessionBackedPracticeRetry &&
            (!recalled || local->retryData.has_value()) &&
            local->reusableRetryChart != nullptr;
        const bool mediaReady = reuseCurrentPattern && !recalled;
        std::unique_ptr<bms_parser::Chart> ownedRetryChart;
        bms_parser::Chart *retryChart = nullptr;
        if (reuseCurrentPattern) {
          // The result and its graph continue to own this chart on failure.
          retryChart = local->reusableRetryChart;
        } else {
          ownedRetryChart = play_options::parseChartForRetry(
              retrySource, local->meta, parseCancelled, samePattern,
              play_options::retryChartLookup(context.chartRepository));
          retryChart = ownedRetryChart.get();
        }
        if (retryChart == nullptr || parseCancelled) {
          showRetryFailure(true);
          return true;
        }

        StartOptions options;
        options.startPosition =
            local->practiceOptions.enabled
                                    ? (practiceConfiguration.has_value()
                                           ? static_cast<unsigned long long>(
                             std::max(0LL, practiceConfiguration->startMicros))
                                           : local->practiceOptions.startPosition)
                                    : 0;
        options.autoKeySound = local->practiceOptions.enabled
                ? (local->practiceOptions.autoPlay ||
                   local->practiceOptions.autoKeySound)
                                    : !context.settings.inputKeysoundEnabled;
        options.autoPlay = local->practiceOptions.enabled
                               ? local->practiceOptions.autoPlay
                                           : false;
        options.gaugeType = practiceConfiguration.has_value()
                                ? practiceConfiguration->gaugeType
                                : retrySource.initialGaugeType;
        options.gaugeAutoShift = practiceConfiguration.has_value()
                ? practiceConfiguration->gaugeAutoShift
                : retrySource.gaugeAutoShift;
        options.gaugeAutoShiftLowerBound =
            practiceConfiguration.has_value()
                ? practiceConfiguration->gaugeAutoShiftLowerBound
                : retrySource.gaugeAutoShiftLowerBound;
        options.longNoteMode = resultRetryLongNoteMode(
            retrySource.chartMeta, local->attemptProvenance);
        options.assistOption = resultRetryAssistOption(retrySource.assistOption);
        options.clubMode = local->attemptProvenance.clubMode;
        options.doublePlayFlip = retryChart->Meta.IsDP && local->attemptProvenance.doublePlayFlip;
        options.pacemakerTarget =
            local->practiceOptions.enabled
                ? pacemaker::kTargetOff
                : pacemaker::normalizeTargetId(
                      context.settings.selectedPacemakerTarget);
        applyResultTableContext(options, local->tableContext);
        options.playback = retryPlayback;
        options.ownsChart = true;
        options.returnScene = local->practiceOptions.returnScene;
        options.guidedAccessReminderSkipped = local->guidedAccessReminderSkipped;
        options.requiredRulesetDescriptor = local->attemptProvenance.ruleset;
        if (const auto completedRuleset =
                gameplayRulesetFromId(local->attemptProvenance.ruleset.id)) {
          options.ruleset = *completedRuleset;
        }
        if (local->practiceOptions.enabled) {
          options.practiceSession = retryPracticeSession;
          options.practiceMenuPreservePlayOptionSeeds = samePattern;
          options.practiceMode = retryPracticeSession == nullptr;
          options.practiceLeadInMicros =
              retryPracticeSession == nullptr
                  ? local->practiceOptions.leadInMicros
                  : 0;
          if (practiceConfiguration.has_value()) {
            options.judgeWindowScalePercent =
                practiceConfiguration->judge.scalePercent;
            options.startingGaugePercent =
                practiceConfiguration->startingGaugePercent;
          }
          options.longNoteMode = local->practiceOptions.longNoteMode;
          if (!options.autoPlay) {
            options.practiceGhostCallback =
                local->practiceOptions.practiceGhostCallback;
          }
          if (options.autoPlay) {
            options.touchVisualizationEnabled = false;
            options.replayGhostRenderingEnabled = false;
          }
        }

        if (!reuseCurrentPattern && !sessionBackedPracticeRetry &&
            options.doublePlayFlip) {
          applyDoublePlayFlipToChart(*retryChart);
        }
        if (reuseCurrentPattern) {
          options.playOption = retrySource.playOption;
          options.playOptionSeed = retrySource.playOptionSeed;
          if (retryChart->Meta.IsDP) {
            options.playOption2 = retrySource.playOption2;
            options.playOption2Seed = retrySource.playOption2Seed;
          }
        } else if (sessionBackedPracticeRetry) {
          options.playOption = retrySource.playOption;
          options.playOptionSeed = retrySource.playOptionSeed;
          options.playOption2 = retrySource.playOption2;
          options.playOption2Seed = retrySource.playOption2Seed;
        } else if (retrySource.playOption.has_value()) {
          if (samePattern &&
              play_options::usesRandomizer(*retrySource.playOption) &&
              !retrySource.playOptionSeed.has_value()) {
            SDL_Log("Cannot retry same pattern: missing play option seed");
            return true;
          }
          const std::optional<long long> optionSeed =
              samePattern ? retrySource.playOptionSeed
                          : std::optional<long long>();
          if (!play_options::applyPlayOptionModifier(
                  *retryChart, *retrySource.playOption, optionSeed, 0,
                  options.playOption, options.playOptionSeed, "retry")) {
            return true;
          }
        }

        if (!reuseCurrentPattern && !sessionBackedPracticeRetry &&
            retryChart->Meta.IsDP &&
            retrySource.playOption2.has_value()) {
          if (samePattern &&
              play_options::usesRandomizer(*retrySource.playOption2) &&
              !retrySource.playOption2Seed.has_value()) {
            SDL_Log("Cannot retry same pattern: missing P2 play option seed");
            return true;
          }
          const std::optional<long long> optionSeed =
              samePattern ? retrySource.playOption2Seed
                          : std::optional<long long>();
          if (!play_options::applyPlayOptionModifier(
                  *retryChart, *retrySource.playOption2, optionSeed, 1,
                  options.playOption2, options.playOption2Seed, "retry")) {
            return true;
          }
        }

        context.jukebox.stop();
        if (!mediaReady) {
          const auto media = recalled
              ? context.jukebox.loadChart(*retryChart, true, parseCancelled)
              : context.jukebox.reloadChartResources(*retryChart, true, parseCancelled);
          if (!media.success || parseCancelled) {
            showRetryFailure(false);
            return true;
          }
        }
        if (reuseCurrentPattern && local->ownedReusableRetryChart) {
          ownedRetryChart = std::move(local->ownedReusableRetryChart);
          local->reusableRetryChart = nullptr;
        }

        if (ownedRetryChart != nullptr) {
          context.sceneManager->changeScene(
              std::make_unique<GamePlayScene>(
                  context, std::move(ownedRetryChart), options),
              false);
        } else {
          options.ownsChart = false;
          context.sceneManager->changeScene(
              std::make_unique<GamePlayScene>(context, retryChart, options),
              false);
        }
        return false;
      },
      0, true);
}

void ResultScene::exitResult() {
  if (persistenceDecisionRequired()) {
    return;
  }
  context.jukebox.stop();
  if (const auto *remote = remoteSource()) {
    (void)executeRemoteResultBack([this, remote]() {
      if (remote->returnScene) context.sceneManager->changeScene(remote->returnScene, false);
      else context.sceneManager->changeScene("MainMenu");
    });
    return;
  }
  const auto *local = localSource();
  if (local != nullptr && local->practiceOptions.returnScene != nullptr) {
    context.sceneManager->changeScene(local->practiceOptions.returnScene,
                                      false);
    return;
  }
  context.sceneManager->changeScene("MainMenu");
}

void ResultScene::startReplay() {
  auto *local = localSource();
  if (local == nullptr || !local->retryData.has_value()) {
    return;
  }

  const ReplayData replaySource = *local->retryData;
  const std::filesystem::path chartPath = local->meta.BmsPath;
  context.jukebox.stop();
  defer(
      [this, replaySource, chartPath]() {
        auto *local = localSource();
        if (local == nullptr) {
          return true;
        }
        std::atomic_bool parseCancelled = false;
        std::unique_ptr<bms_parser::Chart> replayChart;
        if (local->ownedReusableRetryChart != nullptr) {
          replayChart = std::move(local->ownedReusableRetryChart);
          local->reusableRetryChart = nullptr;
        } else {
          replayChart = play_options::prepareReplayChart(
              chartPath, replaySource, parseCancelled);
        }
        if (replayChart == nullptr || parseCancelled) {
          return true;
        }

        context.jukebox.stop();
        context.jukebox.loadChart(*replayChart, true, parseCancelled);
        if (parseCancelled) {
          return true;
        }

        auto replayData = std::make_shared<ReplayData>(replaySource);
        StartOptions replayOptions{
            .startPosition = 0,
            .autoPlay = false,
            .gaugeType = replayData->initialGaugeType,
            .gaugeAutoShift = replayData->gaugeAutoShift,
            .replayData = replayData,
            .ownsChart = true,
        };
        applyResultTableContext(replayOptions, local->tableContext);
        applyReplayProvenanceToStartOptions(replayOptions, *replayData);
        local->watchOptions.applyTo(replayOptions);
        replayOptions.returnScene = local->practiceOptions.returnScene;
        context.sceneManager->changeScene(
            std::make_unique<GamePlayScene>(context, std::move(replayChart),
                                            std::move(replayOptions)),
            false);
        return false;
      },
      0, true);
}

practice::LaunchRequest
ResultScene::makePracticeLaunchRequest(long long startMicros,
                                       long long endMicros) const {
  const auto *local = localSource();
  if (local == nullptr) {
    throw std::logic_error("practice launch is local-result only");
  }
  const practice::LaunchSource source =
      local->practiceOptions.enabled
          ? practice::LaunchSource::PracticeResult
          : ((local->replayResult ||
              (local->modernReplayAttemptId.has_value() &&
               local->retryData.has_value()))
                 ? practice::LaunchSource::ReplayResult
                 : practice::LaunchSource::NormalResult);
  bms_parser::ChartMeta chartMeta = local->meta;
  if (source == practice::LaunchSource::ReplayResult &&
      local->retryData.has_value()) {
    chartMeta =
        practice::mergeReplayLaunchChartMeta(local->meta, *local->retryData);
  }
  practice::LaunchRequest request{
      .chartMeta = chartMeta,
      .startMicros = startMicros,
      .endMicros = endMicros,
      .source = source,
  };
  const ScoreProvenance &rulesetSource =
      source == practice::LaunchSource::ReplayResult &&
              local->retryData.has_value()
          ? local->retryData->provenance
          : local->attemptProvenance;
  request.requiredRulesetDescriptor = rulesetSource.ruleset;
  if (const auto selectedRuleset =
          gameplayRulesetFromId(rulesetSource.ruleset.id)) {
    request.ruleset = *selectedRuleset;
  }
  if (source == practice::LaunchSource::ReplayResult) {
    if (const auto *stage =
            score_provenance::uniqueStageForChart(rulesetSource, chartMeta)) {
      request.replayRulesetSnapshot = *stage;
    }
  }
  if (source == practice::LaunchSource::ReplayResult &&
      local->retryData.has_value()) {
    if (local->modernReplayAttemptId.has_value()) {
      request.modernReplayAttemptId = local->modernReplayAttemptId;
    } else {
      request.replayId = local->retryData->id;
    }
    request.replayPlayOptions =
        practice::launchPlayOptionsFromReplay(*local->retryData);
  }
  return request;
}

std::optional<practice::LaunchRequest>
ResultScene::selectedPracticeLaunchRequest() const {
  if (timingAnalyticsView == nullptr) {
    return std::nullopt;
  }
  const auto selected = timingAnalyticsView->selectedSection();
  if (!selected.has_value()) {
    return std::nullopt;
  }
  return makePracticeLaunchRequest(selected->startMicros, selected->endMicros);
}

void ResultScene::updatePracticeSectionAction() {
  if (practiceSectionButton == nullptr ||
      practiceSectionButtonText == nullptr) {
    return;
  }

  auto request = selectedPracticeLaunchRequest();
  const bool selected = request.has_value();
  if (!selected) request = makePracticeLaunchRequest(0, 1);
  const auto issue = practice::validateLaunchRequest(*request);
  const bool available = !issue && timingAnalyticsView && timingAnalyticsView->hasSections();
  practiceSectionButton->setEnabled(available);
  action_button::applyStyle(practiceSectionButton, practiceSectionButtonText,
      available && selected ? app_theme::ActionCategory::Confirmation
                            : app_theme::ActionCategory::Neutral);
  if (!available) {
    practiceSectionButtonText->setText(issue ? *issue : i18n::tr("result.practice.no_sections"));
  } else if (!selected) {
    practiceSectionButtonText->setText(timingAnalyticsView->showingSections()
        ? i18n::tr("result.cancel.label") : i18n::tr("result.select_section.label"));
  } else {
    const auto range = practice_analytics_presentation::formatSectionRange(
        request->startMicros, request->endMicros);
    practiceSectionButtonText->setText(i18n::format("result.practice.range", {{"range", range}}));
  }
}

void ResultScene::practiceThisSection() {
  const auto *local = localSource();
  if (local == nullptr) {
    return;
  }
  const auto selectedRequest = selectedPracticeLaunchRequest();
  if (!selectedRequest.has_value()) {
    if (!timingAnalyticsView || !timingAnalyticsView->hasSections()) return;
    timingAnalyticsView->toggleSectionPicker();
    if (resultScroll && timingAnalyticsView->showingSections()) {
      const int offset = timingAnalyticsView->getY() - resultScroll->getY();
      if (offset < 0 || offset + timingAnalyticsView->getHeight() > resultScroll->getHeight()) {
        resultScroll->setScrollOffset(resultScroll->getScrollOffset() + offset);
      }
    }
    return;
  }
  if (practice::validateLaunchRequest(*selectedRequest).has_value()) {
    updatePracticeSectionAction();
    return;
  }

  practice::LaunchRequest request = *selectedRequest;
  context.jukebox.stop();

  if (request.source == practice::LaunchSource::PracticeResult &&
      local->practiceOptions.returnScene != nullptr) {
    if (auto *viewer = dynamic_cast<ChartViewerScene *>(
            local->practiceOptions.returnScene);
        viewer != nullptr) {
      viewer->setPracticeLaunchRequest(std::move(request));
      context.sceneManager->changeScene(viewer, false);
      return;
    }
  }

  ChartMetaRecord record{
      .meta = request.chartMeta,
      .difficultyTableLabels = local->difficultyLabel,
  };
  const auto randomSeed = request.chartMeta.RandomSeed;
  const auto randomPrng = request.chartMeta.RandomPrng;
  const auto randomValues = request.chartMeta.RandomValues;
  context.sceneManager->changeScene(
      std::make_unique<ChartViewerScene>(context, std::move(record), randomSeed,
                                         randomPrng, randomValues,
          std::move(request)),
      false);
}

void ResultScene::startCourseReplay() {
  auto *local = localSource();
  if (local == nullptr || !isCourseFinalResult() ||
      local->courseOptions.session == nullptr ||
      local->courseOptions.session->courseReplayData == nullptr ||
      local->courseOptions.session->courseReplayData->stages.empty() ||
      local->courseTransitionStarted) {
    return;
  }

  local->courseTransitionStarted = true;
  auto source = local->courseOptions.session->courseReplayData;
  auto replayData = std::make_shared<CourseReplayData>(*source);
  auto replaySession = std::make_shared<CoursePlaySession>();
  replaySession->courseId = replayData->courseId;
  replaySession->courseKey = replayData->courseKey;
  replaySession->courseName = replayData->courseName;
  replaySession->courseGroupName = replayData->courseGroupName;
  replaySession->constraintJson = replayData->constraintJson;
  replaySession->entries.resize(std::max(replayData->entryFacts.size(),
                                         replayData->stages.size()));
  for (std::size_t index = 0; index < replayData->stages.size(); ++index) {
    replaySession->entries[index].meta =
        replayData->stages[index].replay.chartMeta;
  }
  for (std::size_t index = 0; index < replayData->entryFacts.size(); ++index) {
    replaySession->entries[index].meta.TotalNotes =
        replayData->entryFacts[index].totalNotes;
    replaySession->entries[index].meta.PlayLength =
        replayData->entryFacts[index].playLengthMicros;
  }
  replaySession->snapshotRulesetFromReplay(replayData->stages.front().replay);
  const CourseConstraintSettings constraintSettings =
      courseConstraintSettingsFromJson(replayData->constraintJson);
  replaySession->currentIndex = 0;
  replaySession->gaugeType = replayData->initialGaugeType;
  replaySession->gaugeProfile = replayData->gaugeProfile;
  replaySession->gaugeAutoShift = replayData->gaugeAutoShift;
  replaySession->gaugeAutoShiftLowerBound =
      replayData->gaugeAutoShiftLowerBound;
  replaySession->longNoteMode = replayData->longNoteMode;
  replaySession->constraints = constraintSettings.rules;
  replaySession->requestedPlayOption = replayData->requestedPlayOption;
  replaySession->assistOption = replayData->assistOption;
  replaySession->autoKeySound = local->courseOptions.session->autoKeySound;
  replaySession->courseReplayPlayback = true;
  replaySession->modernCourseAttemptId =
      local->courseOptions.session->modernCourseAttemptId;
  replaySession->modernCoursePlayedAtUnixMillis =
      local->courseOptions.session->modernCoursePlayedAtUnixMillis;
  replaySession->courseReplayData = std::move(replayData);
  replaySession->replayTouchVisualizationEnabled =
      local->courseOptions.session->replayTouchVisualizationEnabled;
  replaySession->replayGhostRenderingEnabled =
      local->courseOptions.session->replayGhostRenderingEnabled;
  startCourseReplayStage(std::move(replaySession));
}

void ResultScene::startCourseReplayStage(
    std::shared_ptr<CoursePlaySession> session) {
  if (session == nullptr ||
      !session->hasCourseReplayStage(session->currentIndex)) {
    return;
  }

  auto stageReplay = session->currentCourseReplayStageReplay();
  if (stageReplay == nullptr) {
    return;
  }
  session->applyReplayStagePlayOptions(*stageReplay);
  context.jukebox.stop();
  std::atomic_bool parseCancelled = false;
  auto replayChart = session->takePreparedCourseChart(session->currentIndex);
  if (replayChart == nullptr) {
    replayChart = play_options::prepareReplayChart(
        stageReplay->chartMeta.BmsPath, *stageReplay, parseCancelled);
  }
  if (replayChart == nullptr || parseCancelled) {
    exitResult();
    return;
  }

  context.jukebox.stop();
  context.jukebox.loadChart(*replayChart, true, parseCancelled);
  if (parseCancelled) {
    exitResult();
    return;
  }

  StartOptions options =
      makeCourseReplayStageStartOptions(session, stageReplay);
  if (const auto *local = localSource(); local != nullptr) {
    options.returnScene = local->practiceOptions.returnScene;
    options.guidedAccessReminderSkipped = local->guidedAccessReminderSkipped;
    options.pacemakerTarget = local->pacemakerTarget;
  }

  context.sceneManager->changeScene(
      std::make_unique<GamePlayScene>(context, std::move(replayChart),
                                      std::move(options)),
      false);
}

void ResultScene::startModernCourseRetrySame() {
  auto *local = localSource();
  if (local == nullptr || !isCourseFinalResult() ||
      local->courseOptions.session == nullptr ||
      !local->courseOptions.session->modernCourseResultBrowsing ||
      !local->courseOptions.session->modernCourseRetrySameAllowed ||
      local->courseOptions.session->modernCourseAttemptId.empty() ||
      local->courseOptions.session->modernCourseChartPaths.empty() ||
      local->courseTransitionStarted) {
    return;
  }

  const auto exact = context.replayRepository.LoadModernCourseResultByAttempt(
      local->courseOptions.session->modernCourseAttemptId);
  if (exact.status != ModernCourseResultReadStatus::Loaded ||
      !exact.record.has_value()) {
    return;
  }
  std::atomic_bool cancelled = false;
  auto consumer = replay::makeRuntimeCourseReplayConsumer(
      context.replayRepository);
  auto loaded = consumer.load(
      *exact.record, local->courseOptions.session->modernCourseChartPaths,
      cancelled);
  auto retrySession = replay::makeCourseReplayLaunchSession(
      std::move(loaded), replay::CourseReplayLaunchMode::RetrySame);
  if (retrySession == nullptr || cancelled) {
    return;
  }
  retrySession->entries = local->courseOptions.session->entries;
  retrySession->preparedCourseCharts.resize(retrySession->entries.size());
  retrySession->autoKeySound = !context.settings.inputKeysoundEnabled;
  local->courseTransitionStarted = true;
  startModernCourseRetrySameStage(std::move(retrySession));
}

void ResultScene::startModernCourseRetrySameStage(
    std::shared_ptr<CoursePlaySession> session) {
  const auto failed = [this](bool sourceUnavailable) {
    if (auto *local = localSource()) local->courseTransitionStarted = false;
    showRetryFailure(sourceUnavailable);
  };
  if (session == nullptr || !session->validCurrentIndex()) {
    failed(true);
    return;
  }
  const ReplayData *setup =
      session->courseRetrySameStageSetup(session->currentIndex);
  auto chart = session->takePreparedCourseChart(session->currentIndex);
  if (setup == nullptr || chart == nullptr) {
    failed(true);
    return;
  }
  std::atomic_bool cancelled = false;
  context.jukebox.stop();
  const auto media = context.jukebox.loadChart(*chart, true, cancelled);
  if (!media.success || cancelled) {
    failed(false);
    return;
  }
  session->applyReplayStagePlayOptions(*setup);
  StartOptions options =
      makeCourseRetrySameStageStartOptions(session, *setup);
  if (const auto *local = localSource(); local != nullptr) {
    options.returnScene = local->practiceOptions.returnScene;
    options.guidedAccessReminderSkipped = local->guidedAccessReminderSkipped;
  }
  context.sceneManager->changeScene(
      std::make_unique<GamePlayScene>(context, std::move(chart),
                                      std::move(options)),
      false);
}

void ResultScene::init() {
  auto *local = localSource();
  const auto *remote = remoteSource();
  if (local != nullptr) {
    if (isCourseStageResult()) {
      local->courseStageResultShownMicros = nowMicros();
    }
    loadDifficultyLabel();
    loadPreviousBest();
    if (isCourseFinalResult()) {
      (void)persistModernCourseResult();
    }
    loadPlayerHistory();
    const ReplayData *timingReplay = local->analyticsData
                                         ? &*local->analyticsData
                                         : (local->presentationReplay
                                                ? &*local->presentationReplay
                                                : (local->retryData
                                                       ? &*local->retryData
                                                       : nullptr));
    const auto timing = isCourseFinalResult()
                            ? std::optional<BeatorajaResultTimingStatistics>{}
                            : beatorajaResultTimingStatistics(
                                  timingReplay, local->meta.TotalNotes,
                                  local->reusableRetryChart);
    if (timing) {
      if (timing->hasTimingSamples) {
        local->skinTimingSampleCount = timing->timingSampleCount;
        local->skinTimingAverageMillis = timing->averageMillis;
        local->skinTimingStandardDeviationMillis =
            timing->standardDeviationMillis;
      }
      local->skinAverageJudgeMicros = timing->averageJudgeMicros;
      local->skinTimingDistribution = timing->distribution;
    }
    if (isCourseStageResult() && local->courseOptions.session != nullptr &&
        local->courseOptions.session->currentIndex <
            local->courseOptions.session->completedResults.size()) {
      auto &stage = local->courseOptions.session->completedResults[
          local->courseOptions.session->currentIndex];
      stage.skinTimingSampleCount = local->skinTimingSampleCount;
      stage.skinTimingAverageMillis = local->skinTimingAverageMillis;
      stage.skinTimingStandardDeviationMillis =
          local->skinTimingStandardDeviationMillis;
      stage.skinAverageJudgeMicros = local->skinAverageJudgeMicros;
      stage.skinTimingDistribution = local->skinTimingDistribution;
    }
    local->skinTimingStatisticsPrepared = true;
  }

  buildResultView();
  if (local != nullptr && isCourseStageResult() &&
      local->courseOptions.session != nullptr &&
      local->courseOptions.session->courseReplayPlayback) {
    const long long restMicros =
        local->courseOptions.session->restMicrosAfterCurrentStage();
    const auto now = resultTimerMicros();
    courseReplayContinueMicros_ = now + std::clamp(
        restMicros, 0LL, std::numeric_limits<long long>::max() - now);
    updateCourseReplayTransition();
  }
}

void ResultScene::onPresentationOrientationChanged() {
  if (rootLayout) presentationSkinRefreshPending = true;
}

void ResultScene::queueResultSkinFallback() {
  // The skin and overlay views are still in use by the current render pass.
  resultSkinRuntimeFailed_ = true;
  presentationSkinRefreshPending = true;
  ui::invalidate();
}

void ResultScene::refreshResultViewIfNeeded() {
  if (!presentationSkinRefreshPending) return;
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  if (!resultSkinRuntimeFailed_ && context.gameplaySkinLifecycle &&
      !context.gameplaySkinLifecycle->presentationReady()) return;
#endif
  presentationSkinRefreshPending = false;
  const bool confirmingExit = courseExitConfirmation && courseExitConfirmation->getVisible();
  const bool showingRankings = rankingsModal && rankingsModal->isOpen();
  cleanupScene();
  for (auto *view : views) delete view;
  views.clear();
  buildResultView();
  if (confirmingExit) showCourseExitConfirmation();
  if (showingRankings) openRankings();
  resultTimerMicros();
}

void ResultScene::buildResultView() {
  auto *local = localSource();
  const auto *remote = remoteSource();
  rootLayout =
      new View(0, 0, rendering::window_width, rendering::window_height);
  viewportLayout = new View(0, 0, rendering::window_width, rendering::window_height);
  viewportLayout->setFlexDirection(FlexDirection::Column);
  addView(viewportLayout);
  std::unique_ptr<View> pendingRoot(rootLayout);

  std::optional<practice::ResultModel> analyticsModel;
  std::vector<ResultGaugeSeries> series;
  if (local != nullptr) {
    if (resultSkinRuntimeFailed_) {
      analyticsModel = local->presentation.timingAnalytics;
    } else {
      analyticsModel = makeTimingAnalyticsModel();
      rebuildLocalPresentation(analyticsModel);
    }
    series = local->presentation.gaugeSeries;
  } else if (remote != nullptr) {
    series = remote->presentation.gaugeSeries;
  }
  ResultSkinData data = makeResultSkinData();
  data.showTimingAnalytics = analyticsModel.has_value();
  data.showResultGraph = !series.empty();
  rootLayout->setHeight(YGUndefined);
  rootLayout->setMinHeight(rendering::window_height);
  const bool selectedResultSkin = !resultSkinRuntimeFailed_ && startSelectedResultSkin();
  if (selectedResultSkin) {
    rootLayout->setSize(rendering::window_width, rendering::window_height);
    viewportLayout->addView(pendingRoot.release());
  } else {
    resultScroll = new ScrollView();
    resultScroll->setFlex(1)->setMinHeight(0);
    viewportLayout->addView(resultScroll);
    resultScroll->setContentView(pendingRoot.release());
    skin->buildLayout("Result", rootLayout, &data);
    if (resultSkinActivationFailed || resultSkinRuntimeFailed_) {
      handleResultSkinRenderFailure();
    }
  }
  if (local != nullptr) {
    const bool hasPersistenceResult =
        local->persistenceOptions.chartAttempt != nullptr ||
        !local->persistenceOptions.outcome.userMessage.empty();
    const auto applicationOverlays = makeResultSkinApplicationOverlays(
        {.selectedSkin = selectedResultSkin,
         .hasPersistenceResult = hasPersistenceResult,
         .courseStage = isCourseStageResult(),
         .savedResultBrowsing = local->courseOptions.savedResultBrowsing});
    if (!selectedResultSkin) {
      addTimingAnalytics(std::move(analyticsModel));
    }
    if (applicationOverlays.showsPersistenceRecovery) {
      addResultPersistenceStatus();
    }
    addIrResultStatus();
    if (isCourseStageResult() || isCourseFinalResult()) {
      if (!selectedResultSkin) {
        addCourseButtons();
      }
      if (applicationOverlays.buildsCourseExitConfirmation) {
        buildCourseExitConfirmation();
      }
    } else if (!selectedResultSkin) {
      addRetryButtons();
    }
  } else if (!selectedResultSkin && remote != nullptr) {
    addRemoteIrStatus();
    addRemoteButtons();
  }

  if (!selectedResultSkin && !isCourseStageResult() && !isCourseFinalResult()) {
    if (auto *backButton =
            dynamic_cast<Button *>(rootLayout->findViewByName("backButton"));
        backButton != nullptr) {
      backButton->setOnClickListener([this]() { exitResult(); });
    }
  }

  rankingOverlayPortal = new OverlayPortal(0, 0, rendering::window_width,
                                           rendering::window_height);
  rankingOverlayPortal->setPositionType(YGPositionTypeAbsolute);
  rankingOverlayPortal->setPosition(Edge::Left, 0);
  rankingOverlayPortal->setPosition(Edge::Top, 0);
  rankingOverlayPortal->setZIndex(2000);
  viewportLayout->addView(rankingOverlayPortal);

  if (selectedResultSkin) {
    requestSelectedResultSkinRankings();
    buildResultTouchControls();
  }

  if (local != nullptr) {
    updateResultPersistencePresentation();
    updateIrResultPresentation(true);
  }

  graphPlaceHolder = selectedResultSkin ? nullptr : rootLayout->findViewByName("graph");
  if (graphPlaceHolder != nullptr) {
    auto *graphView = new ResultGaugeGraphView(std::move(series));
    graphView->setWidthPercent(100.0F)->setFlex(1.0F);
    graphPlaceHolder->addView(graphView);

    auto *gaugeLabel = new TextView(app_theme::font, 15);
    gaugeLabel->setAlign(TextView::CENTER);
    gaugeLabel->setVAlign(TextView::MIDDLE);
    gaugeLabel->setAlignSelf(YGAlignFlexStart);
    gaugeLabel->setFlexShrink(0);
    gaugeLabel->setWidth(142);
    gaugeLabel->setHeight(30);
    gaugeLabel->setCornerRadius(app_theme::controlRadius());
    gaugeLabel->setZIndex(2);
    graphPlaceHolder->insertViewBefore(gaugeLabel, graphView);

    const auto updateGaugeLabel = [graphView, gaugeLabel]() {
      const auto &graph = graphView->graph();
      if (!graph.has_value() || !graph->label.has_value()) {
        gaugeLabel->setVisible(false);
        return;
      }
      gaugeLabel->setVisible(true);
      gaugeLabel->setText(graph->label->text);
      gaugeLabel->setBackgroundColor(graph->label->background);
      gaugeLabel->setColor(
          app_theme::sdl(app_theme::textOn(graph->label->background)));
    };
    updateGaugeLabel();

    if (graphView->seriesCount() > 1) {
      if (auto *graphButton = dynamic_cast<Button *>(graphPlaceHolder)) {
        graphButton->setOnClickListener([graphView, updateGaugeLabel]() {
              graphView->selectNext();
              updateGaugeLabel();
            });
      }
    }
  }

  rootLayout->applyYogaLayout();
  if (!resultSkinRuntimeFailed_) {
    prepareKomboProgress();
    prepareGoalAchievement();
  }
  if (komboPresentation_.visible()) buildKomboProgress(false);
  if (goalPresentation_.visible()) buildGoalAchievement();
}

bool ResultScene::needsContinuousPresentation() const {
  if (goalPresentation_.visible() || komboPresentation_.animating(SDL_GetTicks())) return true;
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  return resultSkinSession != nullptr;
#else
  return false;
#endif
}

void ResultScene::update(float dt) {
  context.refreshAudioTimingProfile();
  refreshResultViewIfNeeded();
  (void)dt;
  resizeResultLayout();
  updateKomboProgress();
  updateGoalAchievement();
  auto *local = localSource();
  if (local != nullptr && local->persistenceOptions.irSubmission &&
      context.irSubmissionService) {
    const auto snapshot = context.irSubmissionService->statusForDisplay(
        ir::kTachiProviderId,
        local->persistenceOptions.irSubmission->attemptId);
    if (!local->irObservedSnapshotInitialized ||
        snapshot.revision != local->irObservedSnapshotRevision) {
      local->irActionDiagnostic.clear();
      updateIrResultPresentation();
    }
  }
  if (rankingsModal) {
    rankingsModal->update();
    resultTimerMicros();
  }
  updateCourseReplayTransition();
  updateSelectedResultSkinRankings();
}

bool ResultScene::queueResultSkinPointerEvent(SDL_Event &event) {
#if !ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  (void)event;
  return false;
#else
  if (!resultSkinSession) return false;
  UiLogicalPoint point;
  const long long eventMicros = resultSkinStartedMicros == 0
                                    ? 0
                                    : std::max(0LL, resultTimerMicros() - resultSkinStartedMicros);
  switch (event.type) {
  case SDL_EVENT_MOUSE_BUTTON_DOWN:
    if (event.button.button != SDL_BUTTON_LEFT ||
        event.button.which == SDL_TOUCH_MOUSEID) {
      return false;
    }
    rendering::screenToUi(event.button.x * rendering::widthScale,
                          event.button.y * rendering::heightScale,
                          point.x, point.y);
    break;
  case SDL_EVENT_MOUSE_MOTION:
    if (event.motion.which == SDL_TOUCH_MOUSEID || !resultSkinMouseCapture) {
      return false;
    }
    rendering::screenToUi(event.motion.x * rendering::widthScale,
                          event.motion.y * rendering::heightScale,
                          point.x, point.y);
    (void)resultSkinSession->queuePointerMove(*resultSkinMouseCapture, point,
                                              eventMicros);
    consumeResultSkinBuiltinEvents();
    return true;
  case SDL_EVENT_MOUSE_BUTTON_UP:
    if (event.button.button != SDL_BUTTON_LEFT ||
        event.button.which == SDL_TOUCH_MOUSEID || !resultSkinMouseCapture) {
      return false;
    }
    resultSkinMouseCapture.reset();
    return true;
  case SDL_EVENT_FINGER_DOWN:
    rendering::normalizedToUi(event.tfinger.x, event.tfinger.y, point.x,
                              point.y);
    break;
  case SDL_EVENT_FINGER_MOTION: {
    const auto capture = resultSkinTouchCaptures.find(event.tfinger.fingerID);
    if (capture == resultSkinTouchCaptures.end()) {
      return false;
    }
    rendering::normalizedToUi(event.tfinger.x, event.tfinger.y, point.x,
                              point.y);
    (void)resultSkinSession->queuePointerMove(capture->second, point,
                                              eventMicros);
    consumeResultSkinBuiltinEvents();
    return true;
  }
  case SDL_EVENT_FINGER_UP:
  case SDL_EVENT_FINGER_CANCELED:
    if (resultSkinTouchCaptures.erase(event.tfinger.fingerID) == 0) {
      return false;
    }
    return true;
  default:
    return false;
  }
  PresentationUiHit hit;
  if (!resultSkinSession->queuePointerDown(point, eventMicros, &hit)) {
    return false;
  }
  if (hit.kind == PresentationUiControlKind::Slider ||
      hit.kind == PresentationUiControlKind::LaneCover) {
    if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
      resultSkinMouseCapture = hit;
    } else {
      resultSkinTouchCaptures.insert_or_assign(event.tfinger.fingerID, hit);
    }
  }
  consumeResultSkinBuiltinEvents();
  return true;
#endif
}

void ResultScene::setResultSkinRankingPosition(double position) {
  if (!std::isfinite(position)) return;
  position = std::clamp(position, 0.0, 1.0);
  resultSkinRankingOffsetManuallyChosen = true;
  if (!resultSkinRanking.totalPlayers || *resultSkinRanking.totalPlayers <= 0) {
    resultSkinPendingRankingPosition = position;
    return;
  }
  resultSkinRankingOffset = static_cast<int>(*resultSkinRanking.totalPlayers * position);
  resultSkinPendingRankingPosition.reset();
}

void ResultScene::consumeResultSkinBuiltinEvents() {
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  if (!resultSkinSession) return;
  if (const auto position = resultSkinSession->takeQueuedRankingPosition()) {
    setResultSkinRankingPosition(*position);
  }
  bool audioSettingsChanged = false;
  for (const auto &write : resultSkinSession->takeQueuedAudioVolumeWrites()) {
    switch (write.selector) {
    case 17:
      audioSettingsChanged = audioSettingsChanged ||
          context.settings.audioVideo.audio.masterVolume != write.value;
      context.settings.audioVideo.audio.masterVolume = write.value;
      break;
    case 18:
      audioSettingsChanged = audioSettingsChanged ||
          context.settings.audioVideo.audio.keysoundVolume != write.value;
      context.settings.audioVideo.audio.keysoundVolume = write.value;
      break;
    case 19:
      audioSettingsChanged = audioSettingsChanged ||
          context.settings.audioVideo.audio.bgmVolume != write.value;
      context.settings.audioVideo.audio.bgmVolume = write.value;
      break;
    default:
      break;
    }
  }
  if (audioSettingsChanged) {
    // FloatPropertyFactory's result-state writers mutate the application
    // AudioConfig. Apply and persist the same three fields that gameplay does.
    (void)context.audioDeviceManager.applyMixer(context.settings.audioVideo.audio);
    if (!context.saveSettings()) {
      SDL_Log("Failed to save result skin audio settings");
    }
  }
  for (const int eventId : resultSkinSession->takeQueuedBuiltinEventIds()) {
    if (eventId == 210) openRankings();
  }
#endif
}

bool ResultScene::resultModalOpen() const {
  return (courseExitConfirmation && courseExitConfirmation->getVisible()) ||
         (rankingsModal && rankingsModal->isOpen());
}

void ResultScene::beginResultModal() {
  viewportLayout->cancelPointerInput();
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  resultSkinMouseCapture.reset();
  resultSkinTouchCaptures.clear();
#endif
  resultTimerMicros();
}

bool ResultScene::routeResultModalEvent(SDL_Event &event) {
  const bool back = event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE;
  if (courseExitConfirmation && courseExitConfirmation->getVisible()) {
    if (back) hideCourseExitConfirmation();
    else courseExitConfirmation->handleEvents(event);
    return true;
  }
  if (rankingsModal && rankingsModal->isOpen()) {
    if (back) rankingsModal->close();
    else if (rankingOverlayPortal) rankingOverlayPortal->handleEvents(event);
    resultTimerMicros();
    return true;
  }
  return false;
}

// The authored scene and playback rest use one clock. Live course recording
// deliberately keeps using the elapsed wall time captured by the original play.
long long ResultScene::resultTimerMicros() {
  const auto now = nowMicros();
  if (resultModalOpen()) {
    if (!resultModalOpenedMicros_) resultModalOpenedMicros_ = now;
  } else if (resultModalOpenedMicros_) {
    resultPausedMicros_ += std::max(0LL, now - *resultModalOpenedMicros_);
    resultModalOpenedMicros_.reset();
  }
  return resultModalOpenedMicros_.value_or(now) - resultPausedMicros_;
}

void ResultScene::updateCourseReplayTransition() {
  if (!courseReplayContinueMicros_ || resultTransitionQueued_) return;
  const auto now = resultTimerMicros();
  if (resultModalOpen() || now < *courseReplayContinueMicros_) return;
  resultTransitionQueued_ = true;
  defer([this] {
    resultTransitionQueued_ = false;
    if (!courseReplayContinueMicros_ || resultModalOpen()) return true;
    courseReplayContinueMicros_.reset();
    auto *manager = context.sceneManager;
    const auto *previous = manager->currentScene;
    continueCourse();
    return manager->currentScene == previous;
  }, 0, true);
}

EventHandleResult ResultScene::handleEvents(SDL_Event &event) {
  if (routeResultModalEvent(event)) return {};
  if (handleKomboProgressEvent(event)) return {};
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  std::optional<UiLogicalPoint> observedPointer;
  UiLogicalPoint point;
  if (event.type == SDL_EVENT_MOUSE_MOTION && event.motion.which != SDL_TOUCH_MOUSEID) {
    rendering::screenToUi(event.motion.x * rendering::widthScale,
                          event.motion.y * rendering::heightScale, point.x, point.y);
    observedPointer = point;
  } else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN &&
             event.button.which != SDL_TOUCH_MOUSEID) {
    rendering::screenToUi(event.button.x * rendering::widthScale,
                          event.button.y * rendering::heightScale, point.x, point.y);
    observedPointer = point;
  } else if ((event.type == SDL_EVENT_FINGER_DOWN || event.type == SDL_EVENT_FINGER_MOTION) &&
             event.tfinger.touchID != SDL_MOUSE_TOUCHID) {
    rendering::normalizedToUi(event.tfinger.x, event.tfinger.y, point.x, point.y);
    observedPointer = point;
  }
  if (observedPointer) {
    resultSkinPointerUiPosition = observedPointer;
    if (resultSkinSession) resultSkinSession->setPointerPosition(*observedPointer);
  }
#endif

#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  if (resultSkinFadeoutStartedMillis) {
    return {};
  }
#endif
  if (courseDetailsModalRoot != nullptr && courseDetailsModalRoot->getVisible()) {
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE) {
      courseDetailsModalRoot->setVisible(false);
    } else {
      courseDetailsModalRoot->handleEvents(event);
    }
    return {};
  }
  // Result overlays and touch controls are rendered above a selected skin and
  // must receive the corresponding pointer event first.
  const bool resultSkinPointerContinuation =
      event.type == SDL_EVENT_MOUSE_MOTION || event.type == SDL_EVENT_MOUSE_BUTTON_UP ||
      event.type == SDL_EVENT_FINGER_MOTION || event.type == SDL_EVENT_FINGER_UP ||
      event.type == SDL_EVENT_FINGER_CANCELED;
  if (resultSkinPointerContinuation && queueResultSkinPointerEvent(event)) {
    return {};
  }
  if (viewportLayout != nullptr && !viewportLayout->handleEvents(event)) return {};
  if (queueResultSkinPointerEvent(event)) return {};
  return {};
}

bool ResultScene::renderViewBeforeScene(const View *view) const {
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  return view != viewportLayout ||
         !shouldRenderResultRootAfterSkin(resultSkinSession != nullptr);
#else
  (void)view;
  return true;
#endif
}

void ResultScene::renderScene() {
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  if (resultSkinSession && !resultSkinRuntimeFailed_) {
    if (const auto pointer = context.inputDeviceRegistry.pointerPosition()) {
      UiLogicalPoint point;
      if (pointer->normalized) {
        rendering::normalizedToUi(pointer->x, pointer->y, point.x, point.y);
      } else {
        rendering::screenToUi(pointer->x * rendering::widthScale,
                              pointer->y * rendering::heightScale, point.x, point.y);
      }
      resultSkinPointerUiPosition = point;
    }
    if (resultSkinPointerUiPosition) {
      resultSkinSession->setPointerPosition(*resultSkinPointerUiPosition);
    }
    RenderContext renderContext(context.uiBatchRenderer);
    RenderContext::UiBatchScope uiBatchScope(renderContext);
    ResultSkinData skinData = makeResultSkinData();
    if (resultSkinSession->requiresRuntimeStringRefresh(skinData)) {
      if (!resultSkinSession->refreshRuntimeStrings(skinData)) {
        appendResultSkinRenderDiagnostics();
        queueResultSkinFallback();
        return;
      }
    }
    const long long elapsedMillis =
        std::max(0LL, (resultTimerMicros() - resultSkinStartedMicros) / 1000LL);
    const auto *local = localSource();
    const bool courseReplayRestOwnsTransition =
        local != nullptr && isCourseStageResult() &&
        local->courseOptions.session != nullptr &&
        local->courseOptions.session->courseReplayPlayback;
    if (retryFailureNotice || goalPresentation_.active() || komboPresentation_.active() ||
        persistenceDecisionRequired() ||
        (courseDetailsModalRoot != nullptr && courseDetailsModalRoot->getVisible())) {
      resultSkinFadeoutStartedMillis.reset();
    } else if (!resultModalOpen() && !courseReplayRestOwnsTransition &&
               elapsedMillis > komboSkinResumeMillis_ + resultSkinSession->sceneMillis()) {
      if (!resultSkinFadeoutStartedMillis) {
        resultSkinFadeoutStartedMillis = elapsedMillis;
      } else if (elapsedMillis - *resultSkinFadeoutStartedMillis >
                 resultSkinSession->fadeoutMillis()) {
        // Scene::render still draws overlays after this method returns.
        // Keep the scene alive until that render pass has unwound.
        if (resultTransitionQueued_) return;
        resultTransitionQueued_ = true;
        defer([this]() {
          resultTransitionQueued_ = false;
          if (resultSkinRuntimeFailed_ || !resultSkinSession ||
              !resultSkinFadeoutStartedMillis || resultModalOpen() || retryFailureNotice ||
              goalPresentation_.active() || komboPresentation_.active() ||
              persistenceDecisionRequired() ||
              (courseDetailsModalRoot && courseDetailsModalRoot->getVisible())) return true;
          // A failed audio load leaves this scene in place. Retire the
          // callback and restore input so the user can decide whether to retry.
          resultSkinFadeoutStartedMillis.reset();
          auto *manager = context.sceneManager;
          const auto *previous = manager->currentScene;
          if (isCourseStageResult()) {
            continueCourse();
          } else {
            exitResult();
          }
          return manager->currentScene == previous;
        }, 0, true);
        return;
      }
    }
    const bool rendered = resultSkinSession->render(
        renderContext, skinData, ++resultSkinFrameSerial, elapsedMillis);
    appendResultSkinRenderDiagnostics();
    if (!rendered) {
      queueResultSkinFallback();
    }
    if (rendered) {
      consumeResultSkinBuiltinEvents();
    }
  }
#endif
  if (persistenceDetailsModalRoot != nullptr) {
    persistenceDetailsModalRoot->setSize(rendering::window_width,
                                         rendering::window_height);
  }
  if (courseDetailsModalRoot != nullptr) {
    courseDetailsModalRoot->setSize(rendering::window_width, rendering::window_height);
    if (auto *panel = courseDetailsModalRoot->findViewByName("courseDetailsPanel")) {
      panel->setSize(std::max(1, std::min(900, rendering::window_width - 32)),
                     std::max(1, rendering::window_height - 32));
    }
  }
  if (rankingOverlayPortal != nullptr) {
    rankingOverlayPortal->setSize(rendering::window_width,
                                  rendering::window_height);
  }
}

void ResultScene::prepareGoalAchievement() {
  if (!goalAchievements_.empty() || !folderGoalAchievements_.empty()) return;
  const auto *local = localSource();
  if (!local || local->autoPlayResult || local->replayResult || local->practiceOptions.enabled ||
      isCourseStageResult() || isCourseFinalResult() || local->courseOptions.savedResultBrowsing) return;
  const auto &persistence = local->persistenceOptions;
  if (!persistence.chartAttempt || !persistence.chartOutcome || !persistence.chartOutcome->saved()) return;
  goalAchievements_ = context.scoreRepository.TakeChartGoalAchievements(persistence.chartAttempt->result.attemptId);
  folderGoalAchievements_=context.scoreRepository.TakeFolderGoalAchievements(persistence.chartAttempt->result.attemptId);
  if (goalPresentation_.arm(!goalAchievements_.empty() || !folderGoalAchievements_.empty())) {
    goalProfileId_ = context.profileManager.activeProfile().id;
    ui::invalidate();
  }
}

void ResultScene::buildGoalAchievement() {
  if (!viewportLayout || !goalPresentation_.visible() || (goalAchievements_.empty() && folderGoalAchievements_.empty())) return;
  if (goalAchievementView_) goalAchievementView_->clearChildren();
  else {
    goalAchievementView_ = new View();
    goalAchievementView_->setPositionType(YGPositionTypeAbsolute)->setZIndex(2300);
    viewportLayout->addView(goalAchievementView_);
  }
  goalAchievementView_->setVisible(true);
  goalAchievementLayout_ = {};
  const auto title=goalAchievements_.empty() ? folderGoalAchievements_.front().source.name :
      goalAchievements_.front().chart.Title + (goalAchievements_.front().chart.SubTitle.empty() ? "" : " "+goalAchievements_.front().chart.SubTitle);
  std::string target;
  for (const auto &entry : goalAchievements_) {
    if (!target.empty()) target += " / ";
    if (entry.longNoteMode > 0) target += long_note_mode::idFromValue(entry.longNoteMode) + " · ";
    if (entry.target.lamp >= 0) target += kombo::lampLabel(entry.target.lamp);
    if (entry.target.scoreNumerator > 0) {
      if (entry.target.lamp >= 0) target += " · ";
      if (entry.target.scoreDenominator == 27) target += kombo::scoreRankLabel(entry.target.scoreNumerator);
      else {
        std::ostringstream rate;
        rate << std::fixed << std::setprecision(2) << 100.0 * entry.target.scoreNumerator / entry.target.scoreDenominator << '%';
        target += rate.str();
      }
    }
  }
  for (const auto &goal:folderGoalAchievements_) {
    if (!target.empty()) target+=" / ";
    target+=goal.source.name+" · "+folder_goals::targetText(goal);
  }
  goalAchievementUnit_ = rendering::displayPixelScale > 0 && rendering::ui_scale_x > 0
      ? rendering::displayPixelScale / rendering::ui_scale_x : 1;
  goalAchievementView_->addView((new GoalAchievementView(goalPresentation_.startedAt(),
      title, target, goalAchievementUnit_))
      ->setWidthPercent(100));
}

void ResultScene::updateGoalAchievement() {
  if (!goalPresentation_.active()) return;
  if (goalProfileId_ != context.profileManager.activeProfile().id) {
    goalPresentation_.dismiss();
    if (goalAchievementView_) goalAchievementView_->setVisible(false);
    return;
  }
  const auto now = SDL_GetTicks();
  if (goalPresentation_.start(now, komboPresentation_.active() || persistenceDecisionRequired())) {
    buildGoalAchievement();
    komboSounds_.play(context.systemAudio(), kombo::Sound::GoalAchieved);
  }
  if (goalPresentation_.finish(now)) {
    if (goalAchievementView_) goalAchievementView_->setVisible(false);
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
    komboSkinResumeMillis_ = std::max(0LL, (resultTimerMicros() - resultSkinStartedMicros) / 1000LL);
#endif
    ui::invalidate();
    return;
  }
  if (!goalPresentation_.visible() || !goalAchievementView_) return;
  const auto safe = rendering::uiSafeAreaInsets();
  const auto metrics = kombo::resultOverlayMetrics(rendering::window_width, rendering::window_height,
      rendering::displayPixelScale, rendering::ui_scale_x, safe.top, safe.right, safe.bottom, safe.left);
  if (std::abs(goalAchievementUnit_ - metrics.unit) > .001F) buildGoalAchievement();
  const std::array layout{static_cast<int>(metrics.width), static_cast<int>(safe.left +
      (rendering::window_width - safe.left - safe.right - metrics.width) * .5F), static_cast<int>(metrics.top)};
  if (goalAchievementLayout_ == layout) return;
  goalAchievementLayout_ = layout;
  goalAchievementView_->setWidth(layout[0]);
  goalAchievementView_->setPosition(Edge::Left, layout[1]);
  goalAchievementView_->setPosition(Edge::Top, layout[2]);
  viewportLayout->applyYogaLayout();
}

void ResultScene::prepareKomboProgress() {
  if (!komboPresentation_.unseen() || komboSnapshot_) return;
  const auto *local = localSource();
  if (!local || local->autoPlayResult || local->replayResult || local->practiceOptions.enabled ||
      isCourseStageResult() || isCourseFinalResult() || local->courseOptions.savedResultBrowsing) return;
  const auto &persistence = local->persistenceOptions;
  if (!persistence.chartAttempt || !persistence.chartOutcome || !persistence.chartOutcome->saved()) return;
  const auto &result = persistence.chartAttempt->result;
  if (result.score.provenance.autoPlay || result.playedAtUnixMillis <= 0 ||
      kombo::localDay(result.playedAtUnixMillis / 1000) != kombo::today()) return;
  std::string error;
  auto snapshot = context.scoreRepository.LoadKombo(error);
  if (!snapshot) return;
  komboSnapshot_ = std::move(snapshot);
  const auto day = komboSnapshot_->days.find(kombo::today());
  if (day == komboSnapshot_->days.end() || day->second.assignments.empty()) return;
  komboProgress_ = context.scoreRepository.TakeKomboProgress(result.attemptId);
  if (!komboProgress_ || komboProgress_->assignments.empty()) return;
  if (komboPresentation_.arm({.saved=true, .manual=true, .currentDay=true, .activeRoutine=true}, SDL_GetTicks())) {
    if (viewportLayout) viewportLayout->cancelPointerInput();
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
    resultSkinMouseCapture.reset();
    resultSkinTouchCaptures.clear();
    resultSkinFadeoutStartedMillis.reset();
#endif
    ui::invalidate();
  }
}

void ResultScene::buildKomboProgress(bool animate) {
  if (!viewportLayout || !komboSnapshot_ || !komboPresentation_.visible()) return;
  const auto found = komboSnapshot_->days.find(kombo::today());
  if (found == komboSnapshot_->days.end()) { dismissKomboProgress(); return; }
  const auto &day = found->second;
  const bool complete = day.points >= day.config.dailyGoal;
  const float unit = kombo::resultOverlayMetrics(1, 1, rendering::displayPixelScale,
      rendering::ui_scale_x, 0, 0, 0, 0).unit;
  komboOverlayUnit_ = unit;
  komboLayoutSignature_ = {};
  auto text = [unit](View *parent, const std::string &value, int size) {
    auto *label = new TextView(app_theme::font, static_cast<int>(std::lround(size * unit)));
    label->setText(value);
    label->setWrap(true);
    label->setMinHeight((size + 12) * unit)->setFlexShrink(0);
    label->setThemedColor(app_theme::textPrimary);
    parent->addView(label);
    return label;
  };
  if (komboOverlay_) {
    komboOverlay_->cancelPointerInput();
    komboOverlay_->clearChildren();
  } else {
    komboOverlay_ = new BlockingOverlayView();
    komboOverlay_->setName("komboResultProgress");
    komboOverlay_->setPositionType(YGPositionTypeAbsolute);
    komboOverlay_->setPosition(Edge::Left, 0)->setPosition(Edge::Top, 0)->setZIndex(2400);
    komboOverlay_->setBackgroundColor(Color(0, 0, 0, 100));
    viewportLayout->addView(komboOverlay_);
  }
  komboPanel_ = new View();
  komboPanel_->setPositionType(YGPositionTypeAbsolute);
  komboPanel_->setFlexDirection(FlexDirection::Column)->setGap(14 * unit)->setPadding(Edge::All, 24 * unit)
      ->setCornerRadius(28 * unit)->setThemedBackgroundColor(app_theme::panel);
  komboOverlay_->addView(komboPanel_);
  komboScroll_ = new ScrollView();
  komboScroll_->setFlex(1)->setMinHeight(0);
  komboPanel_->addView(komboScroll_);
  auto *body = new View();
  body->setFlexDirection(FlexDirection::Column)->setGap(12 * unit)->setPadding(Edge::Bottom, 8 * unit);
  komboScroll_->setContentView(body);
  body->addView((new KomboFlameView(day.played, complete, false,
      komboProgress_ && komboProgress_->reachedDailyGoal
          ? std::optional<std::uint64_t>(komboProgressStartedAt_) : std::nullopt))->setHeight(108 * unit));
  text(body, i18n::tr(complete ? "kombo.ui.complete" : "kombo.ui.saved_progress"), 28);
  text(body, i18n::format("kombo.ui.kombo_count", {{"count", std::to_string(komboSnapshot_->currentKombo)}}), 36);
  if (complete)
    text(body, i18n::plural("kombo.ui.points_earned_today", day.points).resolve(), 26);
  else {
    text(body, std::to_string(day.points) + " / " + std::to_string(day.config.dailyGoal), 30);
    text(body, i18n::plural("kombo.ui.remaining_points", day.config.dailyGoal - day.points).resolve(), 18);
  }
  body->addView((new ProgressMotionView(float(day.points) / day.config.dailyGoal, complete, !animate))->setHeight(18 * unit));
  text(body, i18n::tr(complete ? "kombo.ui.complete_help" : "kombo.ui.protected"), 18);
  for (const auto &progress : day.assignments) {
    const auto change = kombo::progressChange(komboProgress_, progress);
    if (complete && !change) continue;
    auto *row = new View();
    row->setFlexDirection(FlexDirection::Column)->setGap(8 * unit)->setPadding(Edge::All, 14 * unit)
        ->setCornerRadius(18 * unit)->setFlexShrink(0)->setThemedBackgroundColor(app_theme::panelSubtle);
    body->addView(row);
    text(row, kombo::isGoalsAssignment(progress.requirement)
        ? i18n::tr("kombo.ui.goals_assignment") : progress.requirement.name, 21);
    row->addView(new AssignmentProgressView(progress, change, komboProgressStartedAt_, unit));
  }
  auto *dismiss = new Button();
  dismiss->setHeight(54 * unit)->setFlexShrink(0);
  auto *caption = new TextView(app_theme::font, static_cast<int>(std::lround(22 * unit)));
  caption->setText(i18n::tr(complete ? "kombo.ui.done" : "kombo.ui.dismiss"));
  caption->setAlign(TextView::CENTER); caption->setVAlign(TextView::MIDDLE);
  dismiss->setContentView(caption);
  action_button::applyStyle(dismiss, caption, app_theme::ActionCategory::Confirmation);
  dismiss->setCornerRadius(16 * unit);
  dismiss->setOnClickListener([this] { dismissKomboProgress(); });
  dismiss->setBackAction();
  komboPanel_->addView(dismiss);
}

void ResultScene::updateKomboProgress() {
  if (komboPresentation_.open(SDL_GetTicks())) {
    komboProgressStartedAt_ = SDL_GetTicks();
    if (komboProgress_) komboRoundCue_.start(*komboProgress_, komboProgressStartedAt_);
    buildKomboProgress(true);
    if (komboSnapshot_ && komboPresentation_.visible()) {
      komboSounds_.play(context.systemAudio(), komboProgress_ && komboProgress_->reachedDailyGoal
          ? kombo::Sound::Complete : kombo::Sound::Progress);
    }
  }
  if (!komboPresentation_.visible() || !komboOverlay_ || !komboPanel_) return;
  if (komboRoundCue_.consume(SDL_GetTicks()))
    komboSounds_.play(context.systemAudio(), kombo::Sound::RoundAdvance);
  const auto safe = rendering::uiSafeAreaInsets();
  const auto metrics = kombo::resultOverlayMetrics(rendering::window_width, rendering::window_height,
      rendering::displayPixelScale, rendering::ui_scale_x, safe.top, safe.right, safe.bottom, safe.left);
  if (std::abs(komboOverlayUnit_ - metrics.unit) > .001F) buildKomboProgress(false);
  const float fraction = komboPresentation_.fraction(SDL_GetTicks());
  const int left = static_cast<int>(metrics.left +
      (rendering::window_width - metrics.left) * (1 - fraction));
  const std::array<int, 4> signature{left, static_cast<int>(metrics.top),
      static_cast<int>(metrics.width), static_cast<int>(metrics.height)};
  if (signature == komboLayoutSignature_) return;
  komboLayoutSignature_ = signature;
  komboOverlay_->setSize(rendering::window_width, rendering::window_height);
  komboPanel_->setSize(signature[2], signature[3]);
  komboPanel_->setPosition(Edge::Left, left);
  komboPanel_->setPosition(Edge::Top, metrics.top);
  viewportLayout->applyYogaLayout();
  komboScroll_->refreshContentLayout();
}

void ResultScene::dismissKomboProgress(bool swallowRelease) {
  komboPresentation_.dismiss();
  komboInputBlockedThroughFrame_ = context.currentFrame;
  komboDismissGesture_ = swallowRelease;
  if (komboOverlay_) { komboOverlay_->cancelPointerInput(); komboOverlay_->setVisible(false); }
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  komboSkinResumeMillis_ = std::max(0LL, (resultTimerMicros() - resultSkinStartedMicros) / 1000LL);
  resultSkinFadeoutStartedMillis.reset();
#endif
  ui::invalidate();
}

bool ResultScene::komboOwnsInput() const {
  return komboPresentation_.active() || komboDismissGesture_ ||
      (komboInputBlockedThroughFrame_ && context.currentFrame <= *komboInputBlockedThroughFrame_);
}

bool ResultScene::handleKomboProgressEvent(SDL_Event &event) {
  if (komboDismissGesture_) {
    if (event.type == SDL_EVENT_MOUSE_BUTTON_UP || event.type == SDL_EVENT_FINGER_UP ||
        event.type == SDL_EVENT_FINGER_CANCELED || event.type == SDL_EVENT_KEY_UP)
      komboDismissGesture_ = false;
    return true;
  }
  if (!komboPresentation_.active()) return false;
  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE) {
    dismissKomboProgress(true);
    return true;
  }
  UiLogicalPoint point;
  bool pointerDown = false;
  if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.which != SDL_TOUCH_MOUSEID) {
    rendering::screenToUi(event.button.x * rendering::widthScale, event.button.y * rendering::heightScale, point.x, point.y);
    pointerDown = true;
  } else if (event.type == SDL_EVENT_FINGER_DOWN && event.tfinger.touchID != SDL_MOUSE_TOUCHID) {
    rendering::normalizedToUi(event.tfinger.x, event.tfinger.y, point.x, point.y);
    pointerDown = true;
  }
  if (pointerDown && (!komboPanel_ || point.x < komboPanel_->getX() ||
      point.x > komboPanel_->getX() + komboPanel_->getWidth() || point.y < komboPanel_->getY() ||
      point.y > komboPanel_->getY() + komboPanel_->getHeight())) {
    dismissKomboProgress(true);
  } else if (komboOverlay_) {
    komboOverlay_->handleEvents(event);
  }
  return true;
}

void ResultScene::resizeResultLayout() {
  if (!viewportLayout || !rootLayout) return;
  const auto safe = rendering::uiSafeAreaInsets();
  const std::array<int, 6> signature = {rendering::window_width,
      rendering::window_height, safe.top, safe.right, safe.bottom, safe.left};
  if (signature == resultLayoutSignature) return;
  resultLayoutSignature = signature;
  View::LayoutBatchScope batch;
  viewportLayout->setSize(rendering::window_width, rendering::window_height);
  for (auto *overlay : std::array<View *, 3>{resultTouchControlsOverlay,
                         resultTouchControlsRestore, courseExitConfirmation}) {
    if (overlay) overlay->setSize(rendering::window_width, rendering::window_height);
  }
  if (!resultScroll) {
    rootLayout->setSize(rendering::window_width, rendering::window_height);
    rootLayout->setMinHeight(rendering::window_height);
    return;
  }
  // Keep the original bottom edge-to-edge layout; inset only the top and sides.
  viewportLayout->setBackgroundColor(app_theme::resultBackdrop());
  resultScroll->setMargin(Edge::Top, safe.top)->setMargin(Edge::Right, safe.right);
  resultScroll->setMargin(Edge::Bottom, 0)->setMargin(Edge::Left, safe.left);
  const int width = rendering::window_width - safe.left - safe.right;
  const int height = rendering::window_height - safe.top;
  rootLayout->setWidth(width);
  rootLayout->setHeight(YGUndefined);
  rootLayout->setMinHeight(height);
  DefaultSkin::resizeResultLayout(rootLayout, width, height);
  resultScroll->refreshContentLayout();
}

void ResultScene::cleanupScene() {
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
  HideIOSResultShareNotice();
#endif
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  resultSkinSession.reset();
  resultSkinFadeoutStartedMillis.reset();
  resultSkinMouseCapture.reset();
  resultSkinTouchCaptures.clear();
#endif
  rankingsModal.reset();
  if (resultSkinRankingGeneration != 0 && context.irRankingService) {
    context.irRankingService->close(resultSkinRankingGeneration);
  }
  resultSkinRankingRequest.reset();
  resultSkinRankingGeneration = 0;
  resultSkinRankingRevision = 0;
  resultSkinRanking = {};
  resultSkinRankingOffset = 0;
  resultSkinRankingOffsetManuallyChosen = false;
  resultSkinPendingRankingPosition.reset();
  resultSkinRankingRefreshPending = false;
  resultSkinSubmissionTimers = {};
  goalAchievementView_ = nullptr;
  goalAchievementUnit_ = 0;
  komboOverlay_ = nullptr;
  komboPanel_ = nullptr;
  komboScroll_ = nullptr;
  komboLayoutSignature_ = {};
  komboOverlayUnit_ = 0;
  rootLayout = nullptr;
  viewportLayout = nullptr;
  resultScroll = nullptr;
  resultLayoutSignature = {};
  graphPlaceHolder = nullptr;
  resultTouchControlsOverlay = nullptr;
  resultTouchControlsPanel = nullptr;
  resultTouchControlsRestore = nullptr;
  resultTouchExportPhotoText = nullptr;
  resultSkinFailureNotice = nullptr;
  retryFailureNotice = nullptr;
  resultTouchControlsHidden = false;
  normalResultActions = nullptr;
  resultPersistenceStatus = nullptr;
  persistenceStatusMessage = nullptr;
  persistenceContinueText = nullptr;
  persistenceRetryButton = nullptr;
  persistenceDetailsButton = nullptr;
  persistenceDetailsModalRoot = nullptr;
  courseDetailsModalRoot = nullptr;
  persistenceDetailsStateText = nullptr;
  persistenceDetailsReasonText = nullptr;
  persistenceDetailsReferenceText = nullptr;
  irResultStatus = nullptr;
  irResultStatusText = nullptr;
  irResultDetailText = nullptr;
  irResultSubmitButton = nullptr;
  irResultRetryButton = nullptr;
  rankingOverlayPortal = nullptr;
  rankingsButton = nullptr;
  if (auto *local = localSource()) {
    local->irObservedSnapshotInitialized = false;
    local->irObservedSnapshotRevision = 0;
    local->irActionDiagnostic.clear();
  }
  timingAnalyticsView = nullptr;
  courseExitConfirmation = nullptr;
  exportPhotoButton = nullptr;
  exportPhotoButtonText = nullptr;
  practiceSectionButton = nullptr;
  practiceSectionButtonText = nullptr;
  resultPhotoExportInProgress = false;
}

void ResultScene::onInputQueueOverflow() {
  Scene::onInputQueueOverflow();
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  resultSkinMouseCapture.reset();
  resultSkinTouchCaptures.clear();
#endif
}
