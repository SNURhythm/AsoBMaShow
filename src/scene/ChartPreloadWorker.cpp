#include "ChartPreloadWorker.h"

#include <cstdio>
#include <exception>

ChartPreloadWorker::~ChartPreloadWorker() { stop(); }

void ChartPreloadWorker::configure(Processor processor) {
  processor_ = std::move(processor);
}

bool ChartPreloadWorker::alreadyRequestedLocked(const ChartMetaRecord &record,
                                                std::uint64_t libraryRevision,
                                                bool promote) {
  const auto matches = [&](const ChartMetaRecord &other, std::uint64_t revision) {
    return revision == libraryRevision && other.meta.BmsPath == record.meta.BmsPath &&
           other.meta.SHA256 == record.meta.SHA256;
  };
  if (pending_ && matches(*pending_, pendingRevision_)) {
    if (promote) {
      pendingReadyAt_ = std::chrono::steady_clock::now();
      cv_.notify_one();
    }
    return true;
  }
  return inFlight_ && inFlightCancellation_ &&
         !inFlightCancellation_->load(std::memory_order_acquire) &&
         matches(*inFlight_, inFlightRevision_);
}

bool ChartPreloadWorker::promoteIfRequested(const ChartMetaRecord &record,
                                             std::uint64_t libraryRevision) {
  std::lock_guard lock(mutex_);
  return alreadyRequestedLocked(record, libraryRevision, true);
}

void ChartPreloadWorker::request(const ChartMetaRecord &record,
                                 bool bypassDebounce, std::uint64_t libraryRevision) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (alreadyRequestedLocked(record, libraryRevision, bypassDebounce)) return;
    // A request that supersedes a different in-flight chart must abort that
    // load promptly (it may be a long jukebox chart load that only checks its
    // cancellation flag between phases), so the new selection is served
    // without blocking on the old one.
    if (inFlightCancellation_) {
      inFlightCancellation_->store(true, std::memory_order_release);
    }
    // A request may arrive after cancel() left stop_ set. Re-enable processing
    // on the idle worker; ensureWorker() starts a thread after stop() joined it.
    stop_.store(false, std::memory_order_release);
    pending_ = record;
    pendingRevision_ = libraryRevision;
    pendingReadyAt_ = std::chrono::steady_clock::now() +
                      (bypassDebounce ? std::chrono::milliseconds(0) : debounceDelay_);
  }
  try {
    ensureWorker();
  } catch (...) {
    cancel();
    throw;
  }
  cv_.notify_one();
}

void ChartPreloadWorker::cancel() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stop_.store(true, std::memory_order_release);
    if (inFlightCancellation_) {
      inFlightCancellation_->store(true, std::memory_order_release);
    }
    pending_.reset();
    inFlight_ = nullptr;
    idleNotificationPending_ = true;
  }
  cv_.notify_all();
}

void ChartPreloadWorker::stop() {
  cancel();
  joinIfRunning();
}

bool ChartPreloadWorker::superseded(std::string_view path) const {
  std::unique_lock<std::mutex> lock(mutex_);
  if (stop_.load(std::memory_order_acquire)) {
    return true;
  }
  // A newer request for a different chart supersedes the current one; a
  // re-request for the same chart is not a supersession (request() dedups it).
  return pending_.has_value() &&
         fspath_to_path_t(pending_->meta.BmsPath) !=
             utf8_to_path_t(std::string(path));
}

bool ChartPreloadWorker::isRequesting(std::string_view path) const {
  std::unique_lock<std::mutex> lock(mutex_);
  const auto nativePath = utf8_to_path_t(std::string(path));
  if (pending_ &&
      fspath_to_path_t(pending_->meta.BmsPath) == nativePath) {
    return true;
  }
  return inFlight_ && !inFlightCancellation_->load(std::memory_order_acquire) &&
         fspath_to_path_t(inFlight_->meta.BmsPath) == nativePath;
}

void ChartPreloadWorker::setOnIdle(std::function<void()> onIdle) {
  onIdle_ = std::move(onIdle);
}

void ChartPreloadWorker::ensureWorker() {
  if (thread_.joinable()) {
    return;
  }
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stop_.store(false, std::memory_order_release);
  }
  thread_ = std::jthread(
      [this](std::stop_token stop) { workerLoop(std::move(stop)); });
}

void ChartPreloadWorker::workerLoop(std::stop_token stop) {
  while (true) {
    ChartMetaRecord request;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      while (true) {
        if (idleNotificationPending_) {
          idleNotificationPending_ = false;
          lock.unlock();
          if (onIdle_) onIdle_();
          lock.lock();
          continue;
        }
        if (stop.stop_requested()) {
          return;
        }
        if (stop_.load(std::memory_order_acquire) || !pending_.has_value()) {
          cv_.wait(lock, [&] {
            return stop.stop_requested() ||
                   idleNotificationPending_ ||
                   (!stop_.load(std::memory_order_acquire) && pending_.has_value());
          });
          continue;
        }
        if (std::chrono::steady_clock::now() >= pendingReadyAt_) {
          break;
        }
        // A direct selection can promote this queued chart while we wait.
        // Recheck its deadline after every notification, including replacements.
        const auto deadline = pendingReadyAt_;
        cv_.wait_until(lock, deadline);
      }
      request = std::move(*pending_);
      pending_.reset();
      inFlight_ = &request;
      inFlightRevision_ = pendingRevision_;
      inFlightCancellation_ = std::make_shared<std::atomic_bool>(false);
    }
    std::shared_ptr<std::atomic_bool> cancellation = inFlightCancellation_;
    if (processor_) {
      // A failed preload must retire its in-flight path so a waiting launch
      // can fall back to normal preparation and later requests still run.
      try {
        processor_(request, *cancellation);
      } catch (const std::exception &error) {
        std::fprintf(stderr, "Chart preload failed: %s\n", error.what());
      } catch (...) {
        std::fputs("Chart preload failed.\n", stderr);
      }
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      inFlight_ = nullptr;
      if (inFlightCancellation_ == cancellation) {
        inFlightCancellation_.reset();
      }
    }
    if (onIdle_) {
      onIdle_();
    }
  }
}

void ChartPreloadWorker::joinIfRunning() {
  if (thread_.joinable()) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      thread_.request_stop();
    }
    cv_.notify_all();
    thread_.join();
  }
}
