#include "MainMenuBrowseInput.h"

#include <SDL3/SDL_gamepad.h>
#include <algorithm>
#include <utility>

using Key = MusicSelectAssignedKey;

MainMenuBrowseInput::MainMenuBrowseInput(const InputProfile &profile,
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

void MainMenuBrowseInput::consumeKey(const SDL_KeyboardEvent &event) {
  const bool down = event.type == SDL_EVENT_KEY_DOWN;
  // A key first pressed in another scene, dialog or text field can still
  // generate native repeats after the selector recovers focus.
  if (down && event.repeat && event.key != repeatKey_) return;
  if (!down && event.key == repeatKey_) repeatKey_ = SDLK_UNKNOWN;
  if (down && (event.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI | SDL_KMOD_ALT))) {
    if (!event.repeat && event.key == SDLK_F && !(event.mod & SDL_KMOD_ALT))
      pending_.command = Command::Search;
    return;
  }
  if (down) {
    if (event.key == SDLK_UP || event.key == SDLK_DOWN ||
        event.key == SDLK_PAGEUP || event.key == SDLK_PAGEDOWN)
      repeatKey_ = event.key;
    switch (event.key) {
    case SDLK_UP: --pending_.rows; return;
    case SDLK_DOWN: ++pending_.rows; return;
    case SDLK_PAGEUP: pending_.command = Command::PageUp; return;
    case SDLK_PAGEDOWN: pending_.command = Command::PageDown; return;
    default: break;
    }
    if (event.repeat) return;
    switch (event.key) {
    case SDLK_HOME: pending_.command = Command::First; return;
    case SDLK_END: pending_.command = Command::Last; return;
    case SDLK_TAB: pending_.command = Command::SwitchPane; return;
    case SDLK_LEFT:
    case SDLK_BACKSPACE:
    case SDLK_ESCAPE: pending_.command = Command::Back; return;
    case SDLK_RIGHT:
    case SDLK_RETURN:
    case SDLK_KP_ENTER: pending_.command = Command::Confirm; return;
    default: break;
    }
  }
  // Handle keyboard encoders here, where modifiers and text focus are known.
  // The registry's copy of the same scancode is deliberately ignored.
  consumeBinding({.control = {.deviceId = "keyboard", .index = event.scancode},
                  .normalizedValue = down ? 1.0F : 0.0F});
}

void MainMenuBrowseInput::consumeController(const input::PhysicalInputEvent &event) {
  const auto &control = event.control;
  if (control.deviceClass == input::DeviceClass::Keyboard ||
      control.deviceClass == input::DeviceClass::Touch ||
      control.deviceClass == input::DeviceClass::Gyroscope) return;
  if (control.deviceClass == input::DeviceClass::GameController &&
      control.kind == input::ControlKind::Button &&
      !mappedPadButtons_.contains(control)) {
    if (event.normalizedValue <= 0) {
      heldPadButtons_.erase(control);
      updateDirection();
    } else if (heldPadButtons_.insert(control).second) {
      switch (control.index) {
      case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
      case SDL_GAMEPAD_BUTTON_DPAD_UP: updateDirection(); break;
      case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
      case SDL_GAMEPAD_BUTTON_EAST: pending_.command = Command::Back; break;
      case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
      case SDL_GAMEPAD_BUTTON_SOUTH:
      case SDL_GAMEPAD_BUTTON_START: pending_.command = Command::Confirm; break;
      case SDL_GAMEPAD_BUTTON_BACK: pending_.command = Command::SwitchTab; break;
      }
    }
    return;
  }
  consumeBinding(event);
}

void MainMenuBrowseInput::consumeBinding(const input::PhysicalInputEvent &event) {
  bindingsUsed_ = true;
  const auto &state = bindings_.state();
  const bool start = state.start, select = state.select;
  bindings_.consumeForBrowsing(event);
  if (state.start && !start) pending_.command = Command::Confirm;
  if (state.select && !select) pending_.command = Command::SwitchTab;
  for (std::size_t lane = 0; lane < state.keys.size(); ++lane) {
    if (state.changed[lane]) {
      if (musicSelectKeyAssigned(config_.layout, lane, Key::FolderOpen))
        pending_.command = Command::Confirm;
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
  bindings_.clearFrameEdges();
}

void MainMenuBrowseInput::updateDirection() {
  bool previous = false, next = false;
  for (const auto &button : heldPadButtons_) {
    previous |= button.index == SDL_GAMEPAD_BUTTON_DPAD_UP;
    next |= button.index == SDL_GAMEPAD_BUTTON_DPAD_DOWN;
  }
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

MainMenuBrowseInput::Frame MainMenuBrowseInput::takeFrame(std::uint64_t now) {
  auto result = std::exchange(pending_, {});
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
  return result;
}

void MainMenuBrowseInput::disconnectDevice(std::string_view id) {
  bindings_.disconnectDevice(id);
  std::erase_if(heldPadButtons_, [id](const auto &button) { return button.deviceId == id; });
  updateDirection();
  pending_ = {};
  analogTicks_ = 0;
}

void MainMenuBrowseInput::reset() {
  if (bindingsUsed_) bindings_.reset();
  bindingsUsed_ = false;
  repeatKey_ = SDLK_UNKNOWN;
  heldPadButtons_.clear();
  direction_ = analogTicks_ = 0;
  nextRepeat_ = 0;
  pending_ = {};
}
