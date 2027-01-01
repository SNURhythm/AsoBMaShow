#include "ReplayFileReconciler.h"

#include "ReplayFileStore.h"

namespace replay {

ReplayFileReconciliationReport reconcileProfileReplayFiles(
    ReplayRepository &repository,
    std::chrono::system_clock::time_point staleTemporaryCutoff) noexcept {
  try {
    ReplayFileStore store(repository.GetResolvedProfileRoot());
    ReplayFileReconciler reconciler({
        .listTombstones =
            [&repository, &store] {
              auto inventory = loadAgreedModernReplayTombstoneInventory(
                  repository, [&store](const auto &entry) {
                    return store.cleanupCandidate(entry.cleanupMetadata()) !=
                           ReplayCleanupCandidate::Absent;
                  });
              for (auto &entry : inventory.entries) {
                // Older tombstones have no recorded manual-cleanup flag.
                if (store.cleanupCandidate(entry.cleanupMetadata()) ==
                    ReplayCleanupCandidate::Oversized)
                  entry.cleanup.manualOnly = true;
              }
              return inventory;
            },
        .removeTombstonedEntryIfMatches =
            [&store](const ReplayFileMetadata &metadata,
                     std::string &diagnostic) {
              bool removed = false;
              const bool success = store.removeObservedIfMatches(
                  metadata, diagnostic, &removed);
              return TombstoneRemoval(success, removed);
            },
        .removeStaleTemporaryFiles =
            [&store](auto cutoff) { store.removeStaleTemporaryFiles(cutoff); },
        .removeStaleShareSnapshots =
            [&store](auto cutoff) { store.removeStaleShareSnapshots(cutoff); },
        .listReservations =
            [&repository] {
              return loadAgreedModernReplayPathReservationInventory(repository);
            },
        .removeOwnedReservedEntry =
            [&store](const ReplayFileMetadata &metadata,
                     std::string &diagnostic) {
              return store.removeIfMatches(metadata, diagnostic);
            },
        .releaseReservation =
            [&repository](const auto &reservation) {
              return repository.ReleaseModernReplayPathReservation(reservation);
            },
    });
    return reconciler.reconcile(staleTemporaryCutoff);
  } catch (...) {
    ReplayFileReconciliationReport report;
    report.failures.emplace_back("replay reconciliation setup failed");
    return report;
  }
}

} // namespace replay
