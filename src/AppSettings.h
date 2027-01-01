#pragma once

#include "JudgementIndicatorRange.h"
#include "settings/JudgementIndicatorColorization.h"
#include "LaneCover.h"
#include "audio/PlaybackRate.h"
#include "audio/ChartPreviewPolicy.h"
#include "ir/IrProfileSettings.h"
#include "settings/AudioVideoSettings.h"
#include "settings/ReplayPreferences.h"
#include "settings/BuiltInNotes.h"
#include "settings/BuiltInJudgeLine.h"
#include "settings/BuiltInLaneAppearance.h"
#include "settings/JudgementTextVisibility.h"
#include "settings/JudgementTimingDisplayCriteria.h"
#include "settings/KeybombSettings.h"
#include "settings/PresentationGeometryPolicy.h"
#include "platform/ScreenOrientation.h"
#include "skin/SkinProfileSettings.h"
#include "storage/StoragePolicy.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <map>
#include <string>
#include <vector>

class AppSettingsStore;

class AppSettings {
public:
  enum class BgaDisplayMode {
    Fit = 0,
    Fill = 1,
    Stretch = 2,
    NoExpand = 3,
  };

  enum class NotePriorityMode {
    Lowest = 0,
    Combo = 1,
    Duration = 2,
    Score = 3,
  };

  enum class JudgementIndicatorRenderMode {
    World3D = 0,
    Hud2D = 1,
  };

  // Exact PlayConfig.fixhispeed values from pinned Beatoraja.  Fixed modes
  // store duration; OFF stores a raw Hi-Speed value instead.
  enum class HiSpeedFixMode {
    Off = 0,
    Start = 1,
    Max = 2,
    Main = 3,
    Min = 4,
  };

  enum class JudgementCounterPosition {
    Top = 0,
    Left = 1,
    Right = 2,
  };

  using JudgementTimingDisplayCriteria =
      player_settings::JudgementTimingDisplayCriteria;

  enum class GaugeBarPosition {
    World = 0,
    Left = 1,
    Right = 2,
  };

  enum class UiThemeMode {
    Dark = 0,
    Light = 1,
  };

