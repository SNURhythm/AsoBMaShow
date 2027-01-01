#pragma once

#include "ChartPreloadWorker.h"
#include "../ui/PresentationSchedule.h"

#include <cstdint>
#include <memory>
#include <mutex>

// The worker owns only a private visual stage. A request, close or reopening
// of the same chart invalidates both running work and unpublished completions.
template <typename Stage>
class MusicVideoPreparation {
public:
  MusicVideoPreparation() {
    worker.configure([this](const ChartMetaRecord &, std::atomic_bool &cancelled) {
      std::unique_ptr<Stage> stage;
      std::uint64_t revision;
      {
        std::lock_guard lock(mutex);
        if (cancelled || !pending) return;
        stage = std::move(pending);
        revision = generation;
      }
      try {
        stage->prepare(cancelled);
      } catch (...) {
        // The stage defaults to unsuccessful. Keep the cover fallback available.
      }
      {
        std::lock_guard lock(mutex);
        if (cancelled || generation != revision) return;
        completed = std::move(stage);
      }
      ui::notifyCompletion();
    });
  }

  ~MusicVideoPreparation() { worker.stop(); }

  void request(const ChartMetaRecord &chart, std::unique_ptr<Stage> stage) {
    cancel();
    std::uint64_t revision;
    {
      std::lock_guard lock(mutex);
      revision = generation;
      pending = std::move(stage);
    }
    try {
      worker.request(chart, true, revision);
    } catch (...) {
      cancel();
      throw;
    }
  }

  void cancel() {
    worker.cancel();
    std::unique_ptr<Stage> queued, ready;
    {
      std::lock_guard lock(mutex);
      ++generation;
      queued = std::move(pending);
      ready = std::move(completed);
    }
  }

  std::unique_ptr<Stage> take() {
    std::lock_guard lock(mutex);
    return std::move(completed);
  }

private:
  std::mutex mutex;
  std::uint64_t generation = 0;
  std::unique_ptr<Stage> pending, completed;
  ChartPreloadWorker worker;
};
