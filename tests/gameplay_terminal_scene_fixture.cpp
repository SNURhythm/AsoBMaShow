#include "audio/AudioMix.h"
#include "scene/play/PracticeMenuTouchInput.h"
#include "i18n/Localization.h"
#include "GameplayKeyMode.h"
#include "RAII.h"
#include "ir/tachi/TachiEligibility.h"
#include "scene/play/GamePlayStartOptions.h"
#include "scene/play/GamePlayTiming.h"
#include "scene/play/GuidedAccessReminder.h"
#include "scene/play/PracticeNoteFinalizer.h"
#include "scene/play/RealtimeGameplayAuthorityPolicy.h"
#include "scene/play/RealtimeGameplayWorker.h"
#include "scene/play/RealtimeGameplayInputRegistration.h"
#include "input/RealtimePhysicalInputRouter.h"
#include "input/AndroidRealtimeInputGate.h"
#include "scene/play/PlayfieldPresentationEvents.h"
#include "scene/play/JudgementTimingSample.h"
#include "scene/play/PlayfieldVisualState.h"
#include "scene/play/GameplaySkinPracticeSongInformation.h"
#include "scene/play/CompletionCelebrationSound.h"
#include "scene/play/GameplayNoteJudgeRole.h"
#include "scene/play/LongNoteJudgement.h"
#include "ChartTiming.h"
#include "scene/play/QuickRetry.h"
#include "scene/play/RhythmLaneInputController.h"
#include "scene/play/StartSelectControl.h"
#include "replay/ReplayInputRecorder.h"
#include "practice/PracticeResultFlow.h"
#include "Uuid.h"
#include "CourseConstraintUtils.h"
#include "CourseIdentity.h"
#include "ResultPersistenceCoordinator.h"
#include "replay/ReplaySetupProvenance.h"
#include "replay/CourseReplayConsumer.h"
#include "skin/beatoraja/GameplaySkinEndAnimation.h"
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_uikit_rawtouch.h>
#include <array>
#include <deque>
#include <yoga/Yoga.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <string_view>
#include <thread>
#include <tuple>
#include <unordered_set>

void require(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}


struct FixtureJukebox {
  long long time = 0;
  bool paused = false;
  std::function<void()> beforeResume;
  long long getTimeMicros() const { return time; }
  void stop() {}
  void pause() { paused = true; }
  void pauseClock() { paused = true; }
  void resume() { if (beforeResume) beforeResume(); paused = false; }
  bool isPaused() const { return paused; }
  bool allowLiveKeysounds = false;
  std::vector<int> keysounds;
  void playKeySound(int wav, std::uint64_t = 0) {
    require(allowLiveKeysounds, "Watch must not request live keysounds");
    keysounds.push_back(wav);
  }
  std::vector<std::pair<std::uint64_t, float>> voiceGains;
  void setKeysoundVoiceGain(std::uint64_t id, float gain) {
    require(allowLiveKeysounds, "Watch must not request live voice controls");
    voiceGains.emplace_back(id, gain);
  }
};

std::deque<IOSRawTouchEvent> reminderTouches;
std::uint64_t reminderTicks = 0;
bool IsIOSPad() { return true; }
extern "C" size_t IOSPopRawTouchEvents(IOSRawTouchEvent *buffer, size_t capacity) {
  size_t count = 0;
  while (count < capacity && !reminderTouches.empty()) {
    buffer[count++] = reminderTouches.front();
    reminderTouches.pop_front();
  }
  return count;
}

bool fixtureAndroid = false;
bool fixtureIos = false;

struct FixtureInput {
  int touchPumps = 0;
  std::vector<input::InputScope> activeScopes;
  void setBindings(const InputProfile &, std::vector<input::InputScope> scopes) {
    activeScopes = std::move(scopes);
  }
  void stopListen() {}
  int pendingTouches = 0;
  int pumpedTouches = 0;
  int touchDiscards = 0;
  bool dragOwned = false;
  void pumpPendingTouchEvents() { ++touchPumps; pumpedTouches += pendingTouches; pendingTouches = 0; }
  void discardPendingTouchEvents() { ++touchDiscards; pendingTouches = 0; dragOwned = false; }
  bool background = false;
  void setApplicationBackground(bool value) { background = value; if (value) cancelInputState(); else discardPendingTouchEvents(); }
  int inputCancellations = 0;
  void cancelInputState() { ++inputCancellations; discardPendingTouchEvents(); }
};

struct FixtureTouchRouter {
  bool advanceSpinScratch(long long) { return true; }
};

struct FixtureWorker {
  gameplay::RealtimeGameplaySnapshot snapshot;
  std::unique_ptr<gameplay::RealtimeGameplayWorker> native;
  gameplay::RealtimeGameplayFault fault() const {
    return native ? native->fault() : gameplay::RealtimeGameplayFault::None;
  }
  std::shared_ptr<gameplay::RealtimeGameplaySnapshot> acquireLatestSnapshot() const {
    if (native) {
      auto lease = native->acquireLatestSnapshot();
      return lease ? std::make_shared<gameplay::RealtimeGameplaySnapshot>(*lease) : nullptr;
    }
    return std::make_shared<gameplay::RealtimeGameplaySnapshot>(snapshot);
  }
  std::function<void()> beforeStop;
  bool suspend() { return native ? native->suspend() : true; }
  bool requestSuspend() { return native ? native->requestSuspend() : true; }
  bool resume() { return native ? native->resume() : true; }
  bool completeChartWhileSuspended(std::int64_t time) { return native->completeChartWhileSuspended(time); }
  void stop() {
    if (beforeStop) beforeStop();
    native->stop();
  }
  auto copyGaugeHistoryWhileQuiescent() const { return native->copyGaugeHistoryWhileQuiescent(); }
  auto copyGaugeHistoriesWhileQuiescent() const { return native->copyGaugeHistoriesWhileQuiescent(); }
  auto copyAcceptedReplayInputWhileQuiescent() const { return native->copyAcceptedReplayInputWhileQuiescent(); }
  auto copyJudgementTimelineWhileQuiescent() const { return native->copyJudgementTimelineWhileQuiescent(); }
  auto copyReplayEventsWhileQuiescent() const { return native->copyReplayEventsWhileQuiescent(); }
};

struct FixtureRealtimeSession {
  bool uiTouchCaptured = false;
  int pendingUiTouches = 0;
  int uiTouchCancellations = 0;
  void cancelNativeUiTouches() {
    uiTouchCaptured = false;
    pendingUiTouches = 0;
    ++uiTouchCancellations;
  }
  std::mutex inputInterruptionMutex;
  FixtureJukebox *audio = nullptr;
  std::unique_ptr<input::RealtimePhysicalInputRouter> physicalInputRouter;
  std::unique_ptr<input::AndroidRealtimeInputGate> androidPhysicalInputGate;
  void publishKeyboardTextFocus() {
    if (androidPhysicalInputGate) androidPhysicalInputGate->setKeyboardTextFocused(false, 0);
  }
  std::atomic_bool inputInterrupted{false};
  std::atomic_bool inputFallbackReady{false};
  std::uint64_t inputInterruptionGeneration = 0;
  gameplay::BoundedMpscQueue<input::LogicalInputTransition, 16> inputCommands;
  void interruptInput(const input::InputInterruption &interruption);
  std::mutex touchRouterMutex;
  std::unique_ptr<FixtureTouchRouter> touchRouter;
  std::atomic_bool acceptingTouch{false};
  std::atomic_bool touchRoutingRecoveryRequested{false};
  std::unique_ptr<FixtureWorker> worker;
  gameplay::BoundedMpscQueue<gameplay::StartSelectControlInput, 16> startSelectInputs;
  std::atomic_bool startSelectInputOverflow{false};
  std::vector<bms_parser::Note *> notes;
  bool resultTransferred = false;
  std::uint64_t appliedSnapshotGeneration = 0;
  std::uint64_t appliedNoteRevision = 0;
  std::uint64_t appliedGraphJudgementRevision = 0;
  std::uint64_t appliedGraphGaugeRevision = 0;
  std::uint64_t appliedTransactionSequence = 0;
  std::atomic_bool acceptingNativeInput{false};
  std::unique_ptr<gameplay::RealtimeGameplayInputRegistration> inputRegistration;
};

struct FixturePresentation {
  std::unordered_map<ChartVisualId, NotePresentationState> noteStates;
  std::unique_ptr<PlayfieldVisualStateStore> timingState;
  void setNoteState(NotePresentationState state) {
    noteStates.insert_or_assign(state.id, state);
  }
  void onLanePressed(int lane, JudgeResult judge, long long time) {
    if (timingState) timingState->onLanePressed(lane, judge, time);
  }
  void onLaneReleased(int lane, long long time) {
    if (timingState) timingState->onLaneReleased(lane, time);
  }
  void onTimingSample(JudgeResult judge, PlayfieldJudgeEventClock clock) {
    if (timingState) timingState->onTimingSample(judge, clock);
  }
  void onLaneJudge(int lane, JudgeResult judge, int combo, int score,
                   PlayfieldJudgeEventClock clock, bool recordTimingSample) {
    if (timingState)
      timingState->onLaneJudge(lane, judge, combo, score, clock, recordTimingSample);
  }
  void applyGameplayGraphState(const SkinGameplayDynamicGraphState &) {}
  void setAuthoritativeCompletionCelebration(completion_celebration::State state) {
    if (timingState) timingState->setAuthoritativeCompletionCelebration(state);
  }
  void observeCompletionProgress(int passedNotes, long long visualMicros) {
    if (timingState) timingState->observeCompletionProgress(passedNotes, visualMicros);
  }
  void clearLiveTouchPoints() {}
};

struct FixturePauseView {
  bool visible = false;
  YGDisplay display = YGDisplayFlex;
  void setDisplay(YGDisplay value) { display = value; }
  void setVisible(bool value) { visible = value; }
  bool getVisible() const { return visible; }
};

struct ReminderSceneManager {
  std::unordered_set<Scene *> backgroundScenes;
  int returns = 0;
  template <typename Destination> void changeScene(Destination, bool) { ++returns; }
};

constexpr long long kHellChargeGaugeTickMicros = 200'000;


struct Scene {
  void onInputQueueOverflow() {}
};
class GamePlayScene : public Scene {
public:
  bms_parser::Chart ownedChart;
  bms_parser::Chart *chart = &ownedChart;
  bool scratchlessAllowed = false;
  int presentationKeyMode() const;
  std::unique_ptr<RhythmState> state;
  StartOptions options;
  struct {
    FixtureJukebox jukebox;
    struct {
      int plays = 0;
      float gain = -1.0F;
      void stopSkinSound(int) {}
      int lastSound = 0;
      audio::Bus bus = audio::Bus::System;
      void playSkinSound(int sound, float value, bool, audio::Bus category) {
        ++plays; lastSound = sound; gain = value; bus = category;
      }
    } systemSounds;
    auto &systemAudio() { return systemSounds; }
    struct {
      std::optional<int> sound = 1;
      std::optional<long long> startedMicros;
      std::string reason;
    } quickRetryFeedback;
    std::function<void()> requestImprovedFramePacing;
    std::atomic_bool appInBackground{false};
    InputProfile inputProfile;
    void refreshAudioTimingProfile(bool) {}
    struct {
      struct { struct { float masterVolume = 1.0F; } audio; } audioVideo;
      bool inputKeysoundEnabled = true;
      bool ipadGestureReminderEnabled = false;
      int notesDisplayTimingMilliseconds = 0;
      bool notesDisplayTimingAutoAdjust = false;
      int skinMusicSelectScrollDurationLow = 300;
      int skinMusicSelectScrollDurationHigh = 50;
      int skinMusicSelectAnalogTicksPerScroll = 3;
    } settings;
    ReminderSceneManager reminderSceneManager;
    ReminderSceneManager *sceneManager = &reminderSceneManager;
    struct {
      int fallbackCompletions = 0;
      std::vector<input::InputDeviceSnapshot> snapshot() const {
        return {{.stableId = "keyboard", .connected = true}};
      }
      void resetGyroscopeTurntableSession() {}
      void completeRealtimeInputFallback() { ++fallbackCompletions; }
    } inputDeviceRegistry;
  } context;
  FixtureInput *inputHandler = nullptr;
  std::unique_ptr<FixtureInput> ownedInputHandler;
  std::unique_ptr<FixtureRealtimeSession> realtimeGameplaySession;
  std::optional<gameplay::StartSelectControl> startSelectControl;
  bool practiceMenuActive = false;
  practice::SkinMenuInputController practiceMenuInput;
  std::unique_ptr<gameplay::PracticeMenuTouchInput> practiceMenuTouchInput;
  std::optional<gameplay::RealtimeTouchLayoutRefreshKey> practiceMenuTouchLayoutKey;
  void clearPracticeMenuInput();
  void updatePracticeMenuControls() {}
  bool practiceMenuStartRequested = false;
  long long practiceGaugeWarningUntilMicros = 0;
  long long practiceMenuStartBlockedUntilMicros = 0;
  bool touchVisualizerLoaded = false;
  bool recordedAttemptCompleted = false;
  bool resultTransitionScheduled = false;
  bool resultDelaySkipRequested = false;
  bool naturalResultDelay = false;
  std::function<bool()> pendingResultTransition;
  bool canSkipResultDelay() const;
  void skipResultDelay();
  bool runResultTransition();
  void updatePauseButtonAction() {}

  bool startButtonPressed = false;
  bool selectButtonPressed = false;
  bool playfieldChangeLiftTarget = false;
  ReplayData recordedReplay;
  ReplayData analyticsReplay;
  struct CompletedModernReplayCapture {
    std::optional<std::vector<replay::InputTransition>> acceptedInput;
    std::optional<replay::ReplayJudgementTimeline> judgementTimeline;
    std::vector<replay::ReplayTouchSample> touchSamples;
    std::vector<replay::ReplayLaneCoverEvent> laneCoverEvents;
    replay::ReplayTimeBounds timeBounds;
  };
  std::unique_ptr<replay::ReplayInputRecorder> modernReplayInputRecorder;
  std::optional<std::vector<replay::InputTransition>> completedModernReplayInput;
  std::optional<replay::ReplayJudgementTimeline> completedJudgementTimeline;
  std::string modernReplayCaptureDiagnostic;
  std::size_t replayEventCursor = 0;
  std::optional<GaugeStateSnapshot> courseStageInitialGauge;
  bool playfieldLaneCoverEnabled = false;
  ScoreProvenance attemptProvenance = ScoreProvenance::Legacy();
  FixturePauseView *pauseLayout = nullptr;
  FixturePauseView *pausePenaltyText = nullptr;
  FixturePauseView *pauseButton = nullptr;
  FixturePauseView *practiceRestartButton = nullptr;
  bool realtimeGameplayAuthorityWaitingForSkinGeometry = false;
  bool playbackInitializationFailed = false;
  gameplay::GuidedAccessReminder guidedAccessReminder;
  bool guidedAccessReminderPending = false;
  bool guidedAccessReminderExiting = false;
  bool guidedAccessReminderBackground = false;
  bool advancingGameplayInBackground = false;
  bool backgroundGaugeFailurePending = false;
  bool guidedAccessEnabled = false;
  bool isGuidedAccessEnabled() const { return guidedAccessEnabled; }
  FixturePauseView reminderLayout;
  FixturePauseView *guidedAccessReminderLayout = &reminderLayout;
  void discardGuidedAccessReminderTouches();
  void showGuidedAccessReminder() { reminderLayout.setVisible(true); }
  int controlSettingsFlushes = 0;
  void persistFloatingLaneCoverSettings() { ++controlSettingsFlushes; }
  void onApplicationBackgroundChanged(bool background);
  void onInputQueueOverflow();
  bool continuesAudioInBackground() const;
  void updateWhileBackgrounded();
  void returnFromGuidedAccessReminder();
  int chimePlays = 0;
  int chimeStops = 0;
  int chimeReleases = 0;
  bool isGamePaused = false;
  std::array<std::optional<int>, 3> completionSounds{11, 22, 33};
  void playCompletionSound(bool builtInPresented);
  completion_celebration::SoundTrigger completionSoundTrigger;
  void stopCompletionSounds() {}
  void playGuidedAccessChime() { ++chimePlays; }
  void stopGuidedAccessChime(bool release = false) {
    ++chimeStops;
    if (release) ++chimeReleases;
  }
  int attemptStarts = 0;
  bool nativeBackground = false;
  bool startedWhileNativeBackground = false;
  bool startPreparedAttempt() {
    stopGuidedAccessChime(true);
    ++attemptStarts;
    startedWhileNativeBackground |= nativeBackground;
    state->isPlaying = true;
    return true;
  }
  bool queueDeferred = false;
  unsigned frame = 0;
  std::vector<std::pair<unsigned, std::function<bool()>>> deferred;
  void finishFrame() {
    auto callbacks = std::move(deferred);
    deferred.clear();
    for (auto &entry : callbacks) {
      if (entry.first <= frame) entry.second();
      else deferred.push_back(std::move(entry));
    }
    ++frame;
  }
  bool useProductionResetBoundary = false;
  int transitions = 0;
  int resets = 0;
  std::unique_ptr<RhythmState> stoppedSnapshot;
  long long offset = 0;
  long long clock = 0;
  std::optional<std::int64_t> sourcePlaytime;
  PlayfieldChartVisualModel playfieldChartVisualModel;
  Judge judge{2};
  gameplay::GameplayPolicyBuildOutcome rulesetPolicyBuild;
  std::unordered_map<int, bool> lanePressed;
  std::unordered_map<std::string, bms_parser::Note *> replayNoteLookup;
  PlayfieldVisualState capturedPlayfieldVisualState;
  std::unordered_map<const bms_parser::Note *, ChartVisualId> skinGameplayGraphSourceIds;
  std::unique_ptr<FixturePresentation> presentationEventFanout = std::make_unique<FixturePresentation>();
  std::unique_ptr<FixturePresentation> playfieldVisualStateStore = std::make_unique<FixturePresentation>();

  GamePlayScene() {
    ownedChart.Meta.TotalNotes = 2;
    ownedChart.Meta.KeyMode = 7;
    ownedChart.Meta.MD5 = std::string(32, 'b');
    ownedChart.Meta.SHA256 = std::string(64, 'a');
    ownedChart.Meta.BmsPath = "library/abort.bms";
    ownedChart.Meta.Rank = 2;
    ownedChart.Meta.LnMode = 1;
    ownedChart.Meta.HasTotal = true;
    ownedChart.Meta.Total = 200;
    auto *measure = new bms_parser::Measure();
    for (const long long timing : {2'000'000LL, 3'000'000LL}) {
      auto *timeline = new bms_parser::TimeLine(8, false);
      timeline->Timing = timing;
      timeline->SetNote(0, new bms_parser::Note(1));
      measure->TimeLines.push_back(timeline);
    }
    ownedChart.Measures.push_back(measure);
    state = std::make_unique<RhythmState>(chart, false);
    state->isPlaying = true;
  }

  void update(float dt);
  void updateSkinIrTarget() {}
  void configureSkinIrTarget() {}
  std::optional<PlayfieldIrTargetState> activeSkinIrTarget;
  std::optional<ir::IrRankingRequest> skinIrRankingRequest;
  std::optional<int> skinIrPreviousUserRank;
  void showPauseMenu(bool pausePlayback);
  void closePauseMenu();
  bool drainRealtimeInputInterruption();
  void togglePauseMenuFromInput();
  void restartCurrentPattern();
  void resetAttemptBoundaryForTest();
  void resetCoursePauseHold() {}
  void updateSkinResetLayoutVisibility() {}
  template <typename Callback> void defer(Callback callback, int, bool waitFrame) {
    if (queueDeferred) deferred.emplace_back(frame + (waitFrame ? 1 : 0), callback);
    else callback();
  }
  void completePracticeSection(bool realtimeRangeFinalized);
  void finalizePracticeRangeMisses();
  void completePracticeAttempt();
  void finishReplayRecording();
  void abortPlayFromStartSelectControl();
  void consumeStartSelectInput(const gameplay::StartSelectControlInput &input);
  void drainRealtimeStartSelectInputs();
  CompletedModernReplayCapture completeModernReplayCapture();
  void processReplayEvents(long long gameplayTimeMicros);
  void recordModernCourseStage(const CompletedModernReplayCapture &capture);
  practice::ResultCapturePolicy resultCapturePolicy() const;
  int effectiveNoteStartPositionPercent() const { return 0; }

