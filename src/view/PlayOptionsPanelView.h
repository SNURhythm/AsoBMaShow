#pragma once

#include "../scene/play/GameplayRuleset.h"
#include "../LaneCover.h"
#include "../AppSettings.h"
#include "../scene/play/RhythmState.h"
#include "View.h"

#include <array>
#include <functional>
#include <optional>
#include <string>

class Button;
class ToggleButtonContent;
class ChoiceControlView;
class TextInputBox;
class OverlayPortal;
class PlayOptionSectionView;
class ScrollView;
class SnappedSlider;
class TextView;
class LaneCoverControlsView;

enum class PlayOptionsSection { Default, Gauge, Speed, Assist, Target, Random, Count };

struct PlayOptionsPanelState {
  GameplayRuleset ruleset = kDefaultGameplayRuleset;
  GaugeType gaugeType = GaugeType::Normal;
  GaugeAutoShiftMode gaugeAutoShift = GaugeAutoShiftMode::None;
  GaugeType gaugeAutoShiftLowerBound = GaugeType::AssistedEasy;
  std::string playOption = "NORMAL";
  bool doublePlayLocked = false;
  std::string defaultLaneOrder;
  bool laneOrderEnabled = false;
  std::string longNoteMode = "LN";
  bool longNoteModeLocked = false;
  std::string assistOption = "OFF";
  bool assistOptionLocked = false;
  std::optional<std::pair<double, double>> chartBpm;
  int playbackRatePercent = 100;
  audio::PlaybackMode playbackMode = audio::PlaybackMode::PitchShift;
  bool playbackLocked = false;
  int visibleTimeDurationMilliseconds = AppSettings::kDefaultVisibleTimeDurationMilliseconds;
  bool visibleTimeUseMilliseconds = false;
  bool fixedHiSpeed = true;
  bool scrollSpeedLocked = false;
  bool clubMode = false;
  bool quickRetryEnabled = false;
  bool quickRetryAllConditionsFail = false;
  bool quickRetryGauge = true;
  bool quickRetryPacemaker = true;
  bool quickRetryGoals = true;
  bool quickRetryNewPattern = false;
  std::string pacemakerTarget = "BEST";
  std::string pacemakerDisplayMode = "pace";
  std::string pacemakerGoalLabel = "BEST";
  std::string profileId;
  lane_cover::State laneCovers;
};

struct PlayOptionsPanelCallbacks {
  std::function<void(GameplayRuleset)> onRulesetSelected;
  std::function<void(GaugeType, GaugeAutoShiftMode)> onGaugeSelected;
  std::function<void(GaugeType)> onGaugeLowerBoundSelected;
  std::function<void(const std::string &)> onPlayOptionSelected;
  std::function<void(const std::string &)> onLaneOrderSubmitted;
  std::function<bool(const std::string &)> isPlayOptionAllowed;
  std::function<bool(const std::string &)> canReselectPlayOption;
  std::function<void(const std::string &)> onLongNoteModeSelected;
  std::function<void(const std::string &)> onAssistOptionSelected;
  std::function<void(int)> onPlaybackRateSelected;
  std::function<void(audio::PlaybackMode)> onPlaybackModeSelected;
  std::function<void(int)> onVisibleTimeChanged;
  std::function<void()> onClubModeToggled;
  std::function<void(bool)> onQuickRetrySelected;
  std::function<void(bool)> onQuickRetryFailurePolicySelected;
  std::function<void(bool)> onQuickRetryGaugeSelected;
  std::function<void(bool)> onQuickRetryPacemakerSelected;
  std::function<void(bool)> onQuickRetryGoalsSelected;
  std::function<void(bool)> onRetryPatternSelected;
  std::function<void(const std::string &)> onPacemakerSelected;
  std::function<void(const std::string &)> onPacemakerDisplayModeSelected;
  std::function<void(const lane_cover::State &)> onLaneCoversChanged;
};

struct PlayOptionsPanelLayout {
  float width = 620.0f;
  int playOptionColumns = 4;
  bool showGauge = true;
  bool showLaneOrder = false;
  bool showPacemaker = true;
};

class PlayOptionsPanelView : public View {
public:
  PlayOptionsPanelView(PlayOptionsPanelCallbacks callbacks,
                       PlayOptionsPanelLayout layout,
                       OverlayPortal *overlayPortal);

  void refresh(const PlayOptionsPanelState &state);
  bool handleShortcut(const MusicSelectInputAction &);
  void focusSection(PlayOptionsSection section);
  void scrollToSection(ScrollView &scroll, PlayOptionsSection section) const;
  void setLaneOrderMessage(std::string message, bool error = false);
  void closeDropdowns();

private:
  PlayOptionsPanelCallbacks callbacks;
  PlayOptionsPanelState state;
  std::array<View *, static_cast<std::size_t>(PlayOptionsSection::Count)> sectionHeaders{};
  PlayOptionSectionView *playOptionSection = nullptr;
  LaneCoverControlsView *laneCoverControls = nullptr;
  ChoiceControlView *rulesetChoice = nullptr;
  ChoiceControlView *gaugeChoice = nullptr;
  ChoiceControlView *gaugeAutoShiftChoice = nullptr;
  ChoiceControlView *gaugeLowerBoundChoice = nullptr;
  TextView *gaugeSectionLabel = nullptr;
  View *gaugeAutoShiftBoundsSection = nullptr;
  ChoiceControlView *longNoteModeChoice = nullptr;
  Button *dragCheckbox = nullptr;
  Button *bpmGuideCheckbox = nullptr;
  void changeAssists(bool drag, bool bpmGuide);
  ChoiceControlView *quickRetryChoice = nullptr;
  ChoiceControlView *quickRetryFailurePolicyChoice = nullptr;
  Button *quickRetryGaugeCheckbox = nullptr;
  Button *quickRetryPacemakerCheckbox = nullptr;
  Button *quickRetryGoalsCheckbox = nullptr;
  ChoiceControlView *retryPatternChoice = nullptr;
  ChoiceControlView *pacemakerChoice = nullptr;
  ChoiceControlView *pacemakerDisplayChoice = nullptr;
  TextView *assistOptionLabel = nullptr;
  SnappedSlider *playbackRateSlider = nullptr;
  TextView *playbackRateText = nullptr;
  ChoiceControlView *playbackModeChoice = nullptr;
  TextView *scrollSpeedLabel = nullptr;
  TextView *scrollSpeedHelp = nullptr;
  View *speedRow = nullptr;
  TextInputBox *visibleTimeInput = nullptr;
  void changeVisibleTime(int milliseconds);
  Button *clubModeButton = nullptr;
  ToggleButtonContent *clubModeButtonContent = nullptr;
};
