#pragma once

#include "../../AppSettings.h"
#include "../../LaneCover.h"
#include "../../JudgementIndicatorRange.h"
#include "../../ReplayData.h"
#include "../../audio/GameplayBgaMissStateTracker.h"
#include "GameplayGaugeRules.h"
#include "CompletionCelebration.h"
#include "GameplayScoreState.h"
#include "GameplaySkinIrTarget.h"
#include "Pacemaker.h"
#include "PlayfieldChartVisualModel.h"
#include "ReplayTouchTimeline.h"
#include "PlayfieldPresentationEvents.h"
#include "PlayfieldPresentationMetadata.h"
#include "JudgementIndicatorColorizationSnapshot.h"
#include "LaneEffects.h"
#include "../../practice/PracticeConfiguration.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct PlayfieldPlayTimerAuthority {
  bool active = false;
  long long startMicros = 0;
  // True when gameplayTimeMicros - startMicros is the captured elapsed
  // domain paired with playtimeMillis. Practice encodes a synthetic origin
  // here to expose the source frequency-adjusted clock without changing
  // native gameplay/replay chart timestamps.
  bool elapsedMillisExact = false;
  // BMSPlayer.getPlaytime()-equivalent value for ordinary gameplay, or the
  // source practice end position plus its tail/margin in the paired domain.
  // No static full-chart duration is a substitute for a practice range.
  std::optional<std::int32_t> playtimeMillis;

  bool operator==(const PlayfieldPlayTimerAuthority &) const = default;
};

struct PlayfieldFrameClock {
  std::uint64_t serial = 0;
  long long visualTimeMicros = 0;
  long long gameplayTimeMicros = 0;
  long long replayTouchTimeMicros = 0;
  long long bgaTimeMicros = 0;
  PlayfieldPlayTimerAuthority playTimer;
  // Non-playing setup can animate independently of the stopped audio clock.
  std::optional<long long> skinTimeMicros;

  bool operator==(const PlayfieldFrameClock &) const = default;
};

