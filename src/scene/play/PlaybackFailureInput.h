#pragma once

#include "../MainMenuBrowseInput.h"
#include "../../input/InputDeviceRegistry.h"

#include <SDL3/SDL_timer.h>
#include <atomic>
#include <functional>
#include <utility>

// Gameplay input has already stopped when the failure screen appears. Listen
// only for a fresh selector confirm/back press while Return is available.
class PlaybackFailureInput final {
public:
  PlaybackFailureInput(InputDeviceRegistry &registry, const InputProfile &profile,
                       MusicSelectKeyLayout layout, const std::atomic<bool> &background,
                       std::function<void()> onReturn)
      : registry_(registry), input_(profile, {.layout = layout}),
        background_(background), onReturn_(std::move(onReturn)) {
    subscription_ = registry_.subscribeInput([this](const input::PhysicalInputEvent &event) {
      if (!focused_ || background_.load() || event.control.deviceClass == input::DeviceClass::Keyboard) return;
      input_.consumeController(event);
      checkCommand();
    });
  }

  ~PlaybackFailureInput() { registry_.unsubscribe(subscription_); }
  PlaybackFailureInput(const PlaybackFailureInput &) = delete;
  PlaybackFailureInput &operator=(const PlaybackFailureInput &) = delete;

  void handleEvent(const SDL_Event &event) {
    if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST || event.type == SDL_EVENT_WINDOW_FOCUS_GAINED) {
      focused_ = event.type == SDL_EVENT_WINDOW_FOCUS_GAINED;
      input_.reset();
    }
    if (!focused_ || background_.load()) return;
    if (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) {
      input_.consumeKey(event.key);
      checkCommand();
    }
  }

  void requestReturn() {
    if (auto action = std::exchange(onReturn_, {})) action();
  }

private:
  void checkCommand() {
    using Command = MainMenuBrowseInput::Command;
    const auto command = input_.takeFrame(SDL_GetTicks()).command;
    if (command == Command::Back || command == Command::Confirm) requestReturn();
  }

  InputDeviceRegistry &registry_;
  MainMenuBrowseInput input_;
  const std::atomic<bool> &background_;
  std::function<void()> onReturn_;
  std::uint64_t subscription_ = 0;
  bool focused_ = true;
};
