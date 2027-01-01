#include "NavigationInput.h"
#include "../music_select/MusicSelectKeyboard.h"

#include <SDL3/SDL_gamepad.h>
#include <algorithm>
#include <cstdlib>
#include <utility>

using Key = MusicSelectAssignedKey;

NavigationInput::NavigationInput(const InputProfile &profile,
                                 MusicSelectInputProcessorConfig config)
    : config_(config), bindings_(profile, config.layout), selector_(config) {
  const auto scopes = musicSelectInputScopes(config.layout);
  for (const auto &binding : profile.bindings) {
    if (std::ranges::find(scopes, binding.scope) == scopes.end()) continue;
    using Kind = input::LogicalActionKind;
    if (binding.action.kind != Kind::Start && binding.action.kind != Kind::Select &&
        !musicSelectKeyIndex(config.layout, binding.scope, binding.action)) {
      continue;
    }
    if (binding.control.deviceClass == input::DeviceClass::GameController &&
        binding.control.kind == input::ControlKind::Button) {
      mappedPadButtons_.insert(binding.control);
    }
    if (binding.control.deviceClass == input::DeviceClass::Keyboard)
      mappedDeckKeys_.insert(binding.control.index);
  }
}

void NavigationInput::keyboardBinding(SDL_Scancode code, bool down) {
  consumeBinding({.control = {.deviceId = "keyboard", .index = code},
                  .normalizedValue = down ? 1.0F : 0.0F});
}

NavigationInput::Command NavigationInput::arrowDirection(SDL_Keycode key) {
  switch (key) {
  case SDLK_UP: return Command::Up;
  case SDLK_DOWN: return Command::Down;
  case SDLK_LEFT: return Command::Left;
  case SDLK_RIGHT: return Command::Right;
  default: return Command::None;
  }
}

void NavigationInput::consumeKey(const SDL_KeyboardEvent &event) {
  const bool down = event.type == SDL_EVENT_KEY_DOWN;
  // Only page keys use native repeat. A new press takes over from a held arrow.
  if (down && event.repeat && (event.key != repeatKey_ || arrowDirection(event.key) != Command::None))
    return;
  if (down && !event.repeat) repeatKey_ = SDLK_UNKNOWN;
  auto &state = bindings_.state();
  // A cabinet encoder may send digits or function keys. Give a mapped
  // lane one action, never a filter change followed by a launch.
  const bool mapped = mappedDeckKeys_.contains(event.scancode) &&
      !(event.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) &&
      ((event.key >= SDLK_0 && event.key <= SDLK_9) ||
       (event.key >= SDLK_F1 && event.key <= SDLK_F12));
  if (!mapped && !event.repeat && (!down || !(event.mod & SDL_KMOD_ALT))) {
    const auto control = musicSelectControlKey(event.key);
    const auto command = musicSelectCommandKey(event);
    if (down && command && (!(event.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) ||
                            event.key == SDLK_F3)) {
      state.commands.insert(*command);
      queueSelectorInput();
    } else if (control && (!down || !(event.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)))) {
      using C = MusicSelectControlKey;
      if (*control == C::Num5 || *control == C::Up || *control == C::Down) {
        if (down) state.controlHeld.insert(*control);
        else state.controlHeld.erase(*control);
        if (*control == C::Num5 || state.start) queueSelectorInput();
      } else if (down && (*control <= C::Num9 || *control == C::Right)) {
        state.controlPressed.insert(*control);
        queueSelectorInput();
      }
    }
  }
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
    if (event.key == SDLK_O) pending_.command = Command::Options;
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
  if (mapped) {
    keyboardBinding(event.scancode, true);
    return;
  }
  if (const auto direction = arrowDirection(event.key); direction != Command::None) {
    pending_.command = direction;
    // Held panels have their own timing for pacemaker and option changes.
    if (!state.start && !state.select && !state.controlHeld.contains(MusicSelectControlKey::Num5)) {
      repeatKey_ = event.key;
      firstArrowRepeat_ = 0;
    }
    return;
  }
  switch (event.key) {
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
    case SDLK_F6: pending_.command = Command::SwitchPane; return;
    case SDLK_AC_BACK:
    case SDLK_BACKSPACE:
    case SDLK_ESCAPE: pending_.command = Command::Back; return;
    case SDLK_SPACE:
      // Space is also lane 4 on the default keyboard deck.
      keyboardBinding(event.scancode, true);
      pending_.command = Command::Confirm;
      return;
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
  const bool detail = (start && select) || state.controlHeld.contains(MusicSelectControlKey::Num5);
  const auto held = detail ? std::ranges::count(state.keys, true) : 0;
  bindings_.consumeForBrowsing(event);
  const bool panelChanged = state.start != start || state.select != select;
  if (panelChanged && config_.layout != MusicSelectKeyLayout::Popn9K) {
    // Flush movement before switching modifiers. A turn and START release
    // can arrive in the same controller pump, in either order.
    const int rows = pending_.rows + analogTicks_ / std::max(1, config_.analogTicksPerScroll);
    if (start && !select && panelStartRows_ != rows)
      selectorInputs_.push_back({.wheel = panelStartRows_ - rows, .start = true});
    panelStartRows_ = rows;
  }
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
  // Pop'n uses the row keys as assist toggles in the SELECT panel.
  if (config_.layout != MusicSelectKeyLayout::Popn9K && state.select && !state.start &&
      (direction_ || pending_.rows || analogTicks_)) focusTurn_ = true;
  if (focusTurn_ || pending_.command != Command::None) selectTap_ = false;
  if (select && !state.select && std::exchange(selectTap_, false))
    pending_.command = Command::SwitchTab;
  // Releasing a duration key rearms its repeat timer before the next tap.
  if (panelChanged || (detail && held > std::ranges::count(state.keys, true)) ||
      std::ranges::any_of(state.changed, [](bool changed) { return changed; }))
    queueSelectorInput();
  bindings_.clearFrameEdges();
}

