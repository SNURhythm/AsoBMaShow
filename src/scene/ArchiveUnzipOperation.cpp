#include "../i18n/Localization.h"
#include "ArchiveUnzipOperation.h"

#include "../ArchiveSourceIdentity.h"
#include "../ChartLibraryScanner.h"
#include "../library/ArchiveUnzipRecovery.h"

#include <algorithm>
#include <exception>
#include <map>
#include <utility>

namespace {

const auto reusedOutputMessage = i18n::message("library.archive.operation.reused_folder");

bool eligible(const ChartMetaRecord &record) {
  return record.solidArchive && !record.unavailable &&
         !record.meta.BmsPath.empty() &&
         !archive_file::isVirtualPath(record.meta.BmsPath);
}

ArchiveUnzipResult extractArchive(
    const ChartMetaRecord &record, const std::stop_token &stopToken,
    archive_file::UnzipProgressCallback progress, bool reuseCompletedFolder,
    archive_file::UnzipPrepareCallback prepare = nullptr,
    archive_file::UnzipBudget *budget = nullptr,
    archive_file::PauseCallback pause = nullptr) {
  ArchiveUnzipResult result;
  result.archivePath = record.meta.BmsPath;
  result.rootPath = result.archivePath.parent_path();
  if (result.rootPath.empty()) result.rootPath = ".";
  try {
    if (!stopToken.stop_requested()) {
      if (!eligible(record)) {
        result.message = i18n::message("library.archive.operation.selected_item_not_solid_archive.message");
        return result;
      }
      std::string error;
      const auto extracted = archive_file::unzipArchiveFully(
          result.archivePath, result.rootPath, &error, &stopToken, progress,
          pause, reuseCompletedFolder, prepare, budget);
      if (extracted) {
        result.outputFolder = extracted->outputFolder;
        result.archiveKey = extracted->archiveKey;
        result.reusedCompletedFolder = extracted->reusedCompletedFolder;
        result.success = true;
      } else {
        result.message = error.empty() ? i18n::message("library.archive.operation.unzip_failed.label") : i18n::message("library.archive.text.with_error", {{"message", i18n::message("library.archive.operation.unzip_failed.label")}, {"error", error}});
      }
    }
  } catch (const std::exception &error) {
    result.message = i18n::message("library.archive.text.with_error", {{"message", i18n::message("library.archive.operation.unzip_failed.label")}, {"error", error.what()}});
  } catch (...) {
    result.message = i18n::message("library.archive.operation.unzip_failed.label");
  }
  if (stopToken.stop_requested()) {
    result.success = false;
    result.cancelled = true;
    result.message = i18n::message("library.archive.operation.unzip_cancelled.label");
  }
  return result;
}

bool archiveIdentityMatches(const ArchiveUnzipResult &result) {
  return !result.archiveKey.empty() &&
         archive_source_identity::KeyForPath(result.archivePath) == result.archiveKey;
}

bool deleteCompletedArchive(const ArchiveUnzipResult &result,
                            const std::stop_token &stopToken,
                            i18n::Text &message) {
  if (result.reusedCompletedFolder) {
    message = reusedOutputMessage;
    return false;
  }
  if (!result.success || result.outputFolder.empty() || result.cancelled ||
      result.archivePath.empty() || stopToken.stop_requested()) {
    message = i18n::message("library.archive.operation.archive_unavailable_deletion.label");
    return false;
  }
  if (!archiveIdentityMatches(result)) {
    message = i18n::message("library.archive.operation.extract.source_changed_error");
    return false;
  }
  if (stopToken.stop_requested()) {
    message = i18n::message("library.archive.operation.unzip_cancelled_original_archive_kept.message");
    return false;
  }
  std::error_code error;
  if (!std::filesystem::remove(result.archivePath, error)) {
    message = i18n::message("library.archive.operation.could_not_delete_archive.label");
    if (error) message = i18n::message("library.archive.text.with_error",
        {{"message", message}, {"error", error.message()}});
    return false;
  }
  message = i18n::message("library.archive.operation.original_archive_deleted.label");
  return true;
}

}

