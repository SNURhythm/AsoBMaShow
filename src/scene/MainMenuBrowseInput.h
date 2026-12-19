#pragma once

#include "../music_select/MusicSelectInputBindingAdapter.h"

#include <SDL3/SDL_events.h>
#include <cstdint>
#include <set>
#include <string_view>

// Fold a burst of turntable reports into a single row change before requesting
// artwork or a preview. Commands are press edges, even for sub-frame taps.
class MainMenuBrowseInput final {
public:
  enum class Command {
    None, First, Last, PageUp, PageDown, Back, Confirm, SwitchPane, Search, SwitchTab
  };
  struct Frame {
    int rows = 0;
    Command command = Command::None;
  };

  MainMenuBrowseInput(const InputProfile &, MusicSelectInputProcessorConfig);
  void consumeKey(const SDL_KeyboardEvent &);
  void consumeController(const input::PhysicalInputEvent &);
  void disconnectDevice(std::string_view id);
  void reset();
  [[nodiscard]] Frame takeFrame(std::uint64_t now);

private:
  void consumeBinding(const input::PhysicalInputEvent &);
  void updateDirection();
  MusicSelectInputProcessorConfig config_;
  MusicSelectInputBindingAdapter bindings_;
  std::set<input::PhysicalControl> mappedPadButtons_;
  std::set<input::PhysicalControl> heldPadButtons_;
  Frame pending_;
  SDL_Keycode repeatKey_ = SDLK_UNKNOWN;
  bool bindingsUsed_ = false;
  int analogTicks_ = 0;
  int direction_ = 0;
  std::uint64_t nextRepeat_ = 0;
};