void NavigationInput::queueSelectorInput() {
  // Preserve chord edges, including a whole tap between two SDL pumps.
  // Analog motion is coalesced separately, just like list browsing.
  selectorInputs_.push_back(bindings_.state());
  bindings_.clearFrameEdges();
}

void NavigationInput::appendShortcuts(Frame &frame, std::uint64_t now) {
  using A = MusicSelectInputActionKind;
  const auto &state = bindings_.state();
  if (selectorInputs_.empty() && !panel_) return;
  if (selectorInputs_.empty()) selectorInputs_.push_back(state);
  for (auto &sample : selectorInputs_) {
    // Ask for the replay intent. Only the destination knows which slots
    // exist or whether the active row is actually a folder.
    sample.selectedReplay = 0;
    std::ranges::fill(sample.analogDelta, 0);
    if (config_.layout != MusicSelectKeyLayout::Popn9K) {
      // Digital and analog scratches already share the list's repeat clock.
      for (std::size_t i = 0; i < sample.keys.size(); ++i) {
        if (musicSelectKeyAssigned(config_.layout, i, Key::Up) ||
            musicSelectKeyAssigned(config_.layout, i, Key::Down)) sample.keys[i] = false;
      }
      if (sample.start && !sample.select && &sample == &selectorInputs_.back())
        sample.wheel = panelStartRows_ - frame.rows;
    }
    if (focusTurn_ && !sample.start) sample.select = false;
    for (const auto &action : selector_.process(std::move(sample), now)) {
      switch (action.kind) {
      case A::SetPanel:
        if (action.value == panel_) continue;
        panel_ = action.value;
        if (!panel_) selector_ = MusicSelectInputProcessor(config_);
        break;
      case A::Event:
        // A single turn can cover many targets. Resolve the final choice
        // once, so a high-resolution encoder doesn't save every step.
        if (action.value == 77 && !frame.shortcuts.empty()) {
          auto &last = frame.shortcuts.back();
          if (last.kind == A::Event && last.value == 77 && last.argument1 == action.argument1) {
            last.argument2 = std::max(1, last.argument2) + 1;
            continue;
          }
        }
        break;
      case A::SongBarChangeTimer:
      case A::BarInput:
      case A::ResetBarInput:
      case A::OptionOpen:
      case A::OptionClose:
      case A::OptionChange:
      case A::ScratchSound:
      case A::MoveNext:
      case A::MovePrevious:
        continue;
      default: break;
      }
      frame.shortcuts.push_back(action);
    }
  }
  selectorInputs_.clear();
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
  if (const auto direction = arrowDirection(repeatKey_); direction != Command::None) {
    if (!firstArrowRepeat_) {
      firstArrowRepeat_ = nextArrowRepeat_ = now + std::max(1, config_.scrollDurationLowMillis);
    } else if (now >= nextArrowRepeat_ && result.command == Command::None) {
      // Repeat movement only. Replaying the original Right press could start a chart.
      result.command = direction;
      constexpr int rampMillis = 1000;
      const int fast = std::max(1, config_.scrollDurationHighMillis);
      const int slow = std::max(fast, std::min(120, config_.scrollDurationLowMillis));
      const int elapsed = static_cast<int>(std::min<std::uint64_t>(now - firstArrowRepeat_, rampMillis));
      const int interval = slow - (slow - fast) * elapsed / rampMillis;
      nextArrowRepeat_ += interval;
      if (nextArrowRepeat_ <= now) nextArrowRepeat_ = now + interval;
    }
  }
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
  appendShortcuts(result, now);
  panelStartRows_ = 0;
  if (focusTurn_ && !bindings_.state().select && !direction_) {
    focusTurn_ = false;
    analogTicks_ = 0;
  }
  return result;
}

void NavigationInput::disconnectDevice(std::string_view id) {
  bindings_.disconnectDevice(id);
  selectorInputs_.clear();
  selector_ = MusicSelectInputProcessor(config_);
  if (repeatingPad_ && repeatingPad_->deviceId == id) repeatingPad_.reset();
  std::erase_if(heldPadButtons_, [id](const auto &button) { return button.deviceId == id; });
  updateDirection();
  pending_ = {};
  panelStartRows_ = analogTicks_ = 0;
  selectTap_ = focusTurn_ = false;
}

void NavigationInput::reset() {
  if (bindingsUsed_ || !bindings_.state().controlHeld.empty()) bindings_.reset();
  selectorInputs_.clear();
  // Keep the last advertised panel until the next frame so a reset (e.g.
  // window focus loss) delivers its release to the owning extension.
  selector_ = MusicSelectInputProcessor(config_);
  bindingsUsed_ = false;
  repeatKey_ = SDLK_UNKNOWN;
  pendingShift_ = SDL_SCANCODE_UNKNOWN;
  heldShift_ = SDL_SCANCODE_UNKNOWN;
  selectTap_ = focusTurn_ = false;
  repeatingPad_.reset();
  heldPadButtons_.clear();
  panelStartRows_ = direction_ = analogTicks_ = 0;
  nextRepeat_ = 0;
  pending_ = {};
}
