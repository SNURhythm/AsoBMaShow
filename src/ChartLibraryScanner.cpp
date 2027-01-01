#include "ChartLibraryScanner.h"

#include "ArchiveFile.h"
#include "archive/ArchiveSourceAccess.h"
#include "BmsChartFile.h"
#include "BmsMetadataText.h"
#include "CanonicalDigest.h"
#include "ChartScanDirectory.h"
#include "ChartScanWorkScheduler.h"
#include "FileChecksum.h"
#include "ThreadCompat.h"
#include "path.h"
#include "repositories/ChartMembershipActivity.h"
#include "repositories/ChartStorageIdentity.h"
#include "targets.h"
#if TARGET_OS_ANDROID
#include "AndroidNatives.h"
#endif
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/stat.h>
#endif

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {
using asobmshow::bms_metadata::normalizedHash;

struct ScanParserTotals {
  std::atomic_uint64_t charts{0}, read{0}, hash{0}, decode{0}, parse{0};
  struct Sample {
    ScanParserTotals &totals;
    bms_parser::ScanTimings timings;
    std::uint64_t externalRead = 0;
    ~Sample() {
      totals.charts.fetch_add(1, std::memory_order_relaxed);
      totals.read.fetch_add(timings.ReadNanoseconds + externalRead, std::memory_order_relaxed);
      totals.hash.fetch_add(timings.HashNanoseconds, std::memory_order_relaxed);
      totals.decode.fetch_add(timings.DecodeNanoseconds, std::memory_order_relaxed);
      totals.parse.fetch_add(timings.ParseNanoseconds, std::memory_order_relaxed);
    }
  };
};

constexpr int kArchiveParseCheckpointInterval = 100;
// Version 1 discovers bmson; version 2 retries previously unsupported bmson
// modes in unchanged archives. Only missing charts are read: known metadata
// must never be rebuilt by a recognition upgrade.
constexpr int kArchiveChartRecognitionVersion = 2;
// Advance independently of discovery when parsing already indexed charts
// changes (BOM, levels, BPM and meter metadata in this generation).
constexpr int kChartParserGeneration = 1;
constexpr std::size_t kMaxPendingOrdinaryCharts = 512;
constexpr std::size_t kDeleteChunkSize = 512;
constexpr std::size_t kArchiveParseMaxInFlightFiles = 12;
constexpr std::size_t kArchiveParseResultChunkSize =
    kArchiveParseMaxInFlightFiles;
constexpr std::uint64_t kArchiveParseMaxInFlightBytes =
    16ull * 1024ull * 1024ull;
constexpr std::size_t kArchiveDirectConcurrentMinCharts = 16;
constexpr std::size_t kArchiveClassificationPauseInterval = 256;
constexpr const char *kScanCheckpointPhaseArchive = "archive";

bool isFindBmsPrivateStorageDirectory(const std::filesystem::path &path) {
  if (path.empty() || path.parent_path().filename() != "BMSSEARCH") {
    return false;
  }
  return fspath_to_utf8(path.filename()) ==
         ".asobmashow-transactions";
}

using UnzipOutputs = std::vector<ArchiveUnzipRecoveryRecord>;

std::optional<bool> isIncompleteUnzipFolder(
    const std::filesystem::path &path, ChartRepository::Session &session,
    const UnzipOutputs *pending) {
  std::error_code error;
  const auto marker = std::filesystem::symlink_status(
      path / ".asobmashow_unzip_incomplete", error);
  if (error && error != std::errc::no_such_file_or_directory &&
      error != std::errc::not_a_directory) return std::nullopt;
  if (!std::filesystem::is_regular_file(marker)) return false;
  std::optional<UnzipOutputs> records;
  if (!pending) {
    records = session.LoadUnzipRecovery();
    if (!records) return std::nullopt;
    pending = &*records;
  }
  for (const auto &record : *pending) {
    error.clear();
    if (std::filesystem::equivalent(path, record.outputFolder, error) && !error) {
      const bool matches = archive_file::unzipFolderHasMatchingIncompleteMarker(
          record.outputFolder, record.archivePath, record.archiveKey, &error);
      if (error) return std::nullopt;
      if (matches) return true;
    }
  }
  return false;
}

std::optional<bool> hasIncompleteUnzipParent(
    std::filesystem::path path, ChartRepository::Session &session,
    const UnzipOutputs *pending) {
  path = path.lexically_normal();
  std::optional<UnzipOutputs> records;
  if (!pending) {
    records = session.LoadUnzipRecovery();
    if (!records) return std::nullopt;
    pending = &*records;
  }
  if (pending->empty()) return false;
  // Only owned recovery outputs can hide charts. Do not probe marker names
  // above a folder grant: sandboxed system ancestors may be inaccessible.
  while (!path.empty()) {
    std::error_code error;
    const bool accessible = std::filesystem::exists(path, error);
    for (const auto &record : *pending) {
      const auto relative = path.lexically_relative(record.outputFolder.lexically_normal());
      const bool inside = !relative.empty() &&
          std::none_of(relative.begin(), relative.end(), [](const auto &part) { return part == ".."; });
      std::error_code equivalentError;
      const bool same = accessible && !error &&
          std::filesystem::equivalent(path, record.outputFolder, equivalentError);
      if (!inside && !same) continue;
      const bool matches = archive_file::unzipFolderHasMatchingIncompleteMarker(
          record.outputFolder, record.archivePath, record.archiveKey, &equivalentError);
      if (equivalentError && equivalentError != std::errc::no_such_file_or_directory &&
          equivalentError != std::errc::not_a_directory) return std::nullopt;
      if (matches) return true;
    }
    if (!accessible || error) break;
    const auto parent = path.parent_path();
    if (parent == path) break;
    path = parent;
  }
  return false;
}

std::int64_t clampScanInteger(std::uint64_t value) {
  return value > static_cast<std::uint64_t>(
                     std::numeric_limits<std::int64_t>::max())
             ? std::numeric_limits<std::int64_t>::max()
             : static_cast<std::int64_t>(value);
}

bool splitStoredArchiveVirtualPath(const std::filesystem::path &path,
                                   std::filesystem::path &archivePath,
                                   std::filesystem::path &innerPath) {
  archivePath.clear();
  innerPath.clear();
  if (path.empty()) {
    return false;
  }

  std::filesystem::path current;
  bool foundArchive = false;
  for (const auto &part : path.lexically_normal()) {
    if (!foundArchive) {
      current /= part;
      if (archive_file::hasSupportedArchiveExtension(current)) {
        archivePath = current;
        foundArchive = true;
      }
      continue;
    }
    innerPath /= part;
  }

  if (!foundArchive || innerPath.empty()) {
    archivePath.clear();
    innerPath.clear();
    return false;
  }
  return true;
}

bool stopRequested(const std::stop_token *stopToken) {
  return stopToken != nullptr && stopToken->stop_requested();
}

bool parsedChartMetaHasStableIdentity(const bms_parser::ChartMeta &meta) {
  const std::string md5 = normalizedHash(meta.MD5);
  const std::string sha256 = normalizedHash(meta.SHA256);
  return !meta.BmsPath.empty() &&
         canonical_digest::isCanonicalLowerHex(md5, 32) &&
         canonical_digest::isCanonicalLowerHex(sha256, 64);
}

bool reconcileIdentityHasStableIdentity(
    const ChartScanReconcileIdentity &identity) {
  return !identity.path.empty() &&
         canonical_digest::isCanonicalLowerHex(identity.md5, 32) &&
         canonical_digest::isCanonicalLowerHex(identity.sha256, 64);
}

bool parsedChartMetaLooksInsertable(const bms_parser::ChartMeta &meta) {
  return parsedChartMetaHasStableIdentity(meta) &&
         (meta.TotalNotes > 0 || meta.TotalLandmineNotes > 0);
}

struct ParsedChartMetadata {
  bms_parser::ChartMeta meta;
  ChartSequenceFeatures sequenceFeatures;
  bool confirmedEmpty = false;
};

// Playback parsing also rejects a header-only BMS with no initial tempo.
// Confirm that narrow case from a complete bounded read. Unknown directives,
// conditional branches, body lines and unreadable sources remain uncertain.
bool headerOnlyBms(const std::filesystem::path &path, std::span<const unsigned char> bytes) {
  if (bytes.empty() ||
      asobmshow::ascii::equalsIgnoreCase<char>(fspath_to_utf8(path.extension()), ".bmson"))
    return false;
  std::string_view text(reinterpret_cast<const char *>(bytes.data()), bytes.size());
  if (text.find('\0') != text.npos) return false;
  if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
  bool title = false;
  while (!text.empty()) {
    const auto end = text.find_first_of("\r\n");
    auto line = text.substr(0, end);
    text.remove_prefix(end == text.npos ? text.size() : end + 1);
    const auto first = line.find_first_not_of(" \t");
    if (first == line.npos) continue;
    line.remove_prefix(first);
    const auto key = line.substr(0, line.find_first_of(" \t"));
    if (asobmshow::ascii::equalsIgnoreCase(key, "#TITLE")) title = true;
    else if (!asobmshow::ascii::equalsIgnoreCase(key, "#ARTIST") &&
             !asobmshow::ascii::equalsIgnoreCase(key, "#GENRE") &&
             !asobmshow::ascii::equalsIgnoreCase(key, "#PLAYER")) return false;
  }
  return title;
}

ChartSequenceFeatures sequenceFeatures(const bms_parser::ChartScanResult &chart) {
  ChartSequenceFeatures result;
  // Scan computes the same declared-BMP and effective-timeline flags as the
  // full chart traversal, without retaining playable notes or timelines.
  result.hasBga = chart.HasBga;
  result.hasBpmStop = chart.HasBpmStop;
  result.hasScrollChange = chart.HasScrollChange;
  return result;
}

using chart_scan::hasTextDocumentExtension;
using chart_scan::isPreviewAudioFile;

std::filesystem::path normalizedFolder(const std::filesystem::path &path) {
  auto folder = path.lexically_normal();
  if (folder.has_relative_path() && !folder.has_filename()) {
    folder = folder.parent_path();
  }
  return folder;
}

struct ArchiveScanResult {
  bool readable = false;
  bool solid = false;
  int fileCount = 0;
  std::uint64_t uncompressedSize = 0;
  std::vector<std::filesystem::path> innerPaths;
  std::unordered_set<path_t> documentedFolders;
  // Inner-folder path -> preview filename (first preview* audio file seen in
  // that folder), mirroring beatoraja's per-folder preview fallback.
  std::unordered_map<path_t, path_t> folderPreviews;
};

ArchiveScanResult
scanArchiveForChartsOrSolid(const std::filesystem::path &archivePath,
                            const ChartScanPauseCallback &pauseCallback) {
  auto pauseIfNeeded = [&]() {
    return pauseCallback == nullptr || pauseCallback();
  };
  ArchiveScanResult result;
  std::string errorMessage;
  const std::string archiveText = fspath_to_utf8(archivePath);
  archive_file::appendDebugLogLine("Scanning archive for BMS charts: " +
                                   archiveText);
  if (!pauseIfNeeded()) {
    return result;
  }
  const auto entries =
      archive_file::indexedEntries(archivePath, &errorMessage, pauseCallback);
  if (!entries) {
    if (!errorMessage.empty()) {
      SDL_Log("Failed to scan archive %s: %s", archiveText.c_str(),
              errorMessage.c_str());
      archive_file::appendDebugLogLine(
          "Failed to scan archive: " + archiveText + ": " + errorMessage);
    }
    return result;
  }
  result.readable = true;
  std::unordered_set<path_t> seenArchiveChartPaths;
  for (std::size_t entryIndex = 0; entryIndex < entries->size(); ++entryIndex) {
    if (entryIndex > 0 &&
        entryIndex % kArchiveClassificationPauseInterval == 0 &&
        !pauseIfNeeded()) {
      result.readable = false;
      return result;
    }
    const auto &entry = (*entries)[entryIndex];
    if (entry.directory) {
      continue;
    }
    ++result.fileCount;
    const std::uint64_t remaining =
        std::numeric_limits<std::uint64_t>::max() - result.uncompressedSize;
    result.uncompressedSize += std::min(entry.size, remaining);
    if (entry.solid) {
      result.solid = true;
    }
    if (hasTextDocumentExtension(entry.path)) {
      result.documentedFolders.insert(
          fspath_to_path_t(entry.path.parent_path().lexically_normal()));
    }
    if (isPreviewAudioFile(entry.path)) {
      const path_t innerFolder =
          fspath_to_path_t(entry.path.parent_path().lexically_normal());
      result.folderPreviews.emplace(innerFolder,
                                    fspath_to_path_t(entry.path.filename()));
    }
    if (result.solid ||
        !asobmshow::bms_chart_file::isBmsChartPath(entry.path)) {
      continue;
    }
    if (seenArchiveChartPaths.insert(fspath_to_path_t(entry.path)).second) {
      result.innerPaths.push_back(entry.path);
    }
  }
  if (!pauseIfNeeded()) {
    result.readable = false;
    return result;
  }
  if (result.solid) {
    result.innerPaths.clear();
  }

  archive_file::appendDebugLogLine(
      "Archive chart scan complete: " + archiveText +
      " charts=" + std::to_string(result.innerPaths.size()) +
      " entries=" + std::to_string(entries->size()) +
      " files=" + std::to_string(result.fileCount) +
      " solid=" + std::string(result.solid ? "yes" : "no") +
      " estimatedUnpacked=" + std::to_string(result.uncompressedSize));
  if (result.solid) {
    archive_file::appendDebugLogLine(
        "Skipped chart probing for solid archive: " + archiveText);
  }
  return result;
}

std::int64_t fileTimeToSqlNs(std::filesystem::file_time_type time) {
  const auto nanos = std::chrono::duration_cast<std::chrono::nanoseconds>(
                         time.time_since_epoch())
                         .count();
  if (nanos > std::numeric_limits<std::int64_t>::max()) {
    return std::numeric_limits<std::int64_t>::max();
  }
  if (nanos < std::numeric_limits<std::int64_t>::min()) {
    return std::numeric_limits<std::int64_t>::min();
  }
  return static_cast<std::int64_t>(nanos);
}

ChartScanFileState ordinaryChartFileState(const std::filesystem::path &path) {
  ChartScanFileState file{.parserGeneration = kChartParserGeneration};
#if TARGET_OS_ANDROID
  // Providers can omit or cache timestamps. Re-read these files on refresh.
  if (IsAndroidTreePath(path)) return file;
#endif
  // Read both timestamps from the same file. A copy tool can restore mtime
  // after replacing the contents with an equal number of bytes.
  const auto stamp = [](std::int64_t seconds, std::int64_t nanos) {
    constexpr std::int64_t scale = 1'000'000'000;
    constexpr auto maximum = std::numeric_limits<std::int64_t>::max();
    constexpr auto minimum = std::numeric_limits<std::int64_t>::min();
    if (seconds > (maximum - nanos) / scale) return maximum;
    if (seconds < minimum / scale) return minimum;
    return seconds * scale + nanos;
  };
#if defined(_WIN32)
  const auto handle = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) return file;
  FILE_BASIC_INFO basic{};
  LARGE_INTEGER size{};
  const bool valid = GetFileInformationByHandleEx(handle, FileBasicInfo, &basic, sizeof(basic)) &&
                     GetFileSizeEx(handle, &size);
  CloseHandle(handle);
  if (!valid || basic.LastWriteTime.QuadPart < 0 || basic.ChangeTime.QuadPart < 0) return file;
  const auto windowsTime = [&](std::int64_t ticks) {
    return stamp(ticks / 10'000'000 - 11'644'473'600, ticks % 10'000'000 * 100);
  };
  file.size = size.QuadPart;
  file.mtimeNs = windowsTime(basic.LastWriteTime.QuadPart);
  file.changeNs = windowsTime(basic.ChangeTime.QuadPart);
#else
  struct stat status{};
  if (::stat(path.c_str(), &status) != 0 || !S_ISREG(status.st_mode)) return file;
  file.size = status.st_size;
#if defined(__APPLE__)
  const auto modified = status.st_mtimespec;
  const auto changed = status.st_ctimespec;
#else
  const auto modified = status.st_mtim;
  const auto changed = status.st_ctim;
#endif
  file.mtimeNs = stamp(modified.tv_sec, modified.tv_nsec);
  file.changeNs = stamp(changed.tv_sec, changed.tv_nsec);
#endif
  return file;
}

std::int64_t fileTimeToUnixSeconds(std::filesystem::file_time_type time) {
#if defined(_MSC_VER)
  // MSVC's file clock converts through UTC rather than exposing to_sys.
  const auto systemTime = std::chrono::clock_cast<std::chrono::system_clock>(time);
#else
  const auto systemTime = std::chrono::file_clock::to_sys(time);
#endif
  const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(
                           systemTime.time_since_epoch())
                           .count();
  return static_cast<std::int64_t>(seconds);
}

bool archiveFileState(const std::filesystem::path &path,
                      std::int64_t &archiveSize, std::int64_t &mtimeNs) {
  std::uintmax_t size = 0;
  std::filesystem::file_time_type mtime{};
  if (!archive_source::fileState(path, size, mtime)) return false;
  archiveSize =
      clampScanInteger(static_cast<std::uint64_t>(std::min<std::uintmax_t>(
          size, std::numeric_limits<std::uint64_t>::max())));
  mtimeNs = fileTimeToSqlNs(mtime);
  return true;
}

std::string checkpointPathTextForDb(const std::filesystem::path &path) {
  return chart_storage_identity::StoredPathText(path);
}

std::string checkpointInnerPathText(const std::filesystem::path &path) {
  const auto text = path.lexically_normal().generic_u8string();
  return {text.begin(), text.end()};
}

std::optional<archive_file::SourcePreference>
archiveBatchSourcePreference(const std::filesystem::path &archivePath,
                             std::optional<bool> solidHint) {
  if (!archive_file::hasSupportedArchiveExtension(archivePath)) {
    return std::nullopt;
  }
  std::uintmax_t size = 0;
  std::filesystem::file_time_type mtime{};
  if (!archive_source::fileState(archivePath, size, mtime)) {
    return archive_file::SourcePreference{.priority = 3, .archiveSize = 0};
  }
  return archive_file::SourcePreference{
      .priority = solidHint.value_or(false) ? 2 : 1,
      .archiveSize = static_cast<std::uint64_t>(std::min<std::uintmax_t>(
          size, std::numeric_limits<std::uint64_t>::max())),
  };
}

} // namespace

