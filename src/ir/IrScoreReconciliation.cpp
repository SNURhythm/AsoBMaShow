#include "IrScoreReconciliation.h"

#include "../CanonicalDigest.h"
#include "../ResultContracts.h"
#include "IrProfileSettings.h"
#include "tachi/TachiEligibility.h"
#include "../Uuid.h"
#include "../scene/play/GameplayGaugeTypes.h"

#include <algorithm>
#include <array>
#include <unordered_map>
#include <unordered_set>

namespace ir {
namespace {

struct ProofKey {
  std::string_view game;
  std::string_view hash;
  int score = 0;
  int lampRank = 0;

  bool operator==(const ProofKey &) const = default;
};

struct ProofKeyHash {
  std::size_t operator()(const ProofKey &key) const noexcept {
    std::size_t value = std::hash<std::string_view>{}(key.game);
    value ^= std::hash<std::string_view>{}(key.hash) + 0x9e3779b9U +
             (value << 6U) + (value >> 2U);
    value ^= std::hash<int>{}(key.score) + 0x9e3779b9U + (value << 6U) +
             (value >> 2U);
    value ^= std::hash<int>{}(key.lampRank) + 0x9e3779b9U + (value << 6U) +
             (value >> 2U);
    return value;
  }
};

int providerLampRank(std::string_view providerId, int rank) {
  rank = normalizeClearLamp(rank);
  return providerId == tachi::kProviderId ? std::min(rank, kClearTypeFullComboRank) : rank;
}

// No entry means no evidence. A null entry is permanently ambiguous.
using ProofIndex = std::unordered_map<ProofKey, const IrRemoteScore *, ProofKeyHash>;

void addProof(ProofIndex &index, const ProofKey &key, const IrRemoteScore &score) {
  const auto [it, inserted] = index.emplace(key, &score);
  if (!inserted) it->second = nullptr;
}

IrScoreReconciliationPlan invalidPlan(std::string_view diagnostic) {
  return {.status = IrScoreReconciliationPlan::Status::Invalid,
          .diagnostic = sanitizeDiagnostic(diagnostic)};
}

bool knownLampRank(int value) {
  constexpr std::array ranks{
      kClearTypeFailedRank,
      kClearTypeAssistedEasyClearRank,
      kClearTypeLightAssistedEasyClearRank,
      kClearTypeEasyClearRank,
      kClearTypeNormalClearRank,
      kClearTypeHardClearRank,
      kClearTypeExHardClearRank,
      kClearTypeFullComboRank,
      kClearTypePerfectRank,
      kClearTypeMaxRank,
  };
  return std::ranges::find(ranks, normalizeClearLamp(value)) != ranks.end();
}

bool validLocalCandidate(const IrLocalReceiptCandidate &candidate,
                         std::string &diagnostic) {
  if (candidate.modernChartResultId <= 0 ||
      !uuid::isCanonicalLowerV4(candidate.attemptId)) {
    diagnostic = "IR reconciliation local identity is invalid";
    return false;
  }
  if (candidate.keyMode != 0 &&
      !result_contract::isValidKeyMode(candidate.keyMode)) {
    diagnostic = "IR reconciliation local key mode is invalid";
    return false;
  }
  if ((!candidate.chartMd5.empty() &&
       !canonical_digest::isCanonicalLowerHex(candidate.chartMd5, 32)) ||
      (!candidate.chartSha256.empty() &&
       !canonical_digest::isCanonicalLowerHex(candidate.chartSha256, 64)) ||
      (candidate.chartMd5.empty() && candidate.chartSha256.empty())) {
    diagnostic = "IR reconciliation local chart hash is invalid";
    return false;
  }
  if (candidate.score < 0 || !knownLampRank(candidate.lampRank)) {
    diagnostic = "IR reconciliation local score or lamp is invalid";
    return false;
  }
  if (candidate.outboxRowId.has_value() != candidate.outboxState.has_value()) {
    diagnostic = "IR reconciliation outbox identity is incomplete";
    return false;
  }
  if (candidate.outboxRowId &&
      (*candidate.outboxRowId <= 0 ||
       !isKnownIrOutboxState(static_cast<int>(*candidate.outboxState)))) {
    diagnostic = "IR reconciliation outbox row is invalid";
    return false;
  }
  return true;
}

bool hashesAgree(const IrLocalReceiptCandidate &local,
                 const IrRemoteScore &remote) {
  if (!local.chartSha256.empty() && !remote.chartSha256.empty()) {
    if (local.chartSha256 != remote.chartSha256) {
      return false;
    }
    return local.chartMd5.empty() || remote.chartMd5.empty() ||
           local.chartMd5 == remote.chartMd5;
  }
  return !local.chartMd5.empty() && !remote.chartMd5.empty() &&
         local.chartMd5 == remote.chartMd5;
}

std::array<std::string_view, 2> candidateGames(int keyMode) {
  if (keyMode == 7) {
    return {"bms-7k", {}};
  }
  if (keyMode == 14) {
    return {"bms-14k", {}};
  }
  if (keyMode == 0) {
    return {"bms-7k", "bms-14k"};
  }
  return {};
}

const IrRemoteScore *findUniqueProofMatch(std::string_view providerId,
                                          const IrLocalReceiptCandidate &local,
                                          const ProofIndex &sha256Index,
                                          const ProofIndex &md5Index) {
  const IrRemoteScore *match = nullptr;
  const int lamp = providerLampRank(providerId, local.lampRank);
  for (const auto game : candidateGames(local.keyMode)) {
    if (game.empty()) continue;
    const auto merge = [&](const ProofIndex &index, std::string_view hash) {
      if (hash.empty()) return true;
      const auto found = index.find({game, hash, local.score, lamp});
      if (found == index.end()) return true;
      if (!found->second || (match && match != found->second)) return false;
      match = found->second;
      return true;
    };
    if (!merge(sha256Index, local.chartSha256) || !merge(md5Index, local.chartMd5))
      return nullptr;
  }
  return match && hashesAgree(local, *match) ? match : nullptr;
}

bool consistentReceipt(std::string_view providerId,
                       const IrLocalReceiptCandidate &local,
                       const IrRemoteScore &remote) {
  const auto games = candidateGames(local.keyMode);
  return (!local.currentReceipt->remoteUserId ||
          *local.currentReceipt->remoteUserId == remote.remoteUserId) &&
         std::ranges::find(games, remote.game) != games.end() &&
         local.score == remote.score &&
         providerLampRank(providerId, local.lampRank) == providerLampRank(providerId, remote.lampRank) &&
         hashesAgree(local, remote);
}

IrSubmissionReceipt snapshotReceipt(std::string_view providerId,
                                    std::string_view serverOrigin,
                                    const IrLocalReceiptCandidate &local,
                                    const IrRemoteScore &remote,
                                    std::int64_t confirmedAtUnixMillis) {
  return {
      .id = 0,
      .providerId = std::string(providerId),
      .serverOrigin = std::string(serverOrigin),
      .replayId = 0,
      .modernChartResultId = local.modernChartResultId,
      .attemptId = local.attemptId,
      .chartMd5 = local.chartMd5.empty() ? remote.chartMd5 : local.chartMd5,
      .chartSha256 =
          local.chartSha256.empty() ? remote.chartSha256 : local.chartSha256,
      .remoteUserId = remote.remoteUserId,
      .remoteChartId = remote.remoteChartId,
      .remoteScoreId = remote.remoteScoreId,
      .source = IrReceiptConfirmationSource::Snapshot,
      .observedInSnapshot = true,
      .confirmedAtUnixMillis = confirmedAtUnixMillis,
  };
}

void recordRepresentedOutbox(const IrLocalReceiptCandidate &local,
                             bool submissionOwnsDelivery,
                             IrScoreReconciliationPlan &plan) {
  if (!local.outboxRowId || !local.outboxState) {
    return;
  }
  switch (*local.outboxState) {
  case IrOutboxState::Pending:
  case IrOutboxState::BlockedConfiguration:
  case IrOutboxState::FailedPermanent:
    plan.settledOutboxRowIds.push_back(*local.outboxRowId);
    break;
  case IrOutboxState::Succeeded:
    if (submissionOwnsDelivery) {
      plan.purgedSucceededOutboxRowIds.push_back(*local.outboxRowId);
    }
    break;
  case IrOutboxState::Uploading:
  case IrOutboxState::AwaitingRemoteResult:
    break;
  }
}

} // namespace

struct IrScoreReconciliationIndex::Index {
  std::string providerId;
  std::string serverOrigin;
  std::int64_t confirmedAtUnixMillis = 0;
  std::string diagnostic;
  std::unordered_map<std::string_view, const IrRemoteScore *> remoteById;
  ProofIndex sha256Index;
  ProofIndex md5Index;
};

IrScoreReconciliationIndex::~IrScoreReconciliationIndex() = default;

IrScoreReconciliationIndex::IrScoreReconciliationIndex(
    std::string_view providerId, std::string_view serverOrigin,
    std::span<const IrRemoteScore> remote, std::int64_t confirmedAtUnixMillis)
    : index_(std::make_unique<Index>()) {
  auto &index = *index_;
  const auto normalizedOrigin = normalizeServerOrigin(serverOrigin);
  if (!ir::isValidProviderId(providerId) || !normalizedOrigin ||
      *normalizedOrigin != serverOrigin || confirmedAtUnixMillis <= 0) {
    index.diagnostic = "IR reconciliation identity or confirmation time is invalid";
    return;
  }
  if (remote.size() > kMaximumIrRemoteScoreSnapshotEntries) {
    index.diagnostic = "IR reconciliation remote input is oversized";
    return;
  }
  index.providerId = providerId;
  index.serverOrigin = serverOrigin;
  index.confirmedAtUnixMillis = confirmedAtUnixMillis;
  index.remoteById.reserve(remote.size());
  index.sha256Index.reserve(remote.size());
  index.md5Index.reserve(remote.size());
  for (const auto &score : remote) {
    if (!validateIrRemoteScore(score, index.diagnostic)) return;
    if (!index.remoteById.emplace(score.remoteScoreId, &score).second) {
      index.diagnostic = "IR reconciliation remote identities are duplicated";
      return;
    }
    const int lamp = providerLampRank(providerId, score.lampRank);
    if (!score.chartSha256.empty())
      addProof(index.sha256Index, {score.game, score.chartSha256, score.score, lamp}, score);
    if (!score.chartMd5.empty())
      addProof(index.md5Index, {score.game, score.chartMd5, score.score, lamp}, score);
  }
}

IrScoreReconciliationPlan IrScoreReconciliationIndex::planPage(
    std::span<const IrLocalReceiptCandidate> local) const {
  const auto &[providerId, serverOrigin, confirmedAtUnixMillis, error,
               remoteById, sha256Index, md5Index] = *index_;
  if (!error.empty()) return invalidPlan(error);
  IrScoreReconciliationPlan plan;
  std::unordered_set<int> modernResultIds;
  std::unordered_set<std::string_view> attemptIds;
  std::unordered_set<std::int64_t> outboxIds;
  modernResultIds.reserve(local.size());
  attemptIds.reserve(local.size());
  outboxIds.reserve(local.size());
  for (const auto &candidate : local) {
    std::string diagnostic;
    if (!validLocalCandidate(candidate, diagnostic)) {
      return invalidPlan(diagnostic);
    }
    if (!modernResultIds.emplace(candidate.modernChartResultId).second ||
        !attemptIds.emplace(candidate.attemptId).second ||
        (candidate.outboxRowId &&
         !outboxIds.emplace(*candidate.outboxRowId).second)) {
      return invalidPlan("IR reconciliation local identities are duplicated");
    }
    if (candidate.outboxState == IrOutboxState::Uploading) {
      return invalidPlan(
          "IR reconciliation cannot run with active outbox work");
    }
    if (candidate.currentReceipt &&
        candidate.currentReceipt->providerId == providerId &&
        candidate.currentReceipt->serverOrigin == serverOrigin) {
      if (!validateIrSubmissionReceipt(*candidate.currentReceipt, diagnostic) ||
          candidate.currentReceipt->replayId != 0 ||
          candidate.currentReceipt->modernChartResultId !=
              candidate.modernChartResultId ||
          candidate.currentReceipt->attemptId != candidate.attemptId ||
          (!candidate.chartMd5.empty() &&
           !candidate.currentReceipt->chartMd5.empty() &&
           candidate.currentReceipt->chartMd5 != candidate.chartMd5) ||
          (!candidate.chartSha256.empty() &&
           candidate.currentReceipt->chartSha256 != candidate.chartSha256)) {
        return invalidPlan(diagnostic.empty()
                               ? "IR reconciliation receipt disagrees with "
                                 "its modern result"
                               : diagnostic);
      }
    }
  }
  for (const auto &candidate : local) {
    const auto preserveAmbiguousSubmission = [&] {
      if (candidate.currentReceipt &&
          candidate.currentReceipt->source ==
              IrReceiptConfirmationSource::Submission &&
          !candidate.currentReceipt->observedInSnapshot) {
        ++plan.ambiguousReceiptsPreserved;
      }
    };
    if (candidate.currentReceipt &&
        (candidate.currentReceipt->providerId != providerId ||
         candidate.currentReceipt->serverOrigin != serverOrigin)) {
      continue;
    }
    if (candidate.currentReceipt) {
      const auto found =
          remoteById.find(candidate.currentReceipt->remoteScoreId);
      if (found != remoteById.end()) {
        // Older deferred batches could attach a sibling's ID. Keep the
        // original receipt and its duplicate protection until resolved.
        if (!consistentReceipt(providerId, candidate, *found->second)) {
          ++plan.ambiguousReceiptsPreserved;
          continue;
        }
        IrSubmissionReceipt receipt = *candidate.currentReceipt;
        receipt.remoteUserId = found->second->remoteUserId;
        receipt.remoteChartId = found->second->remoteChartId;
        receipt.observedInSnapshot = true;
        receipt.confirmedAtUnixMillis = confirmedAtUnixMillis;
        const bool submissionOwnsDelivery =
            receipt.source == IrReceiptConfirmationSource::Submission;
        plan.upsertedReceipts.push_back(std::move(receipt));
        recordRepresentedOutbox(candidate, submissionOwnsDelivery, plan);
        continue;
      }
      if (candidate.currentReceipt->observedInSnapshot) {
        plan.deletedReceiptIds.push_back(candidate.currentReceipt->id);
        if (candidate.currentReceipt->source ==
                IrReceiptConfirmationSource::Submission &&
            candidate.outboxRowId &&
            candidate.outboxState == IrOutboxState::Succeeded) {
          plan.purgedSucceededOutboxRowIds.push_back(*candidate.outboxRowId);
        }
        continue;
      }
    }
    if (!candidate.eligible) {
      preserveAmbiguousSubmission();
      continue;
    }
    const IrRemoteScore *match =
        findUniqueProofMatch(providerId, candidate, sha256Index, md5Index);
    if (match == nullptr || match->chartSha256.empty() ||
        (candidate.currentReceipt && !consistentReceipt(providerId, candidate, *match))) {
      preserveAmbiguousSubmission();
      continue;
    }
    IrSubmissionReceipt receipt = snapshotReceipt(
        providerId, serverOrigin, candidate, *match, confirmedAtUnixMillis);
    if (candidate.currentReceipt) {
      receipt.id = candidate.currentReceipt->id;
      receipt.source = candidate.currentReceipt->source;
    }
    const bool submissionOwnsDelivery =
        receipt.source == IrReceiptConfirmationSource::Submission;
    plan.upsertedReceipts.push_back(std::move(receipt));
    recordRepresentedOutbox(candidate, submissionOwnsDelivery, plan);
  }
  std::ranges::sort(plan.upsertedReceipts, {},
                    &IrSubmissionReceipt::modernChartResultId);
  std::ranges::sort(plan.deletedReceiptIds);
  std::ranges::sort(plan.settledOutboxRowIds);
  std::ranges::sort(plan.purgedSucceededOutboxRowIds);
  return plan;
}

IrScoreReconciliationPlan planScoreReconciliation(
    std::string_view providerId, std::string_view serverOrigin,
    std::span<const IrLocalReceiptCandidate> local,
    std::span<const IrRemoteScore> remote, std::int64_t confirmedAtUnixMillis) {
  return IrScoreReconciliationIndex(providerId, serverOrigin, remote, confirmedAtUnixMillis)
      .planPage(local);
}

} // namespace ir
