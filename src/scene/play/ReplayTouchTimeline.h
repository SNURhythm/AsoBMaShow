#pragma once

#include "../../ReplayData.h"

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

using ReplayTouchTimeline = std::shared_ptr<const std::vector<ReplayTouchSample>>;

// Materialized replays already passed chronological input validation. Keep
// the owner alive even when a renderer outlives the scene's start options.
inline ReplayTouchTimeline verifiedReplayTouches(
    const std::shared_ptr<const ReplayData> &replay) {
  if (!replay || replay->touchSamples.empty()) return {};
  return ReplayTouchTimeline(replay, &replay->touchSamples);
}

// Borrowed and standalone inputs can be unsorted. Freeze one owned copy for
// all consumers and preserve the original order at equal timestamps.
inline ReplayTouchTimeline makeReplayTouchTimeline(
    std::vector<ReplayTouchSample> samples) {
  if (samples.empty()) return {};
  const auto earlier = [](const ReplayTouchSample &a, const ReplayTouchSample &b) {
    return a.songTimeMicros < b.songTimeMicros;
  };
  if (!std::is_sorted(samples.begin(), samples.end(), earlier)) {
    std::stable_sort(samples.begin(), samples.end(), earlier);
  }
  return std::make_shared<const std::vector<ReplayTouchSample>>(std::move(samples));
}