struct PlayfieldPresentationConfig {
  // Resolved settings/input identity; zero means the caller has not resolved it.
  int presentationKeyMode = 0;
  // Beatoraja PlayConfig.duration, retained without a green-number round trip.
  int visibleTimeDurationMilliseconds = 667;
  // Live LaneRenderer.getHispeed() state. An engaged value, including zero,
  // is authoritative for note traversal and skin properties; disengaged keeps
  // the legacy preview fallback for callers that do not own lane state.
  std::optional<float> configuredHispeed;
  float hispeedMultiplier = 1.0F;
  bool visibleTimeUseMilliseconds = false;
  AppSettings::HiSpeedFixMode hispeedFixMode =
      AppSettings::HiSpeedFixMode::Main;
  float playAreaWidth = 0.0F;
  player_settings::PresentationOrientation orientation = player_settings::PresentationOrientation::Landscape;
  float laneLength = AppSettings::kDefaultLaneLength;
  float laneAngleDegrees = AppSettings::kDefaultLaneAngleDegrees;
  bool scratchLaneOnRight = false;
  bool hideEmptyScratchLane = false;
  bool laneBeamsEnabled = true;
  // Live LaneRenderer::getHispeed() cover factor.  It is intentionally kept
  // separate from noteStartPositionPercent because toggling lane cover in
  // Beatoraja does not reset Hi-Speed.
  float laneCoverHispeedFactor = 1.0F;
  bool laneCoverEnabled = true;
  int laneBeamLengthPercent = 100;
  float noteStartPositionPercent = 0;
  bool liftEnabled = false;
  float liftRatio = 0.1F;
  bool hiddenEnabled = false;
  float hiddenRatio = 0.1F;
  built_in_notes::SharedModeStyles builtInNotes;
  built_in_judge_line::Style builtInJudgeLine;
  built_in_lane::Style builtInLane;
  // Optional calibration overlay, in the same bar units as note scroll.
  std::optional<double> logicalJudgementScrollDelta;
  bool laneBeamClockUsesRenderTime = false;
  bool showInvisibleNotes = false;
  bool showPastNotes = false;
  // Config.AudioConfig's system/key/background gains, captured when the
  // presentation begins so gameplay skins read the same profile values in
  // live play, replay watch, and replay export.
  float masterVolume = 1.0F;
  float keysoundVolume = 1.0F;
  float bgmVolume = 1.0F;
  // Config.getBga's ON/OFF subset captured at play start. Aso has no AUTO
  // mode, so callers map true to BGA_ON (0) and false to BGA_OFF (2).
  bool bgaEnabled = true;
  // BMSPlayerConfig.bpmguide controls the optional BPM/STOP guide lines.
  bool bpmGuideEnabled = false;
  // PlayConfig.isEnableHispeedAutoAdjust.
  bool hispeedAutoAdjust = false;
  bool markProcessedNotes = false;
  bool customJudge = false;
  bool showJudgeArea = false;
  // PlayerConfig.judgetiming. It affects LaneRenderer note positioning and
  // integer property 12, but not the gameplay or skin frame clock.
  int notesDisplayTimingMilliseconds = 0;
  bool notesDisplayTimingAutoAdjust = false;
  std::array<int, 4> autoSaveReplay{};
  bool guideSoundEffects = false;
  int extraNoteDepth = 0;
  int mineMode = 0;
  int scrollMode = 0;
  int longNoteModifierMode = 0;
  int sevenToNinePattern = 0;
  int sevenToNineType = 0;
  bool constantScroll = false;
  int constantFadeInMilliseconds = 100;
  bool judgementIndicatorEnabled = true;
  float judgementIndicatorY = 0.0F;
  float judgementIndicatorWidthScale = 1.0F;
  int judgementIndicatorLineThicknessPercent = 100;
  int judgementIndicatorEventHeightPercent = 100;
  int judgementIndicatorEventThicknessPercent = 100;
  judgement_indicator::SharedColorization judgementIndicatorColorization;
  bool judgementIndicatorHudMode = false;
  int judgementIndicatorRangeMilliseconds = 0;
  keybomb::Settings keybombs;
  player_settings::JudgementTextVisibility judgementTextVisibility;
  float judgementTextY = 0.0F;
  float judgementTimingY = AppSettings::kDefaultJudgementTimingY;
  int judgementTextSizePercent = AppSettings::kDefaultJudgementFeedbackSizePercent;
  bool judgementTextBold = false;
  bool judgementComboSeparated = false;
  float comboTextY = AppSettings::kDefaultComboTextY;
  int comboTextSizePercent = AppSettings::kDefaultJudgementFeedbackSizePercent;
  bool comboTextBold = false;
  int judgementTimingSizePercent = AppSettings::kDefaultJudgementFeedbackSizePercent;
  bool judgementTimingBold = false;
  float pacemakerDiffY = AppSettings::kDefaultPacemakerDiffY;
  int pacemakerDiffSizePercent = AppSettings::kDefaultPacemakerDiffSizePercent;
  bool pacemakerDiffBold = false;
  pacemaker::DisplayMode pacemakerDisplayMode = pacemaker::DisplayMode::Pace;
  bool judgementCounterEnabled = false;
  AppSettings::JudgementCounterPosition judgementCounterPosition =
      AppSettings::JudgementCounterPosition::Right;
  AppSettings::JudgementTimingDisplayCriteria fastSlowCriteria =
      AppSettings::JudgementTimingDisplayCriteria::GreatOrBelow;
  AppSettings::JudgementTimingDisplayCriteria millisecondsCriteria =
      AppSettings::JudgementTimingDisplayCriteria::GreatOrBelow;
  AppSettings::GaugeBarPosition gaugeBarPosition =
      AppSettings::GaugeBarPosition::World;
  bool touchVisualizationEnabled = true;
  bool replayGhostRenderingEnabled = true;
  // IntegerPropertyFactory.judgealgorithm (340) exposes only the three
  // entries in JudgeAlgorithm.defaultAlgorithm. Score is intentionally not
  // an image index and therefore uses Java's Integer.MIN_VALUE sentinel.
  std::int32_t judgeAlgorithmImageIndex =
      std::numeric_limits<std::int32_t>::min();

  bool operator==(const PlayfieldPresentationConfig &) const = default;
};