  bool realtimeGameplayAuthorityActive() const {
    return realtimeGameplaySession != nullptr;
  }
  void applyPendingBestReplay() {}
  int touchPumpsAtCommandDrain = -1;
  void drainRealtimeInputCommands() {
    touchPumpsAtCommandDrain = inputHandler ? inputHandler->touchPumps : 0;
  }
  std::function<void()> onIngressClosed;
  std::function<void()> onTouchDrain;
  void setRealtimeGameplayIngressEnabled(bool enabled) {
    if (!enabled && onIngressClosed) onIngressClosed();
    setRealtimeGameplayIngressEnabledFromProduction(enabled);
  }
  void setRealtimeGameplayIngressEnabledFromProduction(bool enabled);
  void drainRealtimeTouchSamples() { if (onTouchDrain) onTouchDrain(); }
  void drainTouchVisualization() {}
  struct { void clear() {} } touchVisualization;
  long long nowMicros() const { return clock; }
  void startPracticeAttemptFromMenu();
  void consumePracticeMenuLaneInput(int lane, bool pressed);
  int practiceMenuPreparations = 0;
  bool preparePracticeAttemptFromMenu(const practice::SkinMenuAttemptPlan &attempt,
                                      std::string_view) {
    ++practiceMenuPreparations;
    applySkinMenuAttemptPlanToStartOptions(options, attempt);
    return true;
  }
  bool isReplayPlayback() const { return options.replayData != nullptr; }
  void applyStartSelectControlActions(
      const std::vector<gameplay::StartSelectControlAction> &actions) {
    for (const auto &action : actions) {
      if (action.kind == gameplay::StartSelectControlActionKind::Exit) {
        abortPlayFromStartSelectControl();
      } else {
        require(action.kind == gameplay::StartSelectControlActionKind::ToggleLiftHiddenTarget,
                "fixture permits only the conjunction's preceding lift toggle");
        playfieldChangeLiftTarget = !playfieldChangeLiftTarget;
      }
    }
  }
  void updateCoursePauseHoldProgress(long long) {}
  void cancelCoursePauseHold() {}
  long long getAudioOffsetMicros() const { return offset; }
  long long getGameplayTimeMicros(long long raw) const { return raw + offset; }
  void updatePracticeHud(long long) {}
  void syncRealtimeGameplaySnapshot() {
    if (realtimeGameplaySession && realtimeGameplaySession->worker &&
        realtimeGameplaySession->worker->native) {
      syncRealtimeGameplaySnapshotFromWorker();
      return;
    }
    require(stoppedSnapshot != nullptr, "realtime fixture must supply a final domain snapshot");
    *state = *stoppedSnapshot;
  }
  void syncRealtimeGameplaySnapshotFromWorker();
  void stopRealtimeGameplayAuthorityFromWorker(bool transferReplay);
  void transferRealtimeGameplayResult(bool transferReplay);
  bool retainRealtimeCompletionFeedbackFromWorker(long long gameplayTimeMicros);
  bool retainRealtimeCompletionFeedback(long long gameplayTimeMicros) {
    if (realtimeGameplaySession && realtimeGameplaySession->worker->native)
      return retainRealtimeCompletionFeedbackFromWorker(gameplayTimeMicros);
    if (stoppedSnapshot) *state = *stoppedSnapshot;
    return true;
  }
  void refreshRealtimeTouchLayout() {}
  long long getVisualOffsetMicros() const { return 0; }
  void updateLaneStateText() {}
  void updateGaugeStatusText() {}
  void updatePacemakerStatus() {}
  void updateRealtimeVisualTimeline(long long) {}
  bool practiceReplayEventAllowed(const ReplayEvent &) const { return true; }
  long long getVisualTimeMicros(long long time) const { return time; }
  void applyReplayEvent(const ReplayEvent &event, long long visualTimeMicros);
  void applyReplayGauge(const ReplayEvent &event, bool synchronizeHistory = true);
  void buildReplayNoteLookup();
  bms_parser::Note *findReplayNote(const ReplayEvent &event) const;
  JudgeResult pressNote(bms_parser::Note *, long long, const JudgeResult *, long long, bool = true);
  JudgeResult releaseNote(bms_parser::Note *, long long, const JudgeResult *, long long, bool);
  void expireGimmickNote(bms_parser::Note *, long long);
  void processReplayLaneCoverEvents(long long) {}
  bool preparationIndicatorActive(long long) const { return false; }
  std::optional<std::int64_t> beatorajaPlaytimeMillis(
      bms_parser::Chart *, const StartOptions &, long long) const { return sourcePlaytime; }
  void stopRealtimeGameplayAuthority(bool transferReplay) {
    if (realtimeGameplaySession && realtimeGameplaySession->worker &&
        realtimeGameplaySession->worker->native) {
      stopRealtimeGameplayAuthorityFromWorker(transferReplay);
      return;
    }
    if (realtimeGameplaySession != nullptr && stoppedSnapshot != nullptr) {
      require(transferReplay, "abort must transfer the final accepted snapshot");
      *state = *stoppedSnapshot;
    }
    realtimeGameplaySession.reset();
  }
  void showPlaybackInitializationFailure(const char *) {
    require(false, "unexpected realtime failure");
  }
  void updateHellChargeGauge(long long time) {
    if (useProductionJudging) updateHellChargeGaugeForTest(time);
  }
  void updateHellChargeGaugeForTest(long long);
  void resetHellChargeGaugeTracking(long long);
  std::unordered_map<bms_parser::LongNote *, long long> hellChargeGaugeBalanceMicros;
  long long initialHellChargeGaugeUpdateMicros = 0;
  long long lastHellChargeGaugeUpdateMicros = 0;
  RhythmLaneInputController *laneInputController = nullptr;
  bool quickRetryPending = false;
  std::optional<quick_retry::Projection> realtimeQuickRetryProjection;
  std::int64_t quickRetryRemainingHellChargeTicks = 0;
  quick_retry::Projection currentQuickRetryProjection() const;
  quick_retry::Targets quickRetryTargets;
  pacemaker::Target activePacemakerTarget;
  bool quickRetryNewPattern = false;
  int reshuffles = 0;
  void playQuickRetryFeedback();
  void retryWithNewPattern() { ++reshuffles; }
  bool retryIfTargetsUnreachable();
  void updateQuickRetryHellCharge(const bms_parser::LongNote *, long long) {}
  bool finishIfGaugeFailed();
  void updateSkinGameplayGraph(long long) {}
  bool useProductionJudging = false;
  bool notesDisplayTimingSettingsDirty = false;
  long long latePoorTiming = 200'000;
  long long getJudgementTimeMicros(long long time) const { return time; }
  void applyTimelineBpm(const bms_parser::TimeLine *) {}
  void recordSkinGameplayGraphJudge(const bms_parser::Note *, const JudgeResult &, long long) {}
  void refreshRuntimePresentationConfiguration() {}
  void checkPassedTimelineFromProduction(long long);
  void processLegacyPendingReleases(long long);
  void detonateLandmine(bms_parser::LandmineNote *, long long, long long);
  std::function<void()> onTimelineAdvance;
  int backgroundTimelineTicks = 0;
  long long lastBackgroundTimelineTime = 0;
  void checkPassedTimeline(long long time) {
    if (useProductionJudging) { checkPassedTimelineFromProduction(time); return; }
    if (onTimelineAdvance) onTimelineAdvance();
    if (advancingGameplayInBackground) {
      ++backgroundTimelineTicks;
      lastBackgroundTimelineTime = time;
    }
    require(time < 2'000'000 || options.practiceSession != nullptr,
            "fixture timeline driver only covers the opening gap");
  }
  void publishPracticeGhost() {}
  bool isCoursePlayback() const { return options.courseSession != nullptr; }
  bool usesModernCourseContinuation() const { return false; }
  bool shouldRecordReplay() const { return true; }
  void cancelGameplaySkinPreparation() {}
  void finishPractice();
  void scheduleResultTransition(std::uint64_t) {
    require(state->isEnding, "transition must capture terminal state");
    if (!resultTransitionScheduled) {
      ++transitions;
      resultTransitionScheduled = true;
    }
  }
  std::uint64_t selectedSkinResultTransitionDelayMillis(long long) { return 0; }
  std::optional<NoteTimeRange> practiceNoteRange() const {
    if (!options.practiceSession) {
      return std::nullopt;
    }
    const auto &configuration = options.practiceSession->configuration();
    return NoteTimeRange{configuration.startMicros, configuration.endMicros};
  }
  PlayfieldJudgeEventClock judgeEventClock(long long time) {
    return makePlayfieldJudgeEventClock(time, 0);
  }
  void onJudgeFromProduction(const JudgeResult &, PlayfieldJudgeEventClock, bool,
                             const bms_parser::Note *, int = -1);
  void onJudge(const JudgeResult &judge, PlayfieldJudgeEventClock clock, bool record,
               const bms_parser::Note *note, int lane = -1) {
    if (useProductionJudging) {
      onJudgeFromProduction(judge, clock, record, note, lane);
    } else if (!state->isEnding) {
      state->commitJudge(judge);
    }
  }
  void appendReplayEvent(ReplayEventAction action, int lane,
                         const bms_parser::Note *note, long long songTime,
                         long long judgeTime, const JudgeResult &judge,
                         bool checkGaugeFailure = true, bool releaseByBackspin = false,
                         bool releaseByHolding = false);
  void reset() {
    if (useProductionResetBoundary) resetAttemptBoundaryForTest();
    ++resets;
    state = std::make_unique<RhythmState>(chart, false);
    state->isPlaying = true;
    context.jukebox.time = -offset;
    for (auto *measure : chart->Measures) {
      for (auto *timeline : measure->TimeLines) {
        for (auto *note : timeline->Notes) {
          if (note != nullptr) {
            note->Reset();
          }
        }
      }
    }
    recordedReplay = {};
    if (options.practiceSession) options.practiceSession->beginAttempt();
  }
};

SCENE_METHODS

struct ResultPersistenceOptions {
  result_persistence::SaveOutcome outcome;
};

RESULT_PERSIST_HELPERS

bool resumeDirectoryDecide(auto &, auto, std::shared_ptr<CoursePlaySession>, bool) {
  return false;
}

class ResultScene {
public:
  struct LocalSource {
    struct CourseOptions {
      std::shared_ptr<CoursePlaySession> session;
      bool savedResultBrowsing = false;
    } courseOptions;
    RhythmState resultState{nullptr, false};
    bool courseTransitionStarted = false;
    bool guidedAccessReminderSkipped = false;
    struct { std::nullptr_t returnScene = nullptr; } practiceOptions;
    ResultPersistenceOptions persistenceOptions;
    ScoreProvenance attemptProvenance = ScoreProvenance::Legacy();
    std::int64_t currentScoreDateUnixSeconds = 0;
  } local;
  struct {
    std::function<replay::CourseResultPersistenceOutcome(
        const replay::CapturedCourseReplayAttempt &)> persistModernCourse;
  } context;
  int summaries = 0;
  LocalSource *localSource() { return &local; }
  bool isCourseStageResult() const { return true; }
  bool isCourseFinalResult() const { return true; }
  long long recordCourseStageRestTime() { return 0; }
  void showCourseResult() { ++summaries; }
  void showSavedCourseStage() { require(false, "not browsing saved stages"); }
  void startCourseReplayStage(std::shared_ptr<CoursePlaySession>) {
    require(false, "not a course replay");
  }
  void continueCourse();
  bool persistModernCourseResult();
};

RESULT_CONTINUE_PREFIX
RESULT_PERSIST_METHOD

struct ApplicationContext {
  int resourceStarts = 0;
};

struct ReplayVideoExportOptions {
  bool includeResultScreen = false;
};

struct ReplayVideoExportResult {
  bool success = false;
  std::filesystem::path outputPath;
  std::string message;
};

class ReplayVideoExporter {
public:
  static ReplayVideoExportResult Export(
      ApplicationContext &, bms_parser::Chart *, const ReplayData &,
      const ReplayVideoExportOptions &);
};

using CourseMaterializedStages = std::vector<replay::CourseReplayMaterializedStage>;

EXPORT_PREFIXES

void testAbortExportAdmission(const ReplayData &replay) {
  GamePlayScene scene;
  ApplicationContext context;
  for (const bool resultScreen : {false, true}) {
    const auto outcome = ReplayVideoExporter::Export(
        context, scene.chart, replay, {.includeResultScreen = resultScreen});
    require(!outcome.success && outcome.message.find("unsupported") != std::string::npos &&
                context.resourceStarts == 0,
            "T2-R2: accepted abort export is explicitly unsupported before resource work");
  }
  CourseReplayData course;
  course.stages.resize(2);
  course.stages.back().replay = replay;
  const auto courseOutcome = exportCourseReplayImpl(context, course, nullptr, nullptr, {});
  require(!courseOutcome.success && context.resourceStarts == 0,
          "T2-R2: course export with an aborted stage stops before any stage resources");
  ReplayData ordinary;
  const auto ordinaryOutcome = ReplayVideoExporter::Export(context, scene.chart, ordinary, {});
  require(ordinaryOutcome.success && context.resourceStarts == 1,
          "T2-R2: ordinary export still reaches its existing resource boundary");
  course.stages.back().replay.abortedAtSongTimeMicros.reset();
  const auto ordinaryCourse = exportCourseReplayImpl(context, course, nullptr, nullptr, {});
  require(ordinaryCourse.success && context.resourceStarts == 2,
          "T2-R2: ordinary course export still reaches its existing resource boundary");
}

#include "gameplay_terminal_persistence_fixture.h"

void testPracticeMenuPauseClearsStartHold() {
  GamePlayScene scene;
  scene.practiceMenuActive = true;
  scene.state->isPlaying = false;
  FixturePauseView pause;
  scene.pauseLayout = &pause;
  scene.clock = 100;
  scene.consumePracticeMenuLaneInput(0, true);
  scene.showPauseMenu(false);
  scene.clock += 2'000'000;
  scene.update(0);
  require(!scene.practiceMenuStartRequested && !scene.lanePressed[0],
          "pausing setup clears held-key feedback and the pending start");
  scene.closePauseMenu();
  scene.update(0);
  require(scene.practiceMenuActive && scene.resets == 0,
          "closing setup pause cannot start a held section");
}

void testPracticeMenuKeepsFailedGaugeEditable() {
  GamePlayScene scene;
  scene.options.practiceSession = std::make_shared<practice::Session>(
      practice::Configuration{.endMicros = 10'000'000,
                              .gaugeType = GaugeType::Hard,
                              .startingGaugePercent = 0});
  scene.options.practiceSession->configureSkinMenu(
      {.lastTimelineMicros = 10'000'000, .keyMode = 7});
  scene.practiceMenuActive = true;
  scene.startPracticeAttemptFromMenu();
  require(scene.practiceMenuActive && scene.practiceMenuPreparations == 0 &&
              scene.practiceGaugeWarningUntilMicros > scene.clock &&
              !scene.options.practiceSession->hasActivatedSkinMenuAttempt() &&
              scene.options.practiceSession->configuration().startingGaugePercent == 0,
          "failed starting gauge stays editable without activating or rewriting the preset");
  scene.options.gaugeAutoShift = GaugeAutoShiftMode::Continue;
  scene.startPracticeAttemptFromMenu();
  require(!scene.practiceMenuActive && scene.practiceMenuPreparations == 1,
          "explicit Continue allows the same start gauge");
}

void testPracticeFirstKeyWaitsOnlyForStartSelectCooldown() {
  for (const auto kind : {replay::LogicalControlKind::Start,
                           replay::LogicalControlKind::Select}) {
    GamePlayScene scene;
    scene.options.practiceSession = std::make_shared<practice::Session>(
        practice::Configuration{.startMicros = 0, .endMicros = 10'000'000});
    scene.options.practiceSession->configureSkinMenu(
        {.lastTimelineMicros = 10'000'000, .keyMode = 7});
    scene.practiceMenuActive = true;
    scene.state->isPlaying = false;
    scene.startSelectControl.emplace(gameplay::StartSelectControl::Configuration{.keyMode = 7});
    scene.clock = 2'000'000;
    scene.practiceMenuStartBlockedUntilMicros = 5'000'000;
    scene.consumeStartSelectInput({.control = {.kind = kind}, .pressed = true,
                                   .timestampMicros = scene.clock});
    require(scene.practiceMenuStartBlockedUntilMicros == 5'000'000,
            "Start/Select does not shorten a longer skin loading deadline");
    scene.consumePracticeMenuLaneInput(0, true);
    scene.consumePracticeMenuLaneInput(0, false);
    scene.clock += 2'000'000;
    scene.update(0);
    require(scene.practiceMenuActive && scene.resets == 0,
            "holding Start or Select blocks first-key startup without queuing an old tap");
    scene.consumeStartSelectInput({.control = {.kind = kind}, .pressed = false,
                                   .timestampMicros = scene.clock});
    scene.consumePracticeMenuLaneInput(0, true);
    scene.clock += 999'999;
    scene.update(0);
    require(scene.practiceMenuActive, "first key respects the Start/Select release cooldown");
    scene.clock += 2;
    scene.update(0);
    require(!scene.practiceMenuActive && scene.resets == 1,
            "a held first key starts as soon as the control cooldown expires");
  }
}

void testRestartStartsPracticeMenuAttempt() {
  for (const int startMethod : {0, 1, 2}) {
    GamePlayScene scene;
    practice::Configuration configuration{
        .startMicros = 0, .endMicros = 10'000'000};
    scene.options.practiceSession = std::make_shared<practice::Session>(configuration);
    scene.options.practiceSession->configureSkinMenu(
        {.lastTimelineMicros = 10'000'000, .keyMode = 7});
    scene.practiceMenuActive = true;
    scene.state->isPlaying = false;
    scene.startSelectControl.emplace(gameplay::StartSelectControl::Configuration{.keyMode = 7});
    scene.consumeStartSelectInput({.control = {.kind = replay::LogicalControlKind::ScratchClockwise},
                                   .pressed = true, .analogScratch = true});
    require(scene.options.practiceSession->skinMenuState().cursorPosition == 0,
            "analog scratch direction alone does not duplicate a menu tick");
    scene.consumeStartSelectInput({.control = {.kind = replay::LogicalControlKind::ScratchClockwise},
                                   .analogScratchTicks = 6});
    scene.update(0);
    require(scene.options.practiceSession->skinMenuState().cursorPosition == 2,
            "spin scratch advances the menu at the configured coarse tick threshold");
    scene.clock = 100;
    scene.consumePracticeMenuLaneInput(7, true);
    require(!scene.practiceMenuStartRequested,
            "scratch navigation never starts a practice attempt");
    scene.consumePracticeMenuLaneInput(7, false);
    scene.consumePracticeMenuLaneInput(1, true);
    require(scene.lanePressed[1] && scene.state->stagePassedNotes == 0 &&
                scene.options.practiceSession->skinMenuState().horizontalInputMode,
            "practice setup publishes held keys and menu modifiers without judging notes");
    scene.consumePracticeMenuLaneInput(1, false);
    require(!scene.lanePressed[1] &&
                !scene.options.practiceSession->skinMenuState().horizontalInputMode,
            "practice setup releases held key feedback and menu modifiers");
    if (startMethod == 0) {
      scene.restartCurrentPattern();
    } else {
      scene.clock = 1'000'000;
      if (startMethod == 1) {
        scene.consumePracticeMenuLaneInput(
            scene.chart->Meta.GetKeyLaneIndices().front(), true);
        scene.consumePracticeMenuLaneInput(
            scene.chart->Meta.GetKeyLaneIndices().front(), false);
      } else {
        scene.practiceMenuTouchInput = std::make_unique<gameplay::PracticeMenuTouchInput>(
            gameplay::RealtimeTouchInputSink{
                .context = &scene,
                .emit = [](void *context, const gameplay::RealtimeGameplayInput &input) {
                  static_cast<GamePlayScene *>(context)->consumePracticeMenuLaneInput(
                      input.lane, input.type == gameplay::RealtimeGameplayInputType::Press);
                  return true;
                }}, gameplay::RealtimeTouchPresentationSink{});
        gameplay::RealtimeTouchLayout layout;
        layout.revision = 1;
        layout.keyMode = 7;
        layout.laneRegions.push_back({.bottomLeft = {0, 1}, .bottomRight = {1, 1},
                                      .topLeft = {0, 0}, .topRight = {1, 0}, .lane = 0});
        scene.practiceMenuTouchInput->publish(layout,
            {.layoutRevision = 1,
             .uiTransform = {.renderWidth = 100, .renderHeight = 100,
                             .uiScaleX = 1, .uiScaleY = 1,
                             .uiWidth = 100, .uiHeight = 100}}, scene.clock);
        scene.practiceMenuTouchInput->consume(1, gameplay::RealtimeTouchPhase::Down,
                                              0.5F, 0.5F, scene.clock);
        scene.practiceMenuTouchInput->consume(1, gameplay::RealtimeTouchPhase::Up,
                                              0.5F, 0.5F, scene.clock + 1);
      }
      scene.clock += 2;
      scene.update(0.0F);
    }
    require(!scene.practiceMenuTouchInput, "attempt retires the setup touch router");
    require(!scene.practiceMenuActive && !scene.practiceMenuStartRequested,
            "starting practice must leave the menu before gameplay updates");
    require(scene.resets == 1 && scene.practiceMenuPreparations == 1 &&
                scene.options.practiceSession->hasActivatedSkinMenuAttempt(),
            "restart and quick first-key taps use the same prepared practice attempt");
    scene.update(0.0F);
    require(!scene.state->isEnding && scene.transitions == 0,
            "the started practice attempt remains in gameplay");
    scene.useProductionJudging = true;
    scene.context.jukebox.time = 2'500'000;
    scene.update(0.0F);
    require(scene.state->judgeCount[Poor] == 1 &&
                scene.state->stagePassedNotes == 1 && !scene.state->isEnding,
            "the started practice attempt advances real timeline judgements");
  }
}

void testPausePenaltyAndFreshAttemptBoundary() {
  for (const auto ruleset : {GameplayRuleset::LR2, GameplayRuleset::Beatoraja}) {
    GamePlayScene scene;
    FixturePauseView warning;
    scene.pausePenaltyText = &warning;
    scene.options.ruleset = ruleset;
    scene.options.gaugeType = GaugeType::Hard;
    const auto *selectedAssist = ruleset == GameplayRuleset::LR2
                                    ? assist_options::kBpmGuide
                                    : assist_options::kOff;
    scene.options.assistOption = selectedAssist;
    scene.chart->Meta.MinBpm = scene.chart->Meta.MaxBpm = 120;
    scene.rulesetPolicyBuild = buildGameplayRulesetPolicyAtPlayStart(
        scene.options, *scene.chart, AppSettings::NotePriorityMode::Lowest);
    require(scene.rulesetPolicyBuild.built(), "pause fixture has a canonical policy");
    scene.attemptProvenance = captureScoreProvenanceAtPlayStart(
        scene.options, scene.chart->Meta, *scene.rulesetPolicyBuild.policy);
    scene.state->configureGauge(GaugeType::Hard, GaugeAutoShiftMode::None);
    require(scene.attemptProvenance.eligibility == ScoreEligibility::Verified,
            "unpaused manual attempt starts verified");
    scene.context.jukebox.time = 2'500'000;
    scene.showPauseMenu(true);
    require(scene.controlSettingsFlushes == 1, "pausing flushes pending control settings");
    require(scene.context.jukebox.paused &&
                scene.attemptProvenance.assistOption == assist_options::kAssisted &&
                scene.attemptProvenance.eligibility == ScoreEligibility::Modified &&
                scene.recordedReplay.provenance == scene.attemptProvenance &&
                scene.analyticsReplay.provenance == scene.attemptProvenance &&
                scene.recordedReplay.assistOption == assist_options::kAssisted &&
                scene.analyticsReplay.assistOption == assist_options::kAssisted &&
                scene.options.assistOption == selectedAssist &&
                scene.state->getClearType() == ClearType::LightAssistedEasyClear,
            "actual pause marks the attempt and its replay assisted and unranked");
    require(warning.getVisible(), "assisted pause shows the warning");
    scene.realtimeGameplaySession = std::make_unique<FixtureRealtimeSession>();
    auto &session = *scene.realtimeGameplaySession;
    session.worker = std::make_unique<FixtureWorker>();
    session.worker->snapshot.generation = 1;
    session.worker->snapshot.gaugeState = scene.state->gaugeSnapshot();
    scene.syncRealtimeGameplaySnapshotFromWorker();
    require(scene.state->getClearType() == ClearType::LightAssistedEasyClear,
            "worker snapshot synchronization cannot erase the pause lamp cap");
    scene.realtimeGameplaySession.reset();
    int pacingRequests = 0;
    scene.context.requestImprovedFramePacing = [&] { ++pacingRequests; };
    scene.closePauseMenu();
    require(pacingRequests == 1, "explicit Resume requests frame pacing recovery");
    require(!scene.context.jukebox.paused &&
                scene.attemptProvenance.assistOption == assist_options::kAssisted &&
                scene.state->lightAssistClearMark,
            "resume retains the pause penalty");
    scene.state->stagePassedNotes = scene.chart->Meta.TotalNotes;
    scene.showPauseMenu(true);
    require(scene.attemptProvenance.assistOption == assist_options::kAssisted &&
                warning.getVisible(),
            "a safe later pause retains the earlier penalty and warning");
    scene.closePauseMenu();
    scene.useProductionResetBoundary = true;
    scene.restartCurrentPattern();
    require(pacingRequests == 3, "Retry Same requests frame pacing recovery after both resumes");
    require(scene.resets == 1 &&
                scene.attemptProvenance.assistOption == assist_options::kOff &&
                scene.attemptProvenance.eligibility == ScoreEligibility::Verified &&
                !scene.state->lightAssistClearMark,
            "Retry Same and Retry without randomization reset the penalty at the real attempt boundary");
    scene.context.jukebox.time = 0;
    scene.showPauseMenu(true);
    require(!warning.getVisible() && warning.display == YGDisplayNone,
            "safe pause after retry hides the previous attempt's warning");
    scene.closePauseMenu();
    scene.context.jukebox.time = 2'500'000;
    scene.showPauseMenu(true);
    require(scene.attemptProvenance.assistOption == assist_options::kAssisted &&
                warning.getVisible() && warning.display == YGDisplayFlex,
            "a fresh attempt can acquire its own pause penalty and warning");
  }
  for (const auto *assist : {assist_options::kDrag, assist_options::kBpmGuide,
                             assist_options::kDragBpmGuide}) {
    GamePlayScene scene;
    scene.options.assistOption = assist;
    scene.chart->Meta.MinBpm = 120;
    scene.chart->Meta.MaxBpm = 180;
    scene.rulesetPolicyBuild = buildGameplayRulesetPolicyAtPlayStart(
        scene.options, *scene.chart, AppSettings::NotePriorityMode::Lowest);
    scene.attemptProvenance = captureScoreProvenanceAtPlayStart(
        scene.options, scene.chart->Meta, *scene.rulesetPolicyBuild.policy);
    scene.context.jukebox.time = 2'500'000;
    scene.showPauseMenu(true);
    require(scene.attemptProvenance.assistOption == assist &&
                scene.recordedReplay.assistOption == assist &&
                scene.options.assistOption == assist,
            "pause retains the effective assist option already in use");
  }
  for (const bool replay : {false, true}) {
    GamePlayScene scene;
    if (replay) scene.options.replayData = std::make_shared<ReplayData>();
    else scene.options.courseSession = std::make_shared<CoursePlaySession>();
    const auto before = scene.attemptProvenance;
    scene.togglePauseMenuFromInput();
    require(scene.attemptProvenance == before && !scene.state->lightAssistClearMark,
            "course menus and pausing Watch never penalize a recorded attempt");
    require(scene.context.jukebox.paused == replay,
            "course menu leaves the song running while Watch remains pausable");
  }
}

