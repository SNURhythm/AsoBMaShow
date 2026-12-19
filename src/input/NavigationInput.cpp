#include "NavigationInput.h"

#include <SDL3/SDL_gamepad.h>
#include <algorithm>
#include <cstdlib>
#include <utility>

using Key = MusicSelectAssignedKey;

NavigationInput::NavigationInput(const InputProfile &profile,
                                 MusicSelectInputProcessorConfig config)
    : config_(config), bindings_(profile, config.layout) {
  const auto scopes = musicSelectInputScopes(config.layout);
  for (const auto &binding : profile.bindings) {
    if (binding.control.deviceClass == input::DeviceClass::GameController &&
        binding.control.kind == input::ControlKind::Button &&
        std::ranges::find(scopes, binding.scope) != scopes.end()) {
      mappedPadButtons_.insert(binding.control);
    }
  }
}

void NavigationInput::keyboardBinding(SDL_Scancode code, bool down) {
  consumeBinding({.control = {.deviceId = "keyboard", .index = code},
                  .normalizedValue = down ? 1.0F : 0.0F});
}

void NavigationInput::consumeKey(const SDL_KeyboardEvent &event) {
  const bool down = event.type == SDL_EVENT_KEY_DOWN;
  // Do not inherit repeats from a previous screen, dialog or text field.
  if (down && event.repeat && event.key != repeatKey_) return;
  if (!down) {
    if (event.key == repeatKey_) repeatKey_ = SDLK_UNKNOWN;
    if (event.scancode == heldShift_) heldShift_ = SDL_SCANCODE_UNKNOWN;
    if (pendingShift_ != SDL_SCANCODE_UNKNOWN && event.scancode == pendingShift_)
      keyboardBinding(std::exchange(pendingShift_, SDL_SCANCODE_UNKNOWN), true);
    keyboardBinding(event.scancode, false);
    return;
  }
  pendingShift_ = SDL_SCANCODE_UNKNOWN;
  if (heldShift_ != SDL_SCANCODE_UNKNOWN)
    keyboardBinding(std::exchange(heldShift_, SDL_SCANCODE_UNKNOWN), false);
  if (event.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI | SDL_KMOD_ALT)) {
    if (event.repeat || (event.mod & SDL_KMOD_ALT)) return;
    if (event.key == SDLK_F) pending_.command = Command::Search;
    if (event.key == SDLK_TAB) {
      pending_.command = Command::CycleTab;
      pending_.argument = event.mod & SDL_KMOD_SHIFT ? -1 : 1;
    }
    if (event.key >= SDLK_1 && event.key <= SDLK_5) {
      pending_.command = Command::SelectTab;
      pending_.argument = static_cast<int>(event.key - SDLK_1);
    }
    return;
  }
  switch (event.key) {
  case SDLK_UP: pending_.command = Command::Up; break;
  case SDLK_DOWN: pending_.command = Command::Down; break;
  case SDLK_LEFT: pending_.command = Command::Left; break;
  case SDLK_RIGHT: pending_.command = Command::Right; break;
  case SDLK_PAGEUP: pending_.command = Command::PageUp; break;
  case SDLK_PAGEDOWN: pending_.command = Command::PageDown; break;
  default:
    if (event.repeat) return;
    switch (event.key) {
    case SDLK_HOME: pending_.command = Command::First; return;
    case SDLK_END: pending_.command = Command::Last; return;
    case SDLK_TAB:
      pending_.command = event.mod & SDL_KMOD_SHIFT ? Command::Previous : Command::Next;
      return;
    case SDLK_F2: pending_.command = Command::Options; return;
    case SDLK_F6: pending_.command = Command::SwitchPane; return;
    case SDLK_AC_BACK:
    case SDLK_BACKSPACE:
    case SDLK_ESCAPE: pending_.command = Command::Back; return;
    case SDLK_SPACE:
    case SDLK_RETURN:
    case SDLK_KP_ENTER: pending_.command = Command::Confirm; return;
    case SDLK_LSHIFT:
    case SDLK_RSHIFT:
      // The default keyboard deck binds Shift to scratch. Wait to distinguish
      // a standalone tap or hold from a modifier in a shortcut.
      pendingShift_ = event.scancode;
      shiftDeadline_ = 0;
      return;
    default: keyboardBinding(event.scancode, true); return;
    }
  }
  repeatKey_ = event.key;
}

static NavigationAction padDirection(int button) {
  switch (button) {
  case SDL_GAMEPAD_BUTTON_DPAD_UP: return NavigationAction::Up;
  case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return NavigationAction::Down;
  case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return NavigationAction::Left;
  case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return NavigationAction::Right;
  default: return NavigationAction::None;
  }
}

void NavigationInput::consumeController(const input::PhysicalInputEvent &event) {
  const auto &control = event.control;
  if (control.deviceClass == input::DeviceClass::Keyboard ||
      control.deviceClass == input::DeviceClass::Touch ||
      control.deviceClass == input::DeviceClass::Gyroscope) return;
  if (control.deviceClass == input::DeviceClass::GameController &&
      control.kind == input::ControlKind::Button &&
      !mappedPadButtons_.contains(control)) {
    if (event.normalizedValue <= 0) {
      heldPadButtons_.erase(control);
      if (control == repeatingPad_) repeatingPad_.reset();
    } else if (heldPadButtons_.insert(control).second) {
      if (auto direction = padDirection(control.index); direction != Command::None) {
        repeatingPad_ = control;
        nextPadRepeat_ = 0;
        pending_.command = direction;
      } else {
        switch (control.index) {
        case SDL_GAMEPAD_BUTTON_EAST: pending_.command = Command::Back; break;
        case SDL_GAMEPAD_BUTTON_SOUTH:
        case SDL_GAMEPAD_BUTTON_START: pending_.command = Command::Confirm; break;
        case SDL_GAMEPAD_BUTTON_NORTH: pending_.command = Command::Options; break;
        case SDL_GAMEPAD_BUTTON_WEST: pending_.command = Command::SwitchPane; break;
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:
          pending_.command = Command::CycleTab;
          pending_.argument = control.index == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER ? -1 : 1;
          break;
        case SDL_GAMEPAD_BUTTON_BACK: pending_.command = Command::SwitchTab; break;
        }
      }
    }
    return;
  }
  consumeBinding(event);
}

