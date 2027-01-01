#pragma once

#include <cstdint>
#include <limits>
#include <optional>

namespace result_bad_points {

// BP = observed misses + unplayed notes. BAD in PMS need not consume a note,
// so only the count of passed notes can determine the unplayed remainder.
[[nodiscard]] constexpr std::optional<int>
forStage(int bad, int poor, int kPoor, int totalNotes, int passedNotes) noexcept {
  if (bad < 0 || poor < 0 || kPoor < 0 || passedNotes < 0 || passedNotes > totalNotes)
    return std::nullopt;
  const auto bp = static_cast<std::int64_t>(bad) + poor + kPoor + totalNotes - passedNotes;
  if (bp > std::numeric_limits<int>::max()) return std::nullopt;
  return static_cast<int>(bp);
}

[[nodiscard]] constexpr std::optional<int>
passedNotes(int bad, int poor, int kPoor, int totalNotes, int bp) noexcept {
  const auto observed = forStage(bad, poor, kPoor, totalNotes, totalNotes);
  if (!observed || bp < *observed || bp - *observed > totalNotes) return std::nullopt;
  return totalNotes - (bp - *observed);
}

} // namespace result_bad_points