  static constexpr int kMinAudioOffsetMs = -1000;
  static constexpr int kMaxAudioOffsetMs = 1000;
  static constexpr int kMinVisualOffsetMs = -1000;
  static constexpr int kMaxVisualOffsetMs = 1000;
  // Beatoraja PlayConfig.DURATION_MIN/MAX.  Duration is canonical in
  // milliseconds; green number is the derived IntegerProperty 313 value.
  static constexpr int kMinVisibleTimeMs = 1;
  static constexpr int kMaxVisibleTimeMs = 10000;
  static constexpr int kDefaultVisibleTimeDurationMilliseconds = 500;
  static constexpr int kMinVisibleTimeGreenNumber = 0;
  static constexpr int kMaxVisibleTimeGreenNumber = 6000;
  static constexpr float kMinGameplayHispeed = 0.01F;
  static constexpr float kMaxGameplayHispeed = 20.0F;
  static constexpr float kDefaultHispeedMargin = 0.25F;
  static constexpr float kMaxHispeedMargin = 10.0F;
  static constexpr int kMinBgaBrightnessPercent = 0;
  static constexpr int kMaxBgaBrightnessPercent = 100;
  static constexpr int kDefaultBgaBrightnessPercent = 50;
  static constexpr float kMinBgaBlurStrength = 0.0f;
  static constexpr float kMaxBgaBlurStrength = 8.0f;
  static constexpr float kDefaultBgaBlurStrength = 2.0f;
  static constexpr float kMinLaneAngleDegrees = 0.0f;
  static constexpr float kMaxLaneAngleDegrees = 28.0f;
  static constexpr float kDefaultLaneAngleDegrees = 13.4f;
  static constexpr float kMinLaneLength = 5.0f;
  static constexpr float kMaxLaneLength = 12.0f;
  static constexpr float kDefaultLaneLength = 8.0f;
  static constexpr int kMinLaneBeamLengthPercent = 0;
  static constexpr int kMaxLaneBeamLengthPercent = 100;
  static constexpr int kDefaultLaneBeamLengthPercent = 100;
  static constexpr int kMinNoteStartPositionPercent = 0;
  static constexpr int kMaxNoteStartPositionPercent = 100;
  static constexpr int kDefaultNoteStartPositionPercent = 0;
  static constexpr float kMinPlayAreaWidth = 4.0f;
  static constexpr float kMaxPlayAreaWidth = 12.0f;
  static constexpr float kDefaultPlayAreaWidth = 8.0f;
  static constexpr float kMinJudgementIndicatorY = 0.0f;
  static constexpr float kMaxJudgementIndicatorY = 1.0f;
  static constexpr float kDefaultJudgementIndicatorY = 0.5f;
  static constexpr float kMinJudgementIndicatorWidthScale = 0.5f;
  static constexpr float kMaxJudgementIndicatorWidthScale = 2.0f;
  static constexpr float kDefaultJudgementIndicatorWidthScale = 1.0f;
  static constexpr int kMinJudgementIndicatorRangeMilliseconds =
      judgement_indicator::kMinRangeMilliseconds;
  static constexpr int kMaxJudgementIndicatorRangeMilliseconds =
      judgement_indicator::kMaxRangeMilliseconds;
  static constexpr int kDefaultJudgementIndicatorRangeMilliseconds =
      judgement_indicator::kDefaultRangeMilliseconds;
  static constexpr float kMinJudgementTextY = 0.0f;
  static constexpr float kMaxJudgementTextY = 1.0f;
  static constexpr float kDefaultJudgementTextY = 0.55f;
  static constexpr float kDefaultComboTextY = kDefaultJudgementTextY - 70.0f / 1080.0f;
  // Restore the former two-pixel gaps with the regular font's 68/31/47-pixel
  // rows, expressed as independent positions in the reference viewport.
  static constexpr float kDefaultJudgementTimingY = kDefaultJudgementTextY + 52.0f / 1080.0f;
  static constexpr float kDefaultPacemakerDiffY = kDefaultJudgementTextY + 93.0f / 1080.0f;
  static constexpr int kDefaultChatteringThresholdMs = 20;
  static constexpr int kMinChatteringThresholdMs = 1;
  static constexpr int kMaxChatteringThresholdMs = 100;
  static constexpr int kDefaultJudgementFeedbackSizePercent = 50;
  static constexpr int kDefaultPacemakerDiffSizePercent = 100;
  static constexpr int kMinJudgementFeedbackSizePercent = 25;
  static constexpr int kMaxJudgementFeedbackSizePercent = 500;
  static constexpr const char *kDefaultGaugeType = "normal";
  static constexpr const char *kDefaultPlayOption = "NORMAL";
  static constexpr const char *kDefaultLnMode = "LN";
  static constexpr const char *kDefaultAssistOption = "OFF";
  static constexpr const char *kDefaultPacemakerTarget = "BEST";
  // PlayerConfig strings are copied into the per-frame skin authority. Keep
  // corrupt settings from turning that snapshot into unbounded allocation
  // work while retaining ample room for authored display names and targets.
  static constexpr std::size_t kMaximumSkinPropertyStringBytes = 256;
  static constexpr std::size_t kMaximumSkinTargetListEntries = 256;
  static constexpr std::size_t kMaximumSkinTargetListBytes = 16 * 1024;

