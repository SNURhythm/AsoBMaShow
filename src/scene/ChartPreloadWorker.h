#pragma once

#include "../repositories/ChartRepository.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string_view>
#include <thread>
#include <utility>

// Single-worker, latest-wins background loader for a chart's parse + jukebox
// work. MusicSelect uses it to preload the selected chart so Start is
// near-instant; MainMenu uses it for the debounced preview load. A new
// request supersedes any in-flight or queued work without blocking the caller
// (the worker abandons superseded work at its next checkpoint), so scrolling
// or changing selection never stalls on a heavy load.
//
// Requests are debounced: the worker waits for the selection to settle before
// starting, so rapid scrolling coalesces into a single load instead of
// starting-and-abandoning work for every intermediate bar. The scene supplies
// a Processor that performs parse + jukebox + publish and calls superseded()
// between phases. request() is latest-wins and dedups a re-request for the
// same path, hash and library revision. cancel() stops cooperatively without joining; stop() joins (for
// teardown and before launching gameplay). onIdle fires on the worker thread
// after each processed request finishes, whether published or abandoned, and
// after cancellation, including cancellation while idle.
class ChartPreloadWorker {
public:
  using Processor = std::function<void(const ChartMetaRecord &,
                                       std::atomic_bool &cancelled)>;

  explicit ChartPreloadWorker(
      std::chrono::milliseconds debounceDelay = std::chrono::milliseconds(100))
      : debounceDelay_(debounceDelay) {}
  ChartPreloadWorker(const ChartPreloadWorker &) = delete;
  ChartPreloadWorker &operator=(const ChartPreloadWorker &) = delete;
  ~ChartPreloadWorker();

  void configure(Processor processor);

  // Requests a load of the given chart (latest-wins, non-blocking). Direct
  // selection bypasses the debounce, including a previously queued request.
  // An identical in-flight request is always a no-op.
  void request(const ChartMetaRecord &record, bool bypassDebounce = false,
               std::uint64_t libraryRevision = 0);

  // Start can promote an existing request without accidentally scheduling a
  // duplicate if the worker has already finished publishing it.
  [[nodiscard]] bool promoteIfRequested(const ChartMetaRecord &record,
                                        std::uint64_t libraryRevision);

  // Cancels any debounced pending request and cooperatively stops the worker
  // without joining. The worker abandons the current request at its next
  // checkpoint and returns to idle.
  void cancel();

  // Cancels and joins the worker thread (blocking). Safe to call multiple
  // times; a later request() respawns the worker.
  void stop();

  // Returns true when the worker should abandon work for the given path:
  // a stop was requested or a different request has been queued since.
  // The path is UTF-8, matching fspath_to_utf8 at scene call sites.
  [[nodiscard]] bool superseded(std::string_view path) const;

  // Returns true when a request for this path is queued or currently being
  // processed. A caller can use this to wait for a preload to finish instead
  // of re-doing the work itself. The path is UTF-8.
  [[nodiscard]] bool isRequesting(std::string_view path) const;

  void setOnIdle(std::function<void()> onIdle);

private:
  bool alreadyRequestedLocked(const ChartMetaRecord &record,
                              std::uint64_t libraryRevision, bool promote);
  void ensureWorker();
  void workerLoop(std::stop_token stop);
  void joinIfRunning();

  Processor processor_;
  std::function<void()> onIdle_;
  std::chrono::milliseconds debounceDelay_;
  std::jthread thread_;
  std::atomic_bool stop_{false};
  // The cancellation flag for the in-flight processor() call, so cancel() and a
  // superseding request() can abort a long, non-cooperative load (e.g. a
  // jukebox chart load) instead of blocking until it completes.
  std::shared_ptr<std::atomic_bool> inFlightCancellation_;
  mutable std::mutex mutex_;
  std::condition_variable cv_;
  std::optional<ChartMetaRecord> pending_;
  bool idleNotificationPending_ = false;
  std::uint64_t pendingRevision_ = 0;
  // Points at workerLoop's immutable request until it retires under mutex_.
  const ChartMetaRecord *inFlight_ = nullptr;
  std::uint64_t inFlightRevision_ = 0;
  std::chrono::steady_clock::time_point pendingReadyAt_{};
};
