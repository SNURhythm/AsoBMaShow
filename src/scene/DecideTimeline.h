#pragma once

#include <cstdint>
#include <optional>

// MusicDecide starts timers on the first frame strictly past each threshold.
// A skip or cancellation starts the same authored fade as the scene timeout.
class DecideTimeline {
public:
  enum class Action { Wait, Play, Cancel };

  DecideTimeline(int inputMillis, int sceneMillis, int fadeoutMillis)
      : input_(inputMillis), scene_(sceneMillis), fadeout_(fadeoutMillis) {}

  [[nodiscard]] Action advance(std::int64_t millis, bool skip, bool cancel) {
    if (!inputStart_ && millis > input_) inputStart_ = millis * 1000;
    if (fadeStart_) {
      if (millis - *fadeStart_ / 1000 > fadeout_)
        return cancelled_ ? Action::Cancel : Action::Play;
    } else if (millis > scene_ || (inputStart_ && (skip || cancel))) {
      cancelled_ = millis <= scene_ && cancel;
      fadeStart_ = millis * 1000;
    }
    return Action::Wait;
  }

  [[nodiscard]] bool cancelled() const { return cancelled_; }
  [[nodiscard]] auto inputStartMicros() const { return inputStart_; }
  [[nodiscard]] auto fadeStartMicros() const { return fadeStart_; }

private:
  int input_, scene_, fadeout_;
  std::optional<std::int64_t> inputStart_, fadeStart_;
  bool cancelled_ = false;
};