  player_settings::AudioVideoSettings audioVideo =
      player_settings::defaultAudioVideoSettingsForPlatform();
  player_settings::ReplayPreferences replayPreferences;
  struct AudioTimingProfile {
    int audioOffsetMs = 0;
    int visualOffsetMs = 0;
    bool inputKeysoundEnabled = true;
    bool operator==(const AudioTimingProfile &) const = default;
  };
  // Index 0 is non-Bluetooth, index 1 is Bluetooth. Missing profiles migrate
  // from the active legacy values together, before either can be edited.
  std::optional<std::array<AudioTimingProfile, 2>> audioTimingProfiles;
  void captureAudioTimingProfile();
  bool selectAudioTimingProfile(bool bluetooth);
  [[nodiscard]] bool bluetoothAudioTimingActive() const { return audioTimingType_.bluetooth; }
  int audioOffsetMs = 0;
  int visualOffsetMs = 0;
  // Matches Beatoraja PlayConfig.duration. Green number is the derived live
  // LaneRenderer duration, not a separate stored setting.
  int visibleTimeDurationMilliseconds =
      kDefaultVisibleTimeDurationMilliseconds;
  // Matches PlayConfig.hispeed; it is persisted and used only in OFF mode.
  float gameplayHispeed = 1.0F;
  // Matches PlayConfig.hispeedmargin.
  float hispeedMargin = kDefaultHispeedMargin;
  bool visibleTimeUseMilliseconds = false;
  HiSpeedFixMode hispeedFixMode = HiSpeedFixMode::Main;
  bool inputKeysoundEnabled = true;
  bool prepMetronomeEnabled = false;
  int prepMetronomeMaxDurationMilliseconds = 5000; // 0 disables the limit.
  bool ipadGestureReminderEnabled = true;
  bool startLaneIndicatorsEnabled = true;
  const built_in_notes::ModeStyles &builtInNotesForKeyMode(int mode) const {
    if (mode == -5 && presentation().skin.follow5K1S) mode = 5;
    if (mode == -7 && presentation().skin.follow7K1S) mode = 7;
    const auto &notes = presentation().builtInNotes;
    const auto found = notes.find(mode);
    static const built_in_notes::ModeStyles empty;
    return found == notes.end() ? empty : found->second;
  }
  built_in_judge_line::Style builtInJudgeLineForKeyMode(int mode) const {
    if (mode == -5 && presentation().skin.follow5K1S) mode = 5;
    if (mode == -7 && presentation().skin.follow7K1S) mode = 7;
    const auto &lines = presentation().builtInJudgeLines;
    const auto found = lines.find(mode);
    return found == lines.end() ? built_in_judge_line::Style{} : found->second;
  }
  built_in_lane::Style builtInLaneForKeyMode(int mode) const {
    if (mode == -5 && presentation().skin.follow5K1S) mode = 5;
    if (mode == -7 && presentation().skin.follow7K1S) mode = 7;
    const auto &lanes = presentation().builtInLanes;
    const auto found = lanes.find(mode);
    return found == lanes.end() ? built_in_lane::Style{} : found->second;
  }
  keybomb::Settings keybombsForKeyMode(int mode) const {
    if (mode == -5 && presentation().skin.follow5K1S) mode = 5;
    if (mode == -7 && presentation().skin.follow7K1S) mode = 7;
    const auto &modes = presentation().keybombs;
    const auto found = modes.find(mode);
    return found == modes.end() ? keybomb::Settings{} : found->second;
  }
  bool showInvisibleNotes = false;
  // PlayerConfig.showpastnote. Its narrow LaneRenderer condition is applied
  // by playfield projection rather than broadening past-note rendering.
  bool showPastNotes = false;
  // Beatoraja PlayerConfig.markprocessednote. When enabled, judged normal
  // notes use SkinNote's processed-note visual instead of the normal visual.
  bool markProcessedNotes = false;
  // PlayerConfig.isCustomJudge() and isShowjudgearea(), retained for the
  // matching gameplay skin image-index properties.
  bool customJudge = false;
  bool showJudgeArea = false;
  // Remaining raw PlayerConfig/PlayConfig values consumed by pinned
  // IntegerPropertyFactory image indexes. They remain separate from Aso's
  // gameplay options because their source semantics are configuration state.
  bool notesDisplayTimingAutoAdjust = false;
  // PlayerConfig.judgetiming, distinct from Aso's visual calibration. This
  // moves only LaneRenderer's display clock and can be mutated live by the
  // source auto-adjust rule.
  int notesDisplayTimingMilliseconds = 0;
  std::array<int, 4> autoSaveReplay{};
  bool guideSoundEffects = false;
  int extraNoteDepth = 0;
  int mineMode = 0;
  int scrollMode = 0;
  int longNoteModifierMode = 0;
  int sevenToNinePattern = 0;
  int sevenToNineType = 0;
  bool constantScroll = false;
  // PlayConfig.constantFadeinTime. The source default is 100 ms.
  int constantFadeInMilliseconds = 100;
  bool touchVisualizationEnabled = true;
  bool archiveChartPreviewEnabled = true;
  audio::ChartPreviewMode chartPreviewMode = audio::ChartPreviewMode::Highlight;
  bool chartPreviewFallbackHighlight = true;
  bool findBmsSkipUnarchivingForNonSolidArchives = false;
  storage_management::StoragePreferences storagePreferences;
  bool bgaEnabled = true;
  int bgaBrightnessPercent = kDefaultBgaBrightnessPercent;
  float bgaBlurStrength = kDefaultBgaBlurStrength;
  BgaDisplayMode bgaDisplayMode = BgaDisplayMode::Fit;
  NotePriorityMode notePriorityMode = NotePriorityMode::Combo;
  bool chatteringPreventionEnabled = false;
  int chatteringThresholdMs = kDefaultChatteringThresholdMs;
  [[nodiscard]] std::int64_t chatteringWindowMicros() const {
    return chatteringPreventionEnabled ? chatteringThresholdMs * 1000LL : 0;
  }
  using PresentationOrientation = player_settings::PresentationOrientation;
  struct PresentationSettings {
    bool scratchLaneOnRight = false;
    bool hideEmptyScratchLane5K = true;
    bool hideEmptyScratchLane7K = true;
    float playAreaWidthScratchless5K = kDefaultPlayAreaWidth;
    float playAreaWidthScratchless7K = kDefaultPlayAreaWidth;
    float laneAngleDegrees = kDefaultLaneAngleDegrees;
    float laneLength = kDefaultLaneLength;
    int laneBeamLengthPercent = kDefaultLaneBeamLengthPercent;
    float noteStartPositionPercent = kDefaultNoteStartPositionPercent;
    bool laneCoverEnabled = true;
    // PlayConfig's Lift/HIDDEN configuration. The pinned source defaults each
    // ratio to 0.1 while both planes begin disabled.
    bool liftEnabled = false;
    float liftRatio = 0.1F;
    bool hiddenEnabled = false;
    float hiddenRatio = 0.1F;
    float playAreaWidth4K = kDefaultPlayAreaWidth;
    float playAreaWidth5K = kDefaultPlayAreaWidth;
    float playAreaWidth6K = kDefaultPlayAreaWidth;
    float playAreaWidth7K = kDefaultPlayAreaWidth;
    float playAreaWidth8K = kDefaultPlayAreaWidth;
    float playAreaWidth9K = kDefaultPlayAreaWidth;
    float playAreaWidth10K = kDefaultPlayAreaWidth;
    float playAreaWidth14K = kDefaultPlayAreaWidth;
    float playAreaWidth24K = kDefaultPlayAreaWidth;
    float playAreaWidth48K = kDefaultPlayAreaWidth;

