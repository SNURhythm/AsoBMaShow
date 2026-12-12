#pragma once

#include "ReplayFileAssociationCoordinator.h"

#include <memory>
#include <string>
#include <string_view>

namespace replay::persistence_detail {

inline void appendDiagnostic(std::string &destination, std::string_view phase,
                             std::string_view diagnostic) {
  if (diagnostic.empty()) {
    return;
  }
  if (!destination.empty()) {
    destination.push_back('\n');
  }
  destination.append(phase);
  destination.append(": ");
  destination.append(diagnostic);
}

// Chart and course results share the same file ownership and cleanup rules.
inline ReplayFileAssociationCoordinatorDependencies
fileAssociation(ReplayRepository &repository) {
  auto store =
      std::make_shared<ReplayFileStore>(repository.GetResolvedProfileRoot());
  return {
      .reservePath =
          [&repository](std::string_view attemptId, std::string_view stem,
                        std::int64_t playedAt) {
            return repository.ReserveModernReplayPath(attemptId, stem, playedAt);
          },
      .releasePath =
          [&repository](const auto &reservation) {
            return repository.ReleaseModernReplayPathReservation(reservation);
          },
      .reserveFile =
          [store](const ReplayPathIdentity &identity,
                  std::span<const std::byte> bytes,
                  std::string_view attemptToken) {
            return store->reserve(identity, bytes, attemptToken);
          },
      .installFile =
          [store](const ReplayFileReservation &reservation,
                  std::span<const std::byte> bytes,
                  const ReplayInstallOwnershipJournal &journal) {
            return store->install(reservation, bytes, journal);
          },
      .recordInstallIntent =
          [&repository](const auto &reservation, const auto &receipt) {
            return repository.RecordModernReplayInstallIntent(reservation,
                                                               receipt);
          },
      .inspectFile =
          [store](const ReplayFileMetadata &metadata) {
            return store->inspect(metadata);
          },
      .removeIfMatches =
          [store](const ReplayFileMetadata &metadata, std::string &diagnostic) {
            return store->removeIfMatches(metadata, diagnostic);
          },
  };
}

} // namespace replay::persistence_detail
