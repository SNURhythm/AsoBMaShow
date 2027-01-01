#pragma once

#include "ResultPhotoExportPresentation.h"
#include "../kombo/KomboModel.h"
#include "../goals/ChartGoal.h"
#include "../goals/GoalResultPresentation.h"
#include "../kombo/KomboSounds.h"
#include "../kombo/KomboResultPresentation.h"
#include "../kombo/KomboRoundMotion.h"
#include "../CanonicalDigest.h"
#include "../ReplayData.h"
#include "../ResultPersistenceCoordinator.h"
#include "../replay/ChartReplayPersistence.h"
#include "../ir/IrSubmission.h"
#include "../ir/IrResultPresentation.h"
#include "../ir/IrRankingModal.h"
#include "ResultPresentationModel.h"
#include "../practice/PracticeLaunchRequest.h"
#include "../practice/PracticeResultModel.h"
#include "../practice/PracticeSession.h"
#include "Scene.h"
#include "play/GamePlayStartOptions.h"
#include "play/RhythmState.h"
#include "../bms_parser.hpp"
#include "../skin/ISkin.h"
#include "../skin/LuaGameplaySkinFeature.h"
#include "../skin/SkinTypes.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>

struct CoursePlaySession;
class ScrollView;

struct ResultTableContext {
  std::string tableName;
  std::string tableLevel;

  bool operator==(const ResultTableContext &) const = default;
};

inline void applyResultTableContext(StartOptions &options,
                                    const ResultTableContext &context) {
  options.tableName = context.tableName;
  options.tableLevel = context.tableLevel;
}

struct ResultPracticeOptions {
  bool enabled = false;
  std::shared_ptr<practice::Session> session = nullptr;
  unsigned long long startPosition = 0;
  bool autoKeySound = false;
  bool autoPlay = false;
  GaugeType gaugeType = GaugeType::Normal;
  GaugeAutoShiftMode gaugeAutoShift = GaugeAutoShiftMode::None;
  GaugeType gaugeAutoShiftLowerBound = GaugeType::AssistedEasy;
  std::optional<std::string> playOption;
  std::optional<long long> playOptionSeed;
  std::optional<std::string> playOption2;
  std::optional<long long> playOption2Seed;
  int longNoteMode = 0;
  std::string assistOption = assist_options::kOff;
  unsigned long long leadInMicros = 0;
  Scene *returnScene = nullptr;
  std::function<void(const ReplayData &)> practiceGhostCallback;
};

[[nodiscard]] inline std::shared_ptr<practice::Session>
freshPracticeSessionForRetry(
    const std::shared_ptr<practice::Session> &session) {
  return session == nullptr
             ? nullptr
             : std::make_shared<practice::Session>(session->freshForRetry());
}

enum class ResultCourseMode {
  None,
  Stage,
  CourseResult,
};

struct ResultCourseOptions {
  ResultCourseMode mode = ResultCourseMode::None;
  std::shared_ptr<CoursePlaySession> session = nullptr;
  bool savedResultBrowsing = false;
};

struct ResultPersistenceOptions {
  std::shared_ptr<const replay::ChartReplayPersistenceAttempt> chartAttempt;
  std::optional<replay::ChartReplayPersistenceOutcome> chartOutcome;
  std::shared_ptr<const ir::IrSubmission> irSubmission;
  result_persistence::SaveOutcome outcome;
};

[[nodiscard]] inline result_persistence::SaveOutcome
chartResultPersistencePresentation(
    const replay::ChartReplayPersistenceOutcome &outcome) {
  result_persistence::SaveState state = result_persistence::SaveState::Unstaged;
  switch (outcome.state) {
  case replay::ChartReplayPersistenceState::SavedWithReplay:
  case replay::ChartReplayPersistenceState::SavedWithoutReplay:
    state = result_persistence::SaveState::Saved;
    break;
  case replay::ChartReplayPersistenceState::PendingScore:
    state = result_persistence::SaveState::PendingScore;
    break;
  case replay::ChartReplayPersistenceState::PendingAcknowledgement:
    state = result_persistence::SaveState::PendingAcknowledgement;
    break;
  case replay::ChartReplayPersistenceState::Retryable:
    state = result_persistence::SaveState::Unstaged;
    break;
  case replay::ChartReplayPersistenceState::InvalidAttempt:
    state = result_persistence::SaveState::InvalidAttempt;
    break;
  case replay::ChartReplayPersistenceState::IntegrityConflict:
    state = outcome.durable() ? result_persistence::SaveState::PendingConflict
                              : result_persistence::SaveState::UnstagedConflict;
    break;
  }
  return {
      .state = state,
      .userMessage = std::string(result_persistence::saveStateUserMessage(state)),
      .diagnostic = outcome.diagnostic,
  };
}