ArchiveUnzipOperation::ArchiveUnzipOperation(ChartRepository &repository)
    : repository_(repository) {}

ArchiveUnzipOperation::~ArchiveUnzipOperation() { cancelAndWait(); }

bool ArchiveUnzipOperation::start(const ChartMetaRecord &record) {
  if (inProgress_ || !eligible(record)) {
    return false;
  }
  cancelAndWait();
  inProgress_ = true;
  try {
    worker_ = std::jthread([this, record](const std::stop_token &stopToken) {
      auto result = Run(record, repository_, stopToken,
                        [this](const archive_file::UnzipProgress &progress) {
        std::lock_guard lock(mutex_);
        pendingProgress_ = progress;
      });
      std::lock_guard lock(mutex_);
      libraryChangedPending_ = libraryChangedPending_ || result.libraryChanged;
      pendingResult_ = std::move(result);
    });
  } catch (...) {
    inProgress_ = false;
    return false;
  }
  return true;
}

bool ArchiveUnzipOperation::inProgress() const { return inProgress_; }

bool ArchiveUnzipOperation::startAll(bool deleteAfterUnzip) {
  if (inProgress_) {
    return false;
  }
  cancelAndWait();
  inProgress_ = true;
  try {
    worker_ = std::jthread([this, deleteAfterUnzip](const std::stop_token &stopToken) {
      auto result = RunAll(repository_, deleteAfterUnzip, stopToken,
                           [this](const archive_file::UnzipProgress &progress) {
        std::lock_guard lock(mutex_);
        pendingProgress_ = progress;
      });
      std::lock_guard lock(mutex_);
      libraryChangedPending_ = libraryChangedPending_ || result.libraryChanged;
      pendingResult_ = std::move(result);
    });
  } catch (...) {
    inProgress_ = false;
    return false;
  }
  return true;
}

bool ArchiveUnzipOperation::takeLibraryChanged() {
  std::lock_guard lock(mutex_);
  return std::exchange(libraryChangedPending_, false);
}

void ArchiveUnzipOperation::requestCancel() {
  if (worker_.joinable()) {
    worker_.request_stop();
  }
}

void ArchiveUnzipOperation::cancelAndWait() {
  requestCancel();
  if (worker_.joinable()) {
    worker_.join();
  }
  std::lock_guard lock(mutex_);
  pendingProgress_.reset();
  pendingResult_.reset();
  pendingDeleteResult_.reset();
  result_.reset();
  inProgress_ = false;
}

std::optional<archive_file::UnzipProgress>
ArchiveUnzipOperation::takeProgress() {
  std::lock_guard lock(mutex_);
  return std::exchange(pendingProgress_, std::nullopt);
}

std::optional<ArchiveUnzipResult> ArchiveUnzipOperation::takeResult() {
  std::optional<ArchiveUnzipResult> result;
  {
    std::lock_guard lock(mutex_);
    result = std::exchange(pendingResult_, std::nullopt);
  }
  if (!result) {
    return std::nullopt;
  }
  if (worker_.joinable()) {
    worker_.join();
  }
  {
    std::lock_guard lock(mutex_);
    pendingProgress_.reset();
  }
  inProgress_ = false;
  result_ = result;
  return result;
}

bool ArchiveUnzipOperation::canDeleteArchive() const {
  if (inProgress_ || !result_ || result_->batch || !result_->success ||
      !result_->scanCommitted || result_->cancelled || result_->reusedCompletedFolder ||
      result_->archivePath.empty()) {
    return false;
  }
  return archiveIdentityMatches(*result_);
}