    using WidthMember = float PresentationSettings::*;
    static constexpr WidthMember widthMember(int mode) {
      switch (mode) {
      case -5: return &PresentationSettings::playAreaWidthScratchless5K;
      case -7: return &PresentationSettings::playAreaWidthScratchless7K;
      case 4: return &PresentationSettings::playAreaWidth4K;
      case 5: return &PresentationSettings::playAreaWidth5K;
      case 6: return &PresentationSettings::playAreaWidth6K;
      case 7: return &PresentationSettings::playAreaWidth7K;
      case 8: return &PresentationSettings::playAreaWidth8K;
      case 9: return &PresentationSettings::playAreaWidth9K;
      case 10: return &PresentationSettings::playAreaWidth10K;
      case 14: return &PresentationSettings::playAreaWidth14K;
      case 24: return &PresentationSettings::playAreaWidth24K;
      case 48: return &PresentationSettings::playAreaWidth48K;
      default: return nullptr;
      }
    }

    // Older profiles used 8 in both orientations for the unstored modes.
    void useLegacyWidths() {
      playAreaWidth9K = playAreaWidth24K = playAreaWidth48K = kDefaultPlayAreaWidth;
    }

    bool judgementIndicatorEnabled = true;
    float judgementIndicatorY = kDefaultJudgementIndicatorY;
    float judgementIndicatorWidthScale = kDefaultJudgementIndicatorWidthScale;
    int judgementIndicatorLineThicknessPercent = 100;
    int judgementIndicatorEventHeightPercent = 100;
    int judgementIndicatorEventThicknessPercent = 100;
    judgement_indicator::Colorization judgementIndicatorColorization;
    int judgementIndicatorRangeMilliseconds =
        kDefaultJudgementIndicatorRangeMilliseconds;
    std::map<int, keybomb::Settings> keybombs;
    player_settings::JudgementTextVisibility judgementTextVisibility;
    float judgementTextY = kDefaultJudgementTextY;
    float judgementTimingY = kDefaultJudgementTimingY;
    int judgementTextSizePercent = kDefaultJudgementFeedbackSizePercent;
    bool judgementTextBold = false;
    bool judgementComboSeparated = false;
    float comboTextY = kDefaultComboTextY;
    int comboTextSizePercent = kDefaultJudgementFeedbackSizePercent;
    bool comboTextBold = false;
    int judgementTimingSizePercent = kDefaultJudgementFeedbackSizePercent;
    bool judgementTimingBold = false;
    float pacemakerDiffY = kDefaultPacemakerDiffY;
    int pacemakerDiffSizePercent = kDefaultPacemakerDiffSizePercent;
    bool pacemakerDiffBold = false;
    JudgementIndicatorRenderMode judgementIndicatorRenderMode =
        JudgementIndicatorRenderMode::World3D;
    bool judgementCounterEnabled = true;
    JudgementCounterPosition judgementCounterPosition =
        JudgementCounterPosition::Right;
    JudgementTimingDisplayCriteria judgementTimingFastSlowCriteria =
        JudgementTimingDisplayCriteria::GreatOrBelow;
    JudgementTimingDisplayCriteria judgementTimingMillisecondsCriteria =
        JudgementTimingDisplayCriteria::GreatOrBelow;
    GaugeBarPosition gaugeBarPosition = GaugeBarPosition::World;
    built_in_notes::Settings builtInNotes;
    built_in_judge_line::Settings builtInJudgeLines;
    built_in_lane::Settings builtInLanes;
    skin::SkinProfileSettings skin;
    explicit PresentationSettings(PresentationOrientation orientation =
                                      PresentationOrientation::Landscape) {
      const auto policy = player_settings::presentationGeometryPolicy(orientation);
      laneAngleDegrees = policy.angle.defaultValue;
      laneLength = policy.length.defaultValue;
      for (int mode : built_in_notes::kModes) {
        if (auto member = widthMember(mode)) this->*member = policy.width.defaultValue;
      }
      if (orientation == PresentationOrientation::Portrait) {
        comboTextY = kDefaultJudgementTextY - 70.0f / 1920.0f;
        judgementTimingY = kDefaultJudgementTextY + 52.0f / 1920.0f;
        pacemakerDiffY = kDefaultJudgementTextY + 93.0f / 1920.0f;
        judgementIndicatorRenderMode = JudgementIndicatorRenderMode::Hud2D;
        judgementCounterPosition = JudgementCounterPosition::Left;
        gaugeBarPosition = GaugeBarPosition::Right;
      }
    }
    void sanitize(PresentationOrientation orientation);
    [[nodiscard]] lane_cover::State laneCoverState() const noexcept {
      return {.laneCoverPercent = noteStartPositionPercent,
              .laneCoverEnabled = laneCoverEnabled,
              .liftEnabled = liftEnabled, .liftRatio = liftRatio,
              .hiddenEnabled = hiddenEnabled, .hiddenRatio = hiddenRatio};
    }
    void setLaneCoverState(const lane_cover::State &state) noexcept {
      noteStartPositionPercent = state.laneCoverPercent;
      laneCoverEnabled = state.laneCoverEnabled;
      liftEnabled = state.liftEnabled;
      liftRatio = state.liftRatio;
      hiddenEnabled = state.hiddenEnabled;
      hiddenRatio = state.hiddenRatio;
    }
    bool operator==(const PresentationSettings &) const = default;
  };

