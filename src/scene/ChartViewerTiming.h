#pragma once

#include "../ChartTiming.h"

#include <algorithm>
#include <span>
#include <vector>

namespace chart_viewer_timing {

using Timelines = std::span<const bms_parser::TimeLine *const>;

struct MarkerIndex {
  std::vector<long long> times;
  long long endMicros = 0;

  void reset(Timelines timelines, long long chartEndMicros) {
    endMicros = chartEndMicros;
    times.clear();
    times.reserve(timelines.size());
    for (const auto *timeline : timelines) times.push_back(timeline->Timing);
    if (!std::ranges::is_sorted(times)) std::ranges::sort(times);
  }
};

// Parser timelines are chronological. The first event at an equal timestamp
// wins, except that the preceding STOP still owns its inclusive final instant.
inline double timeToBeatPosition(Timelines timelines, long long lengthMicros,
                                 double totalBeats, long long timeMicros) {
  if (timelines.empty()) return 0.0;
  const auto time = std::max(0LL, timeMicros);
  const auto next = std::lower_bound(timelines.begin(), timelines.end(), time,
      [](const auto *timeline, long long value) { return timeline->Timing < value; });
  if (next == timelines.begin()) {
    const auto *first = timelines.front();
    if (first->Timing <= 0 || first->BeatPosition <= 0.0) return first->BeatPosition;
    return first->BeatPosition * std::clamp(
        static_cast<double>(time) / static_cast<double>(first->Timing), 0.0, 1.0);
  }

  const auto *previous = *std::prev(next);
  const auto start = chart_timing::stopEnd(*previous);
  if (time <= start) return previous->BeatPosition;
  const bool terminal = next == timelines.end();
  const auto end = terminal ? std::max(lengthMicros, previous->Timing) : (*next)->Timing;
  const auto endBeat = terminal ? totalBeats : (*next)->BeatPosition;
  if (terminal && (end <= start || endBeat <= previous->BeatPosition))
    return previous->BeatPosition;
  if (end <= start) return endBeat;
  const auto progress = std::clamp(
      static_cast<double>(chart_timing::subtract(time, start)) /
          static_cast<double>(chart_timing::subtract(end, start)), 0.0, 1.0);
  return previous->BeatPosition + (endBeat - previous->BeatPosition) * progress;
}

// Both the canvas and the source overlay interpolate between stored integer
// endpoints, including the implicit final measure tail and any preceding STOP.
inline long long beatToTimeMicros(Timelines timelines, long long lengthMicros,
                                  double totalBeats, double beatPosition) {
  if (timelines.empty()) return 0;
  constexpr double epsilon = 0.000001;
  const auto beat = std::clamp(beatPosition, 0.0, std::max(0.0, totalBeats));
  const auto next = std::lower_bound(timelines.begin(), timelines.end(), beat,
      [](const auto *timeline, double value) { return timeline->BeatPosition + epsilon < value; });
  if (next == timelines.begin()) {
    const auto *first = timelines.front();
    if (first->BeatPosition <= epsilon || first->Timing <= 0) return first->Timing;
    return chart_timing::rounded(static_cast<double>(first->Timing) *
        std::clamp(beat / first->BeatPosition, 0.0, 1.0));
  }

  const auto *previous = *std::prev(next);
  const auto start = chart_timing::stopEnd(*previous);
  const bool terminal = next == timelines.end();
  const auto end = terminal ? std::max(lengthMicros, previous->Timing) : (*next)->Timing;
  const auto distance = (terminal ? totalBeats : (*next)->BeatPosition) - previous->BeatPosition;
  if (terminal && (distance <= epsilon || end <= start)) return previous->Timing;
  if (distance <= epsilon) return end;
  const auto progress = std::clamp((beat - previous->BeatPosition) / distance, 0.0, 1.0);
  return chart_timing::rounded(static_cast<double>(start) +
      (static_cast<double>(end) - static_cast<double>(start)) * progress);
}

} // namespace chart_viewer_timing