bool ArchiveUnzipOperation::startDeleteArchive() {
  if (inProgress_ || !result_ || result_->batch || !result_->success ||
      !result_->scanCommitted || result_->cancelled || result_->reusedCompletedFolder ||
      result_->archivePath.empty()) {
    return false;
  }
  inProgress_ = true;
  try {
    worker_ = std::jthread([this, completed = *result_](const std::stop_token &stopToken) {
      ArchiveDeleteResult result;
      try {
        auto operationLock = archive_unzip_recovery::acquireOperationLock(stopToken);
        if (!operationLock.owns_lock() || stopToken.stop_requested()) {
          result.message = i18n::message("library.archive.operation.deletion_cancelled_original_archive_kept.message");
        } else {
          auto session = repository_.OpenSession();
          if (!session || !session->EnsureSchema()) {
            result.message = i18n::message("library.archive.operation.could_not_open_library_original_archive_kept.message");
          } else {
            result.deleted = deleteCompletedArchive(completed, stopToken, result.message);
            if (result.deleted && !session->DeleteArchiveRecords(completed.archivePath)) {
              result.message = i18n::message("library.archive.operation.delete.library_refresh_failed");
            }
          }
        }
        result.canRetry = !result.deleted && !completed.reusedCompletedFolder &&
                          archiveIdentityMatches(completed);
      } catch (...) {
        result.message = result.deleted
            ? i18n::message("library.archive.operation.delete.library_refresh_failed")
            : i18n::message("library.archive.operation.delete.failed_original_kept");
      }
      std::lock_guard lock(mutex_);
      libraryChangedPending_ = libraryChangedPending_ || result.deleted;
      pendingDeleteResult_ = std::move(result);
    });
  } catch (...) {
    inProgress_ = false;
    return false;
  }
  return true;
}

std::optional<ArchiveDeleteResult> ArchiveUnzipOperation::takeDeleteResult() {
  std::optional<ArchiveDeleteResult> result;
  {
    std::lock_guard lock(mutex_);
    result = std::exchange(pendingDeleteResult_, std::nullopt);
  }
  if (!result) {
    return std::nullopt;
  }
  if (worker_.joinable()) {
    worker_.join();
  }
  inProgress_ = false;
  if (result->deleted || !result->canRetry) {
    result_.reset();
  }
  return result;
}

void ArchiveUnzipOperation::keepArchive() { result_.reset(); }

