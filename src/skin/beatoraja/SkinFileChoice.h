#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace skin {

// Unconfigured image, movie and font paths exist only during activation and
// replay-video preflight. Their selected paths never enter a profile or replay.
using SkinWildcardSelections =
    std::map<std::pair<std::uint32_t, std::string>, std::string>;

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

inline bool skinAsciiEqual(std::string_view a, std::string_view b) {
  const auto fold = [](char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
  };
  return std::ranges::equal(a, b, {}, fold, fold);
}

// Choices are complete directory entries. Preserve paths appended to a
// directory pattern and Beatoraja's last-star rule for nested requests.
inline std::optional<std::string> substituteSkinFileChoice(
    std::string_view authored, std::string_view pattern, std::string_view selected,
    std::span<const std::string> choices = {},
    std::size_t limit = std::numeric_limits<std::size_t>::max()) {
  const auto star = authored.rfind('*');
  if (star == std::string_view::npos || !authored.starts_with(pattern)) {
    return std::nullopt;
  }
  auto keep = star;
  if (star < pattern.size()) {
    const auto slash = pattern.rfind('/', star);
    const auto start = slash == std::string_view::npos ? 0 : slash + 1;
    const auto prefix = pattern.substr(start, star - start);
    if (!prefix.empty() && skinAsciiEqual(selected.substr(0, prefix.size()), prefix)) {
      // Some packages only contain the file resolved by the old duplicate
      // prefix rule. Retain it only when the directory listing confirms it.
      const bool legacyOnly =
          std::ranges::find(choices, selected) == choices.end() &&
          std::ranges::any_of(choices, [&](std::string_view candidate) {
            return candidate.starts_with(prefix) && candidate.substr(prefix.size()) == selected;
          });
      if (!legacyOnly) keep = start;
    }
  }
  const auto suffix = authored.substr(pattern.size());
  if (keep > limit || selected.size() > limit - keep ||
      suffix.size() > limit - keep - selected.size()) {
    return std::nullopt;
  }
  std::string result;
  result.reserve(keep + selected.size() + suffix.size());
  result.append(authored.substr(0, keep)).append(selected).append(suffix);
  return result;
}

} // namespace skin