struct ResultRemoteOptions {
  ir::IrRemoteScore score;
  std::optional<ir::IrChartQuery> rankingQuery;
  std::string providerId;
  std::string serverOrigin;
  Scene *returnScene = nullptr;
};

struct ResultSceneActionAvailability {
  bool back = false;
  bool rankings = false;
  bool exportPhoto = false;
  bool readOnlyIrUploaded = false;
  bool persistence = false;
  bool retry = false;
  bool retrySame = false;
  bool replay = false;
  bool practice = false;
  bool course = false;
  bool irSubmit = false;
  bool irRetry = false;
};

[[nodiscard]] inline ResultSceneActionAvailability
remoteResultSceneActions(bool rankingsAvailable) noexcept {
  return {.back = true,
          .rankings = rankingsAvailable,
          .exportPhoto = true,
          .readOnlyIrUploaded = true};
}

[[nodiscard]] inline std::optional<ir::IrChartQuery>
makeRemoteResultRankingQuery(const ir::IrRemoteScore &score) noexcept {
  try {
    std::string diagnostic;
    if (!ir::validateIrRemoteScore(score, diagnostic) ||
        (score.game != "bms-7k" && score.game != "bms-14k") ||
        score.noteCount <= 0 ||
        !canonical_digest::isCanonicalLowerHex(score.chartSha256, 64) ||
        (!score.chartMd5.empty() &&
         !canonical_digest::isCanonicalLowerHex(score.chartMd5, 32))) {
      return std::nullopt;
    }
    return ir::IrChartQuery{
        .keyMode = score.game == "bms-14k" ? 14 : 7,
        .chartMd5 = score.chartMd5,
        .chartSha256 = score.chartSha256,
        .totalNotes = score.noteCount,
    };
  } catch (...) {
    return std::nullopt;
  }
}

struct LocalResultSource {
  bms_parser::ChartMeta meta;
  RhythmState resultState;
  ScoreProvenance attemptProvenance;
  std::optional<ReplayData> presentationReplay;
  std::optional<ReplayData> retryData;
  std::optional<ReplayData> analyticsData;
  std::optional<ResultPreviousBestData> previousBest;
  std::optional<ResultPreviousBestData> previousLampBest;
  ResultPersistenceOptions persistenceOptions;
  ResultPracticeOptions practiceOptions;
  ReplayWatchOptions watchOptions;
  ResultCourseOptions courseOptions;
  ResultTableContext tableContext;
  std::unique_ptr<bms_parser::Chart> ownedReusableRetryChart;
  bms_parser::Chart *reusableRetryChart = nullptr;
  std::string pacemakerTarget;
  std::optional<ResultPacemakerData> pacemakerOverride;
  std::optional<chart_goals::Target> pacemakerGoalTarget;
  std::optional<ResultPacemakerData> customSkinTargetOverride;
  std::optional<ResultPlayerHistoryData> playerHistory;
  std::optional<std::string> modernReplayAttemptId;
  std::string playModeLabel;
  std::string laneOrderLabel;
  std::string difficultyLabel;
  std::optional<std::string> headerDifficultyLabelOverride;
  std::optional<std::string> currentClearLabelOverride;
  std::optional<int> currentClearRankOverride;
  std::optional<std::int64_t> currentScoreDateUnixSeconds;
  ResultPresentationModel presentation;
  SkinGameplayGraphState gameplayGraph;
  bool chartHasDocument = false;
  std::optional<int> songReviewFavorite;
  bool skinTimingStatisticsPrepared = false;
  std::size_t skinTimingSampleCount = 0;
  std::optional<double> skinTimingAverageMillis;
  std::optional<double> skinTimingStandardDeviationMillis;
  std::optional<long long> skinAverageJudgeMicros;
  std::vector<int> skinTimingDistribution;
  bool replayResult = false;
  bool historicalNoteCount = false;
  bool retrySameAllowed = true;
  bool autoPlayResult = false;
  bool guidedAccessReminderSkipped = false;
  bool previousBestLoaded = false;
  bool persistenceContinueChosen = false;
  bool courseTransitionStarted = false;
  bool courseStageRestRecorded = false;
  long long courseStageResultShownMicros = 0;
  std::uint64_t irObservedSnapshotRevision = 0;
  bool irObservedSnapshotInitialized = false;
  std::string irActionDiagnostic;
};

