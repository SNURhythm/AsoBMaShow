#pragma once

#include <SDL3/SDL_events.h>

// A scene can dispatch one mouse motion to several independent view trees.
// Keep no view pointers. Only the outermost dispatch changes the OS cursor.
class TextHoverCursorScope {
public:
  using Setter = void (*)(bool);

  explicit TextHoverCursorScope(const SDL_Event &event, bool inside = true)
      : tracking_(event.type == SDL_EVENT_MOUSE_MOTION && event.motion.which != SDL_TOUCH_MOUSEID) {
    if (!tracking_) return;
    parent_ = current_;
    allowed_ = inside && (!parent_ || parent_->allowed_);
    current_ = this;
  }
  TextHoverCursorScope(const TextHoverCursorScope &) = delete;
  TextHoverCursorScope &operator=(const TextHoverCursorScope &) = delete;
  ~TextHoverCursorScope() {
    if (!tracking_) return;
    current_ = parent_;
    if (parent_) {
      if (requested_) parent_->requested_ = requested_;
      return;
    }
    if (requested_ == applied_) return;
    if (applied_) applied_(false);
    applied_ = requested_;
    if (applied_) applied_(true);
  }

  static void request(Setter setter) {
    if (current_ && current_->allowed_) current_->requested_ = setter;
  }
  static void reset() { applied_ = nullptr; }

private:
  inline static thread_local TextHoverCursorScope *current_ = nullptr;
  inline static thread_local Setter applied_ = nullptr;
  TextHoverCursorScope *parent_ = nullptr;
  Setter requested_ = nullptr;
  bool tracking_;
  bool allowed_ = false;
};
