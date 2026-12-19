#pragma once

#include <string_view>

namespace play_options {

// A manual assignment maps both sides, including the second scratch.
// Decide and chart preparation must agree before the chart is parsed.
[[nodiscard]] constexpr bool usesSeparatePlayer2Option(
    bool isDoublePlay, std::string_view normalizedPlayer1) {
  return isDoublePlay && !normalizedPlayer1.starts_with("ASSIGN:");
}

} // namespace play_options