ArchiveUnzipResult ArchiveUnzipOperation::RunAll(
    ChartRepository &repository, bool deleteAfterUnzip,
    const std::stop_token &stopToken,
    archive_file::UnzipProgressCallback progress,
    archive_file::UnzipLimits limits) {
  auto lock = archive_unzip_recovery::acquireOperationLock(stopToken);
  ArchiveUnzipResult result;
  result.batch = true;
  archive_file::UnzipBudget budget{.limits = limits};
  const auto initialRevision = repository.GetLibraryRevision();
  i18n::Text lastError;
  std::vector<std::filesystem::path> completedFolders;
  std::vector<std::filesystem::path> deletedArchives;
  bool queried = false;
  try {
    if (!stopToken.stop_requested()) {
      auto session = repository.OpenSession();
      if (!session || !session->EnsureSchema()) {
        lastError = i18n::message("library.archive.operation.extract.library_open_failed");
      } else {
        ChartMetaQuery query;
        query.solidArchivesOnly = true;
        std::vector<ChartMetaRecord> archives;
        session->QueryChartMeta(query, archives, stopToken);
        queried = true;
        result.archiveCount = archives.size();
        const auto plan = archive_file::unzipExecutionPlan(limits, archives.size());
        budget.concurrentArchives = plan.archiveWorkers;
        std::stop_source workersStop;
        std::mutex resultMutex, progressMutex, journalMutex;
        std::vector<double> fractions(archives.size(), 0.0);
        std::map<std::size_t, std::string> activeArchives;
        std::size_t completedArchives = 0;
        double aggregateFraction = 0.0;
        const auto processArchive = [&](std::size_t archiveIndex) {
          const auto &record = archives[archiveIndex];
          const auto filename = record.meta.BmsPath.filename().string();
          const auto label = filename + " (" + std::to_string(archiveIndex + 1) +
                             "/" + std::to_string(archives.size()) + ") - ";
          const auto publish = [&](const archive_file::UnzipProgress &archiveProgress,
                                   bool finished = false, bool completed = false) {
            if (progress) {
              std::lock_guard progressLock(progressMutex);
              const auto fraction = std::max(fractions[archiveIndex],
                  std::clamp(archiveProgress.fraction, 0.0, 1.0));
              aggregateFraction += fraction - fractions[archiveIndex];
              fractions[archiveIndex] = fraction;
              if (finished) {
                activeArchives.erase(archiveIndex);
                if (completed) ++completedArchives;
              } else {
                activeArchives[archiveIndex] = label + archiveProgress.message;
              }
              archive_file::UnzipProgress snapshot{
                  .fraction = std::min(0.9, 0.9 * aggregateFraction /
                                               static_cast<double>(archives.size())),
                  .current = completedArchives,
                  .total = archives.size(),
                  .message = label + archiveProgress.message,
                  .archiveIndex = archiveIndex + 1,
              };
              for (const auto &[index, message] : activeArchives) {
                snapshot.activeArchives.push_back(message);
              }
              progress(snapshot);
            }
          };
          publish({.fraction = 0.0, .message = "Preparing unzip"});
          const auto archiveResult = extractArchive(record, workersStop.get_token(),
              [&](const archive_file::UnzipProgress &archiveProgress) { publish(archiveProgress); },
              !deleteAfterUnzip,
              [&](const std::filesystem::path &folder, const std::string &key) {
                std::lock_guard journalLock(journalMutex);
                return session->SaveUnzipRecovery({
                    .archivePath = record.meta.BmsPath, .outputFolder = folder,
                    .archiveKey = key, .deleteOriginal = deleteAfterUnzip});
              }, &budget, [&] {
                if (stopToken.stop_requested()) workersStop.request_stop();
                return !workersStop.stop_requested();
              });
          bool completed = false;
          {
            std::lock_guard resultLock(resultMutex);
            result.reusedCompletedFolder = result.reusedCompletedFolder ||
                                           archiveResult.reusedCompletedFolder;
            if (!archiveResult.outputFolder.empty()) {
              completedFolders.push_back(archiveResult.outputFolder);
              ++result.succeededCount;
              ++result.completedCount;
              completed = true;
            }
            if (!archiveResult.cancelled && !stopToken.stop_requested()) {
              if (!archiveResult.success) {
                ++result.completedCount;
                completed = true;
                ++result.failedCount;
                lastError = i18n::message("library.archive.operation.file_error", {{"filename", filename}, {"error", archiveResult.message}});
                if (budget.exhausted) workersStop.request_stop();
              } else if (deleteAfterUnzip && !workersStop.stop_requested()) {
                i18n::Text message;
                if (deleteCompletedArchive(archiveResult, stopToken, message)) {
                  deletedArchives.push_back(archiveResult.archivePath);
                  ++result.deletedCount;
                  result.libraryChanged = true;
                } else if (!workersStop.stop_requested()) {
                  ++result.deletionFailedCount;
                  lastError = i18n::message("library.archive.operation.file_error", {{"filename", filename}, {"error", message}});
                }
              }
            }
          }
          publish({.message = "Archive finished"}, true, completed);
        };
        const auto workerCount = std::min(archives.size(), plan.archiveWorkers);
        std::atomic_size_t nextArchive{workerCount};
        const auto worker = [&](std::size_t archiveIndex) {
          try {
            while (archiveIndex < archives.size() && !stopToken.stop_requested() &&
                   !workersStop.stop_requested() &&
                   !budget.exhausted) {
              processArchive(archiveIndex);
              archiveIndex = nextArchive.fetch_add(1);
            }
          } catch (const std::exception &error) {
            std::lock_guard resultLock(resultMutex);
            lastError = error.what();
            workersStop.request_stop();
          } catch (...) {
            std::lock_guard resultLock(resultMutex);
            lastError = i18n::message("library.archive.operation.unzip_all_failed.label");
            workersStop.request_stop();
          }
        };
        if (workerCount == 1) {
          worker(0);
        } else {
          std::vector<std::jthread> workers;
          workers.reserve(workerCount);
          try {
            for (std::size_t workerIndex = 0; workerIndex < workerCount; ++workerIndex) {
              workers.emplace_back([&, workerIndex] { worker(workerIndex); });
            }
          } catch (...) {
            workersStop.request_stop();
            throw;
          }
          for (auto &thread : workers) thread.join();
        }
      }
    }
  } catch (const std::exception &error) {
    lastError = error.what();
  } catch (...) {
    lastError = i18n::message("library.archive.operation.unzip_all_failed.label");
  }
  const auto extractionLimitError = budget.exhausted ? budget.failureMessage : std::string();
  if (!completedFolders.empty()) {
    try {
      if (progress) {
        progress({.fraction = 0.9, .total = completedFolders.size(),
                  .message = "Indexing extracted folders", .indexing = true});
      }
      auto session = repository.OpenSession();
      if (!session || !session->EnsureSchema()) {
        result.deletionFailedCount += deletedArchives.size();
        lastError = i18n::message("library.archive.operation.index_open_failed");
      } else {
        const bool cleaned = archive_unzip_recovery::deleteArchiveRecords(
            *session, deletedArchives);
        if (!cleaned) {
          result.deletionFailedCount += deletedArchives.size();
          lastError = i18n::message("library.archive.operation.delete_records_failed");
        }
        ChartLibraryScanner scanner;
        const auto scan = scanner.ScanUnzipOutputsWithResult(
            *session, completedFolders, nullptr,
            [&](const ChartScanProgress &scanProgress) {
              if (progress) {
                progress({
                    .fraction = 0.95,
                    .current = static_cast<std::uint64_t>(scanProgress.current),
                    .total = static_cast<std::uint64_t>(scanProgress.total),
                    .message = "Indexing extracted charts",
                    .indexing = true,
                });
              }
            });
        result.scanCommitted = scan.committed;
        result.libraryChanged = result.libraryChanged ||
                                (scan.committed && scan.changedCount > 0);
        if (!scan.completed || !scan.committed) {
          lastError = i18n::message("library.archive.operation.index_retry");
        } else if (cleaned && !session->ClearUnzipRecovery(completedFolders)) {
          lastError = i18n::message("library.archive.operation.recovery_retry");
        }
      }
    } catch (const std::exception &error) {
      lastError = i18n::message("library.archive.operation.index_error", {{"error", error.what()}});
    } catch (...) {
      lastError = i18n::message("library.archive.operation.index_failed");
    }
  }
  if (!extractionLimitError.empty() && lastError.resolve().find(extractionLimitError) == std::string::npos) {
    lastError = i18n::message("library.archive.text.space", {{"message", extractionLimitError}, {"detail", lastError}});
  }
  result.cancelled = stopToken.stop_requested();
  result.libraryChanged = result.libraryChanged ||
                          repository.GetLibraryRevision() != initialRevision;
  result.success = queried && !result.cancelled && lastError.empty() &&
                   result.completedCount == result.archiveCount;
  result.message = i18n::message("library.archive.operation.batch_summary", {
      {"heading", i18n::message(result.cancelled
          ? "library.archive.operation.batch_cancelled_heading"
          : "library.archive.operation.batch_heading")},
      {"succeeded", std::to_string(result.succeededCount)},
      {"total", std::to_string(result.archiveCount)},
      {"failed", std::to_string(result.failedCount)},
      {"disposition", deleteAfterUnzip
          ? i18n::message("library.archive.operation.batch_deleted", {
              {"deleted", std::to_string(result.deletedCount)},
              {"failed", std::to_string(result.deletionFailedCount)}})
          : i18n::message("library.archive.operation.batch_kept")},
      {"indexed", !completedFolders.empty() && result.scanCommitted
          ? i18n::message("library.archive.operation.batch_indexed") : i18n::Text()}});
  if (!lastError.empty()) {
    result.message = i18n::message("library.archive.text.sentences",
        {{"message", result.message}, {"detail", lastError}});
  }
  if (result.reusedCompletedFolder) {
    result.message = i18n::message("library.archive.text.sentences",
        {{"message", result.message}, {"detail", reusedOutputMessage}});
  }
  return result;
}

