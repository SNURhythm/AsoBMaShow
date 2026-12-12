#pragma once

#include "AudioFrameTiming.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

namespace audio::time_stretch {

// Apply one alignment to every channel, even for hard-panned or opposite-phase
// stereo. Summing L+R would leave the search without a signal in the latter case.
inline short analysisSample(short left, short right) noexcept {
  return std::abs(static_cast<int>(left)) >= std::abs(static_cast<int>(right))
      ? left : right;
}

inline short analysisSample(const short *samples, int channels) noexcept {
  if (channels == 1) return samples[0];
  short dominant = analysisSample(samples[0], samples[1]);
  for (int i = 2; i < channels; ++i) dominant = analysisSample(dominant, samples[i]);
  return dominant;
}

struct Blend {
  std::size_t first;
  std::size_t second;
  float weight;
};

// Waveform-similarity overlap-add (WSOLA) for immutable, device-rate PCM.
// The chart clock still advances by incrementQ32. Inside each grain we play
// consecutive samples at their original pitch. The first grain starts on the
// trigger frame, so even live key presses require no buffered output or delay.
class Cursor {
public:
  // As in the mixer, the caller supplies an in-range Q32 position and a
  // validated step (50–200%). read(frame) supplies a signed analysis sample.
  // The caller blends these same two frames in every channel.
  template <typename Read>
  Blend at(std::uint64_t positionQ32, std::uint64_t incrementQ32,
           std::size_t frameCount, int sampleRate, const Read &read) noexcept {
    if (frameCount == 1) return {0, 0, 0.0F};
    if (positionQ32 != nextPosition_ || offset_ == hop_ ||
        incrementQ32 != increment_ || sampleRate != sampleRate_ ||
        frameCount != frameCount_) {
      prepare(positionQ32, incrementQ32, frameCount, sampleRate, read);
    }
    nextPosition_ = positionQ32 + incrementQ32;
    const auto i = offset_++;
    if (i >= fade_) return {current_ + i, current_ + i, 0.0F};
    const float t = static_cast<float>(i + 1) / static_cast<float>(fade_ + 1);
    return {previous_ + i, current_ + i, t * t * (3.0F - 2.0F * t)};
  }

private:
  // Bound the work of seeking into a voice. Restarting at the same grid point
  // in both paths makes clipped exports and mid-voice gain changes continuous.
  static constexpr std::uint32_t kAnchorInterval = 16;
  std::uint64_t nextPosition_ = 0;
  std::uint64_t increment_ = 0;
  std::size_t frameCount_ = 0;
  std::size_t previous_ = 0;
  std::size_t current_ = 0;
  int sampleRate_ = 0;
  std::uint32_t hop_ = 0;
  std::uint32_t offset_ = 0;
  std::uint32_t fade_ = 0;

  template <typename Read>
  void prepare(std::uint64_t position, std::uint64_t step, std::size_t frames,
               int sampleRate, const Read &read) noexcept {
    // A Q32 source position addresses at most UINT32_MAX prepared frames.
    const bool continuous = position == nextPosition_ && step == increment_ &&
                            sampleRate == sampleRate_ && frames == frameCount_;
    frameCount_ = frames;
    increment_ = step;
    sampleRate_ = sampleRate;
    // Keep the interval between grains at most 20 ms in both clocks.
    // Shorten it further for slow playback to avoid repeating drum attacks.
    const auto rate = std::clamp(sampleRate, 1, 384000);
    const auto interval = rate * std::min(step, frame_timing::one) /
                          (50 * std::max(step, frame_timing::one));
    hop_ = static_cast<std::uint32_t>(std::clamp<std::uint64_t>(
        interval, 1, std::max<std::size_t>(1, frames / 4)));
    const auto overlap = hop_ * 2 / 5;
    const auto radius = std::min<std::size_t>(rate / 125, frames / 4);
    const auto outputFrame = position / step;
    const auto grain = outputFrame / hop_;
    offset_ = static_cast<std::uint32_t>(outputFrame % hop_);
    // At an anchor itself we still need the preceding grain's outgoing fade.
    const auto first = continuous || grain == 0
        ? grain : ((grain - 1) / kAnchorInterval) * kAnchorInterval;
    auto origin = position - (outputFrame - first * hop_) * step;
    for (auto index = first; index <= grain; ++index, origin += hop_ * step) {
      previous_ = current_ + hop_;
      if (index == 0) {
        current_ = 0;
        fade_ = 0;
        continue;
      }
      const auto remaining = 1 + ((frames * frame_timing::one - 1) - origin) / step;
      const auto length = std::min<std::uint64_t>(remaining, hop_ + overlap);
      fade_ = static_cast<std::uint32_t>(std::min<std::uint64_t>(remaining, overlap));
      // Align grain centres to the source timeline, with room for the entire
      // outgoing overlap. Never repeat the attack at sample zero.
      const auto centre = (hop_ + overlap) / 2;
      const auto target = (origin >> 32) + ((centre * step) >> 32) - centre;
      const std::size_t limit = frames - length;
      const std::size_t nominal = std::clamp<std::uint64_t>(target, 1, limit);
      current_ = nominal;
      if (fade_ == 0) continue;

      // A seek must make the same decision as a continuous read. At anchors
      // use the prior *nominal* outgoing grain, independent of earlier splices.
      const bool anchor = index % kAnchorInterval == 0;
      const auto prior = static_cast<std::int64_t>(nominal) + hop_ -
                         static_cast<std::int64_t>((hop_ * step) >> 32);
      const std::size_t outgoing = anchor
          ? std::clamp<std::int64_t>(prior, 0, frames - fade_) : previous_;
      if (step > frame_timing::one) {
        if (const auto attack = skippedAttack(outgoing, nominal, read)) {
          current_ = attack;
          continue;
        }
      }

      if (anchor) {
        // Matching the unscaled output position locks sustained tones to their
        // original phase instead of periodically fading against opposite phase.
        // Past the end of slower audio, shift BOTH analysis windows back by
        // the same amount to preserve the lag. Only accept a strong match.
        const auto reference = index * hop_;
        const auto shift = reference > frames - fade_ ? reference - (frames - fade_) : 0;
        if (shift < nominal) {
          if (const auto aligned = match(nominal, limit, radius, reference - shift,
                                         shift, 0.8F, read)) {
            current_ = aligned;
            continue;
          }
        }
      }
      current_ = match(nominal, limit, radius, outgoing, 0, -2.0F, read);
    }
  }

