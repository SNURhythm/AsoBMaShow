#pragma once

#include "../music_select/MusicSelectInputProcessor.h"

#include <SDL3/SDL_events.h>
#include <utility>

class DecideInput {
public:
  struct Frame { bool skip, cancel; };

  void handleKey(const SDL_KeyboardEvent &event) {
    if (event.repeat) return;
    const bool down = event.type == SDL_EVENT_KEY_DOWN;
    if (event.key == SDLK_RETURN || event.key == SDLK_KP_ENTER) {
      (event.key == SDLK_RETURN ? enterHeld_ : keypadHeld_) = down;
      skipPressed_ |= down;
    } else if (event.key == SDLK_ESCAPE || event.key == SDLK_AC_BACK) {
      (event.key == SDLK_ESCAPE ? escapeHeld_ : backHeld_) = down;
      cancelPressed_ |= down;
    }
  }

  void tap() { skipPressed_ = true; }
  void observeChord(const MusicSelectLogicalInput &keys) {
    cancelPressed_ |= keys.start && keys.select;
  }

  [[nodiscard]] Frame takeFrame(const MusicSelectLogicalInput &keys) {
    // Events can include both edges before advance. Keep a press for one
    // frame and sample held keys again while the skin's input gate is closed.
    bool skip = std::exchange(skipPressed_, false) || enterHeld_ || keypadHeld_;
    for (std::size_t index : {0, 2, 4, 6}) {
      if (index < keys.keys.size()) skip |= keys.keys[index];
      if (index < keys.changed.size()) skip |= keys.changed[index];
    }
    return {skip, std::exchange(cancelPressed_, false) || escapeHeld_ || backHeld_ ||
                      (keys.start && keys.select)};
  }

private:
  bool enterHeld_ = false, keypadHeld_ = false, escapeHeld_ = false, backHeld_ = false;
  bool skipPressed_ = false, cancelPressed_ = false;
};