void testPauseAfterEarlyJudgmentDisqualifiesIr() {
  for (const bool realtime : {false, true}) {
    for (const int handled : {0, 1, 2}) {
      GamePlayScene scene;
      scene.options.ruleset = GameplayRuleset::LR2;
      scene.options.autoKeySound = true;
      scene.rulesetPolicyBuild = buildGameplayRulesetPolicyAtPlayStart(
          scene.options, *scene.chart, AppSettings::NotePriorityMode::Combo);
      require(scene.rulesetPolicyBuild.built(), "early-pause fixture has a canonical policy");
      scene.attemptProvenance = captureScoreProvenanceAtPlayStart(
          scene.options, scene.chart->Meta, *scene.rulesetPolicyBuild.policy);
      const auto irEligible = [&] {
        return ir::tachi::isReplayEligibleForBokutachi(
            "11111111-1111-4111-8111-111111111111", true,
            scene.chart->Meta, scene.attemptProvenance);
      };
      require(irEligible(), "ordinary manual attempt starts IR eligible");
      auto &timelines = scene.chart->Measures.front()->TimeLines;
      timelines.back()->Timing = 2'000'000;
      scene.context.jukebox.time = 1'990'000;
      for (int i = 0; i < handled; ++i) {
        const auto result = scene.pressNote(timelines[i]->Notes[0],
                                           1'990'000, nullptr, 1'990'000, false);
        require(result.isNotePlayed(), "first chord can be judged before nominal note time");
      }
      require(scene.state->stagePassedNotes == handled,
              "early judgments advance the actual handled-note count");
      if (realtime) {
        scene.realtimeGameplaySession = std::make_unique<FixtureRealtimeSession>();
        auto &session = *scene.realtimeGameplaySession;
        session.worker = std::make_unique<FixtureWorker>();
        session.worker->snapshot.attempt.stagePassedNotes = handled;
        session.notes = buildRealtimeGameplayNoteLookup(*scene.chart);
        session.worker->snapshot.noteStates.resize(session.notes.size());
        // Deliberately disagree with the authoritative count in both directions.
        scene.state->stagePassedNotes = handled == 0 ? 1 : 0;
      }
      scene.showPauseMenu(true);
      const bool penalized = handled == 1;
      require(scene.state->lightAssistClearMark == penalized,
              "early judgment ends lead-in exemption while completed play stays exempt");
      require(irEligible() == !penalized,
              "pausing after an early judgment disqualifies the attempt from IR");
      if (penalized) {
        require(scene.attemptProvenance.eligibility == ScoreEligibility::Modified &&
                    scene.recordedReplay.provenance == scene.attemptProvenance &&
                    scene.analyticsReplay.provenance == scene.attemptProvenance,
                "early pause propagates modified provenance to both replay captures");
      }
    }
  }
}

void testPauseOnlyPenalizesUnfinishedNotePlay() {
  for (const auto offset : {-100'000LL, 0LL, 100'000LL}) {
    for (const auto &[time, handled, penalized] :
         {std::tuple{1'999'999LL, 0, false},
          std::tuple{2'000'000LL, 0, true},
          std::tuple{2'500'000LL, 1, true},
          std::tuple{3'050'000LL, 1, true},
          std::tuple{2'950'000LL, 2, false},
          std::tuple{3'500'000LL, 2, false}}) {
      for (const bool realtime : {false, true}) {
        GamePlayScene scene;
        FixturePauseView warning;
        scene.pausePenaltyText = &warning;
        auto *leadIn = new bms_parser::TimeLine(8, false);
        leadIn->Timing = 0;
        leadIn->AddBackgroundNote(new bms_parser::Note(1));
        leadIn->SetInvisibleNote(1, new bms_parser::Note(1));
        auto &timelines = scene.chart->Measures.front()->TimeLines;
        timelines.insert(timelines.begin(), leadIn);
        scene.offset = offset;
        scene.context.jukebox.time = time - offset;
        if (!realtime) {
          for (int i = 0; i < handled; ++i) {
            scene.state->commitJudge(JudgeResult(i == 0 ? PGreat : Poor, 0));
          }
        }
        if (realtime) {
          scene.realtimeGameplaySession = std::make_unique<FixtureRealtimeSession>();
          auto &session = *scene.realtimeGameplaySession;
          session.worker = std::make_unique<FixtureWorker>();
          session.worker->snapshot.generation = 1;
          session.worker->snapshot.attempt.stagePassedNotes = handled;
        }
        const auto before = scene.attemptProvenance;
        scene.showPauseMenu(true);
        require(scene.context.jukebox.paused, "pause remains available outside note play");
        require(scene.state->lightAssistClearMark == penalized,
                "pause penalty starts at the first note and ends only when all notes are handled");
        require(warning.getVisible() == penalized &&
                    warning.display == (penalized ? YGDisplayFlex : YGDisplayNone),
                "safe unassisted pauses hide the penalty warning");
        if (!penalized) {
          require(scene.attemptProvenance == before,
                  "safe pauses preserve eligibility and assist metadata");
        }
      }
    }
  }
  GamePlayScene empty;
  empty.chart->Meta.TotalNotes = 0;
  empty.context.jukebox.time = 2'500'000;
  empty.showPauseMenu(true);
  require(!empty.state->lightAssistClearMark, "empty charts never incur pause penalties");
}

