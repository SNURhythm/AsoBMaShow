#pragma once

#include "BeatorajaHiSpeed.h"
#include "../../bms_parser.hpp"

#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <unordered_map>
#include <vector>

namespace gameplay_hispeed {

struct ChartBpmCalculation {
  ChartBpmSummary hispeed;
  // SongInformation keeps zero for a chart without playable notes, while a
  // fixed Hi-Speed needs a usable fallback even on an empty section.
  double weightedMain = 0.0;
};

[[nodiscard]] inline ChartBpmCalculation calculateChartBpm(
    const bms_parser::Chart &chart, int longNoteModeOverride) {
  ChartBpmCalculation result{
      .hispeed = {.start = chart.Meta.Bpm, .minimum = chart.Meta.MinBpm,
                  .maximum = chart.Meta.MaxBpm}};
  auto &summary = result.hispeed;
  const int mode = chart.Meta.LnMode == 0 ? longNoteModeOverride : chart.Meta.LnMode;
  const auto valid = [](double bpm) { return std::isfinite(bpm) && bpm > 0.0; };
  struct Entry {
    double bpm;
    std::uint32_t hash;
    std::size_t count = 0;
  };
  std::vector<Entry> entries;
  std::unordered_map<std::uint64_t, std::size_t> indices;
  for (const auto *measure : chart.Measures) {
    if (!measure) continue;
    for (const auto *timeline : measure->TimeLines) {
      if (!timeline || !valid(timeline->Bpm)) continue;
      const double bpm = timeline->Bpm;
      if (!valid(summary.minimum) || bpm < summary.minimum) summary.minimum = bpm;
      if (!valid(summary.maximum) || bpm > summary.maximum) summary.maximum = bpm;
      const auto bits = std::bit_cast<std::uint64_t>(bpm);
      const auto [index, inserted] = indices.try_emplace(bits, entries.size());
      if (inserted) {
        const auto hash = static_cast<std::uint32_t>(bits ^ (bits >> 32U));
        entries.push_back({bpm, hash ^ (hash >> 16U)});
      }
      auto &entry = entries[index->second];
      for (const auto *note : timeline->Notes) {
        // BMS also stores mines in ordinary lane slots. Only CN and HCN
        // count a second endpoint, using the effective type of the head.
        if (!note || dynamic_cast<const bms_parser::LandmineNote *>(note)) continue;
        const auto *hold = dynamic_cast<const bms_parser::LongNote *>(note);
        if (hold && hold->IsTail()) {
          const auto type = bms_parser::ResolveLongNoteType(hold->Head->Type, mode);
          if (type != bms_parser::LongNoteType::ChargeNote &&
              type != bms_parser::LongNoteType::HellChargeNote) continue;
        }
        ++entry.count;
      }
    }
  }

  // Pinned OpenJDK HashMap visits lower buckets first, then insertion order
  // within each bucket. The strict winner on a tie is the first such entry.
  std::size_t capacity = 16;
  while (entries.size() > capacity - capacity / 4 &&
         capacity <= std::numeric_limits<std::size_t>::max() / 2) {
    capacity *= 2;
  }
  std::size_t maximum = 0;
  std::size_t winningBucket = 0;
  for (const auto &entry : entries) {
    const auto bucket = entry.hash & (capacity - 1);
    if (entry.count > maximum || (entry.count == maximum && bucket < winningBucket)) {
      maximum = entry.count;
      winningBucket = bucket;
      result.weightedMain = entry.bpm;
    }
  }
  summary.main = valid(result.weightedMain) ? result.weightedMain
      : valid(summary.start) ? summary.start : summary.minimum;
  if (!valid(summary.minimum)) summary.minimum = summary.start;
  if (!valid(summary.maximum)) summary.maximum = summary.start;
  return result;
}

} // namespace gameplay_hispeed
