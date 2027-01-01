#pragma once

#include "ReplayFileLifecycle.h"
#include "ReplayProfileInventory.h"

#include "../repositories/ReplayRepository.h"

#include <chrono>
#include <functional>
#include <string>
#include <vector>

namespace replay {

struct TombstoneRemoval {
  // The file can disappear between the inventory scan and the cleanup lease.
  TombstoneRemoval(bool success) : success(success), removed(success) {}
  TombstoneRemoval(bool success, bool removed) : success(success), removed(removed) {}
  bool success;
  bool removed;
};

struct ReplayFileReconcilerDependencies {
  std::function<ModernReplayFileInventoryOutcome()> listTombstones;
  std::function<TombstoneRemoval(const ReplayFileMetadata &, std::string &)>
      removeTombstonedEntryIfMatches;
  std::function<void(std::chrono::system_clock::time_point)>
      removeStaleTemporaryFiles;
  std::function<void(std::chrono::system_clock::time_point)>
      removeStaleShareSnapshots;
  std::function<ModernReplayReservationReconciliationOutcome()>
      listReservations;
  std::function<bool(const ReplayFileMetadata &, std::string &)>
      removeOwnedReservedEntry;
  std::function<ModernReplayReservationReleaseOutcome(
      const ModernReplayPathReservation &)>
      releaseReservation;
};

struct ReplayFileReconciliationReport {
  std::size_t referencesScanned = 0;
  std::size_t tombstonesFound = 0;
  std::size_t filesRemoved = 0;
  std::size_t reservationsScanned = 0;
  std::size_t unassociatedReservationsFound = 0;
  std::size_t attachedReservationsFound = 0;
  std::size_t unassociatedFilesRemoved = 0;
  std::size_t reservationsReleased = 0;
  std::vector<std::string> manualCleanup; // Profile-relative BRD paths.
  std::vector<std::string> failures;

  [[nodiscard]] std::string manualCleanupNotice() const;
};

class ReplayFileReconciler {
public:
  explicit ReplayFileReconciler(ReplayFileReconcilerDependencies dependencies);

  [[nodiscard]] ReplayFileReconciliationReport
  reconcile(std::chrono::system_clock::time_point staleTemporaryCutoff) const
      noexcept;

private:
  ReplayFileReconcilerDependencies dependencies_;
};

// Startup and profile switching share this complete profile-boundary cleanup
// so neither lifecycle can leave tombstones, reservations, or private
// temporaries behind until a later process launch.
[[nodiscard]] ReplayFileReconciliationReport reconcileProfileReplayFiles(
    ReplayRepository &repository,
    std::chrono::system_clock::time_point staleTemporaryCutoff) noexcept;

} // namespace replay
