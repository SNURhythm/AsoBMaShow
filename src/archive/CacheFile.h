#pragma once

#include "../RAII.h"
#include "../StableHash.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <system_error>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#endif

namespace archive_file::cache_file {

inline bool isDirectory(const std::filesystem::path &root) {
#ifdef _WIN32
  const auto flags = GetFileAttributesW(root.c_str());
  return flags != INVALID_FILE_ATTRIBUTES && (flags & FILE_ATTRIBUTE_DIRECTORY) &&
         !(flags & FILE_ATTRIBUTE_REPARSE_POINT);
#else
  std::error_code error;
  return std::filesystem::is_directory(std::filesystem::symlink_status(root, error));
#endif
}

// Check the leaf without opening a stream (a FIFO could block the UI). A
// multiply linked file is a cache miss that can be replaced by rename.
inline std::optional<std::uintmax_t> reusableSize(
    const std::filesystem::path &path, std::error_code &error) {
  error.clear();
#ifdef _WIN32
  WIN32_FILE_ATTRIBUTE_DATA info{};
  if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info)) {
    error = {static_cast<int>(GetLastError()), std::system_category()};
    return std::nullopt;
  }
  if (!(info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT |
                                 FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_DEVICE))) {
    if (std::filesystem::hard_link_count(path, error) != 1) return std::nullopt;
    return (static_cast<std::uintmax_t>(info.nFileSizeHigh) << 32U) | info.nFileSizeLow;
  }
#else
  struct stat info {};
  if (::lstat(path.c_str(), &info) != 0) {
    error = {errno, std::generic_category()};
    return std::nullopt;
  }
  if (S_ISREG(info.st_mode) && info.st_size >= 0) {
    if (info.st_nlink != 1) return std::nullopt;
    return static_cast<std::uintmax_t>(info.st_size);
  }
#endif
  error = std::make_error_code(std::errc::invalid_argument);
  return std::nullopt;
}

inline std::uint64_t nextStagingId() {
  static std::atomic<std::uint64_t> counter{
      static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count())};
  return counter.fetch_add(1, std::memory_order_relaxed);
}

// Disposable caches need complete publication, without a durability sync on
// every media file. Never open an existing name for truncation, even on retry.
template <typename Writer>
bool publish(const std::filesystem::path &output, Writer writer) {
  std::filesystem::path staging;
  std::FILE *file = nullptr;
  for (int attempt = 0; attempt < 8; ++attempt) {
    staging = output;
    staging += ".tmp-" + stable_hash::hex64(nextStagingId());
#ifdef _WIN32
    file = _wfopen(staging.c_str(), L"wbx");
#else
    file = std::fopen(staging.c_str(), "wbx");
#endif
    if (file || errno != EEXIST) break;
  }
  if (!file) return false;
  std::error_code error;
  auto cleanup = makeScopeExit([&] {
    if (file) std::fclose(file);
    std::filesystem::remove(staging, error);
  });
  if (!writer(file) || std::ferror(file)) return false;
  if (std::fclose(std::exchange(file, nullptr)) != 0) return false;
  std::filesystem::rename(staging, output, error);
  if (error) return false;
  cleanup.dismiss();
  return true;
}

} // namespace archive_file::cache_file
