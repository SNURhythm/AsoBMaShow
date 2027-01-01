#pragma once

#include "SkinTreeSnapshotter.h"
#include "../SkinSafetyPolicy.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string_view>
#include <vector>

namespace skin {

class SkinPackageStore;

enum class SkinImportIoOperation : std::uint8_t {
  VisibleRootIssued,
  BeforeVisibleDirectory,
  BeforeVisibleFile,
  AfterVisibleFileWritten,
  BeforeVisibleSnapshot,
  OwnedArchiveCopyChunk,
  RawZipRecord,
  OwnedArchiveHashChunk,
  BeforeVisiblePublication,
};

// Narrow observer seam for deterministic cancellation and path-race tests.
// Production leaves this unset.
class SkinImportIoObserver {
public:
  virtual ~SkinImportIoObserver() = default;
  virtual void reached(SkinImportIoOperation,
                       const std::filesystem::path &) const = 0;
};

class PreparedPackage {
public:
  PreparedPackage(PreparedPackage &&) noexcept;
  PreparedPackage &operator=(PreparedPackage &&) noexcept;
  PreparedPackage(const PreparedPackage &) = delete;
  PreparedPackage &operator=(const PreparedPackage &) = delete;
  ~PreparedPackage();

  const SkinPackageId &packageId() const noexcept;
  const SkinRevision &candidateRevision() const noexcept;
  std::span<const SkinEntryId> entries() const noexcept;
  const std::filesystem::path &visibleStagingRoot() const noexcept;
  SkinRevisionReadView readView() const noexcept;

private:
  std::optional<SkinRevisionLease> publishRevision(std::string &error);
  bool renameVisibleStagingTo(const std::filesystem::path &destination,
                              std::vector<SkinDiagnostic> &diagnostics);
  bool relocateVisibleOwnershipTo(const std::filesystem::path &destination,
                                  std::vector<SkinDiagnostic> &diagnostics);
  void releaseVisibleOwnership() noexcept;

  PreparedPackage(PreparedSkinRevision, std::vector<SkinEntryId>,
                  std::filesystem::path, std::shared_ptr<void>);
  struct State;
  std::unique_ptr<State> state_;
  friend class SkinArchiveImporter;
  friend class SkinPackageStore;
};

struct PreparePackageResult {
  std::optional<PreparedPackage> prepared;
  bool cancelled = false;
  std::vector<SkinDiagnostic> diagnostics;
};

class SkinArchiveImporter {
public:
  SkinArchiveImporter(
      SkinStorageRoots, const SkinAliasDetector &,
      std::shared_ptr<const SkinImportIoObserver> observer = {},
      SkinSafetyPolicy safetyPolicy = SkinSafetyPolicy{});

  PreparePackageResult prepareArchive(const std::filesystem::path &,
                                      const SkinPackageId &, std::stop_token,
                                      SkinProgressCallback);
  PreparePackageResult prepareFolder(const std::filesystem::path &,
                                     const SkinPackageId &, std::stop_token,
                                     SkinProgressCallback);
  // A user package named import-1 (or even a token-shaped name) is valid.
  // Only paired private reservations can identify our pre-journal staging.
  static bool isPendingImport(const SkinStorageRoots &, std::string_view name);

private:
  SkinStorageRoots roots_;
  const SkinAliasDetector &aliases_;
  std::shared_ptr<const SkinImportIoObserver> observer_;
  SkinSafetyPolicy safetyPolicy_;
};

} // namespace skin
