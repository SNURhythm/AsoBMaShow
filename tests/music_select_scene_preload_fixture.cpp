#include <atomic>
#include <cassert>
#include <memory>
#include <functional>
#include <mutex>
#include <string>
#include <filesystem>
#include <chrono>
#include <stop_token>
#include <thread>
#include "REPOSITORY_ROOT/src/RAII.h"

namespace audio {
PREVIEW_GAIN_TYPES
struct DecodedAssetCache {
  static constexpr std::size_t kUnlimitedRetainedBytes = 0;
  explicit DecodedAssetCache(std::size_t) {}
};
}

struct Chart { struct { std::filesystem::path BmsPath; std::string SHA256; } Meta; };
struct ChartMetaRecord { struct Meta { std::string BmsPath; std::string SHA256; } meta; };
std::string fspath_to_utf8(const std::string &path) { return path; }
std::string fspath_to_utf8(const std::filesystem::path &path) { return path.string(); }
void SDL_Log(const char *, ...) {}
std::string fspath_to_path_t(const std::string &path) { return path; }
namespace play_options {
std::unique_ptr<Chart> parseChart(const ChartMetaRecord::Meta &meta, std::atomic_bool &,
                                const char *) {
  auto chart = std::make_unique<Chart>();
  chart->Meta.BmsPath = meta.BmsPath;
  chart->Meta.SHA256 = std::string(64, 'a');
  return chart;
}
}
struct Worker {
  std::atomic_bool requesting{false};
  std::atomic_int checks{0};
  bool superseded(const std::string &) { return false; }
  std::function<void()> beforeCheck;
  bool isRequesting(const std::string &) {
    ++checks;
    if (beforeCheck) beforeCheck();
    return requesting;
  }
};
namespace audio {
constexpr int kPreviewSampleRate = 44100;
long long FindChartPreviewHighlightMicros(const Chart &) { return 40'000'000; }
struct PagedPreviewSource {
  std::uint64_t first;
  std::shared_ptr<DecodedAssetCache> cache;
  std::shared_ptr<const LivePreviewGains> gains;
  static std::shared_ptr<PagedPreviewSource> Create(
      const Chart &, std::shared_ptr<DecodedAssetCache> cache, std::uint64_t first) {
    return std::make_shared<PagedPreviewSource>(PagedPreviewSource{first, std::move(cache)});
  }
  void SetLiveGains(std::shared_ptr<const LivePreviewGains> value) { gains = std::move(value); }
};
}
struct Player {
  struct Request { std::string deviceId; unsigned sampleRate, bufferFrames; } request;
  std::shared_ptr<audio::PagedPreviewSource> playing;
  bool faded = false, backendReady = true;
  int starts = 0, waits = 0, stops = 0;
  bool Start(std::shared_ptr<audio::PagedPreviewSource> source, std::string &, bool fade) {
    playing = std::move(source); faded = fade; ++starts; return true;
  }
  bool WaitForStart(const std::atomic_bool &cancelled, std::stop_token stop) {
    ++waits;
    return backendReady && !cancelled && !stop.stop_requested();
  }
  void Stop() { playing.reset(); ++stops; }
  void SetMonoAudio(bool) {}
  void SetRequest(Request value) { request = std::move(value); }
};
struct Jukebox {
  struct Result { bool success; };
  bool success = true;
  std::shared_ptr<audio::DecodedAssetCache> cache;
  void setDecodedAssetCache(std::shared_ptr<audio::DecodedAssetCache> value) { cache = std::move(value); }
  Result loadChart(Chart &, bool, std::atomic_bool &) { assert(cache); return {success}; }
};
struct Scene {
  struct Context {
    struct {
      struct State { Player::Request request; };
      State runtimeState() const { return {{"", 44100, 64}}; }
    } applicationAudio;
    Jukebox jukebox;
    struct {
      unsigned revision = 0;
      unsigned GetLibraryRevision() const { return revision; }
    } chartRepository;
    struct Settings {
      struct AudioVideo {
        struct Audio {
          bool monoAudio = false;
          float masterVolume = 0.5f, bgmVolume = 0.4f, keysoundVolume = 0.6f;
          std::string outputDeviceId = "chosen";
          unsigned requestedSampleRate = 48000, requestedBufferFrames = 256;
        } audio;
      } audioVideo;
    } settings;
  } context;
  Player chartPreviewPlayer_;
  const std::shared_ptr<audio::LivePreviewGains> previewGains_ =
      std::make_shared<audio::LivePreviewGains>();
  void publishPreviewGains() PUBLISH_PREVIEW_GAINS
  bool playChartPreview(const std::filesystem::path &path, bool highlight,
                        const std::shared_ptr<std::atomic_bool> &cancelled, std::stop_token stop)
    CHART_PREVIEW_BODY
  Worker worker;
  Worker *preloadWorker_ = &worker;
  std::mutex preloadMutex_;
  std::string preloadedPath_ = "chart.bms";
  std::string preloadedHash_ = std::string(64, 'a');
  unsigned preloadedRevision_ = 0;
  std::unique_ptr<Chart> preloadedChart_;
  std::shared_ptr<audio::DecodedAssetCache> preloadedPreviewCache_;
  void preload() {
    auto callback = PRELOAD_CALLBACK;
    std::atomic_bool cancelled = false;
    callback(ChartMetaRecord{{preloadedPath_, preloadedHash_}}, cancelled);
  }
};
int main() {
  Scene scene;
  scene.context.jukebox.success = false;
  scene.preload();
  assert(!scene.preloadedChart_ && "failed audio staging must not publish a reusable chart");
  scene.context.jukebox.success = true;
  scene.preloadedHash_.assign(64, 'b');
  scene.preload();
  assert(!scene.preloadedChart_ && "unexpected bytes at the same path cannot publish");
  scene.preloadedHash_.assign(64, 'a');
  ++scene.context.chartRepository.revision;
  scene.preload();
  assert(!scene.preloadedChart_ && "stale media revision cannot publish");
  ++scene.preloadedRevision_;
  scene.preload();
  assert(scene.preloadedChart_ && "successful audio staging remains reusable");
  assert(scene.preloadedPreviewCache_ && !scene.context.jukebox.cache &&
         "native PCM stays reusable by preview without leaving a jukebox cache override");
  auto cancel = std::make_shared<std::atomic_bool>(false);
  scene.publishPreviewGains();
  assert(scene.playChartPreview("chart.bms", true, cancel, {}));
  assert(scene.chartPreviewPlayer_.playing->cache == scene.preloadedPreviewCache_ &&
         scene.chartPreviewPlayer_.playing->first == 40 * 44100 && scene.chartPreviewPlayer_.faded);
  const auto gains = scene.chartPreviewPlayer_.playing->gains;
  assert(gains && gains->load().bgm == 0.2f && gains->load().keysound == 0.3f &&
         scene.chartPreviewPlayer_.waits == 1 &&
         scene.chartPreviewPlayer_.request.deviceId.empty() &&
         scene.chartPreviewPlayer_.request.sampleRate == 44100 &&
         scene.chartPreviewPlayer_.request.bufferFrames == 64 &&
         scene.context.settings.audioVideo.audio.outputDeviceId == "chosen");
  scene.context.settings.audioVideo.audio.masterVolume = 0.0f;
  scene.publishPreviewGains();
  assert(gains->load().bgm == 0 && gains->load().keysound == 0 &&
         scene.chartPreviewPlayer_.starts == 1 && "live mute must not restart the source");
  scene.chartPreviewPlayer_.backendReady = false;
  assert(!scene.playChartPreview("chart.bms", false, cancel, {}));
  assert(scene.chartPreviewPlayer_.waits == 2 && scene.chartPreviewPlayer_.stops == 1 &&
         !scene.chartPreviewPlayer_.playing && "failed backend start must stop and allow fallback");
  scene.chartPreviewPlayer_.backendReady = true;
  assert(scene.playChartPreview("chart.bms", false, cancel, {}));
  assert(scene.chartPreviewPlayer_.playing->first == 0 && !scene.chartPreviewPlayer_.faded);
  assert(!scene.playChartPreview("other.bms", true, cancel, {}));
  scene.preloadedChart_.reset();
  scene.worker.beforeCheck = [&] { scene.preload(); };
  assert(scene.playChartPreview("chart.bms", true, cancel, {}) &&
         "a publication racing the status check must play without a default BGM fallback");
  scene.worker.beforeCheck = {};
  scene.preloadedChart_.reset();
  scene.worker.requesting = true;
  const auto starts = scene.chartPreviewPlayer_.starts;
  scene.worker.checks = 0;
  std::thread waiting([&] { assert(!scene.playChartPreview("chart.bms", true, cancel, {})); });
  while (!scene.worker.checks) std::this_thread::yield();
  cancel->store(true);
  waiting.join();
  assert(scene.chartPreviewPlayer_.starts == starts && "cancelled preload wait must never start audio");
}
