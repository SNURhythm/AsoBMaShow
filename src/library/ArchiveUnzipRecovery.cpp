#include "ArchiveUnzipRecovery.h"
#include "../ArchiveFile.h"
#include "../archive/UnzipRecoveryIndex.h"
#include "../ArchiveSourceIdentity.h"

#include <chrono>
#include <fstream>

namespace archive_unzip_recovery {

namespace {

void logPending(const ArchiveUnzipRecoveryRecord &record, const char *reason,
                const std::error_code &error = {}) {
  archive_file::appendDebugLogLine(
      std::string("Unzip recovery pending: ") + reason +
      " archive=" + fspath_to_utf8(record.archivePath) +
      " output=" + fspath_to_utf8(record.outputFolder) +
      (error ? " error=" + error.message() + " (" +
                   error.category().name() + ":" + std::to_string(error.value()) + ")"
             : ""));
}

enum class Cleanup { Complete, Interrupted, Pending };

Cleanup removeIncompleteOutput(const ArchiveUnzipRecoveryRecord &record,
                               const std::stop_token &stop,
                               const ChartScanPauseCallback &checkpoint,
                               std::error_code &error) {
  namespace fs = std::filesystem;
  const auto &root = record.outputFolder;
  const auto marker = root / ".asobmashow_unzip_incomplete";
  const auto verify = [&] {
    if (stop.stop_requested() || (checkpoint && !checkpoint())) return Cleanup::Interrupted;
    if (record.archiveKey.empty() || archive_source_identity::KeyForPath(record.archivePath) != record.archiveKey ||
        !archive_file::unzipFolderHasMatchingIncompleteMarker(root, record.archivePath, record.archiveKey, &error))
      return Cleanup::Pending;
    const auto completePath = root / ".asobmashow_unzip_complete";
    const auto complete = fs::symlink_status(completePath, error);
    if (error && error != std::errc::no_such_file_or_directory) return Cleanup::Pending;
    if (fs::exists(complete)) {
      // A crash may leave just this job's key before the path line is
      // written. Any other completion evidence needs a fresh recovery pass.
      if (!fs::is_regular_file(complete) || fs::file_size(completePath, error) != record.archiveKey.size() || error)
        return Cleanup::Pending;
      std::ifstream torn(completePath, std::ios::binary);
      std::string key(record.archiveKey.size(), '\0');
      if (!torn.read(key.data(), key.size()) || key != record.archiveKey || torn.peek() != EOF)
        return Cleanup::Pending;
    }
    error.clear();
    return Cleanup::Complete;
  };
  // An ownership marker does not cover files a user added later. Validate
  // the whole remaining tree against the borrowed metadata before removing
  // anything. Recheck each entry in the removal pass as well.
  bool interrupted = false;
  const auto proceed = [&] {
    if (stop.stop_requested() || (checkpoint && !checkpoint())) interrupted = true;
    return !interrupted;
  };
  archive_file::UnzipEntryCheck matches;
  const auto belongs = [&](const fs::path &path, const fs::file_status &status) {
    if (path == marker) return true;
    if (path == root / ".asobmashow_unzip_complete") {
      const auto checked = verify();
      interrupted |= checked == Cleanup::Interrupted;
      return checked == Cleanup::Complete;
    }
    if (!matches) matches = archive_file::makeUnzipEntryCheck(record.archivePath, proceed);
    if (!matches) return false;
    const auto relative = path.lexically_relative(root);
    if (fs::is_directory(status)) return matches(relative, std::nullopt);
    if (!fs::is_regular_file(status)) return false;
    const auto size = fs::file_size(path, error);
    return !error && matches(relative, size);
  };
  auto checked = verify();
  if (checked != Cleanup::Complete) return checked;
  std::size_t inspected = 0;
  for (fs::recursive_directory_iterator it(root, error), end; !error && it != end; it.increment(error)) {
    if ((inspected++ % 8) == 0 && !proceed()) return Cleanup::Interrupted;
    const auto status = it->symlink_status(error);
    if (error || !belongs(it->path(), status))
      return interrupted ? Cleanup::Interrupted : Cleanup::Pending;
  }
  if (error) return Cleanup::Pending;
  // Iterate in post-order with one cursor per level. Never follow a link or
  // remove the ownership marker while there are still payloads to clean up.
  struct Level { fs::path directory; fs::directory_iterator cursor; };
  std::vector<Level> stack;
  stack.push_back({root, fs::directory_iterator(root, error)});
  std::size_t visited = 0;
  while (!stack.empty() && !error) {
    if ((visited++ % 8) == 0) {
      const auto state = verify();
      if (state != Cleanup::Complete) return state;
    }
    auto &level = stack.back();
    if (level.cursor == fs::directory_iterator{}) {
      if (stack.size() == 1) break;
      fs::remove(level.directory, error);
      stack.pop_back();
      continue;
    }
    const auto path = level.cursor->path();
    level.cursor.increment(error);
    if (error || path == marker) continue;
    const auto status = fs::symlink_status(path, error);
    if (error || !belongs(path, status))
      return interrupted ? Cleanup::Interrupted : Cleanup::Pending;
    if (fs::is_directory(status)) stack.push_back({path, fs::directory_iterator(path, error)});
    else fs::remove(path, error);
  }
  if (error) return Cleanup::Pending;
  const auto state = verify();
  if (state != Cleanup::Complete) return state;
  for (fs::directory_iterator cursor(root, error), end; !error && cursor != end; cursor.increment(error))
    if (cursor->path() != marker) return Cleanup::Pending;
  if (error || !fs::remove(marker, error) || !fs::remove(root, error)) return Cleanup::Pending;
  return Cleanup::Complete;
}

}

std::timed_mutex &operationMutex() {
  static std::timed_mutex mutex;
  return mutex;
}

std::unique_lock<std::timed_mutex> acquireOperationLock(
    const std::stop_token &stopToken, ChartScanPauseCallback checkpoint) {
  std::unique_lock lock(operationMutex(), std::defer_lock);
  while (!stopToken.stop_requested() && (!checkpoint || checkpoint())) {
    if (lock.try_lock_for(std::chrono::milliseconds(25))) break;
  }
  return lock;
}

bool deleteArchiveRecords(ChartRepository::Session &session,
                          const std::vector<std::filesystem::path> &archives) {
  if (archives.empty()) return true;
  auto batch = session.BeginScanBatch();
  if (!batch) return false;
  for (const auto &archive : archives) {
    if (!batch->DeleteChartsInArchive(archive) ||
        !batch->DeleteSolidArchive(archive) ||
        !batch->DeleteArchiveCache(archive)) return false;
  }
  return session.ClearScanCheckpoint() && batch->Commit();
}

Result recover(ChartRepository::Session &session,
               const std::stop_token &stopToken,
               ChartScanProgressCallback progress,
               ChartScanPauseCallback checkpoint) {
  Result result;
  auto lock = acquireOperationLock(stopToken, checkpoint);
  if (!lock.owns_lock()) return result;
  const auto pending = session.LoadUnzipRecovery();
  if (!pending) {
    archive_file::appendDebugLogLine("Unzip recovery pending: could not load recovery journal");
    return result;
  }
  std::vector<std::filesystem::path> folders, deletedArchives, acknowledged;
  bool accessible = true;
  for (const auto &record : *pending) {
    if (stopToken.stop_requested() || (checkpoint && !checkpoint())) return result;
    std::error_code error;
    if (!std::filesystem::is_directory(record.archivePath.parent_path(), error) || error) {
      logPending(record, "archive parent directory unavailable", error);
      accessible = false;
      continue;
    }
    const auto source = std::filesystem::symlink_status(record.archivePath, error);
    if (error && error != std::errc::no_such_file_or_directory) {
      logPending(record, "could not inspect archive", error);
      accessible = false;
      continue;
    }
    const bool sourceExists = std::filesystem::exists(source);
    const auto deferOrAcknowledge = [&](const char *reason, const std::error_code &failure) {
      if (sourceExists) {
        logPending(record, reason, failure);
        accessible = false;
      } else {
        // The source is confirmed missing on accessible storage. Preserve the
        // output for the ordinary library scan instead of retaining stale work.
        archive_file::appendDebugLogLine(
            "Unzip recovery: source archive is missing; acknowledging journal and preserving output"
            " archive=" + fspath_to_utf8(record.archivePath) +
            " output=" + fspath_to_utf8(record.outputFolder));
        acknowledged.push_back(record.outputFolder);
      }
    };
    error.clear();
    const auto output = std::filesystem::symlink_status(record.outputFolder, error);
    if ((error && error != std::errc::no_such_file_or_directory) ||
        std::filesystem::is_symlink(output)) {
      deferOrAcknowledge("output is inaccessible or a symbolic link", error);
      continue;
    }
    if (!std::filesystem::exists(output)) {
      archive_file::appendDebugLogLine(
          "Unzip recovery: output no longer exists; acknowledging " +
          fspath_to_utf8(record.outputFolder));
      acknowledged.push_back(record.outputFolder);
      continue;
    }
    error.clear();
    const auto markerPath = record.outputFolder / ".asobmashow_unzip_complete";
    const auto markerStatus = std::filesystem::symlink_status(markerPath, error);
    if (error && error != std::errc::no_such_file_or_directory) {
      deferOrAcknowledge("could not inspect completion marker", error);
      continue;
    }
    std::string completionFailure = "completion marker is missing or not a regular file";
    const bool complete = std::filesystem::is_regular_file(markerStatus) &&
        archive_file::unzipFolderHasMatchingCompleteMarker(
            record.outputFolder, record.archivePath, record.archiveKey, &completionFailure);
    if (!complete) {
      error.clear();
      if (sourceExists && archive_file::unzipFolderHasMatchingIncompleteMarker(
              record.outputFolder, record.archivePath, record.archiveKey, &error)) {
        const auto cleaned = removeIncompleteOutput(record, stopToken, checkpoint, error);
        if (cleaned == Cleanup::Interrupted) return result;
        if (cleaned == Cleanup::Complete) {
          acknowledged.push_back(record.outputFolder);
        } else {
          logPending(record, "could not remove owned incomplete output", error);
          accessible = false;
        }
      } else {
        const auto reason = "output is unverified: " + completionFailure;
        deferOrAcknowledge(reason.c_str(), error);
      }
      continue;
    }
    error.clear();
    std::filesystem::remove(record.outputFolder / ".asobmashow_unzip_incomplete", error);
    if (error) {
      deferOrAcknowledge("could not remove incomplete marker", error);
      continue;
    }
    folders.push_back(record.outputFolder);
    acknowledged.push_back(record.outputFolder);
    if (record.deleteOriginal && !sourceExists) deletedArchives.push_back(record.archivePath);
  }
  if (stopToken.stop_requested() || (checkpoint && !checkpoint())) return result;
  const bool cleaned = deleteArchiveRecords(session, deletedArchives);
  if (!cleaned) {
    archive_file::appendDebugLogLine("Unzip recovery pending: could not reconcile deleted archive records");
  }
  result.libraryChanged = cleaned && !deletedArchives.empty();
  bool indexed = true;
  if (!folders.empty()) {
    ChartLibraryScanner scanner;
    const auto scan = scanner.ScanUnzipOutputsWithResult(
        session, folders, &stopToken, progress, checkpoint);
    indexed = scan.completed && scan.committed;
    if (!indexed) {
      archive_file::appendDebugLogLine("Unzip recovery pending: extracted folder scan did not commit");
    }
    result.libraryChanged = result.libraryChanged || scan.changedCount > 0;
  }
  if (!cleaned || !indexed || stopToken.stop_requested() ||
      (checkpoint && !checkpoint())) return result;
  const bool cleared = session.ClearUnzipRecovery(acknowledged);
  if (!cleared) {
    archive_file::appendDebugLogLine("Unzip recovery pending: could not acknowledge recovery journal records");
  }
  result.completed = cleared && accessible;
  return result;
}

}
