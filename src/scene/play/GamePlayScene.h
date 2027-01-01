//
// Created by XF on 8/25/2024.
//

#pragma once
#include "QuickRetry.h"
#include "CompletionCelebrationSound.h"
#include "../../CoursePlaySession.h"
#include "../../PreparationPlan.h"
#include "../../ReplayData.h"
#include "../../ThreadCompat.h"
#include "../../audio/PlaybackRate.h"
#include "../../audio/AudioWrapper.h"
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
#include "../../audio/IOSGameplayAudioRecovery.h"
#endif
#include "../../math/Vector3.h"
#include "GamePlayStartOptions.h"
#include "BeatorajaHiSpeed.h"
#include "GameplayBmsResourceAvailability.h"
#include "GameplaySkinSessionFactory.h"
#include "NoteTimeRange.h"
#include "Pacemaker.h"
#include "PlayfieldChartVisualModel.h"
#include "PlayfieldProjection.h"
#include "PlayfieldVisualState.h"
#include "VirtualControllerLayout.h"
#include "PracticeMenuTouchInput.h"
#include "TouchVisualization.h"
#include "../../rendering/SimpleBatchRenderer.h"
#include "StartSelectControl.h"
#include "GuidedAccessReminder.h"
#include "GuidedAccessInstructionView.h"
#include "RhythmState.h"
#include "../Scene.h"
#include "../ReplayRecordTask.h"
#include "../../bms_parser.hpp"
#include "../../input/IRhythmControl.h"
#include "../../input/InputTypes.h"
#include "../../input/VirtualControllerConfig.h"
#include "../../practice/PracticeResultFlow.h"
#include "../../practice/PracticeConfiguration.h"
#include "../../replay/ChartReplayCapture.h"
#include "../../replay/ReplayInputRecorder.h"
#include "../../skin/SkinPresentationTypes.h"
#include "../../view/TextView.h"
#include "../ResultScene.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
class Button;
class RhythmLaneInputController;
class RhythmInputHandler;
class BuiltInPlayfieldPresentation;
class PlayfieldPresentation;
class GamePlayScene : public Scene, public IRhythmControl {
public:
  bool locksOrientation() const override { return true; }
  bool usesImprovedFramePacing() const override { return true; }

private:
  std::unique_ptr<bms_parser::Chart> ownedChart;
  bms_parser::Chart *chart = nullptr;
  bool scratchlessAllowed = false;
  input::VirtualControllerConfig virtualControllerConfig;
  gameplay::VirtualControllerLayoutCache virtualControllerLayoutCache;
  PlayfieldPresentationMetadataCache presentationMetadataCache;
  rendering::SimpleBatchRenderer virtualControllerBatch;
  rendering::SimpleBatchRenderer coursePauseRingBatch;
  rendering::SimpleBatchRenderer quickRetryFeedbackBatch;
  std::unique_ptr<TextView> quickRetryReasonText;
  std::optional<std::uint64_t> inputLaneOrderRevision;
  [[nodiscard]] int presentationKeyMode() const;
  bool isGamePaused = false;
  bool pauseHandledByInputPipeline = false;
  bool profileGameplayBlockerActive = false;
  std::atomic_bool isCancelled = false;
  long long latePoorTiming;

public:
  GamePlayScene() = delete;