  PresentationSettings &presentation() {
    return presentation(activeOrientation_.value);
  }
  const PresentationSettings &presentation() const {
    return presentation(activeOrientation_.value);
  }
  PresentationSettings &presentation(PresentationOrientation orientation) {
    return presentations_[orientation == PresentationOrientation::Portrait ? 1 : 0];
  }
  const PresentationSettings &presentation(PresentationOrientation orientation) const {
    return presentations_[orientation == PresentationOrientation::Portrait ? 1 : 0];
  }
  auto geometryPolicy() const {
    return player_settings::presentationGeometryPolicy(activePresentationOrientation());
  }
  PresentationOrientation activePresentationOrientation() const {
    return activeOrientation_.value;
  }
  void setActivePresentationOrientation(PresentationOrientation orientation) {
    activeOrientation_.value = orientation;
  }
  skin::SkinSafetyLevel skinSafetyLevel = skin::SkinSafetyLevel::Standard;
  // Matches PlayConfig.hispeedautoadjust. When lane cover changes during play,
  // keep the green number at the current BPM instead of the configured
  // reference BPM.
  bool hispeedAutoAdjust = false;
  UiThemeMode uiThemeMode = UiThemeMode::Dark;
  screen_orientation::Mode screenOrientation = screen_orientation::Mode::Landscape;
  bool iosMetalDisplayLink = true;
  bool systemPlaybackShowJacket = true;
  bool systemPlaybackShowTitle = true;
  bool systemPlaybackShowArtist = true;
  int musicPlayerPlaybackRatePercent = 100;
  audio::PlaybackMode musicPlayerPlaybackMode = audio::PlaybackMode::PitchShift;
  bool gameplayClubModeEnabled = false;
  bool musicPlayerClubModeEnabled = false;
  std::string selectedGameplayRuleset = "lr2";
  std::string selectedGaugeType = kDefaultGaugeType;
  std::string selectedGaugeAutoShiftMode = "best_clear";
  std::string selectedGaugeAutoShiftLowerBound = "assisted_easy";
  std::string selectedPlayOption = kDefaultPlayOption;
  std::string selectedLnMode = kDefaultLnMode;
  std::string selectedAssistOption = kDefaultAssistOption;
  bool quickRetryEnabled = false;
  bool quickRetryAllConditionsFail = false;
  bool quickRetryGauge = true;
  bool quickRetryPacemaker = true;
  bool quickRetryGoals = true;
  bool quickRetryNewPattern = false;
  std::string selectedPacemakerTarget = kDefaultPacemakerTarget;
  std::string pacemakerDisplayMode = "pace";
  std::int64_t selectedPacemakerGoalId = 0; // Zero uses the lowest unfinished score goal.
  // Direct StringPropertyFactory PlayerConfig values. Mode and difficulty
  // retain ModeFilter/DifficultyFilter display text, while sort and chart
  // replication retain their source identifiers verbatim.
  std::string skinModeFilterName = "ALL";
  std::string skinSortId = "TITLE";
  std::string skinDifficultyFilterName = "ALL";
  std::string skinChartReplicationMode = "RIVALCHART";
  // PlayerConfig.musicselectinput and Config's selector-scroll fields from
  // the pinned Beatoraja source. The input layout is independent of the
  // highlighted chart's mode.
  int skinMusicSelectInput = 0;
  int skinMusicSelectScrollDurationLow = 300;
  int skinMusicSelectScrollDurationHigh = 50;
  int skinMusicSelectAnalogTicksPerScroll = 3;
  int skinMusicSelectMaxSearchBarCount = 10;
  // Folder searched before the bundled `assets/` root for every music-select
  // system sound (the select SEs plus the default select/decide audio), in
  // Beatoraja extension order. Empty = bundled default unchanged. It is a
  // plain path string and is not length-clamped like the skin property enums.
  std::string skinSelectSoundSetPath;
  // Platform access token for the picked sound-set folder so it stays
  // reachable after relaunch: an iOS security-scoped bookmark or an Android
  // SAF tree URI. Empty for desktop or when the path needs no token.
  std::string skinSelectSoundSetBookmark;
  // Remaining selector-owned Config/PlayerConfig values. These retain the
  // pinned source's integer domains because the native settings model cannot
  // losslessly represent BGA AUTO or every DP option.
  int skinPlayer2RandomOption = 0;
  // Native DP historically mirrored P1. Remember an explicit P2 choice,
  // including NORMAL, without changing the behavior of existing profiles.
  bool independentPlayer2Option = false;
  int skinDoublePlayOption = 0;
  int skinBgaMode = 0;
  int skinBgaExpandMode = 1;
  // Raw PlayerConfig.targetid and targetlist. TargetProperty performs target
  // lookup only when StringPropertyFactory asks for a neighbouring label, so
  // these remain independent from Aso's selectable pacemaker targets.
  std::string skinTargetId = "MAX";
  std::vector<std::string> skinTargetList = {
      "RATE_A-", "RATE_A", "RATE_A+", "RATE_AA-", "RATE_AA", "RATE_AA+",
      "RATE_AAA-", "RATE_AAA", "RATE_AAA+", "RATE_MAX-", "MAX",
      "RANK_NEXT", "IR_NEXT_1", "IR_NEXT_2", "IR_NEXT_3", "IR_NEXT_4",
      "IR_NEXT_5", "IR_NEXT_10", "IR_RANK_1", "IR_RANK_5", "IR_RANK_10",
      "IR_RANK_20", "IR_RANK_30", "IR_RANK_40", "IR_RANK_50",
      "IR_RANKRATE_5", "IR_RANKRATE_10", "IR_RANKRATE_15",
      "IR_RANKRATE_20", "IR_RANKRATE_25", "IR_RANKRATE_30",
      "IR_RANKRATE_35", "IR_RANKRATE_40", "IR_RANKRATE_45",
      "IR_RANKRATE_50", "RIVAL_RANK_1", "RIVAL_RANK_2", "RIVAL_RANK_3",
      "RIVAL_NEXT_1", "RIVAL_NEXT_2", "RIVAL_NEXT_3"};
  int selectedPlaybackRatePercent = 100;
  audio::PlaybackMode selectedPlaybackMode = audio::PlaybackMode::PitchShift;
  enum class ScratchlessMode { Disabled = 0, Enabled = 1, SelectedTables = 2 };
  struct ScratchlessSettings {
    ScratchlessMode mode = ScratchlessMode::SelectedTables;
    std::vector<std::string> tableUrls;
    bool operator==(const ScratchlessSettings &) const = default;
  };
  ScratchlessSettings scratchless5K{
      .tableUrls = {"https://asumatoki.kr/table/aery/header.json"}};
  ScratchlessSettings scratchless7K{
      .tableUrls = {"https://asumatoki.kr/table/aery7/header.json"}};
  [[nodiscard]] const ScratchlessSettings &scratchlessForKeyMode(int keyMode) const {
    return keyMode == 5 || keyMode == -5 ? scratchless5K : scratchless7K;
  }
  [[nodiscard]] ScratchlessSettings &scratchlessForKeyMode(int keyMode) {
    return keyMode == 5 || keyMode == -5 ? scratchless5K : scratchless7K;
  }
  // Legacy profile-scoped markers, read only to migrate to application state.
  bool aeryDifficultyTablesSeeded = false;
  bool defaultDifficultyTablesSeeded = false;
  std::map<std::string, ir::IrProviderSettings> irProviders = {
      {std::string(ir::kTachiProviderId), ir::IrProviderSettings{}},
  };
  void sanitize();
  float playAreaWidthForKeyMode(int keyMode) const;
  void setPlayAreaWidthForKeyMode(int keyMode, float width);
  [[nodiscard]] static constexpr int
  durationMillisecondsToGreenNumber(int milliseconds) noexcept {
    return (std::clamp(milliseconds, kMinVisibleTimeMs,
                       kMaxVisibleTimeMs) *
            3) /
           5;
  }
  [[nodiscard]] static constexpr int
  greenNumberToDurationMilliseconds(int greenNumber) noexcept {
    const int bounded = std::clamp(greenNumber, kMinVisibleTimeGreenNumber,
                                   kMaxVisibleTimeGreenNumber);
    // IntegerPropertyFactory evaluates `duration * 3 / 5`. Choose the
    // smallest integral duration that derives the requested green value.
    return std::clamp((bounded * 5 + 2) / 3, kMinVisibleTimeMs,
                      kMaxVisibleTimeMs);
  }
  [[nodiscard]] constexpr int visibleTimeGreenNumber() const noexcept {
    return durationMillisecondsToGreenNumber(visibleTimeDurationMilliseconds);
  }
  constexpr void setVisibleTimeGreenNumber(int greenNumber) noexcept {
    visibleTimeDurationMilliseconds =
        greenNumberToDurationMilliseconds(greenNumber);
  }
  bool operator==(const AppSettings &) const = default;

private:
  struct RuntimeAudioTimingType {
    bool bluetooth = false;
    bool operator==(const RuntimeAudioTimingType &) const { return true; }
  } audioTimingType_;
  // Viewport selection is runtime context, not a persisted preference.
  struct RuntimeOrientation {
    PresentationOrientation value = PresentationOrientation::Landscape;
    bool operator==(const RuntimeOrientation &) const { return true; }
  } activeOrientation_;
  std::array<PresentationSettings, 2> presentations_ = {
      PresentationSettings{PresentationOrientation::Landscape},
      PresentationSettings{PresentationOrientation::Portrait}};
  friend class AppSettingsStore;
  static bool parseLegacyCfg(std::istream &input, AppSettings &settings,
                             std::vector<std::string> *diagnostics = nullptr);
  static bool loadLegacyCfg(const std::filesystem::path &path,
                            AppSettings &settings,
                            std::vector<std::string> *diagnostics = nullptr);
};