inline constexpr std::int32_t
beatorajaJudgeAlgorithmImageIndex(AppSettings::NotePriorityMode mode) noexcept {
  switch (mode) {
  case AppSettings::NotePriorityMode::Combo:
    return 0;
  case AppSettings::NotePriorityMode::Duration:
    return 1;
  case AppSettings::NotePriorityMode::Lowest:
    return 2;
  case AppSettings::NotePriorityMode::Score:
    return std::numeric_limits<std::int32_t>::min();
  }
  return std::numeric_limits<std::int32_t>::min();
}

// Immutable per-judgement timing counters carried from GameplayScoreState to
// presentation consumers.  This intentionally mirrors only the read model
// needed by skins; it must not expose score mutation through the frame view.
struct PlayfieldJudgementFastSlowCount {
  int fast = 0;
  int slow = 0;

  bool operator==(const PlayfieldJudgementFastSlowCount &) const = default;
};

enum class PlayfieldGameplayMode : std::uint8_t {
  Unknown,
  Play,
  Replay,
  Practice,
};

enum class PlayfieldLoadingState : std::uint8_t {
  Unknown,
  Loading,
  Loaded,
};

// Immutable projection of the local persisted score record read by
// Beatoraja's ScoreDataProperty at BMSPlayer startup. It stays separate from
// the live JudgeManager counters in this frame.
struct PlayfieldPersistedScoreState {
  int score = 0;
  int maxScore = 0;
  int totalNotes = 0;
  std::array<int, 5> judgementCounts{};
  std::optional<std::int64_t> lastPlayedUnixSeconds;

  bool operator==(const PlayfieldPersistedScoreState &) const = default;
};

// Immutable ScoreData-equivalent target record. It is kept distinct from a
// pacemaker, which carries score progression but not source judge counts.
struct PlayfieldRivalScoreState {
  int score = 0;
  int totalNotes = 0;
  std::array<int, 5> judgementCounts{};

  bool operator==(const PlayfieldRivalScoreState &) const = default;
};

struct PlayfieldPlayerScoreHistoryState {
  int playCount = 0;
  int clearCount = 0;
  std::array<int, 5> judgementCounts{};
  std::int64_t playDurationSeconds = 0;

  bool operator==(const PlayfieldPlayerScoreHistoryState &) const = default;
};