void NavigationInput::consumeBinding(const input::PhysicalInputEvent &event) {
  bindingsUsed_ = true;
  const auto &state = bindings_.state();
  const bool start = state.start, select = state.select;
  bindings_.consumeForBrowsing(event);
  if (state.start && !start) pending_.command = Command::Confirm;
  if (state.select && !select) {
    selectTap_ = true;
    analogTicks_ = 0;
  }
  for (std::size_t lane = 0; lane < state.keys.size(); ++lane) {
    if (state.changed[lane]) {
      if (musicSelectKeyAssigned(config_.layout, lane, Key::FolderOpen))
        pending_.command = Command::Confirm;
      if (musicSelectKeyAssigned(config_.layout, lane, Key::NextReplay))
        pending_.command = Command::Options;
      if (musicSelectKeyAssigned(config_.layout, lane, Key::FolderClose))
        pending_.command = Command::Back;
    }
    if (state.analogDelta[lane] > 0) {
      if (musicSelectKeyAssigned(config_.layout, lane, Key::Up))
        analogTicks_ += state.analogDelta[lane];
      if (musicSelectKeyAssigned(config_.layout, lane, Key::Down))
        analogTicks_ -= state.analogDelta[lane];
    }
  }
  updateDirection();
  // A deck without a D-pad needs a way out of a wheel-driven list. Hold
  // SELECT to Tab with the turntable. A standalone tap switches tabs.
  if (state.select && (direction_ || pending_.rows || analogTicks_)) focusTurn_ = true;
  if (focusTurn_ || pending_.command != Command::None) selectTap_ = false;
  if (select && !state.select && std::exchange(selectTap_, false))
    pending_.command = Command::SwitchTab;
  bindings_.clearFrameEdges();
}

void NavigationInput::updateDirection() {
  bool previous = false, next = false;
  const auto &state = bindings_.state();
  for (std::size_t lane = 0; lane < state.keys.size(); ++lane) {
    if (!state.keys[lane]) continue;
    // MusicSelectInputProcessor pairs the Up assignment with MoveNext.
    next |= musicSelectKeyAssigned(config_.layout, lane, Key::Up);
    previous |= musicSelectKeyAssigned(config_.layout, lane, Key::Down);
  }
  const int direction = int(next) - int(previous);
  if (direction_ != direction) {
    direction_ = direction;
    pending_.rows += direction;
    nextRepeat_ = 0;
  }
}

NavigationInput::Frame NavigationInput::takeFrame(std::uint64_t now) {
  if (pendingShift_ != SDL_SCANCODE_UNKNOWN) {
    if (!shiftDeadline_) shiftDeadline_ = now + 180;
    else if (now >= shiftDeadline_) {
      heldShift_ = std::exchange(pendingShift_, SDL_SCANCODE_UNKNOWN);
      keyboardBinding(heldShift_, true);
    }
  }
  auto result = std::exchange(pending_, {});
  if (repeatingPad_) {
    if (!nextPadRepeat_) nextPadRepeat_ = now + config_.scrollDurationLowMillis;
    else if (now >= nextPadRepeat_ && result.command == Command::None) {
      result.command = padDirection(repeatingPad_->index);
      nextPadRepeat_ = now + config_.scrollDurationHighMillis;
    }
  }
  const int threshold = std::max(1, config_.analogTicksPerScroll);
  result.rows += analogTicks_ / threshold;
  analogTicks_ %= threshold;
  if (direction_) {
    if (!nextRepeat_) {
      nextRepeat_ = now + config_.scrollDurationLowMillis;
    } else if (now >= nextRepeat_) {
      result.rows += direction_;
      nextRepeat_ = now + config_.scrollDurationHighMillis;
    }
  }
  if (focusTurn_ && result.rows && result.command == Command::None) {
    result.command = result.rows > 0 ? Command::Next : Command::Previous;
    result.argument = std::abs(result.rows);
    result.rows = 0;
  }
  if (focusTurn_ && !bindings_.state().select && !direction_) {
    focusTurn_ = false;
    analogTicks_ = 0;
  }
  return result;
}

void NavigationInput::disconnectDevice(std::string_view id) {
  bindings_.disconnectDevice(id);
  if (repeatingPad_ && repeatingPad_->deviceId == id) repeatingPad_.reset();
  std::erase_if(heldPadButtons_, [id](const auto &button) { return button.deviceId == id; });
  updateDirection();
  pending_ = {};
  analogTicks_ = 0;
  selectTap_ = focusTurn_ = false;
}

void NavigationInput::reset() {
  if (bindingsUsed_) bindings_.reset();
  bindingsUsed_ = false;
  repeatKey_ = SDLK_UNKNOWN;
  pendingShift_ = SDL_SCANCODE_UNKNOWN;
  heldShift_ = SDL_SCANCODE_UNKNOWN;
  selectTap_ = focusTurn_ = false;
  repeatingPad_.reset();
  heldPadButtons_.clear();
  direction_ = analogTicks_ = 0;
  nextRepeat_ = 0;
  pending_ = {};
}
