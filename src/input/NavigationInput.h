#pragma once

#include "../music_select/MusicSelectInputBindingAdapter.h"
#include "NavigationAction.h"

#include <SDL3/SDL_events.h>
#include <cstdint>
#include <optional>
#include <set>
#include <string_view>
#include <vector>

// Coalesce turntable motion. Discrete actions are press edges, even for
// taps that begin and end between frames.
class NavigationInput final {
public:
  using Command = NavigationAction;
  struct Frame {
    int rows = 0;
    Command command = Command::None;
    int argument = 1;
    // A selector extension may consume the original intent before the
    // ordinary control sees a generic Confirm, Back or focus movement.
    std::vector<MusicSelectInputAction> shortcuts;
  };

  NavigationInput(const InputProfile &, MusicSelectInputProcessorConfig);
  [[nodiscard]] static Command arrowDirection(SDL_Keycode);
  void consumeKey(const SDL_KeyboardEvent &);
  void consumeController(const input::PhysicalInputEvent &);
  void disconnectDevice(std::string_view id);
  void reset();
  [[nodiscard]] Frame takeFrame(std::uint64_t now);

private:
  void consumeBinding(const input::PhysicalInputEvent &);
  void keyboardBinding(SDL_Scancode, bool down);
  void updateDirection();
  void queueSelectorInput();
  void appendShortcuts(Frame &, std::uint64_t now);
  MusicSelectInputProcessorConfig config_;
  MusicSelectInputBindingAdapter bindings_;
  MusicSelectInputProcessor selector_;
  std::vector<MusicSelectLogicalInput> selectorInputs_;
  int panel_ = 0;
  std::set<int> mappedDeckKeys_;
  std::set<input::PhysicalControl> mappedPadButtons_;
  std::set<input::PhysicalControl> heldPadButtons_;
  Frame pending_;
  SDL_Keycode repeatKey_ = SDLK_UNKNOWN;
  std::uint64_t firstArrowRepeat_ = 0;
  std::uint64_t nextArrowRepeat_ = 0;
  SDL_Scancode pendingShift_ = SDL_SCANCODE_UNKNOWN;
  SDL_Scancode heldShift_ = SDL_SCANCODE_UNKNOWN;
  std::uint64_t shiftDeadline_ = 0;
  std::optional<input::PhysicalControl> repeatingPad_;
  std::uint64_t nextPadRepeat_ = 0;
  bool bindingsUsed_ = false;
  bool selectTap_ = false;
  bool focusTurn_ = false;
  int analogTicks_ = 0;
  int panelStartRows_ = 0;
  int direction_ = 0;
  std::uint64_t nextRepeat_ = 0;
};
