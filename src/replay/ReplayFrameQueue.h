#pragma once

#include "../ThreadCompat.h"
#include "../rendering/FrameSubmission.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace replay_video_export {

// Each slot owns a readback texture by index. The encoder lends the pixel
// buffer until the GPU finishes, then consumes completed buffers in FIFO order.
// Declare the queue after both owners so it can finish outstanding reads even
// on early return or cancellation.
template <class Target, class Encoder> class ReplayFrameQueue {
public:
  ReplayFrameQueue(Target &target, Encoder &encoder, std::stop_token stop)
      : target_(target), encoder_(encoder), stop_(stop),
        slots_(target.textureCount()), currentFrame_(target.advance()) {}

  ReplayFrameQueue(const ReplayFrameQueue &) = delete;
  ReplayFrameQueue &operator=(const ReplayFrameQueue &) = delete;

  ~ReplayFrameQueue() {
    while (pending_ != 0) {
      waitForOldest();
      pop();
    }
  }

  bool render(std::size_t index, long long timeMicros, auto &&draw,
              std::string &error) {
    if (stop_.stop_requested() || !target_.waitForForeground(stop_)) {
      error = "Replay export cancelled";
      return false;
    }
    if (slots_.empty()) {
      error = "Replay export has no readback textures";
      return false;
    }
    while (pending_ != 0 && (pending_ == slots_.size() || oldestReady())) {
      if (!submitOldest(error)) return false;
    }

    const auto waitStart = Clock::now();
    const int acquired = encoder_.acquireFrameBuffer(error);
    bufferWaitMicros += elapsed(waitStart);
    if (acquired < 0) return false;
    const auto buffer = static_cast<std::size_t>(acquired);
    const auto texture = (head_ + pending_) % slots_.size();
    const auto renderStart = Clock::now();
    const rendering::FrameSubmission submission;
    target_.beginFrame();
    const bool rendered = draw();
    if (!rendered || !target_.frameComplete() || !submission.accepted()) {
      if (rendered) error = "Replay frame submission was incomplete";
      // Retire partial offscreen commands without copying this frame.
      currentFrame_ = target_.advance();
      encoder_.releaseFrameBuffer(buffer);
      return false;
    }
    target_.blit(texture);
    drawMicros += elapsed(renderStart);
    const auto advanceStart = Clock::now();
    currentFrame_ = target_.advance();
    frameAdvanceMicros += elapsed(advanceStart);
    const auto requestStart = Clock::now();
    // No allocation can fail between lending frameData and recording its fence.
    const auto expected = target_.read(texture, encoder_.frameData(buffer));
    slots_[texture] = {index, buffer, timeMicros, expected};
    ++pending_;
    readbackRequestMicros += elapsed(requestStart);
    renderSubmitMicros += elapsed(renderStart);
    return true;
  }

  bool drain(std::string &error) {
    while (pending_ != 0) {
      if (!submitOldest(error)) return false;
    }
    return true;
  }

  long long bufferWaitMicros = 0;
  long long renderSubmitMicros = 0;
  long long drawMicros = 0;
  long long frameAdvanceMicros = 0;
  long long readbackRequestMicros = 0;
  long long readbackWaitMicros = 0;

private:
  using Clock = std::chrono::steady_clock;
  static long long elapsed(Clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::microseconds>(
               Clock::now() - start).count();
  }

  struct Slot {
    std::size_t frameIndex;
    std::size_t buffer;
    long long timeMicros;
    std::uint32_t expectedFrame;
  };

  bool oldestReady() const {
    // bgfx frame numbers wrap. Outstanding reads are only a few frames apart.
    return static_cast<std::int32_t>(currentFrame_ - slots_[head_].expectedFrame) >= 0;
  }

  void waitForOldest() {
    while (!oldestReady()) currentFrame_ = target_.advance();
  }

  void pop() {
    head_ = (head_ + 1) % slots_.size();
    --pending_;
  }

  bool submitOldest(std::string &error) {
    const auto start = Clock::now();
    waitForOldest();
    readbackWaitMicros += elapsed(start);
    const auto frame = slots_[head_];
    pop();
    if (stop_.stop_requested()) {
      error = "Replay export cancelled";
      return false;
    }
    return encoder_.submitFrame(frame.buffer, frame.frameIndex, frame.timeMicros,
                                error);
  }

  Target &target_;
  Encoder &encoder_;
  std::stop_token stop_;
  std::vector<Slot> slots_;
  std::uint32_t currentFrame_;
  std::size_t head_ = 0;
  std::size_t pending_ = 0;
};

} // namespace replay_video_export