struct PlayfieldAuthorityUpdate {
  double currentBpm = 0.0;
  // TimeLine.getScroll() currently active at the authoritative gameplay
  // cursor. LaneRenderer's duration_green divides by this value before its
  // independent TimeLine SPEED multiplier.
  double currentScrollRate = 1.0;
  double currentSpeedMultiplier = 1.0;
  std::map<Judgement, int> judgementCounters;
  std::map<Judgement, PlayfieldJudgementFastSlowCount>
      judgementFastSlowCounters;
  int comboBreak = 0;
  int maximumCombo = 0;
  // These are JudgeManager's per-chart values.  They intentionally remain
  // separate from the displayed course combo so TIMER_FULLCOMBO_1P has the
  // same source as Beatoraja.
  int stageCombo = 0;
  int stagePassedNotes = 0;
  // ScoreDataProperty's persisted best score.  It is zero when the chart has
  // no local best record, matching its gameplay-side initialization.
  int bestScore = 0;
  // ScoreDataProperty.scoreData is the local persisted record, not the live
  // judgement state. It drives properties 80-89, their float counterparts,
  // and the last-play calendar values.
  std::optional<PlayfieldPersistedScoreState> persistedScore;
  std::optional<PlayfieldRivalScoreState> rivalScore;
  PlayfieldPlayerScoreHistoryState playerScoreHistory;
  // ScoreDataProperty projects the persisted best ghost to the current passed
  // note count for NUMBER_DIFF_HIGHSCORE.  This target carries that optional
  // progression independently of the player-selected pacemaker target. Both
  // targets share immutable progression storage with captured frames.
  pacemaker::Target bestScoreTarget;
  GaugeType gaugeType = GaugeType::Normal;
  GaugeAutoShiftMode gaugeAutoShift = GaugeAutoShiftMode::None;
  GaugeType gaugeAutoShiftLowerBound = GaugeType::AssistedEasy;
  float currentGauge = 0.0F;
  GameplayGaugeRules gaugeRules;
  // Replay/export owns the exact initial state of every gauge type. The
  // presentation consumes this once, then advances the same source-neutral
  // graph accumulator from replay events without mixing auto-shift streams.
  std::optional<GaugeStateSnapshot> graphGaugeState;
  pacemaker::Target pacemakerTarget;
  pacemaker::Snapshot pacemakerStatus;
  bool goalPacemakerSelected = false; // GOAL overrides the skin target without changing its saved selection.
  std::optional<PlayfieldIrTargetState> skinIrTarget;
  // IndexType.option_1p/option_2p/option_dp values. These retain the raw
  // canonical option identity; display text is deliberately separate.
  int player1RandomOption = 0;
  int player2RandomOption = 0;
  int doublePlayOption = 0;
  // IndexType.option_target1_* reads ScoreData.option when the active target
  // owns one. Aso has no rival/target ScoreData transport yet, so absence is
  // retained distinctly from an authored NORMAL option value of zero.
  std::optional<int> targetPlayOption;
  // Pinned SongReview.favorite stores independent song/chart favourite and
  // invisible bits under this chart's SHA-256 identity.  Image indexes 89/90
  // project their respective bit pairs to none/favourite/invisible states.
  int songReviewFavorite = 0;
  // SongData.CONTENT_TEXT captured by the chart-library scan. Beatoraja
  // assigns it to every chart in a folder containing an immediate .txt file.
  bool chartHasDocument = false;
  // BMSResource.setBMSFile() exposes these only after PixmapResourcePool has
  // decoded the declared image and created the gameplay resource.
  bool stageFileAvailable = false;
  bool backBmpAvailable = false;
  // StringPropertyFactory.player reads PlayerConfig.name. The application's
  // active profile supplies the equivalent immutable name for a presentation.
  std::string playerName;
  // StringPropertyFactory.irname reads the first configured IR provider name
  // even when that provider is disabled. Aso persists its supported provider
  // registry in AppSettings::irProviders; retain its first entry verbatim.
  std::string irProviderName;
  // StringPropertyFactory.irUserName reads the first successfully connected
  // MainController.IRStatus account instead of PlayerConfig or a provider id.
  std::string irAccountName;
  // StringPropertyFactory reads these PlayerConfig values in every state.
  // Mode and difficulty retain their enum display names; sort and replication
  // retain the raw persisted identifiers.
  std::string modeFilterName;
  std::string sortId;
  std::string difficultyFilterName;
  std::string chartReplicationMode;
  // StringPropertyFactory targetnamep/targetnamen read the raw PlayerConfig
  // target ring and resolve labels through TargetProperty at lookup time.
  std::string skinTargetId;
  std::vector<std::string> skinTargetList;
  std::string playOptionLabel;
  // PlayerResource.tablename/tablelevel are set from the selected TableBar
  // and HashBar. tableFullName retains its exact level-before-name join.
  std::string tableName;
  std::string tableLevel;
  std::string tableFullName;
  // IntegerPropertyFactory.current_fps and MainController.getPlayTime(),
  // sampled by the outer application loop rather than inferred from chart
  // timing.
  int currentFramesPerSecond = 0;
  std::int64_t applicationUptimeMillis = 0;
  bool autoPlayMarkVisible = false;
  // Whole-chart, unassisted attempts only. Autoplay/replay may demonstrate it;
  // practice ranges and settings previews must not claim an achievement.
  bool completionCelebrationEligible = false;
  // Whole-chart assisted/modifier play may acknowledge Finish without claiming
  // the higher achievements. Practice/settings previews leave this disabled.
  bool completionFinishEligible = false;
  PlayfieldGameplayMode gameplayMode = PlayfieldGameplayMode::Unknown;
  PlayfieldLoadingState loadingState = PlayfieldLoadingState::Unknown;
  // Captured from the active CoursePlaySession or replay-export stage loop.
  // A negative index and zero count denote ordinary single-chart gameplay.
  bool courseMode = false;
  int courseStageIndex = -1;
  int courseStageCount = 0;
  std::vector<std::string> courseStageTitles;
  std::vector<int> startLaneIndicators;
  bool startLaneIndicatorsVisible = false;
  float laneCoverPercent = 0;
  bool laneCoverEnabled = false;
  bool liftEnabled = false;
  float liftRatio = 0.0F;
  bool hiddenEnabled = false;
  float hiddenRatio = 0.0F;
  // BMSPlayer starts TIMER_FAILED when its active survival gauge transitions
  // into failure. Keep that event distinct from a display gauge at zero.
  bool failureAnimationActive = false;
  // BMSPlayer's lane-cover-changing option is true while either physical
  // Start or Select is held, not only when an adjustment was emitted.
  bool laneCoverAdjustmentHeld = false;
  bool laneCoverChanged = false;
  ReplayLaneCoverChangeKind laneCoverChangeKind =
      ReplayLaneCoverChangeKind::Value;
  bool resetLaneCoverVisibleTimeReference = false;
  // This is BMSPlayer.STATE_PRACTICE, not BMSPlayerMode.PRACTICE. It is
  // true only while the source-shaped settings menu owns the session.
  bool practiceMenuActive = false;
  std::optional<practice::SkinMenuState> practiceMenu;
  // SongData retains the original chart count while practice's JudgeManager
  // and visual model use the selected section's playable notes.
  std::optional<int> originalPracticeTotalNotes;
  // Live gameplay shares static strings across frame copies. Preview/export
  // callers may continue supplying the owning legacy fields above instead.
  std::shared_ptr<const PlayfieldPresentationMetadata> presentationMetadata;

