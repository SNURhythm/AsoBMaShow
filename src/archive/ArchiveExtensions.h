#pragma once

#include "../utils/Ascii.h"

#include <array>
#include <string>
#include <string_view>

namespace archive_file {

inline constexpr std::array<std::string_view, 22> kArchiveExtensions = {
    ".tar.bz2", ".tar.gz", ".tar.xz", ".tar.zst", ".tbz2", ".tgz",
    ".txz",     ".tzst",   ".zip",    ".zipx",    ".cbz",  ".7z",
    ".cb7",     ".rar",    ".cbr",    ".lzh",     ".lha",  ".tar",
    ".bz2",     ".gz",     ".xz",     ".zst",
};

inline std::string archiveExtensionFromName(std::string_view name) {
  // Longer compound suffixes precede the single compression extensions.
  for (auto extension : kArchiveExtensions) {
    if (asobmshow::ascii::endsWithIgnoreCase(name, extension)) {
      return std::string(extension);
    }
  }
  return {};
}

inline bool isRecognizedArchiveExtension(std::string_view extension) {
  for (auto expected : kArchiveExtensions) {
    if (asobmshow::ascii::equalsIgnoreCase(extension, expected)) return true;
  }
  return false;
}

} // namespace archive_file
