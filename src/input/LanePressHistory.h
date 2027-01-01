#pragma once

#include "../replay/ReplayPlayback.h"

#include <algorithm>
#include <cstdint>
#include <optional>

namespace input {

// One history per physical chart lane. An opposite scratch direction is a
// deliberate turn, even when its press immediately follows a backspin release.
struct LanePressHistory {
  std::int64_t steadyMicros = 0;
  std::optional<replay::LogicalControlKind> kind;

  [[nodiscard]] bool repeats(std::int64_t now, std::int64_t windowMicros,
                             replay::LogicalControlKind next) const noexcept {
    if (kind != next || windowMicros <= 0) return false;
    // Device callbacks can arrive out of timestamp order.
    const auto [earlier, later] = std::minmax(steadyMicros, now);
    const auto elapsed = static_cast<std::uint64_t>(later) -
                         static_cast<std::uint64_t>(earlier);
    return elapsed < static_cast<std::uint64_t>(windowMicros);
  }
};

} // namespace input