int ChartLibraryScanner::Scan(
    ChartRepository::Session &session,
    const std::vector<std::filesystem::path> &roots,
    const std::stop_token *stopToken,
    ChartScanProgressCallback progressCallback,
    ChartScanPauseCallback pauseCallback,
    ChartScanFlushRequestCallback flushRequestCallback,
    ChartScanFlushCompleteCallback flushCompleteCallback) {
  return ScanWithResult(session, roots, stopToken, std::move(progressCallback),
                        std::move(pauseCallback),
                        std::move(flushRequestCallback),
                        std::move(flushCompleteCallback))
      .changedCount;
}

int ChartLibraryScanner::ScanAdded(
    ChartRepository::Session &session,
    const std::vector<std::filesystem::path> &roots,
    const std::stop_token *stopToken,
    ChartScanProgressCallback progressCallback,
    ChartScanPauseCallback pauseCallback,
    ChartScanFlushRequestCallback flushRequestCallback,
    ChartScanFlushCompleteCallback flushCompleteCallback) {
  return ScanAddedWithResult(session, roots, stopToken,
                             std::move(progressCallback),
                             std::move(pauseCallback),
                             std::move(flushRequestCallback),
                             std::move(flushCompleteCallback))
      .changedCount;
}

ChartScanResult ChartLibraryScanner::ScanWithResult(
    ChartRepository::Session &session,
    const std::vector<std::filesystem::path> &roots,
    const std::stop_token *stopToken,
    ChartScanProgressCallback progressCallback,
    ChartScanPauseCallback pauseCallback,
    ChartScanFlushRequestCallback flushRequestCallback,
    ChartScanFlushCompleteCallback flushCompleteCallback) {
  return ScanImpl(session, roots, ReconcileMode::Full, stopToken,
                  std::move(progressCallback), std::move(pauseCallback),
                  std::move(flushRequestCallback),
                  std::move(flushCompleteCallback));
}

ChartScanResult ChartLibraryScanner::RebuildWithResult(
    ChartRepository::Session &session,
    const std::vector<std::filesystem::path> &roots,
    const std::stop_token *stopToken,
    ChartScanProgressCallback progressCallback,
    ChartScanPauseCallback pauseCallback,
    ChartScanFlushRequestCallback flushRequestCallback,
    ChartScanFlushCompleteCallback flushCompleteCallback) {
  return ScanImpl(session, roots, ReconcileMode::Rebuild, stopToken,
                  std::move(progressCallback), std::move(pauseCallback),
                  std::move(flushRequestCallback), std::move(flushCompleteCallback));
}

ChartScanResult ChartLibraryScanner::ScanAddedWithResult(
    ChartRepository::Session &session,
    const std::vector<std::filesystem::path> &roots,
    const std::stop_token *stopToken,
    ChartScanProgressCallback progressCallback,
    ChartScanPauseCallback pauseCallback,
    ChartScanFlushRequestCallback flushRequestCallback,
    ChartScanFlushCompleteCallback flushCompleteCallback,
    bool requireReadableStorage) {
  return ScanImpl(session, roots, ReconcileMode::None, stopToken,
                  std::move(progressCallback), std::move(pauseCallback),
                  std::move(flushRequestCallback),
                  std::move(flushCompleteCallback), requireReadableStorage);
}

ChartScanResult ChartLibraryScanner::ScanUnzipOutputsWithResult(
    ChartRepository::Session &session,
    const std::vector<std::filesystem::path> &roots,
    const std::stop_token *stopToken,
    ChartScanProgressCallback progressCallback,
    ChartScanPauseCallback pauseCallback) {
  if (roots.empty()) return {};
  return ScanImpl(session, roots, ReconcileMode::Scoped, stopToken,
                  std::move(progressCallback), std::move(pauseCallback), nullptr, nullptr, true);
}

ChartScanResult ChartLibraryScanner::ScanScopedWithResult(
    ChartRepository::Session &session,
    const std::vector<std::filesystem::path> &roots,
    const std::stop_token *stopToken,
    ChartScanProgressCallback progressCallback,
    ChartScanPauseCallback pauseCallback,
    ChartScanFlushRequestCallback flushRequestCallback,
    ChartScanFlushCompleteCallback flushCompleteCallback) {
  return ScanImpl(session, roots, ReconcileMode::Scoped, stopToken,
                  std::move(progressCallback), std::move(pauseCallback),
                  std::move(flushRequestCallback),
                  std::move(flushCompleteCallback), false);
}

