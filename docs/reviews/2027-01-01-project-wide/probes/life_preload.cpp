#include "scene/ChartPreloadWorker.h"

#include <chrono>
#include <cstdio>
#include <semaphore>
#include <optional>
#include <string>
#include <vector>

int main() {
  using namespace std::chrono_literals;
  {
    ChartMetaRecord item;
    item.meta.BmsPath = "ready.bms";
    std::binary_semaphore entered(0), publish(0);
    std::counting_semaphore<> retired(0);
    std::atomic_bool cacheReady{false};
    ChartPreloadWorker worker;
    worker.setOnIdle([&] { retired.release(); });
    worker.configure([&](const ChartMetaRecord &, std::atomic_bool &) {
      entered.release();
      publish.acquire();
      cacheReady = true;
    });
    worker.request(item, true);
    if (!entered.try_acquire_for(5s)) {
      publish.release();
      return 6;
    }
    const bool firstCacheCheck = cacheReady;
    publish.release();
    if (!retired.try_acquire_for(5s)) return 7;
    const bool stillLoading = worker.isRequesting("ready.bms");
    std::printf("firstCacheCheck=%d stillLoading=%d finalCacheCheck=%d\n",
                firstCacheCheck, stillLoading, cacheReady.load());
    worker.stop();
  }
  {
    // Mirror the const move-out and copy-back in tryCompletePendingPreloadLaunch.
    std::optional<ChartMetaRecord> slot{std::in_place};
    slot->meta.SHA256 = std::string(64, 'c');
    int distinctHashes = 0;
    for (int frame = 0; frame < 120; ++frame) {
      const ChartMetaRecord pending = std::move(*slot);
      slot.reset();
      slot = pending;
      distinctHashes += slot->meta.SHA256.data() != pending.meta.SHA256.data();
    }
    std::printf("recordBytes=%zu independentHashCopies=%d\n", sizeof(ChartMetaRecord), distinctHashes);
  }
  for (bool samePath : {false, true}) {
    for (bool active : {false, true}) {
      ChartMetaRecord a;
      a.meta.BmsPath = "same.bms";
      a.meta.SHA256 = std::string(64, 'a');
      auto b = a;
      if (!samePath) b.meta.BmsPath = "other.bms";
      b.meta.SHA256 = std::string(64, 'b');
      std::binary_semaphore entered(0), next(0);
      std::counting_semaphore<> finished(0);
      std::vector<char> delivered;
      ChartPreloadWorker worker(5s);
      worker.configure([&](const ChartMetaRecord &r, std::atomic_bool &cancelled) {
        if (active && r.meta.SHA256 == a.meta.SHA256) {
          entered.release();
          next.acquire();
        }
        if (!cancelled) delivered.push_back(r.meta.SHA256.front());
        finished.release();
      });
      worker.request(a, active);
      if (active && !entered.try_acquire_for(5s)) {
        next.release();
        return 1;
      }
      worker.request(b, true);
      if (active) next.release();
      if (!finished.try_acquire_for(5s)) return 2;
      if (active && !samePath && !finished.try_acquire_for(5s)) return 3;
      worker.stop();
      std::printf("samePath=%d active=%d delivered=%s\n", samePath, active,
                  std::string(delivered.begin(), delivered.end()).c_str());
    }
  }
  for (bool promote : {false, true}) {
    ChartMetaRecord item;
    item.meta.BmsPath = "launch.bms";
    std::binary_semaphore entered(0);
    ChartPreloadWorker worker;
    worker.configure([&](const ChartMetaRecord &, std::atomic_bool &) {
      entered.release();
    });
    const auto start = std::chrono::steady_clock::now();
    worker.request(item);
    if (!worker.isRequesting("launch.bms")) return 4;
    if (promote) worker.request(item, true);
    if (!entered.try_acquire_for(5s)) return 5;
    const double elapsed = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - start).count();
    std::printf("promote=%d elapsed=%.3f ms\n", promote, elapsed);
  }
}