struct RemoteResultSource {
  const ir::IrRemoteScore score;
  const std::optional<ir::IrChartQuery> rankingQuery;
  const std::string providerId;
  const std::string serverOrigin;
  const ResultPresentationModel presentation;
  Scene *const returnScene = nullptr;
};

[[nodiscard]] inline RemoteResultSource
makeResultRemoteSource(ResultRemoteOptions remote) {
  std::string diagnostic;
  if (!ir::validateIrRemoteScore(remote.score, diagnostic)) {
    throw std::invalid_argument(
        diagnostic.empty() ? "remote result score is invalid" : diagnostic);
  }
  const auto normalizedOrigin = ir::normalizeServerOrigin(remote.serverOrigin);
  if (remote.providerId != ir::kTachiProviderId || !normalizedOrigin ||
      *normalizedOrigin != remote.serverOrigin) {
    throw std::invalid_argument("remote result origin identity is invalid");
  }
  const auto exactRankingQuery = makeRemoteResultRankingQuery(remote.score);
  if (remote.rankingQuery != exactRankingQuery) {
    throw std::invalid_argument("remote result ranking identity is invalid");
  }
  ResultPresentationModel presentation =
      makeRemoteResultPresentation(remote.score);
  return {.score = std::move(remote.score),
          .rankingQuery = std::move(remote.rankingQuery),
          .providerId = std::move(remote.providerId),
          .serverOrigin = std::move(remote.serverOrigin),
          .presentation = std::move(presentation),
          .returnScene = remote.returnScene};
}

class TextView;
class Button;
class BlockingOverlayView;
class PracticeAnalyticsView;
class OverlayPortal;
namespace skin { class ResultSkinSession; }

class ResultScene : public Scene {
public:
  bool needsContinuousPresentation() const override;
  ResultScene(
      ApplicationContext &context, const bms_parser::ChartMeta &meta,
      const RhythmState &state, const ScoreProvenance &attemptProvenance,
      const ReplayData *replay = nullptr,
      ResultPersistenceOptions persistenceOptions = {},
      const ReplayData *retrySource = nullptr,
      ResultPracticeOptions practiceOptions = {}, bool autoPlayResult = false,
      ResultCourseOptions courseOptions = {}, std::string pacemakerTarget = {},
      std::unique_ptr<bms_parser::Chart> ownedReusableRetryChart = nullptr,
      bms_parser::Chart *reusableRetryChart = nullptr,
      std::optional<ResultPacemakerData> pacemakerOverride = std::nullopt,
      const ReplayData *analyticsSource = nullptr,
      std::optional<std::string> modernReplayAttemptId = std::nullopt,
      bool retrySameAllowed = true, ResultTableContext tableContext = {},
      SkinGameplayGraphState gameplayGraph = {},
      std::optional<std::int64_t> currentScorePlayedAtUnixMillis =
          std::nullopt,
      bool guidedAccessReminderSkipped = false,
      std::optional<ResultPacemakerData> customSkinTargetOverride = std::nullopt,
      std::optional<int> previousIrRank = std::nullopt,
      ReplayWatchOptions watchOptions = {});
  ResultScene(ApplicationContext &context, ResultRemoteOptions remote);
  ~ResultScene() override;