ArchiveUnzipResult ArchiveUnzipOperation::Run(
    const ChartMetaRecord &record, ChartRepository &repository,
    const std::stop_token &stopToken,
    archive_file::UnzipProgressCallback progress,
    bool reuseCompletedFolder) {
  auto lock = archive_unzip_recovery::acquireOperationLock(stopToken);
  const auto initialRevision = repository.GetLibraryRevision();
  double extractedFraction = 0.0;
  archive_file::UnzipProgressCallback extraction;
  if (progress) extraction = [&](archive_file::UnzipProgress update) {
    extractedFraction = std::max(extractedFraction, std::clamp(update.fraction, 0.0, 1.0) * 0.98);
    update.fraction = extractedFraction;
    progress(update);
  };
  auto result = extractArchive(record, stopToken, std::move(extraction), reuseCompletedFolder,
      [&](const std::filesystem::path &folder, const std::string &key) {
        auto session = repository.OpenSession();
        return session && session->EnsureSchema() && session->SaveUnzipRecovery({
            .archivePath = record.meta.BmsPath, .outputFolder = folder,
            .archiveKey = key, .deleteOriginal = false});
      });
  auto finish = [&]() {
    result.libraryChanged = result.libraryChanged ||
                            repository.GetLibraryRevision() != initialRevision;
    if (result.reusedCompletedFolder) {
      result.message = i18n::message("library.archive.text.space",
          {{"message", result.message}, {"detail", reusedOutputMessage}});
    }
    return result;
  };
  auto cancel = [&]() {
    result.success = false;
    result.cancelled = true;
    result.message = i18n::message("library.archive.operation.unzip_cancelled.label");
    result.chartPath.clear();
  };
  if (!result.success) return finish();
  result.success = false;
  try {
    if (stopToken.stop_requested()) {
      cancel();
      return finish();
    }
    auto session = repository.OpenSession();
    if (!session || !session->EnsureSchema()) {
      result.message = i18n::message("library.archive.operation.unzipped_archive_failed_refresh_library.message");
      return finish();
    }
    if (progress) {
      progress({.fraction = 0.98, .message = "Refreshing library"});
    }
    ChartLibraryScanner scanner;
    const auto scan = scanner.ScanUnzipOutputsWithResult(
        *session, {result.outputFolder}, &stopToken,
        [&](const ChartScanProgress &scanProgress) {
          if (progress) {
            progress({
                .fraction = 0.98,
                .current = static_cast<std::uint64_t>(scanProgress.current),
                .total = static_cast<std::uint64_t>(scanProgress.total),
                .message = scanProgress.stage == ChartScanProgressStage::ParsingCharts
                               ? "Indexing extracted charts"
                               : "Refreshing library",
            });
          }
        });
    result.scanCommitted = scan.committed;
    result.libraryChanged = scan.committed && scan.changedCount > 0;
    if (stopToken.stop_requested()) {
      cancel();
      return finish();
    }
    if (!scan.completed || !scan.committed) {
      result.message = i18n::message("library.archive.operation.unzipped_archive_failed_refresh_library.message");
      return finish();
    }
    ChartMetaQuery query;
    query.recursiveFolder = result.outputFolder;
    query.rawSongData = true;
    query.limit = 1;
    std::vector<ChartMetaRecord> charts;
    session->QueryChartMeta(query, charts, stopToken);
    if (stopToken.stop_requested()) {
      cancel();
      return finish();
    }
    if (!session->ClearUnzipRecovery({&result.outputFolder, 1})) {
      result.message = i18n::message("library.archive.operation.single_recovery_retry");
      return finish();
    }
    if (!charts.empty()) {
      const auto &candidate = charts.front().meta.BmsPath;
      if (archive_file::exists(candidate)) result.chartPath = candidate;
    }
    result.success = true;
    result.message = scan.changedCount > 0
                         ? i18n::message("library.archive.operation.unzipped_archive_library_refreshed.message")
                         : i18n::message("library.archive.operation.unzipped_archive_library_already_current.message");
  } catch (const std::exception &error) {
    result.message = i18n::message("library.archive.text.with_error", {{"message", i18n::message("library.archive.operation.unzip_failed.label")}, {"error", error.what()}});
  } catch (...) {
    result.message = i18n::message("library.archive.operation.unzip_failed.label");
  }
  if (stopToken.stop_requested()) {
    cancel();
  }
  if (progress && result.success) progress({.fraction = 1.0, .message = "Archive finished"});
  return finish();
}
