#pragma once

#include "../ThreadCompat.h"
#include "../i18n/Localization.h"
#include "../ir/IrSavedResultBatchUpload.h"
#include "../ir/IrUploadCandidates.h"

#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ir_uploads {

struct ProviderAvailabilityInput {
  bool enabled = false;
  bool hasCredential = false;
  bool httpsOrigin = false;
  bool driverCanSubmit = false;
  bool submissionServiceAvailable = false;
};

struct ProviderAvailability {
  bool canSubmit = false;
  i18n::Text statusText;
};

[[nodiscard]] ProviderAvailability
evaluateProviderAvailability(const ProviderAvailabilityInput &input);

namespace detail {

[[nodiscard]] std::size_t
eraseQueuedAttemptIds(std::vector<std::string> &failedAttemptIds,
                      std::span<const std::string> queuedAttemptIds);

} // namespace detail

struct VerificationOutcome {
  std::optional<ir::IrSubmission> submission;
  std::string diagnostic;
};

struct PreparationDependencies {
  std::function<VerificationOutcome(const ir::IrUploadCandidateSummary &,
                                    const std::stop_token &)>
      verify;
  std::function<ir::IrSavedResultBatchUploadResult(
      std::span<const ir::IrSubmission>)>
      enqueueBatch;
  std::function<void(std::size_t completed, std::size_t total)> progress;
};

struct PreparationFailureReason {
  std::string attemptId;
  std::string diagnostic;
};

struct PreparationOutcome {
  bool cancelled = false;
  std::vector<std::string> queuedAttemptIds;
  std::vector<std::string> failedAttemptIds;
  std::vector<PreparationFailureReason> failureReasons;
};

class DurableEnqueueGate {
public:
  void requestCancellation() noexcept;
  [[nodiscard]] std::optional<ir::IrSavedResultBatchUploadResult>
  enqueueUnlessCancelled(const std::stop_token &stopToken,
                         std::span<const ir::IrSubmission> submissions,
                         const std::function<ir::IrSavedResultBatchUploadResult(
                             std::span<const ir::IrSubmission>)> &enqueueBatch);

private:
  std::mutex mutex_;
  bool cancellationRequested_ = false;
  bool enqueueStarted_ = false;
};

[[nodiscard]] PreparationOutcome prepareSelectedCandidates(
    std::span<const ir::IrUploadCandidateSummary> candidates,
    const std::stop_token &stopToken,
    const PreparationDependencies &dependencies,
    std::shared_ptr<DurableEnqueueGate> enqueueGate = {}) noexcept;

class Controller {
public:
  void replaceCandidates(std::vector<ir::IrUploadCandidateSummary> candidates);
  void applyCandidateRefresh(
      std::optional<std::vector<ir::IrUploadCandidateSummary>> candidates);
  void toggle(const std::string &attemptId);
  void selectAll();
  void clearSelection();

  [[nodiscard]] std::vector<ir::IrUploadCandidateSummary> beginPreparation();
  void setPreparationProgress(std::size_t completed, std::size_t total);
  void markCancellationRequested();
  void completePreparation(const PreparationOutcome &outcome);

  [[nodiscard]] const std::vector<ir::IrUploadCandidateSummary> &candidates() const {
    return candidates_;
  }
  [[nodiscard]] const std::unordered_set<std::string> &
  selectedAttemptIds() const {
    return selectedAttemptIds_;
  }
  [[nodiscard]] std::size_t selectedCount() const noexcept {
    return selectedAttemptIds_.size();
  }
  [[nodiscard]] bool isSelected(const std::string &attemptId) const noexcept {
    return selectedAttemptIds_.contains(attemptId);
  }
  // The candidate list already receives the full selection on publication.
  // Progress-only refreshes should never re-compare all selected IDs.
  [[nodiscard]] bool takeSelectionChange() noexcept {
    const bool changed = selectionChanged_;
    selectionChanged_ = false;
    return changed;
  }
  [[nodiscard]] bool selectionLocked() const noexcept { return preparing_; }
  [[nodiscard]] std::string statusText() const {
    return statusText_.resolve();
  }
  [[nodiscard]] const i18n::Text &statusMessage() const noexcept {
    return statusText_;
  }

private:
  void applySessionFailureReasons();

  std::vector<ir::IrUploadCandidateSummary> candidates_;
  std::unordered_set<std::string> selectedAttemptIds_;
  std::unordered_map<std::string, std::string> sessionFailureReasons_;
  bool candidatesAvailable_ = false;
  bool selectionChanged_ = false;
  bool preparing_ = false;
  i18n::Text statusText_;
};

} // namespace ir_uploads