  void onInputQueueOverflow() override;
  void init() override;
  void onPresentationOrientationChanged() override;
  bool presentationSkinRefreshPending = false;
  bool resultSkinRuntimeFailed_ = false;
  void queueResultSkinFallback();
  void refreshResultViewIfNeeded();
  void buildResultView();
  void update(float dt) override;
  EventHandleResult handleEvents(SDL_Event &event) override;
  bool renderViewBeforeScene(const View *view) const override;
  void renderScene() override;
  void cleanupScene() override;

private:
  kombo::Sounds komboSounds_;
  bool startSelectedResultSkin();
  void loadDifficultyLabel();
  void loadPreviousBest();
  void loadPlayerHistory();
  bool persistModernCourseResult();
  void addResultPersistenceStatus();
  void retryResultPersistence();
  void continueWithoutSaving();
  void updateResultPersistencePresentation();
  void addIrResultStatus();
  void updateIrResultPresentation(bool force = false);
  void submitIrResult();
  void retryIrResult();
  void openRankings();
  void refreshRankingsButton();
  void requestSelectedResultSkinRankings();
  void updateSelectedResultSkinRankings();
  void setResultSkinRankingPosition(double position);
  [[nodiscard]] bool rankingsAvailable() const;
  [[nodiscard]] ir::IrResultPresentation makeIrResultPresentation() const;
  void refreshResultSummary();
  void addTimingAnalytics(std::optional<practice::ResultModel> analyticsModel);
  void addRetryButtons();
  void addRemoteButtons();
  void addRemoteIrStatus();
  void addCourseButtons();
  void showCourseDetails();
  void buildResultTouchControls();
  void setResultTouchControlsHidden(bool hidden);
  void setResultPhotoExportPresentation(ResultPhotoExportPresentation);
  void handleResultSkinRenderFailure();
  void appendResultSkinRenderDiagnostics();
  void consumeResultSkinBuiltinEvents();
  [[nodiscard]] bool queueResultSkinPointerEvent(SDL_Event &event);
  [[nodiscard]] bool resultModalOpen() const;
  void beginResultModal();
  bool routeResultModalEvent(SDL_Event &event);
  long long resultTimerMicros();
  void updateCourseReplayTransition();
  void buildCourseExitConfirmation();
  void showCourseExitConfirmation();
  void hideCourseExitConfirmation();
  [[nodiscard]] bool recordCourseStageRestTime();
  void showRetryFailure(bool sourceUnavailable);
  void startRetry(bool samePattern);
  void startReplay();
  void practiceThisSection();
  void updatePracticeSectionAction();
  void startCourseReplay();
  void startCourseReplayStage(std::shared_ptr<CoursePlaySession> session);
  void startModernCourseRetrySame();
  void startModernCourseRetrySameStage(
      std::shared_ptr<CoursePlaySession> session);
  void continueCourse();
  void showSavedCourseStage();
  void showCourseResult();
  void exportPhoto(bool share = false);
  Button *makeShareButton();
  void exitResult();
  [[nodiscard]] bool isCourseStageResult() const;
  [[nodiscard]] bool isCourseFinalResult() const;
  [[nodiscard]] bool persistenceDecisionRequired() const;
  [[nodiscard]] ResultSkinData makeResultSkinData() const;
  void initializeGoalPacemaker();
  [[nodiscard]] std::optional<ResultPacemakerData>
  pacemakerDataForCurrentResult() const;
  [[nodiscard]] std::optional<practice::ResultModel>
  makeTimingAnalyticsModel() const;
  [[nodiscard]] std::optional<practice::LaunchRequest>
  selectedPracticeLaunchRequest() const;
  [[nodiscard]] practice::LaunchRequest
  makePracticeLaunchRequest(long long startMicros, long long endMicros) const;
  [[nodiscard]] LocalResultSource *localSource() noexcept;
  [[nodiscard]] const LocalResultSource *localSource() const noexcept;
  [[nodiscard]] RemoteResultSource *remoteSource() noexcept;
  [[nodiscard]] const RemoteResultSource *remoteSource() const noexcept;
  void rebuildLocalPresentation(
      std::optional<practice::ResultModel> analyticsModel = std::nullopt);

