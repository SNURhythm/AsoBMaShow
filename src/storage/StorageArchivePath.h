#pragma once

#include "../utils/Ascii.h"

#include <filesystem>
#include <string>
#include <string_view>

namespace storage_management::archive_detail {

// SQLite stores archive names and recovery paths as UTF-8 with '/' separators.
inline std::string pathText(const std::filesystem::path &path) {
  const auto text = path.generic_u8string();
  return {text.begin(), text.end()};
}

inline std::filesystem::path pathFromText(std::string_view text) {
#ifdef _WIN32
  return std::filesystem::path(std::u8string(text.begin(), text.end()));
#else
  return std::filesystem::path(text);
#endif
}

inline std::string lower(std::string text) {
  for (auto &c : text) c = asobmshow::ascii::lower(c);
  return text;
}

} // namespace storage_management::archive_detail