  [[nodiscard]] const std::string &resolvedPlayOptionLabel() const noexcept {
    return presentationMetadata ? presentationMetadata->playOptionLabel
                                : playOptionLabel;
  }
  [[nodiscard]] const std::vector<std::string> &
  resolvedCourseStageTitles() const noexcept {
    return presentationMetadata ? presentationMetadata->courseStageTitles
                                : courseStageTitles;
  }

  [[nodiscard]] lane_cover::State laneCoverState() const noexcept {
    return {.laneCoverPercent = laneCoverPercent,
            .laneCoverEnabled = laneCoverEnabled,
            .liftEnabled = liftEnabled, .liftRatio = liftRatio,
            .hiddenEnabled = hiddenEnabled, .hiddenRatio = hiddenRatio};
  }
  bool operator==(const PlayfieldAuthorityUpdate &other) const;
};

[[nodiscard]] inline std::string
gameplaySkinFirstIrProviderName(
    const std::map<std::string, ir::IrProviderSettings> &providers) {
  if (providers.empty()) {
    return {};
  }
  return providers.begin()->first;
}

struct GameplayLaneCoverAuthority {
  float percent = 0;
  bool enabled = true;
};

inline constexpr GameplayLaneCoverAuthority
gameplayLaneCoverAuthority(float percent, bool enabled = true) noexcept {
  return {.percent = percent, .enabled = enabled};
}

inline constexpr long long kPlayfieldTimestampOff =
    std::numeric_limits<long long>::min();

struct LaneJudgePresentationState {
  Judgement judgement = None;
  int combo = 0;
  int fastSlowMicros = 0;
  long long visualMicros = kPlayfieldTimestampOff;
  std::uint64_t sequence = 0;

  bool operator==(const LaneJudgePresentationState &) const = default;
};

struct LanePresentationState {
  bool pressed = false;
  JudgeResult lastPressedJudge = JudgeResult(None, 0);
  // The exact encoded JudgeManager.getJudge() value used by Beatoraja image
  // selectors 500-519.  A Kpoor deliberately leaves this unchanged.
  int beatorajaJudgeValue = 0;
  long long pressMicros = kPlayfieldTimestampOff;
  long long releaseMicros = kPlayfieldTimestampOff;
  long long bombMicros = kPlayfieldTimestampOff;
  LaneJudgePresentationState lastJudgement;
  LaneKeybombEvent keybomb;

  bool operator==(const LanePresentationState &other) const {
    return pressed == other.pressed &&
           lastPressedJudge.judgement == other.lastPressedJudge.judgement &&
           lastPressedJudge.Diff == other.lastPressedJudge.Diff &&
           beatorajaJudgeValue == other.beatorajaJudgeValue &&
           pressMicros == other.pressMicros &&
           releaseMicros == other.releaseMicros &&
           bombMicros == other.bombMicros &&
           lastJudgement == other.lastJudgement && keybomb == other.keybomb;
  }
};

