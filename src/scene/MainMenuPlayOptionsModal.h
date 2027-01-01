#pragma once

#include "../view/PlayOptionsPanelView.h"

#include <functional>
#include <memory>

class OverlayPortal;
class ScrollView;
class View;

// The Main Menu and skinned selector use the same retained modal rather than
// routing through a separate settings scene.
class MainMenuPlayOptionsModal final {
public:
  static std::unique_ptr<MainMenuPlayOptionsModal>
  Create(View *parent, PlayOptionsPanelCallbacks callbacks,
         OverlayPortal *overlayPortal);

  [[nodiscard]] View *root() const noexcept { return root_; }
  [[nodiscard]] PlayOptionsPanelView *panel() const noexcept { return panel_; }

  void refresh(const PlayOptionsPanelState &);
  bool handleShortcut(const MusicSelectInputAction &);
  void bindSelectorSettings(AppSettings &settings,
                            std::function<void(const MusicSelectInputAction &)> changed);
  void show(PlayOptionsSection section = PlayOptionsSection::Default);
  void hide();
  void resize(int width, int height);

private:
  MainMenuPlayOptionsModal() = default;
  void applySelectorSetting(const MusicSelectInputAction &);

  View *root_ = nullptr;
  ScrollView *scroll_ = nullptr;
  PlayOptionsPanelView *panel_ = nullptr;
  TextView *title_ = nullptr;
  AppSettings *settings_ = nullptr;
  std::function<void(const MusicSelectInputAction &)> settingChanged_;
  std::function<bool(const std::string &)> isPlayOptionAllowed_;
  bool assistLocked_ = false;
  bool speedLocked_ = false;
  bool doublePlayLocked_ = false;
  int heldPanel_ = 0;
  bool temporary_ = false;
};