void testPausePenaltyIncludesRemainingMinesAndLongNoteGaugeEffects() {
  // All scored notes can be resolved while a trailing mine can still damage
  // the gauge. The worker's latest note flags override stale presentation.
  for (const bool realtime : {false, true}) {
    for (const bool resolved : {false, true}) {
      GamePlayScene scene;
      auto *timeline = new bms_parser::TimeLine(8, false);
      timeline->Timing = 4'000'000;
      auto *mine = new bms_parser::LandmineNote(20);
      timeline->SetLandmineNote(1, mine);
      scene.chart->Measures.front()->TimeLines.push_back(timeline);
      scene.chart->Meta.TotalLandmineNotes = 1;
      scene.context.jukebox.time = resolved ? 4'100'000 : 3'500'000;
      for (int i = 0; i < 2; ++i) scene.state->commitJudge(JudgeResult(PGreat, 0));
      mine->IsDead = resolved;
      if (realtime) {
        scene.realtimeGameplaySession = std::make_unique<FixtureRealtimeSession>();
        auto &session = *scene.realtimeGameplaySession;
        session.worker = std::make_unique<FixtureWorker>();
        session.notes = buildRealtimeGameplayNoteLookup(*scene.chart);
        session.worker->snapshot.noteStates.resize(session.notes.size());
        session.worker->snapshot.attempt.stagePassedNotes = 2;
        session.worker->snapshot.noteStates.back().dead = resolved;
        mine->IsDead = !resolved;
      }
      scene.showPauseMenu(true);
      require(scene.state->lightAssistClearMark == !resolved,
              "trailing mine keeps pause assisted until authoritative mine resolution");
    }
  }
  for (const long long time : {999'999LL, 1'000'000LL}) {
    GamePlayScene scene;
    auto *timeline = new bms_parser::TimeLine(8, false);
    timeline->Timing = 1'000'000;
    timeline->SetLandmineNote(1, new bms_parser::LandmineNote(20));
    scene.chart->Measures.front()->TimeLines.insert(
        scene.chart->Measures.front()->TimeLines.begin(), timeline);
    scene.context.jukebox.time = time;
    scene.showPauseMenu(true);
    require(scene.state->lightAssistClearMark == (time == 1'000'000),
            "lead-in exemption ends at a leading mine's score-affecting timing");
  }
  for (const auto type : {bms_parser::LongNoteType::LongNote,
                         bms_parser::LongNoteType::ChargeNote,
                         bms_parser::LongNoteType::HellChargeNote}) {
    for (const bool realtime : {false, true}) {
      for (const long long time : {2'800'000LL, 3'000'000LL}) {
        GamePlayScene scene;
        auto &timelines = scene.chart->Measures.front()->TimeLines;
        for (auto *timeline : timelines) {
          delete timeline->Notes[0];
          timeline->Notes[0] = nullptr;
        }
        auto *head = new bms_parser::LongNote(1, type);
        auto *tail = new bms_parser::LongNote(1, type);
        head->Tail = tail;
        tail->Head = head;
        timelines[0]->SetNote(1, head);
        timelines[1]->SetNote(1, tail);
        scene.chart->Meta.TotalNotes = type == bms_parser::LongNoteType::LongNote ? 1 : 2;
        scene.context.jukebox.time = time;
        for (int i = 0; i < scene.chart->Meta.TotalNotes; ++i) {
          scene.state->commitJudge(JudgeResult(PGreat, 0));
        }
        head->IsPlayed = true;
        head->PlayedTime = 2'000'000;
        tail->IsPlayed = true;
        tail->IsDead = true;
        tail->PlayedTime = 2'750'000;
        if (realtime) {
          scene.realtimeGameplaySession = std::make_unique<FixtureRealtimeSession>();
          auto &session = *scene.realtimeGameplaySession;
          session.worker = std::make_unique<FixtureWorker>();
          session.notes = buildRealtimeGameplayNoteLookup(*scene.chart);
          session.worker->snapshot.attempt.stagePassedNotes = scene.chart->Meta.TotalNotes;
          session.worker->snapshot.noteStates = {
              {.played = true, .playedTimeMicros = 2'000'000},
              {.played = true, .dead = true, .playedTimeMicros = 2'750'000}};
          // The UI copy has already lost the early-release timing.
          tail->PlayedTime = 3'000'000;
        }
        scene.showPauseMenu(true);
        const bool hasGaugeInterval =
            type == bms_parser::LongNoteType::HellChargeNote && time < 3'000'000;
        require(scene.state->lightAssistClearMark == hasGaugeInterval,
                "early-resolved HCN tail keeps pause assisted only through its remaining gauge interval");
      }
    }
  }
}

void testPractice(bool loop, bool chartTerminal, long long offset) {
  GamePlayScene scene;
  scene.offset = offset;
  practice::Configuration configuration;
  configuration.startMicros = 0;
  configuration.endMicros = 4'000'000;
  configuration.loop = loop;
  scene.options.practiceSession = std::make_shared<practice::Session>(configuration);
  scene.options.practiceSession->beginAttempt();
  for (const long long time : {0LL, 100'000LL, 500'000LL, 1'000'000LL}) {
    scene.context.jukebox.time = time - offset;
    scene.update(0.016F);
    require(scene.options.practiceSession->completedAttempts().empty(),
            "COR01: in-range unfinished legacy update must not complete practice");
    require(scene.state->judgeCount[Poor] == 0 && scene.transitions == 0 &&
                scene.resets == 0 && !scene.state->isEnding,
            "COR01: in-range updates must not finalize pending notes");
  }
  if (chartTerminal) {
    scene.state->passedMeasureCount = scene.chart->Measures.size();
  } else {
    scene.context.jukebox.time = 4'000'000 - offset;
  }
  scene.update(0.016F);
  const auto &attempts = scene.options.practiceSession->completedAttempts();
  require(attempts.size() == 1 && attempts.front().events.size() == 2,
          "COR01: legitimate boundary completes once and finalizes two notes");
  require(scene.transitions == (loop ? 0 : 1) && scene.resets == (loop ? 1 : 0),
          "COR01: boundary preserves loop versus result routing");
  scene.update(0.016F);
  require(attempts.size() == 1 && scene.transitions == (loop ? 0 : 1) &&
              scene.resets == (loop ? 1 : 0),
          "COR01: repeated terminal update cannot duplicate completion");
}

void testQueuedAbortLifetime() {
  for (const auto kind : {replay::LogicalControlKind::Lane,
                          replay::LogicalControlKind::ScratchClockwise}) {
    GamePlayScene scene;
    scene.realtimeGameplaySession = std::make_unique<FixtureRealtimeSession>();
    scene.startSelectControl.emplace(gameplay::StartSelectControl::Configuration{});
    auto &queue = scene.realtimeGameplaySession->startSelectInputs;
    require(queue.tryPush({.control = {.kind = replay::LogicalControlKind::Start},
                           .pressed = true, .timestampMicros = 10'000'000}), "queue Start");
    require(queue.tryPush({.control = {.kind = replay::LogicalControlKind::Select},
                           .pressed = true, .timestampMicros = 10'000'100}), "queue Select");
    require(queue.tryPush({.control = {.kind = kind, .player = 1, .lane = 0},
                           .pressed = true, .timestampMicros = 11'000'101}),
            "queue lane/scratch after exit hold duration");
    scene.clock = 11'000'102;
    scene.update(0.016F);
    require(scene.realtimeGameplaySession == nullptr && scene.state->isEnding &&
                scene.transitions == 1,
            "GAME01: drain destroys authority and transitions exactly once");
    scene.update(0.016F);
    require(scene.transitions == 1, "GAME01: no duplicate terminal transition");
  }
}

void testAbortOutcome() {
  for (const auto gauge : {GaugeType::Hard, GaugeType::ExHard, GaugeType::Hazard,
                           GaugeType::Normal}) {
    for (const auto shift : {GaugeAutoShiftMode::None, GaugeAutoShiftMode::BestClear,
                             GaugeAutoShiftMode::SelectToUnder,
                             GaugeAutoShiftMode::SurvivalToGroove,
                             GaugeAutoShiftMode::Continue}) {
      for (const bool midway : {false, true}) {
        for (const bool realtime : {false, true}) {
          GamePlayScene scene;
          scene.state->configureGauge(gauge, shift);
          scene.options.gaugeType = gauge;
          scene.options.gaugeAutoShift = shift;
          configureAbortCapture(scene);
          if (midway) {
            auto *note = scene.chart->Measures.front()->TimeLines.front()->Notes[0];
            note->Play(2'000'000);
            scene.state->commitJudge(JudgeResult(PGreat, 0));
            recordAcceptedHit(scene);
          }
          scene.context.jukebox.time = midway ? 2'100'000 : 1'000'000;
          if (realtime) {
            scene.realtimeGameplaySession = std::make_unique<FixtureRealtimeSession>();
            scene.stoppedSnapshot = std::make_unique<RhythmState>(*scene.state);
          }
          scene.startSelectControl.emplace(gameplay::StartSelectControl::Configuration{});
          scene.consumeStartSelectInput({.control = {.kind = replay::LogicalControlKind::Start},
                                          .pressed = true, .timestampMicros = 10'000'000});
          scene.consumeStartSelectInput({.control = {.kind = replay::LogicalControlKind::Select},
                                          .pressed = true, .timestampMicros = 10'000'100});
          scene.applyStartSelectControlActions(scene.startSelectControl->tick(11'000'101));
          require(scene.state->getClearTypeRank() == kClearTypeFailedRank &&
                      scene.state->currentGauge == 0.0F,
                  "COR02: Start+Select must fail every gauge after final snapshot transfer");
          require(scene.state->judgeCount[PGreat] == (midway ? 1 : 0) &&
                      scene.state->judgeCount[Poor] == (midway ? 1 : 2) &&
                      scene.state->stagePassedNotes == 2 && scene.state->combo == 0,
                  "COR02: abort accounts remaining notes exactly once");
          require(scene.recordedReplay.clearType == kClearTypeFailedRank &&
                      scene.recordedReplay.finalGauge == 0.0F && scene.transitions == 1,
                  "COR02: replay and result transition retain failure");
          scene.abortPlayFromStartSelectControl();
          scene.finishReplayRecording();
          require(scene.state->judgeCount[Poor] == (midway ? 1 : 2) &&
                      scene.transitions == 1 && scene.recordedReplay.clearType == kClearTypeFailedRank,
                  "COR02: repeated terminal capture must not change the outcome");
          if (!realtime) {
            testDurableAbort(scene, midway);
          }
        }
      }
    }
  }
}

void testSignedAbortCaptureAndWatch() {
  for (const auto abortTime : {-30'000'000LL, -1'000'000LL, -1LL, 1'000'000LL}) {
    GamePlayScene scene;
    configureAbortCapture(scene);
    scene.context.jukebox.time = abortTime;
    scene.abortPlayFromStartSelectControl();
    require(scene.recordedReplay.abortedAtSongTimeMicros == abortTime,
            "live abort records the exact authoritative song time");
    scene.context.jukebox.time = 7'000'000;
    const auto capture = scene.completeModernReplayCapture();
    require(capture.timeBounds.completionSongTimeMicros == abortTime &&
                capture.timeBounds.aborted == true && capture.acceptedInput,
            "completed capture retains recorded abort rather than rereading or clamping the clock");
    std::string diagnostic;
    const auto result = result_persistence::captureModernChartResult(
        "123e4567-e89b-42d3-a456-426614174000", scene.chart->Meta, *scene.state,
        scene.attemptProvenance, 0, 1'700'000'000'000, diagnostic);
    require(result.has_value(), diagnostic);
    const auto attempt = replay::captureChartReplayPersistenceAttempt(
        {.result = *result,
         .setupFacts = {.chart = {.md5 = scene.chart->Meta.MD5,
                                  .sha256 = scene.chart->Meta.SHA256, .keyMode = 7},
                        .longNoteMode = 1},
         .acceptedInput = capture.acceptedInput,
         .touchSamples = capture.touchSamples,
         .laneCoverEvents = capture.laneCoverEvents,
         .timeBounds = capture.timeBounds}, diagnostic);
    require(attempt && attempt->replay, diagnostic);
    replay::BeatorajaReplayCodec codec;
    const auto bytes = codec.encodeChart(*attempt->replay, 0, diagnostic);
    require(bytes.has_value(), diagnostic);
    const auto decoded = codec.decode(*bytes, {.stageKeyModes = {7}});
    require(decoded.chart && decoded.chart->timeBounds == capture.timeBounds,
            "codec roundtrip retains authoritative signed abort");
    auto chart = freshAbortChart();
    const auto materialized = replay::ReplayPlaybackMaterializer::materializeForConsumers(
        *decoded.chart, *result, *chart, 128);
    require(materialized.matched() && materialized.playable(), materialized.diagnostic);
    require(materialized.replayData->abortedAtSongTimeMicros == abortTime,
            "consumer materialization retains authoritative signed abort");
    GamePlayScene watch;
    watch.options.replayData = materialized.replayData;
    watch.buildReplayNoteLookup();
    watch.processReplayEvents(abortTime - 1);
    require(!watch.state->isEnding && watch.transitions == 0,
            "Watch does not abort before the recorded timestamp");
    watch.processReplayEvents(abortTime);
    require(watch.state->isEnding && watch.transitions == 1 &&
                watch.state->judgeCount[Poor] == 2 &&
                watch.recordedReplay.abortedAtSongTimeMicros == abortTime,
            "Watch aborts at the signed timestamp and accounts remaining notes once");
  }
}

void testAbortCaptureRejectsLateEvidence() {
  for (const auto abortTime : {-1'000'000LL, 1'000'000LL}) {
    for (const int stream : {0, 1, 2}) {
      GamePlayScene scene;
      configureAbortCapture(scene);
      scene.context.jukebox.time = abortTime;
      scene.abortPlayFromStartSelectControl();
      std::string diagnostic;
      if (stream == 0) {
        require(scene.modernReplayInputRecorder->recordSongTime(abortTime + 1,
                    {.kind = replay::LogicalControlKind::Lane, .player = 1, .lane = 0},
                    true, diagnostic), diagnostic);
      } else if (stream == 1) {
        scene.recordedReplay.touchSamples.push_back({.action = ReplayTouchAction::Down,
            .fingerId = 1, .songTimeMicros = abortTime + 1, .x = 0.5F, .y = 0.5F});
      } else {
        scene.recordedReplay.laneCoverEvents.push_back({.songTimeMicros = abortTime + 1,
            .noteStartPositionPercent = 20});
      }
      const auto capture = scene.completeModernReplayCapture();
      require(capture.timeBounds.completionSongTimeMicros == abortTime,
              "late live evidence never moves the recorded abort boundary");
      if (stream == 0) {
        require(!capture.acceptedInput && !scene.modernReplayCaptureDiagnostic.empty(),
                "raw input after abort makes capture unavailable");
      } else {
        replay::ReplayPlaybackData playback;
        playback.setup.chart = {.md5 = scene.chart->Meta.MD5,
            .sha256 = scene.chart->Meta.SHA256, .keyMode = 7};
        playback.setup.longNoteMode = 1;
        playback.touchSamples = capture.touchSamples;
        playback.laneCoverEvents = capture.laneCoverEvents;
        const auto validation = replay::validateReplayPlayback(playback,
            replay::ReplaySetupSource::LocalCapture, capture.timeBounds);
        require(validation.issue == (stream == 1 ? replay::ReplayPlaybackIssue::TouchTime
                                                : replay::ReplayPlaybackIssue::LaneCoverTime),
                "late live auxiliary evidence fails canonical playback validation");
      }
    }
  }
}

void testAuthoredCourseStageLiveCarry() {
  for (const int authoredMode : {2, 3}) {
    for (const std::size_t affectedStage : {std::size_t{0}, std::size_t{1}}) {
      for (const int replayFailure : {0, 1, 2}) {
        auto session = std::make_shared<CoursePlaySession>();
        session->entries.resize(3);
        session->longNoteMode = 1;
        for (std::size_t stageIndex = 0; stageIndex <= affectedStage; ++stageIndex) {
          GamePlayScene scene;
          scene.options.courseSession = session;
          scene.options.longNoteMode = 1;
          scene.options.gaugeType = GaugeType::Hard;
          scene.chart->Meta.LnMode = stageIndex == affectedStage ? authoredMode : 1;
          scene.state->configureGauge(GaugeType::Hard, GaugeAutoShiftMode::None);
          scene.courseStageInitialGauge = scene.state->gaugeSnapshot();
          session->currentIndex = stageIndex;
          session->entries[stageIndex].meta = scene.chart->Meta;
          configureAbortCapture(scene);
          scene.state->commitJudge(JudgeResult(PGreat, 0));
          scene.state->commitJudge(JudgeResult(PGreat, 0));
          auto liveGauge = scene.state->gaugeSnapshot();
          liveGauge.currentGauge = stageIndex == affectedStage ? 60.0F : 74.0F;
          scene.state->restoreGaugeState(liveGauge);
          auto capture = scene.completeModernReplayCapture();
          if (stageIndex == affectedStage && replayFailure == 1) {
            capture.acceptedInput.reset();
          }
          if (stageIndex == affectedStage && replayFailure == 2) {
            scene.recordedReplay.laneCoverEvents.push_back(
                {.noteStartPositionPercent = 101});
          }
          const auto completedGauge = scene.state->gaugeSnapshot();
          scene.recordModernCourseStage(capture);
          if (!session->modernCourseContinuation) {
            std::cerr << "authoredMode=" << authoredMode << " stage=" << stageIndex
                      << " replayFailure=" << replayFailure << " diagnostic="
                      << session->modernCourseDiagnostic << '\n';
          }
          require(session->modernCourseStageResults.size() == stageIndex + 1,
                  "COR03 actual scene captures contiguous authored-mode stage results");
          require(session->courseCarriedGauge() &&
                      session->courseCarriedGauge()->currentGauge == completedGauge.currentGauge &&
                      session->courseCarriedGauge()->gaugeValues == completedGauge.gaugeValues &&
                      session->courseCarriedGauge()->gaugeSurvivalFailed == completedGauge.gaugeSurvivalFailed &&
                      session->courseCarriedCombo() == 2,
                  "COR03 actual scene preserves exact live carry despite authored mode or replay failure");
          require(session->modernCourseContinuation &&
                      session->modernCourseContinuation->nextStageIndex == stageIndex + 1,
                  "COR03 replay availability cannot break valid live continuation");
          require(session->modernCourseReplayStages.back().playback.has_value() ==
                      (stageIndex != affectedStage || replayFailure == 0),
                  "COR03 failed replay capture is not retained as valid playback");
        }
      }
    }
  }
}

void testCourseResultKeyMode() {
  CoursePlaySession session;
  session.entries.resize(3);
  for (const int mode : {5, 7, 9, 10, 14, 24, 48}) {
    for (auto &entry : session.entries) entry.meta.KeyMode = mode;
    for (const std::size_t index : {0U, 2U, 3U}) {
      session.currentIndex = index;
      const auto meta = courseResultMetaForSession(session);
      require(meta.KeyMode == mode, "course result retains the common chart keymode");
      require(meta.IsDP == (mode == 10 || mode == 14 || mode == 48),
              "course result retains common double-play mode");
    }
  }
  session.entries.front().meta.KeyMode = 7;
  require(gameplay::keyModeLabel(courseResultMetaForSession(session).KeyMode).empty(),
          "mixed course omits keymode, including unplayed entries");
  session.entries.clear();
  require(gameplay::keyModeLabel(courseResultMetaForSession(session).KeyMode).empty(),
          "empty course does not invent a keymode");
}

void testCourseResultKeepsLastChartMetadata() {
  CoursePlaySession session;
  session.courseName = "Metadata course";
  session.entries.resize(2);
  auto &last = session.entries.back().meta;
  last.Bpm = 180;
  last.MinBpm = 150;
  last.MaxBpm = 210;
  last.Difficulty = 4;
  last.TotalNotes = 100;
  last.PlayLength = 2'000'000;
  session.entries.front().meta.TotalNotes = 200;
  session.entries.front().meta.PlayLength = 3'000'000;
  RhythmState state(nullptr, false);
  session.completedResults.emplace_back(session.entries.front().meta, state);
  session.completedResults.emplace_back(last, state);
  for (const std::size_t index : {1U, 2U}) {
    session.currentIndex = index;
    const auto meta = courseResultMetaForSession(session);
    require(meta.Bpm == 180 && meta.MinBpm == 150 && meta.MaxBpm == 210 &&
                meta.Difficulty == 4,
            "course-result skins retain last-chart BPM and difficulty");
    require(meta.Title == "Metadata course" && meta.TotalNotes == 300 &&
                meta.PlayLength == 5'000'000 && meta.PlayLevel == 2,
            "last-chart metadata preserves aggregate course identity and totals");
  }
}

void testCourseAbort() {
  for (const bool modern : {false, true}) {
    for (const bool midway : {false, true}) {
      GamePlayScene scene;
      scene.options.courseSession = std::make_shared<CoursePlaySession>();
      auto &session = *scene.options.courseSession;
      session.entries.resize(2);
      for (auto &entry : session.entries) entry.meta = scene.chart->Meta;
      scene.options.gaugeType = GaugeType::Hard;
      scene.state->configureGauge(GaugeType::Hard, GaugeAutoShiftMode::None);
      configureAbortCapture(scene);
      scene.courseStageInitialGauge = scene.state->gaugeSnapshot();
      session.carriedGauge = scene.state->gaugeSnapshot();
      if (modern) {
        const auto started = replay::startCourseContinuation(
            {.totalStages = 2, .initialGauge = *scene.courseStageInitialGauge,
             .constraints = {.longNoteMode = 1}});
        require(started.ready(), "modern course continuation begins");
        session.adoptModernCourseContinuation(*started.state);
      }
      if (midway) {
        scene.chart->Measures.front()->TimeLines.front()->Notes[0]->Play(2'000'000);
        scene.state->commitJudge(JudgeResult(PGreat, 0));
        recordAcceptedHit(scene);
      }
      scene.context.jukebox.time = midway ? 2'100'000 : 1'000'000;
      scene.abortPlayFromStartSelectControl();
      require(session.courseCarriedGauge() && session.courseCarriedGauge()->currentGauge == 0,
              "COR02: aborted stage cannot retain previous positive course carry");
      require(session.completedResults.size() == 1 &&
                  session.completedResults.front().state.getClearTypeRank() == kClearTypeFailedRank,
              "COR02: first course result capture retains failure");
      if (modern) {
        scene.recordModernCourseStage(scene.completeModernReplayCapture());
        require(session.modernCourseStageResults.size() == 1 &&
                    session.modernCourseStageResults.front().score.clearType == kClearTypeFailedRank &&
                    session.modernCourseContinuation &&
                    session.modernCourseContinuation->gauge.currentGauge == 0,
                "COR02: actual later modern stage capture preserves terminal failure");
      }
      session.recordResult(scene.chart->Meta, *scene.state);
      ResultScene result;
      result.local.courseOptions.session = scene.options.courseSession;
      result.local.resultState = *scene.state;
      result.continueCourse();
      result.continueCourse();
      require(result.summaries == 1 && session.currentIndex == 0 &&
                  session.completedResults.size() == 1,
              "COR02: actual result continuation cannot skip the unfinished stage");
    }
  }
}

void testPracticeTerminalExceptions() {
  for (const bool loop : {false, true}) {
    GamePlayScene abandoned;
    practice::Configuration configuration;
    configuration.endMicros = 10'000'000;
    configuration.loop = loop;
    abandoned.options.practiceSession = std::make_shared<practice::Session>(configuration);
    abandoned.options.practiceSession->beginAttempt();
    abandoned.abortPlayFromStartSelectControl();
    abandoned.abortPlayFromStartSelectControl();
    require(abandoned.options.practiceSession->abandonedAttemptCount() == 1 &&
                abandoned.options.practiceSession->completedAttempts().empty() &&
                abandoned.state->judgeCount[Poor] == 0 && abandoned.transitions == 1,
            "session practice abort still abandons without completing or penalizing the range");
    GamePlayScene completed;
    completed.options.practiceSession = std::make_shared<practice::Session>(configuration);
    completed.options.practiceSession->beginAttempt();
    completed.sourcePlaytime = 1'500;
    completed.context.jukebox.time = 1'000'000;
    completed.update(0.016F);
    require(completed.options.practiceSession->completedAttempts().empty(),
            "source playtime does not terminate practice before its deadline");
    completed.context.jukebox.time = 1'501'000;
    completed.update(0.016F);
    require(completed.options.practiceSession->completedAttempts().size() == 1 &&
                completed.transitions == (loop ? 0 : 1),
            "source terminal condition completes practice before the configured end");
  }
}

bms_parser::LongNote *addTimingLongNote(GamePlayScene &scene,
                                        bms_parser::LongNoteType type) {
  auto *headTimeline = new bms_parser::TimeLine(8, false);
  headTimeline->Timing = 1'000'000;
  auto *tailTimeline = new bms_parser::TimeLine(8, false);
  tailTimeline->Timing = 1'500'000;
  auto *head = new bms_parser::LongNote(bms_parser::Parser::NoWav, type);
  auto *tail = new bms_parser::LongNote(bms_parser::Parser::NoWav, type);
  head->Tail = tail;
  tail->Head = head;
  headTimeline->SetNote(1, head);
  tailTimeline->SetNote(1, tail);
  auto &timelines = scene.chart->Measures.front()->TimeLines;
  timelines.insert(timelines.begin(), {headTimeline, tailTimeline});
  scene.presentationEventFanout->timingState =
      std::make_unique<PlayfieldVisualStateStore>(
          buildPlayfieldChartVisualModel(*scene.chart, 0));
  return head;
}

void testLegacyLongNoteTimingSamples() {
  for (const auto type : {bms_parser::LongNoteType::LongNote,
                          bms_parser::LongNoteType::ChargeNote}) {
    GamePlayScene scene;
    auto *head = addTimingLongNote(scene, type);
    auto &store = *scene.presentationEventFanout->timingState;
    scene.useProductionJudging = true;
    scene.rulesetPolicyBuild = buildGameplayRulesetPolicyAtPlayStart(
        scene.options, *scene.chart, AppSettings::NotePriorityMode::Lowest);
    const bool classic = type == bms_parser::LongNoteType::LongNote;
    const auto judge = scene.pressNote(head, 990'000, nullptr, 990'000, false);
    const auto pressed = store.capture({});
    require(judge.judgement == PGreat &&
                pressed.judgementIndicatorSampleCount == 1 &&
                pressed.judgementIndicatorSamples[0].judge.Diff == -10'000 &&
                (pressed.lastJudge.judgement == None) == classic &&
                scene.state->getScore() == (classic ? 0 : 2),
            "legacy LN head records timing immediately without changing score semantics");
    scene.releaseNote(head->Tail, 1'400'000, nullptr, 1'400'000, false);
    const auto released = store.capture({});
    require(released.judgementIndicatorSampleCount == (classic ? 1U : 2U) &&
                released.lastJudge.judgement != None,
            "legacy release samples charge timing but does not duplicate a classic head");
  }
}

void testReplayDeferredLongHeadScoreProjection() {
  for (const auto judgement : {Great, Good, Bad}) {
    for (const auto ending : {ReplayEventAction::Release, ReplayEventAction::Miss}) {
      GamePlayScene scene;
      auto *head = addTimingLongNote(scene, bms_parser::LongNoteType::LongNote);
      scene.options.replayData = std::make_shared<ReplayData>();
      scene.rulesetPolicyBuild = gameplay::buildGameplayRulesetPolicy(scene.chart->Meta, {});
      scene.useProductionJudging = true;
      RhythmLaneInputController controller(scene.chart, nullptr,
                                           scene.lanePressed, scene.judge);
      scene.laneInputController = &controller;
      scene.buildReplayNoteLookup();
      ReplayEvent event{.action = ReplayEventAction::Press, .lane = head->Lane,
                        .noteTimeMicros = head->Timeline->Timing,
                        .songTimeMicros = head->Timeline->Timing,
                        .judgeTimeMicros = head->Timeline->Timing,
                        .judgement = judgement, .gauge = 80};
      scene.applyReplayEvent(event, event.songTimeMicros);
      const pacemaker::Target target{.enabled = true, .finalScore = 2, .maxScore = 2, .totalNotes = 1};
      const auto snapshot = pacemaker::snapshotForState(target, *scene.state, controller.quickRetryProjection());
      require(pacemaker::displayDelta(snapshot, pacemaker::DisplayMode::ScoreMinus) ==
                  (judgement == Great ? -1 : -2),
              "on-screen replay projects deferred classic head score loss immediately");
      event.action = ending;
      if (ending == ReplayEventAction::Miss) event.judgement = Poor;
      event.noteTimeMicros = event.judgeTimeMicros = event.songTimeMicros = head->Tail->Timeline->Timing;
      scene.applyReplayEvent(event, event.songTimeMicros);
      require(controller.quickRetryProjection().pendingClassicJudgements[judgement] == 0,
              "replay tail release or miss resolves deferred score loss once");
      const auto resolved = pacemaker::snapshotForState(target, *scene.state, controller.quickRetryProjection());
      require(pacemaker::displayDelta(resolved, pacemaker::DisplayMode::ScoreMinus) ==
                  (ending == ReplayEventAction::Release && judgement == Great ? -1 : -2),
              "replay tail commits the score loss without counting it twice");
      controller.resolveQuickRetryNote(head->Tail);
      require(controller.quickRetryProjection().pendingClassicJudgements[judgement] == 0,
              "repeated replay resolution does not remove deferred score loss twice");
    }
  }
}

void testPmsReplayNonvanishingBadKeepsLongHeadScorePotential() {
  GamePlayScene scene;
  auto *head = addTimingLongNote(scene, bms_parser::LongNoteType::LongNote);
  scene.chart->Meta.KeyMode = 9;
  scene.rulesetPolicyBuild = gameplay::buildGameplayRulesetPolicy(scene.chart->Meta,
      {.ruleset = GameplayRuleset::Beatoraja});
  require(!scene.rulesetPolicyBuild.policy->judge.rules().vanishBad,
          "PMS BAD leaves the head available for another judgement");
  scene.options.replayData = std::make_shared<ReplayData>();
  scene.useProductionJudging = true;
  RhythmLaneInputController controller(scene.chart, nullptr, scene.lanePressed,
                                       scene.rulesetPolicyBuild.policy->judge);
  scene.laneInputController = &controller;
  scene.buildReplayNoteLookup();
  ReplayEvent event{.action = ReplayEventAction::Press, .lane = head->Lane,
                    .noteTimeMicros = head->Timeline->Timing,
                    .songTimeMicros = 800'000, .judgeTimeMicros = 800'000,
                    .judgement = Bad, .gauge = 80};
  const pacemaker::Target target{.enabled = true, .finalScore = 2, .maxScore = 2, .totalNotes = 1};
  for (const auto judgement : {Bad, PGreat}) {
    event.judgement = judgement;
    scene.applyReplayEvent(event, event.songTimeMicros);
    const auto snapshot = pacemaker::snapshotForState(target, *scene.state, controller.quickRetryProjection());
    require(pacemaker::displayDelta(snapshot, pacemaker::DisplayMode::ScoreMinus) == 0,
            "PMS nonvanishing BAD and its later recovery preserve the attainable EX score");
    event.songTimeMicros = event.judgeTimeMicros = head->Timeline->Timing;
  }
}

void testReplaySuppressedFinalMissFinishes() {
  GamePlayScene scene;
  scene.options.replayData = std::make_shared<ReplayData>();
  scene.buildReplayNoteLookup();
  scene.state->stagePassedNotes = scene.chart->Meta.TotalNotes - 1;
  scene.state->judgeCount[Bad] = 1;
  scene.playfieldVisualStateStore->timingState =
      std::make_unique<PlayfieldVisualStateStore>(
          buildPlayfieldChartVisualModel(*scene.chart, 0));
  auto &store = *scene.playfieldVisualStateStore->timingState;
  PlayfieldAuthorityUpdate authority;
  authority.gameplayMode = PlayfieldGameplayMode::Replay;
  authority.completionFinishEligible = true;
  store.applyAuthorityUpdate(authority);
  auto *note = scene.chart->Measures.front()->TimeLines.back()->Notes[0];
  const ReplayEvent event{.action = ReplayEventAction::Miss, .lane = 0,
      .noteTimeMicros = note->Timeline->Timing,
      .songTimeMicros = 3'200'000, .judgeTimeMicros = 3'200'000,
      .judgement = None};
  scene.applyReplayEvent(event, 3'180'000);
  require(scene.state->stagePassedNotes == scene.chart->Meta.TotalNotes &&
              note->IsPlayed && note->IsDead && scene.state->judgeCount[Bad] == 1 &&
              scene.state->judgeCount[Poor] == 0,
          "suppressed replay miss resolves the note without another judgement");
  require(store.capture({}).completionCelebration == completion_celebration::State{
              completion_celebration::Achievement::Finish, 3'180'000},
          "suppressed final replay miss starts Finish on its visual clock");
}

void testStoppedRealtimeRetryProjectionRemainsAuthoritative() {
  GamePlayScene scene;
  scene.quickRetryRemainingHellChargeTicks = 100; // Untouched legacy startup budget.
  scene.realtimeQuickRetryProjection = quick_retry::Projection{};
  scene.realtimeGameplaySession = std::make_unique<FixtureRealtimeSession>();
  scene.realtimeGameplaySession->worker = std::make_unique<FixtureWorker>();
  scene.state->stagePassedNotes = scene.chart->Meta.TotalNotes;
  scene.state->currentGauge = scene.state->gaugeValues[gaugeTypeIndex(GaugeType::Normal)] = 79;
  const quick_retry::Targets targets{.requireGaugeClear = true};
  require(quick_retry::shouldRetry(*scene.state, scene.chart->Meta.TotalNotes, targets,
                                   scene.currentQuickRetryProjection()),
          "final worker snapshot correctly reports the failed clear");
  scene.realtimeGameplaySession.reset(); // stopRealtimeGameplayAuthority destroys the session.
  require(quick_retry::shouldRetry(*scene.state, scene.chart->Meta.TotalNotes, targets,
                                   scene.currentQuickRetryProjection()),
          "post-shutdown retry check must retain the final worker recovery projection");
}

void testRealtimeTimingSamplesFollowInputEvents() {
  GamePlayScene scene;
  auto *head = addTimingLongNote(scene, bms_parser::LongNoteType::LongNote);
  auto *tail = head->Tail;
  auto &store = *scene.presentationEventFanout->timingState;
  scene.realtimeGameplaySession = std::make_unique<FixtureRealtimeSession>();
  auto &session = *scene.realtimeGameplaySession;
  session.notes = {head, tail};
  session.worker = std::make_unique<FixtureWorker>();
  auto &snapshot = session.worker->snapshot;
  snapshot.gaugeState = scene.state->gaugeSnapshot();
  const auto publish = [&](gameplay::GameplayReplayAction action,
                           gameplay::NoteId noteId, JudgeResult judge,
                           bool hasJudge, long long eventMicros) {
    ++snapshot.generation;
    snapshot.transactionCount = 1;
    snapshot.transactions[0] = {
        .sequence = snapshot.generation,
        .result = {.noteId = noteId,
                   .hasJudge = hasJudge,
                   .judge = judge,
                   .hasReplayEvent = true,
                   .replayEvent = {.action = action,
                                   .noteId = noteId,
                                   .lane = 1,
                                   .songTimeMicros = eventMicros,
                                   .judgement = judge.judgement,
                                   .diffMicros = judge.Diff}}};
    scene.syncRealtimeGameplaySnapshotFromWorker();
    return store.capture({});
  };
  const auto headState = publish(gameplay::GameplayReplayAction::Press, 0,
                                  JudgeResult(PGreat, -10'000), false, 990'000);
  require(headState.judgementIndicatorSampleCount == 1 &&
              headState.judgementIndicatorSamples[0].judge.Diff == -10'000 &&
              headState.judgementIndicatorSamples[0].visualTimeMicros == 990'000 &&
              headState.lastJudge.judgement == None,
          "realtime classic LN head publishes timing before its score judgement");
  const auto tailState = publish(gameplay::GameplayReplayAction::Release, 1,
                                  JudgeResult(Bad, -100'000), true, 1'400'000);
  require(tailState.judgementIndicatorSampleCount == 1 &&
              tailState.lastJudge.judgement == Bad,
          "realtime classic LN release updates the HUD without resampling its combined error");
  const auto missState = publish(gameplay::GameplayReplayAction::Miss, 0,
                                  JudgeResult(Poor, 180'000), true, 1'600'000);
  require(missState.judgementIndicatorSampleCount == 1 &&
              missState.lastJudge.judgement == Poor,
          "automatic misses update the HUD without inventing input timing");
  scene.options.autoPlay = true;
  const auto autoState = publish(gameplay::GameplayReplayAction::Press, 0,
                                  JudgeResult(PGreat, 0), false, 2'000'000);
  require(autoState.judgementIndicatorSampleCount == 1,
          "autoplay does not inject perfect timing into the manual input history");
  scene.options.autoPlay = false;
  scene.options.replayData = std::make_shared<ReplayData>();
  scene.options.replayData->autoPlay = true;
  const auto replayState = publish(gameplay::GameplayReplayAction::Press, 0,
                                    JudgeResult(PGreat, 0), false, 2'100'000);
  require(replayState.judgementIndicatorSampleCount == 1,
          "recorded autoplay does not inject synthetic timing during replay");
}

void testGameplayEndPreservesHeldLaneBeams() {
  for (const bool realtime : {false, true}) {
    GamePlayScene scene;
    scene.sourcePlaytime = 4'000;
    scene.state->commitJudge({PGreat, 0});
    scene.state->commitJudge({PGreat, 0});
    scene.lanePressed[0] = true;
    auto model = buildPlayfieldChartVisualModel(*scene.chart, 0);
    const auto laneIndex = std::find(model.laneOrder.begin(), model.laneOrder.end(), 0) -
                          model.laneOrder.begin();
    scene.presentationEventFanout->timingState =
        std::make_unique<PlayfieldVisualStateStore>(model);
    auto &store = *scene.presentationEventFanout->timingState;
    store.onLanePressed(0, {None, 0}, 999'000);
    scene.context.jukebox.time = 1'000'000;
    scene.update(0.016F);
    require(!scene.state->isEnding && scene.lanePressed[0] &&
                store.capture({}).lanes.at(laneIndex).pressed,
            "held beam stays active until the gameplay timer ends");
    if (realtime) {
      scene.realtimeGameplaySession = std::make_unique<FixtureRealtimeSession>();
      scene.realtimeGameplaySession->worker = std::make_unique<FixtureWorker>();
      scene.realtimeGameplaySession->worker->snapshot.terminalReason =
          gameplay::GameplayTerminalReason::ChartComplete;
      scene.stoppedSnapshot = std::make_unique<RhythmState>(*scene.state);
      scene.context.jukebox.time = 4'000'999;
      scene.updateWhileBackgrounded();
      require(!scene.context.jukebox.isPaused(),
              "a completed worker must not pause the background clock before the playtime margin");
      scene.update(0.016F);
      require(!scene.state->isEnding && scene.transitions == 0 && scene.lanePressed[0],
              "a completed worker must not open results before the strict playtime boundary");
    }
    scene.context.jukebox.time = 4'001'000;
    scene.update(0.016F);
    const auto lane = store.capture({}).lanes.at(laneIndex);
    require(scene.state->isEnding && scene.lanePressed[0] && lane.pressed,
            "entering the result fade preserves a held lane until the user releases it");
    require(scene.state->getScore() == 4 && scene.state->judgeCount[Poor] == 0 &&
                scene.recordedReplay.events.empty(),
            "entering the result fade does not judge notes or append replay input");
    scene.context.jukebox.time += 100'000;
    scene.update(0.016F);
    require(store.capture({}).lanes.at(laneIndex).releaseMicros == lane.releaseMicros,
            "ending updates do not restart the release fade");
  }
}

void testSkipResultDelay() {
  for (const bool course : {false, true}) {
    GamePlayScene scene;
    scene.chart->Meta.PlayLength = 3'000'000;
    scene.sourcePlaytime = 8'000;
    scene.context.jukebox.time = 2'999'999;
    scene.state->stagePassedNotes = scene.chart->Meta.TotalNotes;
    if (course) {
      scene.options.courseSession = std::make_shared<CoursePlaySession>();
    }
    require(!scene.canSkipResultDelay(), "early judgement cannot skip the final tail");
    scene.skipResultDelay();
    require(!scene.resultDelaySkipRequested, "premature Skip is ignored");
    scene.context.jukebox.time = 3'100'000;
    --scene.state->stagePassedNotes;
    require(!scene.canSkipResultDelay(), "Skip waits for the final judgement");
    ++scene.state->stagePassedNotes;
    require(scene.canSkipResultDelay(), "Skip is available during the five-second margin");
    scene.skipResultDelay();
    scene.update(0.016F);
    require(scene.state->isEnding && scene.transitions == 1 &&
                scene.naturalResultDelay,
            "Skip completes the attempt before the automatic deadline");
    if (course) {
      require(scene.options.courseSession->completedResults.size() == 1,
              "Skip captures the completed course stage");
    }
    const int passed = scene.state->stagePassedNotes;
    scene.update(0.016F);
    require(scene.transitions == 1 && scene.state->stagePassedNotes == passed,
            "Skip does not repeat completion or change scoring");
  }
  GamePlayScene delayed;
  delayed.state->isEnding = true;
  delayed.resultTransitionScheduled = true;
  require(!delayed.canSkipResultDelay(), "failure/abort transitions are not natural post-delay");
  delayed.naturalResultDelay = true;
  int opened = 0;
  delayed.pendingResultTransition = [&] { ++opened; return false; };
  require(delayed.canSkipResultDelay(), "Skip remains available during the final delay");
  delayed.queueDeferred = true;
  delayed.skipResultDelay();
  delayed.skipResultDelay();
  require(opened == 0, "Skip waits until event dispatch has finished");
  delayed.finishFrame();
  delayed.finishFrame();
  require(opened == 1, "repeated Skip taps execute the captured result only once");
  require(delayed.runResultTransition() && opened == 1,
          "the original delayed callback cannot open results twice");
  GamePlayScene autoplay;
  autoplay.chart->Meta.PlayLength = 3'000'000;
  autoplay.playfieldChartVisualModel.staticMetadata.lastEventTimeMicros = 6'000'000;
  autoplay.state->stagePassedNotes = autoplay.chart->Meta.TotalNotes;
  autoplay.context.jukebox.time = 4'000'000;
  autoplay.options.autoPlay = true;
  require(!autoplay.canSkipResultDelay(), "autoplay waits for its last authored event");
  autoplay.context.jukebox.time = 6'000'000;
  require(autoplay.canSkipResultDelay(), "autoplay permits Skip in its post-delay");
  autoplay.options.replayData = std::make_shared<ReplayData>();
  autoplay.options.replayData->abortedAtSongTimeMicros = 8'000'000;
  require(!autoplay.canSkipResultDelay(), "Skip cannot bypass a recorded replay abort");
  autoplay.options.replayData.reset();
  autoplay.options.practiceMode = true;
  require(!autoplay.canSkipResultDelay(), "practice retains its own completion flow");
  GamePlayScene realtime;
  realtime.chart->Meta.PlayLength = 3'000'000;
  realtime.context.jukebox.time = 3'100'000;
  realtime.sourcePlaytime = 8'000;
  realtime.state->stagePassedNotes = realtime.chart->Meta.TotalNotes;
  realtime.realtimeGameplaySession = std::make_unique<FixtureRealtimeSession>();
  realtime.realtimeGameplaySession->worker = std::make_unique<FixtureWorker>();
  auto &snapshot = realtime.realtimeGameplaySession->worker->snapshot;
  require(!realtime.canSkipResultDelay(), "the UI count cannot override unresolved worker judgements");
  snapshot.attempt.stagePassedNotes = realtime.chart->Meta.TotalNotes;
  require(realtime.canSkipResultDelay(), "completed worker scoring permits Skip before trailing rows");
  snapshot.terminalReason = gameplay::GameplayTerminalReason::SurvivalGaugeFailed;
  require(!realtime.canSkipResultDelay(), "worker failure takes priority over Skip");
  snapshot.terminalReason = gameplay::GameplayTerminalReason::None;
  realtime.stoppedSnapshot = std::make_unique<RhythmState>(*realtime.state);
  realtime.skipResultDelay();
  realtime.update(0.016F);
  require(realtime.state->isEnding && realtime.transitions == 1 &&
              !realtime.realtimeGameplaySession,
          "Skip uses the regular worker handoff before capturing results");
}

void testRealtimeTerminalRouting() {
  for (const bool practice : {false, true}) {
    GamePlayScene scene;
    scene.realtimeGameplaySession = std::make_unique<FixtureRealtimeSession>();
    scene.realtimeGameplaySession->worker = std::make_unique<FixtureWorker>();
    scene.realtimeGameplaySession->worker->snapshot.terminalReason =
        gameplay::GameplayTerminalReason::Aborted;
    if (practice) {
      practice::Configuration configuration;
      configuration.endMicros = 4'000'000;
      scene.options.practiceSession = std::make_shared<practice::Session>(configuration);
      scene.options.practiceSession->beginAttempt();
    }
    scene.stoppedSnapshot = std::make_unique<RhythmState>(*scene.state);
    scene.context.jukebox.time = 500'000;
    scene.update(0.016F);
    require(scene.transitions == 1 && scene.state->isEnding &&
                !scene.realtimeGameplaySession,
            "explicit realtime abort routes to one result rather than an integrity error");
    require(scene.state->judgeCount[Poor] == (practice ? 0 : 2),
            "realtime abort preserves practice abandonment versus ordinary remaining notes");
  }
  for (const bool loop : {false, true}) {
    GamePlayScene scene;
    practice::Configuration configuration;
    configuration.endMicros = 4'000'000;
    configuration.loop = loop;
    scene.options.practiceSession = std::make_shared<practice::Session>(configuration);
    scene.options.practiceSession->beginAttempt();
    scene.realtimeGameplaySession = std::make_unique<FixtureRealtimeSession>();
    scene.realtimeGameplaySession->worker = std::make_unique<FixtureWorker>();
    scene.realtimeGameplaySession->worker->snapshot.terminalReason =
        gameplay::GameplayTerminalReason::PracticeComplete;
    scene.stoppedSnapshot = std::make_unique<RhythmState>(*scene.state);
    scene.stoppedSnapshot->commitJudge(JudgeResult(Poor, 1'999'999));
    scene.stoppedSnapshot->commitJudge(JudgeResult(Poor, 999'999));
    scene.context.jukebox.time = 4'000'000;
    scene.update(0.016F);
    require(scene.options.practiceSession->completedAttempts().size() == 1 &&
                scene.recordedReplay.events.empty() && scene.resets == (loop ? 1 : 0) &&
                scene.transitions == (loop ? 0 : 1),
            "realtime finalized practice must not finalize its pending chart a second time");
  }
}

void testLongNoteAbortAccounting() {
  for (const bool held : {false, true}) {
    GamePlayScene scene;
    for (auto *measure : scene.chart->Measures) delete measure;
    scene.chart->Measures.clear();
    scene.chart->Meta.TotalNotes = 6;
    auto *measure = new bms_parser::Measure();
    auto *heads = new bms_parser::TimeLine(8, false);
    auto *tails = new bms_parser::TimeLine(8, false);
    auto *normal = new bms_parser::TimeLine(8, false);
    heads->Timing = 1'000'000;
    tails->Timing = 3'000'000;
    normal->Timing = 4'000'000;
    int lane = 0;
    for (const auto type : {bms_parser::LongNoteType::LongNote,
                            bms_parser::LongNoteType::ChargeNote,
                            bms_parser::LongNoteType::HellChargeNote}) {
      auto *head = new bms_parser::LongNote(1, type);
      auto *tail = new bms_parser::LongNote(1, type);
      head->Tail = tail;
      tail->Head = head;
      heads->SetNote(lane, head);
      tails->SetNote(lane, tail);
      ++lane;
    }
    normal->SetNote(3, new bms_parser::Note(1));
    measure->TimeLines = {heads, tails, normal};
    scene.chart->Measures.push_back(measure);
    scene.options.ruleset = GameplayRuleset::Beatoraja;
    scene.options.longNoteMode = 1;
    scene.options.gaugeType = GaugeType::Hard;
    scene.state = std::make_unique<RhythmState>(scene.chart, false);
    scene.state->isPlaying = true;
    scene.state->configureGauge(GaugeType::Hard, GaugeAutoShiftMode::None);
    const auto policy = buildGameplayRulesetPolicyAtPlayStart(
        scene.options, scene.chart->Meta, AppSettings::NotePriorityMode::Lowest);
    require(policy.built(), policy.diagnostic);
    const auto definition = gameplay::buildGameplayDefinition(*scene.chart, 1);
    gameplay::GameplaySimulation simulation(definition,
        {.judge = policy.policy->judge, .gaugeRules = policy.policy->gauge,
         .attempt = {.initialGaugeType = GaugeType::Hard,
                     .replayCapacity = 64, .automaticResultCapacity = 64,
                     .gaugeHistoryCapacity = 64}});
    if (held) {
      for (int laneIndex = 0; laneIndex < 3; ++laneIndex) {
        auto *head = static_cast<bms_parser::LongNote *>(heads->Notes[laneIndex]);
        head->Press(1'000'000);
        if (laneIndex != 0) scene.state->commitJudge(JudgeResult(PGreat, 0));
        simulation.applyPressAt(laneIndex, laneIndex,
            {.songTimeMicros = 1'000'000, .laneBeamTimeMicros = 1'000'000});
      }
    }
    scene.context.jukebox.time = held ? 1'100'000 : 500'000;
    const auto sceneEvidence = scene.state->gaugeEvidence;
    const auto simulationEvidence = simulation.scoreState().gaugeEvidence;
    scene.abortPlayFromStartSelectControl();
    simulation.finalizeAbortedAttempt(scene.context.jukebox.time);
    require(scene.state->gaugeEvidence == sceneEvidence && simulation.scoreState().gaugeEvidence == simulationEvidence,
            "abort's synthetic misses do not invent background gauge deaths or overwrite groove evidence");
    require(scene.state->judgeCount[Poor] == (held ? 4 : 6) &&
                scene.state->judgeCount[PGreat] == (held ? 2 : 0) &&
                simulation.scoreState().judgeCount.at(Poor) == (held ? 4 : 6) &&
                simulation.scoreState().judgeCount.at(PGreat) == (held ? 2 : 0),
            "classic/CN/HCN abort accounts heads and held tails without duplicate judgments");
    const auto eventCount = simulation.replayEvents().size();
    simulation.finalizeAbortedAttempt(scene.context.jukebox.time + 1);
    require(simulation.replayEvents().size() == eventCount &&
                simulation.finalSummary().clearTypeRank == kClearTypeFailedRank,
            "simulation abort is terminal and idempotent");
  }
}

struct TerminalWorkerClock {
  std::atomic<std::int64_t> songTimeMicros{0};
  static std::optional<std::int64_t> map(void *, std::int64_t steadyMicros) {
    return steadyMicros;
  }
  static std::optional<std::int64_t> now(void *context) {
    return static_cast<TerminalWorkerClock *>(context)->songTimeMicros.load();
  }
};

template <typename Predicate> void requireWorkerState(Predicate predicate) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (!predicate() && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  require(predicate(), "bounded real worker reaches the requested state");
}

void testResultFadeKeepsNativeInputAndCapturedResult() {
  for (const bool trailingTimeline : {false, true}) {
    TerminalWorkerClock clock;
    GamePlayScene scene;
    if (trailingTimeline) {
      auto *background = new bms_parser::TimeLine(8, false);
      background->Timing = 20'000'000;
      scene.chart->Measures.front()->TimeLines.push_back(background);
    }
    scene.sourcePlaytime = 8'000;
    configureAbortCapture(scene);
    const auto policy = buildGameplayRulesetPolicyAtPlayStart(
        scene.options, scene.chart->Meta, AppSettings::NotePriorityMode::Lowest);
    require(policy.built(), policy.diagnostic);
    scene.realtimeGameplaySession = std::make_unique<FixtureRealtimeSession>();
    auto &session = *scene.realtimeGameplaySession;
    session.notes = buildRealtimeGameplayNoteLookup(*scene.chart);
    session.worker = std::make_unique<FixtureWorker>();
    session.worker->native = std::make_unique<gameplay::RealtimeGameplayWorker>(
        gameplay::buildGameplayDefinition(*scene.chart, 0),
        gameplay::RealtimeGameplayWorkerConfig{
            .epoch = 17,
            .simulation = {.judge = policy.policy->judge, .gaugeRules = policy.policy->gauge},
            .clock = {.context = &clock, .mapSteadyToSong = &TerminalWorkerClock::map,
                      .currentSongTime = &TerminalWorkerClock::now},
            .inputTriggeredKeysounds = false,
            .maximumReplayJudgementUpdates = 20'000,
            .activationSongTimeMicros = 0});
    auto &worker = *session.worker->native;
    const auto input = [&](bool pressed, long long time) {
      require(worker.enqueueInput({.epoch = 17,
          .type = pressed ? gameplay::RealtimeGameplayInputType::Press
                          : gameplay::RealtimeGameplayInputType::Release,
          .lane = 0, .compensateLane = 0, .steadyTimestampMicros = time,
          .hasReplayControl = true,
          .replayControl = {.kind = replay::LogicalControlKind::Lane, .player = 1, .lane = 0}}),
          "result fade input accepted");
    };
    input(true, 2'000'000);
    input(false, 2'050'000);
    input(true, 3'000'000);
    require(worker.start(), "result fade worker starts");
    requireWorkerState([&] { return worker.acquireLatestSnapshot()->attempt.stagePassedNotes == 2; });
    clock.songTimeMicros.store(3'500'000);
    if (!trailingTimeline) requireWorkerState([&] {
      return worker.acquireLatestSnapshot()->terminalReason == gameplay::GameplayTerminalReason::ChartComplete;
    });
    scene.context.jukebox.time = 8'001'000;
    scene.update(0.016F);
    require(scene.state->isEnding && scene.naturalResultDelay && scene.transitions == 1 &&
                scene.lanePressed[0] && session.resultTransferred && worker.running() &&
                worker.acquireLatestSnapshot()->terminalReason == gameplay::GameplayTerminalReason::ChartComplete,
            "result capture preserves held input and the worker through the final fade");
    const auto replaySize = scene.recordedReplay.events.size();
    require(replaySize == 3 && scene.completedModernReplayInput &&
                scene.completedModernReplayInput->size() == 3 &&
                scene.completedJudgementTimeline &&
                scene.completedJudgementTimeline->activationSongTimeMicros == 0,
            "suspended capture retains the final note and raw input before resuming feedback");
    for (const auto [pressed, time] : {std::pair{false, 8'100'000LL},
                                     std::pair{true, 8'200'000LL},
                                     std::pair{false, 8'300'000LL}}) {
      input(pressed, time);
      requireWorkerState([&] { return worker.acquireLatestSnapshot()->lanePressed[0] == pressed; });
      scene.context.jukebox.time = time;
      scene.update(0.016F);
      require(scene.lanePressed[0] == pressed && scene.state->getScore() == 4 &&
                  scene.recordedReplay.events.size() == replaySize && scene.transitions == 1,
              "final fade publishes new beam edges without changing captured results");
    }
    scene.stopRealtimeGameplayAuthority(true);
    require(scene.recordedReplay.events.size() == replaySize,
            "later teardown cannot duplicate the captured replay");
  }
}

void testStoppedWorkerAbortWatch(bool pastChartEnd = false) {
  const long long abortTimeMicros = pastChartEnd ? 4'600'000 : 2'600'000;
  TerminalWorkerClock clock;
  InputDeviceRegistry registry(std::vector<InputDeviceRegistry::BackendFactory>{});
  std::vector<std::string> teardown;
  GamePlayScene scene;
  scene.options.gaugeType = GaugeType::Hazard;
  scene.state->configureGauge(GaugeType::Hazard, GaugeAutoShiftMode::None);
  configureAbortCapture(scene);
  const auto policy = buildGameplayRulesetPolicyAtPlayStart(
      scene.options, scene.chart->Meta, AppSettings::NotePriorityMode::Lowest);
  require(policy.built(), policy.diagnostic);
  scene.realtimeGameplaySession = std::make_unique<FixtureRealtimeSession>();
  auto &session = *scene.realtimeGameplaySession;
  session.notes = buildRealtimeGameplayNoteLookup(*scene.chart);
  for (std::size_t index = 0; index < session.notes.size(); ++index) {
    scene.skinGameplayGraphSourceIds.emplace(session.notes[index], index + 1);
  }
  session.worker = std::make_unique<FixtureWorker>();
  session.worker->native = std::make_unique<gameplay::RealtimeGameplayWorker>(
      gameplay::buildGameplayDefinition(*scene.chart, 1),
      gameplay::RealtimeGameplayWorkerConfig{
          .epoch = 17,
          .simulation = {.judge = policy.policy->judge, .gaugeRules = policy.policy->gauge,
                         .attempt = {.initialGaugeType = GaugeType::Hazard,
                                     .replayCapacity = 128, .automaticResultCapacity = 128,
                                     .gaugeHistoryCapacity = 128}},
          .clock = {.context = &clock, .mapSteadyToSong = &TerminalWorkerClock::map,
                    .currentSongTime = &TerminalWorkerClock::now},
          .inputTriggeredKeysounds = false});
  auto &worker = *session.worker->native;
  require(worker.start(), "Hazard terminal worker starts");
  scene.onIngressClosed = [&] { teardown.emplace_back("ingress closed"); };
  scene.onTouchDrain = [&] {
    if (!teardown.empty()) teardown.emplace_back("touches drained");
  };
  gameplay::RealtimeGameplayInputRegistration::Configuration registration;
  registration.claimedClasses[static_cast<std::size_t>(input::DeviceClass::Keyboard)] = true;
  registration.setLegacyClassEnabled = [&](auto, bool enabled) {
    if (enabled) teardown.emplace_back("native detached");
  };
  session.inputRegistration = std::make_unique<gameplay::RealtimeGameplayInputRegistration>(
      registry, session.acceptingNativeInput, std::move(registration));
  require(session.inputRegistration->activate(), "terminal fixture native input activates");
  session.worker->beforeStop = [&] {
    require(teardown == std::vector<std::string>{"ingress closed", "native detached", "touches drained"},
            "production shutdown closes ingress and native registration before draining and stopping");
    require(!session.acceptingNativeInput, "native acceptance is closed before the worker stops");
  };
  const replay::LogicalControl control{
      .kind = replay::LogicalControlKind::Lane, .player = 1, .lane = 1};
  for (const bool pressed : {true, false}) {
    require(worker.enqueueInput(
                {.epoch = 17,
                 .type = pressed ? gameplay::RealtimeGameplayInputType::Press
                                 : gameplay::RealtimeGameplayInputType::Release,
                 .lane = 1, .compensateLane = 1,
                 .steadyTimestampMicros = pressed ? 500'000 : 510'000,
                 .hasReplayControl = true, .replayControl = control}),
            "unused-lane transitions enter real worker ingress");
  }
  clock.songTimeMicros.store(1'000'000);
  requireWorkerState([&] {
    auto snapshot = worker.acquireLatestSnapshot();
    return snapshot && snapshot->transactionSequence >= 2;
  });
  clock.songTimeMicros.store(2'500'000);
  requireWorkerState([&] {
    auto snapshot = worker.acquireLatestSnapshot();
    return snapshot && snapshot->terminalReason ==
                           gameplay::GameplayTerminalReason::SurvivalGaugeFailed;
  });
  {
    auto snapshot = worker.acquireLatestSnapshot();
    require(snapshot->attempt.judgeCounts[Poor] == 1 &&
                snapshot->noteStates[0].played && !snapshot->noteStates[1].played,
            "real stopped-worker boundary has one missed note and one pending note");
  }
  require(!session.notes[0]->IsPlayed && scene.state->judgeCount[Poor] == 0,
          "render-side note and score facts have not been synchronized prematurely");
  scene.context.jukebox.time = abortTimeMicros;
  scene.startSelectControl.emplace(gameplay::StartSelectControl::Configuration{});
  auto &queue = session.startSelectInputs;
  require(queue.tryPush({.control = {.kind = replay::LogicalControlKind::Start},
                         .pressed = true, .timestampMicros = 10'000'000}), "queue Start");
  require(queue.tryPush({.control = {.kind = replay::LogicalControlKind::Select},
                         .pressed = true, .timestampMicros = 10'000'100}), "queue Select");
  require(queue.tryPush({.control = control, .pressed = true,
                         .timestampMicros = 11'000'101}), "queue exit trigger");
  scene.clock = 11'000'102;
  scene.update(0.016F);
  require(!scene.realtimeGameplaySession && scene.transitions == 1 &&
              scene.state->judgeCount[Poor] == 2,
          "actual stopped-worker sync plus abort judges only the remaining note");
  require(scene.playfieldVisualStateStore->noteStates.size() == 2 &&
              scene.playfieldVisualStateStore->noteStates.at(1).judged &&
              scene.playfieldVisualStateStore->noteStates.at(1).playedTimeMicros < abortTimeMicros,
          "actual worker snapshot synchronizes the visual note DTO and source timestamp");
  const std::vector<replay::InputTransition> accepted{
      {.songTimeMicros = 500'000, .control = control, .pressed = true},
      {.songTimeMicros = 510'000, .control = control, .pressed = false}};
  require(scene.completedModernReplayInput == accepted && !scene.modernReplayInputRecorder,
          "actual shutdown transfers the worker's accepted raw input without reconstruction");
  require(scene.chart->Measures.front()->TimeLines.front()->Notes[0]->PlayedTime < abortTimeMicros &&
              scene.chart->Measures.front()->TimeLines.back()->Notes[0]->PlayedTime == abortTimeMicros,
          "final sync retains worker note-runtime time and finalizes only the pending note");
  const auto replay = testDurableAbort(scene, false);
  for (const bool splitFrames : {false, true}) {
    GamePlayScene watch;
    watch.state->configureGauge(GaugeType::Hazard, GaugeAutoShiftMode::None);
    watch.options.replayData = replay;
    watch.buildReplayNoteLookup();
    if (pastChartEnd) watch.sourcePlaytime = 3'000;
    if (splitFrames) {
      watch.context.jukebox.time = abortTimeMicros - 50'000;
      if (pastChartEnd) watch.update(0.016F);
      else watch.processReplayEvents(watch.context.jukebox.time);
      require(!watch.state->isEnding && watch.transitions == 0 &&
                  watch.state->judgeCount[Poor] == 1,
              "T2-R3: survival callback and chart deadline wait for the authoritative abort boundary");
    }
    watch.context.jukebox.time = abortTimeMicros + 100'000;
    watch.update(0.016F);
    watch.processReplayEvents(watch.context.jukebox.time + 1);
    require(watch.state->isEnding && watch.transitions == 1 &&
                watch.state->judgeCount[Poor] == 2 &&
                watch.state->getClearTypeRank() == kClearTypeFailedRank &&
                watch.chart->Measures.front()->TimeLines.back()->Notes[0]->PlayedTime == abortTimeMicros,
            "T2-R3: Watch crossing event and abort times accounts two judgments at the authoritative time once");
  }
  GamePlayScene ordinary;
  ordinary.state->configureGauge(GaugeType::Hazard, GaugeAutoShiftMode::None);
  ordinary.options.replayData = std::make_shared<ReplayData>(*replay);
  ordinary.options.replayData->abortedAtSongTimeMicros.reset();
  ordinary.buildReplayNoteLookup();
  ordinary.context.jukebox.time = 2'550'000;
  ordinary.processReplayEvents(ordinary.context.jukebox.time);
  require(ordinary.state->isEnding && ordinary.transitions == 1 &&
              ordinary.state->judgeCount[Poor] == 1,
          "T2-R3: ordinary non-abort survival playback still terminates on its first failure");
}

void testInputRecoveryKeepsPlaybackRunning(bool overflow = false) {
  TerminalWorkerClock clock;
  GamePlayScene scene;
  FixturePauseView pauseMenu;
  pauseMenu.setVisible(false);
  scene.pauseLayout = &pauseMenu;
  auto *lastTimeline = new bms_parser::TimeLine(8, false);
  lastTimeline->Timing = 5'000'000;
  lastTimeline->SetNote(0, new bms_parser::Note(1));
  scene.ownedChart.Measures.back()->TimeLines.push_back(lastTimeline);
  scene.chart->Meta.TotalNotes = 3;
  scene.context.jukebox.time = 2'050'000;
  scene.clock = 2'050'000;
  scene.realtimeGameplaySession = std::make_unique<FixtureRealtimeSession>();
  auto &session = *scene.realtimeGameplaySession;
  session.audio = &scene.context.jukebox;
  session.notes = buildRealtimeGameplayNoteLookup(*scene.chart);
  const auto policy = buildGameplayRulesetPolicyAtPlayStart(
      scene.options, scene.chart->Meta, AppSettings::NotePriorityMode::Lowest);
  require(policy.built(), policy.diagnostic);
  session.worker = std::make_unique<FixtureWorker>();
  session.worker->native = std::make_unique<gameplay::RealtimeGameplayWorker>(
      gameplay::buildGameplayDefinition(*scene.chart, 1),
      gameplay::RealtimeGameplayWorkerConfig{
          .epoch = 17,
          .simulation = {.judge = policy.policy->judge, .gaugeRules = policy.policy->gauge,
                         .attempt = {.replayCapacity = 128, .automaticResultCapacity = 128,
                                     .gaugeHistoryCapacity = 128}},
          .clock = {.context = &clock, .mapSteadyToSong = &TerminalWorkerClock::map,
                    .currentSongTime = &TerminalWorkerClock::now},
          .inputTriggeredKeysounds = false});
  auto &worker = *session.worker->native;
  InputProfile profile;
  profile.bindings.push_back({
      .id = "interrupted-key", .scope = {.player = 1, .keyMode = 7},
      .action = {.kind = input::LogicalActionKind::Lane, .lane = 0},
      .control = {.deviceId = "keyboard", .deviceClass = input::DeviceClass::Keyboard,
                  .kind = input::ControlKind::Key, .index = SDL_SCANCODE_S}});
  session.physicalInputRouter = std::make_unique<input::RealtimePhysicalInputRouter>(
      profile, makeGameplayInputScopes(7), [&](const auto &transition) {
        return worker.enqueueInput({.epoch = 17,
            .type = transition.type == input::RealtimePhysicalInputTransitionType::Press
                ? gameplay::RealtimeGameplayInputType::Press : gameplay::RealtimeGameplayInputType::Release,
            .source = gameplay::RealtimeGameplayInputSource::Physical,
            .lane = transition.lane, .steadyTimestampMicros = transition.steadyTimestampMicros,
            .hasReplayControl = transition.hasReplayControl,
            .replayControl = transition.replayControl});
      });
  if (fixtureAndroid) {
    session.androidPhysicalInputGate =
        std::make_unique<input::AndroidRealtimeInputGate>(*session.physicalInputRouter);
  }
  require(worker.start(), "interruption worker starts");
  scene.setRealtimeGameplayIngressEnabled(true);
  input::PhysicalInputEvent key{
      .control = {.deviceId = "keyboard", .deviceClass = input::DeviceClass::Keyboard,
                  .kind = input::ControlKind::Key, .index = SDL_SCANCODE_S},
      .rawValue = 1.0, .normalizedValue = 1.0f};
  session.physicalInputRouter->consume(key, 2'000'000);
  requireWorkerState([&] { return worker.acquireLatestSnapshot()->attempt.judgeCounts[PGreat] == 1; });
  if (overflow) scene.onInputQueueOverflow();
  else session.interruptInput({input::DeviceClass::Keyboard, 2'050'000, false});
  require(!scene.context.jukebox.isPaused() && !pauseMenu.getVisible(),
          "input failure and overflow must never automatically pause audio or show a pause menu");
  requireWorkerState([&] { return !worker.acquireLatestSnapshot()->lanePressed[0]; });
  // The unavailable source cannot leave a long note held while the song keeps
  // moving, and an unacknowledged fallback must not stop scoring or the UI.
  clock.songTimeMicros = 3'400'000;
  scene.context.jukebox.time = 3'400'000;
  requireWorkerState([&] { return worker.acquireLatestSnapshot()->attempt.judgeCounts[Poor] == 1; });
  scene.update(0);
  require(scene.state->judgeCount[Poor] == 1 && !scene.context.jukebox.isPaused(),
          "worker scoring and scene snapshots continue through the input handoff");
  if (!overflow) {
    // A stale down accumulated while delivery was gated must not become a
    // fresh press when the fallback source is acknowledged.
    session.physicalInputRouter->consume(key, 3'450'000);
    session.interruptInput({input::DeviceClass::Keyboard, 3'500'000, true});
    require(scene.drainRealtimeInputInterruption(), "ready input fallback is drained");
  }
  require(!session.inputInterrupted && !scene.context.jukebox.isPaused() &&
              !pauseMenu.getVisible() && scene.context.inputDeviceRegistry.fallbackCompletions == 1,
          "recovery reopens input without changing playback or presenting pause UI");
  require(!worker.acquireLatestSnapshot()->lanePressed[0], "stale held input is not replayed after recovery");

  scene.showPauseMenu(true);
  require(scene.context.jukebox.isPaused() && pauseMenu.getVisible(),
          "explicit user pause still stops audio and presents the menu");
  const auto pausedTransactions = worker.acquireLatestSnapshot()->transactionSequence;
  clock.songTimeMicros = 6'000'000;
  std::this_thread::sleep_for(std::chrono::milliseconds(30));
  require(worker.acquireLatestSnapshot()->transactionSequence == pausedTransactions &&
              worker.acquireLatestSnapshot()->attempt.judgeCounts[Poor] == 1,
          "explicit user pause still suspends scoring");
  clock.songTimeMicros = 5'000'000;
  scene.context.jukebox.time = 5'000'000;
  scene.closePauseMenu();
  require(!scene.context.jukebox.isPaused() && !pauseMenu.getVisible(),
          "explicit resume restores playback after a user pause");
  session.physicalInputRouter->consume(key, 5'000'000);
  requireWorkerState([&] { return worker.acquireLatestSnapshot()->attempt.judgeCounts[PGreat] == 2; });
  key.rawValue = key.normalizedValue = 0;
  session.physicalInputRouter->consume(key, 5'010'000);
  requireWorkerState([&] { return !worker.acquireLatestSnapshot()->lanePressed[0]; });
  require(worker.fault() == gameplay::RealtimeGameplayFault::None,
          "fresh press/release after recovery neither sticks nor duplicates a judgement");
  worker.stop();
}

void testLegacyOverflowPreservesPlayback() {
  for (const bool course : {false, true}) {
    for (const bool explicitlyPaused : {false, true}) {
      GamePlayScene scene;
      FixtureInput input;
      scene.inputHandler = &input;
      input.pendingTouches = 2;
      input.dragOwned = true;
      FixturePauseView pauseMenu;
      pauseMenu.setVisible(explicitlyPaused);
      scene.pauseLayout = &pauseMenu;
      scene.context.jukebox.paused = explicitlyPaused;
      if (course) scene.options.courseSession = std::make_shared<CoursePlaySession>();
      scene.onInputQueueOverflow();
      require(scene.context.jukebox.isPaused() == explicitlyPaused &&
                  pauseMenu.getVisible() == explicitlyPaused,
              "legacy and course overflow recovery never changes the user's playback state");
      require(input.inputCancellations == 1 && input.pendingTouches == 0 && !input.dragOwned,
              "legacy overflow clears stale pointer and binding ownership");
    }
  }
}

void testNativeFailureClearsHeldAndQueuedScratchCommands() {
  for (const auto modifier : {replay::LogicalControlKind::Start,
                              replay::LogicalControlKind::Select}) {
    for (const int player : {1, 2}) {
      GamePlayScene scene;
      scene.realtimeGameplaySession = std::make_unique<FixtureRealtimeSession>();
      auto &session = *scene.realtimeGameplaySession;
      session.audio = &scene.context.jukebox;
      session.worker = std::make_unique<FixtureWorker>();
      scene.startSelectControl.emplace(gameplay::StartSelectControl::Configuration{.keyMode = 8});
      const replay::LogicalControl button{.kind = modifier};
      const replay::LogicalControl scratch{
          .kind = replay::LogicalControlKind::ScratchClockwise, .player = player};
      scene.consumeStartSelectInput({.control = button, .pressed = true,
                                     .timestampMicros = 1'000'000});
      scene.consumeStartSelectInput({.control = scratch, .pressed = true,
                                     .timestampMicros = 1'010'000});
      require(!scene.startSelectControl->tick(1'100'000).empty(),
              "held command scratch initially repeats modifier adjustments");
      // Another pre-interruption edge may still be queued when the main
      // thread stalls. Its native release is discarded before fallback ack.
      require(session.startSelectInputs.tryPush({.control = button, .pressed = true,
                                                 .timestampMicros = 1'110'000}) &&
                  session.startSelectInputs.tryPush({.control = scratch, .pressed = true,
                                                     .timestampMicros = 1'120'000}),
              "pre-interruption control edges remain queued");
      session.interruptInput({input::DeviceClass::Keyboard, 1'130'000, false});
      session.interruptInput({input::DeviceClass::Keyboard, 1'130'000, true});
      require(scene.drainRealtimeInputInterruption() &&
                  !session.inputInterrupted &&
                  !scene.startButtonPressed && !scene.selectButtonPressed,
              "accepting fallback clears held Start and Select flags");
      scene.drainRealtimeStartSelectInputs();
      require(scene.startSelectControl->tick(2'000'000).empty(),
              "fallback retires held and queued scratch state after a lost release");
      scene.consumeStartSelectInput({.control = button, .pressed = true,
                                     .timestampMicros = 2'010'000});
      require(scene.startSelectControl->tick(2'100'000).empty(),
              "a fresh modifier after resume cannot reactivate the old scratch direction");
      scene.consumeStartSelectInput({.control = scratch, .pressed = true,
                                     .timestampMicros = 2'110'000});
      require(!scene.startSelectControl->tick(2'200'000).empty(),
              "fresh fallback scratch still controls adjustments normally");
    }
  }
}

void testNativeFailureRacingExplicitResumeDoesNotPauseAgain() {
  GamePlayScene scene;
  scene.realtimeGameplaySession = std::make_unique<FixtureRealtimeSession>();
  auto &session = *scene.realtimeGameplaySession;
  session.audio = &scene.context.jukebox;
  session.worker = std::make_unique<FixtureWorker>();
  scene.context.jukebox.paused = true;
  std::atomic_bool failureStarted{false};
  std::thread native;
  scene.context.jukebox.beforeResume = [&] {
    native = std::thread([&] {
      failureStarted.store(true, std::memory_order_release);
      session.interruptInput({input::DeviceClass::Keyboard, 1'000'000, false});
      session.interruptInput({input::DeviceClass::Keyboard, 1'000'000, true});
    });
    while (!failureStarted.load(std::memory_order_acquire)) std::this_thread::yield();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  };
  scene.closePauseMenu();
  native.join();
  scene.context.jukebox.beforeResume = {};
  require(session.inputInterrupted && session.inputFallbackReady &&
              !scene.context.jukebox.isPaused(),
          "a failure racing explicit resume gates input without pausing playback again");
  require(scene.drainRealtimeInputInterruption() && !session.inputInterrupted &&
              !scene.context.jukebox.isPaused(),
          "the raced interruption recovers input while playback stays running");
}

#include "course_preparation_scene_fixture.h"
#include "chart_preparation_scene_fixture.h"

PREPARATION_IMPLEMENTATIONS
#include "dp_flip_preparation_fixture.h"

FLIP_IMPLEMENTATIONS

void queueReminderSwipe() {
  for (auto phase : {IOSRawTouchPhaseBegan, IOSRawTouchPhaseMoved, IOSRawTouchPhaseEnded}) {
    for (int i = 0; i < 4; ++i) {
      reminderTouches.push_back({.fingerId = i, .normalizedX = .2F + .1F * i,
          .normalizedY = phase == IOSRawTouchPhaseBegan ? .8F : .765F, .phase = phase});
    }
  }
}

void testReminderSwipesDoNotStart() {
  GamePlayScene scene;
  scene.guidedAccessReminderPending = true;
  scene.state->isPlaying = false;
  reminderTouches.clear();
  reminderTicks = 1000;
  queueReminderSwipe();
  scene.update(0);
  reminderTicks += 2000;
  scene.update(0);
  require(scene.attemptStarts == 0 && scene.guidedAccessReminderPending &&
              !scene.state->isPlaying && scene.recordedReplay.events.empty() &&
              !scene.modernReplayInputRecorder && reminderTouches.empty(),
          "four-finger swipes must be discarded without starting gameplay or replay capture");
}

void testGuidedAccessReminderStartup(std::string_view scenario) {
  GamePlayScene scene;
  scene.queueDeferred = true;
  scene.guidedAccessReminderPending = true;
  scene.state->isPlaying = false;
  reminderTouches.clear();
  reminderTicks = 1000;
  scene.update(0);
  require(scene.attemptStarts == 0 && scene.guidedAccessReminderPending,
          "inactive Guided Access must leave the reminder waiting");

  require(scene.chimePlays == 0, "inactive reminder must be silent");
  if (scenario == "dismiss" || scenario == "dismiss-background") {
    queueReminderSwipe();
    scene.options.guidedAccessReminderSkipped = true;
    if (scenario == "dismiss-background") {
      scene.onApplicationBackgroundChanged(true);
      scene.update(0);
      require(scene.attemptStarts == 0, "dismissal must respect background state");
      scene.onApplicationBackgroundChanged(false);
    }
    scene.update(0);
    require(scene.attemptStarts == 1 && !scene.guidedAccessReminderPending &&
                reminderTouches.empty(),
            "Skip this session starts immediately and discards all reminder touches");
    require(scene.chimePlays == 0, "Skip must not play the confirmation chime");
    scene.resetAttemptBoundaryForTest();
    require(scene.options.guidedAccessReminderSkipped,
            "Skip must survive retries in the same gameplay session");
    return;
  }

  scene.guidedAccessEnabled = true; // Polled status or notification starts a session.
  scene.update(0);
  require(scene.attemptStarts == 0 && scene.guidedAccessReminderPending &&
              scene.guidedAccessReminder.confirming(),
          "Guided Access begins confirmation without starting playback");
  reminderTicks += 500;
  scene.update(0);
  require(scene.chimePlays == 1, "activation plays once across repeated updates");
  if (scenario == "back") {
    scene.returnFromGuidedAccessReminder();
    require(scene.chimeReleases == 1, "Back releases the confirmation sound");
    reminderTicks += 2000;
    scene.update(0);
    scene.finishFrame();
    scene.finishFrame();
    require(scene.attemptStarts == 0 && scene.context.sceneManager->returns == 1,
            "Back during confirmation must cancel startup and return once");
    return;
  }
  if (scenario == "ended") {
    scene.guidedAccessEnabled = false;
    scene.update(0);
    reminderTicks += 2000;
    scene.update(0);
    require(scene.attemptStarts == 0 && !scene.guidedAccessReminder.confirming(),
            "ending Guided Access during confirmation must cancel startup");
    require(scene.chimeStops > 0, "ending Guided Access stops the chime");
    scene.guidedAccessEnabled = true;
    scene.update(0); // A new session needs its own animation and settling second.
  } else if (scenario == "background" || scenario == "native-background") {
    // UIKit can change lifecycle state after update, before deferred callbacks.
    scene.nativeBackground = true;
    scene.finishFrame();
    require(!scene.startedWhileNativeBackground,
            "confirmation must never start playback from deferred callbacks");
    scene.onApplicationBackgroundChanged(true);
    require(scene.chimeStops > 0, "backgrounding stops the chime");
    reminderTicks += 2000;
    scene.update(0);
    require(scene.attemptStarts == 0 && scene.recordedReplay.events.empty() &&
                !scene.modernReplayInputRecorder,
            "background time must not start gameplay or replay capture");
    scene.nativeBackground = false;
    scene.onApplicationBackgroundChanged(false);
    scene.update(0); // Restart the animation and settling delay after foregrounding.
  } else {
    reminderTicks -= 500; // Remaining checks are relative to the original start.
  }
  require(scene.chimePlays == (scenario == "ended" ? 2 : 1),
          "only a fresh activation replays the chime, not a foreground return");
  reminderTicks += 999;
  scene.update(0);
  require(scene.attemptStarts == 0 && !scene.state->isPlaying &&
              scene.recordedReplay.events.empty() && !scene.modernReplayInputRecorder,
          "audio and replay capture must remain stopped throughout confirmation");
  reminderTicks += 1;
  scene.update(0);
  require(scene.attemptStarts == 0 && scene.guidedAccessReminder.progress() == 1,
          "finishing the lock animation must leave a full extra second before playback");
  reminderTicks += 999;
  scene.update(0);
  require(scene.attemptStarts == 0 && !scene.state->isPlaying &&
              scene.recordedReplay.events.empty() && !scene.modernReplayInputRecorder,
          "audio and replay capture must remain stopped during the settling second");
  reminderTicks += 1;
  scene.update(0);
  require(scene.attemptStarts == 1 && scene.state->isPlaying &&
              !scene.guidedAccessReminderPending && !scene.reminderLayout.visible,
          "confirmation completes after animation plus one extra foreground second");
  scene.finishFrame();
  scene.guidedAccessEnabled = false;
  scene.update(0);
  require(scene.attemptStarts == 1 && !scene.guidedAccessReminderPending,
          "ending Guided Access during gameplay must not restart the reminder");
}

void testCourseStageReminder() {
  auto course = std::make_shared<CoursePlaySession>();
  course->entries.resize(4);
  for (std::size_t index = 0; index < course->entries.size(); ++index) {
    course->currentIndex = index;
    GamePlayScene scene;
    scene.options.courseSession = course;
    scene.context.settings.ipadGestureReminderEnabled = true;
    scene.resetAttemptBoundaryForTest();
    require(scene.guidedAccessReminderPending,
            "every course stage prompts when Guided Access is off");
    scene.guidedAccessEnabled = true;
    scene.resetAttemptBoundaryForTest();
    require(!scene.guidedAccessReminderPending,
            "stages do not prompt while Guided Access is already enabled");
    scene.guidedAccessEnabled = false;
    scene.options.guidedAccessReminderSkipped = true;
    scene.resetAttemptBoundaryForTest();
    require(!scene.guidedAccessReminderPending,
            "Skip this session suppresses the reminder at every course stage");
  }
}

void testReminderSkipSession() {
  for (const int mode : {0, 1, 2}) {
    const bool practice = mode != 0;
    GamePlayScene scene;
    scene.context.settings.ipadGestureReminderEnabled = true;
    scene.options.practiceMode = practice;
    if (mode == 2) {
      scene.options.practiceSession =
          std::make_shared<practice::Session>(practice::Configuration{});
    }
    scene.resetAttemptBoundaryForTest();
    require(scene.guidedAccessReminderPending, "fresh normal/practice session prompts");
    scene.options.guidedAccessReminderSkipped = true;
    scene.resetAttemptBoundaryForTest();
    require(!scene.guidedAccessReminderPending,
            "normal/practice retry must keep the session's Skip choice");
    scene.resetAttemptBoundaryForTest();
    require(!scene.guidedAccessReminderPending, "repeated retry remains skipped");
    GamePlayScene reopened;
    reopened.context.settings.ipadGestureReminderEnabled = true;
    reopened.options.practiceMode = practice;
    reopened.resetAttemptBoundaryForTest();
    require(reopened.guidedAccessReminderPending,
            "leaving and reopening normal/practice starts a fresh reminder session");
  }
}

void testLegacyLr2HellChargeInitialPassingBound() {
  for (const long long initialTime : {0LL, -1LL, 100LL}) {
    GamePlayScene scene;
    for (auto *measure : scene.chart->Measures) delete measure;
    scene.chart->Measures.clear();
    auto *measure = new bms_parser::Measure();
    auto *start = new bms_parser::TimeLine(8, false);
    auto *end = new bms_parser::TimeLine(8, false);
    start->Timing = std::max(0LL, initialTime);
    end->Timing = 1'000'000;
    auto *head = new bms_parser::LongNote(1, bms_parser::LongNoteType::HellChargeNote);
    auto *tail = new bms_parser::LongNote(1, bms_parser::LongNoteType::HellChargeNote);
    head->Tail = tail;
    tail->Head = head;
    head->IsPlayed = true;
    start->SetNote(0, head);
    end->SetNote(0, tail);
    measure->TimeLines = {start, end};
    scene.chart->Measures.push_back(measure);
    scene.rulesetPolicyBuild = gameplay::buildGameplayRulesetPolicy(
        scene.chart->Meta, {.ruleset = GameplayRuleset::LR2});
    scene.state = std::make_unique<RhythmState>(scene.chart, false, GameplayRuleset::LR2);
    scene.state->isPlaying = true;
    scene.lanePressed[0] = true;
    scene.resetHellChargeGaugeTracking(initialTime);
    scene.updateHellChargeGaugeForTest(300'001);
    require(scene.state->gaugeHistory.size() == (initialTime < 0 ? 1U : 0U),
            "legacy LR2 HCN passing excludes its initial sample, including time zero");
  }
}

void testLegacyLr2HellChargeOrdering() {
  for (const bool survival : {false, true}) {
    GamePlayScene scene;
    for (auto *measure : scene.chart->Measures) delete measure;
    scene.chart->Measures.clear();
    scene.chart->Meta.TotalNotes = 1000;
    scene.chart->Meta.Total = 1000;
    auto *measure = new bms_parser::Measure();
    for (int lane : {1, 0}) {
      auto *start = new bms_parser::TimeLine(8, false);
      auto *end = new bms_parser::TimeLine(8, false);
      start->Timing = lane == 1 ? 2'000'000 : 2'100'000;
      end->Timing = 4'000'000;
      auto *head = new bms_parser::LongNote(1, bms_parser::LongNoteType::HellChargeNote);
      auto *tail = new bms_parser::LongNote(1, bms_parser::LongNoteType::HellChargeNote);
      head->Tail = tail;
      tail->Head = head;
      head->IsPlayed = true;
      start->SetNote(lane, head);
      end->SetNote(lane, tail);
      measure->TimeLines.push_back(start);
      measure->TimeLines.push_back(end);
    }
    scene.chart->Measures.push_back(measure);
    scene.rulesetPolicyBuild = gameplay::buildGameplayRulesetPolicy(
        scene.chart->Meta, {.ruleset = GameplayRuleset::LR2});
    scene.state = std::make_unique<RhythmState>(scene.chart, false, GameplayRuleset::LR2);
    scene.state->isPlaying = true;
    scene.state->configureGauge(survival ? GaugeType::Hard : GaugeType::Normal,
                                GaugeAutoShiftMode::None);
    scene.state->setStartingGaugePercent(survival ? 2 : 100);
    scene.lanePressed[0] = !survival;
    scene.lanePressed[1] = survival;
    scene.lastHellChargeGaugeUpdateMicros = 2'100'000;
    scene.updateHellChargeGaugeForTest(2'800'000);
    require(scene.state->gaugeHistory.size() == 2 && !scene.state->isEnding,
            "legacy LR2 HCN commits one tick per lane before observing failure");
    if (!survival) {
      require(scene.state->currentGauge == 98.0F,
              "legacy LR2 HCN clips gain before higher-lane damage regardless of head order");
    }
  }
}

void testRetryRefreshesIndependentInputScope() {
  for (const int mode : {5, 7}) {
    GamePlayScene scene;
    scene.chart->Meta.KeyMode = mode;
    scene.chart->Meta.IsDP = false;
    scene.chart->Meta.TotalScratchNotes = 0;
    scene.chart->Meta.TotalBackSpinNotes = 0;
    scene.ownedInputHandler = std::make_unique<FixtureInput>();
    scene.resetAttemptBoundaryForTest();
    require(scene.ownedInputHandler->activeScopes == makeGameplayInputScopes(mode),
            "disabled scratchless policy keeps canonical input bindings on retry");
    scene.scratchlessAllowed = true;
    scene.resetAttemptBoundaryForTest();
    require(scene.ownedInputHandler->activeScopes == makeGameplayInputScopes(-mode),
            "actual retry boundary selects independent scratchless bindings");
    scene.chart->Meta.TotalScratchNotes = 1;
    scene.resetAttemptBoundaryForTest();
    require(scene.ownedInputHandler->activeScopes == makeGameplayInputScopes(mode),
            "actual retry boundary switches bindings when scratch content appears");
  }
}

void testDeferredTouchPumpWithRealtimeAuthority() {
  for (const bool android : {false, true}) {
    fixtureAndroid = android;
    GamePlayScene scene;
    FixtureInput input;
    scene.inputHandler = &input;
    scene.realtimeGameplaySession = std::make_unique<FixtureRealtimeSession>();
    scene.realtimeGameplaySession->worker = std::make_unique<FixtureWorker>();
    // A paused state returns after the real input-drain boundary.
    scene.state->isPlaying = false;
    scene.update(0.0F);
    require(input.touchPumps == 1 && scene.touchPumpsAtCommandDrain == 1,
            "Desktop and Android deferred touches must be delivered before realtime commands drain");
  }
  fixtureAndroid = false;
}

void testAndroidBackgroundReleasesHeldPhysicalInputWithoutPause() {
 for (int platform = 0; platform < 3; ++platform) {
  fixtureAndroid = platform == 0;
  fixtureIos = platform == 1;
  GamePlayScene scene;
  FixtureInput input;
  scene.inputHandler = &input;
  scene.realtimeGameplaySession = std::make_unique<FixtureRealtimeSession>();
  scene.realtimeGameplaySession->worker = std::make_unique<FixtureWorker>();
  scene.realtimeGameplaySession->uiTouchCaptured = true;
  const input::PhysicalControl key{.deviceId = "keyboard",
      .deviceClass = input::DeviceClass::Keyboard,
      .kind = input::ControlKind::Key, .index = 4};
  InputProfile profile;
  profile.bindings.push_back({.id = "background-key", .scope = {1, 7},
      .action = {.kind = input::LogicalActionKind::Lane, .lane = 0}, .control = key});
  std::vector<input::RealtimePhysicalInputTransition> transitions;
  auto &router = scene.realtimeGameplaySession->physicalInputRouter;
  router = std::make_unique<input::RealtimePhysicalInputRouter>(
      profile, makeGameplayInputScopes(7), [&](const auto &transition) {
        transitions.push_back(transition);
        return true;
      });
  auto &gate = scene.realtimeGameplaySession->androidPhysicalInputGate;
  gate = std::make_unique<input::AndroidRealtimeInputGate>(*router);
  if (fixtureAndroid) gate->setEnabled(true, 100);
  else router->setGameplayEnabled(true, 100);
  if (fixtureAndroid) gate->consume({.control = key, .rawValue = 1, .normalizedValue = 1}, 200);
  else router->consume({.control = key, .rawValue = 1, .normalizedValue = 1}, 200);
  input.pendingTouches = 1;
  input.dragOwned = true;
  scene.startButtonPressed = scene.selectButtonPressed = true;
  scene.realtimeGameplaySession->inputCommands.tryPush({});
  scene.realtimeGameplaySession->startSelectInputs.tryPush({});
  scene.clock = 300;
  scene.onApplicationBackgroundChanged(true);
  require(!(fixtureAndroid || fixtureIos) || (!scene.realtimeGameplaySession->uiTouchCaptured &&
              scene.realtimeGameplaySession->uiTouchCancellations == 1),
          "Mobile backgrounding cancels native UI captures before background events are dropped");
  require(transitions.size() == 2 && transitions.back().type ==
              input::RealtimePhysicalInputTransitionType::Release &&
              transitions.back().hasReplayControl &&
              transitions.back().steadyTimestampMicros == 300,
          "Background entry records an ordinary held-key release at the lifecycle boundary");
  require(!scene.context.jukebox.isPaused() && input.background &&
              input.pendingTouches == 0 && !input.dragOwned && input.inputCancellations == 1,
          "Lifecycle cancellation retires legacy pointers without pausing playback");
  input::LogicalInputTransition pendingCommand;
  gameplay::StartSelectControlInput pendingControl;
  require(!scene.startButtonPressed && !scene.selectButtonPressed &&
              !scene.realtimeGameplaySession->inputCommands.tryPop(pendingCommand) &&
              !scene.realtimeGameplaySession->startSelectInputs.tryPop(pendingControl),
          "background entry clears queued Start/Select commands on every platform");
  scene.realtimeGameplaySession->pendingUiTouches = 1;
  scene.onApplicationBackgroundChanged(false);
  require(!(fixtureAndroid || fixtureIos) || (scene.realtimeGameplaySession->pendingUiTouches == 0 &&
              scene.realtimeGameplaySession->uiTouchCancellations >= 2),
          "foregrounding discards a new UI Down that arrived while backgrounded");
  require(!input.background && transitions.size() == 2,
          "foregrounding does not re-press cancelled physical inputs");
  scene.context.jukebox.paused = true;
  FixturePauseView pauseMenu;
  pauseMenu.setVisible(true);
  scene.pauseLayout = &pauseMenu;
  scene.onApplicationBackgroundChanged(true);
  scene.onApplicationBackgroundChanged(false);
  require(scene.context.jukebox.isPaused() && pauseMenu.getVisible(),
          "a user pause survives background and foreground input cleanup");
  fixtureAndroid = false;
  fixtureIos = false;
 }
 for (const bool paused : {false, true}) {
  GamePlayScene legacy;
  FixtureInput input;
  legacy.inputHandler = &input;
  input.pendingTouches = 2; input.dragOwned = true;
  legacy.context.jukebox.paused = paused;
  legacy.onApplicationBackgroundChanged(true);
  require(legacy.controlSettingsFlushes == 1, "background entry flushes pending control settings");
  require(input.background && input.inputCancellations == 1 && input.pendingTouches == 0 && !input.dragOwned && legacy.context.jukebox.isPaused() == paused,
          "legacy background entry must cancel input without changing explicit playback state");
 }
}

void testFallbackWaitsForLongLatePoorWindow() {
  for (const bool background : {false, true}) {
    GamePlayScene scene;
    scene.useProductionJudging = true;
    scene.chart->Meta.Rank = 3000;
    scene.chart->Meta.RankType = bms_parser::JudgeRankType::DefExRank;
    scene.rulesetPolicyBuild = gameplay::buildGameplayRulesetPolicy(
        scene.chart->Meta, {.ruleset = GameplayRuleset::Beatoraja, .sourceRank = 3000});
    scene.latePoorTiming = scene.rulesetPolicyBuild.policy->judge.automaticPoorLateMicros();
    scene.state->configureGauge(GaugeType::Hazard, GaugeAutoShiftMode::None);
    scene.sourcePlaytime = 8'000;
    const auto tick = [&](long long time) {
      scene.context.jukebox.time = time;
      if (background) scene.updateWhileBackgrounded();
      else scene.update(0.0F);
    };
    tick(8'002'000);
    require(!scene.state->isEnding && !scene.context.jukebox.isPaused() &&
                scene.state->judgeCount[Poor] == 0,
            "the source margin cannot cut off a pending fallback judgement");
    tick(3'000'000 + scene.latePoorTiming + 1);
    require(scene.state->judgeCount[Poor] == 1 && scene.state->activeGaugeFailed() &&
                scene.state->isEnding != background,
            "a late fallback HAZARD miss fails even after the source margin");
  }
}

void testBackgroundSameTickFailureStopsScoring() {
  for (const bool background : {false, true}) {
    GamePlayScene scene;
    scene.useProductionJudging = true;
    scene.rulesetPolicyBuild = gameplay::buildGameplayRulesetPolicy(scene.chart->Meta, {});
    scene.state->configureGauge(GaugeType::Hard, GaugeAutoShiftMode::None);
    scene.state->setStartingGaugePercent(1);
    scene.context.jukebox.time = 4'000'000;
    if (background) scene.updateWhileBackgrounded();
    else scene.update(0.0F);
    require(scene.state->judgeCount[Poor] == 1 && scene.recordedReplay.events.size() == 1,
            "the first survival failure stops same-tick overdue-note scoring and replay capture");
    require(scene.state->isEnding != background && scene.transitions == (background ? 0 : 1),
            "only result presentation is deferred by a background failure");
    if (background) {
      scene.update(0.0F);
      require(scene.state->isEnding && scene.transitions == 1 &&
                  scene.state->judgeCount[Poor] == 1 && scene.recordedReplay.events.size() == 1,
              "foreground finalizes the latched failure without judging another note");
    }
  }
}

void testMaterializedWatchState(std::string_view test) {
  const bool hazard = test == "hazard";
  const bool mine = test == "mine";
  const bool scratch = test == "scratch";
  const bool hold = test == "hold";
  const bool pms = test.starts_with("pms");
  const bool tail = test == "pms-tail";
  const bool normal = test == "pms-tap";
  const auto ruleset = hazard || scratch ? GameplayRuleset::LR2 : GameplayRuleset::Beatoraja;
  const auto gauge = hazard ? GaugeType::Hazard : GaugeType::Normal;
  GamePlayScene scene;
  auto &chart = *scene.chart;
  auto &meta = chart.Meta;
  meta.KeyMode = pms ? 9 : 7;
  meta.PlayLength = 3'000'000;
  meta.TotalLength = 4'000'000;
  auto *measure = chart.Measures.front();
  auto &lines = measure->TimeLines;
  for (auto *line : lines) {
    line->Notes.resize(pms ? 9 : 8);
    line->InvisibleNotes.resize(pms ? 9 : 8);
    line->LandmineNotes.resize(pms ? 9 : 8);
  }
  auto row = [&](long long t) {
    auto *r = new bms_parser::TimeLine(pms ? 9 : 8, false);
    r->Timing = t;
    lines.push_back(r);
    return r;
  };
  replay::ReplayChartDocument doc;
  doc.timeBounds.completionSongTimeMicros = 8'000'000;
  auto key = [&](int lane, long long t, bool down,
                 replay::LogicalControlKind kind = replay::LogicalControlKind::Lane) {
    doc.playback.input.push_back({.songTimeMicros = t, .control = {.kind = kind, .lane = lane},
                                  .pressed = down});
  };
  constexpr long long inspect = 1'600'000;
  int inspectLane = 1;
  if (mine) {
    row(1'000'000)->SetNote(1, new bms_parser::Note(2));
    row(1'350'000)->SetLandmineNote(1, new bms_parser::LandmineNote(30));
    meta.TotalLandmineNotes = 1;
    ++meta.TotalNotes;
    key(1, 1'000'000, true);
    key(1, 1'500'000, false);
  } else if (hazard) {
    row(1'000'000)->SetNote(1, new bms_parser::Note(2));
    row(1'150'000)->SetNote(0, new bms_parser::Note(3));
    meta.TotalNotes += 2;
    key(0, 1'000'000, true);
    key(1, 1'000'000, true);
  } else if (scratch) {
    row(1'000'000)->SetNote(7, new bms_parser::Note(2));
    row(1'250'000)->SetNote(7, new bms_parser::Note(3));
    meta.TotalNotes += 2;
    meta.TotalScratchNotes = 2;
    inspectLane = 7;
    key(-1, 1'000'000, true, replay::LogicalControlKind::ScratchClockwise);
    key(-1, 1'250'000, true, replay::LogicalControlKind::ScratchCounterClockwise);
    key(-1, 1'300'000, false, replay::LogicalControlKind::ScratchClockwise);
    key(-1, 1'900'000, false, replay::LogicalControlKind::ScratchCounterClockwise);
  } else {
    if (normal) {
      row(1'000'000)->SetNote(1, new bms_parser::Note(2));
    } else {
      const auto type = tail ? bms_parser::LongNoteType::ChargeNote : bms_parser::LongNoteType::LongNote;
      auto *head = new bms_parser::LongNote(2, type);
      auto *end = new bms_parser::LongNote(3, type);
      head->Tail = end;
      end->Head = head;
      row(1'000'000)->SetNote(1, head);
      row(1'500'000)->SetNote(1, end);
      meta.TotalLongNotes = 1;
      if (tail) ++meta.TotalNotes;
    }
    ++meta.TotalNotes;
    if (pms && !tail) {
      key(1, 850'000, true);
      key(1, 860'000, false);
    }
    key(1, 1'000'000, true);
    key(1, hold ? 1'900'000 : tail ? 1'250'000 : 1'500'000, false);
  }
  std::ranges::sort(lines, {}, &bms_parser::TimeLine::Timing);
  scene.useProductionJudging = true;
  scene.options.ruleset = ruleset;
  scene.options.gaugeType = gauge;
  scene.options.longNoteMode = 1;
  scene.options.inputDeviceCategories = {InputDeviceCategory::Keyboard};
  scene.rulesetPolicyBuild = gameplay::buildGameplayRulesetPolicy(meta,
      {.ruleset = ruleset, .sourceRank = meta.Rank});
  require(scene.rulesetPolicyBuild.built(), "policy");
  auto &policy = *scene.rulesetPolicyBuild.policy;
  scene.state = std::make_unique<RhythmState>(&chart, false, policy.gauge);
  scene.state->configureGauge(gauge, GaugeAutoShiftMode::None);
  scene.state->isPlaying = true;
  const auto proof = captureScoreProvenanceAtPlayStart(scene.options, meta, policy);
  std::string diagnostic;
  const auto setup = replay::captureLocalReplaySetup(
      {.chart = {meta.MD5, meta.SHA256, meta.KeyMode}, .longNoteMode = 1}, proof, diagnostic);
  require(setup.has_value(), diagnostic);
  doc.playback.setup = *setup;
  require(replay::validateReplayPlayback(doc.playback, replay::ReplaySetupSource::LocalCapture,
                                         doc.timeBounds).valid(), "valid input");
  const auto zero = result_persistence::captureModernChartResult(
      "123e4567-e89b-42d3-a456-426614174000", meta, *scene.state, proof, 1,
      1'700'000'000'123LL, diagnostic);
  require(zero.has_value(), diagnostic);
  const auto derive = replay::ReplayPlaybackMaterializer::materializeForConsumers(doc, *zero, chart);
  require(derive.judgedResult.has_value(), derive.diagnostic);
  const auto replay = replay::ReplayPlaybackMaterializer::materializeForConsumers(
      doc, *derive.judgedResult, chart);
  require(replay.playable() && replay.matched(), replay.diagnostic);
  scene.options.replayData = replay.replayData;
  scene.buildReplayNoteLookup();
  scene.lanePressed[inspectLane] = false;
  auto &s = *scene.state;
  const auto &r = *replay.judgedResult;
  if (pms && !tail) {
    scene.context.jukebox.time = 850'000;
    scene.processReplayEvents(850'000);
    require(!lines.front()->Notes[1]->IsPlayed && s.judgeCount[Bad] == 1,
            "a recoverable PMS BAD scores once without consuming the tap or long head");
  }
  scene.context.jukebox.time = inspect;
  scene.processReplayEvents(inspect);
  if (hold || scratch)
    require(scene.lanePressed.at(inspectLane), "logical release retains a physically held lane");
  if (hazard)
    require(s.isEnding && s.getScore() == 2 && s.stagePassedNotes == 2,
            "a simultaneous LR2 hazard failure resolves after the entire input update");
  scene.context.jukebox.time = 8'000'000;
  scene.processReplayEvents(8'000'000);
  if (hold || scratch)
    require(!scene.lanePressed.at(inspectLane), "last physical lift releases the replay lane");
  require(r.score.score == s.getScore() && r.score.bad == s.judgeCount[Bad] &&
              replay.replayData->resultPassedNotes == s.stagePassedNotes,
          "watch judgments and consumed identities match materialization");
  require(r.adoptedGaugeHistory == s.gaugeHistoryFor(gauge) &&
              replay.finalGaugeState->gaugeValues == s.gaugeValues,
          "watch preserves every gauge value and the original samples");
}

void testBackgroundFailureLatchReplayAndHcnBoundaries() {
  for (const bool recordedAbort : {false, true}) {
    GamePlayScene watch;
    watch.useProductionJudging = true;
    watch.state->configureGauge(GaugeType::Hard, GaugeAutoShiftMode::None);
    watch.state->setStartingGaugePercent(1);
    auto replay = std::make_shared<ReplayData>();
    for (const auto timing : {2'000'000LL, 3'000'000LL}) {
      replay->events.push_back({.action = ReplayEventAction::Miss, .lane = 0,
          .noteTimeMicros = timing, .songTimeMicros = 4'000'000,
          .judgeTimeMicros = 4'000'000, .judgement = Poor, .diffMicros = 200'000,
          .gauge = 0, .gaugeType = GaugeType::Hard});
    }
    if (recordedAbort) replay->abortedAtSongTimeMicros = 5'000'000;
    watch.options.replayData = replay;
    watch.buildReplayNoteLookup();
    watch.advancingGameplayInBackground = true;
    watch.processReplayEvents(4'000'000);
    require(watch.replayEventCursor == (recordedAbort ? 2 : 1) &&
                watch.state->judgeCount[Poor] == (recordedAbort ? 2 : 1) &&
                watch.backgroundGaugeFailurePending != recordedAbort &&
                !watch.state->isEnding && watch.transitions == 0,
            "Watch stops at failure, except when its recorded abort remains authoritative");
  }

  GamePlayScene hcn;
  hcn.useProductionJudging = true;
  for (auto *measure : hcn.chart->Measures) delete measure;
  hcn.chart->Measures.clear();
  auto *measure = new bms_parser::Measure();
  auto *start = new bms_parser::TimeLine(8, false);
  auto *end = new bms_parser::TimeLine(8, false);
  start->Timing = 0;
  end->Timing = 4'000'000;
  for (int lane = 0; lane < 2; ++lane) {
    auto *head = new bms_parser::LongNote(1, bms_parser::LongNoteType::HellChargeNote);
    auto *tail = new bms_parser::LongNote(1, bms_parser::LongNoteType::HellChargeNote);
    head->Tail = tail;
    tail->Head = head;
    head->IsPlayed = true;
    start->SetNote(lane, head);
    end->SetNote(lane, tail);
  }
  measure->TimeLines = {start, end};
  hcn.chart->Measures.push_back(measure);
  hcn.rulesetPolicyBuild = gameplay::buildGameplayRulesetPolicy(
      hcn.chart->Meta, {.ruleset = GameplayRuleset::Beatoraja});
  hcn.state = std::make_unique<RhythmState>(hcn.chart, false, GameplayRuleset::Beatoraja);
  hcn.state->isPlaying = true;
  hcn.state->configureGauge(GaugeType::Hard, GaugeAutoShiftMode::None);
  hcn.state->setStartingGaugePercent(1);
  hcn.advancingGameplayInBackground = true;
  hcn.updateHellChargeGaugeForTest(1'000'000);
  require(hcn.backgroundGaugeFailurePending && hcn.recordedReplay.events.size() == 1 &&
              hcn.state->gaugeHistory.size() == 1 && !hcn.state->isEnding,
          "non-LR2 HCN catch-up stops both additional ticks and lanes at its first failure");
  hcn.advancingGameplayInBackground = false;
  hcn.useProductionResetBoundary = true;
  hcn.reset();
  require(!hcn.backgroundGaugeFailurePending,
          "a new attempt clears the deferred background failure latch");
  hcn.onJudgeFromProduction(JudgeResult(PGreat, 0), hcn.judgeEventClock(1), false, nullptr);
  require(hcn.state->judgeCount[PGreat] == 1,
          "fresh-attempt scoring is not blocked by a previous background failure");
}

void testBackgroundFinalTimelineFailureWinsOverPracticeLoop() {
  GamePlayScene scene;
  scene.state->configureGauge(GaugeType::Hard, GaugeAutoShiftMode::None);
  practice::Configuration configuration;
  configuration.endMicros = 8'000'000;
  configuration.loop = true;
  scene.options.practiceSession = std::make_shared<practice::Session>(configuration);
  scene.options.practiceSession->beginAttempt();
  scene.onTimelineAdvance = [&] {
    scene.state->applyGaugeDelta(-100);
    scene.state->passedMeasureCount = scene.chart->Measures.size();
  };
  scene.context.jukebox.time = 1'000'000;
  scene.updateWhileBackgrounded();
  require(scene.state->activeGaugeFailed() && scene.context.jukebox.isPaused() &&
              !scene.state->isEnding && scene.transitions == 0 && scene.resets == 0,
          "background final timeline defers its failed terminal without restarting practice");
  scene.update(0.0F);
  require(scene.state->isEnding && scene.transitions == 1 && scene.resets == 0,
          "foreground gives a failed final timeline priority over practice loop completion");
}

void testMobileRealtimePauseResumeDiscardsDeferredTouches(bool ios) {
  fixtureIos = ios;
  fixtureAndroid = !ios;
  GamePlayScene scene;
  FixtureInput input;
  scene.inputHandler = &input;
  scene.realtimeGameplaySession = std::make_unique<FixtureRealtimeSession>();
  scene.realtimeGameplaySession->worker = std::make_unique<FixtureWorker>();
  scene.realtimeGameplaySession->uiTouchCaptured = true;
  input.pendingTouches = 2;
  input.dragOwned = true;
  scene.showPauseMenu(true);
  require(!(fixtureAndroid || fixtureIos) || (!scene.realtimeGameplaySession->uiTouchCaptured &&
              scene.realtimeGameplaySession->uiTouchCancellations == 1),
          "pausing cancels existing native UI captures before showing the pause menu");
  require(input.touchDiscards == 1 && input.pendingTouches == 0 && !input.dragOwned,
          "pausing active realtime gameplay discards queued touches and owned drags");
  input.pendingTouches = 2; // Resume-button Down/Up queued by the Java watcher.
  input.dragOwned = true;
  scene.closePauseMenu();
  input.pumpPendingTouchEvents();
  require(input.touchDiscards == 2 && input.pumpedTouches == 0 && !input.dragOwned,
          "Resume touch cannot enter the lane beneath the dismissed pause overlay");
  fixtureAndroid = false;
  fixtureIos = false;
}

void testBackgroundGameplayProgress() {
  GamePlayScene scene;
  scene.context.jukebox.time = 500'000;
  require(scene.continuesAudioInBackground(), "running gameplay keeps audio active");
  scene.updateWhileBackgrounded();
  require(scene.backgroundTimelineTicks == 1 &&
              scene.lastBackgroundTimelineTime == 500'000 && scene.transitions == 0,
          "legacy gameplay advances without rendering or result transitions");
  scene.context.jukebox.time = 900'000;
  scene.updateWhileBackgrounded();
  require(scene.lastBackgroundTimelineTime == 900'000,
          "background chart time follows the continuing audio clock");
  scene.context.jukebox.paused = true;
  scene.updateWhileBackgrounded();
  require(!scene.continuesAudioInBackground() && scene.backgroundTimelineTicks == 2,
          "backgrounding preserves explicit user pause");
  scene.context.jukebox.paused = false;
  scene.playbackInitializationFailed = true;
  require(!scene.continuesAudioInBackground(), "failed playback cannot run in background");
  scene.playbackInitializationFailed = false;
  scene.practiceMenuActive = true;
  require(!scene.continuesAudioInBackground(), "practice setup is not active gameplay");
  scene.practiceMenuActive = false;
  scene.state->stagePassedNotes = scene.chart->Meta.TotalNotes;
  scene.sourcePlaytime = 1;
  scene.updateWhileBackgrounded();
  require(scene.transitions == 0 && !scene.state->isEnding,
          "chart completion remains pending until a foreground update");

  require(scene.context.jukebox.isPaused(),
          "a naturally completed background chart retires audio without a pause overlay");

  GamePlayScene practiceScene;
  practice::Configuration configuration;
  configuration.endMicros = 700'000;
  configuration.loop = true;
  practiceScene.options.practiceSession = std::make_shared<practice::Session>(configuration);
  practiceScene.options.practiceSession->beginAttempt();
  practiceScene.context.jukebox.time = 800'000;
  practiceScene.updateWhileBackgrounded();
  require(practiceScene.context.jukebox.isPaused() &&
              practiceScene.lastBackgroundTimelineTime == 699'999 &&
              practiceScene.options.practiceSession->completedAttempts().empty() &&
              practiceScene.transitions == 0,
          "practice judges through its endpoint and defers loop resource reset to foreground");

  GamePlayScene realtime;
  realtime.realtimeGameplaySession = std::make_unique<FixtureRealtimeSession>();
  realtime.realtimeGameplaySession->worker = std::make_unique<FixtureWorker>();
  realtime.updateWhileBackgrounded();
  require(!realtime.context.jukebox.isPaused() && realtime.backgroundTimelineTicks == 0,
          "realtime gameplay keeps its worker authority without a second main-thread timeline tick");
  realtime.realtimeGameplaySession->worker->snapshot.terminalReason =
      gameplay::GameplayTerminalReason::SurvivalGaugeFailed;
  realtime.updateWhileBackgrounded();
  require(realtime.context.jukebox.isPaused() && realtime.transitions == 0,
          "realtime terminal audio stops without creating result UI in background");

  GamePlayScene watch;
  auto replay = std::make_shared<ReplayData>();
  replay->abortedAtSongTimeMicros = 700'000;
  replay->events.push_back({.action = ReplayEventAction::Press, .lane = 0,
                           .songTimeMicros = 600'000});
  watch.options.replayData = replay;
  watch.context.jukebox.time = 900'000;
  watch.updateWhileBackgrounded();
  require(watch.replayEventCursor == 1 && !watch.state->isEnding &&
              watch.transitions == 0 && watch.lastBackgroundTimelineTime == 700'000,
          "Watch consumes replay input while deferring its terminal action");
}

void testLegacyMissedHcnPreview() {
  for (bool preview : {false, true}) {
    GamePlayScene scene;
    auto &timelines = scene.chart->Measures.front()->TimeLines;
    auto *head = new bms_parser::LongNote(1, bms_parser::LongNoteType::HellChargeNote);
    auto *tail = new bms_parser::LongNote(bms_parser::Parser::NoWav, bms_parser::LongNoteType::HellChargeNote);
    head->Tail = tail; tail->Head = head;
    delete timelines[0]->Notes[0]; delete timelines[1]->Notes[0];
    timelines[0]->Timing = 1'000'000;
    timelines[0]->SetNote(0, head); timelines[1]->SetNote(0, tail);
    scene.chart->Meta.TotalLongNotes = 1;
    scene.rulesetPolicyBuild = gameplay::buildGameplayRulesetPolicy(scene.chart->Meta,
        {.ruleset = GameplayRuleset::LR2});
    RhythmLaneInputController controller(scene.chart, nullptr, scene.lanePressed,
        scene.rulesetPolicyBuild.policy->judge);
    scene.laneInputController = &controller;
    scene.context.jukebox.allowLiveKeysounds = true;
    if (preview) {
      const auto start = scene.laneInputController->pressLane(0, {.songTimeMicros = 500'000});
      require(start.keySoundNote == head, "legacy early input previews HCN head");
      scene.context.jukebox.playKeySound(head->Wav, reinterpret_cast<std::uintptr_t>(head));
      scene.laneInputController->releaseLane(0, {.songTimeMicros = 600'000});
    }
    scene.checkPassedTimelineFromProduction(1'300'000);
    require(scene.context.jukebox.voiceGains.size() == (preview ? 1 : 0) &&
                (!preview || scene.context.jukebox.voiceGains.back().second == 0),
            "legacy missed head mutes its earlier preview only");
    const auto rehold = scene.laneInputController->pressLane(0, {.songTimeMicros = 1'600'000});
    const auto release = scene.laneInputController->releaseLane(0, {.songTimeMicros = 1'700'000});
    require(rehold.keySoundNote == nullptr && release.keySoundNote == nullptr &&
                rehold.gainNote == (preview ? head : nullptr) &&
                release.gainNote == (preview ? head : nullptr) &&
                (!preview || (rehold.keysoundGain == 1 && release.keysoundGain == 0)),
            "legacy resolved-miss HCN rehold/lift controls preview without new audio");
    require(scene.state->judgeCount[Poor] == 2,
            "missed HCN audio does not change its two miss judgements");
  }
}

void testLegacyMineKeysoundOnlyOnDetonation() {
  for (const bool pressed : {false, true}) {
    for (const bool autoKeySound : {false, true}) {
      GamePlayScene scene;
      auto *timeline = new bms_parser::TimeLine(8, false);
      timeline->Timing = 1'000'000;
      auto *mine = new bms_parser::LandmineNote(4);
      mine->Wav = 42;
      timeline->SetLandmineNote(1, mine);
      scene.chart->Measures.front()->TimeLines.insert(
          scene.chart->Measures.front()->TimeLines.begin(), timeline);
      scene.options.autoKeySound = autoKeySound;
      scene.context.jukebox.allowLiveKeysounds = true;
      scene.lanePressed[1] = pressed;
      const auto gaugeBefore = scene.state->currentGauge;
      scene.checkPassedTimelineFromProduction(1'000'001);
      scene.checkPassedTimelineFromProduction(1'000'002);
      require(scene.context.jukebox.keysounds ==
                  (pressed && !autoKeySound ? std::vector<int>{42} : std::vector<int>{}),
              "legacy mine emits one authored keysound only on detonation with manual keysounds enabled");
      require(mine->IsDead && mine->IsPlayed == pressed &&
                  scene.state->currentGauge == gaugeBefore - (pressed ? 4 : 0),
              "legacy mine audio preserves damage and expiry");
    }
  }
}

void testCompletionCuesUseGameplaySfx() {
  using completion_celebration::Achievement;
  int index = 0;
  for (const auto achievement : {Achievement::FullCombo, Achievement::Perfect, Achievement::Max}) {
    GamePlayScene scene;
    scene.context.settings.audioVideo.audio.masterVolume = 0.25F;
    scene.capturedPlayfieldVisualState.completionCelebration = {achievement, 1000};
    scene.capturedPlayfieldVisualState.clock.visualTimeMicros = 1000;
    scene.playCompletionSound(true);
    require(scene.context.systemSounds.plays == 1 &&
                scene.context.systemSounds.lastSound == *scene.completionSounds[index++] &&
                scene.context.systemSounds.gain == 1.0F &&
                scene.context.systemSounds.bus == audio::Bus::GameplaySfx,
            "each completion cue routes to gameplay SFX with master applied only by mixer");
    scene.playCompletionSound(true);
    require(scene.context.systemSounds.plays == 1,
            "routing preserves one cue per completion");
  }
}

void testAutomaticRetryCue() {
  for (const bool reshuffle : {false, true}) {
    GamePlayScene scene;
    scene.quickRetryTargets.score = 5; // Two notes can earn at most four EX points.
    scene.quickRetryNewPattern = reshuffle;
    scene.queueDeferred = true;
    scene.context.jukebox.paused = true;
    require(!scene.retryIfTargetsUnreachable() && scene.context.systemSounds.plays == 0,
            "paused gameplay does not trigger automatic retry feedback");
    scene.context.jukebox.paused = false;
    require(scene.retryIfTargetsUnreachable() && scene.context.systemSounds.plays == 1,
            "automatic Keep and Reshuffle each trigger a cue immediately");
    require(scene.context.quickRetryFeedback.reason == "GOAL SCORE UNREACHABLE",
            "automatic Keep and Reshuffle retain the failed target reason before reset");
    require(scene.retryIfTargetsUnreachable() && scene.context.systemSounds.plays == 1,
            "a pending retry never retriggers the cue");
    require(reshuffle ? scene.reshuffles == 1 : scene.deferred.size() == 1,
            "feedback preserves the existing retry scheduling");
  }
  for (const float volume : {0.0F, 0.25F, 1.0F}) {
    GamePlayScene scene;
    scene.clock = 1234;
    scene.context.settings.audioVideo.audio.masterVolume = volume;
    scene.playQuickRetryFeedback();
    require(scene.context.systemSounds.gain == 1.0F &&
                scene.context.systemSounds.bus == audio::Bus::GameplaySfx,
            "retry cue uses gameplay SFX so the mixer applies master exactly once");
    require(scene.context.quickRetryFeedback.startedMicros == 1234,
            "visual cue still starts when audio is muted");
  }
  GamePlayScene manual;
  manual.restartCurrentPattern();
  require(manual.context.systemSounds.plays == 0, "manual retry stays silent");
}

int main(int argc, char **argv) {
  testGameplayEndPreservesHeldLaneBeams();
  testResultFadeKeepsNativeInputAndCapturedResult();
  testCompletionCuesUseGameplaySfx();
  testAutomaticRetryCue();
  testLegacyMissedHcnPreview();
  testLegacyMineKeysoundOnlyOnDetonation();
  testLegacyLongNoteTimingSamples();
  testReplayDeferredLongHeadScoreProjection();
  testPmsReplayNonvanishingBadKeepsLongHeadScorePotential();
  testReplaySuppressedFinalMissFinishes();
  testStoppedRealtimeRetryProjectionRemainsAuthoritative();
  testRealtimeTimingSamplesFollowInputEvents();
  for (const bool ios : {false, true}) {
    fixtureIos = ios;
    fixtureAndroid = !ios;
    testInputRecoveryKeepsPlaybackRunning(true);
    testLegacyOverflowPreservesPlayback();
  }
  fixtureIos = fixtureAndroid = false;
  if (argc > 1 && std::string_view(argv[1]) == "mobile-overflow") {
    testAndroidBackgroundReleasesHeldPhysicalInputWithoutPause();
    testBackgroundGameplayProgress();
    return 0;
  }
  if (argc > 1 && std::string_view(argv[1]) == "background-same-tick-failure") {
    testFallbackWaitsForLongLatePoorWindow();
    testBackgroundSameTickFailureStopsScoring();
    testBackgroundFailureLatchReplayAndHcnBoundaries();
    return 0;
  }
  for (auto test : {"pms-head", "pms-tap", "pms-tail", "hold", "scratch", "mine", "hazard"})
    testMaterializedWatchState(test);
  testFallbackWaitsForLongLatePoorWindow();
  testBackgroundSameTickFailureStopsScoring();
  testBackgroundFailureLatchReplayAndHcnBoundaries();
  if (argc > 1 && std::string_view(argv[1]) == "background-final-failure") {
    testBackgroundFinalTimelineFailureWinsOverPracticeLoop();
    return 0;
  }
  if (argc > 1 && std::string_view(argv[1]) == "android-resume-touch") {
    testMobileRealtimePauseResumeDiscardsDeferredTouches(false);
  testMobileRealtimePauseResumeDiscardsDeferredTouches(true);
    return 0;
  }
  testBackgroundFinalTimelineFailureWinsOverPracticeLoop();
  testMobileRealtimePauseResumeDiscardsDeferredTouches(false);
  testMobileRealtimePauseResumeDiscardsDeferredTouches(true);
  testBackgroundGameplayProgress();
  testAndroidBackgroundReleasesHeldPhysicalInputWithoutPause();
  testDeferredTouchPumpWithRealtimeAuthority();
  testRetryRefreshesIndependentInputScope();
  testLegacyLr2HellChargeInitialPassingBound();
  testLegacyLr2HellChargeOrdering();
  if (argc > 1 && std::string_view(argv[1]) == "course-club-mode") {
    testCourseContinuationPreservesClubMode();
    return 0;
  }
  if (argc > 2 && std::string_view(argv[1]) == "guided-access") {
    testGuidedAccessReminderStartup(argv[2]);
    return 0;
  }
  testCourseStageReminder();
  testReminderSkipSession();
  testReminderSwipesDoNotStart();
  for (const auto scenario : {"started", "background", "native-background", "ended",
                              "back", "dismiss", "dismiss-background"}) {
    testGuidedAccessReminderStartup(scenario);
  }
  testNativeFailureClearsHeldAndQueuedScratchCommands();
  testNativeFailureRacingExplicitResumeDoesNotPauseAgain();
  testInputRecoveryKeepsPlaybackRunning();
  if (argc > 1 && std::string_view(argv[1]) == "pause-penalty") {
    testPausePenaltyAndFreshAttemptBoundary();
    testPauseAfterEarlyJudgmentDisqualifiesIr();
    testPauseOnlyPenalizesUnfinishedNotePlay();
    testPausePenaltyIncludesRemainingMinesAndLongNoteGaugeEffects();
    return 0;
  }
  if (argc > 1 && std::string_view(argv[1]) == "partial-course-retry-same") {
    testPartialCourseRetrySameRestoresSavedOptions(argc > 2 ? argv[2] : "all");
    return 0;
  }
  if (argc > 2 && std::string_view(argv[1]) == "dp-flip") {
    testActualDoublePlayFlipPreparation(argv[2]);
    return 0;
  }
  if (argc > 2 && std::string_view(argv[1]) == "chart-preparation") {
    testActualChartPreparationOrdering(argv[2]);
    return 0;
  }
  if (argc > 1 && std::string_view(argv[1]) == "course-prepared-facts") {
    testEffectiveCourseFactsPersistThroughResultScene();
    return 0;
  }
  if (argc > 1 && std::string_view(argv[1]) == "authored-course-carry") {
    testAuthoredCourseStageLiveCarry();
    std::cout << "COR03 actual scene carry tests passed\n";
    return 0;
  }
  if (argc > 1 && std::string_view(argv[1]) == "worker-abort") {
    testStoppedWorkerAbortWatch();
    testStoppedWorkerAbortWatch(true);
    return 0;
  }
  if (argc > 1 && std::string_view(argv[1]) == "signed-abort") {
    testSignedAbortCaptureAndWatch();
    testAbortCaptureRejectsLateEvidence();
    return 0;
  }
  if (argc > 1 && std::string_view(argv[1]) == "export-abort") {
    GamePlayScene scene;
    scene.state->configureGauge(GaugeType::Hard, GaugeAutoShiftMode::None);
    scene.options.gaugeType = GaugeType::Hard;
    configureAbortCapture(scene);
    scene.context.jukebox.time = 1'000'000;
    scene.abortPlayFromStartSelectControl();
    testDurableAbort(scene, false);
    return 0;
  }
  if (argc > 1 && std::string_view(argv[1]) == "abort-policy") {
    require(gameplay::classifyRealtimeGameplayTerminal(
                gameplay::GameplayTerminalReason::Aborted, false, false) !=
                gameplay::RealtimeGameplayTerminalAction::IntegrityFailure,
            "COR02: an explicit abort is a failed exit, not corrupt input");
    return 0;
  }
  if (argc > 1 && std::string_view(argv[1]) == "cor02") {
    testAbortOutcome();
    std::cout << "COR02 actual scene abort matrix passed\n";
    return 0;
  }
  if (argc > 1 && std::string_view(argv[1]) == "course") {
    testCourseAbort();
    std::cout << "COR02 actual course terminal tests passed\n";
    return 0;
  }
  if (argc > 1 && std::string_view(argv[1]) == "game01") {
    testQueuedAbortLifetime();
    std::cout << "GAME01 actual scene queued-input lifetime tests passed\n";
    return 0;
  }
  for (const bool loop : {false, true}) {
    for (const bool chartTerminal : {false, true}) {
      for (const long long offset : {-100'000LL, 0LL, 100'000LL}) {
        testPractice(loop, chartTerminal, offset);
      }
    }
  }
  std::cout << "COR01 actual scene practice tests passed\n";
  testPracticeMenuPauseClearsStartHold();
  testPracticeMenuKeepsFailedGaugeEditable();
  testPracticeFirstKeyWaitsOnlyForStartSelectCooldown();
  testRestartStartsPracticeMenuAttempt();
  testQueuedAbortLifetime();
  testPausePenaltyAndFreshAttemptBoundary();
  testPauseOnlyPenalizesUnfinishedNotePlay();
  std::cout << "GAME01 actual scene queued-input lifetime tests passed\n";
  testAbortOutcome();
  testAuthoredCourseStageLiveCarry();
  testSignedAbortCaptureAndWatch();
  testAbortCaptureRejectsLateEvidence();
  testEffectiveCourseFactsPersistThroughResultScene();
  testPartialCourseRetrySameRestoresSavedOptions();
  testCourseContinuationPreservesClubMode();
  testPausePenaltyAndFreshAttemptBoundary();
  testPauseAfterEarlyJudgmentDisqualifiesIr();
  testPauseOnlyPenalizesUnfinishedNotePlay();
  testPausePenaltyIncludesRemainingMinesAndLongNoteGaugeEffects();
  for (const auto path : {"constructors", "retry", "practice", "skin-practice", "viewer", "in-game-retry"}) {
    testActualChartPreparationOrdering(path);
  }
  for (const auto path : {"selected", "preloaded", "course", "course-next", "course-in-game",
                          "course-menu", "result-retry", "replay", "retry", "practice", "fallback"}) {
    testActualDoublePlayFlipPreparation(path);
  }
  testCourseResultKeepsLastChartMetadata();
  testCourseResultKeyMode();
  testCourseAbort();
  testPracticeTerminalExceptions();
  testLongNoteAbortAccounting();
  testSkipResultDelay();
  testRealtimeTerminalRouting();
  testStoppedWorkerAbortWatch();
  testStoppedWorkerAbortWatch(true);
  std::cout << "COR02 actual scene, durable replay/cache/recall, and course tests passed\n";
}