struct NotePresentationState {
  ChartVisualId id = 0;
  bool judged = false;
  bool dead = false;
  // Exact parser/gameplay event time for resolved-note rendering decisions.
  // Unplayed notes use the shared OFF sentinel rather than an ambiguous zero.
  long long playedTimeMicros = kPlayfieldTimestampOff;
  bool longActive = false;
  bool longDamaged = false;
  bool longReactive = false;

  bool operator==(const NotePresentationState &) const = default;
};

struct LongNoteLaneActivity {
  int lane = 0;
  bool pressed = false;
  bool active = false;
  bool damaged = false;
  bool reactive = false;
};

struct PresentationTouchPoint {
  long long fingerId = 0;
  ReplayTouchAction action = ReplayTouchAction::Move;
  float normalizedX = 0.0F;
  float normalizedY = 0.0F;
  long long songTimeMicros = 0;

  bool operator==(const PresentationTouchPoint &) const = default;
};

// A chronological bounded copy of the timing samples that feed the built-in
// judgement indicator. It is part of the immutable presentation snapshot so
// a prepared frame has the same recent window as the event-driven renderer.
struct PlayfieldJudgementIndicatorSample {
  JudgeResult judge = JudgeResult(None, 0);
  long long visualTimeMicros = kPlayfieldTimestampOff;
};

struct PlayfieldVisualState {
  PlayfieldFrameClock clock;
  PlayfieldPresentationConfig configuration;
  PlayfieldAuthorityUpdate authority;
  std::vector<LanePresentationState> lanes;
  std::vector<NotePresentationState> notes;
  // Presentation frames normally retain the state-store snapshot by shared
  // ownership. `notes` remains the owning value form for callers that need a
  // standalone DTO (tests, diagnostics, and explicit capture()).
  std::shared_ptr<const std::vector<NotePresentationState>> noteSnapshot;
  std::shared_ptr<const std::unordered_map<ChartVisualId, std::size_t>>
      noteSnapshotIndices;
  // When present, note longActive contains authoritative holding state.
  // Projection derives HCN reactions from the frame clock and these lanes;
  // skin timers consume the already aggregated lane activity.
  std::optional<std::vector<LongNoteLaneActivity>> realtimeLongNoteLanes;
  std::vector<PresentationTouchPoint> touches;
  SkinGameplayGraphState skinGameplayGraph;
  JudgeResult lastJudge = JudgeResult(None, 0);
  long long lastJudgeVisualMicros = kPlayfieldTimestampOff;
  std::array<PlayfieldJudgementIndicatorSample,
             judgement_indicator::kRecentTimingSampleCapacity>
      judgementIndicatorSamples{};
  std::size_t judgementIndicatorSampleCount = 0;
  // Seed for rebuilding the running average before the retained marker history.
  judgement_indicator::TimingAverageHistory judgementIndicatorAverageBeforeSamples;
  GameplayBgaMissState bgaMiss;
  completion_celebration::State completionCelebration;
  int combo = 0;
  int score = 0;
  int fastSlowMicros = 0;
  long long sceneStartMicros = kPlayfieldTimestampOff;
  long long playStartMicros = kPlayfieldTimestampOff;

  [[nodiscard]] std::span<const NotePresentationState>
  noteStates() const noexcept {
    if (noteSnapshot) {
      return *noteSnapshot;
    }
    return notes;
  }

  [[nodiscard]] const NotePresentationState *
  noteState(ChartVisualId id) const noexcept {
    if (noteSnapshot && noteSnapshotIndices) {
      const auto found = noteSnapshotIndices->find(id);
      if (found == noteSnapshotIndices->end() ||
          found->second >= noteSnapshot->size()) {
        return nullptr;
      }
      return &(*noteSnapshot)[found->second];
    }
    for (const auto &state : notes) {
      if (state.id == id) {
        return &state;
      }
    }
    return nullptr;
  }
};