  // At fast rates an entire hit can fall into the gap skipped between two
  // grains. Bring a strong onset to the end of the fade. Probe at roughly
  // half-millisecond intervals, including the quiet part before the onset.
  template <typename Read>
  std::size_t skippedAttack(std::size_t outgoing, std::size_t target,
                            const Read &read) const noexcept {
    const auto middle = outgoing + fade_ / 2;
    if (target <= middle) return 0;
    const auto stride = std::max<std::size_t>(1, hop_ / 30);
    const auto end = target + fade_ / 2;
    const auto peak = [&](std::size_t first, std::size_t last) {
      int value = 0;
      for (std::size_t i = 0; i < last - first; i += stride)
        value = std::max(value, std::abs(static_cast<int>(read(first + i))));
      return value;
    };
    const int loudest = peak(middle, end);
    if (loudest > 32 && loudest > 4 * peak(outgoing, middle)) {
      for (std::size_t i = 0; i < end - middle; i += stride) {
        if (4 * std::abs(static_cast<int>(read(middle + i))) >= loudest)
          return middle + i > fade_ ? middle + i - fade_ : 1;
      }
    }
    return 0;
  }

  template <typename Read>
  std::size_t match(std::size_t target, std::size_t limit, std::size_t radius,
                    std::size_t base, std::size_t shift, float threshold,
                    const Read &read) const noexcept {
    // A sparse normalized cross-correlation and a local refinement keep the
    // search cost bounded even for high-rate output and dense chord attacks.
    constexpr std::size_t kProbes = 16;
    std::array<std::size_t, kProbes> offsets;
    std::array<float, kProbes> reference;
    float energy = 0;
    for (std::size_t i = 0; i < kProbes; ++i) {
      // Stagger samples within each bin to avoid aliasing periodic waveforms.
      offsets[i] = ((i * 32 + (i * 13 % 32)) * fade_) / (32 * kProbes);
      reference[i] = static_cast<float>(read(base + offsets[i]));
      energy += reference[i] * reference[i];
    }
    if (energy == 0) return threshold > 0 ? 0 : target;
    std::size_t best = target;
    float bestScore = -2.0F;
    const auto consider = [&](std::size_t candidate) {
      float dot = 0, sum = energy;
      for (std::size_t i = 0; i < kProbes; ++i) {
        const float sample = static_cast<float>(read(candidate - shift + offsets[i]));
        dot += reference[i] * sample;
        sum += sample * sample;
      }
      // Prefer the nearest equivalent phase so repeated beats stay in sync.
      const float distance = static_cast<float>(static_cast<std::int64_t>(candidate) -
                                               static_cast<std::int64_t>(target)) /
                             static_cast<float>(radius);
      const float score = 2.0F * dot / sum - 0.08F * distance * distance;
      if (score > bestScore) {
        bestScore = score;
        best = candidate;
      }
    };
    const auto lower = std::max(shift, target > radius ? target - radius : 1);
    const auto upper = target + std::min(radius, limit - target);
    const auto stride = (radius + 23) / 24;
    consider(target);
    for (std::size_t i = 0; i <= upper - lower; i += stride) consider(lower + i);
    const auto coarse = best;
    const auto left = coarse - std::min(coarse - lower, stride - 1);
    const auto right = coarse + std::min(upper - coarse, stride - 1);
    for (std::size_t i = 0; i <= right - left; ++i) consider(left + i);
    return bestScore >= threshold ? best : 0;
  }
};

} // namespace audio::time_stretch
