#pragma once

#include "../bms_parser.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

struct ChartSourcePreference {
  int priority = 0;
  std::uint64_t archiveSize = 0;
};

struct SolidArchiveRecord {
  std::filesystem::path path;
};

struct SolidArchiveUpdate {
  std::filesystem::path path;
  std::uint64_t uncompressedSize = 0;
  int fileCount = 0;
};

struct ArchiveScanCacheRecord {
  std::filesystem::path path;
  std::int64_t archiveSize = 0;
  std::int64_t mtimeNs = 0;
  bool solid = false;
  std::uint64_t uncompressedSize = 0;
  int fileCount = 0;
  int chartCount = -1;
  int recognitionVersion = 0;
};

struct ArchiveScanCacheUpdate {
  std::filesystem::path path;
  bool solid = false;
  std::uint64_t uncompressedSize = 0;
  int fileCount = 0;
  int chartCount = 0;
  int recognitionVersion = 0;
};

struct ChartSourcePreferenceUpdate {
  std::filesystem::path path;
  int priority = 0;
  std::uint64_t archiveSize = 0;
};

struct ChartScanCheckpoint {
  bool found = false;
  std::string scanSignature;
  std::string phase;
  int nextIndex = 0;
  int subIndex = 0;
  std::filesystem::path lastPath;
  std::filesystem::path archivePath;
  std::int64_t archiveSize = 0;
  std::int64_t archiveMtimeNs = 0;
  std::string lastInnerPath;
};

struct CompletedArchiveRecord {
  std::filesystem::path path;
  std::int64_t size = 0;
  std::int64_t mtimeNs = 0;
};

struct ChartScanSnapshot {
  std::vector<bms_parser::ChartMeta> charts;
  std::vector<SolidArchiveRecord> solidArchives;
  std::vector<ArchiveScanCacheRecord> archiveCache;
  std::vector<CompletedArchiveRecord> completedArchives;
  std::optional<ChartScanCheckpoint> checkpoint;
};

struct ChartFolderSyncStats {
  std::size_t storedFolders = 0;
  std::size_t visitedFolders = 0;
  std::size_t childChecks = 0;
  std::size_t subtreeChecks = 0;
};

enum class ChartScanSnapshotLoad {
  Full,
  CheckpointOnly,
  // Everything Full loads except the full chart metadata rows: solid archives,
  // archive scan cache, completed archives, and the checkpoint. Used by the
  // scanner, which reconciles stored charts from the lightweight identity
  // records instead of materializing every column for the whole library.
  Reconcile,
};

struct ChartScanFileState {
  int parserGeneration = 0;
  bool explicitPreview = false;
  std::int64_t size = -1;
  std::int64_t mtimeNs = 0;
  std::int64_t changeNs = -1;
  bool operator==(const ChartScanFileState &) const = default;
};

// The reconcile pass compares stored identities and ordinary-file flags
// without materializing full chart metadata for the whole library.
struct ChartScanReconcileIdentity {
  std::filesystem::path path;
  std::string md5;
  std::string sha256;
  bool hasDocument = false;
  // Applies only to ordinary files. Archive preferences are updated by batch.
  bool needsSourcePreferenceRefresh = false;
  std::string preview;
  ChartScanFileState file;
};
