#include "DownloadCoordinator.h"
#include "DownloadUrlPolicy.h"
#include "../AtomicFile.h"
#include <algorithm>
#include <exception>
#include <fstream>

namespace downloads {
namespace {
std::string boundedMessage(const std::string &message, std::size_t limit) {
  if (message.size() <= limit) return message;
  // Cutting a UTF-8 character in half makes the entire manifest unwritable.
  while (limit && (static_cast<unsigned char>(message[limit]) & 0xc0) == 0x80)
    --limit;
  return message.substr(0, limit);
}
void saveCheckpoint(JobStore &store, const Job &job) {
  // Background transitions have no caller to handle a rejected update.
  if (!store.update(job)) throw std::runtime_error("Download state update was rejected.");
}
bool completeFile(const std::filesystem::path &path) {
  std::error_code error;
  return std::filesystem::is_regular_file(std::filesystem::symlink_status(path, error)) && !error;
}
void markCancelled(Job &job) {
  job.state = State::Cancelled;
  job.result.reset();
  job.decision.reset();
  job.message.clear();
  // Like a completed deletion, cancellation has no library delivery pending.
  // In a full legacy manifest, true also frees the byte a new revision digit needs.
  job.libraryAcknowledged = true;
}
std::string persistenceMessage(std::exception_ptr error, const char *fallback) {
  try {
    std::rethrow_exception(error);
  } catch (const HistoryFull &full) {
    return full.what();
  } catch (...) {
    return fallback;
  }
}
}
DownloadCoordinator::DownloadCoordinator(std::filesystem::path root, CoordinatorHooks hooks)
    : store_(std::move(root), std::move(hooks.cleanup)), hooks_(std::move(hooks)) {
  for (auto job : store_.jobs()) {
    // Only acceptFile can move an OS-completed file to this attempt's path.
    // A process death after rename but before the manifest write needs no scan.
    try {
      if (job.state == State::Transferring && completeFile(store_.archivePath(job.id, job.attempt))) {
        job.state = State::Downloaded;
        job.downloadedBytes = job.totalBytes = std::filesystem::file_size(store_.archivePath(job.id, job.attempt));
      } else if (job.state == State::Importing) {
        job.state = State::NeedsAttention;
        job.message = interruptedImportMessage;
      } else continue;
      saveCheckpoint(store_, job);
    } catch (...) {
      // Keep the persisted attempt and any prepared publication intact. Tasks
      // must still open so the user can free space and retry this job.
      persistenceErrors_[job.id] = persistenceMessage(std::current_exception(),
          "Could not save recovered download state. Free storage and retry.");
    }
  }
  worker_ = std::jthread([this] { importLoop(); });
}
DownloadCoordinator::~DownloadCoordinator() {
  {
    std::lock_guard lock(mutex_);
    stopping_ = true;
    interrupted_ = true;
  }
  changed_.notify_all();
  if (worker_.joinable()) worker_.join();
}
Job DownloadCoordinator::submit(Request request) {
  Job job;
  {
    std::lock_guard lock(mutex_);
    job = store_.submit(std::move(request));
  }
  pumpTransfers();
  return job;
}
std::vector<Job> DownloadCoordinator::jobs() const {
  std::lock_guard lock(mutex_);
  auto jobs = store_.jobs();
  for (auto &job : jobs) {
    applyTransientStateLocked(job);
    if (job.state != State::Importing) continue;
    if (const auto progress = importProgress_.find(job.id); progress != importProgress_.end()) {
      job.message = progress->second.message;
      job.downloadedBytes = progress->second.downloadedBytes;
      job.totalBytes = progress->second.totalBytes;
    }
  }
  return jobs;
}
std::optional<Job> DownloadCoordinator::get(const std::string &id) const {
  std::lock_guard lock(mutex_);
  auto job = store_.get(id);
  if (job) applyTransientStateLocked(*job);
  return job;
}
void DownloadCoordinator::applyTransientStateLocked(Job &job) const {
  if (job.state == State::Transferring && unsavedProgress_ &&
      unsavedProgress_->id == job.id && unsavedProgress_->attempt == job.attempt) {
    job.downloadedBytes = unsavedProgress_->downloadedBytes;
    job.totalBytes = unsavedProgress_->totalBytes;
  }
  const auto failure = persistenceErrors_.find(job.id);
  if (failure == persistenceErrors_.end()) return;
  if (job.state == State::Transferring) job.state = State::Failed;
  else job.persistenceBlocked = true;
  job.message = failure->second;
  if (job.state == State::Complete) job.libraryError = failure->second;
}
std::string DownloadCoordinator::error() const {
  std::lock_guard lock(mutex_);
  return persistenceErrors_.empty() ? std::string{} : persistenceErrors_.begin()->second;
}
std::filesystem::path DownloadCoordinator::archivePath(const std::string &id) const {
  const auto job = store_.get(id);
  if (!job) throw std::runtime_error("Download is no longer available.");
  return store_.archivePath(id, job->attempt);
}
std::filesystem::path DownloadCoordinator::jobPath(const std::string &id) const { return store_.jobPath(id); }
void DownloadCoordinator::setForeground(bool foreground) {
  {
    std::lock_guard lock(mutex_);
    if (foreground_ == foreground) return;
    foreground_ = foreground;
    if (!foreground && !continued_.contains(activeImport_)) interrupted_ = true;
  }
  changed_.notify_all();
  pumpTransfers();
}
void DownloadCoordinator::enableImports(bool enabled) {
  {
    std::lock_guard lock(mutex_);
    if (importsEnabled_ == enabled) return;
    importsEnabled_ = enabled;
    if (!enabled) interrupted_ = true;
  }
  changed_.notify_all();
}
bool DownloadCoordinator::tryReserveMaintenance() {
  std::lock_guard lock(mutex_);
  if (stopping_ || maintenanceReserved_ || !activeImport_.empty()) return false;
  const auto jobs = store_.jobs();
  if (std::any_of(jobs.begin(), jobs.end(), [](const auto &job) { return job.publicationPrepared; })) return false;
  maintenanceReserved_ = true;
  return true;
}
void DownloadCoordinator::releaseMaintenance() {
  {
    std::lock_guard lock(mutex_);
    maintenanceReserved_ = false;
  }
  changed_.notify_all();
}
bool DownloadCoordinator::setContinuedProcessing(const std::string &id, std::uint64_t attempt, bool permitted) {
  {
    std::lock_guard lock(mutex_);
    const auto job = store_.get(id);
    if (!job || job->attempt != attempt) return false;
    if (permitted) {
      if (terminal(job->state) || job->state == State::NeedsAttention ||
          persistenceErrors_.contains(id)) return false;
      continued_.insert(id);
    } else {
      continued_.erase(id);
      if (!foreground_ && activeImport_ == id) interrupted_ = true;
    }
  }
  changed_.notify_all();
  return true;
}
bool DownloadCoordinator::cancel(const std::string &id) {
  Job cancelled;
  {
    std::lock_guard lock(mutex_);
    auto job = store_.get(id);
    if (!job || job->state == State::Cancelled || job->state == State::Complete || job->publicationPrepared) return false;
    markCancelled(*job);
    job->message = "Download cancelled.";
    try {
      if (!store_.update(*job)) return false;
    } catch (const HistoryFull &) {
      // The state alone is enough to show cancellation and allow removal
      // when a legacy history has no room for the optional message.
      job->message.clear();
      if (!store_.update(*job)) return false;
    }
    persistenceErrors_.erase(id);
    cancelled = *job;
    if (activeImport_ == id) interrupted_ = true;
    continued_.erase(id);
  }
  if (hooks_.cancelTransfer) hooks_.cancelTransfer(cancelled);
  finishActivity(cancelled, false);
  changed_.notify_all();
  pumpTransfers();
  return true;
}
void DownloadCoordinator::interrupt(const std::string &id, std::uint64_t attempt, const std::string &message) {
  std::optional<Job> interrupted;
  {
    std::lock_guard lock(mutex_);
    auto job = store_.get(id);
    if (!job || job->attempt != attempt || terminal(job->state) || persistenceErrors_.contains(id)) return;
    continued_.erase(id);
    explicitlyInterrupted_.insert(id);
    if (activeImport_ == id) interrupted_ = true;
    else job->state = job->state == State::Transferring ? State::Failed : State::NeedsAttention;
    job->message = boundedMessage(message, maxJobMessageBytes);
    try {
      saveCheckpoint(store_, *job);
      interrupted = *job;
    } catch (...) {
      // Expiration still has to stop the native task. An active import saves
      // its final state in importLoop once the worker observes interruption.
      if (activeImport_ != id)
        persistenceErrors_[id] = persistenceMessage(std::current_exception(),
            "Could not save interrupted download state. Free storage and retry.");
      interrupted = *job;
    }
  }
  if (interrupted) {
    if (hooks_.cancelTransfer) hooks_.cancelTransfer(*interrupted);
    finishActivity(*interrupted, false);
  }
  changed_.notify_all();
  pumpTransfers();
}
bool DownloadCoordinator::retry(const std::string &id) {
  {
    std::lock_guard lock(mutex_);
    auto job = store_.get(id);
    if (foreground_ && job && job->state == State::Complete && !job->libraryAcknowledged) {
      // The chart is already installed. Retry only the idempotent library
      // delivery, including when its previous outcome could not be persisted.
      if (job->libraryError.empty()) return persistenceErrors_.erase(id) != 0;
      job->libraryError.clear();
      return saveLibraryStateLocked(*job);
    }
    if (!foreground_ || !job || activeImport_ == id ||
        (!persistenceErrors_.contains(id) && job->state != State::Failed && job->state != State::NeedsAttention)) return false;
    if (job->decision == BmsSearchPendingArtifactDecision::Delete && !job->publicationPrepared &&
        job->result && job->result->pendingArtifact) {
      // A crash may have occurred after unlinking the retained archive. Finish
      // the saved deletion instead of fetching or importing the package again.
      job->state = State::Downloaded;
    } else if (job->publicationPrepared && job->result && job->result->pendingArtifact) {
      job->decision = BmsSearchPendingArtifactDecision::Keep;
      job->state = State::Downloaded;
    } else if (completeFile(store_.archivePath(id, job->attempt))) {
      job->state = State::Downloaded;
      job->downloadedBytes = job->totalBytes = std::filesystem::file_size(store_.archivePath(id, job->attempt));
      job->result.reset();
    } else if (job->state != State::Queued) {
      ++job->attempt;
      job->state = State::Queued;
      job->downloadedBytes = job->totalBytes = 0;
      job->result.reset();
    }
    job->message.clear();
    if (!store_.update(*job)) return false;
    persistenceErrors_.erase(id);
    continued_.erase(id);
    explicitlyInterrupted_.erase(id);
  }
  changed_.notify_all();
  pumpTransfers();
  return true;
}
bool DownloadCoordinator::decide(const std::string &id, BmsSearchPendingArtifactDecision decision) {
  {
    std::lock_guard lock(mutex_);
    auto job = store_.get(id);
    if (!foreground_ || !job || job->state != State::NeedsAttention || job->publicationPrepared ||
        !job->result || !job->result->pendingArtifact) return false;
    job->decision = decision;
    job->state = State::Downloaded;
    if (!store_.update(*job)) return false;
  }
  changed_.notify_all();
  return true;
}
bool DownloadCoordinator::forget(const std::string &id) {
  {
    std::lock_guard lock(mutex_);
    if (activeImport_ == id) return false;
    auto job = store_.get(id);
    if (job && job->state == State::Transferring && persistenceErrors_.contains(id)) {
      markCancelled(*job);
      if (!store_.update(*job)) return false;
      persistenceErrors_.erase(id);
    }
    if (!store_.forget(id)) return false;
  }
  changed_.notify_all();
  pumpTransfers();
  return true;
}
bool DownloadCoordinator::isCurrentTransfer(const std::string &id, std::uint64_t attempt) const {
  std::lock_guard lock(mutex_);
  if (persistenceErrors_.contains(id)) return false;
  const auto job = store_.get(id);
  return job && job->state == State::Transferring && job->attempt == attempt;
}
void DownloadCoordinator::transferProgress(const std::string &id, std::uint64_t attempt,
                                           std::uint64_t bytes, std::uint64_t total) {
  std::optional<Job> progress;
  {
    std::lock_guard lock(mutex_);
    auto job = store_.get(id);
    if (!job || job->state != State::Transferring || job->attempt != attempt || persistenceErrors_.contains(id)) return;
    // Persist coarse snapshots; native UI may publish finer-grained progress.
    applyTransientStateLocked(*job);
    if (bytes < job->downloadedBytes ||
        (bytes - job->downloadedBytes < 1024 * 1024 && total == job->totalBytes && bytes != total)) return;
    job->downloadedBytes = bytes; job->totalBytes = total;
    try {
      store_.update(*job);
      unsavedProgress_.reset();
    } catch (const HistoryFull &) {
      // A legacy manifest can lack counter space. Never cancel an OS transfer
      // over an optional snapshot. acceptFile still saves the actual size.
      unsavedProgress_ = TransferProgress{id, attempt, bytes, total};
    }
    progress = std::move(job);
  }
  if (hooks_.reportProgress) hooks_.reportProgress(*progress);
}
bool DownloadCoordinator::acceptFile(const std::string &id, std::uint64_t attempt,
                                     const std::filesystem::path &completedFile) {
  try {
    std::lock_guard lock(mutex_);
    auto job = store_.get(id);
    if (!job || job->state != State::Transferring || job->attempt != attempt ||
        persistenceErrors_.contains(id) || !completeFile(completedFile)) return false;
    const auto destination = store_.archivePath(id, attempt);
    std::string error;
    if (completedFile != destination) {
      if (!atomic_file::syncFile(completedFile, error) ||
          !atomic_file::renameDurably(completedFile, destination, error) ||
          !atomic_file::syncDirectory(destination.parent_path(), error))
        throw std::runtime_error("Could not retain the downloaded archive: " + error);
    }
    job->downloadedBytes = std::filesystem::file_size(destination);
    job->totalBytes = job->downloadedBytes;
    job->state = State::Downloaded;
    job->message = "Download complete. Ready to import.";
    if (!store_.update(*job)) return false;
  }
  catch (...) {
    std::optional<Job> failed;
    {
      std::lock_guard lock(mutex_);
      const auto job = store_.get(id);
      if (job && job->attempt == attempt && job->state == State::Transferring) {
        persistenceErrors_[id] = persistenceMessage(std::current_exception(),
            "Could not retain download state. Free storage and retry to recover completed files.");
        failed = job;
      }
    }
    if (failed) finishActivity(*failed, false);
    throw;
  }
  changed_.notify_all();
  return true;
}
bool DownloadCoordinator::saveResumeData(const std::string &id, std::uint64_t attempt,
                                         std::span<const std::byte> data) {
  if (data.empty() || data.size() > 4 * 1024 * 1024) return false;
  // Foundation's cancellation callback can outlive Remove. Serialize its
  // identity check and atomic write with forget so it cannot recreate the job.
  std::lock_guard lock(mutex_);
  const auto job = store_.get(id);
  if (!job || job->attempt != attempt || job->state == State::Cancelled || job->state == State::Complete) return false;
  const auto operations = atomic_file::privateFileOperations();
  std::string error;
  return atomic_file::writeWithoutBackup(store_.jobPath(id) / "resume.data", data, error, &operations);
}
void DownloadCoordinator::transferFailed(const std::string &id, std::uint64_t attempt,
                                         const std::string &message, long httpStatus) {
  std::optional<Job> failed;
  {
    std::lock_guard lock(mutex_);
    auto job = store_.get(id);
    if (!job || job->state != State::Transferring || job->attempt != attempt || persistenceErrors_.contains(id)) return;
    const auto failedAttempt = *job;
    job->state = State::Failed;
    job->message = boundedMessage(message, 8192);
    try {
      saveCheckpoint(store_, *job);
      failed = failedAttempt;
    } catch (...) {
      persistenceErrors_[id] = persistenceMessage(std::current_exception(),
          "Could not retain download state. Free storage and retry to recover completed files.");
      failed = failedAttempt;
    }
  }
  if (failed) finishActivity(*failed, false);
  pumpTransfers();
}
std::vector<Job> DownloadCoordinator::readyForLibrary() const {
  auto result = jobs();
  std::erase_if(result, [](const Job &job) {
    return job.state != State::Complete || job.libraryAcknowledged || job.persistenceBlocked ||
        !job.result || job.result->outputPath.empty();
  });
  return result;
}
bool DownloadCoordinator::saveLibraryStateLocked(Job &job) {
  try {
    if (!store_.update(job)) return false;
    persistenceErrors_.erase(job.id);
    return true;
  } catch (...) {
    // Stop polling a finished task every frame. Keep the installed chart
    // protected from retirement and surface a retry in Tasks.
    persistenceErrors_[job.id] = persistenceMessage(std::current_exception(),
        "Could not save library indexing status. Free storage and retry.");
    return false;
  }
}
bool DownloadCoordinator::acknowledgeLibrary(const std::string &id) {
  std::lock_guard lock(mutex_);
  auto job = store_.get(id);
  if (!job || job->state != State::Complete) return false;
  if (job->libraryAcknowledged) return true;
  job->libraryAcknowledged = true;
  job->libraryError.clear();
  return saveLibraryStateLocked(*job);
}
bool DownloadCoordinator::setLibraryError(const std::string &id, const std::string &message) {
  std::lock_guard lock(mutex_);
  auto job = store_.get(id);
  if (!job || job->state != State::Complete || job->libraryAcknowledged) return false;
  job->libraryError = boundedMessage(message, 8192);
  return saveLibraryStateLocked(*job);
}
void DownloadCoordinator::pumpTransfers() {
  std::optional<Job> next;
  {
    std::lock_guard lock(mutex_);
    if (stopping_ || !foreground_ || !hooks_.startTransfer || !activeImport_.empty()) return;
    const auto jobs = store_.jobs();
    if (std::any_of(jobs.begin(), jobs.end(), [](const Job &job) {
          return job.state == State::Transferring || job.state == State::Downloaded || job.state == State::Importing;
        })) return;
    for (auto job : jobs) {
      if (job.state != State::Queued) continue;
      if (persistenceErrors_.contains(job.id)) return;
      job.state = State::Transferring;
      try {
        saveCheckpoint(store_, job);
        next = store_.get(job.id);
      } catch (...) {
        persistenceErrors_[job.id] = persistenceMessage(std::current_exception(),
            "Could not save download state. Free storage and retry.");
      }
      break;
    }
  }
  if (!next) return;
  const auto error = hooks_.startTransfer(*next, store_.archivePath(next->id, next->attempt));
  if (!error.empty()) transferFailed(next->id, next->attempt, error);
  else {
    const auto current = get(next->id);
    if ((!current || current->state == State::Cancelled) && hooks_.cancelTransfer) hooks_.cancelTransfer(*next);
  }
}
std::optional<Job> DownloadCoordinator::importableLocked() const {
  if (!importsEnabled_ || maintenanceReserved_ || !hooks_.importArchive || stopping_) return {};
  const auto jobs = store_.jobs();
  if (!persistenceErrors_.empty() && std::any_of(jobs.begin(), jobs.end(), [&](const auto &job) {
        return job.state != State::Complete && persistenceErrors_.contains(job.id);
      })) return {};
  for (const auto &job : jobs) {
    if (job.state == State::Downloaded && (foreground_ || continued_.contains(job.id))) return job;
  }
  return {};
}
bool DownloadCoordinator::preparePublication(const std::string &id, const BmsSearchPendingArtifact &artifact) {
  std::lock_guard lock(mutex_);
  auto job = store_.get(id);
  if (!job || job->state != State::Importing || interrupted_.load()) return false;
  job->publicationPrepared = true;
  job->result = BmsSearchResult{.pendingArtifact = artifact};
  return store_.update(*job);
}
void DownloadCoordinator::finishActivity(const Job &job, bool success) noexcept {
  try { if (hooks_.finishActivity) hooks_.finishActivity(job, success); } catch (...) {}
}
void DownloadCoordinator::importLoop() {
  for (;;) {
    Job job;
    {
      std::unique_lock lock(mutex_);
      changed_.wait(lock, [this] { return stopping_ || importableLocked().has_value(); });
      if (stopping_) return;
      job = *importableLocked();
      job.state = State::Importing;
      try {
        saveCheckpoint(store_, job);
      } catch (...) {
        persistenceErrors_[job.id] = persistenceMessage(std::current_exception(),
            "Could not save import state. Free storage and retry.");
        continue;
      }
      activeImport_ = job.id;
      interrupted_ = false;
    }
    BmsSearchResult result;
    std::string continuation;
    try {
      if (hooks_.beginImport) hooks_.beginImport(job);
      const BeforePublication prepare = [this, id = job.id](const auto &artifact) { return preparePublication(id, artifact); };
      const auto progress = [this, id = job.id](const BmsSearchDownloadProgress &event) {
        auto current = store_.get(id);
        if (!current) return;
        {
          std::lock_guard lock(mutex_);
          importProgress_[id] = event;
        }
        current->message = event.message;
        current->downloadedBytes = event.downloadedBytes;
        current->totalBytes = event.totalBytes;
        // Import progress is transient; do not fsync once per archive member.
        if (hooks_.reportProgress) hooks_.reportProgress(*current);
      };
      if (!job.confirmationUsed && !job.decision && hooks_.continueTransfer)
        continuation = hooks_.continueTransfer(job, store_.archivePath(job.id, job.attempt));
      if (!continuation.empty() && !allowedRedirect(transferRequest(job).url, continuation))
        throw std::runtime_error("Unsafe download continuation.");
      if (!continuation.empty()) {
        // The coordinator persists a new attempt before asking the OS to fetch
        // it. No importer-owned network work or replay of the original request.
      } else if (job.decision && job.result && job.result->pendingArtifact && hooks_.resolveArtifact)
        result = hooks_.resolveArtifact(job, *job.decision, interrupted_, prepare);
      else result = hooks_.importArchive(job, store_.archivePath(job.id, job.attempt), interrupted_, progress, prepare);
    } catch (const HistoryFull &full) {
      result.status = BmsSearchResult::Status::DownloadFailed;
      result.message = full.what();
    } catch (const std::exception &) {
      result.status = BmsSearchResult::Status::DownloadFailed;
      result.message = "Import could not finish. Retry to recover the downloaded files.";
    }
    result.message = boundedMessage(result.message, maxJobMessageBytes);
    bool success = false;
    {
      std::lock_guard lock(mutex_);
      auto current = store_.get(job.id);
      if (current && current->state == State::Importing) {
        success = !result.outputPath.empty() ||
            (job.decision == BmsSearchPendingArtifactDecision::Delete && !result.pendingArtifact &&
             result.status != BmsSearchResult::Status::DownloadFailed);
        if (!continuation.empty() && !interrupted_) {
          current->transferUrl = continuation;
          current->confirmationUsed = true;
          ++current->attempt;
          current->state = State::Queued;
          current->downloadedBytes = current->totalBytes = 0;
          current->result.reset();
        } else if (success) {
          current->state = State::Complete;
          current->publicationPrepared = false;
          current->result = result;
          current->libraryAcknowledged = result.outputPath.empty();
        } else if (job.decision == BmsSearchPendingArtifactDecision::Delete) {
          current->state = State::NeedsAttention;
          current->result = job.result;
        } else if (current->publicationPrepared) {
          // Keep the prepared artifact so retry can reconcile a file swap.
          current->state = State::NeedsAttention;
        } else if (result.pendingArtifact) {
          current->state = State::NeedsAttention;
          current->result = result;
        } else {
          current->state = interrupted_ && !explicitlyInterrupted_.contains(job.id) ? State::Downloaded : State::NeedsAttention;
          current->result.reset();
        }
        current->message = interrupted_ && !success ? "Import paused. Retry when ready." : result.message;
        if (success || job.decision != BmsSearchPendingArtifactDecision::Delete) current->decision.reset();
        try {
          saveCheckpoint(store_, *current);
        } catch (...) {
          // The persisted Importing/prepare record and retained archive remain
          // the recovery authority; do not falsely report success to the OS.
          success = false;
          persistenceErrors_[job.id] = persistenceMessage(std::current_exception(),
              "Could not save import completion. Free storage and retry to recover.");
        }
      }
      importProgress_.erase(job.id);
      activeImport_.clear();
      continued_.erase(job.id);
    }
    finishActivity(job, success);
    pumpTransfers();
  }
}
} // namespace downloads
