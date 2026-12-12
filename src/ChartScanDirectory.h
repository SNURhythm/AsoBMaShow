#pragma once

#include "ArchiveFile.h"
#include "BmsChartFile.h"
#include "path.h"
#include "utils/Ascii.h"

#include <SDL3/SDL.h>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace chart_scan {

struct DirectoryListing {
  // Preserve cached file types for the scanner's symlink check before descent.
  std::vector<std::filesystem::directory_entry> folders;
  std::vector<std::filesystem::path> charts;
  std::vector<std::filesystem::path> archives;
  std::optional<path_t> preview;
  bool hasDocument = false;
  bool healthy = true;
};

using PathView = std::basic_string_view<std::filesystem::path::value_type>;

inline bool hasTextDocumentExtension(const std::filesystem::path &path) {
  return asobmshow::ascii::endsWithIgnoreCase(PathView(path.native()), ".txt");
}

// Beatoraja uses the first preview* audio file when a chart omits #PREVIEW.
inline bool isPreviewAudioFile(const std::filesystem::path &path) {
  using namespace asobmshow::ascii;
  const auto filename = path.filename();
  const PathView name(filename.native());
  return equalsIgnoreCase(name.substr(0, 7), "preview") &&
         (endsWithIgnoreCase(name, ".wav") || endsWithIgnoreCase(name, ".ogg") ||
          endsWithIgnoreCase(name, ".mp3") || endsWithIgnoreCase(name, ".flac"));
}

// A worker lists immediate children only. The scanner decides which folders
// can be traversed after checking recovery markers and private storage.
template <typename ShouldStop>
DirectoryListing listDirectory(const std::filesystem::path &folder,
                               bool requireReadableStorage,
                               const ShouldStop &shouldStop,
                               bool metadataOnly = false) {
  if (shouldStop()) return {.healthy = false};
  DirectoryListing result;
  const auto options = requireReadableStorage
                           ? std::filesystem::directory_options::none
                           : std::filesystem::directory_options::skip_permission_denied;
  std::error_code error;
  std::filesystem::directory_iterator iterator(folder, options, error);
  for (const auto end = std::filesystem::directory_iterator();
       !error && iterator != end; iterator.increment(error)) {
    if (shouldStop()) return {.healthy = false};
    const auto &path = iterator->path();
    std::error_code directoryError;
    if (iterator->is_directory(directoryError) && !directoryError) {
      if (!metadataOnly) result.folders.push_back(*iterator);
      continue;
    }
    if (directoryError) {
      if (requireReadableStorage) {
        result.healthy = false;
        archive_file::appendDebugLogLine("Failed to inspect chart directory " +
                                         fspath_to_utf8(path) + ": " + directoryError.message());
      }
    } else if (!result.hasDocument && hasTextDocumentExtension(path)) {
      // Beatoraja's CONTENT_TEXT checks immediate non-directory children.
      result.hasDocument = true;
    }

    std::error_code typeError;
    if (!iterator->is_regular_file(typeError) || typeError) {
      if (requireReadableStorage && typeError) {
        result.healthy = false;
        archive_file::appendDebugLogLine("Failed to inspect chart file " +
                                         fspath_to_utf8(path) + ": " + typeError.message());
      }
      continue;
    }
    if (!result.preview && isPreviewAudioFile(path)) {
      result.preview = fspath_to_path_t(path.filename());
    }
    if (metadataOnly) {
      if (result.preview && result.hasDocument) break;
      continue;
    }
    if (asobmshow::bms_chart_file::isBmsChartPath(path)) {
      result.charts.push_back(path);
    } else if (archive_file::hasSupportedArchiveExtension(path)) {
      result.archives.push_back(path);
    }
  }
  if (error) {
    result.healthy = false;
    const auto folderText = fspath_to_utf8(folder);
    archive_file::appendDebugLogLine("Failed while scanning chart folder " +
                                     folderText + ": " + error.message());
    SDL_Log("Failed while scanning chart folder %s: %s",
            folderText.c_str(), error.message().c_str());
  }
  return result;
}

} // namespace chart_scan
