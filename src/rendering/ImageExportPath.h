#pragma once

#include <filesystem>
#include <string>
#include <system_error>
#ifdef __ANDROID__
#include "../AndroidNatives.h"
#include "../platform/AndroidFilePublication.h"
#elif defined(__APPLE__)
#include <cerrno>
#include <stdio.h>
#endif

namespace rendering {

// A private directory reserves the name without exposing an empty PNG. The
// existing image (or another writer's staging file) is never opened for writing.
class ImageExportPath {
public:
  explicit ImageExportPath(const std::filesystem::path &requested) {
    namespace fs = std::filesystem;
    fs::path stageRoot = requested.parent_path();
#ifdef __ANDROID__
    const fs::path files = GetAndroidExternalFilesDir();
    const auto relative = requested.lexically_relative(files / "Documents");
    if (!files.empty() && !relative.empty() && *relative.begin() != "..")
      stageRoot = files; // Outside the DocumentsProvider, on the same volume.
#endif
    for (int suffix = 0; suffix < 1024; ++suffix) {
      auto candidate = requested;
      if (suffix) {
        auto name = requested.stem();
        name += "_" + std::to_string(suffix);
        name += requested.extension();
        candidate.replace_filename(name);
      }
      auto stage = stageRoot / candidate.filename();
      stage += ".partial";
      auto pixels = stage / "pixels";
      std::error_code ec;
      if (!fs::create_directory(stage, ec)) {
        if (!ec || ec == std::errc::file_exists) continue;
        break;
      }
      if (fs::symlink_status(candidate, ec).type() == fs::file_type::not_found) {
        path_ = std::move(candidate);
        stage_ = std::move(stage);
        pixels_ = std::move(pixels);
        return;
      }
      std::error_code ignored;
      fs::remove(stage, ignored);
      if (ec) break;
    }
  }
  ImageExportPath(const ImageExportPath &) = delete;
  ImageExportPath &operator=(const ImageExportPath &) = delete;
  ~ImageExportPath() {
    if (stage_.empty()) return;
    std::error_code ignored;
    std::filesystem::remove(temporaryFile(), ignored);
    std::filesystem::remove(stage_, ignored);
  }

  const auto &path() const noexcept { return path_; }
  const std::filesystem::path &temporaryFile() const noexcept { return pixels_; }

  bool publish(std::error_code &error) const {
#ifdef __ANDROID__
    return android_file::renameNoReplace(temporaryFile(), path_, error);
#elif defined(__APPLE__)
    if (renamex_np(temporaryFile().c_str(), path_.c_str(), RENAME_EXCL) == 0) {
      error.clear();
      return true;
    }
    error.assign(errno, std::generic_category());
    return false;
#else
    std::filesystem::create_hard_link(temporaryFile(), path_, error);
    return !error;
#endif
  }

private:
  std::filesystem::path path_, stage_, pixels_;
};

} // namespace rendering