ChartScanResult ChartLibraryScanner::ScanImpl(
    ChartRepository::Session &session,
    const std::vector<std::filesystem::path> &roots,
    ReconcileMode reconcileMode,
    const std::stop_token *stopToken,
    ChartScanProgressCallback progressCallback,
    ChartScanPauseCallback pauseCallback,
    ChartScanFlushRequestCallback flushRequestCallback,
    ChartScanFlushCompleteCallback flushCompleteCallback,
    bool requireReadableStorage) {
  if (stopRequested(stopToken)) {
    return {};
  }
  const bool reconcileExisting = reconcileMode != ReconcileMode::None;
  const ChartMembershipActivity updating;
  const bool rebuild = reconcileMode == ReconcileMode::Rebuild;
  std::atomic_bool interrupted{false};
  auto pauseIfNeeded = [&]() {
    return pauseCallback == nullptr || pauseCallback();
  };
  auto shouldStop = [&]() {
    if (interrupted.load(std::memory_order_relaxed)) {
      return true;
    }
    if (stopRequested(stopToken) || !pauseIfNeeded()) {
      interrupted.store(true, std::memory_order_relaxed);
      return true;
    }
    return false;
  };

  auto reportProgress = [&](int current, int total,
                            ChartScanProgressStage stage) {
    if (progressCallback != nullptr) {
      progressCallback(ChartScanProgress{
          .current = current,
          .total = total,
          .stage = stage,
      });
    }
  };

  using ScanClock = std::chrono::steady_clock;
  auto scanPhaseStart = []() { return ScanClock::now(); };
  auto scanPhaseEnd = [&](const char *phase, ScanClock::time_point start) {
    const auto phaseMillis =
        std::chrono::duration_cast<std::chrono::milliseconds>(ScanClock::now() -
                                                              start)
            .count();
    SDL_Log("Chart scan phase: %s took %lld ms", phase,
            static_cast<long long>(phaseMillis));
    archive_file::appendDebugLogLine(std::string("Chart scan phase: ") +
                                     phase + " took " +
                                     std::to_string(phaseMillis) + " ms");
  };
  auto scanPhase = [&](const char *phase) {
    archive_file::appendDebugLogLine(std::string("Chart scan phase begin: ") +
                                     phase);
  };

  reportProgress(0, static_cast<int>(std::max<std::size_t>(roots.size(), 1)),
                 ChartScanProgressStage::Preparing);
  if (shouldStop()) {
    return {};
  }

  const bool unzipOutputs = requireReadableStorage && reconcileMode == ReconcileMode::Scoped;
  std::optional<UnzipOutputs> incompleteOutputs;
  if (unzipOutputs) {
    incompleteOutputs = session.LoadUnzipRecovery();
    if (!incompleteOutputs) return {};
    // Completed outputs represent most or all of the journal during a batch.
    // Filter their absent markers once. Keep uncertain paths for the existing
    // lexical and filesystem-equivalence checks, including directory aliases.
    std::erase_if(*incompleteOutputs, [&](const auto &record) {
      std::error_code error;
      const auto status = std::filesystem::symlink_status(
          record.outputFolder / ".asobmashow_unzip_incomplete", error);
      return error == std::errc::no_such_file_or_directory ||
             error == std::errc::not_a_directory || (!error && !std::filesystem::exists(status));
    });
  }
  const auto *pendingUnzips = incompleteOutputs ? &*incompleteOutputs : nullptr;

  const auto scanSnapshotLoadStart = scanPhaseStart();
  // A normal refresh may be limited to one import destination. Never stat
  // charts or reconcile deletions beyond the trees we actually traverse.
  const auto &scopedRoots = roots;
  const auto withinScope = [&](const std::filesystem::path &path) {
    return std::ranges::any_of(roots, [&](const auto &root) {
      if (root.empty()) return false;
      const auto relative = path.lexically_normal().lexically_relative(root.lexically_normal());
      return !relative.empty() && *relative.begin() != "..";
    });
  };
  const bool fullLibraryCoverage = (reconcileMode == ReconcileMode::Full || rebuild) &&
      std::ranges::all_of(session.SelectEffectiveEntries(), [&](const auto &entry) {
        return withinScope(entry.path);
      });
  ChartScanSnapshot scanSnapshot = session.LoadScanSnapshot(
      reconcileExisting ? ChartScanSnapshotLoad::Reconcile
                        : ChartScanSnapshotLoad::CheckpointOnly, scopedRoots);
  if (rebuild) {
    // Ignore the previous scan's resume state in memory. Its durable copy
    // stays valid if the replacement is rolled back.
    scanSnapshot.checkpoint.reset();
    scanSnapshot.completedArchives.clear();
  }
  // Load only identities and the flags needed to skip unchanged ordinary rows.
  std::vector<ChartScanReconcileIdentity> storedChartIdentities;
  if (reconcileExisting) {
    storedChartIdentities = session.LoadScanReconcileIdentities(scopedRoots);
  }
  scanPhaseEnd("load-scan-snapshot", scanSnapshotLoadStart);
  const ChartScanCheckpoint checkpoint =
      scanSnapshot.checkpoint.value_or(ChartScanCheckpoint{});

  // The database has one shared resume cursor. A scan of another root can
  // commit its own progress and completion markers without replacing it.
  const bool preserveCheckpoint = checkpoint.found && !fullLibraryCoverage &&
      (checkpoint.archivePath.empty() || !withinScope(checkpoint.archivePath));

  // Null means already discovered. Workers only consult the separate immutable
  // set of archive identities during recognition upgrades.
  using Identity = ChartScanReconcileIdentity;
  std::unordered_map<path_t, const Identity *> ordinaryCharts;
  std::unordered_map<path_t, std::vector<const Identity *>> storedByFolder;
  std::vector<std::filesystem::path> staleCharts;
  struct CachedSourcePreferenceUpdate {
    std::filesystem::path archivePath;
    int priority = 0;
    std::uint64_t archiveSize = 0;
  };
  // One source-preference update per archive (all charts inside an archive
  // share the same priority/archive size), keyed by archive path.
  std::unordered_map<path_t, CachedSourcePreferenceUpdate>
      cachedSourcePreferenceUpdates;
  struct SolidArchiveDiff {
    std::filesystem::path path;
    bool solid = false;
    std::uint64_t uncompressedSize = 0;
    int fileCount = 0;
  };
  struct ArchiveCacheDiff {
    std::filesystem::path path;
    bool solid = false;
    std::uint64_t uncompressedSize = 0;
    int fileCount = 0;
    int chartCount = 0;
  };
  std::vector<SolidArchiveDiff> solidArchiveDiffs;
  std::vector<ArchiveCacheDiff> archiveCacheDiffs;
  std::unordered_map<path_t, ArchiveCacheDiff> pendingArchiveCacheDiffs;
  std::vector<std::filesystem::path> staleSolidArchives;
  std::vector<std::filesystem::path> reindexedArchives;
  // Existing rows retained during an additive format-recognition upgrade.
  std::unordered_map<path_t, int> recognitionUpgradeChartCounts;
  std::vector<std::filesystem::path> liveArchivePaths;
  std::unordered_set<path_t> knownArchiveCharts;
  std::unordered_set<path_t> outdatedArchiveCharts;
  std::unordered_map<path_t, int> outdatedChartCounts;
  std::unordered_map<path_t, int> knownArchiveChartCounts;
  std::unordered_map<path_t, int> storedArchiveChartCounts;
  std::unordered_set<path_t> scannedArchivePaths;
  // Folder path (ordinary filesystem folder or archive inner folder) -> preview
  // filename, mirroring beatoraja's per-folder preview fallback: the first
  // preview* audio file in a folder is used for any chart there lacking
  // #PREVIEW. Reconcile fallback changes without rereading chart payloads.
  std::unordered_map<path_t, path_t> folderPreviews;
  ordinaryCharts.reserve(storedChartIdentities.size());
  cachedSourcePreferenceUpdates.reserve(scanSnapshot.archiveCache.size());

  auto scanKey = [](const std::filesystem::path &path) {
    return fspath_to_path_t(path.lexically_normal());
  };

  std::unordered_map<path_t, const ArchiveScanCacheRecord *> archiveCacheByPath;
  archiveCacheByPath.reserve(scanSnapshot.archiveCache.size());
  for (const auto &record : scanSnapshot.archiveCache) {
    archiveCacheByPath.emplace(scanKey(record.path), &record);
  }

  struct ArchiveKnownState {
    bool fileAvailable = false;
    std::int64_t archiveSize = 0;
    std::int64_t mtimeNs = 0;
    bool cacheFound = false;
    ArchiveScanCacheRecord cache;
  };
  std::unordered_map<path_t, ArchiveKnownState> archiveStates;
  auto archiveStateForPath =
      [&](const std::filesystem::path &archivePath) -> ArchiveKnownState & {
    const path_t archiveKey = scanKey(archivePath);
    auto [it, inserted] =
        archiveStates.try_emplace(archiveKey);
    ArchiveKnownState &state = it->second;
    if (inserted) {
      state.fileAvailable =
          archiveFileState(archivePath, state.archiveSize, state.mtimeNs);
      if (state.fileAvailable) {
        if (const auto cache = archiveCacheByPath.find(archiveKey);
            cache != archiveCacheByPath.end()) {
          state.cacheFound = true;
          state.cache = *cache->second;
        }
      }
    }
    return state;
  };

  std::map<std::filesystem::path, ChartFolderScanNode> folderScanNodes;
  std::vector<std::filesystem::path> folderScanRoots;
  const auto observeFolder = [&](const std::filesystem::path &path) {
    std::error_code error;
    const auto modified = std::filesystem::last_write_time(path, error);
    const std::int64_t dateSeconds =
        error ? -1 : fileTimeToUnixSeconds(modified);
    const auto normalized = normalizedFolder(path);
    folderScanNodes.try_emplace(
        normalized, ChartFolderScanNode{.path = fspath_to_path_t(normalized),
                                        .dateSeconds = dateSeconds});
  };

  for (const auto &identity : storedChartIdentities) {
    if (shouldStop()) {
      return {};
    }
    if (!unzipOutputs && !reconcileIdentityHasStableIdentity(identity)) {
      staleCharts.push_back(identity.path);
      continue;
    }

    std::filesystem::path storedArchivePathValue;
    std::filesystem::path storedInnerPath;
    const bool storedArchivePath = splitStoredArchiveVirtualPath(
        identity.path, storedArchivePathValue, storedInnerPath);
    if (storedArchivePath) {
      ++storedArchiveChartCounts[scanKey(storedArchivePathValue)];
      // Reuse the physical archive stat across all of its virtual rows.
      // Fall back to a live split for directories named like archives.
      auto archivePath = storedArchivePathValue;
      std::filesystem::path innerPath;
      const bool available = archiveStateForPath(archivePath).fileAvailable;
      if (available || archive_file::splitVirtualPath(identity.path, archivePath, innerPath)) {
        const auto &archiveState = archiveStateForPath(archivePath);
        const auto archiveKey = scanKey(archivePath);
        ++knownArchiveChartCounts[archiveKey];
        if (identity.file.parserGeneration != kChartParserGeneration)
          ++outdatedChartCounts[archiveKey];
        if (archiveState.fileAvailable && archiveState.cacheFound &&
            archiveState.cache.archiveSize == archiveState.archiveSize &&
            archiveState.cache.mtimeNs == archiveState.mtimeNs &&
            archiveState.cache.chartCount >= 0) {
          if (!archiveState.cache.solid) {
            if (identity.file.parserGeneration != kChartParserGeneration) {
              outdatedArchiveCharts.insert(scanKey(identity.path));
            } else if (archiveState.cache.recognitionVersion < kArchiveChartRecognitionVersion) {
              knownArchiveCharts.insert(scanKey(identity.path));
            }
          }
          cachedSourcePreferenceUpdates[archiveKey] = {
              .archivePath = archivePath,
              .priority = archiveState.cache.solid ? 2 : 1,
              .archiveSize = static_cast<std::uint64_t>(
                  std::max<std::int64_t>(0, archiveState.archiveSize)),
          };
        }
        continue;
      }
    }

    // Folder discovery supplies the document and fallback preview evidence.
    ordinaryCharts.emplace(scanKey(identity.path), &identity);
    storedByFolder[fspath_to_path_t(identity.path.parent_path().lexically_normal())]
        .push_back(&identity);
  }

  for (const auto &solidArchive : scanSnapshot.solidArchives) {
    if (shouldStop()) {
      return {};
    }
    std::int64_t archiveSize = 0;
    std::int64_t mtimeNs = 0;
    if (!archiveFileState(solidArchive.path, archiveSize, mtimeNs)) {
      staleSolidArchives.push_back(solidArchive.path);
    }
  }

  ScanParserTotals parserTotals;
  auto parseChartMeta = [&](const std::filesystem::path &path,
                            const std::vector<unsigned char> *bytes,
                            const std::filesystem::path &parserPath,
                            bool confirmHeader = false)
      -> std::optional<ParsedChartMetadata> {
    const std::string chartText = fspath_to_utf8(path);
    bms_parser::Parser parser;
    ScanParserTotals::Sample sample{parserTotals, {}};
    std::optional<bms_parser::ChartScanResult> chart;
    std::atomic_bool cancelled(false);
#if TARGET_OS_ANDROID
    std::vector<unsigned char> fileBytes;
#endif
    try {
      // Only buffers persist between jobs. Parser state and its random seed
      // remain fresh for each chart, as before.
      thread_local bms_parser::ScanWorkspace workspace;
#if TARGET_OS_ANDROID
      if (!bytes && IsAndroidTreePath(path)) {
        std::string error;
        const auto readStart = std::chrono::steady_clock::now();
        const bool read = archive_file::readFile(path, fileBytes, &error);
        sample.externalRead = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - readStart).count());
        if (!read) {
          SDL_Log("Failed to read chart %s: %s", chartText.c_str(), error.c_str());
          archive_file::appendDebugLogLine("DB read failed: " + chartText + ": " + error);
          return std::nullopt;
        }
        bytes = &fileBytes;
      }
#endif
      if (bytes != nullptr) {
        chart = parser.Scan(*bytes, cancelled, parserPath, workspace, &sample.timings);
        if (chart) {
          chart->Meta.BmsPath = path;
          chart->Meta.Folder = path.parent_path();
        }
      } else {
        chart = parser.Scan(path, cancelled, workspace, &sample.timings);
      }
    } catch (const std::exception &e) {
      SDL_Log("Error parsing %s: %s", chartText.c_str(), e.what());
      archive_file::appendDebugLogLine("DB parse failed: " + chartText + ": " +
                                       e.what());
      return std::nullopt;
    }

    if (!chart) {
      if (confirmHeader && !cancelled && !shouldStop()) {
        std::vector<unsigned char> header;
        constexpr std::size_t limit = 64 * 1024;
        if (!bytes && archive_file::readFileBounded(path, header, limit)) bytes = &header;
        if (bytes && bytes->size() <= limit && headerOnlyBms(path, *bytes)) {
          ParsedChartMetadata empty;
          empty.meta.BmsPath = path;
          empty.confirmedEmpty = true;
          return empty;
        }
      }
      archive_file::appendDebugLogLine("DB parse returned null: " + chartText);
      return std::nullopt;
    }
    if (!parsedChartMetaLooksInsertable(chart->Meta)) {
      SDL_Log("Skipping chart without notes or stable identity: %s",
              chartText.c_str());
      archive_file::appendDebugLogLine(
          "DB skipped chart: " + chartText +
          " notes=" + std::to_string(chart->Meta.TotalNotes) +
          " landmines=" + std::to_string(chart->Meta.TotalLandmineNotes) +
          " md5=" + chart->Meta.MD5 + " sha256=" + chart->Meta.SHA256);
      // A successful, deterministic parse can disprove the previous chart.
      // A failed read or a silent #RANDOM branch cannot.
      if (reconcileExisting && parsedChartMetaHasStableIdentity(chart->Meta) &&
          chart->Meta.RandomValues.empty() && chart->Meta.TotalNotes == 0 &&
          chart->Meta.TotalLandmineNotes == 0) {
        return ParsedChartMetadata{.meta = std::move(chart->Meta), .confirmedEmpty = true};
      }
      return std::nullopt;
    }
    return ParsedChartMetadata{.meta = std::move(chart->Meta),
                               .sequenceFeatures = sequenceFeatures(*chart)};
  };

  struct ArchiveParseBatch {
    std::filesystem::path archivePath;
    std::vector<std::filesystem::path> innerPaths;
    std::vector<bool> hasDocument;
  };

  struct ArchiveParsedChart {
    std::filesystem::path innerPath;
    std::filesystem::path chartPath;
    std::optional<ParsedChartMetadata> meta;
  };

  struct ArchiveParseJobResult {
    std::size_t archiveIndex = 0;
    std::size_t innerStart = 0;
    std::vector<std::filesystem::path> pendingInnerPaths;
    std::optional<std::vector<ArchiveParsedChart>> parsedCharts;
    bool complete = false;
    bool incremental = false;
    std::string errorMessage;
  };

  struct ArchiveParseJobState {
    std::map<std::size_t, std::vector<ArchiveParsedChart>> chunks;
    std::optional<ArchiveParseJobResult> terminalResult;
  };

  struct ArchiveParseJobEvent {
    std::vector<ArchiveParsedChart> parsedCharts;
    std::optional<ArchiveParseJobResult> terminalResult;
  };

  std::mutex archiveParseResultMutex;
  std::condition_variable archiveParseResultCv;

  auto storeArchiveParseStateResult =
      [&](const std::shared_ptr<ArchiveParseJobState> &state,
          ArchiveParseJobResult result) {
        {
          std::lock_guard lock(archiveParseResultMutex);
          state->terminalResult = std::move(result);
        }
        archiveParseResultCv.notify_all();
      };
  auto storeArchiveParseStateChunk =
      [&](const std::shared_ptr<ArchiveParseJobState> &state,
          std::size_t firstInnerIndex,
          std::vector<ArchiveParsedChart> parsedCharts) {
        {
          std::lock_guard lock(archiveParseResultMutex);
          state->chunks.emplace(firstInnerIndex, std::move(parsedCharts));
        }
        archiveParseResultCv.notify_all();
      };

  struct PreparedArchive {
    std::filesystem::path path;
    std::int64_t archiveSize = 0;
    std::int64_t mtimeNs = 0;
    const ArchiveScanCacheRecord *cache = nullptr;
    bool recognitionUpgrade = false;
    int retainedChartCount = 0;
    std::optional<ArchiveScanResult> scan;
  };
  std::vector<PreparedArchive> preparedArchives;
  std::vector<std::future<PreparedArchive>> archiveIndexes;
  const std::size_t entityWorkerCount =
      chart_scan::recommendedWorkerCount(kMaxPendingOrdinaryCharts);
  const std::size_t archiveIoLimit =
      entityWorkerCount > 1 ? entityWorkerCount - 1 : std::size_t{1};

  chart_scan::WorkScheduler entityScheduler(entityWorkerCount, archiveIoLimit);
  std::atomic_bool discoveryHealthy{true};

  struct IndexedArchivePrefetch {
    path_t archiveKey;
    std::filesystem::path archivePath;
    std::vector<std::filesystem::path> innerPaths;
    std::shared_ptr<ArchiveParseJobState> state;
  };
  std::mutex indexedArchivePrefetchMutex;
  std::optional<IndexedArchivePrefetch> heldLargeArchivePrefetch;
  bool multiArchivePrefetchActive = false;
  std::unordered_map<path_t, std::shared_ptr<ArchiveParseJobState>>
      prefetchedArchiveStates;

  struct ArchiveChartPipelineResult {
    std::vector<std::filesystem::path> innerPaths;
    std::optional<std::vector<ArchiveParsedChart>> parsedCharts;
    bool complete = false;
    std::string errorMessage;
  };

  using ArchiveChartPipelineCompletion =
      std::function<void(ArchiveChartPipelineResult)>;
  using ArchiveChartPipelineChunkCompletion =
      std::function<void(std::size_t, std::vector<ArchiveParsedChart>)>;

  struct ArchiveChartPipelineState {
    std::mutex mutex;
    std::condition_variable spaceCv;
    std::filesystem::path archivePath;
    std::vector<std::filesystem::path> innerPaths;
    std::vector<std::optional<ArchiveParsedChart>> parsedSlots;
    ArchiveChartPipelineCompletion completion;
    ArchiveChartPipelineChunkCompletion chunkCompletion;
    std::size_t nextPublished = 0;
    std::size_t pendingTasks = 0;
    std::size_t inFlightFiles = 0;
    std::uint64_t inFlightBytes = 0;
    bool readDone = false;
    bool readOk = false;
    bool published = false;
    std::string errorMessage;
  };

  auto runArchiveChartPipeline = [&](chart_scan::WorkScheduler &scheduler,
                                     std::filesystem::path archivePath,
                                     std::vector<std::filesystem::path>
                                         innerPaths,
                                     ArchiveChartPipelineCompletion completion,
                                     ArchiveChartPipelineChunkCompletion
                                         chunkCompletion) {
    if (innerPaths.empty()) {
      completion({
          .innerPaths = {},
          .parsedCharts = std::vector<ArchiveParsedChart>{},
          .complete = true,
      });
      return;
    }

    std::unordered_map<std::string, std::size_t> sequenceByInnerPath;
    sequenceByInnerPath.reserve(innerPaths.size());
    for (std::size_t index = 0; index < innerPaths.size(); ++index) {
      sequenceByInnerPath.emplace(checkpointInnerPathText(innerPaths[index]),
                                  index);
    }

    if (innerPaths.size() == 1 || entityWorkerCount <= 1) {
      ArchiveChartPipelineResult immediateResult;
      std::vector<std::optional<ArchiveParsedChart>> parsedSlots(
          innerPaths.size());
      const bool readOk = archive_file::readArchiveEntriesStreaming(
          archivePath, innerPaths,
          [&](archive_file::FileData &&file) {
            const auto sequenceIt =
                sequenceByInnerPath.find(checkpointInnerPathText(file.path));
            if (sequenceIt == sequenceByInnerPath.end()) {
              immediateResult.errorMessage =
                  "Archive entry was not in the requested chart batch.";
              return false;
            }
            ArchiveParsedChart parsed{
                .innerPath = file.path,
                .chartPath =
                    archive_file::makeVirtualPath(archivePath, file.path),
            };
            try {
              parsed.meta = parseChartMeta(parsed.chartPath, &file.bytes, file.path);
            } catch (const std::exception &e) {
              immediateResult.errorMessage = e.what();
            } catch (...) {
              immediateResult.errorMessage =
                  "Unknown archive chart parse error.";
            }
            parsedSlots[sequenceIt->second] = std::move(parsed);
            return !shouldStop();
          },
          &immediateResult.errorMessage, pauseCallback);
      const bool complete =
          readOk && !shouldStop() &&
          std::all_of(parsedSlots.begin(), parsedSlots.end(),
                      [](const auto &slot) { return slot.has_value(); });
      if (complete) {
        std::vector<ArchiveParsedChart> parsedCharts;
        parsedCharts.reserve(parsedSlots.size());
        for (auto &slot : parsedSlots) {
          parsedCharts.push_back(std::move(*slot));
        }
        if (chunkCompletion) {
          chunkCompletion(0, std::move(parsedCharts));
        } else {
          immediateResult.parsedCharts = std::move(parsedCharts);
        }
      }
      immediateResult.complete = complete;
      immediateResult.innerPaths = std::move(innerPaths);
      completion(std::move(immediateResult));
      return;
    }

    auto state = std::make_shared<ArchiveChartPipelineState>();
    state->archivePath = std::move(archivePath);
    state->innerPaths = std::move(innerPaths);
    state->parsedSlots.resize(state->innerPaths.size());
    state->completion = std::move(completion);
    state->chunkCompletion = std::move(chunkCompletion);

    auto publishReady = [&, state]() {
      std::optional<std::pair<std::size_t, std::vector<ArchiveParsedChart>>>
          readyChunk;
      ArchiveChartPipelineChunkCompletion publishChunk;
      std::optional<ArchiveChartPipelineResult> completed;
      ArchiveChartPipelineCompletion publish;
      {
        std::lock_guard lock(state->mutex);
        const bool terminal = state->readDone && state->pendingTasks == 0;
        if (state->chunkCompletion) {
          std::size_t readyEnd = state->nextPublished;
          while (readyEnd < state->parsedSlots.size() &&
                 state->parsedSlots[readyEnd].has_value()) {
            ++readyEnd;
          }
          const std::size_t readyCount = readyEnd - state->nextPublished;
          if (readyCount >= kArchiveParseResultChunkSize ||
              (terminal && readyCount > 0)) {
            std::vector<ArchiveParsedChart> parsedCharts;
            parsedCharts.reserve(readyCount);
            const std::size_t firstIndex = state->nextPublished;
            for (std::size_t index = firstIndex; index < readyEnd; ++index) {
              parsedCharts.push_back(std::move(*state->parsedSlots[index]));
              state->parsedSlots[index].reset();
            }
            state->nextPublished = readyEnd;
            readyChunk.emplace(firstIndex, std::move(parsedCharts));
            publishChunk = state->chunkCompletion;
          }
        }

        if (!state->published && terminal) {
          state->published = true;
          const bool complete =
              state->readOk && !shouldStop() &&
              (state->chunkCompletion
                   ? state->nextPublished == state->parsedSlots.size()
                   : std::all_of(
                         state->parsedSlots.begin(), state->parsedSlots.end(),
                         [](const auto &slot) { return slot.has_value(); }));
          ArchiveChartPipelineResult result{
              .innerPaths = std::move(state->innerPaths),
              .complete = complete,
              .errorMessage = std::move(state->errorMessage),
          };
          if (complete && !state->chunkCompletion) {
            std::vector<ArchiveParsedChart> parsedCharts;
            parsedCharts.reserve(state->parsedSlots.size());
            for (auto &slot : state->parsedSlots) {
              parsedCharts.push_back(std::move(*slot));
            }
            result.parsedCharts = std::move(parsedCharts);
          }
          completed = std::move(result);
          publish = std::move(state->completion);
        }
      }
      if (readyChunk.has_value()) {
        publishChunk(readyChunk->first, std::move(readyChunk->second));
      }
      if (completed.has_value()) {
        publish(std::move(*completed));
      }
    };

    std::string readError;
    const bool readOk = archive_file::readArchiveEntriesStreaming(
        state->archivePath, state->innerPaths,
        [&, state, publishReady](archive_file::FileData &&file) mutable {
          const auto sequenceIt =
              sequenceByInnerPath.find(checkpointInnerPathText(file.path));
          if (sequenceIt == sequenceByInnerPath.end()) {
            std::lock_guard lock(state->mutex);
            state->errorMessage =
                "Archive entry was not in the requested chart batch.";
            return false;
          }

          const std::size_t chartIndex = sequenceIt->second;
          const std::uint64_t fileBytes =
              static_cast<std::uint64_t>(file.bytes.size());
          {
            std::unique_lock lock(state->mutex);
            while (!shouldStop()) {
              const bool fileSlotAvailable =
                  state->inFlightFiles < kArchiveParseMaxInFlightFiles;
              const bool byteSlotAvailable = state->inFlightFiles == 0 ||
                                             state->inFlightBytes + fileBytes <=
                                                 kArchiveParseMaxInFlightBytes;
              if (fileSlotAvailable && byteSlotAvailable) {
                break;
              }
              state->spaceCv.wait_for(lock, std::chrono::milliseconds(20));
            }
            if (shouldStop()) {
              return false;
            }
            ++state->pendingTasks;
            ++state->inFlightFiles;
            state->inFlightBytes += fileBytes;
          }

          const bool accepted =
              scheduler.enqueue([&, state, publishReady, chartIndex, fileBytes,
                                 file = std::move(file)]() mutable {
                ArchiveParsedChart parsed{
                    .innerPath = file.path,
                    .chartPath = archive_file::makeVirtualPath(
                        state->archivePath, file.path),
                };
                try {
                  if (!shouldStop()) {
                    parsed.meta = parseChartMeta(parsed.chartPath, &file.bytes, file.path);
                  }
                } catch (const std::exception &e) {
                  std::lock_guard lock(state->mutex);
                  state->errorMessage = e.what();
                } catch (...) {
                  std::lock_guard lock(state->mutex);
                  state->errorMessage = "Unknown chart parse error.";
                }

                {
                  std::lock_guard lock(state->mutex);
                  state->parsedSlots[chartIndex] = std::move(parsed);
                  if (state->pendingTasks > 0) {
                    --state->pendingTasks;
                  }
                  if (state->inFlightFiles > 0) {
                    --state->inFlightFiles;
                  }
                  state->inFlightBytes = fileBytes > state->inFlightBytes
                                             ? 0
                                             : state->inFlightBytes - fileBytes;
                }
                state->spaceCv.notify_all();
                publishReady();
              },
              chart_scan::WorkClass::Cpu,
              [state, publishReady, fileBytes] {
                {
                  std::lock_guard lock(state->mutex);
                  if (state->pendingTasks > 0) {
                    --state->pendingTasks;
                  }
                  if (state->inFlightFiles > 0) {
                    --state->inFlightFiles;
                  }
                  state->inFlightBytes =
                      fileBytes > state->inFlightBytes
                          ? 0
                          : state->inFlightBytes - fileBytes;
                  if (state->errorMessage.empty()) {
                    state->errorMessage = "Archive chart parse cancelled.";
                  }
                }
                state->spaceCv.notify_all();
                publishReady();
              });
          if (!accepted) {
            std::lock_guard lock(state->mutex);
            if (state->pendingTasks > 0) {
              --state->pendingTasks;
            }
            if (state->inFlightFiles > 0) {
              --state->inFlightFiles;
            }
            state->inFlightBytes = fileBytes > state->inFlightBytes
                                       ? 0
                                       : state->inFlightBytes - fileBytes;
            state->errorMessage =
                "Chart scan scheduler rejected an archive entry.";
            state->spaceCv.notify_all();
            return false;
          }
          return true;
        },
        &readError, pauseCallback);
    {
      std::lock_guard lock(state->mutex);
      state->readOk = readOk;
      state->readDone = true;
      if (!readError.empty()) {
        state->errorMessage = std::move(readError);
      }
    }
    publishReady();
  };

  auto activateIndexedArchivePrefetch = [&](IndexedArchivePrefetch prefetch) {
    prefetch.state = std::make_shared<ArchiveParseJobState>();
    prefetchedArchiveStates[prefetch.archiveKey] = prefetch.state;
    return prefetch;
  };

  auto runIndexedArchivePrefetch = [&](IndexedArchivePrefetch prefetch) {
    archive_file::appendDebugLogLine(
        "Prefetching indexed archive chart batch: " +
        fspath_to_utf8(prefetch.archivePath) +
        " requested=" + std::to_string(prefetch.innerPaths.size()));
    auto state = prefetch.state;
    std::vector<std::filesystem::path> errorPaths = prefetch.innerPaths;
    try {
      runArchiveChartPipeline(
          entityScheduler, std::move(prefetch.archivePath),
          std::move(prefetch.innerPaths),
          [&, state](ArchiveChartPipelineResult result) {
            storeArchiveParseStateResult(
                state, ArchiveParseJobResult{
                           .innerStart = 0,
                           .pendingInnerPaths = std::move(result.innerPaths),
                           .parsedCharts = std::move(result.parsedCharts),
                           .complete = result.complete,
                           .incremental = true,
                           .errorMessage = std::move(result.errorMessage),
                       });
          },
          [&, state](std::size_t firstIndex,
                     std::vector<ArchiveParsedChart> parsedCharts) {
            storeArchiveParseStateChunk(state, firstIndex,
                                        std::move(parsedCharts));
          });
    } catch (const std::exception &error) {
      storeArchiveParseStateResult(
          state, ArchiveParseJobResult{
                     .innerStart = 0,
                     .pendingInnerPaths = std::move(errorPaths),
                     .incremental = true,
                     .errorMessage = error.what(),
                 });
      throw;
    } catch (...) {
      storeArchiveParseStateResult(
          state, ArchiveParseJobResult{
                     .innerStart = 0,
                     .pendingInnerPaths = std::move(errorPaths),
                     .incremental = true,
                     .errorMessage = "Unknown indexed archive parse error.",
                 });
      throw;
    }
  };

  auto queueIndexedArchivePrefetch = [&](IndexedArchivePrefetch prefetch) {
    auto queuedPrefetch =
        std::make_shared<IndexedArchivePrefetch>(std::move(prefetch));
    const auto workClass =
        queuedPrefetch->innerPaths.size() >= kArchiveDirectConcurrentMinCharts
            ? chart_scan::WorkClass::ArchiveReadHeavy
            : chart_scan::WorkClass::ArchiveRead;
    if (entityScheduler.enqueue(
            [&, queuedPrefetch] {
              runIndexedArchivePrefetch(std::move(*queuedPrefetch));
            },
            workClass)) {
      return;
    }
    storeArchiveParseStateResult(
        queuedPrefetch->state,
        ArchiveParseJobResult{
            .innerStart = 0,
            .pendingInnerPaths = std::move(queuedPrefetch->innerPaths),
            .incremental = true,
            .errorMessage = "Indexed archive prefetch was not queued.",
        });
  };

  auto prepareArchiveCharts = [&](const PreparedArchive &archive) {
    const auto &scan = *archive.scan;
    if (!scan.readable || scan.solid || scan.innerPaths.empty() || checkpoint.found) {
      return;
    }
    IndexedArchivePrefetch current{
        .archiveKey = scanKey(archive.path),
        .archivePath = archive.path,
        .innerPaths = scan.innerPaths,
    };
    std::lock_guard lock(indexedArchivePrefetchMutex);
    if (entityWorkerCount > 1 && scan.innerPaths.size() >= kArchiveDirectConcurrentMinCharts &&
        !multiArchivePrefetchActive) {
      if (!heldLargeArchivePrefetch) {
        heldLargeArchivePrefetch = std::move(current);
        return;
      }
      multiArchivePrefetchActive = true;
      queueIndexedArchivePrefetch(activateIndexedArchivePrefetch(
          std::move(*heldLargeArchivePrefetch)));
      heldLargeArchivePrefetch.reset();
    }
    queueIndexedArchivePrefetch(activateIndexedArchivePrefetch(std::move(current)));
  };

  // SQLite stays on the scanner thread. Begin only on the first write so a
  // marker lookup during discovery cannot pin an old read snapshot. Nothing
  // staged here becomes durable until every root and index is healthy.
  std::optional<ChartRepository::Session::ScanBatch> scanBatch;
  bool storageHealthy = true;
  std::uint64_t chartUpsertNanoseconds = 0;
  std::vector<std::filesystem::path> upsertedChartPaths;
  auto ensureBatch = [&] {
    if (storageHealthy && !scanBatch) {
      scanBatch = session.BeginScanBatch();
      storageHealthy = scanBatch.has_value();
    }
    return storageHealthy;
  };
  auto recordStorageResult = [&](bool success) {
    storageHealthy = success && storageHealthy;
    return success;
  };
  auto insertChart = [&](ParsedChartMetadata &parsed, bool hasDocument,
                         std::optional<ChartSourcePreference> preference,
                         const Identity *original = nullptr,
                         ChartScanFileState file = {}) {
    if (!ensureBatch()) return false;
    file.parserGeneration = kChartParserGeneration;
    file.explicitPreview = !parsed.meta.Preview.empty();
    if (parsed.meta.Preview.empty()) {
      const auto folder = fspath_to_path_t(parsed.meta.Folder.lexically_normal());
      if (const auto it = folderPreviews.find(folder); it != folderPreviews.end()) {
        parsed.meta.Preview = it->second;
      }
    }
    if (original && original->file == file &&
        original->path == parsed.meta.BmsPath && original->hasDocument == hasDocument &&
        original->md5 == normalizedHash(parsed.meta.MD5) && original->sha256 == normalizedHash(parsed.meta.SHA256) &&
        original->preview == fspath_to_utf8(parsed.meta.Preview)) return true;
    const auto start = ScanClock::now();
    const bool inserted = scanBatch->UpsertChart(
        parsed.meta, preference, hasDocument, parsed.sequenceFeatures, file);
    chartUpsertNanoseconds += static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            ScanClock::now() - start).count());
    if (inserted && !reconcileExisting) {
      upsertedChartPaths.push_back(parsed.meta.BmsPath);
    }
    return recordStorageResult(inserted);
  };

  // Publish exactly one result per accepted job, including failures. Workers
  // never wait for space in the writer queue or touch the scan session.
  auto submit = [&](auto work,
                    chart_scan::WorkClass lane = chart_scan::WorkClass::Cpu) {
    using Result = std::invoke_result_t<decltype(work)>;
    auto result = std::make_shared<std::promise<Result>>();
    auto future = result->get_future();
    if (!entityScheduler.enqueue([&, result, work = std::move(work)] {
          try {
            result->set_value(work());
          } catch (...) {
            discoveryHealthy.store(false, std::memory_order_relaxed);
            result->set_value(Result{});
            throw;
          }
        }, lane)) {
      discoveryHealthy.store(false, std::memory_order_relaxed);
      result->set_value(Result{});
    }
    return future;
  };
  auto discoveryRunning = [&] {
    return storageHealthy && discoveryHealthy.load(std::memory_order_relaxed) &&
           !shouldStop();
  };

  struct PendingChart {
    std::future<std::optional<ParsedChartMetadata>> result;
    bool hasDocument;
    std::optional<Identity> original;
    ChartScanFileState file;
    bool existed;
  };
  std::deque<PendingChart> pendingCharts;
  // An archive checkpoint can commit a prefix of the scan. Retire confirmed
  // empty replacements only in the final successful transaction.
  std::vector<std::filesystem::path> retiredCharts;
  std::vector<std::filesystem::path> unresolvedArchives;
  std::filesystem::path lastIndividualPath;
  int ordinaryCount = 0;
  int deletedCount = 0;
  auto drainCharts = [&](bool waitForOne) {
    // At capacity, refill the worker queue as soon as a slot is free.
    // For extracted folders leave the final result for the cancellable
    // indexing stage, after every source has passed its readability checks.
    while (!pendingCharts.empty() && discoveryRunning()) {
      if (!waitForOne && requireReadableStorage && pendingCharts.size() == 1) break;
      auto &next = pendingCharts.front();
      const auto timeout = std::chrono::milliseconds(waitForOne ? 20 : 0);
      if (next.result.wait_for(timeout) != std::future_status::ready) {
        if (waitForOne) continue;
        break;
      }
      if (auto parsed = next.result.get()) {
        if (parsed->confirmedEmpty) {
          if (next.existed) retiredCharts.push_back(parsed->meta.BmsPath);
        } else {
          insertChart(*parsed, next.hasDocument, ChartSourcePreference{},
                      next.original ? &*next.original : nullptr, next.file);
        }
      }
      pendingCharts.pop_front();
      if (waitForOne) break;
    }
  };

  auto refreshSourcePreference = [&](const Identity &stored) {
    if (stored.needsSourcePreferenceRefresh && ensureBatch()) {
      recordStorageResult(scanBatch->UpdateSourcePreference({.path = stored.path}));
    }
  };
  auto scheduleOrdinaryChart = [&](const std::filesystem::path &path,
                                   bool hasDocument) {
    auto [it, inserted] = ordinaryCharts.try_emplace(scanKey(path), nullptr);
    const Identity *stored = std::exchange(it->second, nullptr);
    if (!inserted && !stored) return;
    if (requireReadableStorage && !std::ifstream(path, std::ios::binary)) {
      discoveryHealthy.store(false, std::memory_order_relaxed);
      archive_file::appendDebugLogLine("Chart source is unreadable: " +
                                       fspath_to_utf8(path));
      return;
    }
    const auto file = ordinaryChartFileState(path);
    if (stored) {
      refreshSourcePreference(*stored);
      const bool candidate = reconcileMode == ReconcileMode::Full && file.size >= 0 &&
          file.parserGeneration == stored->file.parserGeneration &&
          file.size == stored->file.size;
      const bool legacy = candidate && stored->file.changeNs == -1;
      bool matches = candidate && file.mtimeNs == stored->file.mtimeNs &&
                     file.changeNs == stored->file.changeNs;
      if (legacy) {
        // v19 has no change timestamp. Verify the old digest once on the
        // background refresh before trusting the new stamp without parsing.
        std::string error;
        const auto digest = file_checksum::sha256File(path, error, file.size);
        if (!digest || ordinaryChartFileState(path) != file) return;
        matches = *digest == stored->sha256;
      }
      if (matches) {
        auto preview = stored->preview;
        if (!stored->file.explicitPreview) {
          const auto found = folderPreviews.find(scanKey(path.parent_path()));
          preview = found == folderPreviews.end() ? "" : path_t_to_utf8(found->second);
        }
        if ((legacy || stored->hasDocument != hasDocument || stored->preview != preview) && ensureBatch()) {
          recordStorageResult(scanBatch->UpdateChartFolderMetadata(path, hasDocument, preview, file));
        }
        return;
      }
    }
    if (pendingCharts.size() >= kMaxPendingOrdinaryCharts) drainCharts(true);
    if (!discoveryRunning()) return;
    // Archive checkpoints never cover loose files. On resume they use the
    // same queue, with already durable rows filtered by the snapshot above.
    pendingCharts.push_back({submit([&, path, file, existed = stored != nullptr] {
      if (shouldStop()) return std::optional<ParsedChartMetadata>{};
      auto parsed = parseChartMeta(path, nullptr, path, existed);
      // Do not install metadata stamped with another revision of the file.
      if (parsed && file.size >= 0 && ordinaryChartFileState(path) != file)
        parsed.reset();
      return parsed;
    }), hasDocument, unzipOutputs && stored ? std::optional{*stored} : std::nullopt,
        file, stored != nullptr});
    lastIndividualPath = path;
    ++ordinaryCount;
  };

  auto deleteStaleCharts = [&] {
    if (staleCharts.empty() || !ensureBatch()) return;
    if (ordinaryCount == 0) lastIndividualPath = staleCharts.back();
    std::span<const std::filesystem::path> paths(staleCharts);
    while (!paths.empty() && discoveryRunning()) {
      const auto chunk = paths.first(std::min(kDeleteChunkSize, paths.size()));
      if (!recordStorageResult(scanBatch->DeleteCharts(chunk))) return;
      deletedCount += static_cast<int>(chunk.size());
      paths = paths.subspan(chunk.size());
    }
    staleCharts.clear();
  };