  std::variant<LocalResultSource, RemoteResultSource> source;
  View *rootLayout = nullptr;
  View *viewportLayout = nullptr;
  ScrollView *resultScroll = nullptr;
  std::array<int, 6> resultLayoutSignature{};
  void resizeResultLayout();
  void prepareGoalAchievement();
  void buildGoalAchievement();
  void updateGoalAchievement();
  GoalResultPresentation goalPresentation_;
  std::vector<chart_goals::Goal> goalAchievements_;
  std::vector<folder_goals::Goal> folderGoalAchievements_;
  std::string goalProfileId_;
  View *goalAchievementView_ = nullptr;
  float goalAchievementUnit_ = 0;
  std::array<int, 3> goalAchievementLayout_{};
  void prepareKomboProgress();
  void buildKomboProgress(bool animate);
  void updateKomboProgress();
  void dismissKomboProgress(bool swallowRelease = false);
  bool handleKomboProgressEvent(SDL_Event &);
  bool komboOwnsInput() const;
  kombo::ResultPresentation komboPresentation_;
  std::optional<kombo::State> komboSnapshot_;
  std::optional<kombo::PlayProgress> komboProgress_;
  std::uint64_t komboProgressStartedAt_ = 0;
  kombo::RoundPromotionCue komboRoundCue_;
  View *komboOverlay_ = nullptr;
  View *komboPanel_ = nullptr;
  ScrollView *komboScroll_ = nullptr;
  std::array<int, 4> komboLayoutSignature_{};
  float komboOverlayUnit_ = 0;
  bool komboDismissGesture_ = false;
  std::optional<std::uint64_t> komboInputBlockedThroughFrame_;
  long long komboSkinResumeMillis_ = 0;
  std::optional<long long> resultModalOpenedMicros_;
  long long resultPausedMicros_ = 0;
  std::optional<long long> courseReplayContinueMicros_;
  bool resultTransitionQueued_ = false;
  View *graphPlaceHolder = nullptr;
  View *resultTouchControlsOverlay = nullptr;
  View *resultTouchControlsPanel = nullptr;
  Button *resultTouchControlsRestore = nullptr;
  View *resultSkinFailureNotice = nullptr;
  TextView *retryFailureNotice = nullptr;
  bool resultTouchControlsHidden = false;
  bool resultTouchControlsDecisionRequired = false;
  bool resultSkinActivationFailed = false;
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  std::unique_ptr<skin::ResultSkinSession> resultSkinSession;
  std::optional<UiLogicalPoint> resultSkinPointerUiPosition;
  std::uint64_t resultSkinFrameSerial = 0;
  long long resultSkinStartedMicros = 0;
  std::optional<long long> resultSkinFadeoutStartedMillis;
  std::optional<PresentationUiHit> resultSkinMouseCapture;
  std::unordered_map<SDL_FingerID, PresentationUiHit> resultSkinTouchCaptures;
  skin::SkinEntryId resultSkinEntry;
  std::string resultSkinRevisionDigest;
  std::string resultSkinConfigurationDigest;
#endif
  View *normalResultActions = nullptr;
  View *resultPersistenceStatus = nullptr;
  TextView *persistenceStatusMessage = nullptr;
  TextView *persistenceContinueText = nullptr;
  Button *persistenceRetryButton = nullptr;
  Button *persistenceDetailsButton = nullptr;
  BlockingOverlayView *persistenceDetailsModalRoot = nullptr;
  BlockingOverlayView *courseDetailsModalRoot = nullptr;
  TextView *persistenceDetailsStateText = nullptr;
  TextView *persistenceDetailsReasonText = nullptr;
  TextView *persistenceDetailsReferenceText = nullptr;
  View *irResultStatus = nullptr;
  TextView *irResultStatusText = nullptr;
  TextView *irResultDetailText = nullptr;
  Button *irResultSubmitButton = nullptr;
  Button *irResultRetryButton = nullptr;
  OverlayPortal *rankingOverlayPortal = nullptr;
  Button *rankingsButton = nullptr;
  std::unique_ptr<ir::IrRankingModal> rankingsModal;
  std::optional<ir::IrRankingRequest> resultSkinRankingRequest;
  std::uint64_t resultSkinRankingGeneration = 0;
  std::uint64_t resultSkinRankingRevision = 0;
  result_skin_ir::RankingData resultSkinRanking;
  int resultSkinRankingOffset = 0;
  bool resultSkinRankingOffsetManuallyChosen = false;
  std::optional<double> resultSkinPendingRankingPosition;
  bool resultSkinRankingRefreshPending = false;
  std::optional<int> resultSkinPreviousIrRank;
  result_skin_ir::SubmissionTimers resultSkinSubmissionTimers;
  PracticeAnalyticsView *timingAnalyticsView = nullptr;
  View *courseExitConfirmation = nullptr;
  Button *exportPhotoButton = nullptr;
  TextView *exportPhotoButtonText = nullptr;
  TextView *resultTouchExportPhotoText = nullptr;
  Button *practiceSectionButton = nullptr;
  TextView *practiceSectionButtonText = nullptr;
  std::unique_ptr<ISkin> skin;
  bool resultPhotoExportInProgress = false;
};
