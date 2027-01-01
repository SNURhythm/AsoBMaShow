#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace skin {

// Earlier JSON defaults can be extensionless. Keep the saved text intact
// and materialize a full filename only for an unambiguous choice.
inline std::optional<std::size_t> skinFileChoiceIndex(
    std::span<const std::string> choices, std::string_view selected) {
  std::optional<std::size_t> stem;
  bool ambiguous = false;
  for (std::size_t i = 0; i < choices.size(); ++i) {
    const std::string_view filename = choices[i];
    if (filename == selected) return i;
    const auto dot = filename.rfind('.');
    if (dot != std::string_view::npos && filename.substr(0, dot) == selected) {
      ambiguous |= stem.has_value();
      stem = i;
    }
  }
  return ambiguous ? std::nullopt : stem;
}

} // namespace skin
