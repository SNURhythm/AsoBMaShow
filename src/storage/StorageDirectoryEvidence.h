#pragma once
#include "StoragePreflight.h"

namespace storage_management {
struct StorageEvidenceMetrics {
  std::uint64_t directoryChecks = 0, chartChecks = 0, membershipEnumerations = 0, membershipEntries = 0;
  std::uint64_t generationChecks = 0;
};
// One active directory, plus bounded chart-only evidence for its ancestors and descendants.
class StorageDirectoryEvidence {
public:
  StorageDirectoryEvidence(StorageDirectorySummary &, const StoragePreflight &,
      StorageDirectoryLimits, StorageEvidenceMetrics * = nullptr);
  bool Load(Checkpoint, std::string &);
  StorageDirectoryInventory &Candidates() { return *candidates_; }
  StorageDirectoryInventory &Directory() { return *directory_; }
  bool Candidate(const AssetCandidate &, Checkpoint, std::string &) const;
  bool BeforeCommit(const AssetCandidate &, const std::vector<StorageFileChange> &, Checkpoint, std::string &);
  bool Advance(const AssetCandidate &, const FileResult &, Checkpoint, std::string &);
  bool AdvanceRecovery(const std::vector<StorageFileChange> &, Checkpoint, std::string &);
  bool Finish(Checkpoint, std::string &);
private:
  bool CaptureCharts(const StorageDirectoryInventory &, Checkpoint, std::string &);
  bool LoadDescendants(Checkpoint, std::string &);
  bool Unchanged(const std::filesystem::path &, const FileIdentity &, std::string &) const;
  bool CheckScopes(bool changingLocal, Checkpoint, std::string &) const;
  bool CheckEntries(const std::vector<StorageFileChange> &, Checkpoint, std::string &, StorageDirectoryStamp &);
  bool CheckChanges(const std::vector<StorageFileChange> &, Checkpoint, std::string &);
  bool ApplyChanges(const std::vector<StorageFileChange> &, std::string &);
  StorageDirectorySummary &summary_;
  const StoragePreflight &preflight_;
  StorageDirectoryLimits limits_;
  StorageEvidenceMetrics *metrics_;
  std::unique_ptr<StorageDirectoryInventory> directory_, candidates_, charts_;
  std::vector<StorageDirectorySummary> scopes_;
  // Only the few names touched by the current local transaction.
  std::vector<StorageFileChange> verifiedChanges_;
  std::optional<std::uint32_t> generation_;
};
}