#if TARGET_OS_ANDROID
  std::vector<std::string> listedTreePrefixes;
#endif
  auto reconcileMissing = [&](const std::vector<const Identity *> &stored) {
    for (const auto *row : stored) {
      if (!discoveryRunning()) return;
      const auto unseen = ordinaryCharts.find(scanKey(row->path));
      if (unseen == ordinaryCharts.end() || !unseen->second) continue;
      // A direct-file root or a skipped folder can leave live paths unseen.
      bool exists = false;
#if TARGET_OS_ANDROID
      if (IsAndroidTreePath(row->path)) {
        // A successful provider traversal is authoritative. Looking the path
        // up again could return a cached ID for a document that was removed.
        const auto path = row->path.generic_string();
        const bool listed = std::ranges::any_of(listedTreePrefixes, [&](const auto &prefix) {
          return path.starts_with(prefix);
        });
        if (!listed) {
          std::string error;
          exists = ExistsAndroidTreeFile(row->path, error);
          if (!error.empty()) continue;
        }
      } else
#endif
      {
        std::error_code error;
        exists = std::filesystem::exists(row->path, error);
        if (error) {
          // An inaccessible subtree is not evidence that its charts vanished.
          archive_file::appendDebugLogLine("Cannot confirm missing chart: " +
                                           fspath_to_utf8(row->path) + ": " + error.message());
          continue;
        }
      }
      if (exists) {
        refreshSourcePreference(*row);
      } else {
        // If a later overlapping root discovers it again, reparse the file.
        ordinaryCharts.erase(unseen);
        staleCharts.push_back(row->path);
        if (staleCharts.size() >= kDeleteChunkSize) deleteStaleCharts();
      }
    }
    deleteStaleCharts();
  };

  auto scheduleArchivePath = [&](const std::filesystem::path &archivePath) {
    if (requireReadableStorage && !std::ifstream(archivePath, std::ios::binary)) {
      discoveryHealthy.store(false, std::memory_order_relaxed);
      archive_file::appendDebugLogLine("Archive source is unreadable: " +
                                       fspath_to_utf8(archivePath));
      return;
    }
    if (shouldStop()) {
      return;
    }
    const path_t archiveKey = scanKey(archivePath);
    if (!scannedArchivePaths.insert(archiveKey).second) return;

    std::int64_t archiveSize = 0;
    std::int64_t mtimeNs = 0;
    if (!archiveFileState(archivePath, archiveSize, mtimeNs)) {
      discoveryHealthy.store(false, std::memory_order_relaxed);
      archive_file::appendDebugLogLine("Failed to stat archive source: " +
                                       fspath_to_utf8(archivePath));
      return;
    }
    liveArchivePaths.push_back(archivePath);

    const std::string archiveText = fspath_to_utf8(archivePath);
    const auto cacheIt = archiveCacheByPath.find(archiveKey);
    const ArchiveScanCacheRecord *cache =
        cacheIt != archiveCacheByPath.end() ? cacheIt->second : nullptr;
    const bool recognitionUpgrade =
        cache != nullptr && !cache->solid &&
        cache->archiveSize == archiveSize && cache->mtimeNs == mtimeNs &&
        cache->chartCount >= 0 &&
        (rebuild || cache->recognitionVersion < kArchiveChartRecognitionVersion ||
         outdatedChartCounts.contains(archiveKey));
    if (cache != nullptr && cache->archiveSize == archiveSize &&
        cache->mtimeNs == mtimeNs && cache->chartCount >= 0 &&
        !recognitionUpgrade && !rebuild) {
      int knownChartCount = knownArchiveChartCounts.contains(archiveKey)
                                ? knownArchiveChartCounts.at(archiveKey)
                                : 0;
      const int storedChartCount = storedArchiveChartCounts.contains(archiveKey)
                                       ? storedArchiveChartCounts.at(archiveKey)
                                       : 0;
      if (!cache->solid && knownChartCount < cache->chartCount &&
          storedChartCount > knownChartCount) {
        archive_file::appendDebugLogLine(
            "Recovered archive DB chart count by stored path prefix: " +
            archiveText + " splitRows=" + std::to_string(knownChartCount) +
            " storedRows=" + std::to_string(storedChartCount) +
            " cachedCharts=" + std::to_string(cache->chartCount));
        knownChartCount = storedChartCount;
      }
      if (!cache->solid && knownChartCount < cache->chartCount) {
        archive_file::appendDebugLogLine(
            "Archive scan cache incomplete; rescanning: " + archiveText +
            " cachedCharts=" + std::to_string(cache->chartCount) +
            " dbCharts=" + std::to_string(knownChartCount));
      } else {
        preparedArchives.push_back({
            .path = archivePath,
            .archiveSize = archiveSize,
            .mtimeNs = mtimeNs,
            .cache = cache,
        });
        return;
      }
    }
    if (cache != nullptr) {
      archive_file::appendDebugLogLine("Archive scan cache invalidated: " +
                                       archiveText);
    }

    archiveIndexes.push_back(submit(
        [&, archivePath, archiveSize, mtimeNs, recognitionUpgrade, cache] {
          if (shouldStop()) return PreparedArchive{};
          PreparedArchive prepared{
              .path = archivePath,
              .archiveSize = archiveSize,
              .mtimeNs = mtimeNs,
              .recognitionUpgrade = recognitionUpgrade,
              .scan = scanArchiveForChartsOrSolid(archivePath, pauseCallback),
          };
          if (!rebuild && recognitionUpgrade && prepared.scan->readable && !prepared.scan->solid) {
            const auto key = scanKey(archivePath);
            const auto known = knownArchiveChartCounts.find(key);
            if (known != knownArchiveChartCounts.end()) {
              prepared.retainedChartCount = known->second;
            }
            if (const auto stale = outdatedChartCounts.find(key); stale != outdatedChartCounts.end())
              prepared.retainedChartCount -= stale->second;
            // Reuse the index. Recognition changes need missing entries too,
            // whereas parser changes need only previously indexed stale rows.
            std::erase_if(prepared.scan->innerPaths, [&](const auto &path) {
              const auto chart = scanKey(archive_file::makeVirtualPath(archivePath, path));
              return cache->recognitionVersion < kArchiveChartRecognitionVersion
                         ? knownArchiveCharts.contains(chart)
                         : !outdatedArchiveCharts.contains(chart);
            });
          }
          prepareArchiveCharts(prepared);
          return prepared;
        },
        chart_scan::WorkClass::ArchiveIndex));
  };

  // Jobs refer to the scan's local state. Join them before that state can
  // unwind, including when a progress callback throws.
  struct JoinDiscovery {
    chart_scan::WorkScheduler &scheduler;
    ~JoinDiscovery() { scheduler.cancel(); }
  } joinDiscovery{entityScheduler};

  struct PendingFolder {
    std::filesystem::path path;
    std::future<chart_scan::DirectoryListing> listing;
  };
  std::unordered_map<path_t, bool> directFileDocuments;
  int scannedRootCount = 0;
  bool traversalHealthy = true;
  const auto folderTraversalStart = scanPhaseStart();
  const int rootCount =
      static_cast<int>(std::max<std::size_t>(roots.size(), 1));
  deleteStaleCharts();
  for (const auto &root : roots) {
    if (!traversalHealthy || !discoveryRunning()) return {};
    if (root.empty()) continue;
    drainCharts(false);
    reportProgress(scannedRootCount, rootCount,
                   ChartScanProgressStage::ScanningRoots);
    if (!discoveryRunning()) return {};
#if TARGET_OS_ANDROID
    if (IsAndroidTreePath(root)) {
      std::string androidError;
      const bool listed = VisitAndroidTreeChartFiles(
          root, [&](const AndroidTreeChartFile &file) {
            if (!discoveryRunning()) return false;
            if (asobmshow::bms_chart_file::isBmsChartPath(file.path)) {
              scheduleOrdinaryChart(file.path, file.hasDocument);
              drainCharts(false);
            }
            return discoveryRunning();
          }, androidError, stopToken);
      if (!listed) {
        if (!discoveryRunning()) return {};
        traversalHealthy = false;
        archive_file::appendDebugLogLine("Failed while scanning Android chart folder " +
                                         fspath_to_utf8(root) + ": " + androidError);
        SDL_Log("Failed while scanning Android chart folder %s: %s",
                fspath_to_utf8(root).c_str(), androidError.c_str());
      } else {
        listedTreePrefixes.push_back(normalizedFolder(root).generic_string() + "/");
      }
      ++scannedRootCount;
      continue;
    }
#endif
    if (archive_source::isReference(root)) {
      std::int64_t size = 0, mtime = 0;
      if (archive_source::validReference(root) && archiveFileState(root, size, mtime)) {
        scheduleArchivePath(root);
      } else {
        traversalHealthy = false;
        archive_file::appendDebugLogLine("Referenced archive is unavailable: " + fspath_to_utf8(root));
      }
      ++scannedRootCount;
      continue;
    }
    std::error_code error;
    const bool rootExists = std::filesystem::exists(root, error);
    if (error) {
      traversalHealthy = false;
      archive_file::appendDebugLogLine("Failed to check chart folder " +
                                       fspath_to_utf8(root) + ": " + error.message());
      SDL_Log("Failed to check chart folder %s: %s",
              fspath_to_utf8(root).c_str(), error.message().c_str());
      ++scannedRootCount;
      continue;
    }
    if (!rootExists) {
      if (reconcileExisting || requireReadableStorage) {
        traversalHealthy = false;
        archive_file::appendDebugLogLine("Configured chart folder is unavailable: " +
                                         fspath_to_utf8(root));
        SDL_Log("Configured chart folder is unavailable: %s",
                fspath_to_utf8(root).c_str());
      }
      ++scannedRootCount;
      continue;
    }

    std::error_code rootTypeError;
    const auto incompleteRoot = hasIncompleteUnzipParent(root, session, pendingUnzips);
    if (!incompleteRoot || *incompleteRoot) {
      if (!incompleteRoot || requireReadableStorage) {
        traversalHealthy = false;
        archive_file::appendDebugLogLine("Chart folder has an incomplete or unreadable unzip marker: " +
                                         fspath_to_utf8(root));
      }
      ++scannedRootCount;
      continue;
    }
    if (std::filesystem::is_regular_file(root, rootTypeError) &&
        !rootTypeError) {
      if (asobmshow::bms_chart_file::isBmsChartPath(root)) {
        const auto folder = root.parent_path();
        auto [it, first] = directFileDocuments.try_emplace(scanKey(folder));
        if (first) {
          // A direct root can be staged before its parent is also visited.
          auto listing = chart_scan::listDirectory(folder, false, shouldStop,
                                                   /*metadataOnly=*/true);
          it->second = listing.hasDocument;
          if (listing.preview) folderPreviews.emplace(it->first, std::move(*listing.preview));
        }
        scheduleOrdinaryChart(root, it->second);
      } else if (archive_file::hasSupportedArchiveExtension(root)) {
        scheduleArchivePath(root);
      }
      ++scannedRootCount;
      continue;
    }

    std::error_code rootDirectoryError;
    if (std::filesystem::is_directory(root, rootDirectoryError) &&
        !rootDirectoryError) {
      const auto normalizedRoot = normalizedFolder(root);
      observeFolder(normalizedRoot);
      folderScanRoots.push_back(normalizedRoot);
    }

    // Keep a small window of listings running alongside the parser jobs.
    // The scanner alone inspects recovery journals and controls descent.
    std::deque<std::filesystem::directory_entry> children;
    std::deque<PendingFolder> folders;
    auto listFolder = [&](const std::filesystem::path &path) {
      folders.push_back({path, submit([&, path] {
        return chart_scan::listDirectory(path, requireReadableStorage, [&] {
          // The caller polls the pause callback while waiting for this job.
          return interrupted.load(std::memory_order_relaxed) || stopRequested(stopToken);
        });
      })});
    };
    listFolder(root);
    while (!folders.empty() || !children.empty()) {
      if (!traversalHealthy || !discoveryRunning()) return {};
      while (!children.empty() && folders.size() < 2 * entityWorkerCount) {
        if (!discoveryRunning()) return {};
        const auto &entry = children.front();
        const auto &path = entry.path();
        const auto incomplete = isIncompleteUnzipFolder(path, session, pendingUnzips);
        if (!incomplete || *incomplete) {
          if (!incomplete || requireReadableStorage) {
            traversalHealthy = false;
            archive_file::appendDebugLogLine(
                "Chart folder has an incomplete or unreadable unzip marker: " +
                fspath_to_utf8(path));
          }
        } else {
          observeFolder(path);
          std::error_code symlinkError;
          if (!isFindBmsPrivateStorageDirectory(path) &&
              !entry.is_symlink(symlinkError) && !symlinkError) {
            listFolder(path);
          }
          if (symlinkError) traversalHealthy = false;
        }
        children.pop_front();
      }
      drainCharts(false);
      if (folders.empty()) continue;
      auto &next = folders.front();
      while (next.listing.wait_for(std::chrono::milliseconds(20)) !=
             std::future_status::ready) {
        if (!discoveryRunning()) return {};
        drainCharts(false);
      }
      auto listing = next.listing.get();
      const auto folder = normalizedFolder(next.path);
      folders.pop_front();
      if (!listing.healthy) return {};
      const path_t key = fspath_to_path_t(folder);
      if (listing.preview) folderPreviews.emplace(key, std::move(*listing.preview));
      if (!listing.charts.empty()) {
        if (const auto node = folderScanNodes.find(folder); node != folderScanNodes.end()) {
          node->second.containsBms = true;
        }
      }
      for (const auto &path : listing.archives) {
        if (!discoveryRunning()) return {};
        scheduleArchivePath(path);
      }
      for (const auto &path : listing.charts) {
        if (!discoveryRunning()) return {};
        scheduleOrdinaryChart(path, listing.hasDocument);
      }
      if (auto stored = storedByFolder.extract(key)) reconcileMissing(stored.mapped());
      for (auto &child : listing.folders) children.push_back(std::move(child));
    }
    ++scannedRootCount;
  }
  if (!traversalHealthy || !discoveryRunning()) return {};
  for (const auto &[_, stored] : storedByFolder) {
    if (!discoveryRunning()) return {};
    reconcileMissing(stored);
  }
  storedByFolder.clear();
  ordinaryCharts.clear();
  storedChartIdentities.clear();
  // A ZIP with no recognized charts has no chart rows to reconcile. Once a
  // scan observes its removal, a later file with the same name, size and
  // timestamp must not inherit the old zero-chart result.
  std::vector<std::filesystem::path> staleArchiveCaches;
  for (const auto &[key, cache] : archiveCacheByPath) {
    if (!discoveryRunning()) return {};
    if (cache->solid || scannedArchivePaths.contains(key) ||
        archive_source::isReference(cache->path)) {
      continue;
    }
    const std::filesystem::path path(key);
    if (std::ranges::none_of(folderScanRoots, [&](const auto &root) {
          const auto relative = path.lexically_relative(root);
          return !relative.empty() && *relative.begin() != "..";
        })) {
      continue;
    }
    std::error_code error;
    if (!std::filesystem::exists(path, error) && !error) {
      staleArchiveCaches.push_back(path);
    }
  }
  // Only archive ordering depends on the complete index set. Drain loose
  // charts independently while any slow index is still outstanding.
  const int indexCount = static_cast<int>(archiveIndexes.size());
  if (indexCount) reportProgress(0, indexCount, ChartScanProgressStage::IndexingArchives);
  int indexed = 0;
  for (auto &index : archiveIndexes) {
    while (index.wait_for(std::chrono::milliseconds(20)) != std::future_status::ready) {
      if (!discoveryRunning()) return {};
      drainCharts(false);
    }
    if (!discoveryRunning()) return {};
    preparedArchives.push_back(index.get());
    reportProgress(++indexed, indexCount, ChartScanProgressStage::IndexingArchives);
  }
  archiveIndexes.clear();
  if (!discoveryRunning()) return {};
  scanPhaseEnd("folder-traversal-and-entity-prep", folderTraversalStart);
  archive_file::appendDebugLogLine(
      "Chart discovery: ordinary=" + std::to_string(ordinaryCount) +
      " pending=" + std::to_string(pendingCharts.size()) +
      " deleted=" + std::to_string(deletedCount) +
      " staged=" + std::to_string(scanBatch ? scanBatch->ChangedCount() : 0));
  const auto reconcileDiffBuildStart = scanPhaseStart();
  scanPhase("reconcile-diff-build");

  std::vector<path_t> archiveBatchOrder;
  std::unordered_map<path_t, ArchiveParseBatch> archiveBatches;
  int archiveChartCount = 0;
  for (auto &prepared : preparedArchives) {
    if (!discoveryRunning()) return {};
    const path_t archiveKey = scanKey(prepared.path);
    if (!prepared.scan.has_value()) {
      if (prepared.cache != nullptr &&
          prepared.cache->archiveSize == prepared.archiveSize &&
          prepared.cache->mtimeNs == prepared.mtimeNs &&
          prepared.cache->chartCount >= 0) {
        archive_file::appendDebugLogLine(
            "Using cached archive scan: " + fspath_to_utf8(prepared.path) +
            " files=" + std::to_string(prepared.cache->fileCount) +
            " charts=" + std::to_string(prepared.cache->chartCount) +
            " solid=" + std::string(prepared.cache->solid ? "yes" : "no") +
            " estimatedUnpacked=" +
            std::to_string(prepared.cache->uncompressedSize));
        solidArchiveDiffs.push_back({
            .path = prepared.path,
            .solid = prepared.cache->solid,
            .uncompressedSize = prepared.cache->uncompressedSize,
            .fileCount = prepared.cache->fileCount,
        });
      } else {
        traversalHealthy = false;
      }
      continue;
    }

    ArchiveScanResult &archiveScan = *prepared.scan;
    if (!archiveScan.readable) return {};
    if (prepared.recognitionUpgrade) {
      recognitionUpgradeChartCounts[archiveKey] = prepared.retainedChartCount;
    } else {
      reindexedArchives.push_back(prepared.path);
    }
    ArchiveCacheDiff cacheDiff{
        .path = prepared.path,
        .solid = archiveScan.solid,
        .uncompressedSize = archiveScan.uncompressedSize,
        .fileCount = archiveScan.fileCount,
        .chartCount = prepared.retainedChartCount +
                      static_cast<int>(archiveScan.innerPaths.size()),
    };
    if (archiveScan.solid) {
      archiveCacheDiffs.push_back(cacheDiff);
      solidArchiveDiffs.push_back({
          .path = prepared.path,
          .solid = true,
          .uncompressedSize = archiveScan.uncompressedSize,
          .fileCount = archiveScan.fileCount,
      });
      continue;
    }

    solidArchiveDiffs.push_back({
        .path = prepared.path,
        .solid = false,
    });
    // Merge the archive's per-inner-folder preview fallbacks into the global
    // map, keyed by the virtual folder path (archive path + inner folder) so
    // parseChartMeta's meta.Folder lookup matches.
    for (const auto &[innerFolder, preview] : archiveScan.folderPreviews) {
      folderPreviews.emplace(
          fspath_to_path_t(archive_file::makeVirtualPath(
              prepared.path, std::filesystem::path(innerFolder))),
          preview);
    }
    if (archiveScan.innerPaths.empty()) {
      archiveCacheDiffs.push_back(cacheDiff);
      continue;
    }
    pendingArchiveCacheDiffs[archiveKey] = cacheDiff;
    archiveBatchOrder.push_back(archiveKey);
    auto &batch = archiveBatches[archiveKey];
    batch.archivePath = prepared.path;
    batch.innerPaths = std::move(archiveScan.innerPaths);
    archiveChartCount += static_cast<int>(batch.innerPaths.size());
    batch.hasDocument.reserve(batch.innerPaths.size());
    for (const auto &path : batch.innerPaths) {
      batch.hasDocument.push_back(archiveScan.documentedFolders.contains(
          fspath_to_path_t(path.parent_path().lexically_normal())));
    }
  }
  preparedArchives.clear();
  if (!traversalHealthy || !discoveryRunning()) return {};

  reportProgress(rootCount, rootCount,
                 ChartScanProgressStage::PreparingUpdates);
  scanPhaseEnd("reconcile-diff-build", reconcileDiffBuildStart);
  archive_file::appendDebugLogLine(
      "Preparing updates: ordinary=" + std::to_string(ordinaryCount) +
      " deleted=" + std::to_string(deletedCount) +
      " archives=" + std::to_string(archiveChartCount) +
      " checkpointFound=" + std::to_string(checkpoint.found) +
      " checkpointPhase=" +
      (checkpoint.found ? checkpoint.phase : std::string("(none)")));

  if (shouldStop()) return {};

  std::uint64_t completedFlushRequest = 0;
  auto pendingFlushRequest = [&]() -> std::uint64_t {
    if (flushRequestCallback == nullptr) {
      return 0;
    }
    return flushRequestCallback();
  };
  auto acknowledgeFlushRequest = [&](std::uint64_t request) {
    if (request == 0 || request <= completedFlushRequest) {
      return;
    }
    completedFlushRequest = request;
    if (flushCompleteCallback != nullptr) {
      flushCompleteCallback(request);
    }
  };

  const bool noScanWork =
      !rebuild && !scanBatch && ordinaryCount == 0 &&
      cachedSourcePreferenceUpdates.empty() && solidArchiveDiffs.empty() &&
      archiveCacheDiffs.empty() && pendingArchiveCacheDiffs.empty() &&
      staleSolidArchives.empty() && staleArchiveCaches.empty() &&
      reindexedArchives.empty() && folderScanNodes.empty();
  if (noScanWork) {
    entityScheduler.finish();
    for (const auto &exception : entityScheduler.takeExceptions()) {
      (void)exception;
      traversalHealthy = false;
    }
    // No work was produced, but a pending flush request (e.g. a UI-requested
    // durable state) must still be acknowledged so the caller's completion
    // signal arrives; nothing needs to be committed because there were no
    // changes. Only a fully finalized scan (healthy traversal and, for a Full
    // scan, a successful checkpoint clear) may acknowledge, so a scan that
    // reports completed=false does not claim a flush completion.
    bool finalized = traversalHealthy && !shouldStop();
    if (finalized && reconcileExisting) {
      finalized = ensureBatch() &&
          (fullLibraryCoverage ? scanBatch->CommitLibraryRefresh() :
           scanBatch->SetScanPending(roots, false) && scanBatch->Commit());
    }
    if (finalized) {
      acknowledgeFlushRequest(pendingFlushRequest());
    }
    return ChartScanResult{.completed = finalized};
  }

  // Archive ordering. The archive order must be deterministic so an
  // interrupted scan can resume by archive identity across restarts: a
  // checkpoint survives a restart only if both runs project the same archive
  // sequence. Directory iteration (especially over iOS File Provider Storage)
  // is not stable across runs, so sort the archives by path. Per-archive inner
  // paths are collected from the archive's own entry listing, which is
  // deterministic for an unchanged archive, so no per-diff or per-inner-path
  // sorting is needed. The stored scan_signature is informational only (the
  // resume decision is made on archive identity plus subIndex); a fixed
  // literal is written and nothing validates it.
  const auto orderingStart = std::chrono::steady_clock::now();
  std::ranges::sort(archiveBatchOrder, [&](const path_t &left, const path_t &right) {
    const auto leftIt = archiveBatches.find(left);
    const auto rightIt = archiveBatches.find(right);
    const std::string leftKey =
        leftIt != archiveBatches.end()
            ? checkpointPathTextForDb(leftIt->second.archivePath)
            : checkpointPathTextForDb(left);
    const std::string rightKey =
        rightIt != archiveBatches.end()
            ? checkpointPathTextForDb(rightIt->second.archivePath)
            : checkpointPathTextForDb(right);
    return leftKey < rightKey;
  });
  const auto orderingMillis =
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now() - orderingStart)
          .count();
  archive_file::appendDebugLogLine(
      "Deterministic ordering took " + std::to_string(orderingMillis) +
      "ms for " + std::to_string(ordinaryCount + deletedCount) + " individual diffs and " +
      std::to_string(archiveBatchOrder.size()) + " archive batches.");

  const int parseTotal = std::max(1, ordinaryCount + deletedCount + archiveChartCount);
  int parseCurrent = ordinaryCount + deletedCount - static_cast<int>(pendingCharts.size());

  const std::string kArchiveCheckpointSignature = "chart-scan-archives-v1";
  struct ResumePlan {
    bool valid = false;
    bool archivePhase = false;
    std::size_t archiveStart = 0;
    std::size_t archiveSubStart = 0;
    std::unordered_set<path_t> protectedArchiveKeys;
  };
  ResumePlan resumePlan;

  auto archiveBatchInnerCountBefore = [&](std::size_t archiveIndex) {
    std::size_t count = 0;
    const std::size_t limit = std::min(archiveIndex, archiveBatchOrder.size());
    for (std::size_t i = 0; i < limit; ++i) {
      const auto batchIt = archiveBatches.find(archiveBatchOrder[i]);
      if (batchIt != archiveBatches.end()) {
        count += batchIt->second.innerPaths.size();
      }
    }
    return count;
  };

  std::size_t resumeStart = archiveBatchOrder.size();
  std::unordered_map<std::string, std::pair<std::int64_t, std::int64_t>>
      completedArchiveIdentity;
  completedArchiveIdentity.reserve(scanSnapshot.completedArchives.size());
  for (const auto &record : scanSnapshot.completedArchives) {
    // Key by the same normalized DB path text used for checkpoint identity so
    // the stored path round-trips consistently with the live archive path.
    // NOTE: matching an archive as "already completed" trusts that the
    // (path, size, mtime) triple means byte-identical content, the same
    // assumption archive_scan_cache and source-preference identity already
    // rely on. A re-zipped archive with identical size and identical ns mtime
    // would be skipped (rare; content-hash identity would require re-reading
    // the archive, which defeats the resume fast-path).
    completedArchiveIdentity[checkpointPathTextForDb(record.path)] = {
        record.size, record.mtimeNs};
  }

  std::unordered_map<path_t, bool> completedArchiveCache;
  auto archiveIdentityCompleted =
      [&](const std::filesystem::path &archivePath) -> bool {
    const path_t archiveKey = scanKey(archivePath);
    // A completion marker from an older recognizer says nothing about the
    // newly supported entries. Missing paths are reconciled even on resume.
    if (recognitionUpgradeChartCounts.contains(archiveKey) || outdatedChartCounts.contains(archiveKey)) {
      return false;
    }
    if (const auto cached = completedArchiveCache.find(archiveKey);
        cached != completedArchiveCache.end()) {
      return cached->second;
    }
    std::int64_t archiveSize = 0;
    std::int64_t mtimeNs = 0;
    bool completed = false;
    if (archiveFileState(archivePath, archiveSize, mtimeNs)) {
      const auto identityIt = completedArchiveIdentity.find(
          checkpointPathTextForDb(archivePath));
      completed = identityIt != completedArchiveIdentity.end() &&
                  identityIt->second.first == archiveSize &&
                  identityIt->second.second == mtimeNs;
    }
    completedArchiveCache.emplace(archiveKey, completed);
    return completed;
  };

  auto archiveBatchFinished =
      [&](const ArchiveParseBatch &batch) -> bool {
    return archiveIdentityCompleted(batch.archivePath);
  };

  auto validateArchiveCheckpoint = [&]() {
    const std::size_t subIndex = static_cast<std::size_t>(checkpoint.subIndex);
    archive_file::appendDebugLogLine(
        "Resolving archive checkpoint: subIndex=" +
        std::to_string(subIndex) +
        " archives=" + std::to_string(archiveBatchOrder.size()) +
        " completed=" + std::to_string(completedArchiveIdentity.size()) +
        " ckptArchivePath=" +
        (checkpoint.archivePath.empty()
             ? "(empty)"
             : fspath_to_utf8(checkpoint.archivePath)) +
        " ckptSize=" + std::to_string(checkpoint.archiveSize) +
        " ckptMtime=" + std::to_string(checkpoint.archiveMtimeNs));

    // Archives whose current (path, size, mtime) identity is in the completed
    // set were fully parsed and committed in an earlier (interrupted) run.
    // Their charts are already durable, so skip them regardless of where they
    // sort during this run. The first archive whose identity is not completed
    // is where parsing resumes.
    resumeStart = archiveBatchOrder.size();
    for (std::size_t i = 0; i < archiveBatchOrder.size(); ++i) {
      const auto batchIt = archiveBatches.find(archiveBatchOrder[i]);
      if (batchIt == archiveBatches.end()) {
        continue;
      }
      if (archiveBatchFinished(batchIt->second)) {
        resumePlan.protectedArchiveKeys.insert(archiveBatchOrder[i]);
      } else {
        resumeStart = i;
        break;
      }
    }
    resumePlan.valid = true;
    resumePlan.archivePhase = true;
    resumePlan.archiveStart = resumeStart;
    resumePlan.archiveSubStart = 0;

    // Mid-archive continuation: the checkpoint recorded the archive being
    // streamed at interruption (its identity plus the count of charts already
    // durably inserted). If that archive is exactly where this run resumes
    // and the recorded inner path is still at that position in its (stable)
    // entry order, continue from subIndex instead of restarting the archive.
    if (resumeStart < archiveBatchOrder.size()) {
      const auto resumeBatchIt =
          archiveBatches.find(archiveBatchOrder[resumeStart]);
      if (resumeBatchIt != archiveBatches.end()) {
        const ArchiveParseBatch &batch = resumeBatchIt->second;
        const bool archivePathsMatch =
            !checkpoint.archivePath.empty() &&
            checkpointPathTextForDb(batch.archivePath) ==
                checkpointPathTextForDb(checkpoint.archivePath);
        std::int64_t archiveSize = 0;
        std::int64_t mtimeNs = 0;
        // Additive discovery already filtered every durable chart, so the old
        // checkpoint's subIndex no longer addresses this missing-path list.
        if (!recognitionUpgradeChartCounts.contains(archiveBatchOrder[resumeStart]) &&
            !outdatedChartCounts.contains(archiveBatchOrder[resumeStart]) &&
            archivePathsMatch && subIndex > 0 &&
            subIndex <= batch.innerPaths.size() &&
            archiveFileState(batch.archivePath, archiveSize, mtimeNs) &&
            archiveSize == checkpoint.archiveSize &&
            mtimeNs == checkpoint.archiveMtimeNs &&
            checkpointInnerPathText(batch.innerPaths[subIndex - 1]) ==
                checkpoint.lastInnerPath) {
          resumePlan.archiveSubStart = subIndex;
          resumePlan.protectedArchiveKeys.insert(archiveBatchOrder[resumeStart]);
        }
      }
    }

    // Completed archives that sort after the resume point are skipped (not
    // parsed) by the archive loop, so their inner-path counts are already-done
    // baseline too; without them progress would plateau below parseTotal on a
    // successful commit.
    std::size_t skippedCompletedInnerCount = 0;
    for (std::size_t i = resumeStart; i < archiveBatchOrder.size(); ++i) {
      const auto batchIt = archiveBatches.find(archiveBatchOrder[i]);
      if (batchIt != archiveBatches.end() &&
          archiveBatchFinished(batchIt->second)) {
        skippedCompletedInnerCount += batchIt->second.innerPaths.size();
      }
    }
    const std::size_t resumedCount =
        archiveBatchInnerCountBefore(resumeStart) +
        skippedCompletedInnerCount + resumePlan.archiveSubStart;
    parseCurrent += static_cast<int>(resumedCount);
    return true;
  };

  if (checkpoint.found && checkpoint.phase == kScanCheckpointPhaseArchive &&
      validateArchiveCheckpoint()) {
    archive_file::appendDebugLogLine(
        "Continuing chart scan from archive checkpoint: subIndex=" +
        std::to_string(checkpoint.subIndex) +
        " archiveStart=" + std::to_string(resumePlan.archiveStart) +
        " archiveSubStart=" + std::to_string(resumePlan.archiveSubStart) +
        " protected=" + std::to_string(resumePlan.protectedArchiveKeys.size()));
  } else if (checkpoint.found) {
    resumeStart = 0;
    resumePlan = ResumePlan{};
    // Only a full-library scan may wipe the resume state. A scoped/added scan
    // operates on a subset of roots and would otherwise destroy the whole
    // library's completed-archive markers on a stale checkpoint row.
    if (fullLibraryCoverage && !session.ClearScanCheckpoint()) {
      return {};
    }
    archive_file::appendDebugLogLine(
        "Discarded stale chart scan checkpoint before parsing.");
  }

  if (!ensureBatch()) return {};
  std::vector<ChartFolderScanNode> scannedFolders;
  scannedFolders.reserve(folderScanNodes.size());
  for (const auto &[_, node] : folderScanNodes) {
    if (shouldStop()) {
      return {};
    }
    scannedFolders.push_back(node);
  }
  if (!folderScanRoots.empty()) {
    archive_file::appendDebugLogLine(
        "Synchronizing folders: roots=" +
        std::to_string(folderScanRoots.size()) + " nodes=" +
        std::to_string(folderScanNodes.size()));
    const auto syncStart = std::chrono::steady_clock::now();
    ChartFolderSyncStats syncStats;
    const bool synchronized = scanBatch->SynchronizeFolders(
        scannedFolders, folderScanRoots, [&] { return !shouldStop(); },
        &syncStats);
    const auto syncMillis =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - syncStart)
            .count();
    archive_file::appendDebugLogLine(
        std::string("Folder synchronization ") +
        (synchronized ? "complete" : "aborted") + " in " +
        std::to_string(syncMillis) + "ms: stored=" +
        std::to_string(syncStats.storedFolders) + " visited=" +
        std::to_string(syncStats.visitedFolders) + " childChecks=" +
        std::to_string(syncStats.childChecks) + " subtreeChecks=" +
        std::to_string(syncStats.subtreeChecks));
    if (!synchronized) {
      return {};
    }
  }
  const auto reconcileLoopStart = scanPhaseStart();
  scanPhase("reconcile-update-loops");

  auto makeCheckpoint = [&](const std::string &signature,
                            const std::string &phase, std::size_t nextIndex,
                            std::size_t subIndex,
                            const std::filesystem::path &lastPath,
                            const std::filesystem::path &archivePath,
                            const std::string &lastInnerPath) {
    ChartScanCheckpoint nextCheckpoint;
    nextCheckpoint.found = true;
    nextCheckpoint.scanSignature = signature;
    nextCheckpoint.phase = phase;
    nextCheckpoint.nextIndex = static_cast<int>(std::min<std::size_t>(
        nextIndex, static_cast<std::size_t>(std::numeric_limits<int>::max())));
    nextCheckpoint.subIndex = static_cast<int>(std::min<std::size_t>(
        subIndex, static_cast<std::size_t>(std::numeric_limits<int>::max())));
    nextCheckpoint.lastPath = lastPath;
    nextCheckpoint.archivePath = archivePath;
    nextCheckpoint.lastInnerPath = lastInnerPath;
    if (!archivePath.empty()) {
      archiveFileState(archivePath, nextCheckpoint.archiveSize,
                       nextCheckpoint.archiveMtimeNs);
    }
    return nextCheckpoint;
  };

  bool pendingRecorded = false;
  const auto recordPending = [&] {
    if (!reconcileExisting || pendingRecorded) return true;
    pendingRecorded = recordStorageResult(scanBatch->SetScanPending(roots, true));
    return pendingRecorded;
  };
  auto saveCheckpoint = [&](const ChartScanCheckpoint &nextCheckpoint) -> bool {
    if (!storageHealthy || !recordPending() || !recordStorageResult(
            preserveCheckpoint ? scanBatch->CommitForProgress() :
                                 scanBatch->CheckpointAndContinue(nextCheckpoint))) {
      archive_file::appendDebugLogLine(
          "Failed to save chart scan checkpoint: phase=" +
          nextCheckpoint.phase +
          " nextIndex=" + std::to_string(nextCheckpoint.nextIndex) +
          " subIndex=" + std::to_string(nextCheckpoint.subIndex));
      return false;
    }
    return true;
  };

  auto checkpointSaveRequest = [&](bool force) -> std::optional<std::uint64_t> {
    // A rebuild has one durable boundary. Only acknowledge a requested
    // flush once its metadata and completion markers have committed.
    if (rebuild) return std::nullopt;
    const std::uint64_t request = pendingFlushRequest();
    if (!force && request <= completedFlushRequest) {
      return std::nullopt;
    }
    return request;
  };

  auto saveCheckpointForFlush = [&](const ChartScanCheckpoint &nextCheckpoint,
                                    std::uint64_t request) {
    if (saveCheckpoint(nextCheckpoint)) {
      acknowledgeFlushRequest(request);
    }
  };

  auto archiveDeleteProtectedByCheckpoint =
      [&](const std::filesystem::path &archivePath) {
        if (resumePlan.valid && !resumePlan.archivePhase) {
          return false;
        }
        const path_t archiveKey = scanKey(archivePath);
        if (resumePlan.valid &&
            resumePlan.protectedArchiveKeys.find(archiveKey) !=
                resumePlan.protectedArchiveKeys.end()) {
          return true;
        }
        // Protect every archive whose (path, size, mtime) identity is already
        // completed: its charts are durable and the parse loop will skip it,
        // so its rows must not be removed by the reindex deletion pass even
        // if it sorts after the resume point this run.
        return archiveIdentityCompleted(archivePath);
      };

  const auto loopCachedSourcePrefStart = scanPhaseStart();
  for (auto &[_, update] : cachedSourcePreferenceUpdates) {
    if (shouldStop()) {
      break;
    }
    if (archiveIdentityCompleted(update.archivePath)) {
      // The archive was fully parsed and committed in an earlier run and its
      // file is unchanged (same size and mtime), so its stored source
      // preference is already current.
      continue;
    }
    recordStorageResult(scanBatch->UpdateSourcePreferenceInArchive(
        update.archivePath, update.priority, update.archiveSize));
  }
  scanPhaseEnd("loop-cached-source-preference", loopCachedSourcePrefStart);

  const auto loopStaleSolidArchivesStart = scanPhaseStart();
  for (const auto &path : staleSolidArchives) {
    if (shouldStop()) {
      break;
    }
    recordStorageResult(scanBatch->DeleteSolidArchive(path));
    recordStorageResult(scanBatch->DeleteArchiveCache(path));
  }
  for (const auto &path : staleArchiveCaches) {
    if (shouldStop()) break;
    recordStorageResult(scanBatch->DeleteArchiveCache(path));
  }
  scanPhaseEnd("loop-stale-solid-archives", loopStaleSolidArchivesStart);

  const auto loopReindexedArchivesStart = scanPhaseStart();
  for (const auto &path : reindexedArchives) {
    if (shouldStop()) {
      break;
    }
    if (archiveDeleteProtectedByCheckpoint(path)) {
      archive_file::appendDebugLogLine(
          "Skipping archive chart delete for checkpoint-protected archive: " +
          checkpointPathTextForDb(path));
      continue;
    }
    recordStorageResult(scanBatch->DeleteChartsInArchive(path));
  }
  scanPhaseEnd("loop-reindexed-archives", loopReindexedArchivesStart);

  const auto loopArchiveCacheDiffsStart = scanPhaseStart();
  for (const auto &diff : archiveCacheDiffs) {
    if (shouldStop()) {
      break;
    }
    recordStorageResult(scanBatch->UpsertArchiveCache({
        .path = diff.path,
        .solid = diff.solid,
        .uncompressedSize = diff.uncompressedSize,
        .fileCount = diff.fileCount,
        .chartCount = diff.chartCount,
        .recognitionVersion = kArchiveChartRecognitionVersion,
    }));
  }
  scanPhaseEnd("loop-archive-cache-diffs", loopArchiveCacheDiffsStart);

  const auto loopSolidArchiveDiffsStart = scanPhaseStart();
  for (const auto &diff : solidArchiveDiffs) {
    if (shouldStop()) {
      break;
    }
    if (diff.solid) {
      recordStorageResult(scanBatch->UpsertSolidArchive({
          .path = diff.path,
          .uncompressedSize = diff.uncompressedSize,
          .fileCount = diff.fileCount,
      }));
      recordStorageResult(scanBatch->DeleteChartsInArchive(diff.path));
    } else {
      recordStorageResult(scanBatch->DeleteSolidArchive(diff.path));
    }
  }
  scanPhaseEnd("loop-solid-archive-diffs", loopSolidArchiveDiffsStart);

  scanPhaseEnd("reconcile-update-loops", reconcileLoopStart);
  if (!storageHealthy || shouldStop()) return {};

  // The total is now known. Include work already staged during discovery
  // and drain only the tail, before advancing the archive checkpoint.
  if (deletedCount > 0) {
    reportProgress(deletedCount, parseTotal, ChartScanProgressStage::RemovingDeleted);
  }
  if (ordinaryCount > 0) {
    reportProgress(parseCurrent, parseTotal, ChartScanProgressStage::ParsingCharts);
  }
  while (!pendingCharts.empty() && discoveryRunning()) {
    const auto before = pendingCharts.size();
    drainCharts(true);
    parseCurrent += static_cast<int>(before - pendingCharts.size());
    reportProgress(parseCurrent, parseTotal, ChartScanProgressStage::ParsingCharts);
  }
  if (!storageHealthy || !discoveryHealthy.load(std::memory_order_relaxed)) return {};
  // Workers can first observe cancellation while the writer waits for the
  // ordinary tail. Keep an applied prefix for recovery, but never publish
  // folder synchronization alone when no chart change has made it through.
  if (interrupted.load(std::memory_order_relaxed) && scanBatch->ChangedCount() == 0) {
    return {};
  }
  // On resume there is no initial archive checkpoint to satisfy a pending
  // flush. Commit the loose-file changes without altering the resume cursor.
  if (!shouldStop() && resumePlan.valid && !archiveBatchOrder.empty() &&
      (ordinaryCount || deletedCount)) {
    if (const auto request = checkpointSaveRequest(false)) {
      if (!recordPending() || !recordStorageResult(scanBatch->CommitForProgress())) return {};
      acknowledgeFlushRequest(*request);
    }
  }

  const auto archiveScheduleStart = scanPhaseStart();
  scanPhase("archive-schedule-and-stream");
  if (!shouldStop() && !archiveBatchOrder.empty() &&
      (!resumePlan.valid || !resumePlan.archivePhase)) {
    const auto checkpointRequest = checkpointSaveRequest(true);
    if (checkpointRequest.has_value()) {
      saveCheckpointForFlush(
          makeCheckpoint(kArchiveCheckpointSignature,
                         kScanCheckpointPhaseArchive, 0, 0, lastIndividualPath, {}, ""),
          *checkpointRequest);
    }
  }

  const std::size_t archiveStartIndex =
      resumePlan.valid && resumePlan.archivePhase ? resumePlan.archiveStart : 0;
  const std::size_t archiveSubStartIndex =
      resumePlan.valid && resumePlan.archivePhase ? resumePlan.archiveSubStart
                                                  : 0;
  auto writePendingArchiveCache = [&](const ArchiveParseBatch &batch,
                                      int parsedChartCount) {
    const auto cacheIt =
        pendingArchiveCacheDiffs.find(scanKey(batch.archivePath));
    if (cacheIt == pendingArchiveCacheDiffs.end()) {
      return;
    }
    const ArchiveCacheDiff &diff = cacheIt->second;
    if (parsedChartCount != diff.chartCount) {
      archive_file::appendDebugLogLine(
          "Writing archive scan cache with parsed chart count: " +
          fspath_to_utf8(diff.path) +
          " candidates=" + std::to_string(diff.chartCount) +
          " dbCharts=" + std::to_string(parsedChartCount));
    }
    recordStorageResult(scanBatch->UpsertArchiveCache({
        .path = diff.path,
        .solid = diff.solid,
        .uncompressedSize = diff.uncompressedSize,
        .fileCount = diff.fileCount,
        .chartCount = parsedChartCount,
        .recognitionVersion = kArchiveChartRecognitionVersion,
    }));
  };

  auto archiveBatchForIndex =
      [&](std::size_t archiveIndex) -> const ArchiveParseBatch * {
    if (archiveIndex >= archiveBatchOrder.size()) {
      return nullptr;
    }
    const auto batchIt = archiveBatches.find(archiveBatchOrder[archiveIndex]);
    if (batchIt == archiveBatches.end()) {
      return nullptr;
    }
    return &batchIt->second;
  };

  auto archiveInnerStartForIndex = [&](std::size_t archiveIndex) {
    return archiveIndex == archiveStartIndex ? archiveSubStartIndex
                                             : std::size_t{0};
  };

  std::vector<std::shared_ptr<ArchiveParseJobState>> archiveParseResults;
  archiveParseResults.reserve(archiveBatchOrder.size());
  std::unordered_set<std::size_t> prefetchedArchiveIndexes;
  {
    std::lock_guard lock(indexedArchivePrefetchMutex);
    if (!multiArchivePrefetchActive) {
      heldLargeArchivePrefetch.reset();
    }
    for (std::size_t archiveIndex = 0; archiveIndex < archiveBatchOrder.size();
         ++archiveIndex) {
      if (const auto prefetchIt =
              prefetchedArchiveStates.find(archiveBatchOrder[archiveIndex]);
          prefetchIt != prefetchedArchiveStates.end()) {
        archiveParseResults.push_back(prefetchIt->second);
        prefetchedArchiveIndexes.insert(archiveIndex);
      } else {
        archiveParseResults.push_back(std::make_shared<ArchiveParseJobState>());
      }
    }
  }
  auto storeArchiveParseResult = [&](ArchiveParseJobResult result) {
    if (result.archiveIndex < archiveParseResults.size()) {
      storeArchiveParseStateResult(archiveParseResults[result.archiveIndex],
                                   std::move(result));
    }
  };
  auto storeArchiveParseChunk =
      [&](std::size_t archiveIndex, std::size_t firstInnerIndex,
          std::vector<ArchiveParsedChart> parsedCharts) {
        if (archiveIndex < archiveParseResults.size()) {
          storeArchiveParseStateChunk(archiveParseResults[archiveIndex],
                                      firstInnerIndex, std::move(parsedCharts));
        }
      };
  auto waitTakeArchiveParseEvent = [&](std::size_t archiveIndex,
                                       std::size_t nextInnerIndex) {
    ArchiveParseJobEvent event;
    for (;;) {
      {
        std::unique_lock lock(archiveParseResultMutex);
        archiveParseResultCv.wait_for(lock, std::chrono::milliseconds(20), [&] {
          if (archiveIndex >= archiveParseResults.size()) {
            return false;
          }
          const auto &state = *archiveParseResults[archiveIndex];
          if (state.chunks.contains(nextInnerIndex)) {
            return true;
          }
          if (!state.terminalResult.has_value()) {
            return false;
          }
          const auto &terminal = *state.terminalResult;
          return !terminal.incremental || !terminal.complete ||
                 nextInnerIndex >=
                     terminal.innerStart + terminal.pendingInnerPaths.size();
        });
        if (archiveIndex < archiveParseResults.size()) {
          auto &state = *archiveParseResults[archiveIndex];
          if (state.terminalResult.has_value() &&
              (!state.terminalResult->incremental ||
               !state.terminalResult->complete ||
               nextInnerIndex >=
                   state.terminalResult->innerStart +
                       state.terminalResult->pendingInnerPaths.size())) {
            event.terminalResult = std::move(state.terminalResult);
            state.terminalResult.reset();
            return event;
          }
          if (auto chunkIt = state.chunks.find(nextInnerIndex);
              chunkIt != state.chunks.end()) {
            event.parsedCharts = std::move(chunkIt->second);
            state.chunks.erase(chunkIt);
            return event;
          }
        }
      }
      if (shouldStop()) {
        event.terminalResult = ArchiveParseJobResult{
            .archiveIndex = archiveIndex,
            .innerStart = archiveInnerStartForIndex(archiveIndex),
            .errorMessage = "Archive parse cancelled.",
        };
        return event;
      }
    }
  };

  auto tryReadSingleArchiveConcurrently = [&](std::size_t archiveIndex,
                                              const ArchiveParseBatch &batch,
                                              std::size_t innerStart) {
    std::vector<std::filesystem::path> pendingInnerPaths(
        batch.innerPaths.begin() +
            static_cast<std::vector<std::filesystem::path>::difference_type>(
                innerStart),
        batch.innerPaths.end());
    if (entityWorkerCount <= 1 ||
        pendingInnerPaths.size() < kArchiveDirectConcurrentMinCharts) {
      return false;
    }

    std::unordered_map<std::string, std::size_t> sequenceByInnerPath;
    sequenceByInnerPath.reserve(pendingInnerPaths.size());
    for (std::size_t index = 0; index < pendingInnerPaths.size(); ++index) {
      sequenceByInnerPath.emplace(
          checkpointInnerPathText(pendingInnerPaths[index]), index);
    }

    std::mutex resultMutex;
    std::vector<std::optional<ArchiveParsedChart>> parsedSlots(
        pendingInnerPaths.size());
    std::string callbackError;
    std::string readError;
    const std::size_t workerCount =
        std::min(entityWorkerCount, pendingInnerPaths.size());
    const bool readOk = archive_file::readArchiveEntriesConcurrently(
        batch.archivePath, pendingInnerPaths,
        [&](archive_file::FileData &&file) {
          const auto sequenceIt =
              sequenceByInnerPath.find(checkpointInnerPathText(file.path));
          if (sequenceIt == sequenceByInnerPath.end()) {
            std::lock_guard lock(resultMutex);
            callbackError =
                "Archive entry was not in the requested chart batch.";
            return false;
          }

          ArchiveParsedChart parsed{
              .innerPath = file.path,
              .chartPath =
                  archive_file::makeVirtualPath(batch.archivePath, file.path),
          };
          try {
            if (!shouldStop()) {
              parsed.meta = parseChartMeta(parsed.chartPath, &file.bytes, file.path);
            }
          } catch (const std::exception &e) {
            std::lock_guard lock(resultMutex);
            callbackError = e.what();
          } catch (...) {
            std::lock_guard lock(resultMutex);
            callbackError = "Unknown archive chart parse error.";
          }
          {
            std::lock_guard lock(resultMutex);
            parsedSlots[sequenceIt->second] = std::move(parsed);
          }
          return !shouldStop();
        },
        workerCount, kArchiveParseMaxInFlightBytes, &readError, pauseCallback,
        archive_file::ConcurrentReadMemoryPolicy::AllowSingleOversizedEntry);

    std::vector<ArchiveParsedChart> parsedCharts;
    {
      std::lock_guard lock(resultMutex);
      if (!readOk || shouldStop() ||
          !std::all_of(parsedSlots.begin(), parsedSlots.end(),
                       [](const auto &slot) { return slot.has_value(); })) {
        if (!callbackError.empty()) {
          readError = callbackError;
        }
        archive_file::appendDebugLogLine(
            "Single archive concurrent read unavailable; using bounded "
            "pipeline: " +
            fspath_to_utf8(batch.archivePath) +
            (readError.empty() ? std::string() : ": " + readError));
        return false;
      }
      parsedCharts.reserve(parsedSlots.size());
      for (auto &slot : parsedSlots) {
        parsedCharts.push_back(std::move(*slot));
      }
    }

    storeArchiveParseResult({
        .archiveIndex = archiveIndex,
        .innerStart = innerStart,
        .pendingInnerPaths = std::move(pendingInnerPaths),
        .parsedCharts = std::move(parsedCharts),
        .complete = true,
        .errorMessage = std::move(callbackError),
    });
    archive_file::appendDebugLogLine(
        "Finished single archive concurrent chart parse: " +
        fspath_to_utf8(batch.archivePath) +
        " files=" + std::to_string(parsedSlots.size()) +
        " workers=" + std::to_string(workerCount));
    return true;
  };

  std::vector<std::size_t> unpreparedArchiveIndexes;
  for (std::size_t archiveIndex = archiveStartIndex;
       archiveIndex < archiveBatchOrder.size(); ++archiveIndex) {
    const ArchiveParseBatch *batch = archiveBatchForIndex(archiveIndex);
    const std::size_t innerStart = archiveInnerStartForIndex(archiveIndex);
    if (batch != nullptr && innerStart < batch->innerPaths.size() &&
        !prefetchedArchiveIndexes.contains(archiveIndex) &&
        !archiveBatchFinished(*batch)) {
      unpreparedArchiveIndexes.push_back(archiveIndex);
    }
  }

  std::optional<std::size_t> directConcurrentArchiveIndex;
  if (unpreparedArchiveIndexes.size() == 1 && !shouldStop() &&
      entityScheduler.isIdle()) {
    const std::size_t archiveIndex = unpreparedArchiveIndexes.front();
    const ArchiveParseBatch *batch = archiveBatchForIndex(archiveIndex);
    const std::size_t innerStart = archiveInnerStartForIndex(archiveIndex);
    if (batch != nullptr && batch->innerPaths.size() - innerStart >=
                                kArchiveDirectConcurrentMinCharts) {
      reportProgress(parseCurrent, parseTotal,
                     ChartScanProgressStage::ReadingArchive);
      if (tryReadSingleArchiveConcurrently(archiveIndex, *batch, innerStart)) {
        directConcurrentArchiveIndex = archiveIndex;
      }
    }
  }

  JoinDiscovery joinArchiveJobs{entityScheduler};

  for (const std::size_t archiveIndex : unpreparedArchiveIndexes) {
    if (shouldStop()) {
      break;
    }
    if (directConcurrentArchiveIndex == archiveIndex) {
      continue;
    }
    const ArchiveParseBatch *batch = archiveBatchForIndex(archiveIndex);
    const std::size_t innerStart = archiveInnerStartForIndex(archiveIndex);
    if (batch == nullptr || innerStart >= batch->innerPaths.size()) {
      continue;
    }
    std::vector<std::filesystem::path> pendingInnerPaths(
        batch->innerPaths.begin() +
            static_cast<std::vector<std::filesystem::path>::difference_type>(
                innerStart),
        batch->innerPaths.end());
    reportProgress(parseCurrent, parseTotal,
                   ChartScanProgressStage::ReadingArchive);
    archive_file::appendDebugLogLine(
        "Queued bounded DB archive chart batch parse: " +
        fspath_to_utf8(batch->archivePath) +
        " requested=" + std::to_string(pendingInnerPaths.size()) +
        " archiveReaders=" + std::to_string(archiveIoLimit) +
        " workers=" + std::to_string(entityWorkerCount));
    const auto archiveReadWorkClass =
        pendingInnerPaths.size() >= kArchiveDirectConcurrentMinCharts
            ? chart_scan::WorkClass::ArchiveReadHeavy
            : chart_scan::WorkClass::ArchiveRead;
    if (!entityScheduler.enqueue(
            [&, archiveIndex, innerStart, archivePath = batch->archivePath,
             pendingInnerPaths = std::move(pendingInnerPaths)]() mutable {
              const auto publishErrorResult = [&](std::string message) {
                std::vector<std::filesystem::path> errorPaths;
                if (const auto *errorBatch = archiveBatchForIndex(archiveIndex);
                    errorBatch != nullptr &&
                    innerStart <= errorBatch->innerPaths.size()) {
                  errorPaths.assign(
                      errorBatch->innerPaths.begin() +
                          static_cast<std::vector<
                              std::filesystem::path>::difference_type>(
                              innerStart),
                      errorBatch->innerPaths.end());
                }
                storeArchiveParseResult({
                    .archiveIndex = archiveIndex,
                    .innerStart = innerStart,
                    .pendingInnerPaths = std::move(errorPaths),
                    .incremental = true,
                    .errorMessage = std::move(message),
                });
              };
              try {
                runArchiveChartPipeline(
                    entityScheduler, std::move(archivePath),
                    std::move(pendingInnerPaths),
                    [&, archiveIndex,
                     innerStart](ArchiveChartPipelineResult result) {
                      storeArchiveParseResult({
                          .archiveIndex = archiveIndex,
                          .innerStart = innerStart,
                          .pendingInnerPaths = std::move(result.innerPaths),
                          .parsedCharts = std::move(result.parsedCharts),
                          .complete = result.complete,
                          .incremental = true,
                          .errorMessage = std::move(result.errorMessage),
                      });
                    },
                    [&, archiveIndex,
                     innerStart](std::size_t firstIndex,
                                 std::vector<ArchiveParsedChart> parsedCharts) {
                      storeArchiveParseChunk(archiveIndex,
                                             innerStart + firstIndex,
                                             std::move(parsedCharts));
                    });
              } catch (const std::exception &error) {
                publishErrorResult(error.what());
                throw;
              } catch (...) {
                publishErrorResult("Unknown archive parse error.");
                throw;
              }
            },
            archiveReadWorkClass)) {
      ArchiveParseJobResult rejected{
          .archiveIndex = archiveIndex,
          .innerStart = innerStart,
          .errorMessage = "Archive parse job was not queued.",
      };
      rejected.pendingInnerPaths.assign(
          batch->innerPaths.begin() +
              static_cast<std::vector<std::filesystem::path>::difference_type>(
                  innerStart),
          batch->innerPaths.end());
      storeArchiveParseResult(std::move(rejected));
    }
  }
  for (std::size_t archiveIndex = archiveStartIndex;
       archiveIndex < archiveBatchOrder.size(); ++archiveIndex) {
    if (shouldStop()) {
      break;
    }
    const auto &archiveKey = archiveBatchOrder[archiveIndex];
    const ArchiveParseBatch *batchPtr = archiveBatchForIndex(archiveIndex);
    if (batchPtr == nullptr) {
      continue;
    }
    const ArchiveParseBatch &batch = *batchPtr;
    if (archiveBatchFinished(batch)) {
      // This archive was fully parsed and committed in an earlier run; its
      // charts are already durable, so skip it even if it sorts after the
      // resume point this run.
      archive_file::appendDebugLogLine(
          "Skipping already-completed archive batch: " +
          fspath_to_utf8(batch.archivePath));
      if (!(resumePlan.valid && resumePlan.archivePhase)) {
        // Without a validated archive checkpoint there is no pre-count of
        // these already-done inner paths (validateArchiveCheckpoint's count
        // covers exactly the checkpoint case), so count them here or progress
        // would plateau below parseTotal on a successful commit.
        parseCurrent += static_cast<int>(batch.innerPaths.size());
      }
      continue;
    }
    archive_file::appendDebugLogLine(
        "Processing archive batch: index=" +
        std::to_string(archiveIndex) + "/" +
        std::to_string(archiveBatchOrder.size()) + " path=" +
        fspath_to_utf8(archiveBatchOrder[archiveIndex]) + " inner=" +
        std::to_string(batch.innerPaths.size()));
    const std::size_t innerStart = archiveInnerStartForIndex(archiveIndex);
    if (innerStart >= batch.innerPaths.size()) {
      int storedChartCount = 0;
      if (innerStart > 0) {
        const auto count =
            scanBatch->CountChartsInArchive(batch.archivePath);
        if (!recordStorageResult(count.has_value())) {
          continue;
        }
        storedChartCount = *count;
      }
      writePendingArchiveCache(batch, storedChartCount);
      std::int64_t completedArchiveSize = 0;
      std::int64_t completedArchiveMtimeNs = 0;
      if (archiveFileState(batch.archivePath, completedArchiveSize,
                           completedArchiveMtimeNs)) {
        recordStorageResult(scanBatch->RecordCompletedArchive(
            batch.archivePath, completedArchiveSize,
            completedArchiveMtimeNs));
      }
      const std::filesystem::path lastPath =
          batch.innerPaths.empty()
              ? std::filesystem::path()
              : archive_file::makeVirtualPath(batch.archivePath,
                                              batch.innerPaths.back());
      const std::string lastInnerPath =
          batch.innerPaths.empty()
              ? ""
              : checkpointInnerPathText(batch.innerPaths.back());
      const auto checkpointRequest = checkpointSaveRequest(true);
      if (checkpointRequest.has_value()) {
        saveCheckpointForFlush(
            makeCheckpoint(
                kArchiveCheckpointSignature,
                kScanCheckpointPhaseArchive, 0, 0, lastPath, batch.archivePath,
                lastInnerPath),
            *checkpointRequest);
      }
      continue;
    }

    const std::string archiveText = fspath_to_utf8(batch.archivePath);
    const std::size_t requestedCharts = batch.innerPaths.size() - innerStart;
    std::optional<bool> archiveSolidHint;
    if (const auto cacheIt = pendingArchiveCacheDiffs.find(archiveKey);
        cacheIt != pendingArchiveCacheDiffs.end()) {
      archiveSolidHint = cacheIt->second.solid;
    }
    const auto archiveSourcePreference =
        archiveBatchSourcePreference(batch.archivePath, archiveSolidHint);
    std::optional<ChartSourcePreference> storedArchiveSourcePreference;
    if (archiveSourcePreference.has_value()) {
      storedArchiveSourcePreference = ChartSourcePreference{
          .priority = archiveSourcePreference->priority,
          .archiveSize = archiveSourcePreference->archiveSize,
      };
    }

    std::size_t insertedCharts = 0;
    std::size_t deliveredCharts = 0;
    // Only a resume or failed read needs virtual paths for the pending suffix.
    auto deletePendingCharts = [&] {
      std::vector<std::filesystem::path> paths;
      paths.reserve(std::min(requestedCharts, kDeleteChunkSize));
      for (std::size_t i = innerStart; i < batch.innerPaths.size(); ++i) {
        paths.push_back(archive_file::makeVirtualPath(batch.archivePath, batch.innerPaths[i]));
        if (paths.size() == kDeleteChunkSize) {
          if (!scanBatch->DeleteCharts(paths)) return false;
          paths.clear();
        }
      }
      return paths.empty() || scanBatch->DeleteCharts(paths);
    };
    bool archiveStorageHealthy = true;
    if (innerStart > 0 && !recordStorageResult(deletePendingCharts())) {
      archiveStorageHealthy = false;
      archive_file::appendDebugLogLine(
          "Failed to clear uncheckpointed archive chart rows: " +
          archiveText);
    }
    int storedChartCount = recognitionUpgradeChartCounts.contains(archiveKey)
                               ? recognitionUpgradeChartCounts.at(archiveKey)
                               : 0;
    if (innerStart > 0) {
      const auto count = scanBatch->CountChartsInArchive(batch.archivePath);
      if (recordStorageResult(count.has_value())) {
        storedChartCount = *count;
      } else {
        archiveStorageHealthy = false;
      }
    }
    std::chrono::steady_clock::duration insertDuration{};
    bool insertionStarted = false;
    bool checkpointOrderReliable = true;
    std::size_t parsedInBatch = innerStart;
    auto applyParsedCharts = [&](std::vector<ArchiveParsedChart> parsedCharts) {
      if (parsedCharts.empty() || shouldStop()) {
        return;
      }
      if (!insertionStarted) {
        insertionStarted = true;
        archive_file::appendDebugLogLine(
            "Inserting streamed DB chart batch: " + archiveText +
            " requested=" + std::to_string(requestedCharts) +
            " files=" + std::to_string(parsedCharts.size()));
      }
      const auto chunkInsertStart = std::chrono::steady_clock::now();
      for (auto &parsed : parsedCharts) {
        if (shouldStop()) {
          break;
        }
        reportProgress(parseCurrent, parseTotal,
                       ChartScanProgressStage::ParsingCharts);
        if (parsed.meta && parsed.meta->confirmedEmpty) {
          if (rebuild || outdatedArchiveCharts.contains(scanKey(parsed.chartPath)))
            retiredCharts.push_back(parsed.chartPath);
        } else if (parsed.meta.has_value()) {
          const bool hasDocument =
              parsedInBatch < batch.hasDocument.size() &&
              batch.hasDocument[parsedInBatch];
          if (insertChart(*parsed.meta, hasDocument, storedArchiveSourcePreference)) {
            ++insertedCharts;
            ++storedChartCount;
          } else {
            archiveStorageHealthy = false;
          }
        }
        ++deliveredCharts;
        ++parseCurrent;
        if (parsedInBatch >= batch.innerPaths.size() ||
            checkpointInnerPathText(batch.innerPaths[parsedInBatch]) !=
                checkpointInnerPathText(parsed.innerPath)) {
          checkpointOrderReliable = false;
        }
        ++parsedInBatch;
        if (checkpointOrderReliable) {
          const auto checkpointRequest = checkpointSaveRequest(
              parsedInBatch % kArchiveParseCheckpointInterval == 0);
          if (checkpointRequest.has_value()) {
            saveCheckpointForFlush(
                makeCheckpoint(
                    kArchiveCheckpointSignature,
                    kScanCheckpointPhaseArchive, 0, parsedInBatch,
                    parsed.chartPath, batch.archivePath,
                    checkpointInnerPathText(parsed.innerPath)),
                *checkpointRequest);
          }
        }
      }
      insertDuration += std::chrono::steady_clock::now() - chunkInsertStart;
    };

    std::optional<ArchiveParseJobResult> terminalResult;
    while (!terminalResult.has_value() && !shouldStop()) {
      ArchiveParseJobEvent event =
          waitTakeArchiveParseEvent(archiveIndex, parsedInBatch);
      if (event.terminalResult.has_value()) {
        terminalResult = std::move(event.terminalResult);
      } else {
        applyParsedCharts(std::move(event.parsedCharts));
      }
    }
    if (terminalResult.has_value() &&
        terminalResult->parsedCharts.has_value()) {
      applyParsedCharts(std::move(*terminalResult->parsedCharts));
    }

    const bool parsedFullBatch =
        terminalResult.has_value() && terminalResult->complete &&
        parsedInBatch == batch.innerPaths.size() && !shouldStop();
    if (terminalResult.has_value() && !terminalResult->complete) {
      // A single archive that cannot be read (encrypted, passphrase-locked,
      // corrupt, or an unsupported entry) must not poison the whole library
      // refresh. Skip it: its charts are simply not added this scan and will
      // be discovered on a later successful pass. Only storage/DB-level
      // failures set archiveStorageHealthy=false.
      if (!terminalResult->errorMessage.empty()) {
        SDL_Log("Failed to read charts from archive %s: %s",
                archiveText.c_str(), terminalResult->errorMessage.c_str());
        archive_file::appendDebugLogLine(
            "Failed to stream DB chart batch: " + archiveText + ": " +
            terminalResult->errorMessage);
      }
      if (rebuild) traversalHealthy = false;
      if (!rebuild && !shouldStop()) {
        unresolvedArchives.push_back(batch.archivePath);
        parseCurrent +=
            static_cast<int>(batch.innerPaths.size() - parsedInBatch);
        if (insertedCharts > 0 && !recordStorageResult(deletePendingCharts())) {
          archiveStorageHealthy = false;
          archive_file::appendDebugLogLine(
              "Failed to remove partially streamed DB chart batch: " +
              archiveText);
        }
        // The delete above may have removed rows a mid-archive checkpoint
        // already committed for this archive. Reset the resume position to the
        // start of the archive so a later resume (if the app dies before the
        // next checkpoint) re-parses the whole archive instead of assuming
        // rows [0, subIndex) still exist. Write the reset into the same open
        // transaction as the delete so a kill between the two cannot leave a
        // stale higher-subIndex checkpoint durably overstating row count.
        const ChartScanCheckpoint resetCheckpoint = makeCheckpoint(
            kArchiveCheckpointSignature, kScanCheckpointPhaseArchive, 0, 0,
            std::filesystem::path(), batch.archivePath, "");
        // SaveCheckpointInPlace writes inside the open transaction, so the
        // delete+reset above only becomes durable at the next commit. Do not
        // acknowledge a pending flush here: a hard kill between this write and
        // that commit would roll the reset back despite the flush-complete
        // signal. The flush request is satisfied at the next durable boundary
        // (a later archive checkpoint or the final commit below).
        if (!preserveCheckpoint && !recordStorageResult(
                scanBatch->SaveCheckpointInPlace(resetCheckpoint))) {
          archiveStorageHealthy = false;
        }
      }
    }

    if (insertionStarted) {
      const auto insertMs =
          std::chrono::duration_cast<std::chrono::milliseconds>(insertDuration)
              .count();
      archive_file::appendDebugLogLine(
          "Finished streamed DB chart batch insert: " + archiveText +
          " requested=" + std::to_string(requestedCharts) +
          " files=" + std::to_string(deliveredCharts) +
          " inserted=" + std::to_string(insertedCharts) +
          " insertMs=" + std::to_string(insertMs) + " reusedStatement=true" +
          " sourcePreferenceHint=" +
          std::string(archiveSourcePreference.has_value() ? "true" : "false") +
          " solidHint=" +
          (archiveSolidHint.has_value()
               ? std::string(*archiveSolidHint ? "true" : "false")
               : std::string("unknown")));
    }
    if (parsedFullBatch && archiveStorageHealthy &&
        !stopRequested(stopToken)) {
      writePendingArchiveCache(batch, storedChartCount);
      std::int64_t completedArchiveSize = 0;
      std::int64_t completedArchiveMtimeNs = 0;
      if (archiveFileState(batch.archivePath, completedArchiveSize,
                           completedArchiveMtimeNs)) {
        recordStorageResult(scanBatch->RecordCompletedArchive(
            batch.archivePath, completedArchiveSize,
            completedArchiveMtimeNs));
      }
      const std::filesystem::path lastPath =
          batch.innerPaths.empty()
              ? std::filesystem::path()
              : archive_file::makeVirtualPath(batch.archivePath,
                                              batch.innerPaths.back());
      const std::string lastInnerPath =
          batch.innerPaths.empty()
              ? ""
              : checkpointInnerPathText(batch.innerPaths.back());
      const auto checkpointRequest = checkpointSaveRequest(true);
      if (checkpointRequest.has_value()) {
        saveCheckpointForFlush(
            makeCheckpoint(
                kArchiveCheckpointSignature,
                kScanCheckpointPhaseArchive, 0, 0, lastPath, batch.archivePath,
                lastInnerPath),
            *checkpointRequest);
      }
    } else {
      archive_file::appendDebugLogLine(
          "Skipped archive scan cache write because chart batch did not "
          "complete cleanly: " +
          archiveText + " requested=" + std::to_string(requestedCharts) +
          " files=" + std::to_string(deliveredCharts));
    }
  }
  scanPhaseEnd("archive-schedule-and-stream", archiveScheduleStart);
  if (shouldStop()) {
    entityScheduler.cancel();
  } else {
    entityScheduler.finish();
  }
  for (const auto &exception : entityScheduler.takeExceptions()) {
    traversalHealthy = false;
    try {
      if (exception != nullptr) {
        std::rethrow_exception(exception);
      }
    } catch (const std::exception &e) {
      archive_file::appendDebugLogLine("Chart scan worker failed: " +
                                       std::string(e.what()));
    } catch (...) {
      archive_file::appendDebugLogLine(
          "Chart scan worker failed with an unknown error.");
    }
  }
  // Parser counters are accumulated worker time, so they can exceed wall
  // time. Archive extraction and folder discovery retain their phase logs.
  archive_file::appendDebugLogLine(
      "Chart scan worker stages: charts=" + std::to_string(parserTotals.charts.load()) +
      " inputReadUs=" + std::to_string(parserTotals.read.load() / 1000) +
      " hashUs=" + std::to_string(parserTotals.hash.load() / 1000) +
      " decodeUs=" + std::to_string(parserTotals.decode.load() / 1000) +
      " parseUs=" + std::to_string(parserTotals.parse.load() / 1000) +
      " chartUpsertUs=" + std::to_string(chartUpsertNanoseconds / 1000));
  const bool scanInterrupted = shouldStop();
  if (rebuild && scanInterrupted) return {};
  if (!scanInterrupted && storageHealthy && traversalHealthy) {
    std::span<const std::filesystem::path> pending(retiredCharts);
    while (!pending.empty()) {
      const auto chunk = pending.first(std::min(kDeleteChunkSize, pending.size()));
      if (shouldStop() || !scanBatch->DeleteCharts(chunk)) return {};
      pending = pending.subspan(chunk.size());
    }
  }
  const int changedCount = scanBatch->ChangedCount();
  const bool completeLibrary = fullLibraryCoverage && !scanInterrupted;
  if (storageHealthy && traversalHealthy && reconcileExisting && !completeLibrary) {
    if (scanInterrupted) {
      if (!recordPending()) return {};
    } else if (!scanBatch->SetScanPending(roots, false) ||
               (!unresolvedArchives.empty() && !scanBatch->SetScanPending(unresolvedArchives, true))) {
      return {};
    }
  }
  const bool commitSucceeded = storageHealthy && traversalHealthy &&
      (completeLibrary ? scanBatch->CommitLibraryRefresh(unresolvedArchives) : scanBatch->Commit());
  if (!traversalHealthy) {
    archive_file::appendDebugLogLine(
        "Discarded chart scan batch after incomplete source traversal.");
  } else if (!commitSucceeded) {
    archive_file::appendDebugLogLine(
        "Failed to commit final chart scan batch.");
  }
  const bool committed = commitSucceeded;
  if (!scanInterrupted && committed) {
    // Drop persisted archive index files for archives that are no longer
    // present, so the disk cache does not grow with removed archives. Only a
    // Full scan that actually traversed every configured library entry has a
    // complete live path set; a Full refresh over a sub-folder or import
    // destination would otherwise delete index files for archives outside its
    // scope. Skipping the prune is always safe (the cache is simply left for a
    // later full-library pass).
    if (completeLibrary) {
      const std::size_t pruned = archive_file::pruneArchiveIndexCache(
          liveArchivePaths);
      if (pruned > 0) {
        archive_file::appendDebugLogLine(
            "Pruned " + std::to_string(pruned) +
            " orphaned archive index cache files after library refresh.");
      }
    }
  }
  if (committed && !interrupted.load(std::memory_order_relaxed)) {
    acknowledgeFlushRequest(pendingFlushRequest());
  }
  if (!committed) {
    upsertedChartPaths.clear();
  }
  return ChartScanResult{
      .changedCount = changedCount,
      .completed = !interrupted.load(std::memory_order_relaxed) && committed,
      .committed = committed,
      .upsertedChartPaths = std::move(upsertedChartPaths),
  };
}
