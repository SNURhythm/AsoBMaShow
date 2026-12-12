#pragma once

#include "ArchiveAssetPipeline.h"

#include <exception>
#include <unordered_set>

namespace audio {

template <
    typename ConcurrentReader = decltype(&archive_file::readArchiveEntriesConcurrently),
    typename StreamingReader = decltype(&archive_file::readArchiveEntriesStreaming)>
bool ConsumeArchiveAssetBatch(
    const std::filesystem::path &archivePath,
    const std::vector<std::filesystem::path> &innerPaths,
    std::size_t workerCount, std::uint64_t maximumBytes,
    archive_file::FileDataCallback consume, std::string *errorMessage,
    std::atomic_bool &isCancelled,
    ConcurrentReader readConcurrently = archive_file::readArchiveEntriesConcurrently,
    StreamingReader readStreaming = archive_file::readArchiveEntriesStreaming,
    std::function<std::size_t(const std::filesystem::path &)> decodePriority = {}) {
  auto checkpoint = [&] { return !isCancelled.load(std::memory_order_relaxed); };
  if (!checkpoint()) {
    return false;
  }
  if (innerPaths.empty()) {
    return true;
  }
  auto reportMemoryLimit = [&] {
    if (errorMessage != nullptr) {
      *errorMessage = "Archive asset exceeds the encoded memory limit.";
    }
  };
  if (maximumBytes == 0) {
    reportMemoryLimit();
    return false;
  }
  // Some archive backends deliver entries from noexcept SDK callbacks or
  // their own worker threads. Propagate failures on the caller after reading.
  std::exception_ptr deliveryFailure;
  if (innerPaths.size() == 1 || workerCount <= 1 || maximumBytes == 1) {
    std::unordered_set<path_t> acceptedPaths;
    bool rejected = false;
    auto continueReading = [&] { return checkpoint() && !rejected; };
    auto onFile = [&](archive_file::FileData &&file) {
      if (!continueReading()) {
        return false;
      }
      try {
        if (acceptedPaths.insert(fspath_to_path_t(file.path)).second &&
            !consume(std::move(file))) {
          rejected = true;
        }
      } catch (...) {
        deliveryFailure = std::current_exception();
        rejected = true;
      }
      return continueReading();
    };
    const bool read = readStreaming(archivePath, innerPaths, onFile,
                                   errorMessage, continueReading);
    if (deliveryFailure) std::rethrow_exception(deliveryFailure);
    return read && continueReading() && acceptedPaths.size() == innerPaths.size();
  }
  const std::size_t extractWorkers = workerCount >= 4 ? 2 : 0;
  // Each stage uses a scheduling budget and admits one oversized asset when idle.
  const auto extractionBytes = maximumBytes / 2;
  const auto pipelineBytes = maximumBytes - extractionBytes;
  ArchiveAssetPipeline pipeline(
      workerCount - std::max<std::size_t>(1, extractWorkers),
      pipelineBytes, isCancelled, std::move(consume), std::move(decodePriority));
  std::unordered_set<path_t> acceptedPaths;
  std::mutex acceptedMutex;
  std::atomic_bool rejected = false;
  auto continueReading = [&] {
    return checkpoint() && !rejected && pipeline.accepting();
  };
  auto onFile = [&](archive_file::FileData &&file) {
    try {
      {
        std::lock_guard<std::mutex> lock(acceptedMutex);
        if (!acceptedPaths.insert(fspath_to_path_t(file.path)).second) {
          return continueReading();
        }
      }
      if (pipeline.push(std::move(file))) return true;
    } catch (...) {
      std::lock_guard lock(acceptedMutex);
      if (!deliveryFailure) deliveryFailure = std::current_exception();
    }
    rejected = true;
    return false;
  };
  bool read = false;
  if (extractWorkers > 1) {
    read = readConcurrently(
        archivePath, innerPaths, onFile, extractWorkers,
        extractionBytes, errorMessage, continueReading,
        archive_file::ConcurrentReadMemoryPolicy::AllowSingleOversizedEntry);
  }
  if ((!read || acceptedPaths.size() != innerPaths.size()) &&
      continueReading() && !rejected) {
    std::vector<std::filesystem::path> missing;
    for (const auto &path : innerPaths) {
      if (!acceptedPaths.contains(fspath_to_path_t(path))) {
        missing.push_back(path);
      }
    }
    read = missing.empty() ||
           readStreaming(archivePath, missing, onFile,
                         errorMessage, continueReading);
  }
  const bool consumed = pipeline.finish();
  if (deliveryFailure) std::rethrow_exception(deliveryFailure);
  if (read && consumed && !rejected && acceptedPaths.size() == innerPaths.size()) {
    if (errorMessage != nullptr) {
      errorMessage->clear();
    }
    return true;
  }
  return false;
}

}
