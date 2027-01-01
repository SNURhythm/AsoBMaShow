#pragma once

#include "SkinPackageTypes.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace skin {

struct SkinDiagnosticHistoryRecord;
class SkinPackageStore;

struct SkinCatalogEntrySnapshot {
  static constexpr std::size_t maxConfigurations = 256;
  static constexpr std::size_t maxDiagnostics = 256;
  SkinEntryId entry;
  std::string revisionDigest;
  SkinValidationDisposition validation = SkinValidationDisposition::Invalid;
  std::optional<SkinEntryMetadataSnapshot> metadata;
  std::vector<std::string> validatedConfigurationDigests;
  std::vector<SkinDiagnostic> diagnostics;

  void appendDiagnostics(std::span<const SkinDiagnostic> current);
};

struct SkinPackageCatalogSnapshot {
  std::uint64_t catalogGeneration = 0;
  std::uint64_t sourceGeneration = 0;
  std::vector<SkinPackageId> packages;
  std::vector<SkinCatalogEntrySnapshot> entries;
};

class SkinPackageCatalog {
public:
  explicit SkinPackageCatalog(std::filesystem::path privateCatalogRoot);
  ~SkinPackageCatalog();

  SkinPackageCatalog(const SkinPackageCatalog &) = delete;
  SkinPackageCatalog &operator=(const SkinPackageCatalog &) = delete;

  std::shared_ptr<const SkinPackageCatalogSnapshot> snapshot() const noexcept;
  std::vector<SkinDiagnosticHistoryRecord> loadDiagnosticHistory() const;
  bool replaceDiagnosticHistory(
      std::span<const SkinDiagnosticHistoryRecord> records);
  bool flushDiagnosticHistory();
  void flush();
  void shutdown() noexcept;

private:
  friend class SkinPackageStore;
  bool recover(std::string_view expectedDigest = {});
  bool decodeSnapshotBytes(std::string_view,
                           SkinPackageCatalogSnapshot &) const;
  bool replaceSnapshotDurably(SkinPackageCatalogSnapshot,
                              std::vector<SkinDiagnostic> &);
  struct PreparedWrite {
    std::shared_ptr<const SkinPackageCatalogSnapshot> snapshot;
    std::string bytes;
  };
  static std::optional<PreparedWrite> prepareWrite(SkinPackageCatalogSnapshot);
  bool replaceSnapshotAsyncIfGeneration(std::uint64_t expectedCatalog,
                                        std::uint64_t expectedSource,
                                        PreparedWrite);
  std::string snapshotDigest(const SkinPackageCatalogSnapshot &) const;
  bool writeSnapshotFile(const std::filesystem::path &,
                         const SkinPackageCatalogSnapshot &,
                         std::vector<SkinDiagnostic> &) const;

  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace skin