  explicit GamePlayScene(ApplicationContext &context, bms_parser::Chart *chart,
                         StartOptions options);
  explicit GamePlayScene(ApplicationContext &context,
                         std::unique_ptr<bms_parser::Chart> chart,
                         StartOptions options);
  ~GamePlayScene() override;
  bool pausesBackgroundTasksForPerformance() const override { return true; }
  bool controlNavigationEnabled() const override {
    return playbackInitializationFailed || guidedAccessReminderPending ||
           (pauseLayout && pauseLayout->getVisible());
  }
  bool needsContinuousPresentation() const override;
  void init() override;
  void update(float dt) override;
  void onApplicationBackgroundChanged(bool background) override;
  void onInputQueueOverflow() override;
  bool continuesAudioInBackground() const override;
  void updateWhileBackgrounded() override;
  bool renderViewBeforeScene(const View *view) const override;
  void renderScene() override;
  void cleanupScene() override;
  [[nodiscard]] GameplaySkinSessionStopHandle
  gameplaySkinPreparationCancellationHandle() const noexcept;
  void cancelGameplaySkinPreparation() noexcept;
  [[nodiscard]] std::int64_t chatteringWindowMicros() const override;
  bms_parser::Note *pressLaneAt(int lane, std::int64_t timestampMicros) override;
  bms_parser::Note *releaseLaneAt(int lane, std::int64_t timestampMicros,
                                  bool backSpin = false) override;
  bms_parser::Note *pressLane(int lane, double inputDelay) override;
  bms_parser::Note *pressLane(int mainLane, int compensateLane,
                              double inputDelay) override;
  bms_parser::Note *releaseLane(int lane, double inputDelay,
                                bool isBackSpin = false) override;
  EventHandleResult handleEvents(SDL_Event &event) override;

private:
  struct RealtimeGameplaySession;
  struct CompletedModernReplayCapture {
    std::optional<std::vector<replay::InputTransition>> acceptedInput;
    std::optional<replay::ReplayJudgementTimeline> judgementTimeline;
    std::vector<replay::ReplayTouchSample> touchSamples;
    std::vector<replay::ReplayLaneCoverEvent> laneCoverEvents;
    replay::ReplayTimeBounds timeBounds;
  };
  bool reset();
  bool startPreparedAttempt();
  bool isGuidedAccessEnabled() const;
  void showGuidedAccessReminder();
  void discardGuidedAccessReminderTouches();
  void returnFromGuidedAccessReminder();
  void prepareGuidedAccessChime();
  void playGuidedAccessChime();
  void stopGuidedAccessChime(bool release = false);
  std::optional<audio::SkinSoundHandle> guidedAccessChime;
  void prepareCompletionSounds();
  void stopCompletionSounds(bool release = false);
  void playCompletionSound(bool builtInPresented);
  std::array<std::optional<audio::SkinSoundHandle>, 3> completionSounds;
  completion_celebration::SoundTrigger completionSoundTrigger;
  gameplay::GuidedAccessReminder guidedAccessReminder;
  bool guidedAccessReminderPending = false;
  bool guidedAccessReminderExiting = false;
  bool guidedAccessReminderBackground = false;
  bool advancingGameplayInBackground = false;
  bool backgroundGaugeFailurePending = false;
  View *guidedAccessReminderLayout = nullptr;
  TextView *guidedAccessReminderIcon = nullptr;
  TextView *guidedAccessReminderTitle = nullptr;
  TextView *guidedAccessReminderWhy = nullptr;
  GuidedAccessInstructionView *guidedAccessReminderHelp = nullptr;
  GuidedAccessInstructionView *guidedAccessReminderDisableHelp = nullptr;
  View *guidedAccessButtonMarker = nullptr;
  TextView *guidedAccessButtonHint = nullptr;
  TextView *guidedAccessButtonCheck = nullptr;
  bool startRealtimeGameplayAuthority();
  void stopRealtimeGameplayAuthority(bool transferReplay);
  bool retainRealtimeCompletionFeedback(long long gameplayTimeMicros);
  void transferRealtimeGameplayResult(bool transferReplay);
  void setRealtimeGameplayIngressEnabled(bool enabled);
  void drainRealtimeTouchSamples(
      std::optional<long long> cancelPresentationAtSteadyMicros =
          std::nullopt);
  void drainRealtimeInputCommands();
  bool drainRealtimeInputInterruption();
  void drainRealtimeStartSelectInputs();
  void refreshRealtimeTouchLayout();
  void refreshLegacyTouchLayout();
  void refreshPracticeMenuInput();
  void clearPracticeMenuInput();
  bool handlePracticeMenuTouch(SDL_FingerID finger, ReplayTouchAction action,
                                Vector3 normalizedLocation);
  void createPracticeMenuControls();
  void updatePracticeMenuControls();
  gameplay::RealtimeTouchHitSnapshot makeGameplayTouchHitSnapshot(
      const gameplay::RealtimeTouchLayoutRefreshKey &key);
  void refreshGameplayPresentationGeometry();
  void updateSkinResetLayoutVisibility();
  void acquireGameplaySkinForAttempt();
  [[nodiscard]] bool shouldEnterPracticeMenu() const noexcept;
  [[nodiscard]] bool enterPracticeMenu();
  void consumePracticeMenuLaneInput(int lane, bool pressed);
  [[nodiscard]] bool preparePracticeAttemptFromMenu(
      const practice::SkinMenuAttemptPlan &attempt,
      std::string_view logContext);
  void startPracticeAttemptFromMenu();
  [[nodiscard]] bool publishRealtimeTouchHitSnapshot();
  void updateRealtimeVisualTimeline(long long gameplayTimeMicros);
  void syncRealtimeGameplaySnapshot();
  [[nodiscard]] bool realtimeGameplayAuthorityActive() const noexcept;
  void showPlaybackInitializationFailure(const std::string &message,
                                         bool allowRetry = false);
  void initializeStartPositionState();
  void applyTimelineBpm(const bms_parser::TimeLine *timeline);
  void initializePlayfieldVisualNoteSources();
  void resetSkinGameplayGraph();
  void updateSkinGameplayGraph(long long gameplayTimeMicros);
  void recordSkinGameplayGraphJudge(const bms_parser::Note *note,
                                    const JudgeResult &judgeResult,
                                    long long gameplayTimeMicros);
  void capturePlayfieldVisualState(long long gameplayTimeMicros,
                                   long long visualTimeMicros,
                                   bool startLaneIndicatorsVisible,
                                   bool practiceCountInActive,
                                   bool selectedSkinActive);
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  audio::IOSGameplayAudioProgress iosAudioProgress;
  bool recoverInterruptedAudio(bool playerRequested);
#endif
  void showPauseMenu(bool pausePlayback);
  void closePauseMenu();
  void togglePauseMenuFromInput();
  void
  handleLogicalInputCommand(const input::LogicalInputTransition &transition);
  void consumeStartSelectInput(const gameplay::StartSelectControlInput &input);
  void applyStartSelectControlActions(
      const std::vector<gameplay::StartSelectControlAction> &actions);
  void refreshRuntimePresentationConfiguration();
  void persistAutoAdjustedNotesDisplayTiming();
  void persistSkinAudioSettings();
  void abortPlayFromStartSelectControl();
  [[nodiscard]] lane_cover::State laneCoverState() const noexcept;
  void adjustLaneCoverFromInput(float deltaPercent);
  void configureQuickRetry();
  void prepareQuickRetryFeedback();
  void playQuickRetryFeedback();
  void renderQuickRetryFeedback(RenderContext &renderContext);
  quick_retry::Projection currentQuickRetryProjection() const;
  std::optional<quick_retry::Projection> realtimeQuickRetryProjection;
  bool retryIfTargetsUnreachable();
  quick_retry::Targets quickRetryTargets;
  std::unordered_map<const bms_parser::LongNote *, std::int64_t> quickRetryHellChargeTicks;
  std::int64_t quickRetryRemainingHellChargeTicks = 0;
  void updateQuickRetryHellCharge(const bms_parser::LongNote *head, long long timeMicros);
  bool quickRetryPending = false;
  bool quickRetryNewPattern = false;
  void restartCurrentPattern();
  bool restartCourseFromBeginning();
  void retryWithNewPattern();
  void finishPractice();
  void exitPracticeWithoutSummary();
  void completePracticeAttempt();
  void completePracticeSection(bool realtimeRangeFinalized);
  void finalizePracticeRangeMisses();
  void scheduleResultTransition(std::uint64_t delayMillis);
  [[nodiscard]] bool canSkipResultDelay() const;
  void skipResultDelay();
  void updatePauseButtonAction();
  bool runResultTransition();
  [[nodiscard]] std::uint64_t
  selectedSkinResultTransitionDelayMillis(long long gameplayTimeMicros) const;
  void updatePracticeHud(long long chartTimeMicros);
  [[nodiscard]] bool isReplayPlayback() const;
  [[nodiscard]] bool isCoursePlayback() const;
  [[nodiscard]] bool courseNoSpeed() const;
  [[nodiscard]] int effectiveVisibleTimeDurationMilliseconds() const;
  [[nodiscard]] float effectiveNoteStartPositionPercent() const;
  [[nodiscard]] bool shouldRecordReplay() const;
  [[nodiscard]] bool shouldPersistRecordedReplay() const;
  [[nodiscard]] bool usesModernCourseContinuation() const;
  [[nodiscard]] practice::ResultCapturePolicy resultCapturePolicy() const;
  [[nodiscard]] std::optional<NoteTimeRange> practiceNoteRange() const;
  [[nodiscard]] bool practiceInputAllowed(long long chartTimeMicros) const;
  [[nodiscard]] bool practiceReplayEventAllowed(const ReplayEvent &event) const;
  [[nodiscard]] bool
  preparationIndicatorActive(long long rawSongTimeMicros) const;
  [[nodiscard]] bool practiceCountInActive(long long rawSongTimeMicros) const;
  bool startCourseReplayChartAtCurrentIndex();
  bool startCourseChartAtCurrentIndex(bool restarting = false);
  bool startNextCourseChart();
  bool handleSkinTextInputEvent(SDL_Event &event);
  bool handleCoursePauseButtonEvent(SDL_Event &event);
  void beginCoursePauseHold(bool touch, SDL_FingerID fingerId);
  void cancelCoursePauseHold();
  void resetCoursePauseHold();
  void updateCoursePauseHoldProgress(long long currentMicros);
  void renderCoursePauseHoldRing();
  void beginReplayRecording();
  void finishReplayRecording();
  [[nodiscard]] CompletedModernReplayCapture completeModernReplayCapture();
  void recordModernCourseStage(const CompletedModernReplayCapture &capture);
  std::int64_t legacyInputTimestampMicros = 0;
  void captureModernReplayInput(int physicalLane,
                                replay::LogicalControl control,
                                bool hasReplayControl, bool pressed,
                                bool replayOnly, std::int64_t timestampMicros);
  void publishPracticeGhost();
  void buildReplayNoteLookup();
  void processReplayEvents(long long gameplayTimeMicros);
  void processReplayLaneCoverEvents(long long gameplayTimeMicros);
  void applyReplayEvent(const ReplayEvent &event, long long visualTimeMicros);
  void applyReplayLaneCoverEvent(const ReplayLaneCoverEvent &event);
  void applyReplayGauge(const ReplayEvent &event, bool synchronizeHistory = true);
  bms_parser::Note *findReplayNote(const ReplayEvent &event) const;
  void resetHellChargeGaugeTracking(long long gameplayTimeMicros);
  void updateHellChargeGauge(long long gameplayTimeMicros);
  [[nodiscard]] long long getAudioOffsetMicros() const;
  [[nodiscard]] long long getStartPositionMicros() const;
  [[nodiscard]] long long getAudioSeekPositionMicros() const;
  [[nodiscard]] long long
  getGameplayTimeMicros(long long rawSongTimeMicros) const;
  [[nodiscard]] long long getInputSongTimeMicros(long long songTimeMicros,
                                                 double inputDelay = 0.0) const;
  [[nodiscard]] long long getJudgementTimeMicros(long long songTimeMicros,
                                                 double inputDelay = 0.0) const;
  [[nodiscard]] long long getVisualOffsetMicros() const;
  [[nodiscard]] long long getVisualTimeMicros(long long songTimeMicros) const;
  [[nodiscard]] long long
  getNoteDisplayTimeMicros(long long visualTimeMicros) const;
  [[nodiscard]] double
  noteDisplayBpmAtGameplayTime(long long gameplayTimeMicros) const;
  View *pauseLayout = nullptr;
  View *pausePenaltyText = nullptr;
  View *playbackFailureLayout = nullptr;
  Button *playbackRetryButton = nullptr;
  TextView *playbackFailureMessage = nullptr;
  Button *pauseButton = nullptr;
  Button *practiceRestartButton = nullptr;
  View *practiceMenuControls = nullptr;
  TextView *practiceMenuSelectionText = nullptr;
  Button *skinResetLayoutButton = nullptr;
  TextView *practiceHudText = nullptr;
  bool coursePauseHoldActive = false;
  bool coursePauseHoldRewinding = false;
  bool coursePauseHoldTouch = false;
  SDL_FingerID coursePauseHoldFinger = -1;
  long long coursePauseHoldStartMicros = 0;
  long long coursePauseHoldRewindStartMicros = 0;
  float coursePauseHoldProgress = 0.0f;
  float coursePauseHoldRewindStartProgress = 0.0f;
  StartOptions options;
  gameplay::GameplayPolicyBuildOutcome rulesetPolicyBuild;
  Judge judge;
  ScoreProvenance attemptProvenance;
  void processLegacyPendingReleases(long long time);
  void checkPassedTimeline(long long time);
  void detonateLandmine(bms_parser::LandmineNote *note,
                        long long songTimeMicros, long long judgeTimeMicros);
  void expireGimmickNote(bms_parser::Note *note, long long judgeTimeMicros);
  void onJudge(const JudgeResult &judgeResult, PlayfieldJudgeEventClock clock,
               bool recordTimingSample = true,
               const bms_parser::Note *graphNote = nullptr, int lane = -1);
  [[nodiscard]] PlayfieldJudgeEventClock
  judgeEventClock(long long songTimeMicros) const;
  void appendReplayEvent(ReplayEventAction action, int lane,
                         const bms_parser::Note *note, long long songTimeMicros,
                         long long judgeTimeMicros,
                         const JudgeResult &judgeResult,
                         bool checkGaugeFailure = true,
                         bool releaseByBackspin = false,
                         bool releaseByHolding = false);
  void recordPreparationLaneEvent(ReplayEventAction action, int lane,
                                  long long songTimeMicros);
  void appendReplayLaneCoverEvent(float noteStartPositionPercent,
                                  long long songTimeMicros,
                                  bool resetVisibleTimeReference,
                                  ReplayLaneCoverChangeKind changeKind);
  bool handleTouchInput(SDL_FingerID fingerIndex, ReplayTouchAction action,
                        Vector3 normalizedLocation, std::uint64_t timestampMicros = 0);
  bool handleTouchInputAtGameplayTime(
      SDL_FingerID fingerIndex, ReplayTouchAction action,
      Vector3 normalizedLocation, long long gameplayTimeMicros,
      bool allowBuiltInControl = true, gameplay::TouchPress press = {});
  void drainTouchVisualization();
  void publishTouchPoint(SDL_FingerID finger, ReplayTouchAction action,
                         Vector3 point, long long gameplayTimeMicros);
  bool handleFloatingLaneCoverInput(SDL_FingerID fingerIndex,
                                    ReplayTouchAction action,
                                    Vector3 normalizedLocation,
                                    long long songTimeMicros);
  void cancelLegacyFloatingLaneCoverTouch();
  void persistFloatingLaneCoverSettings();
  void appendReplayTouchSample(SDL_FingerID fingerIndex,
                               ReplayTouchAction action,
                               Vector3 normalizedLocation,
                               long long songTimeMicros);
  JudgeResult pressNote(bms_parser::Note *note, long long pressedTime,
                        const JudgeResult *precomputedJudge = nullptr,
                        long long songTimeMicros = -1, bool recordEvent = true);
  JudgeResult releaseNote(bms_parser::Note *Note, long long ReleasedTime,
                          const JudgeResult *precomputedJudge = nullptr,
                          long long songTimeMicros = -1,
                          bool recordEvent = true);
  std::unique_ptr<RhythmState> ownedState;
  RhythmState *state = nullptr;
  pacemaker::Target activePacemakerTarget;
  pacemaker::Target activeBestScoreTarget;
  std::optional<PlayfieldIrTargetState> activeSkinIrTarget;
  std::string skinIrTargetSelection;
  std::optional<ir::IrRankingRequest> skinIrRankingRequest;
  std::uint64_t skinIrRankingGeneration = 0;
  std::uint64_t skinIrRankingRevision = 0;
  std::uint64_t skinIrAccountRevision = 0;
  std::uint64_t skinIrRankingEvidenceRevision = 0;
  int skinIrLocalBestScore = 0;
  std::optional<int> skinIrPreviousUserRank;
  std::optional<ScoreBestSnapshot> activePacemakerBest;
  std::optional<ChartScoreHistorySnapshot> activePersistedScore;
  std::optional<PlayfieldRivalScoreState> activeRivalScore;
  std::optional<int> activeTargetPlayOption;
  PlayerScoreHistorySnapshot activePlayerScoreHistory;
  int playfieldSongReviewFavorite = 0;
  bool playfieldChartHasDocument = false;
  bool chartImageAvailabilityStarted = false;
  gameplay::BmsResourceImageAvailabilityProbe stageFileAvailability;
  gameplay::BmsResourceImageAvailabilityProbe backBmpAvailability;
  std::optional<ResultPreviousBestData> activeReplayPacemakerPreviousBest;
  ReplayRecordTask bestReplayLoadTask;
  PlayfieldChartVisualModel playfieldChartVisualModel;
  SkinGameplayGraphAccumulator skinGameplayGraph;
  std::unordered_map<const bms_parser::Note *, ChartVisualId>
      skinGameplayGraphSourceIds;
  PlayfieldProjection playfieldProjection;
  std::unique_ptr<PlayfieldVisualStateStore> ownedPlayfieldVisualStateStore;
  PlayfieldVisualStateStore *playfieldVisualStateStore = nullptr;
  PlayfieldPresentationConfig playfieldPresentationConfiguration;
  std::unique_ptr<PlayfieldPresentation> ownedPresentation;
  GameplaySkinSessionStopOwner gameplaySkinSessionStopOwner;
  BuiltInPlayfieldPresentation *builtInPresentation = nullptr;
  PlayfieldPresentation *presentation = nullptr;
  std::unique_ptr<PlayfieldPresentationEventFanout>
      ownedPresentationEventFanout;
  PlayfieldPresentationEventFanout *presentationEventFanout = nullptr;
  std::unique_ptr<RhythmLaneInputController> ownedLaneInputController;
  RhythmLaneInputController *laneInputController = nullptr;
  std::unique_ptr<RhythmInputHandler> ownedInputHandler;
  RhythmInputHandler *inputHandler = nullptr;
  std::unique_ptr<RealtimeGameplaySession> realtimeGameplaySession;
  std::uint64_t realtimeGameplayEpoch = 0;
  bool realtimeGameplayAuthorityWaitingForSkinGeometry = false;
  std::unordered_map<int, bool> lanePressed;
  bool startButtonPressed = false;
  bool selectButtonPressed = false;
  ReplayData recordedReplay;
  ReplayData analyticsReplay;
  std::unique_ptr<replay::ReplayInputRecorder> modernReplayInputRecorder;
  std::optional<std::vector<replay::InputTransition>>
      completedModernReplayInput;
  std::optional<GaugeStateSnapshot> courseStageInitialGauge;
  std::optional<replay::ReplayJudgementTimeline> completedJudgementTimeline;
  std::string modernReplayCaptureDiagnostic;
  ResultPersistenceOptions resultPersistenceOptions;
  std::string resultPersistenceAttemptId;
  std::unordered_map<long long, ReplayTouchSample> lastRecordedTouchSamples;
  gameplay::TouchVisualization touchVisualization;
  std::unordered_map<std::string, bms_parser::Note *> replayNoteLookup;
  std::unordered_map<bms_parser::LongNote *, long long>
      hellChargeGaugeBalanceMicros;
  long long initialHellChargeGaugeUpdateMicros = 0;
  long long lastHellChargeGaugeUpdateMicros = 0;
  size_t replayEventCursor = 0;
  size_t replayLaneCoverCursor = 0;
  bool playbackInitializationFailed = false;
  bool practiceMenuActive = false;
  std::optional<int> originalPracticeTotalNotes;
  practice::SkinMenuInputController practiceMenuInput;
  bool practiceMenuStartRequested = false;
  long long practiceGaugeWarningUntilMicros = 0;
  long long practiceMenuStartBlockedUntilMicros = 0;
  long long practiceMenuPresentationStartMicros = 0;
  std::unique_ptr<gameplay::PracticeMenuTouchInput> practiceMenuTouchInput;
  std::optional<gameplay::RealtimeTouchLayoutRefreshKey> practiceMenuTouchLayoutKey;
  bool practiceGhostPublished = false;
  bool recordedAttemptCompleted = false;
  bool resultTransitionScheduled = false;
  bool resultDelaySkipRequested = false;
  bool naturalResultDelay = false;
  bool pauseButtonShowsSkip = false;
  std::function<bool()> pendingResultTransition;
  bool resultPersistenceAttemptCreationTried = false;
  std::optional<gameplay::StartSelectControl> startSelectControl;
  std::optional<gameplay_hispeed::State> playfieldHispeedState;
  bool playfieldLaneCoverEnabled = true;
  bool playfieldLiftEnabled = false;
  float playfieldLiftRatio = 0.1F;
  bool playfieldHiddenEnabled = false;
  float playfieldHiddenRatio = 0.1F;
  // ControlInputProcessor starts on Lift when both Lift and HIDDEN are active,
  // and flips this target on each short START+SELECT conjunction.
  bool playfieldChangeLiftTarget = true;
  bool floatingLaneCoverDragActive = false;
  bool floatingLaneCoverDragChanged = false;
  // Cover and speed controls update memory immediately; persist at lifecycle
  // boundaries so continuous scratch input never waits for profile disk I/O.
  bool floatingLaneCoverSettingsDirty = false;
  bool notesDisplayTimingSettingsDirty = false;
  bool skinAudioSettingsDirty = false;
  SDL_FingerID floatingLaneCoverFinger = -1;
  float floatingLaneCoverDragOffsetY = 0.0f;
  std::uint64_t playfieldFrameSerial = 0;
  PlayfieldVisualState capturedPlayfieldVisualState;
  PlayfieldProjectionResult capturedPlayfieldProjection;
  std::vector<const bms_parser::Note *> playfieldVisualNoteSources;
  float playfieldLaneCoverPercent = 0.0F;
  bool playfieldLaneCoverResetPending = false;
  bool gameplaySkinSafeBoundsInitialized = false;
  double gameplaySkinSafeBoundsX = 0.0;
  double gameplaySkinSafeBoundsY = 0.0;
  double gameplaySkinSafeBoundsWidth = 0.0;
  double gameplaySkinSafeBoundsHeight = 0.0;
  double currentGameplayBpm = 0.0;
  double currentGameplayScrollRate = 1.0;
  preparation::Plan preparationPlan;
  std::unique_ptr<TextView> ownedLaneStateText;
  TextView *laneStateText = nullptr;
  void configurePacemakerTarget();
  void configureSkinIrTarget();
  void updateSkinIrTarget();
  void startBestReplayLoad(std::string attemptId,
                           std::filesystem::path chartPath);
  void applyPendingBestReplay();
  void applyLoadedBestReplay(const ReplayData &loaded);
  void stopBestReplayLoad();
  void updatePacemakerStatus();
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  void applySkinAudioVolume(skin::SkinAudioVolumeWriterTarget target,
                            float value);
#endif
  void updateGaugeStatusText();
  bool finishIfGaugeFailed();
  void updateLaneStateText();
};