// Skin destinations and timers share TimerManager's MainState clock. The
// gameplay projection retains chart/visual time, so derive the skin clock at
// this boundary without changing note-positioning semantics.
[[nodiscard]] inline constexpr long long
skinStateTimestampMicros(const PlayfieldVisualState &state,
                         long long visualTimestampMicros) noexcept {
  if (visualTimestampMicros == kPlayfieldTimestampOff ||
      state.sceneStartMicros == kPlayfieldTimestampOff) {
    return visualTimestampMicros;
  }
  constexpr auto maximum = std::numeric_limits<long long>::max();
  constexpr auto minimum = std::numeric_limits<long long>::min() + 1;
  long long relative;
  if (state.sceneStartMicros < 0 &&
      visualTimestampMicros > maximum + state.sceneStartMicros) {
    relative = maximum;
  } else if (state.sceneStartMicros > 0 &&
             visualTimestampMicros <= minimum - 1 + state.sceneStartMicros) {
    relative = minimum;
  } else {
    relative = visualTimestampMicros - state.sceneStartMicros;
  }
  if (state.authority.gameplayMode == PlayfieldGameplayMode::Practice &&
      !state.authority.practiceMenuActive && state.authority.practiceMenu &&
      state.authority.practiceMenu->frequencyPercent > 0) {
    // The native clock and event timestamps retain original chart time.
    // TimerManager's skin clock advances in wall time even when practice
    // scales the model, so map every animation timestamp into that domain.
    const long long frequency = state.authority.practiceMenu->frequencyPercent;
    const long long quotient = relative / frequency;
    if (quotient > maximum / 100) return maximum;
    if (quotient < minimum / 100) return minimum;
    const long long scaled = quotient * 100;
    const long long remainder = relative % frequency * 100 / frequency;
    if (remainder > 0 && scaled > maximum - remainder) return maximum;
    if (remainder < 0 && scaled < minimum - remainder) return minimum;
    relative = scaled + remainder;
  }
  return relative;
}

[[nodiscard]] inline constexpr long long
skinStateClockMicros(const PlayfieldVisualState &state) noexcept {
  return state.clock.skinTimeMicros.value_or(
      skinStateTimestampMicros(state, state.clock.visualTimeMicros));
}

class PlayfieldVisualStateStore final : public IPlayfieldPresentationEvents {
public:
  PlayfieldVisualStateStore() = default;
  explicit PlayfieldVisualStateStore(const PlayfieldChartVisualModel &model);

  void resetModel(const PlayfieldChartVisualModel &model);
  void setConfiguration(const PlayfieldPresentationConfig &configuration);
  void applyAuthorityUpdate(const PlayfieldAuthorityUpdate &update);
  // Realtime snapshots retain this even when their visual history rolls over.
  void setAuthoritativeCompletionCelebration(completion_celebration::State state) {
    authoritativeCompletionCelebration_ = state;
  }
  void observeCompletionProgress(int passedNotes, long long visualMicros) {
    completionTracker_.observeResolvedNotes(passedNotes, visualMicros);
  }
  void applyGameplayGraphState(const SkinGameplayDynamicGraphState &state);
  void setNoteState(NotePresentationState state);
  void setNoteStates(std::vector<NotePresentationState> states);
  void setSceneStartMicros(long long value) noexcept;
  void setPlayStartMicros(long long value) noexcept;
  void setReplayTouchSamples(std::vector<ReplayTouchSample> samples);
  void setReplayTouchTimeline(ReplayTouchTimeline samples);
  void setLiveTouchPoint(long long fingerId, ReplayTouchAction action, float x,
                         float y, long long songTimeMicros);
  void clearLiveTouchPoints();
  [[nodiscard]] PlayfieldVisualState
  capture(PlayfieldFrameClock clock, bool includeNotes = true) const;
  // Rendering consumes this value before the next gameplay update. It keeps a
  // stable copy-on-write note snapshot, avoiding a chart-sized copy per frame.
  [[nodiscard]] PlayfieldVisualState
  captureForPresentation(
      PlayfieldFrameClock clock,
      std::optional<long long> realtimeNoteDisplayMicros = std::nullopt) const;

  void onLanePressed(int lane, JudgeResult judge,
                     long long eventMicros) override;
  void onLaneReleased(int lane, long long eventMicros) override;
  void onTimingSample(JudgeResult judge, PlayfieldJudgeEventClock clock) override;
  void onJudge(JudgeResult judge, int combo, int score,
               PlayfieldJudgeEventClock clock,
               bool recordTimingSample) override;
  void onLaneJudge(int lane, JudgeResult judge, int combo, int score,
                   PlayfieldJudgeEventClock clock,
                   bool recordTimingSample) override;

private:
  struct TouchLifecycle {
    std::unordered_map<long long, PresentationTouchPoint> active;
    std::vector<PresentationTouchPoint> released;
    // Legacy Cancel/Move recordings may resume after the fade has expired.
    std::unordered_set<long long> cancelled;
  };

