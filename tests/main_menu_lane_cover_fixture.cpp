#include "AppSettings.h"
#include "music_select/MusicSelectInputProcessor.h"
#include "scene/play/GameplayRuleset.h"
#include "scene/play/RhythmState.h"
#include <cassert>
#include <functional>
#include <memory>
#include <string>
#include <utility>

PANEL_CONTRACTS
struct View {};
struct PlayOptionsPanelView {
  PlayOptionsPanelState state;
  void refresh(const PlayOptionsPanelState &value) { state = value; }
};
struct MainMenuPlayOptionsModal {
  PlayOptionsPanelView panelView;
  PlayOptionsPanelCallbacks callbacks;
  std::function<void(const MusicSelectInputAction &)> optionChanged;
  PlayOptionsSection section = PlayOptionsSection::Default;
  View rootView;
  static std::unique_ptr<MainMenuPlayOptionsModal> Create(View *, PlayOptionsPanelCallbacks callbacks, View *) {
    auto modal = std::make_unique<MainMenuPlayOptionsModal>();
    modal->callbacks = std::move(callbacks);
    return modal;
  }
  View *root() { return &rootView; }
  PlayOptionsPanelView *panel() { return &panelView; }
  void refresh(const PlayOptionsPanelState &state) { panelView.refresh(state); }
  void bindSelectorSettings(AppSettings &, decltype(optionChanged) callback) {
    optionChanged = std::move(callback);
  }
  void show(PlayOptionsSection target) { section = target; }
  void hide() {}
};
namespace course_rules { constexpr audio::PlaybackRate kRequiredPlaybackRate{}; }
inline void SDL_Log(const char *, ...) {}
struct MainMenuScene {
  struct Context {
    AppSettings settings, persisted;
    int saves = 0;
    struct {
      bool visuals = true;
      void setVisualsEnabled(bool value) { visuals = value; }
    } jukebox;
    struct ProfileManager {
      struct Profile { std::string id = "test"; } profile;
      const Profile &activeProfile() const { return profile; }
    } profileManager;
    bool saveSettings() { persisted = settings; ++saves; return true; }
  } context;
  View rootView;
  View *rootLayout = &rootView, *overlayPortal = nullptr, *playOptionsModalRoot = nullptr;
  std::unique_ptr<MainMenuPlayOptionsModal> playOptionsModal;
  PlayOptionsPanelState profileSelections;
  using EffectivePlayOptionSelection = PlayOptionsPanelState;
  EffectivePlayOptionSelection currentEffectivePlayOptionSelection() const { return profileSelections; }
  bool playbackSelectionLockedForCourse() const { return false; }
  bool currentPlayOptionSelectionAllowed(const std::string &) const { return true; }
  void setGameplayRulesetSelection(GameplayRuleset) {}
  void setGaugeSelection(GaugeType, GaugeAutoShiftMode) {}
  void setGaugeAutoShiftLowerBound(GaugeType) {}
  void setPlayOptionSelection(const std::string &) {}
  void setLongNoteModeSelection(const std::string &) {}
  void setAssistOptionSelection(const std::string &) {}
  void setPlaybackRateSelection(int) {}
  void setPlaybackModeSelection(audio::PlaybackMode) {}
  void refreshReadySettingsSummary() {}
  void toggleGameplayClubMode() {}
  void setPacemakerTargetSelection(const std::string &) {}
  std::string goalPacemakerLabel() const { return "AAA"; }
  void refreshGaugeSelectionButtons() { refreshPlayOptionsPanel(); }
  void refreshPlayOptionButtons() { refreshPlayOptionsPanel(); }
  void refreshLongNoteModeButtons() { refreshPlayOptionsPanel(); }
  void refreshAssistOptionButtons() { refreshPlayOptionsPanel(); }
  void refreshPlaybackSelectionControls() { refreshPlayOptionsPanel(); }
  void refreshPacemakerTargetButtons() { refreshPlayOptionsPanel(); }
  void buildPlayOptionsModal();
  void refreshQuickRetryStartButton() {}
  void refreshPlayOptionsPanel();
  void showPlayOptionsModal(PlayOptionsSection section = PlayOptionsSection::Default);
  void hidePlayOptionsModal();
};
PRODUCTION_METHODS
int main() {
  MainMenuScene scene;
  const lane_cover::State saved{.laneCoverPercent = 23.4F, .laneCoverEnabled = true,
      .liftEnabled = false, .liftRatio = 0.125F, .hiddenEnabled = true, .hiddenRatio = 0.456F};
  scene.context.settings.presentation().setLaneCoverState(saved);
  scene.context.settings.selectedPlaybackMode = audio::PlaybackMode::TimeStretch;
  scene.context.settings.selectedPlaybackRatePercent = 85;
  scene.context.settings.visibleTimeDurationMilliseconds = 501;
  scene.buildPlayOptionsModal();
  assert(scene.playOptionsModal->panel()->state.playbackMode == audio::PlaybackMode::TimeStretch);
  assert(scene.playOptionsModal->panel()->state.visibleTimeDurationMilliseconds == 501);
  assert(scene.playOptionsModal->panel()->state.laneCovers == saved && "opening Play Options loads personal lane covers");
  assert(scene.context.saves == 0);
  auto &change = scene.playOptionsModal->callbacks.onLaneCoversChanged;
  assert(change && "main-menu lane cover changes must reach settings persistence");
  const lane_cover::State edited{.laneCoverPercent = 67.8F, .laneCoverEnabled = false,
      .liftEnabled = true, .liftRatio = 0.321F, .hiddenEnabled = false, .hiddenRatio = 0.789F};
  change(edited);
  assert(scene.context.saves == 1);
  assert(scene.context.settings.presentation().laneCoverState() == edited);
  assert(scene.context.persisted.presentation().laneCoverState() == edited);
  scene.refreshPlaybackSelectionControls();
  assert(scene.playOptionsModal->panel()->state.laneCovers == edited && "other option refreshes retain lane covers");
  scene.hidePlayOptionsModal();
  scene.showPlayOptionsModal(PlayOptionsSection::Speed);
  assert(scene.playOptionsModal->section == PlayOptionsSection::Speed);
  assert(scene.playOptionsModal->panel()->state.laneCovers == edited);
  scene.playOptionsModal->callbacks.onVisibleTimeChanged(625);
  assert(scene.context.saves == 2 && scene.context.persisted.visibleTimeDurationMilliseconds == 625);
  scene.profileSelections.scrollSpeedLocked = true;
  scene.playOptionsModal->callbacks.onVisibleTimeChanged(400);
  assert(scene.context.saves == 2 && scene.context.settings.visibleTimeDurationMilliseconds == 625);
  scene.profileSelections.scrollSpeedLocked = false;
  assert(scene.context.persisted.selectedPlaybackMode == audio::PlaybackMode::TimeStretch);
  assert(scene.context.persisted.selectedPlaybackRatePercent == 85);
  scene.context.settings.bgaEnabled = false;
  scene.playOptionsModal->optionChanged({.kind = MusicSelectInputActionKind::Event, .value = 72});
  assert(scene.context.saves == 3 && !scene.context.persisted.bgaEnabled && !scene.context.jukebox.visuals);
  assert(scene.playOptionsModal->panel()->state.laneCovers == edited);
  scene.hidePlayOptionsModal();
  scene.showPlayOptionsModal();
  assert(scene.playOptionsModal->section == PlayOptionsSection::Default);

  MainMenuScene reopened;
  reopened.context.settings = scene.context.persisted;
  reopened.buildPlayOptionsModal();
  assert(reopened.playOptionsModal->panel()->state.visibleTimeDurationMilliseconds == 625);
  reopened.context.settings.visibleTimeUseMilliseconds = true;
  reopened.context.settings.visibleTimeDurationMilliseconds = 700;
  reopened.showPlayOptionsModal();
  assert(reopened.playOptionsModal->panel()->state.visibleTimeUseMilliseconds);
  assert(reopened.playOptionsModal->panel()->state.visibleTimeDurationMilliseconds == 700);
  assert(reopened.playOptionsModal->panel()->state.laneCovers == edited && "recreated scene uses saved values");
  // Changes from Settings (or another profile's settings) replace the visible values on open.
  reopened.context.settings.presentation().setLaneCoverState(saved);
  reopened.showPlayOptionsModal();
  assert(reopened.playOptionsModal->panel()->state.laneCovers == saved);
}
