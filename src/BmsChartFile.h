#pragma once

#include "utils/Ascii.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <string_view>

namespace asobmshow::bms_chart_file {

inline constexpr std::array<std::string_view, 5> kBmsChartExtensions = {
    ".bms", ".bme", ".bml", ".pms", ".bmson"};

inline bool isBmsChartExtension(std::string_view value) {
  return std::ranges::any_of(kBmsChartExtensions, [value](auto extension) {
    return ascii::equalsIgnoreCase(value, extension);
  });
}

inline bool isBmsChartExtension(std::wstring_view value) {
  return std::ranges::any_of(kBmsChartExtensions, [value](auto extension) {
    return ascii::equalsIgnoreCase(value, extension);
  });
}

inline bool isBmsChartFileName(std::string_view value) {
  return std::ranges::any_of(kBmsChartExtensions, [value](auto extension) {
    return ascii::endsWithIgnoreCase(value, extension);
  });
}

inline bool isBmsChartFileName(std::wstring_view value) {
  return std::ranges::any_of(kBmsChartExtensions, [value](auto extension) {
    return ascii::endsWithIgnoreCase(value, extension);
  });
}

inline bool isBmsChartPath(const std::filesystem::path &path) {
  return isBmsChartExtension(path.extension().native());
}

} // namespace asobmshow::bms_chart_file