  static void applyTouchSample(TouchLifecycle &lifecycle,
                               const ReplayTouchSample &sample);
  static void pruneReleasedTouches(TouchLifecycle &lifecycle,
                                   long long currentTimeMicros);
  void advanceReplayTouches(long long replayTouchTimeMicros) const;
  void captureTouches(long long replayTouchTimeMicros) const;
  void detachNoteSnapshot();

  struct LongNoteSource {
    std::size_t laneIndex = 0;
    long long timeMicros = 0;
    bool hcn = false;
  };
  struct LongNoteLaneIndex {
    std::size_t holding = 0;
    std::multiset<long long> hcnReachTimes;
    std::multiset<long long> unheldHcnReachTimes;
  };
  void updateLongNoteActivity(const NotePresentationState &before,
                              const NotePresentationState &after);
  std::unordered_map<ChartVisualId, LongNoteSource> longNoteSources_;
  std::vector<LongNoteLaneIndex> longNoteLanes_;

  std::vector<int> laneOrder_;
  std::unordered_map<int, std::size_t> laneIndices_;
  PlayfieldPresentationConfig configuration_;
  PlayfieldAuthorityUpdate authority_;
  std::vector<LanePresentationState> lanes_;
  std::shared_ptr<std::vector<NotePresentationState>> notes_;
  std::shared_ptr<const std::unordered_map<ChartVisualId, std::size_t>>
      noteIndices_;
  std::shared_ptr<const SkinGameplayChartGraphState> skinGameplayChartGraph_;
  std::shared_ptr<const SkinGameplayDynamicGraphState>
      skinGameplayDynamicGraph_;
  ReplayTouchTimeline replayTouchSamples_;
  mutable std::size_t replayTouchCursor_ = 0;
  mutable long long lastReplayTouchTimeMicros_ = -1;
  mutable TouchLifecycle replayTouches_;
  mutable TouchLifecycle liveTouches_;
  mutable std::vector<PresentationTouchPoint> touches_;
  GameplayBgaMissStateTracker bgaMissTracker_;
  completion_celebration::Tracker completionTracker_;
  std::optional<completion_celebration::State> authoritativeCompletionCelebration_;
  std::optional<long long> completionFinalTailMicros_;
  std::uint64_t judgeSequence_ = 0;
  JudgeResult lastJudge_ = JudgeResult(None, 0);
  long long lastJudgeVisualMicros_ = kPlayfieldTimestampOff;
  std::array<PlayfieldJudgementIndicatorSample,
             judgement_indicator::kRecentTimingSampleCapacity>
      judgementIndicatorSamples_{};
  std::size_t judgementIndicatorSampleCount_ = 0;
  std::size_t nextJudgementIndicatorSample_ = 0;
  judgement_indicator::TimingAverageHistory judgementIndicatorAverageBeforeSamples_;
  int combo_ = 0;
  int score_ = 0;
  int fastSlowMicros_ = 0;
  long long sceneStartMicros_ = kPlayfieldTimestampOff;
  long long playStartMicros_ = kPlayfieldTimestampOff;
};

class PlayfieldPresentationEventFanout final
    : public IPlayfieldPresentationEvents {
public:
  PlayfieldPresentationEventFanout(PlayfieldVisualStateStore &state,
                                   IPlayfieldPresentationEvents &presentation);

  void setPresentationSink(IPlayfieldPresentationEvents &presentation) noexcept;
  void onTimingSample(JudgeResult judge, PlayfieldJudgeEventClock clock) override;
  void onLanePressed(int lane, JudgeResult judge,
                     long long eventMicros) override;
  void onLaneReleased(int lane, long long eventMicros) override;
  void onJudge(JudgeResult judge, int combo, int score,
               PlayfieldJudgeEventClock clock,
               bool recordTimingSample) override;
  void onLaneJudge(int lane, JudgeResult judge, int combo, int score,
                   PlayfieldJudgeEventClock clock,
                   bool recordTimingSample) override;

private:
  PlayfieldVisualStateStore &state_;
  IPlayfieldPresentationEvents *presentation_;
};
