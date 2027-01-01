#include "audio/AudioWrapper.h"
#include "audio/AudioPreparationBudget.h"
#include "audio/ApplicationAudio.h"
#include "audio/MusicSelectPreviewFilePlayer.h"
#include "audio/Jukebox.h"
#include "audio/JukeboxLifecycle.h"
#include "audio/JukeboxSoundResources.h"
#include "audio/decoder.h"
#include "audio/DecodedAssetCache.h"
#include "skin/beatoraja/LuaSkinApplicationAudioBackend.h"

#include <atomic>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <future>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <numbers>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <unordered_map>
#include <vector>

namespace resampling_test {
thread_local std::size_t previewOutputLimit = 0;

struct AllocationGate {
  std::mutex mutex;
  std::condition_variable condition;
  std::size_t bytes = 44100 * sizeof(short);
  bool entered = false;
  bool released = false;

  bool waitUntilEntered() {
    std::unique_lock lock(mutex);
    return condition.wait_for(lock, std::chrono::seconds(2),
                              [this] { return entered; });
  }

  void release() {
    std::lock_guard lock(mutex);
    released = true;
    condition.notify_all();
  }
};

thread_local AllocationGate *allocationGate = nullptr;
thread_local bool decodeMemoryFixture = false;
thread_local std::size_t failAllocationBytes = 0;
thread_local std::size_t countedAllocationBytes = 0;
thread_local std::size_t matchingAllocations = 0;
thread_local const void *watchedEncodedAllocation = nullptr;
thread_local bool encodedAllocationFreed = false;
thread_local bool countRenderAllocations = false;
thread_local std::size_t renderAllocations = 0;

}

void *operator new(std::size_t bytes) {
  if (bytes == resampling_test::countedAllocationBytes) ++resampling_test::matchingAllocations;
  if (resampling_test::countRenderAllocations) ++resampling_test::renderAllocations;
  if (resampling_test::failAllocationBytes != 0 &&
      bytes == resampling_test::failAllocationBytes) {
    resampling_test::failAllocationBytes = 0;
    throw std::bad_alloc();
  }
  if (auto *gate = resampling_test::allocationGate;
      gate != nullptr && bytes == gate->bytes) {
    resampling_test::allocationGate = nullptr;
    std::unique_lock lock(gate->mutex);
    gate->entered = true;
    gate->condition.notify_all();
    gate->condition.wait(lock, [gate] { return gate->released; });
  }
  if (void *memory = std::malloc(bytes == 0 ? 1 : bytes)) {
    return memory;
  }
  throw std::bad_alloc();
}

void operator delete(void *memory) noexcept {
  if (memory == resampling_test::watchedEncodedAllocation)
    resampling_test::encodedAllocationFreed = true;
  std::free(memory);
}
void operator delete(void *memory, std::size_t) noexcept { ::operator delete(memory); }

// These lifecycle tests replace decoder I/O; cache decoding is exercised by
// decoded_asset_cache_tests with real files and archive entries.
bool audio::DecodedAssetCache::Contains(const std::filesystem::path &) const {
  return false;
}
std::shared_ptr<const audio::DecodedAssetCache::DecodedSound> audio::DecodedAssetCache::Load(
    const std::filesystem::path &, const std::atomic_bool &, std::stop_token,
    std::string *, FailureKind *, bool) {
  return {};
}
std::shared_ptr<const audio::DecodedAssetCache::DecodedSound> audio::DecodedAssetCache::LoadBytes(
    const std::filesystem::path &, const std::vector<unsigned char> &,
    const std::atomic_bool &, std::stop_token, std::string *, FailureKind *, bool) {
  return {};
}

std::shared_ptr<const audio::DecodedAssetCache::DecodedSound> audio::DecodedAssetCache::LoadArchiveBytes(
    const ArchiveBatch &, const std::filesystem::path &, const std::vector<unsigned char> &,
    const std::atomic_bool &, std::stop_token, std::string *, FailureKind *, bool) {
  return {};
}

void audio::DecodedAssetCache::ReleaseNativePcm(const std::filesystem::path &,
    const std::shared_ptr<const DecodedSound> &) {}

bool decodeAudioToPCM(const path_t &, std::vector<short> &, SF_INFO &,
                      std::atomic<bool> &) {
  return false;
}

bool decodeAudioToPCMBounded(const path_t &, std::vector<short> &, SF_INFO &,
                             std::atomic<bool> &, AudioDecodeLimits,
                             std::stop_token) {
  return false;
}

bool decodeAudioBytesToPCM(const path_t &, const std::vector<unsigned char> &,
                           std::vector<short> &pcm, SF_INFO &info,
                           std::atomic<bool> &) {
  if (resampling_test::decodeMemoryFixture) {
    pcm.assign(22050, 6000);
    info.channels = 1;
    info.samplerate = 22050;
    info.frames = 22050;
    return true;
  }
  return false;
}

bool decodeAudioBytesToPCMBounded(const path_t &,
                                  const std::vector<unsigned char> &,
                                  std::vector<short> &, SF_INFO &,
                                  std::atomic<bool> &, std::size_t) {
  return false;
}

bool decodeSkinSoundBundleAware(const path_t &path, std::vector<short> &pcm, SF_INFO &info,
                                std::atomic<bool> &cancelled, AudioDecodeLimits limits,
                                std::stop_token) {
  if (path == PATH("empty-preview.wav") || path == PATH("silent-preview.wav")) {
    resampling_test::previewOutputLimit = limits.maximumOutputSamples;
    pcm.assign(path == PATH("empty-preview.wav") ? 0 : 64, 0);
    info.channels = 1;
    info.samplerate = 44100;
    info.frames = pcm.size();
    return true;
  }
  return decodeAudioBytesToPCM(path, {}, pcm, info, cancelled);
}

namespace {

using namespace std::chrono_literals;

void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

struct BackendControl {
  std::mutex mutex;
  std::condition_variable condition;
  audio::playback::BackendRunState state =
      audio::playback::BackendRunState::Stopped;
  bool blockStop = false;
  bool stopEntered = false;
  bool releaseStop = false;
  bool blockStart = false;
  bool startEntered = false;
  bool releaseStart = false;
  bool blockObserve = false;
  bool observeEntered = false;
  bool releaseObserve = false;
  bool failStop = false;
  int failStopCall = -1;
  int failObserveCall = -1;
  bool failStart = false;
  bool destroyed = false;
  std::atomic<int> observeCalls{0};
  std::atomic<int> stopCalls{0};
  std::atomic<int> startCalls{0};
};

class GatedBackend final : public audio::playback::IBackendLifecycle {
public:
  explicit GatedBackend(std::shared_ptr<BackendControl> control)
      : control(std::move(control)) {}

  ~GatedBackend() override {
    {
      std::lock_guard lock(control->mutex);
      control->destroyed = true;
    }
    control->condition.notify_all();
  }

  audio::playback::BackendStateObservation observeState() const override {
    const int observeCall =
        control->observeCalls.fetch_add(1, std::memory_order_relaxed) + 1;
    std::unique_lock lock(control->mutex);
    control->observeEntered = true;
    control->condition.notify_all();
    control->condition.wait(lock, [this] {
      return !control->blockObserve || control->releaseObserve;
    });
    if (control->failObserveCall == observeCall) {
      return {.state = audio::playback::BackendRunState::Unknown,
              .diagnostic = "gated observation failure"};
    }
    return {.state = control->state};
  }

  int outputSampleRate() const override { return 44100; }

  audio::playback::BackendOperationResult stopAndDrain() override {
    const int stopCall =
        control->stopCalls.fetch_add(1, std::memory_order_relaxed) + 1;
    std::unique_lock lock(control->mutex);
    control->stopEntered = true;
    control->condition.notify_all();
    control->condition.wait(
        lock, [this] { return !control->blockStop || control->releaseStop; });
    if (control->failStop || control->failStopCall == stopCall) {
      return {.success = false, .diagnostic = "gated stop failure"};
    }
    control->state = audio::playback::BackendRunState::Stopped;
    return {.success = true};
  }

  audio::playback::BackendOperationResult start() override {
    control->startCalls.fetch_add(1, std::memory_order_relaxed);
    std::unique_lock lock(control->mutex);
    control->startEntered = true;
    control->condition.notify_all();
    control->condition.wait(
        lock, [this] { return !control->blockStart || control->releaseStart; });
    if (control->failStart) {
      return {.success = false, .diagnostic = "gated start failure"};
    }
    control->state = audio::playback::BackendRunState::Running;
    return {.success = true};
  }

private:
  std::shared_ptr<BackendControl> control;
};

struct FactoryControl {
  audio::Capabilities capabilities{
      .canSelectOutputDevice = true,
      .canSelectSampleRate = true,
      .canSelectBufferFrames = true,
      .outputDevices = {{.id = "default",
                         .name = "Default",
                         .isDefault = true,
                         .sampleRates = {44100, 48000},
                         .bufferFrames = {0, 128}},
                        {.id = "usb",
                         .name = "USB",
                         .sampleRates = {48000},
                         .bufferFrames = {0, 64}}},
  };
  std::vector<audio::StreamRequest> opens;
  std::vector<std::string> events;
  std::deque<bool> openResults{true};
  std::deque<bool> startResults{true};
  std::deque<bool> stopResults{true};
  bool rejectConcurrentStreams = false;
  int liveStreams = 0;
  unsigned stalledOutputChecks = 0;
  std::atomic<int> observeCalls{0};
  std::optional<audio::playback::BackendRunState> authoritativeState;
  std::optional<std::uint32_t> authoritativeSampleRate;
  audio::RenderTimingCallback timingCallback = nullptr;
  void *timingUserData = nullptr;
  audio::RenderCallback renderCallback = nullptr;
  void *renderUserData = nullptr;
  std::function<void()> renderDuringStart;
};

class FakeConfigurableStream final : public audio::IBackend {
public:
  FakeConfigurableStream(std::shared_ptr<FactoryControl> control,
                         audio::StreamRequest request)
      : control_(std::move(control)) {
    ++control_->liveStreams;
    state_.request = std::move(request);
    state_.effectiveSampleRate =
        state_.request.sampleRate == 0 ? 44100 : state_.request.sampleRate;
    state_.effectiveBufferFrames = state_.request.bufferFrames;
  }

  ~FakeConfigurableStream() override { --control_->liveStreams; }
  void recoverStalledOutput() override { ++control_->stalledOutputChecks; }

  void setRenderTimingCallback(audio::RenderTimingCallback callback,
                               void *userData) override {
    control_->timingCallback = callback;
    control_->timingUserData = userData;
  }

  bool start(std::string &errorMessage) override {
    control_->events.push_back("start:" + state_.request.deviceId);
    if (!pop(control_->startResults, true)) {
      errorMessage = "fake configurable start failed";
      return false;
    }
    started_ = true;
    if (control_->renderDuringStart) control_->renderDuringStart();
    if (control_->authoritativeState.has_value()) {
      control_->authoritativeState = audio::playback::BackendRunState::Running;
    }
    return true;
  }

  bool stop(std::string &) override {
    control_->events.push_back("stop:" + state_.request.deviceId);
    if (!pop(control_->stopResults, true)) {
      return false;
    }
    started_ = false;
    if (control_->authoritativeState.has_value()) {
      control_->authoritativeState = audio::playback::BackendRunState::Stopped;
    }
    return true;
  }

  [[nodiscard]] bool isStarted() const override { return started_; }
  [[nodiscard]] audio::playback::BackendStateObservation
  observeState() const override {
    ++control_->observeCalls;
    return {.state = control_->authoritativeState.value_or(
                started_ ? audio::playback::BackendRunState::Running
                         : audio::playback::BackendRunState::Stopped)};
  }
  [[nodiscard]] audio::RuntimeState runtimeState() const override {
    auto state = state_;
    state.effectiveSampleRate =
        control_->authoritativeSampleRate.value_or(state.effectiveSampleRate);
    return state;
  }

private:
  static bool pop(std::deque<bool> &values, bool fallback) {
    if (values.empty()) {
      return fallback;
    }
    const bool value = values.front();
    values.pop_front();
    return value;
  }

  std::shared_ptr<FactoryControl> control_;
  audio::RuntimeState state_;
  bool started_ = false;
};

class FakeConfigurableFactory final : public audio::IBackendFactory {
public:
  explicit FakeConfigurableFactory(std::shared_ptr<FactoryControl> control)
      : control_(std::move(control)) {}

  [[nodiscard]] audio::Capabilities capabilities() const override {
    return control_->capabilities;
  }

  std::unique_ptr<audio::IBackend> open(const audio::StreamRequest &request,
                                        audio::RenderCallback renderCallback,
                                        void *renderUserData,
                                        std::string &errorMessage) override {
    control_->renderCallback = renderCallback;
    control_->renderUserData = renderUserData;
    control_->opens.push_back(request);
    if (control_->rejectConcurrentStreams && control_->liveStreams != 0) {
      errorMessage = "fake factory permits only one live stream";
      return nullptr;
    }
    if (!pop(control_->openResults, true)) {
      errorMessage = "fake configurable open failed";
      return nullptr;
    }
    return std::make_unique<FakeConfigurableStream>(control_, request);
  }

private:
  static bool pop(std::deque<bool> &values, bool fallback) {
    if (values.empty()) {
      return fallback;
    }
    const bool value = values.front();
    values.pop_front();
    return value;
  }

  std::shared_ptr<FactoryControl> control_;
};

struct WrapperFixture {
  Stopwatch stopwatch;
  std::shared_ptr<BackendControl> control = std::make_shared<BackendControl>();
  std::unique_ptr<AudioWrapper> wrapper;

  WrapperFixture()
      : wrapper(std::make_unique<AudioWrapper>(
            &stopwatch, std::make_unique<GatedBackend>(control))) {
    require(control->state == audio::playback::BackendRunState::Running,
            "the injected backend is started by the production wrapper");
    control->startCalls.store(0, std::memory_order_relaxed);
    control->observeCalls.store(0, std::memory_order_relaxed);
    control->startEntered = false;
  }

  void load(const path_t &path) {
    require(wrapper->loadGeneratedSound(path, {100, 200, 300, 400}, 1, 44100),
            "generated test PCM is retained by AudioWrapper");
  }

  void waitForStopEntry() {
    std::unique_lock lock(control->mutex);
    const bool entered = control->condition.wait_for(
        lock, 2s, [this] { return control->stopEntered; });
    if (!entered) {
      control->releaseStop = true;
      lock.unlock();
      control->condition.notify_all();
    }
    require(entered,
            "the gated backend receives the stop request");
  }

  void waitForStartEntry() {
    std::unique_lock lock(control->mutex);
    require(control->condition.wait_for(
                lock, 2s, [this] { return control->startEntered; }),
            "the gated backend receives the start request");
  }

  void releaseStop() {
    {
      std::lock_guard lock(control->mutex);
      control->releaseStop = true;
    }
    control->condition.notify_all();
  }

  void releaseStart() {
    {
      std::lock_guard lock(control->mutex);
      control->releaseStart = true;
    }
    control->condition.notify_all();
  }
};

void testUnloadOneSerializesDrainClearAndEraseAgainstPlay() {
  WrapperFixture fixture;
  const path_t soundPath = PATH("atomic-unload-one");
  const path_t retainedPath = PATH("atomic-unload-one-retained");
  fixture.load(soundPath);
  fixture.load(retainedPath);
  {
    std::lock_guard lock(fixture.control->mutex);
    fixture.control->blockStop = true;
  }

  auto unload = std::async(std::launch::async, [&] {
    return fixture.wrapper->unloadSound(soundPath);
  });
  fixture.waitForStopEntry();

  std::promise<void> playAtCallBoundary;
  auto play = std::async(std::launch::async, [&] {
    playAtCallBoundary.set_value();
    return fixture.wrapper->playSound(soundPath, audio::Bus::Bgm);
  });
  playAtCallBoundary.get_future().wait();
  require(play.wait_for(50ms) == std::future_status::timeout,
          "play is held behind the in-flight unload transaction");

  fixture.releaseStop();
  require(unload.wait_for(2s) == std::future_status::ready,
          "unload-one completes without a lock-order deadlock");
  require(play.wait_for(2s) == std::future_status::ready,
          "the blocked producer resumes after deletion");
  require(unload.get().success,
          "a confirmed stop permits the single sound to be erased");
  require(!play.get(),
          "a concurrent producer cannot republish the erased SoundData");
  require(!fixture.wrapper->getSoundDurationMicros(soundPath).has_value(),
          "the selected sound is absent after the atomic transaction");
  require(fixture.wrapper->getSoundDurationMicros(retainedPath).has_value(),
          "unload-one preserves unrelated retained SoundData ownership");
}

void testUnloadAllSerializesDrainClearAndEraseAgainstPlay() {
  WrapperFixture fixture;
  const path_t firstPath = PATH("atomic-unload-all-first");
  const path_t secondPath = PATH("atomic-unload-all-second");
  fixture.load(firstPath);
  fixture.load(secondPath);
  {
    std::lock_guard lock(fixture.control->mutex);
    fixture.control->blockStop = true;
  }

  auto unload = std::async(std::launch::async,
                           [&] { return fixture.wrapper->unloadSounds(); });
  fixture.waitForStopEntry();

  std::promise<void> playAtCallBoundary;
  auto play = std::async(std::launch::async, [&] {
    playAtCallBoundary.set_value();
    return fixture.wrapper->playSound(secondPath, audio::Bus::Keysound);
  });
  playAtCallBoundary.get_future().wait();
  require(play.wait_for(50ms) == std::future_status::timeout,
          "play is held behind unload-all while callback storage is owned");

  fixture.releaseStop();
  require(unload.wait_for(2s) == std::future_status::ready &&
              play.wait_for(2s) == std::future_status::ready,
          "unload-all and its blocked producer finish without deadlock");
  require(unload.get().success && !play.get(),
          "unload-all erases before a producer can reacquire storage");
  require(!fixture.wrapper->getSoundDurationMicros(firstPath).has_value() &&
              !fixture.wrapper->getSoundDurationMicros(secondPath).has_value(),
          "the entire sound store is erased only after positive drain");
}

void testBatchPruneNoOpDoesNotObserveOrDrainBackend() {
  WrapperFixture fixture;
  const path_t retainedPath = PATH("batch-no-op-retained");
  fixture.load(retainedPath);
  const int observationsBefore = fixture.control->observeCalls.load();
  const int drainsBefore = fixture.control->stopCalls.load();

  const auto empty = fixture.wrapper->pruneSounds({});
  const auto missing =
      fixture.wrapper->pruneSounds({PATH("batch-no-op-missing")});

  require(empty.success && missing.success,
          "empty and absent batch-prune requests are successful no-ops");
  require(fixture.control->observeCalls.load() == observationsBefore &&
              fixture.control->stopCalls.load() == drainsBefore,
          "no-op batch prune does not observe or drain the backend");
  require(fixture.wrapper->getSoundDurationMicros(retainedPath).has_value(),
          "no-op batch prune preserves unrelated storage");
}

void testPruneDrainsQueuedPlaybackBeforeErasingOwners() {
  for (const auto bus : {audio::Bus::Bgm, audio::Bus::Keysound,
                         audio::Bus::System}) {
    for (const bool scheduled : {false, true}) {
      Stopwatch stopwatch;
      auto control = std::make_shared<FactoryControl>();
      AudioWrapper wrapper(&stopwatch,
                           std::make_unique<FakeConfigurableFactory>(control));
      const path_t removedPath = PATH("queued-prune-owner");
      require(wrapper.loadGeneratedSound(removedPath, {1200, 2400}, 1, 44100),
              "queued prune fixture loads PCM");
      require(scheduled ? wrapper.scheduleSound(removedPath, bus, 1'000'000)
                        : wrapper.playSound(removedPath, bus),
              "pruned owner is referenced by an undrained command");
      auto &state = *static_cast<UserData *>(control->renderUserData)->callbackState;
      require(state.commandReadCursor.load() != state.commandWriteCursor.load() &&
                  state.activeNonSystemVoices.load() == 0 &&
                  state.scheduledNonSystemSounds.load() == 0,
              "queued commands precede callback activity counters");
      require(wrapper.unloadSound(removedPath).success,
              "queued owner unload confirms backend drain");
      require(state.commandReadCursor.load() == state.commandWriteCursor.load() &&
                  state.playingSoundCount == 0 && state.scheduledSoundCount == 0,
              "unload removes queued, active, and scheduled raw PCM references");
      require(!wrapper.getSoundDurationMicros(removedPath).has_value(),
              "drained owner is no longer advertised");
      std::array<std::int16_t, 8> output{};
      require(wrapper.startDevice().success, "drained backend can restart");
      control->renderCallback(output.data(), 4, 2, control->renderUserData);
      require(std::all_of(output.begin(), output.end(),
                          [](auto sample) { return sample == 0; }),
              "restarted callback never plays erased PCM");
    }
  }
}

void testPrunePreservesSelectAudioAcrossConfirmedDrain() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  const path_t systemPath = PATH("prune-select-loop");
  const path_t chartPath = PATH("prune-chart-owner");
  require(wrapper.loadGeneratedSound(systemPath, {100, 200, 300, 400}, 1, 44100) &&
              wrapper.loadGeneratedSound(chartPath, {800, 900}, 1, 44100),
          "select prune fixture loads distinct PCM owners");
  std::atomic_bool cancelled{false};
  const auto select = wrapper.loadSkinSound(systemPath, cancelled, 1024, 1024);
  require(select.handle.has_value() &&
              wrapper.playSkinSound(*select.handle, 1.0F, true),
          "private select loop is queued");
  std::array<std::int16_t, 2> output{};
  control->renderCallback(output.data(), 1, 2, control->renderUserData);
  auto &state = *static_cast<UserData *>(control->renderUserData)->callbackState;
  require(state.playingSoundCount == 1, "select loop entered callback storage");
  const auto selectPosition = state.playingSounds[0].sourceFrameQ32;
  require(wrapper.playSound(chartPath, audio::Bus::Keysound) &&
              wrapper.scheduleSound(chartPath, audio::Bus::Bgm, 1'000'000),
          "chart playback is queued behind the running select loop");
  control->events.clear();
  require(wrapper.pruneSounds({chartPath, systemPath}).success,
          "chart swap drains before erasing chart and shared source PCM");
  require(control->events == std::vector<std::string>{"stop:", "start:"},
          "chart prune positively drains and resumes the shared device");
  require(state.playingSoundCount == 1 && state.scheduledSoundCount == 0 &&
              state.playingSounds[0].sourceFrameQ32 == selectPosition,
          "prune preserves the private select loop position, not chart voices");
  control->renderCallback(output.data(), 1, 2, control->renderUserData);
  require(output[0] == 179 && output[1] == 179,
          "select audio resumes at the next sample with the chart clock stopped: " +
              std::to_string(output[0]) + ", " + std::to_string(output[1]));
}

void testPruneRejectsRetainedRealtimeHandleAfterDrain() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  const path_t removedPath = PATH("realtime-prune-owner");
  require(wrapper.loadGeneratedSound(removedPath, {800, 900}, 1, 44100),
          "realtime prune fixture loads PCM");
  auto handle = wrapper.resolveRealtimeSound(removedPath);
  auto reservation = wrapper.tryReserveRealtimeSoundCommand();
  require(handle.has_value() && reservation.has_value() &&
              wrapper.commitRealtimeKeysound(*reservation, *handle),
          "realtime raw PCM command is committed before prune");
  require(wrapper.unloadSound(removedPath).success && wrapper.startDevice().success,
          "realtime prune drains and the backend can restart");
  reservation = wrapper.tryReserveRealtimeSoundCommand();
  require(reservation.has_value(), "restarted backend admits a new reservation");
  require(!wrapper.commitRealtimeKeysound(*reservation, *handle),
          "retained realtime handle cannot republish an erased PCM owner");
  handle.reset();
  std::array<std::int16_t, 8> output{};
  control->renderCallback(output.data(), 4, 2, control->renderUserData);
  require(std::all_of(output.begin(), output.end(),
                      [](auto sample) { return sample == 0; }),
          "callback remains safe after the final realtime owner is released");
}

void testPruneWaitsForRealtimeReservationBeforeDrain() {
  WrapperFixture fixture;
  const path_t removedPath = PATH("reserved-prune-owner");
  fixture.load(removedPath);
  const auto handle = fixture.wrapper->resolveRealtimeSound(removedPath);
  const auto reservation = fixture.wrapper->tryReserveRealtimeSoundCommand();
  require(handle.has_value() && reservation.has_value(),
          "prune fixture retains an in-flight realtime reservation");
  auto prune = std::async(std::launch::async, [&] {
    return fixture.wrapper->unloadSound(removedPath);
  });
  const bool waited = prune.wait_for(20ms) == std::future_status::timeout;
  const int stopsBeforeCommit = fixture.control->stopCalls.load();
  const bool committed =
      fixture.wrapper->commitRealtimeKeysound(*reservation, *handle);
  require(prune.wait_for(2s) == std::future_status::ready,
          "prune completes after the reserved realtime command is published");
  require(waited && stopsBeforeCommit == 0 && committed && prune.get().success,
          "backend drain waits for the reserved command, then erases its owner");
  require(!handle->valid(),
          "the committed chart prune revokes the retained realtime handle");
}

void testPruneFailedConfirmationRetainsQueuedOwner() {
  WrapperFixture fixture;
  const path_t removedPath = PATH("unconfirmed-prune-owner");
  fixture.load(removedPath);
  require(fixture.wrapper->playSound(removedPath, audio::Bus::Keysound),
          "unconfirmed prune fixture queues a raw PCM command");
  const auto handle = fixture.wrapper->resolveRealtimeSound(removedPath);
  {
    std::lock_guard lock(fixture.control->mutex);
    fixture.control->failObserveCall = fixture.control->observeCalls.load() + 2;
  }
  const auto result = fixture.wrapper->unloadSound(removedPath);
  require(!result.success &&
              fixture.wrapper->getSoundDurationMicros(removedPath).has_value() &&
              handle.has_value() && handle->valid(),
          "an unconfirmed post-drain state preserves queued PCM ownership");
  {
    std::lock_guard lock(fixture.control->mutex);
    fixture.control->failObserveCall = -1;
  }
  require(fixture.wrapper->unloadSound(removedPath).success && !handle->valid(),
          "a later confirmed stopped state safely drains and erases the owner");
}

void testPruneSelectRestartFailureKeepsAdvertisedOwners() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  const path_t systemPath = PATH("restart-failed-select-loop");
  const path_t chartPath = PATH("restart-failed-chart-owner");
  require(wrapper.loadGeneratedSound(systemPath, {100, 200, 300, 400}, 1, 44100) &&
              wrapper.loadGeneratedSound(chartPath, {800, 900}, 1, 44100) &&
              wrapper.playSkinSound(systemPath, 1.0F, true),
          "restart failure fixture queues select audio");
  const auto handle = wrapper.resolveRealtimeSound(chartPath);
  std::unordered_map<int, path_t> currentMap{{1, chartPath}};
  control->startResults = {false};
  const auto result = jukebox_sound_resources::PruneAndCommitSoundMap(
      wrapper, currentMap, {}, {chartPath});
  require(!result.success && currentMap.at(1) == chartPath &&
              wrapper.getSoundDurationMicros(chartPath).has_value() &&
              handle.has_value() && handle->valid(),
          "select restart failure does not commit a partial owner/map erasure");
  require(wrapper.pruneSounds({chartPath}).success && !handle->valid(),
          "a stopped-backend retry can commit the preserved chart owner");
}

void testBatchPruneUsesOneConfirmationForEveryCandidate() {
  WrapperFixture fixture;
  const path_t firstPath = PATH("batch-prune-first");
  const path_t secondPath = PATH("batch-prune-second");
  const path_t retainedPath = PATH("batch-prune-retained");
  fixture.load(firstPath);
  fixture.load(secondPath);
  fixture.load(retainedPath);
  const int drainsBefore = fixture.control->stopCalls.load();
  const int observationsBefore = fixture.control->observeCalls.load();
  {
    std::lock_guard lock(fixture.control->mutex);
    fixture.control->failObserveCall = observationsBefore + 3;
  }

  const auto result =
      fixture.wrapper->pruneSounds({firstPath, secondPath, firstPath});

  require(result.success &&
              fixture.control->stopCalls.load() == drainsBefore + 1 &&
              fixture.control->observeCalls.load() == observationsBefore + 2,
          "one confirmation commits every candidate without reaching a "
          "configured second-candidate observation failure");
  require(
      !fixture.wrapper->getSoundDurationMicros(firstPath).has_value() &&
          !fixture.wrapper->getSoundDurationMicros(secondPath).has_value() &&
          fixture.wrapper->getSoundDurationMicros(retainedPath).has_value(),
      "batch prune erases all candidates together and retains other owners");
  {
    std::lock_guard lock(fixture.control->mutex);
    fixture.control->failObserveCall = -1;
  }
}

void testBatchPruneFailureKeepsOldMapAndPartiallyLoadedNewOwner() {
  WrapperFixture fixture;
  const path_t oldFirst = PATH("batch-map-old-first");
  const path_t oldSecond = PATH("batch-map-old-second");
  const path_t newOwner = PATH("batch-map-new-owner");
  fixture.load(oldFirst);
  fixture.load(oldSecond);
  fixture.load(newOwner);
  std::unordered_map<int, path_t> currentMap{{1, oldFirst}, {2, oldSecond}};
  const std::unordered_map<int, path_t> nextMap{{3, newOwner}};
  const int drainsBefore = fixture.control->stopCalls.load();
  {
    std::lock_guard lock(fixture.control->mutex);
    fixture.control->failStopCall = drainsBefore + 1;
  }

  auto result = jukebox_sound_resources::PruneAndCommitSoundMap(
      *fixture.wrapper, currentMap, nextMap, {oldFirst, oldSecond});

  require(!result.success &&
              currentMap == std::unordered_map<int, path_t>{{1, oldFirst},
                                                            {2, oldSecond}},
          "failed batch confirmation leaves the advertised old map intact");
  require(
      fixture.wrapper->getSoundDurationMicros(oldFirst).has_value() &&
          fixture.wrapper->getSoundDurationMicros(oldSecond).has_value() &&
          fixture.wrapper->getSoundDurationMicros(newOwner).has_value(),
      "failure preserves old owners, callback safety, and a partial new load");

  {
    std::lock_guard lock(fixture.control->mutex);
    fixture.control->failStopCall = -1;
  }
  result = jukebox_sound_resources::PruneAndCommitSoundMap(
      *fixture.wrapper, currentMap, nextMap, {oldFirst, oldSecond});
  require(result.success && currentMap == nextMap,
          "successful batch prune publishes the corresponding map once");
  require(!fixture.wrapper->getSoundDurationMicros(oldFirst).has_value() &&
              !fixture.wrapper->getSoundDurationMicros(oldSecond).has_value() &&
              fixture.wrapper->getSoundDurationMicros(newOwner).has_value(),
          "successful map commit matches the all-at-once owner set");
}

void testBatchPruneSerializesProducerAgainstWholeErase() {
  WrapperFixture fixture;
  const path_t firstPath = PATH("batch-producer-first");
  const path_t secondPath = PATH("batch-producer-second");
  fixture.load(firstPath);
  fixture.load(secondPath);
  {
    std::lock_guard lock(fixture.control->mutex);
    fixture.control->blockStop = true;
  }

  auto prune = std::async(std::launch::async, [&] {
    return fixture.wrapper->pruneSounds({firstPath, secondPath});
  });
  fixture.waitForStopEntry();
  auto producer = std::async(std::launch::async, [&] {
    return fixture.wrapper->playSound(secondPath, audio::Bus::Keysound);
  });
  require(producer.wait_for(50ms) == std::future_status::timeout,
          "producer remains behind the complete batch-prune transaction");

  fixture.releaseStop();
  require(prune.wait_for(2s) == std::future_status::ready &&
              producer.wait_for(2s) == std::future_status::ready,
          "batch prune and blocked producer finish without deadlock");
  require(prune.get().success && !producer.get(),
          "producer cannot reacquire any owner erased by the committed batch");
}

void testConcurrentStartThenUnloadUsesOneLockOrder() {
  WrapperFixture fixture;
  const path_t soundPath = PATH("concurrent-start-unload");
  fixture.load(soundPath);
  require(fixture.wrapper->stopSounds().success,
          "the fixture can enter a positively stopped state");
  {
    std::lock_guard lock(fixture.control->mutex);
    fixture.control->blockStart = true;
    fixture.control->releaseStart = false;
    fixture.control->startEntered = false;
    fixture.control->stopEntered = false;
  }

  auto play = std::async(std::launch::async, [&] {
    return fixture.wrapper->playSound(soundPath, audio::Bus::Bgm);
  });
  fixture.waitForStartEntry();
  auto unload = std::async(std::launch::async, [&] {
    return fixture.wrapper->unloadSound(soundPath);
  });
  require(unload.wait_for(50ms) == std::future_status::timeout,
          "unload waits behind a start transaction using the same lock order");

  fixture.releaseStart();
  require(play.wait_for(2s) == std::future_status::ready &&
              unload.wait_for(2s) == std::future_status::ready,
          "concurrent start/play and unload complete without deadlock");
  require(play.get() && unload.get().success,
          "the established producer completes before the later unload");
  require(!fixture.wrapper->getSoundDurationMicros(soundPath).has_value(),
          "the later unload drains that producer before erasing its storage");
}

void testFailedStopRetainsSingleAndAllStorage() {
  {
    WrapperFixture fixture;
    const path_t soundPath = PATH("retain-one-on-stop-failure");
    fixture.load(soundPath);
    {
      std::lock_guard lock(fixture.control->mutex);
      fixture.control->failStop = true;
    }
    const auto result = fixture.wrapper->unloadSound(soundPath);
    require(!result.success && result.diagnostic.find("gated stop failure") !=
                                   std::string::npos,
            "unload-one surfaces the backend stop diagnostic");
    require(fixture.wrapper->getSoundDurationMicros(soundPath).has_value(),
            "unload-one retains storage when callback quiescence is unknown");
  }

  {
    WrapperFixture fixture;
    const path_t firstPath = PATH("retain-all-first-on-stop-failure");
    const path_t secondPath = PATH("retain-all-second-on-stop-failure");
    fixture.load(firstPath);
    fixture.load(secondPath);
    {
      std::lock_guard lock(fixture.control->mutex);
      fixture.control->failStop = true;
    }
    const auto result = fixture.wrapper->unloadSounds();
    require(!result.success, "unload-all reports an unconfirmed backend drain");
    require(fixture.wrapper->getSoundDurationMicros(firstPath).has_value() &&
                fixture.wrapper->getSoundDurationMicros(secondPath).has_value(),
            "unload-all retains every owner after stop failure");
  }
}

void testUnloadAdmissionRetainsStorageUntilAllOwnersAccept() {
  WrapperFixture fixture;
  const path_t path = PATH("retain-on-native-unload-failure");
  fixture.load(path);
  int callbacks = 0;
  const auto rejected = fixture.wrapper->unloadSounds([&] {
    ++callbacks;
    return audio::playback::BackendOperationResult{.success = false, .diagnostic = "native unload failed"};
  });
  require(callbacks == 1 && !rejected.success && rejected.diagnostic == "native unload failed" &&
      fixture.wrapper->getSoundDurationMicros(path).has_value(),
      "failed native admission preserves loaded shared PCM");
  const auto accepted = fixture.wrapper->unloadSounds([&] {
    ++callbacks; return audio::playback::BackendOperationResult{.success = true};
  });
  require(accepted.success && callbacks == 2 && !fixture.wrapper->getSoundDurationMicros(path).has_value(),
      "successful retry releases shared PCM after native admission");
}

void testDestructorReleasesBackendBeforeDependentStorageOnStopFailure() {
  Stopwatch stopwatch;
  auto control = std::make_shared<BackendControl>();
  {
    auto wrapper = std::make_unique<AudioWrapper>(
        &stopwatch, std::make_unique<GatedBackend>(control));
    require(wrapper->loadGeneratedSound(PATH("destructor-lifetime"), {100, 200},
                                        1, 44100),
            "destructor fixture retains PCM");
    std::lock_guard lock(control->mutex);
    control->failStop = true;
  }
  std::lock_guard lock(control->mutex);
  require(control->destroyed,
          "failed shutdown destroys the callback-owning backend synchronously");
}

class FakeJukeboxLifecycle {
public:
  audio::playback::BackendOperationResult stopResult{.success = true};
  audio::playback::BackendOperationResult startResult{.success = true};
  std::vector<std::string> events;

  audio::playback::BackendOperationResult stopSounds() {
    events.emplace_back("stop");
    return stopResult;
  }

  audio::playback::BackendOperationResult startDevice() {
    events.emplace_back("start");
    return startResult;
  }
};

void testJukeboxLifecycleActionsRunOnlyAfterConfirmation() {
  FakeJukeboxLifecycle lifecycle;
  lifecycle.stopResult = {.success = false,
                          .diagnostic = "device would not drain"};
  bool stoppedMutationRan = false;
  auto stopped =
      jukebox_lifecycle::RunAfterConfirmedStop(lifecycle, "Jukebox::seek", [&] {
        stoppedMutationRan = true;
        lifecycle.events.emplace_back("mutate-after-stop");
      });
  require(!stopped.success && !stoppedMutationRan &&
              stopped.diagnostic.find("Jukebox::seek") != std::string::npos &&
              stopped.diagnostic.find("device would not drain") !=
                  std::string::npos,
          "a failed Jukebox stop preserves state and surfaces context");

  lifecycle = FakeJukeboxLifecycle{};
  bool confirmedStopMutationRan = false;
  stopped =
      jukebox_lifecycle::RunAfterConfirmedStop(lifecycle, "Jukebox::stop", [&] {
        confirmedStopMutationRan = true;
        lifecycle.events.emplace_back("mutate-after-stop");
      });
  require(stopped.success && confirmedStopMutationRan &&
              lifecycle.events ==
                  std::vector<std::string>{"stop", "mutate-after-stop"},
          "Jukebox stop-side mutations follow positive drain confirmation");

  lifecycle = FakeJukeboxLifecycle{};
  lifecycle.startResult = {.success = false,
                           .diagnostic = "device would not start"};
  bool startedMutationRan = false;
  const auto started = jukebox_lifecycle::RunAfterConfirmedStart(
      lifecycle, "Jukebox::play", [&] {
        startedMutationRan = true;
        lifecycle.events.emplace_back("claim-playing");
      });
  require(!started.success && !startedMutationRan &&
              lifecycle.events == std::vector<std::string>{"start"} &&
              started.diagnostic.find("Jukebox::play") != std::string::npos &&
              started.diagnostic.find("device would not start") !=
                  std::string::npos,
          "a failed Jukebox start cannot advance clock or claim playback");

  lifecycle = FakeJukeboxLifecycle{};
  bool confirmedStartMutationRan = false;
  const auto confirmedStart = jukebox_lifecycle::RunAfterConfirmedStart(
      lifecycle, "Jukebox::play", [&] {
        confirmedStartMutationRan = true;
        lifecycle.events.emplace_back("claim-playing");
      });
  require(
      confirmedStart.success && confirmedStartMutationRan &&
          lifecycle.events ==
              std::vector<std::string>{"start", "claim-playing"},
      "Jukebox clocks and playing state advance only after confirmed start");
}

struct JukeboxStateFixture {
  std::atomic_bool isPlaying{true};
  std::atomic_bool schedulerActive{true};
  Stopwatch stopwatch;
  std::mutex transitionMutex;
  std::mutex positionMutex;
  size_t audioCursor = 7;
  size_t bmpCursor = 8;
  size_t bmpLayerCursor = 9;
  std::atomic<int> currentBga{41};
  std::atomic<int> currentBmpLayer{42};
  int schedulerWakes = 0;

  JukeboxStateFixture() {
    stopwatch.seek(123456);
    stopwatch.pause();
  }

  jukebox_lifecycle::SessionState state() {
    return {.isPlaying = isPlaying,
            .schedulerActive = schedulerActive,
            .stopwatch = stopwatch,
            .transitionMutex = transitionMutex,
            .positionMutex = positionMutex,
            .audioCursor = audioCursor,
            .bmpCursor = bmpCursor,
            .bmpLayerCursor = bmpLayerCursor,
            .currentBga = currentBga,
            .currentBmpLayer = currentBmpLayer};
  }

  auto wakeScheduler() {
    return [this] { ++schedulerWakes; };
  }
};

class GatedJukeboxLifecycle {
public:
  audio::playback::BackendOperationResult stopResult{.success = true};
  audio::playback::BackendOperationResult startResult{.success = true};

  audio::playback::BackendOperationResult stopSounds() {
    std::unique_lock lock(mutex);
    stopEntered = true;
    condition.notify_all();
    condition.wait(lock, [this] { return !blockStop || releaseStop; });
    return stopResult;
  }

  audio::playback::BackendOperationResult startDevice() {
    std::unique_lock lock(mutex);
    startEntered = true;
    condition.notify_all();
    condition.wait(lock, [this] { return !blockStart || releaseStart; });
    return startResult;
  }

  void gateStop() {
    std::lock_guard lock(mutex);
    blockStop = true;
    releaseStop = false;
  }

  void gateStart() {
    std::lock_guard lock(mutex);
    blockStart = true;
    releaseStart = false;
  }

  void waitForStop() {
    std::unique_lock lock(mutex);
    require(condition.wait_for(lock, 2s, [this] { return stopEntered; }),
            "seek reaches the gated stop while owning its transition");
  }

  void waitForStart() {
    std::unique_lock lock(mutex);
    require(condition.wait_for(lock, 2s, [this] { return startEntered; }),
            "seek reaches the gated restart before target publication");
  }

  void allowStop() {
    {
      std::lock_guard lock(mutex);
      releaseStop = true;
    }
    condition.notify_all();
  }

  void allowStart() {
    {
      std::lock_guard lock(mutex);
      releaseStart = true;
    }
    condition.notify_all();
  }

private:
  std::mutex mutex;
  std::condition_variable condition;
  bool blockStop = false;
  bool releaseStop = false;
  bool stopEntered = false;
  bool blockStart = false;
  bool releaseStart = false;
  bool startEntered = false;
};

void testPlayingSeekAtomicallyExcludesStaleSchedulerAndReaders() {
  JukeboxStateFixture fixture;
  fixture.stopwatch.start();
  auto state = fixture.state();
  GatedJukeboxLifecycle lifecycle;
  lifecycle.gateStop();
  lifecycle.gateStart();

  std::mutex schedulerGateMutex;
  std::condition_variable schedulerGateCondition;
  bool schedulerPassedRunningCheck = false;
  bool allowSchedulerPositionLock = false;
  bool schedulerAdvanced = false;
  size_t schedulerObservedCursor = 0;
  auto scheduler = std::async(std::launch::async, [&] {
    require(fixture.isPlaying && fixture.stopwatch.isRunning(),
            "scheduler passes its outer running check before seek begins");
    {
      std::unique_lock gateLock(schedulerGateMutex);
      schedulerPassedRunningCheck = true;
      schedulerGateCondition.notify_all();
      schedulerGateCondition.wait(gateLock,
                                  [&] { return allowSchedulerPositionLock; });
    }
    std::lock_guard positionLock(fixture.positionMutex);
    if (jukebox_lifecycle::CanAdvanceSchedulerLocked(state)) {
      schedulerAdvanced = true;
      schedulerObservedCursor = fixture.audioCursor;
    }
  });
  {
    std::unique_lock gateLock(schedulerGateMutex);
    require(schedulerGateCondition.wait_for(
                gateLock, 2s, [&] { return schedulerPassedRunningCheck; }),
            "gated scheduler reaches the pre-lock race window");
  }

  const jukebox_lifecycle::CursorPosition target{
      .audio = 40, .bmp = 50, .bmpLayer = 60};
  std::atomic<long long> publishedAudioMicros{111111};
  bool commitRan = false;
  auto seek = std::async(std::launch::async, [&] {
    return jukebox_lifecycle::ExecuteSeekTransition(
        lifecycle, "Jukebox::seek", state, target, 654321,
        [&](bool wasPlaying) {
          require(wasPlaying,
                  "running seek identifies its audio restart commit");
          require(!fixture.isPlaying && !fixture.stopwatch.isRunning(),
                  "seek commits clock, cursors, and audio while unpublished");
          publishedAudioMicros.store(777777, std::memory_order_release);
          commitRan = true;
        },
        fixture.wakeScheduler());
  });
  lifecycle.waitForStop();
  require(!fixture.isPlaying && !fixture.stopwatch.isRunning(),
          "playing seek publishes a conservative transition before drain");

  {
    std::lock_guard gateLock(schedulerGateMutex);
    allowSchedulerPositionLock = true;
  }
  schedulerGateCondition.notify_all();

  std::atomic<int> liveTimeReads{0};
  auto readTime = std::async(std::launch::async, [&] {
    return jukebox_lifecycle::ReadPublishedTime(state, [&] {
      liveTimeReads.fetch_add(1, std::memory_order_relaxed);
      return publishedAudioMicros.load(std::memory_order_acquire);
    });
  });
  std::atomic<int> keysoundsPlayed{0};
  auto playKey = std::async(std::launch::async, [&] {
    return jukebox_lifecycle::PlayKeySoundIfPublished(state, [&] {
      keysoundsPlayed.fetch_add(1, std::memory_order_relaxed);
    });
  });
  require(scheduler.wait_for(50ms) == std::future_status::timeout &&
              readTime.wait_for(50ms) == std::future_status::timeout &&
              playKey.wait_for(50ms) == std::future_status::timeout,
          "stale scheduler and readers remain behind the full seek transition");

  lifecycle.allowStop();
  lifecycle.waitForStart();
  require(!commitRan && !fixture.isPlaying && fixture.audioCursor == 7 &&
              publishedAudioMicros.load() == 111111,
          "restart confirmation precedes every target-state publication");
  lifecycle.allowStart();

  require(seek.wait_for(2s) == std::future_status::ready &&
              scheduler.wait_for(2s) == std::future_status::ready &&
              readTime.wait_for(2s) == std::future_status::ready &&
              playKey.wait_for(2s) == std::future_status::ready,
          "seek and all blocked production readers finish without deadlock");
  const auto result = seek.get();
  require(result.success && commitRan && fixture.isPlaying &&
              fixture.stopwatch.isRunning() && fixture.audioCursor == 40 &&
              fixture.bmpCursor == 50 && fixture.bmpLayerCursor == 60,
          "successful seek publishes running only after target commit");
  scheduler.get();
  require(schedulerAdvanced && schedulerObservedCursor == 40,
          "stale scheduler can only advance the newly committed position");
  require(readTime.get() == 777777 && liveTimeReads.load() == 1,
          "time reader observes the committed audio clock, never the old one");
  require(playKey.get() && keysoundsPlayed.load() == 1,
          "keysound request resumes only after successful publication");
}

void testPlayingSeekFailureLeavesSchedulerAndReadersStopped() {
  JukeboxStateFixture fixture;
  fixture.stopwatch.start();
  auto state = fixture.state();
  GatedJukeboxLifecycle lifecycle;
  lifecycle.gateStop();
  lifecycle.startResult = {.success = false,
                           .diagnostic = "restart stayed unavailable"};

  const jukebox_lifecycle::CursorPosition target{
      .audio = 40, .bmp = 50, .bmpLayer = 60};
  bool commitRan = false;
  auto seek = std::async(std::launch::async, [&] {
    return jukebox_lifecycle::ExecuteSeekTransition(
        lifecycle, "Jukebox::seek", state, target, 654321,
        [&](bool wasPlaying) {
          require(wasPlaying,
                  "failed running seek retains its pre-transition identity");
          commitRan = true;
        },
        fixture.wakeScheduler());
  });
  lifecycle.waitForStop();

  std::atomic<int> liveTimeReads{0};
  auto readTime = std::async(std::launch::async, [&] {
    return jukebox_lifecycle::ReadPublishedTime(state, [&] {
      liveTimeReads.fetch_add(1, std::memory_order_relaxed);
      return 999999LL;
    });
  });
  std::atomic<int> keysoundsPlayed{0};
  auto playKey = std::async(std::launch::async, [&] {
    return jukebox_lifecycle::PlayKeySoundIfPublished(
        state, [&] { keysoundsPlayed.fetch_add(1); });
  });
  lifecycle.allowStop();

  require(seek.wait_for(2s) == std::future_status::ready &&
              readTime.wait_for(2s) == std::future_status::ready &&
              playKey.wait_for(2s) == std::future_status::ready,
          "failed restart releases blocked readers in conservative state");
  const auto result = seek.get();
  require(!result.success &&
              result.diagnostic.find("restart stayed unavailable") !=
                  std::string::npos &&
              !commitRan && !fixture.isPlaying && !fixture.schedulerActive &&
              !fixture.stopwatch.isRunning() && fixture.audioCursor == 7 &&
              fixture.bmpCursor == 8 && fixture.bmpLayerCursor == 9,
          "restart failure publishes neither old advancement nor new target");
  require(readTime.get() != 999999 && liveTimeReads.load() == 0,
          "failed seek reader uses only the frozen logical clock");
  require(!playKey.get() && keysoundsPlayed.load() == 0,
          "failed seek cannot queue a keysound after transition");
}

void testSeekTransitionSerializesConcurrentPlayAndStopEntry() {
  JukeboxStateFixture fixture;
  fixture.stopwatch.start();
  auto state = fixture.state();
  GatedJukeboxLifecycle lifecycle;
  lifecycle.gateStop();
  const jukebox_lifecycle::CursorPosition target{
      .audio = 12, .bmp = 13, .bmpLayer = 14};

  auto seek = std::async(std::launch::async, [&] {
    return jukebox_lifecycle::ExecuteSeekTransition(
        lifecycle, "Jukebox::seek", state, target, 246810,
        [](bool wasPlaying) {
          require(wasPlaying, "serialized seek began from playing state");
        },
        fixture.wakeScheduler());
  });
  lifecycle.waitForStop();

  std::atomic<int> serializedEntries{0};
  auto playEntry = std::async(std::launch::async, [&] {
    std::lock_guard transitionLock(fixture.transitionMutex);
    serializedEntries.fetch_add(1, std::memory_order_relaxed);
  });
  auto stopEntry = std::async(std::launch::async, [&] {
    std::lock_guard transitionLock(fixture.transitionMutex);
    serializedEntries.fetch_add(1, std::memory_order_relaxed);
  });
  require(playEntry.wait_for(50ms) == std::future_status::timeout &&
              stopEntry.wait_for(50ms) == std::future_status::timeout,
          "concurrent play and stop stay behind the complete seek transaction");

  lifecycle.allowStop();
  require(seek.wait_for(2s) == std::future_status::ready &&
              playEntry.wait_for(2s) == std::future_status::ready &&
              stopEntry.wait_for(2s) == std::future_status::ready,
          "serialized seek, play, and stop entries finish without deadlock");
  require(seek.get().success && serializedEntries.load() == 2,
          "play and stop enter only after seek publishes its final state");
  playEntry.get();
  stopEntry.get();
}

void testJukeboxProductionStateTransitionsFailClosed() {
  {
    JukeboxStateFixture fixture;
    FakeJukeboxLifecycle lifecycle;
    lifecycle.stopResult = {.success = false,
                            .diagnostic = "load drain failure"};
    auto state = fixture.state();
    const auto result = jukebox_lifecycle::StopSessionForTransition(
        lifecycle, "Jukebox::loadChart", state, fixture.wakeScheduler());
    require(!result.success && fixture.isPlaying &&
                fixture.stopwatch.elapsedMicros() == 123456 &&
                fixture.audioCursor == 7 && fixture.bmpCursor == 8 &&
                fixture.bmpLayerCursor == 9 && fixture.schedulerWakes == 0,
            "load failure preserves playing, clock, cursors, and scheduler");
  }

  {
    JukeboxStateFixture fixture;
    FakeJukeboxLifecycle lifecycle;
    lifecycle.stopResult = {.success = false,
                            .diagnostic = "stop drain failure"};
    auto state = fixture.state();
    auto result = jukebox_lifecycle::StopPlayback(
        lifecycle, "Jukebox::stop", state, fixture.wakeScheduler());
    require(!result.success && fixture.isPlaying &&
                fixture.currentBga.load() == 41 &&
                fixture.currentBmpLayer.load() == 42 &&
                fixture.schedulerWakes == 0,
            "stop failure cannot clear visual or playing state");

    lifecycle.stopResult = {.success = true};
    result = jukebox_lifecycle::StopPlayback(lifecycle, "Jukebox::stop", state,
                                             fixture.wakeScheduler());
    require(
        result.success && !fixture.isPlaying &&
            !fixture.stopwatch.isRunning() && fixture.currentBga.load() == -1 &&
            fixture.currentBmpLayer.load() == -1 && fixture.schedulerWakes == 1,
        "confirmed stop commits conservative session and visual state");
  }

  {
    JukeboxStateFixture fixture;
    fixture.isPlaying = false;
    FakeJukeboxLifecycle lifecycle;
    lifecycle.startResult = {.success = false,
                             .diagnostic = "play start failure"};
    bool committedAudio = false;
    auto state = fixture.state();
    const jukebox_lifecycle::CursorPosition target{
        .audio = 1, .bmp = 2, .bmpLayer = 3};
    auto result = jukebox_lifecycle::StartPlayback(
        lifecycle, "Jukebox::play", state, target,
        [&] { committedAudio = true; }, fixture.wakeScheduler());
    require(!result.success && !committedAudio && !fixture.isPlaying &&
                fixture.stopwatch.elapsedMicros() == 123456 &&
                fixture.audioCursor == 7 && fixture.bmpCursor == 8 &&
                fixture.bmpLayerCursor == 9 && fixture.schedulerWakes == 0,
            "play start failure cannot move clocks, cursors, or playing state");

    lifecycle.startResult = {.success = true};
    result = jukebox_lifecycle::StartPlayback(
        lifecycle, "Jukebox::play", state, target,
        [&] {
          require(fixture.audioCursor == 1 && fixture.bmpCursor == 2 &&
                      fixture.bmpLayerCursor == 3 && !fixture.isPlaying &&
                      !fixture.stopwatch.isRunning(),
                  "play commits prepared audio before claiming playback");
          committedAudio = true;
        },
        fixture.wakeScheduler());
    require(result.success && committedAudio && fixture.isPlaying &&
                fixture.stopwatch.isRunning() && fixture.schedulerWakes == 1,
            "confirmed play start publishes cursors, clock, and playing state");
  }

  {
    JukeboxStateFixture fixture;
    FakeJukeboxLifecycle lifecycle;
    auto state = fixture.state();
    lifecycle.stopResult = {.success = false,
                            .diagnostic = "seek drain failure"};
    bool committedSeek = false;
    const jukebox_lifecycle::CursorPosition target{
        .audio = 4, .bmp = 5, .bmpLayer = 6};
    const auto result = jukebox_lifecycle::ExecuteSeekTransition(
        lifecycle, "Jukebox::seek", state, target, 654321,
        [&](bool wasPlaying) {
          require(wasPlaying, "drain failure began from a playing session");
          committedSeek = true;
        },
        fixture.wakeScheduler());
    require(!result.success && !committedSeek && !fixture.isPlaying &&
                !fixture.schedulerActive && !fixture.stopwatch.isRunning() &&
                fixture.stopwatch.elapsedMicros() == 123456 &&
                fixture.audioCursor == 7 && fixture.bmpCursor == 8 &&
                fixture.bmpLayerCursor == 9 && fixture.schedulerWakes == 2,
            "seek drain failure keeps old position in a conservative stopped "
            "session");
  }

  {
    JukeboxStateFixture fixture;
    FakeJukeboxLifecycle lifecycle;
    auto state = fixture.state();
    const jukebox_lifecycle::CursorPosition target{
        .audio = 4, .bmp = 5, .bmpLayer = 6};
    bool committedSeek = false;
    const auto result = jukebox_lifecycle::ExecuteSeekTransition(
        lifecycle, "Jukebox::seek", state, target, 654321,
        [&](bool wasPlaying) {
          require(wasPlaying,
                  "paused playing seek still restarts audio ownership");
          require(fixture.audioCursor == 4 && fixture.bmpCursor == 5 &&
                      fixture.bmpLayerCursor == 6 &&
                      fixture.stopwatch.elapsedMicros() == 654321 &&
                      !fixture.isPlaying && !fixture.stopwatch.isRunning(),
                  "seek target and audio commit remain unpublished");
          committedSeek = true;
        },
        fixture.wakeScheduler());
    require(
        result.success && committedSeek && fixture.isPlaying &&
            fixture.schedulerActive && !fixture.stopwatch.isRunning() &&
            fixture.schedulerWakes == 2,
        "confirmed paused seek commits target state without resuming clock");
  }

  {
    JukeboxStateFixture fixture;
    fixture.isPlaying = false;
    fixture.schedulerActive = false;
    FakeJukeboxLifecycle lifecycle;
    auto state = fixture.state();
    const jukebox_lifecycle::CursorPosition target{
        .audio = 10, .bmp = 11, .bmpLayer = 12};
    bool committedSeek = false;
    const auto result = jukebox_lifecycle::ExecuteSeekTransition(
        lifecycle, "Jukebox::seek", state, target, 777777,
        [&](bool wasPlaying) {
          require(!wasPlaying, "stopped seek does not enqueue playback audio");
          committedSeek = true;
        },
        fixture.wakeScheduler());
    require(
        result.success && committedSeek && !fixture.isPlaying &&
            !fixture.schedulerActive && !fixture.stopwatch.isRunning() &&
            fixture.stopwatch.elapsedMicros() == 777777 &&
            fixture.audioCursor == 10 && fixture.bmpCursor == 11 &&
            fixture.bmpLayerCursor == 12 && lifecycle.events.empty() &&
            fixture.schedulerWakes == 1,
        "stopped seek commits position without starting or claiming playback");
  }
}

void testPlaybackSnapshotClockModesRestoreWithoutPrematureEligibility() {
  const jukebox_lifecycle::CursorPosition target{
      .audio = 21, .bmp = 22, .bmpLayer = 23};

  for (const bool paused : {true, false}) {
    JukeboxStateFixture fixture;
    fixture.isPlaying = false;
    fixture.schedulerActive = false;
    FakeJukeboxLifecycle lifecycle;
    auto state = fixture.state();
    bool audioBecameEligibleDuringCommit = false;
    const auto result = jukebox_lifecycle::StartPlayback(
        lifecycle, "Jukebox::restorePlayback", state, target,
        [&] {
          audioBecameEligibleDuringCommit = fixture.stopwatch.isRunning();
        },
        fixture.wakeScheduler(),
        {.positionMicros = 654321, .running = !paused});

    require(result.success && fixture.isPlaying && fixture.schedulerActive,
            "active snapshot restoration republishes the active session");
    require(
        !audioBecameEligibleDuringCommit,
        "active snapshot commits audio before the clock can become eligible");
    require(fixture.stopwatch.isRunning() == !paused,
            "active snapshot restores its exact paused/running mode");
    if (paused) {
      require(fixture.stopwatch.elapsedMicros() == 654321,
              "active paused snapshot restores the exact frozen position");
    } else {
      require(fixture.stopwatch.elapsedMicros() >= 654321,
              "active running snapshot resumes from the requested position");
    }
  }

  for (const bool paused : {true, false}) {
    JukeboxStateFixture fixture;
    fixture.isPlaying = false;
    fixture.schedulerActive = false;
    auto state = fixture.state();
    long long restoredAudioMicros = -1;
    const auto result = jukebox_lifecycle::RestoreInactivePlayback(
        state, {.positionMicros = 777777, .running = !paused},
        [&] {
          require(!fixture.stopwatch.isRunning(),
                  "inactive audio position commits while the clock is frozen");
          restoredAudioMicros = 777777;
        },
        fixture.wakeScheduler());

    require(result.success && !fixture.isPlaying && !fixture.schedulerActive &&
                restoredAudioMicros == 777777,
            "inactive snapshot stays inactive while restoring its position");
    require(fixture.stopwatch.isRunning() == !paused,
            "inactive snapshot preserves its paused/running mode");
    if (paused) {
      require(fixture.stopwatch.elapsedMicros() == 777777,
              "inactive paused snapshot restores the exact frozen position");
    } else {
      require(fixture.stopwatch.elapsedMicros() >= 777777,
              "inactive running snapshot resumes from the requested position");
    }
  }
}

class PendingResample {
public:
  PendingResample(AudioWrapper &wrapper, const path_t &path) {
    loaded = std::async(std::launch::async, [this, &wrapper, path] {
      resampling_test::allocationGate = &gate;
      resampling_test::decodeMemoryFixture = true;
      const bool result = wrapper.loadSoundFromMemory(path, {}, cancelled);
      resampling_test::allocationGate = nullptr;
      resampling_test::decodeMemoryFixture = false;
      return result;
    });
    if (!gate.waitUntilEntered()) {
      gate.release();
      loaded.wait();
      throw std::runtime_error("load must reach the real resampler allocation");
    }
  }

  ~PendingResample() {
    gate.release();
    if (loaded.valid()) {
      loaded.wait();
    }
  }

  bool finish() {
    gate.release();
    return loaded.get();
  }

  template <typename Operation> bool completesWhileBlocked(Operation operation) {
    auto completed = std::async(std::launch::async, std::move(operation));
    const bool ready = completed.wait_for(2s) == std::future_status::ready;
    if (!ready) {
      gate.release();
      completed.wait();
      return false;
    }
    completed.get();
    return true;
  }

  std::atomic_bool cancelled = false;

private:
  resampling_test::AllocationGate gate;
  std::future<bool> loaded;
};

void testResamplingDoesNotBlockPublishedSoundsOrOtherLoads() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  const path_t retained = PATH("resample-retained");
  const path_t pendingPath = PATH("resample-pending");
  require(wrapper.loadGeneratedSound(retained, std::vector<short>(44100, 3000),
                                     1, 44100),
          "retained fixture loads");
  PendingResample pending(wrapper, pendingPath);
  require(pending.completesWhileBlocked([&] {
    require(wrapper.getSoundDurationMicros(retained) == 1'000'000 &&
                !wrapper.getSoundDurationMicros(pendingPath).has_value(),
            "only complete sounds are visible during resampling");
    require(wrapper.loadGeneratedSound(PATH("resample-independent"),
                                       std::vector<short>(22050, 2000), 1,
                                       22050),
            "independent load finishes while another conversion is pending");
    require(wrapper.playSound(retained, audio::Bus::System),
            "published audio remains playable during resampling");
    std::array<std::int16_t, 8> output{};
    control->renderCallback(output.data(), 4, 2, control->renderUserData);
    require(output[0] != 0, "authoritative callback renders retained PCM");
  }), "resampling must not hold the sound publication mutex");
  require(pending.finish() &&
              wrapper.getSoundDurationMicros(pendingPath) == 1'000'000,
          "completed conversion publishes one second of audio");
}

void testResamplingRetriesAcrossOutputRateChanges() {
  enum class Transition {
    Restart,
    Restore,
    FailedRestart,
    FailedRestartThenRestore,
    Recover,
    FailedRecovery,
  };
  for (const auto transition :
       {Transition::Restart, Transition::Restore, Transition::FailedRestart,
        Transition::FailedRestartThenRestore, Transition::Recover,
        Transition::FailedRecovery}) {
    Stopwatch stopwatch;
    auto control = std::make_shared<FactoryControl>();
    AudioWrapper wrapper(&stopwatch,
                         std::make_unique<FakeConfigurableFactory>(control));
    const path_t path = PATH("resample-rate-change");
    PendingResample pending(wrapper, path);
    require(pending.completesWhileBlocked([&] {
      require(wrapper.stopSounds().success, "rate transition drains callback");
      std::string error;
      if (transition != Transition::Recover &&
          transition != Transition::FailedRecovery) {
        const bool failStart = transition == Transition::FailedRestart ||
                               transition == Transition::FailedRestartThenRestore;
        if (failStart) {
          control->startResults = {false};
        }
        require(wrapper.restart({.sampleRate = 48000}, error) ==
                    !failStart,
                "configurable rate transition reports candidate start result");
        if (transition == Transition::Restore ||
            transition == Transition::FailedRestartThenRestore) {
          require(wrapper.stopSounds().success &&
                      wrapper.restore({.request = {},
                                       .effectiveSampleRate = 44100}, error),
                  "restore returns the authoritative graph to the original rate");
        }
      } else {
        control->authoritativeSampleRate = 48000;
        if (transition == Transition::FailedRecovery) {
          control->startResults = {false};
        }
        require(wrapper.startDevice().success ==
                    (transition != Transition::FailedRecovery),
                "device recovery reports start failure after PCM rate commit");
      }
    }), "rate transition must complete while a new sound is resampling");
    require(pending.finish() &&
                wrapper.getSoundDurationMicros(path) == 1'000'000,
            "published PCM matches the committed graph rate, including failed start");
    if (transition == Transition::FailedRestart) {
      std::string error;
      require(wrapper.restore({.request = {}, .effectiveSampleRate = 44100},
                               error),
              "failed configurable candidate requires explicit stream restoration");
    }
    require(wrapper.playSound(path, audio::Bus::System),
            "rate-consistent sound remains playable after recovery");
    std::array<std::int16_t, 8> output{};
    control->renderCallback(output.data(), 4, 2, control->renderUserData);
    require(output[0] != 0, "reconfigured callback renders the published sound");
  }
}

void testUnloadInvalidatesPendingResamplingOnlyAfterConfirmedDrain() {
  for (const bool failStop : {false, true}) {
    Stopwatch stopwatch;
    auto control = std::make_shared<FactoryControl>();
    AudioWrapper wrapper(&stopwatch,
                         std::make_unique<FakeConfigurableFactory>(control));
    const path_t path = PATH("resample-unload");
    PendingResample pending(wrapper, path);
    require(pending.completesWhileBlocked([&] {
      control->stopResults = {!failStop};
      require(wrapper.unloadSounds().success == !failStop,
              "unload reports whether callback drain was confirmed");
    }), "unload must not wait for unrelated PCM conversion");
    require(pending.finish() == failStop,
            "only successful unload invalidates an in-flight conversion");
    require(wrapper.getSoundDurationMicros(path).has_value() == failStop,
            "stale PCM cannot repopulate a successfully unloaded graph");
    require(wrapper.loadGeneratedSound(path, std::vector<short>(44100, 2000),
                                       1, 44100),
            "new loads remain admitted after the unload boundary");
  }
}

void testConcurrentDuplicateResamplingKeepsFirstPublishedOwner() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  const path_t path = PATH("resample-duplicate");
  PendingResample pending(wrapper, path);
  require(pending.completesWhileBlocked([&] {
    require(wrapper.loadGeneratedSound(path, std::vector<short>(88200, 2000),
                                       1, 44100),
            "duplicate load can publish while the earlier load converts");
  }), "duplicate conversions must not serialize on publication");
  require(pending.finish() && wrapper.getSoundDurationMicros(path) == 2'000'000,
          "late conversion succeeds without replacing the first published owner");
  require(wrapper.unloadSound(path).success &&
              !wrapper.resolveRealtimeSound(path).has_value(),
          "one unload removes the sole published duplicate owner");
}

void testCancellationDuringResamplingDoesNotPublish() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  const path_t path = PATH("resample-cancelled");
  PendingResample pending(wrapper, path);
  pending.cancelled = true;
  require(!pending.finish() &&
              !wrapper.getSoundDurationMicros(path).has_value(),
          "cancellation during conversion prevents publication");
}

void testRestartCommitsRateBeforeSynchronousFirstCallback() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  const path_t sound = PATH("synchronous-restart-callback");
  require(wrapper.loadGeneratedSound(sound, std::vector<short>(44100, 16000),
                                     1, 44100), "restart callback fixture retains source PCM");
  wrapper.seekClock(1'000'000);
  stopwatch.start();
  std::array<short, 882> initial{};
  control->timingCallback({.outputSteadyMicros = 5'000'000,
                          .outputTimestampKnown = true}, control->timingUserData);
  control->renderCallback(initial.data(), 441, 2, control->renderUserData);
  require(wrapper.stopSounds().success &&
              wrapper.stageScheduledSound(sound, audio::Bus::Bgm, 1'015'000),
          "stopped restart retains a five-millisecond scheduled onset");
  std::array<short, 960> first{};
  control->renderDuringStart = [&] {
    control->timingCallback({.outputSteadyMicros = 9'000'000,
                            .outputTimestampKnown = true}, control->timingUserData);
    control->renderCallback(first.data(), 480, 2, control->renderUserData);
  };
  std::string error;
  require(wrapper.restart({.sampleRate = 48000}, error),
          "the backend may render synchronously before start returns");
  require(first[239 * 2] == 0 && first[240 * 2] != 0,
          "the very first callback uses the new rate and preserves sample-accurate onset");
  auto *data = static_cast<UserData *>(control->renderUserData);
  require(data->audioClockFrameCursor->load() == 960 &&
              wrapper.songTimeMicrosAtSteadyMicros(9'011'000) == 1'020'000,
          "first native segment uses the remapped cursor and new-rate duration");
  control->renderDuringStart = {};
  stopwatch.pause();
}

void testConfigurableWrapperRestartsAndRestoresRetainedPcm() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(
      &stopwatch, std::make_unique<FakeConfigurableFactory>(control));
  require(wrapper.capabilities() == control->capabilities,
          "wrapper exposes injected runtime capabilities");
  require(wrapper.runtimeState().effectiveSampleRate == 44100,
          "wrapper publishes the initially effective sample rate");

  const path_t sound = PATH("configurable-retained-pcm");
  require(wrapper.loadGeneratedSound(sound, std::vector<short>(44100, 123), 1,
                                     44100),
          "configurable wrapper retains one second of source PCM");
  require(wrapper.getSoundDurationMicros(sound) == 1'000'000,
          "initial PCM duration is one second");

  require(wrapper.stopSounds().success,
          "runtime is drained before a configurable restart");
  std::string error;
  require(wrapper.restart({.deviceId = "usb",
                           .sampleRate = 48000,
                           .bufferFrames = 64},
                          error),
          "wrapper opens and starts the requested stream");
  require(wrapper.runtimeState().request.deviceId == "usb" &&
              wrapper.runtimeState().effectiveSampleRate == 48000,
          "wrapper commits candidate runtime state only after start");
  require(wrapper.getSoundDurationMicros(sound) == 1'000'000,
          "retained source PCM is regenerated without duration drift");

  const audio::RuntimeState previous{
      .request = {}, .effectiveSampleRate = 44100};
  require(wrapper.stopSounds().success,
          "candidate stream drains before restoration");
  require(wrapper.restore(previous, error),
          "wrapper can reopen the exact previous request");
  require(wrapper.runtimeState().effectiveSampleRate == 44100 &&
              wrapper.getSoundDurationMicros(sound) == 1'000'000,
          "rollback regenerates PCM for the previous stream");

  require(wrapper.stopSounds().success,
          "restored stream drains before a failed candidate probe");
  control->startResults = {false};
  require(!wrapper.restart({.deviceId = "usb",
                            .sampleRate = 48000,
                            .bufferFrames = 64},
                           error),
          "candidate start failure is reported without replacing runtime");
  require(wrapper.runtimeState().effectiveSampleRate == 44100,
          "failed candidate does not replace published runtime state");
  require(wrapper.restore(previous, error) &&
              wrapper.getSoundDurationMicros(sound) == 1'000'000,
          "post-failure rollback regenerates retained PCM for old runtime");

  require(control->opens.size() == 5 && control->opens[0].deviceId.empty() &&
              control->opens[1].deviceId == "usb" &&
              control->opens[2].deviceId.empty() &&
              control->opens[3].deviceId == "usb" &&
              control->opens[4].deviceId.empty(),
          "factory receives successful and failed transaction requests in order");
}

void testPlaybackModesScaleChartClockAndPreserveExpectedPitch() {
  using enum audio::PlaybackMode;
  std::vector<short> tone(96'000);
  for (std::size_t i = 0; i < tone.size(); ++i)
    tone[i] = static_cast<short>(8192 * std::sin(2 * std::numbers::pi * i / 100));
  std::vector<std::int16_t> neutral;
  for (const auto playback : std::array<audio::PlaybackRate, 6>{{
           {50, PitchShift}, {200, PitchShift}, {100, PitchShift},
           {50, TimeStretch}, {200, TimeStretch}, {100, TimeStretch}}}) {
    Stopwatch stopwatch;
    auto control = std::make_shared<FactoryControl>();
    AudioWrapper wrapper(&stopwatch,
                         std::make_unique<FakeConfigurableFactory>(control));
    std::string error;

    require(!wrapper.setPlaybackRate(playback, error) &&
                error.find("stopped") != std::string::npos,
            "playback-rate mutation rejects a running backend");
    require(wrapper.stopSounds().success,
            "clock fixture drains before selecting 48 kHz");
    require(wrapper.restart({.sampleRate = 48000}, error),
            "clock fixture starts a 48 kHz stream");
    require(wrapper.stopSounds().success,
            "clock fixture drains before rate mutation");
    require(wrapper.setPlaybackRate(playback, error) &&
                wrapper.playbackRate() == playback,
            "a stopped backend retains both playback mode and rate");
    require(!wrapper.setPlaybackRate({.percent = 49, .mode = playback.mode}, error) &&
                wrapper.playbackRate() == playback,
            "invalid rates leave the current playback settings intact");
    // A solo on channel three must drive alignment even with silent front L/R.
    const int channels = playback.percent == 50 ? 3 : 1;
    std::vector<short> source(tone.size() * channels);
    for (std::size_t i = 0; i < tone.size(); ++i)
      source[(i + 1) * channels - 1] = tone[i];
    const auto path = PATH("rate-test-tone");
    require(wrapper.loadGeneratedSound(path, std::move(source), channels, 48000) &&
                wrapper.playSound(path, audio::Bus::Bgm),
            "test tone enters the live chart mix");

    require(control->renderCallback != nullptr &&
                control->renderUserData != nullptr,
            "configurable backend exposes the production render callback");
    stopwatch.start();
    std::vector<std::int16_t> output(48'000 * 2);
    resampling_test::renderAllocations = 0;
    resampling_test::countRenderAllocations = true;
    control->renderCallback(output.data(), 48'000, 2, control->renderUserData);
    resampling_test::countRenderAllocations = false;
    require(resampling_test::renderAllocations == 0,
            "both playback modes mix the first callback without allocations");
    std::array<std::int16_t, 2> nextOutput{};
    control->renderCallback(nextOutput.data(), 1, 2, control->renderUserData);
    stopwatch.pause();

    require(wrapper.getTimeMicros() == playback.percent * 10'000LL,
            "one output second advances the same chart time in both modes");
    int cycles = 0;
    for (std::size_t i = 2; i < output.size(); i += 2)
      if (output[i - 2] <= 0 && output[i] > 0) ++cycles;
    const int expected = playback.mode == TimeStretch ? 480 : 480 * playback.percent / 100;
    require(std::abs(cycles - expected) <= 4,
            "time stretch preserves the 480 Hz tone while pitch shift scales it");
    if (playback.neutral()) {
      if (playback.mode == PitchShift) neutral = output;
      else require(output == neutral, "100 percent mode selection is bit transparent");
    }
  }
}

void testPausedMidBufferRateTransitionPreservesPublishedPosition() {
  for (const int percent : {50, 200}) {
    Stopwatch stopwatch;
    auto control = std::make_shared<FactoryControl>();
    AudioWrapper wrapper(&stopwatch,
                         std::make_unique<FakeConfigurableFactory>(control));
    std::string error;
    require(wrapper.stopSounds().success,
            "transition fixture drains its initial stream");
    require(wrapper.restart({.sampleRate = 48000}, error),
            "transition fixture starts at 48 kHz");
    require(wrapper.stopSounds().success &&
                wrapper.setPlaybackRate({.percent = 100}, error),
            "transition fixture selects a stopped 100 percent rate");
    require(wrapper.startDevice().success,
            "transition fixture restarts at 100 percent");

    stopwatch.start();
    std::vector<std::int16_t> output(48'000 * 2);
    control->renderCallback(output.data(), 48'000, 2, control->renderUserData);
    auto *callbackData = static_cast<UserData *>(control->renderUserData);
    const long long wallNow =
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count();
    callbackData->audioClockAnchorWallMicros->store(wallNow - 250'000);
    const long long publishedMicros = wrapper.getTimeMicros();
    require(publishedMicros >= 240'000 && publishedMicros <= 260'000,
            "paused transition fixture captures a mid-buffer position");
    stopwatch.pause();

    require(wrapper.stopSounds().success &&
                wrapper.setPlaybackRate({.percent = percent}, error),
            "stopped transition rebases before selecting its new rate");
    require(wrapper.getTimeMicros() == publishedMicros,
            "paused rate mutation preserves the exact published chart "
            "position instead of the submitted buffer end");
    require(wrapper.startDevice().success,
            "transition fixture restarts without an explicit seek");

    stopwatch.resume();
    control->renderCallback(output.data(), 48'000, 2, control->renderUserData);
    control->renderCallback(output.data(), 1, 2, control->renderUserData);
    stopwatch.pause();
    const long long expected =
        publishedMicros + (percent == 50 ? 500'000 : 2'000'000);
    require(wrapper.getTimeMicros() == expected,
            "the restarted buffer advances from the rebased chart position");
  }
}

void testRunningMidBufferStopAndRateTransitionDoesNotJump() {
  for (const int percent : {50, 200}) {
    Stopwatch stopwatch;
    auto control = std::make_shared<FactoryControl>();
    AudioWrapper wrapper(&stopwatch,
                         std::make_unique<FakeConfigurableFactory>(control));
    std::string error;
    require(wrapper.stopSounds().success,
            "running transition fixture drains its initial stream");
    require(wrapper.restart({.sampleRate = 48000}, error),
            "running transition fixture starts at 48 kHz");
    require(wrapper.stopSounds().success &&
                wrapper.setPlaybackRate({.percent = 100}, error) &&
                wrapper.startDevice().success,
            "running transition fixture starts at 100 percent");

    stopwatch.start();
    std::vector<std::int16_t> output(48'000 * 2);
    control->renderCallback(output.data(), 48'000, 2, control->renderUserData);
    auto *callbackData = static_cast<UserData *>(control->renderUserData);
    const long long wallNow =
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count();
    callbackData->audioClockAnchorWallMicros->store(wallNow - 250'000);
    const long long beforeStopMicros = wrapper.getTimeMicros();
    require(beforeStopMicros >= 240'000 && beforeStopMicros <= 260'000,
            "running transition fixture observes a mid-buffer position");

    require(wrapper.stopSounds().success &&
                wrapper.setPlaybackRate({.percent = percent}, error),
            "running transition drains before selecting its new rate");
    const long long rebasedMicros = wrapper.getTimeMicros();
    require(rebasedMicros >= beforeStopMicros &&
                rebasedMicros - beforeStopMicros <= 20'000,
            "running-to-stopped rate mutation preserves the interpolated "
            "position instead of jumping to the submitted buffer end");
    require(wrapper.startDevice().success,
            "running transition fixture restarts after rate mutation");

    control->renderCallback(output.data(), 48'000, 2, control->renderUserData);
    control->renderCallback(output.data(), 1, 2, control->renderUserData);
    stopwatch.pause();
    const long long expected =
        rebasedMicros + (percent == 50 ? 500'000 : 2'000'000);
    require(wrapper.getTimeMicros() == expected,
            "running transition advances one new-rate second from its "
            "captured position");
  }
}

void testApplicationSuspensionSilencesEveryBusWithoutConsumingPcm() {
  for (const auto bus : {audio::Bus::System, audio::Bus::Bgm,
                         audio::Bus::Keysound}) {
    Stopwatch stopwatch;
    auto control = std::make_shared<FactoryControl>();
    AudioWrapper wrapper(&stopwatch,
                         std::make_unique<FakeConfigurableFactory>(control));
    if (bus != audio::Bus::System) stopwatch.start();
    const path_t sound = PATH("application-suspension.wav");
    std::vector<short> pcm(64, 6000);
    std::fill(pcm.begin() + 8, pcm.end(), 12000);
    require(wrapper.loadGeneratedSound(sound, std::move(pcm), 1, 44100) &&
                wrapper.playSound(sound, bus),
            "application suspension fixture loads and starts a voice");
    std::array<std::int16_t, 16> output{};
    control->renderCallback(output.data(), 8, 2, control->renderUserData);
    const auto firstSample = output[0];
    require(firstSample > 0, "foreground voice is audible before suspension");
    auto *data = static_cast<UserData *>(control->renderUserData);
    const auto frames = data->audioClockFrameCursor->load();
    wrapper.setApplicationSuspended(true);
    wrapper.setApplicationSuspended(true);
    for (int callback = 0; callback < 16; ++callback) {
      output.fill(100);
      control->renderCallback(output.data(), 8, 2, control->renderUserData);
      require(std::ranges::all_of(output, [](auto sample) { return sample == 0; }),
              "background callbacks silence System, Bgm, and Keysound buses");
    }
    require(data->audioClockFrameCursor->load() == frames,
            "background callbacks do not advance the chart audio clock");
    wrapper.setApplicationSuspended(false);
    control->renderCallback(output.data(), 8, 2, control->renderUserData);
    require(std::abs(output[0] - firstSample * 2) <= 2,
            "foreground resumes at the retained PCM cursor instead of consuming the tail");
  }
}

void testBackgroundGameplayKeepsClockRunningAndPreservesExplicitPause() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  stopwatch.start();
  const path_t sound = PATH("background-gameplay.wav");
  require(wrapper.loadGeneratedSound(sound, std::vector<short>(4096, 6000), 1,
                                     44100) &&
              wrapper.playSound(sound, audio::Bus::Bgm),
          "background gameplay fixture starts chart audio");
  std::array<std::int16_t, 16> output{};
  auto *data = static_cast<UserData *>(control->renderUserData);
  const auto frames = data->audioClockFrameCursor->load();
  // Gameplay opts out of application suspension; the renderer can remain off.
  wrapper.setApplicationSuspended(false);
  for (int callback = 0; callback < 16; ++callback) {
    control->renderCallback(output.data(), 8, 2, control->renderUserData);
    require(output[0] != 0, "background chart PCM stays audible");
  }
  require(data->audioClockFrameCursor->load() > frames,
          "background chart audio callbacks advance the gameplay clock");
  wrapper.pauseClock();
  const auto pausedFrames = data->audioClockFrameCursor->load();
  wrapper.setApplicationSuspended(true);
  wrapper.setApplicationSuspended(false);
  control->renderCallback(output.data(), 8, 2, control->renderUserData);
  require(wrapper.isClockPaused() &&
              data->audioClockFrameCursor->load() == pausedFrames,
          "foregrounding never resumes an explicit clock pause");
}

void testApplicationSuspensionKeepsNewVoicesSilentAndDrainsStops() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  const path_t sound = PATH("background-submission.wav");
  require(wrapper.loadGeneratedSound(sound, std::vector<short>(64, 6000), 1,
                                     44100), "background submission fixture loads");
  wrapper.setApplicationSuspended(true);
  require(wrapper.playSound(sound, audio::Bus::System),
          "a worker can submit a sound while the app is suspended");
  std::array<std::int16_t, 16> output{};
  control->renderCallback(output.data(), 8, 2, control->renderUserData);
  require(std::ranges::all_of(output, [](auto sample) { return sample == 0; }),
          "newly submitted System voices cannot bypass application suspension");
  auto *data = static_cast<UserData *>(control->renderUserData);
  require(data->callbackState->playingSoundCount == 1,
          "the suspended callback retains the submitted voice");
  require(audio::playback::EnqueueCommand(
              *data->callbackState, {.type = AudioCommandType::StopAll}),
          "stop command is accepted during suspension");
  control->renderCallback(output.data(), 8, 2, control->renderUserData);
  require(data->callbackState->playingSoundCount == 0,
          "suspended callbacks drain control commands without waiting for foreground");
  wrapper.setApplicationSuspended(false);
  control->renderCallback(output.data(), 8, 2, control->renderUserData);
  require(std::ranges::all_of(output, [](auto sample) { return sample == 0; }),
          "a voice stopped in background does not return on foreground");
}

void testMonoAudioFoldsFinalOutputAndCanReturnToStereo() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  const path_t sound = PATH("mono-output");
  const std::array<short, 10> frames{
      12000, 4000, 0, 16000, -12000, 4000, 16000, -16000, 16000, 16000};
  std::vector<short> pcm;
  for (int i = 0; i < 4; ++i) pcm.insert(pcm.end(), frames.begin(), frames.end());
  require(wrapper.loadGeneratedSound(sound, std::move(pcm), 2, 44100) &&
              wrapper.playSound(sound, audio::Bus::System),
          "asymmetric stereo fixture plays through the production mixer");
  const auto render = [&] {
    std::array<std::int16_t, 10> output{};
    control->renderCallback(output.data(), 5, 2, control->renderUserData);
    return output;
  };
  const auto stereo = render();
  require(stereo[0] > stereo[1] && stereo[2] == 0 && stereo[3] > 0,
          "default output preserves stereo separation");
  wrapper.setMonoAudio(true);
  const auto mono = render();
  for (size_t i = 0; i < mono.size(); i += 2) {
    require(mono[i] == mono[i + 1], "mono sends identical samples to both ears");
    require(std::abs(mono[i] - (stereo[i] + stereo[i + 1]) / 2) <= 1,
            "mono averages both channels without doubling their level");
  }
  require(mono[2] > 0 && mono[6] == 0 && mono[8] == stereo[8],
          "mono includes right-only audio, cancels opposite phase, and preserves centered audio");
  wrapper.setMonoAudio(false);
  require(render() == stereo, "disabling mono restores the original stereo samples live");
}

void testSettingsToneIsAudibleWithoutStartingGameplayClock() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  const path_t sound = PATH("settings-tone");
  require(wrapper.loadGeneratedSound(sound, std::vector<short>(44100, 16000),
                                     1, 44100),
          "settings tone fixture loads PCM");
  require(wrapper.playSound(
              sound, audioBusForJukeboxSource(JukeboxAudioSource::SettingsTestTone)),
          "settings tone submission succeeds");
  std::array<std::int16_t, 16> output{};
  control->renderCallback(output.data(), 8, 2, control->renderUserData);
  require(std::ranges::any_of(output, [](auto sample) { return sample != 0; }),
          "settings tone produces audio with the gameplay clock stopped");
  require(!stopwatch.isRunning() && wrapper.getTimeMicros() == 0,
          "settings tone does not start or advance the gameplay clock");
  const auto fullVolume = output[0];
  require(wrapper.stopSounds().success, "previous tone stops");
  require(wrapper.playSound(
              sound, audioBusForJukeboxSource(JukeboxAudioSource::SettingsTestTone),
              0, audio::EffectiveGain(audio::Bus::Keysound,
                                     {.master = 0.5F, .bgm = 0.0F,
                                      .keysound = 0.5F})),
          "settings tone accepts the master and keysound gain");
  control->renderCallback(output.data(), 8, 2, control->renderUserData);
  require(output[0] > 0 && std::abs(output[0] * 4 - fullVolume) <= 4,
          "settings volume scales PCM independently of BGM volume");
  require(wrapper.stopSounds().success &&
              wrapper.playSound(sound, audio::Bus::System, 0, 0.0F),
          "muted settings tone submits");
  control->renderCallback(output.data(), 8, 2, control->renderUserData);
  require(std::ranges::all_of(output, [](auto sample) { return sample == 0; }),
          "muted settings volume produces silence");
}

void testStoppedClockStillMixesSystemSoundWhileBgmStaysSilent() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  require(wrapper.stopSounds().success &&
              wrapper.startDevice().success,
          "stopped-clock fixture begins with a started device");

  // Load a system-bus voice and enqueue it while the gameplay clock is
  // stopped. The select screen never starts the clock, so before this fix the
  // callback discarded every System voice to silence.
  const path_t systemSound = PATH("stopped-clock-system");
  require(wrapper.loadGeneratedSound(systemSound,
                                     std::vector<short>(44100, 123), 1, 44100),
          "system voice loads for the stopped-clock fixture");
  require(wrapper.playSound(systemSound, audio::Bus::System),
          "system voice enqueues while the gameplay clock is stopped");

  std::vector<std::int16_t> output(512 * 2, 0);
  control->renderCallback(output.data(), 512, 2, control->renderUserData);
  bool anyNonZero = false;
  for (const auto sample : output) {
    if (sample != 0) {
      anyNonZero = true;
      break;
    }
  }
  require(anyNonZero,
          "bus System output is audible while the gameplay clock is stopped");

  // A pure Bgm voice must stay silent with the clock stopped (gameplay pause).
  // Use a fresh wrapper so the looping System voice from above cannot leak into
  // the Bgm-only assertion.
  Stopwatch bgmStopwatch;
  auto bgmControl = std::make_shared<FactoryControl>();
  AudioWrapper bgmWrapper(
      &bgmStopwatch,
      std::make_unique<FakeConfigurableFactory>(bgmControl));
  require(bgmWrapper.stopSounds().success &&
              bgmWrapper.startDevice().success,
          "stopped-clock bgm wrapper begins with a started device");
  const path_t bgm = PATH("stopped-clock-bgm");
  require(bgmWrapper.loadGeneratedSound(bgm, std::vector<short>(44100, 123), 1,
                                        44100) &&
              bgmWrapper.playSound(bgm, audio::Bus::Bgm),
          "bgm voice loads for the stopped-clock fixture");
  std::vector<std::int16_t> bgmOutput(512 * 2, 0);
  bgmControl->renderCallback(bgmOutput.data(), 512, 2,
                             bgmControl->renderUserData);
  bool bgmNonZero = false;
  for (const auto sample : bgmOutput) {
    if (sample != 0) {
      bgmNonZero = true;
      break;
    }
  }
  require(!bgmNonZero,
          "bus Bgm stays silent while the gameplay clock is stopped");
}

void testWallInterpolationUsesTheRatePublishedWithItsAnchor() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  auto *callbackData = static_cast<UserData *>(control->renderUserData);
  require(callbackData != nullptr &&
              callbackData->audioClockAnchorRatePercent != nullptr,
          "callback data publishes an anchor-associated playback rate");

  const long long wallNow =
      std::chrono::duration_cast<std::chrono::microseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count();
  callbackData->audioClockAnchorMicros->store(1'000'000);
  callbackData->audioClockAnchorEndMicros->store(2'000'000);
  callbackData->audioClockAnchorWallMicros->store(wallNow - 100'000);
  callbackData->audioClockAnchorRatePercent->store(50);
  callbackData->playbackRate->store({.percent = 200});
  stopwatch.start();
  const long long interpolated = wrapper.getTimeMicros();
  stopwatch.pause();
  require(interpolated >= 1'045'000 && interpolated <= 1'065'000,
          "wall interpolation uses the callback anchor's 50 percent rate");
}

void testClockAnchorReaderWaitsForACompleteGeneration() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  auto *callbackData = static_cast<UserData *>(control->renderUserData);
  require(callbackData != nullptr &&
              callbackData->audioClockAnchorSequence != nullptr,
          "callback data exposes the clock-anchor publication generation");

  const std::uint64_t previousGeneration =
      callbackData->audioClockAnchorSequence->fetch_add(
          1, std::memory_order_acq_rel);
  require((previousGeneration & 1U) == 0,
          "clock-anchor fixture begins from a complete generation");
  auto reader =
      std::async(std::launch::async, [&] { return wrapper.getTimeMicros(); });
  require(reader.wait_for(20ms) == std::future_status::timeout,
          "clock reader retries while an anchor generation is incomplete");

  callbackData->audioClockAnchorMicros->store(777'777,
                                              std::memory_order_relaxed);
  callbackData->audioClockAnchorWallMicros->store(0, std::memory_order_relaxed);
  callbackData->audioClockAnchorEndMicros->store(888'888,
                                                 std::memory_order_relaxed);
  callbackData->audioClockAnchorRatePercent->store(50,
                                                   std::memory_order_relaxed);
  callbackData->audioClockAnchorSequence->fetch_add(1,
                                                    std::memory_order_release);

  require(reader.wait_for(1s) == std::future_status::ready &&
              reader.get() == 777'777,
          "clock reader returns the tuple only after its generation completes");
}

void testNativeTimestampClampsToPublishedAudioBuffer() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  auto *callbackData = static_cast<UserData *>(control->renderUserData);
  require(callbackData != nullptr, "native timestamp fixture has clock data");

  callbackData->audioClockAnchorMicros->store(1'000'000,
                                              std::memory_order_relaxed);
  callbackData->audioClockAnchorWallMicros->store(5'000'000,
                                                  std::memory_order_relaxed);
  callbackData->audioClockAnchorEndMicros->store(1'010'000,
                                                 std::memory_order_relaxed);
  callbackData->audioClockAnchorRatePercent->store(50,
                                                   std::memory_order_relaxed);

  const auto mapped = wrapper.songTimeMicrosAtSteadyMicros(5'200'000);
  require(mapped.has_value() && *mapped == 1'010'000,
          "native input time cannot advance beyond rendered audio");
  const auto olderInput = wrapper.songTimeMicrosAtSteadyMicros(4'800'000);
  require(olderInput.has_value() && *olderInput == 900'000,
          "an older native input retains its age before the current anchor");
}

void testConfigurableWrapperReleasesOldStreamBeforeOpenAndRollback() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  control->rejectConcurrentStreams = true;
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  require(control->liveStreams == 1,
          "initial construction owns exactly one configurable stream");

  require(wrapper.stopSounds().success,
          "single-stream fixture drains before reconfiguration");
  std::string error;
  require(
      wrapper.restart(
          {.deviceId = "usb", .sampleRate = 48000, .bufferFrames = 64}, error),
      "restart releases the stopped working stream before candidate open");
  require(control->liveStreams == 1 &&
              wrapper.runtimeState().request.deviceId == "usb",
          "successful replacement owns only the candidate stream");

  const audio::RuntimeState previous = wrapper.runtimeState();
  require(wrapper.stopSounds().success,
          "replacement drains before a candidate open failure");
  control->openResults = {false};
  require(!wrapper.restart(
              {.deviceId = "default", .sampleRate = 44100, .bufferFrames = 128},
              error),
          "candidate open failure remains visible to the transaction");
  require(control->liveStreams == 0,
          "failed open leaves the released device available for rollback");
  require(wrapper.restore(previous, error),
          "rollback reopens the previous request after an open failure");
  require(control->liveStreams == 1 &&
              wrapper.runtimeState().request == previous.request,
          "open-failure rollback restores exactly one working stream");

  require(wrapper.stopSounds().success,
          "replacement drains before a candidate start failure");
  control->startResults = {false};
  require(!wrapper.restart(
              {.deviceId = "default", .sampleRate = 44100, .bufferFrames = 128},
              error),
          "candidate start failure remains visible to the transaction");
  require(control->liveStreams == 0,
          "failed candidate closes before rollback reopens the old request");
  require(wrapper.restore(previous, error),
          "rollback reopens the previous request under one-stream ownership");
  require(control->liveStreams == 1 &&
              wrapper.runtimeState().request == previous.request,
          "rollback leaves exactly one restored working stream");
}

void testBufferCapabilitySelectionUsesCachedNativeLimits() {
  constexpr std::array<std::uint32_t, 7> candidates{0,   64,   128, 256,
                                                    512, 1024, 2048};

  require(audio::SelectPortAudioBufferFrameOptions(candidates, std::nullopt) ==
              std::vector<std::uint32_t>(candidates.begin(), candidates.end()),
          "generic PortAudio devices expose request choices without opening "
          "probe streams");
  require(audio::SelectPortAudioBufferFrameOptions(
              candidates,
              audio::NativeBufferFrameLimits{.minimum = 256,
                                             .maximum = 256,
                                             .preferred = 256,
                                             .granularity = 0}) ==
              std::vector<std::uint32_t>({0, 64, 128, 256}),
          "fixed-size ASIO metadata keeps only requests that divide the "
          "native buffer");
  require(audio::SelectPortAudioBufferFrameOptions(
              candidates,
              audio::NativeBufferFrameLimits{.minimum = 128,
                                             .maximum = 512,
                                             .preferred = 256,
                                             .granularity = -1}) ==
              std::vector<std::uint32_t>({0, 64, 128, 256, 512}),
          "power-of-two ASIO metadata filters requests without creating a "
          "device stream");
}

void testConfigurableWrapperRecoversFromAuthoritativeExternalStop() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  control->events.clear();
  control->authoritativeState = audio::playback::BackendRunState::Stopped;

  const auto restarted = wrapper.startDevice();

  require(restarted.success,
          "authoritatively stopped stream can be restarted after device loss");
  require(control->events == std::vector<std::string>{"start:"},
          "wrapper consults native run state instead of a stale started flag");
  require(control->authoritativeState ==
              audio::playback::BackendRunState::Running,
          "successful recovery republishes the authoritative running state");
}

void testSoundSubmissionsRecoverFromAuthoritativeExternalStop() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  const path_t sound = PATH("authoritative-submission-recovery");
  require(wrapper.loadGeneratedSound(sound, {100, 200, 300, 400}, 1, 44100),
          "submission recovery fixture retains production PCM");

  control->events.clear();
  control->authoritativeState = audio::playback::BackendRunState::Stopped;
  require(wrapper.playSound(sound, audio::Bus::Bgm),
          "playSound recovers an authoritatively stopped stream");
  require(control->events == std::vector<std::string>{"start:"} &&
              control->authoritativeState ==
                  audio::playback::BackendRunState::Running,
          "playSound observes and restarts the native stream before submit");

  control->events.clear();
  control->authoritativeState = audio::playback::BackendRunState::Stopped;
  require(wrapper.scheduleSound(sound, audio::Bus::Keysound, 123456),
          "scheduleSound recovers an authoritatively stopped stream");
  require(
      control->events == std::vector<std::string>{"start:"} &&
          control->authoritativeState ==
              audio::playback::BackendRunState::Running,
      "scheduleSound observes and restarts the native stream before submit");
}

void testRealtimeKeysoundHandleCommitsWithoutLookupOrLifecycleWork() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  const path_t sound = PATH("realtime-keysound");
  require(wrapper.loadGeneratedSound(sound, {16384, 16384, 16384, 16384}, 1,
                                     44100),
          "realtime fixture retains production PCM");

  const auto handle = wrapper.resolveRealtimeSound(sound);
  require(handle.has_value() && handle->valid(),
          "chart setup pre-resolves a stable realtime sound handle");
  require(!wrapper.resolveRealtimeSound(PATH("missing-realtime-sound"))
               .has_value(),
          "missing chart sounds fail during setup, not on the input path");

  const auto reservation = wrapper.tryReserveRealtimeSoundCommand();
  require(reservation.has_value(),
          "the gameplay transaction reserves audio capacity first");
  require(wrapper.commitRealtimeKeysound(*reservation, *handle),
          "the pre-resolved handle commits into its reserved slot");

  require(control->renderCallback != nullptr &&
              control->renderUserData != nullptr,
          "realtime fixture exposes the production callback");
  stopwatch.start();
  std::array<std::int16_t, 8> output{};
  control->renderCallback(output.data(), 4, 2, control->renderUserData);
  stopwatch.pause();
  require(std::ranges::any_of(output, [](std::int16_t sample) {
            return sample != 0;
          }),
          "the next audio callback renders the committed realtime keysound");
}

void testRealtimeReservationExcludesLifecycleResetUntilCommit() {
  Stopwatch stopwatch;
  auto control = std::make_shared<BackendControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<GatedBackend>(control));
  const path_t sound = PATH("realtime-lifecycle-gate");
  require(wrapper.loadGeneratedSound(sound, {100, 200, 300, 400}, 1, 44100),
          "lifecycle-gate fixture retains PCM");
  const auto handle = wrapper.resolveRealtimeSound(sound);
  const auto reservation = wrapper.tryReserveRealtimeSoundCommand();
  require(handle.has_value() && reservation.has_value(),
          "lifecycle-gate fixture reserves a realtime transaction");

  auto stopFuture = std::async(std::launch::async,
                               [&wrapper] { return wrapper.stopSounds(); });
  require(stopFuture.wait_for(20ms) == std::future_status::timeout,
          "backend lifecycle reset waits for the reserved transaction");
  require(wrapper.commitRealtimeKeysound(*reservation, *handle),
          "reserved keysound commit remains valid while lifecycle waits");
  require(stopFuture.wait_for(2s) == std::future_status::ready &&
              stopFuture.get().success,
          "lifecycle reset continues after the transaction commits");
}

void testRealtimeReservationDoesNotContendOnUnrelatedLifecycleWork() {
  Stopwatch stopwatch;
  auto control = std::make_shared<BackendControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<GatedBackend>(control));
  const path_t sound = PATH("realtime-no-lifecycle-contention");
  require(wrapper.loadGeneratedSound(sound, {100, 200, 300, 400}, 1, 44100),
          "realtime contention fixture retains PCM");
  const auto handle = wrapper.resolveRealtimeSound(sound);
  require(handle.has_value(), "realtime contention fixture resolves a handle");

  {
    std::lock_guard lock(control->mutex);
    control->blockObserve = true;
    control->observeEntered = false;
    control->releaseObserve = false;
  }
  auto ordinarySubmission = std::async(
      std::launch::async,
      [&wrapper, &sound] { return wrapper.playSound(sound, audio::Bus::Bgm); });
  {
    std::unique_lock lock(control->mutex);
    require(control->condition.wait_for(
                lock, 2s, [&] { return control->observeEntered; }),
            "ordinary lifecycle work holds its mutex for the fixture");
  }

  const auto reservation = wrapper.tryReserveRealtimeSoundCommand();
  {
    std::lock_guard lock(control->mutex);
    control->releaseObserve = true;
  }
  control->condition.notify_all();
  require(ordinarySubmission.get(), "ordinary submission completes");
  require(reservation.has_value(),
          "realtime audio capacity remains available without taking the "
          "lifecycle mutex");
  require(wrapper.commitRealtimeKeysound(*reservation, *handle),
          "lock-free reservation still commits the matching keysound");
}

void testConvertedCacheHandoffPreservesOriginalDuration() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch, std::make_unique<FakeConfigurableFactory>(control));
  audio::DecodedAssetCache::DecodedSound converted;
  converted.info.channels = 1;
  converted.info.samplerate = 48000;
  converted.info.frames = 5;
  converted.pcm = {100, 200, 300, 400, 400};
  converted.originalPcm = false;
  converted.durationFrames = 4;
  converted.durationSampleRate = 44100;
  std::atomic_bool cancelled = false;
  require(wrapper.loadPreparedSound(PATH("converted-cache"), converted, cancelled),
          "load output-only cached PCM at another rate");
  const auto retained = wrapper.decodedSoundSnapshot(PATH("converted-cache"));
  require(retained && retained->info.samplerate == 44100 && retained->pcm.size() == 4 &&
              retained->durationFrames == 4 && retained->durationSampleRate == 44100,
          "cross-rate cache handoff must not add a rounded tail frame");
}

void testPreviewFileLimitsAndLiveMaster() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch, std::make_unique<FakeConfigurableFactory>(control));
  std::atomic_bool cancelled = false;
  const auto preview = PATH("dedicated-preview.wav");
  const auto bgm = PATH("select.wav");
  for (const auto &path : {preview, bgm})
    require(wrapper.loadGeneratedSound(path, std::vector<short>(64, 16000), 1, 44100),
            "prepare deterministic preview samples");
  MusicSelectPreviewFilePlayer player(&wrapper, bgm);
  require(!player.play(PATH("empty-preview.wav"), true, cancelled), "zero frames trigger fallback");
  require(resampling_test::previewOutputLimit == audio::DecodedAssetCache::kMaximumPcmAssetBytes / sizeof(short),
          "the preview caps output PCM before resampling");
  require(player.play(PATH("silent-preview.wav"), true, cancelled), "digital silence is playable");
  const auto master = [&](float value) {
    wrapper.setVolumes(audio::Volumes{.master = value, .bgm = 0, .keysound = 0});
  };
  const auto sample = [&] {
    std::array<short, 128> output{};
    control->renderCallback(output.data(), 64, 2, control->renderUserData);
    return output.front();
  };
  master(0.0F);
  require(player.play(preview, true, cancelled) && sample() == 0, "dedicated file starts muted");
  master(0.5F);
  require(std::abs(sample() - 7200) <= 2, "live master applies once at half volume");
  master(1.0F);
  require(std::abs(sample() - 14400) <= 2, "master follows changes while file playback continues");
  master(0.0F);
  require(sample() == 0, "already playing file mutes");
  require(player.play(bgm, true, cancelled) && std::abs(sample() - 14400) <= 2,
          "default SELECT BGM retains its existing explicit gain policy");
}

void testPreviewFileMetersAudibleOutputAndRetiresOldSelection() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  const path_t path = PATH("metered-preview.ogg");
  std::vector<short> tone(4410);
  for (std::size_t i = 0; i < tone.size(); ++i)
    tone[i] = static_cast<short>(16384 * std::sin(2 * 3.141592653589793 * i / 100));
  require(wrapper.loadGeneratedSound(path, tone, 1, 44100), "retain preview test tone");
  MusicSelectPreviewFilePlayer player(&wrapper, {}, true);
  std::atomic_bool cancelled = false;
  std::array<short, 8192> output{};
  const auto render = [&] {
    control->renderCallback(output.data(), 4096, 2, control->renderUserData);
  };
  require(player.play(std::filesystem::path(path), true, cancelled, {}, 0.5F),
          "preview file starts through the shared skin sound player");
  require(player.outputLevel() == 0, "new file has no meter before its first rendered output");
  render();
  require(player.outputLevel() > 0.158F && player.outputLevel() < 0.161F,
          "file meter includes half gain and mixer headroom without starting the chart clock");
  const auto spectrum = player.outputSpectrum();
  require(*std::max_element(spectrum.begin(), spectrum.end()) > 0.5F,
          "preview file feeds the existing spectrum analyzer");
  player.stopCurrent();
  require(player.outputLevel() == 0 && player.outputSpectrum() == audio::Spectrum{},
          "stop hides the old selection immediately, even before another callback");
  require(player.play(std::filesystem::path(path), true, cancelled, {}, 0), "start muted file");
  require(player.outputLevel() == 0 && player.outputSpectrum() == audio::Spectrum{},
          "new playback cannot reuse a previous generation's meter");
  render();
  require(player.outputLevel() == 0 && player.outputSpectrum() == audio::Spectrum{},
          "mute produces neither pulse nor stale spectrum");
  player.stopCurrent();
  require(player.play(std::filesystem::path(path), true, cancelled), "restart audible file");
  render();
  require(player.outputLevel() > 0.317F && player.outputLevel() < 0.320F, "full-gain file updates the meter");
  wrapper.setApplicationSuspended(true);
  render();
  require(player.outputLevel() == 0 && player.outputSpectrum() == audio::Spectrum{},
          "suspended callback publishes silence instead of a frozen pulse");
}

void testLuaSkinProductionAdapterPreservesUnrelatedAudioOwnership() {
  WrapperFixture fixture;
  const path_t skinPath = PATH("skin-adapter-sound.ogg");
  const path_t retainedPath = PATH("skin-adapter-retained");
  fixture.load(skinPath);
  fixture.load(retainedPath);
  float systemVolume = 0.3F;
  auto backend = skin::createLuaSkinApplicationAudioBackend(
      *fixture.wrapper, [&systemVolume] { return systemVolume; });
  auto secondSessionBackend = skin::createLuaSkinApplicationAudioBackend(
      *fixture.wrapper, [&systemVolume] { return systemVolume; });
  require(backend != nullptr && backend->systemVolume() == 0.3F,
          "production adapter reads the current application system volume");
  require(!backend->load(std::filesystem::path(PATH("missing-device-audio")), {})
               .has_value(),
          "production adapter fails closed when the decoder-backed sound is genuinely unavailable");

  const auto firstIdentity = backend->load(std::filesystem::path(skinPath), {});
  const auto secondIdentity =
      secondSessionBackend->load(std::filesystem::path(skinPath), {});
  require(firstIdentity.has_value() && secondIdentity.has_value(),
          "two skin sessions load private same-path identities");
  backend->play(*firstIdentity, 0.6F, true);
  secondSessionBackend->play(*secondIdentity, 0.4F, true);
  const int stopsBefore = fixture.control->stopCalls.load();
  const int startsBefore = fixture.control->startCalls.load();
  backend->stop(*firstIdentity);
  require(fixture.wrapper->getSoundDurationMicros(skinPath).has_value() &&
              fixture.wrapper->getSoundDurationMicros(retainedPath).has_value() &&
              fixture.control->stopCalls.load() == stopsBefore &&
              fixture.control->startCalls.load() == startsBefore,
          "selective stop retains shared chart audio without cycling the device");
  backend->dispose(*firstIdentity);
  secondSessionBackend->dispose(*secondIdentity);
  require(fixture.wrapper->getSoundDurationMicros(skinPath).has_value() &&
              fixture.wrapper->getSoundDurationMicros(retainedPath).has_value() &&
              fixture.wrapper->playSound(skinPath, audio::Bus::Keysound) &&
              fixture.wrapper->playSound(retainedPath, audio::Bus::Bgm) &&
              fixture.control->stopCalls.load() == stopsBefore &&
              fixture.control->startCalls.load() == startsBefore,
          "selective dispose releases private voices without mutating same-path "
          "keysound or unrelated BGM ownership");
}

void testReplayLuaAudioBackendIsExplicitlyNoOutputAndCancellable() {
  auto backend = skin::createLuaSkinNoOutputAudioBackend();
  require(backend != nullptr && backend->systemVolume() == 0.0F,
          "replay Lua audio backend advertises explicit no-output volume");
  const auto identity = backend->load(PATH("replay-skin-sound.ogg"), {});
  require(identity.has_value(),
          "no-output replay backend preserves skin identity semantics");
  backend->play(*identity, 1.0F, true);
  backend->stop(*identity);
  backend->dispose(*identity);
  std::stop_source cancelled;
  cancelled.request_stop();
  require(!backend->load(PATH("cancelled-replay-sound.ogg"),
                         cancelled.get_token())
               .has_value(),
          "no-output replay backend honors its export session stop token");
}

void testLuaSkinRetirementWaitsForCallbackWhileChartClockContinues() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  const path_t sharedPath = PATH("callback-shared-skin-and-chart.ogg");
  require(wrapper.loadGeneratedSound(sharedPath,
                                     std::vector<short>(64, 12000), 1, 44100),
          "callback fixture retains same-path chart PCM");
  auto backend = skin::createLuaSkinApplicationAudioBackend(
      wrapper, [] { return 1.0F; },
      {.maximumIdentities = 2,
       .maximumEncodedBytes = 1024,
       .maximumDecodedBytes = 128});
  const auto identity = backend->load(std::filesystem::path(sharedPath), {});
  require(identity.has_value() &&
              wrapper.playSound(sharedPath, audio::Bus::Bgm),
          "callback fixture starts private skin and shared chart owners");
  backend->play(*identity, 0.5F, true);
  require(control->renderCallback != nullptr,
          "callback fixture exposes the running production mixer");

  stopwatch.start();
  std::array<std::int16_t, 8> first{};
  control->renderCallback(first.data(), 4, 2, control->renderUserData);
  const long long beforeStop = wrapper.getTimeMicros();
  control->events.clear();
  backend->dispose(*identity);
  require(!backend->load(std::filesystem::path(sharedPath), {}).has_value(),
          "disposed PCM remains quota-accounted until callback acknowledgement");

  std::array<std::int16_t, 8> second{};
  control->renderCallback(second.data(), 4, 2, control->renderUserData);
  const long long afterStop = wrapper.getTimeMicros();
  const auto replacement =
      backend->load(std::filesystem::path(sharedPath), {});
  stopwatch.pause();
  require(replacement.has_value() && afterStop > beforeStop &&
              std::ranges::any_of(second, [](std::int16_t sample) {
                return sample != 0;
              }) &&
              control->events.empty(),
          "callback acknowledgement releases private PCM while same-path BGM "
          "and the chart clock continue without device stop or restart");
}

void testLuaSkinDisposeRetriesAfterCommandQueueCapacityReturns() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  const path_t sharedPath = PATH("queue-full-shared-skin-and-chart.ogg");
  const path_t fillerPath = PATH("queue-full-filler.ogg");
  require(wrapper.loadGeneratedSound(sharedPath,
                                     std::vector<short>(64, 12000), 1, 44100) &&
              wrapper.loadGeneratedSound(fillerPath,
                                         std::vector<short>(4, 100), 1, 44100),
          "queue-full retirement fixture retains generated PCM");
  auto backend = skin::createLuaSkinApplicationAudioBackend(
      wrapper, [] { return 1.0F; },
      {.maximumIdentities = 1,
       .maximumEncodedBytes = 1024,
       .maximumDecodedBytes = 128});
  const auto identity = backend->load(std::filesystem::path(sharedPath), {});
  require(identity.has_value() &&
              wrapper.playSound(sharedPath, audio::Bus::Bgm),
          "queue-full retirement fixture starts private and chart owners");
  backend->play(*identity, 0.5F, true);
  std::array<std::int16_t, 8> first{};
  control->renderCallback(first.data(), 4, 2, control->renderUserData);

  std::size_t queued = 0;
  while (queued <= kAudioCommandQueueSize &&
         wrapper.playSound(fillerPath, audio::Bus::System)) {
    ++queued;
  }
  require(queued == kAudioCommandQueueSize,
          "queue-full retirement fixture exhausts callback command capacity");
  const std::size_t eventsBefore = control->events.size();
  backend->dispose(*identity);
  require(!backend->load(std::filesystem::path(sharedPath), {}).has_value(),
          "ordinary queue pressure retains disposed quota until the owner "
          "control is acknowledged");
  std::array<std::int16_t, 8> acknowledge{};
  control->renderCallback(acknowledge.data(), 4, 2,
                          control->renderUserData);
  const auto replacement =
      backend->load(std::filesystem::path(sharedPath), {});
  require(replacement.has_value(),
          "the reserved owner-control admission releases quota after callback "
          "acknowledgement");
  require(wrapper.getSoundDurationMicros(sharedPath).has_value() &&
              control->events.size() == eventsBefore,
          "queue-full retry preserves same-path chart ownership without a "
          "device stop or restart");
}

void testLuaSkinDisposeAcknowledgesWhileCallbackIsStopped() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  const path_t sharedPath = PATH("stopped-callback-shared-skin-and-chart.ogg");
  require(wrapper.loadGeneratedSound(sharedPath,
                                     std::vector<short>(64, 9000), 1, 44100),
          "stopped-callback retirement fixture retains generated PCM");
  auto backend = skin::createLuaSkinApplicationAudioBackend(
      wrapper, [] { return 1.0F; },
      {.maximumIdentities = 1,
       .maximumEncodedBytes = 1024,
       .maximumDecodedBytes = 128});
  const auto identity = backend->load(std::filesystem::path(sharedPath), {});
  require(identity.has_value() &&
              wrapper.playSound(sharedPath, audio::Bus::Bgm),
          "stopped-callback fixture starts private and chart owners");
  backend->play(*identity, 0.5F, true);
  std::array<std::int16_t, 8> first{};
  control->renderCallback(first.data(), 4, 2, control->renderUserData);

  control->authoritativeState = audio::playback::BackendRunState::Stopped;
  const std::size_t eventsBefore = control->events.size();
  backend->dispose(*identity);
  const auto replacement =
      backend->load(std::filesystem::path(sharedPath), {});
  require(replacement.has_value(),
          "authoritatively stopped callback retires and releases private PCM "
          "synchronously");
  require(wrapper.getSoundDurationMicros(sharedPath).has_value() &&
              control->events.size() == eventsBefore,
          "stopped callback cleanup preserves same-path chart ownership and "
          "does not cycle the device");
}

void testLuaSkinBackendTeardownRetriesQueueFullRetirement() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  const path_t sharedPath = PATH("teardown-shared-skin-and-chart.ogg");
  const path_t fillerPath = PATH("teardown-queue-filler.ogg");
  require(wrapper.loadGeneratedSound(sharedPath,
                                     std::vector<short>(64, 7000), 1, 44100) &&
              wrapper.loadGeneratedSound(fillerPath,
                                         std::vector<short>(4, 0), 1, 44100),
          "teardown retirement fixture retains generated PCM");
  auto backend = skin::createLuaSkinApplicationAudioBackend(
      wrapper, [] { return 1.0F; },
      {.maximumIdentities = 1,
       .maximumEncodedBytes = 1024,
       .maximumDecodedBytes = 128});
  const auto identity = backend->load(std::filesystem::path(sharedPath), {});
  require(identity.has_value() &&
              wrapper.playSound(sharedPath, audio::Bus::Bgm),
          "teardown fixture starts private and chart owners");
  backend->play(*identity, 0.5F, true);
  std::array<std::int16_t, 8> first{};
  control->renderCallback(first.data(), 4, 2, control->renderUserData);
  std::size_t queued = 0;
  while (queued <= kAudioCommandQueueSize &&
         wrapper.playSound(fillerPath, audio::Bus::System)) {
    ++queued;
  }
  require(queued == kAudioCommandQueueSize,
          "teardown fixture exhausts callback command capacity");
  const std::size_t eventsBefore = control->events.size();

  auto teardown = std::async(
      std::launch::async,
      [owned = std::move(backend)]() mutable { owned.reset(); });
  require(teardown.wait_for(2s) == std::future_status::ready,
          "backend teardown transfers owner work without waiting for ordinary "
          "callback capacity");
  teardown.get();
  auto replacementBackend = skin::createLuaSkinApplicationAudioBackend(
      wrapper, [] { return 1.0F; },
      {.maximumIdentities = 1,
       .maximumEncodedBytes = 1024,
       .maximumDecodedBytes = 128});
  require(!replacementBackend->load(std::filesystem::path(sharedPath), {})
               .has_value(),
          "transferred teardown retains private PCM until callback acknowledgement");
  std::array<std::int16_t, 8> drain{};
  control->renderCallback(drain.data(), 4, 2, control->renderUserData);
  require(replacementBackend->load(std::filesystem::path(sharedPath), {})
              .has_value() &&
              wrapper.getSoundDurationMicros(sharedPath).has_value() &&
              control->events.size() == eventsBefore,
          "teardown acknowledgement releases quota, preserves same-path chart "
          "ownership, and does not cycle the device");
}

void testLuaSkinStopSurvivesOrdinaryCommandQueuePressure() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  const path_t sharedPath = PATH("stop-queue-shared-skin-and-chart.ogg");
  const path_t fillerPath = PATH("stop-queue-filler.ogg");
  require(wrapper.loadGeneratedSound(sharedPath,
                                     std::vector<short>(64, 7000), 1, 44100) &&
              wrapper.loadGeneratedSound(fillerPath,
                                         std::vector<short>(4, 0), 1, 44100),
          "stop queue fixture retains generated PCM");
  auto backend = skin::createLuaSkinApplicationAudioBackend(
      wrapper, [] { return 1.0F; });
  const auto identity = backend->load(std::filesystem::path(sharedPath), {});
  require(identity.has_value() &&
              wrapper.playSound(sharedPath, audio::Bus::Bgm),
          "stop queue fixture starts private and chart owners");
  backend->play(*identity, 0.5F, true);
  stopwatch.start();
  std::array<std::int16_t, 8> before{};
  control->renderCallback(before.data(), 4, 2, control->renderUserData);
  std::size_t queued = 0;
  while (queued <= kAudioCommandQueueSize &&
         wrapper.playSound(fillerPath, audio::Bus::System)) {
    ++queued;
  }
  require(queued == kAudioCommandQueueSize,
          "stop queue fixture exhausts ordinary callback commands");
  const std::size_t eventsBefore = control->events.size();

  backend->stop(*identity);
  std::array<std::int16_t, 8> drain{};
  control->renderCallback(drain.data(), 4, 2, control->renderUserData);
  std::array<std::int16_t, 8> after{};
  control->renderCallback(after.data(), 4, 2, control->renderUserData);
  stopwatch.pause();
  require(after[0] != 0 && after[0] < before[0],
          "queue-full audio_stop removes the looping skin voice while the "
          "same-path chart voice continues");
  require(wrapper.getSoundDurationMicros(sharedPath).has_value() &&
              control->events.size() == eventsBefore,
          "queue-full audio_stop preserves chart ownership without cycling "
          "the device");
}

void testLuaSkinRepeatedStopCoalescesOwnerControlPressure() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  const path_t sharedPath = PATH("stop-retry-shared-skin-and-chart.ogg");
  const path_t fillerPath = PATH("stop-retry-control-filler.ogg");
  require(wrapper.loadGeneratedSound(sharedPath,
                                     std::vector<short>(64, 6500), 1, 44100) &&
              wrapper.loadGeneratedSound(fillerPath,
                                         std::vector<short>(4, 0), 1, 44100),
          "stop retry fixture retains generated PCM");
  auto backend = skin::createLuaSkinApplicationAudioBackend(
      wrapper, [] { return 1.0F; });
  const auto identity = backend->load(std::filesystem::path(sharedPath), {});
  std::atomic_bool cancelled = false;
  const auto filler = wrapper.loadSkinSound(
      fillerPath, cancelled, 1024, 1024 * 1024, {});
  require(identity.has_value() && filler.handle.has_value() &&
              wrapper.playSound(sharedPath, audio::Bus::Bgm),
          "stop retry fixture starts private and chart owners");
  backend->play(*identity, 0.5F, true);
  stopwatch.start();
  std::array<std::int16_t, 8> before{};
  control->renderCallback(before.data(), 4, 2, control->renderUserData);

  for (std::size_t attempt = 0;
       attempt < kOwnerControlCommandQueueSize + 16; ++attempt) {
    require(wrapper.stopSkinSound(*filler.handle),
            "repeated stop requests coalesce behind one pending owner "
            "control");
  }
  backend->stop(*identity);
  std::array<std::int16_t, 8> drain{};
  control->renderCallback(drain.data(), 4, 2, control->renderUserData);
  std::array<std::int16_t, 8> after{};
  control->renderCallback(after.data(), 4, 2, control->renderUserData);
  stopwatch.pause();
  require(after[0] != 0 && after[0] < before[0],
          "coalesced owner pressure leaves capacity for a different skin "
          "identity stop");
}

void testLuaSkinOwnerControlPressureNeverInterruptsSharedDevice(
    audio::playback::BackendRunState teardownState) {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  const path_t sharedPath = PATH("owner-pressure-shared-chart.ogg");
  const path_t keysoundPath = PATH("owner-pressure-keysound.ogg");
  const path_t fillerPath = PATH("owner-pressure-filler.ogg");
  require(wrapper.loadGeneratedSound(sharedPath,
                                     std::vector<short>(64, 6000), 1, 44100) &&
              wrapper.loadGeneratedSound(keysoundPath,
                                         std::vector<short>(64, 3000), 1,
                                         44100) &&
              wrapper.loadGeneratedSound(fillerPath,
                                         std::vector<short>(4, 0), 1, 44100),
          "owner pressure fixture retains private, BGM, and keysound PCM");
  auto backend = skin::createLuaSkinApplicationAudioBackend(
      wrapper, [] { return 1.0F; },
      {.maximumIdentities = 1,
       .maximumEncodedBytes = 1024,
       .maximumDecodedBytes = 136});
  const auto identity = backend->load(std::filesystem::path(sharedPath), {});
  std::atomic_bool cancelled = false;
  const auto filler = wrapper.loadSkinSound(
      fillerPath, cancelled, 1024, 1024 * 1024, {});
  require(identity.has_value() && filler.handle.has_value() &&
              wrapper.playSound(sharedPath, audio::Bus::Bgm) &&
              wrapper.playSound(keysoundPath, audio::Bus::Keysound),
          "owner pressure fixture starts private and unrelated chart voices");
  backend->play(*identity, 0.5F, true);
  stopwatch.start();
  std::array<std::int16_t, 8> first{};
  control->renderCallback(first.data(), 4, 2, control->renderUserData);

  for (std::size_t attempt = 0;
       attempt < kOwnerControlCommandQueueSize; ++attempt) {
    require(wrapper.playSkinSound(*filler.handle, 0.1F, true) &&
                wrapper.stopSkinSound(*filler.handle),
            "alternating play/stop fills ordinary and owner-control admission "
            "without using the retirement reserve");
  }
  backend->stop(*identity);
  control->authoritativeState = teardownState;
  if (teardownState == audio::playback::BackendRunState::Unknown) {
    control->stopResults.push_front(false);
  }
  const std::size_t eventsBefore = control->events.size();

  auto teardown = std::async(
      std::launch::async,
      [owned = std::move(backend)]() mutable { owned.reset(); });
  require(teardown.wait_for(100ms) == std::future_status::ready,
          "owner-pressure teardown terminates for Running, Stopped, and "
          "Unknown backends");
  teardown.get();
  require(control->events.size() == eventsBefore,
          "owner-pressure teardown never stops or restarts the shared device");
  if (teardownState == audio::playback::BackendRunState::Running) {
    const auto realtimeReservation = wrapper.tryReserveRealtimeSoundCommand();
    require(realtimeReservation.has_value(),
            "running selective owner retirement leaves the realtime keysound "
            "gate open");
    wrapper.cancelRealtimeSoundCommand(*realtimeReservation);
  }

  auto replacement = skin::createLuaSkinApplicationAudioBackend(
      wrapper, [] { return 1.0F; },
      {.maximumIdentities = 1,
       .maximumEncodedBytes = 1024,
       .maximumDecodedBytes = 136});
  if (teardownState != audio::playback::BackendRunState::Stopped) {
    require(!replacement->load(std::filesystem::path(sharedPath), {})
                 .has_value(),
            "teardown retains private decoded quota until callback "
            "acknowledgement");
    control->authoritativeState = audio::playback::BackendRunState::Running;
    std::array<std::int16_t, 8> acknowledge{};
    control->renderCallback(acknowledge.data(), 4, 2,
                            control->renderUserData);
    require(acknowledge[0] != 0,
            "unrelated BGM and keysound output continue through owner "
            "retirement");
  }
  require(replacement->load(std::filesystem::path(sharedPath), {}).has_value(),
          "selective owner acknowledgement releases handle and decoded quota");
  if (teardownState == audio::playback::BackendRunState::Unknown) {
    control->stopResults.clear();
    control->stopResults.push_back(true);
  }
  stopwatch.pause();
}

void testLuaSkinUnknownBackendTeardownTransfersOwnerWithoutSpinning() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  const path_t sharedPath = PATH("unknown-teardown-shared-chart.ogg");
  const path_t fillerPath = PATH("unknown-teardown-filler.ogg");
  require(wrapper.loadGeneratedSound(sharedPath,
                                     std::vector<short>(64, 6000), 1, 44100) &&
              wrapper.loadGeneratedSound(fillerPath,
                                         std::vector<short>(4, 0), 1, 44100),
          "unknown teardown fixture retains generated PCM");
  auto backend = skin::createLuaSkinApplicationAudioBackend(
      wrapper, [] { return 1.0F; },
      {.maximumIdentities = 1,
       .maximumEncodedBytes = 1024,
       .maximumDecodedBytes = 128});
  const auto identity = backend->load(std::filesystem::path(sharedPath), {});
  require(identity.has_value() &&
              wrapper.playSound(sharedPath, audio::Bus::Keysound),
          "unknown teardown fixture starts private and chart owners");
  backend->play(*identity, 0.5F, true);
  std::array<std::int16_t, 8> before{};
  control->renderCallback(before.data(), 4, 2, control->renderUserData);
  std::size_t queued = 0;
  while (queued <= kAudioCommandQueueSize &&
         wrapper.playSound(fillerPath, audio::Bus::System)) {
    ++queued;
  }
  require(queued == kAudioCommandQueueSize,
          "unknown teardown fixture exhausts ordinary callback commands");
  control->authoritativeState = audio::playback::BackendRunState::Unknown;
  const std::size_t eventsBefore = control->events.size();

  auto teardown = std::async(
      std::launch::async,
      [owned = std::move(backend)]() mutable { owned.reset(); });
  const bool terminated =
      teardown.wait_for(100ms) == std::future_status::ready;
  if (!terminated) {
    control->authoritativeState = audio::playback::BackendRunState::Stopped;
  }
  teardown.wait();
  teardown.get();
  require(terminated,
          "unknown non-draining backend teardown transfers owner work without "
          "busy waiting for ordinary queue capacity");

  auto replacementBackend = skin::createLuaSkinApplicationAudioBackend(
      wrapper, [] { return 1.0F; },
      {.maximumIdentities = 1,
       .maximumEncodedBytes = 1024,
       .maximumDecodedBytes = 128});
  require(!replacementBackend->load(std::filesystem::path(sharedPath), {})
               .has_value(),
          "unknown teardown retains decoded storage until callback ownership "
          "is acknowledged");
  control->authoritativeState = audio::playback::BackendRunState::Running;
  std::array<std::int16_t, 8> acknowledge{};
  control->renderCallback(acknowledge.data(), 4, 2,
                          control->renderUserData);
  require(replacementBackend->load(std::filesystem::path(sharedPath), {})
              .has_value() &&
              wrapper.getSoundDurationMicros(sharedPath).has_value() &&
              control->events.size() == eventsBefore,
          "deferred unknown teardown acknowledgement releases quota, preserves "
          "same-path keysound ownership, and does not restart the device");
}

} // namespace

void testLongChartScheduleStartsAndAcceptsRealtimeKeysounds() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  const path_t path = PATH("long-chart-schedule");
  require(wrapper.loadGeneratedSound(path, {6000, 6000, 6000, 6000}, 1, 44100),
          "long chart fixture retains one reusable sound");
  require(wrapper.stopSounds().success, "chart staging drains the backend");
  constexpr std::size_t events = 65'540;
  constexpr long long intervalMicros = 60'000;
  auto &state = *static_cast<UserData *>(control->renderUserData)->callbackState;
  const std::unordered_map<int, path_t> paths{{1, path}, {2, PATH("unloaded")}};
  const std::array missing{ScheduledAudioEvent{.wav = 1}, ScheduledAudioEvent{.wav = 2}};
  require(!wrapper.stageScheduledSounds(missing, paths) && state.scheduledSoundCount == 0,
          "an unloaded mapped owner rejects the whole batch before staging");

  std::vector<ScheduledAudioEvent> schedule;
  schedule.reserve(events + 1);
  schedule.push_back({.wav = 99}); // Unmapped replay WAVs remain silent.
  for (std::size_t index = 0; index < events; ++index) {
    schedule.push_back({.timeMicros = static_cast<long long>(index) * intervalMicros,
                        .wav = 1});
  }
  schedule[2] = {.timeMicros = intervalMicros, .wav = 1,
                 .bus = audio::Bus::Keysound, .voiceId = 7};
  schedule[3] = {.timeMicros = intervalMicros, .wav = 1,
                 .bus = audio::Bus::Keysound, .voiceId = 7,
                 .setVoiceGain = true, .gain = 0.25F};
  const auto all = std::span(schedule);
  const auto *storage = state.scheduledSounds.get();
  constexpr std::size_t prefix = 65'534;
  const int before = control->observeCalls.load();
  require(wrapper.stageScheduledSounds(all.first(prefix + 1), paths) &&
              control->observeCalls == before + 1 && state.scheduledSoundCount == prefix,
          "one stopped-backend observation stages every mapped event in a chart batch");
  require(state.scheduledSounds[1].voiceId == 7 && !state.scheduledSounds[1].setVoiceGain &&
              state.scheduledSounds[2].bus == audio::Bus::Keysound &&
              state.scheduledSounds[2].voiceId == 7 && state.scheduledSounds[2].setVoiceGain &&
              state.scheduledSounds[2].gain == 0.25F,
          "same-time replay voice controls follow their keysound in authored order");
  const auto tail = all.subspan(prefix + 1);
  resampling_test::failAllocationBytes = 131'072 * sizeof(ScheduledSound);
  const bool staged = wrapper.stageScheduledSounds(tail, paths);
  const bool injected = resampling_test::failAllocationBytes == 0;
  resampling_test::failAllocationBytes = 0;
  require(injected && !staged && state.scheduledSoundCount == prefix &&
              state.scheduledSounds.get() == storage &&
              state.scheduledSounds[0].startMicros == 0,
          "failed growth preserves the old schedule without appending a partial tail");
  require(wrapper.stageScheduledSounds(tail, paths),
          "a chart over one hour stages every event beyond 65,536 entries");
  require(state.scheduledSoundCount == events &&
              state.scheduledSounds[events - 1].startMicros > 3'600'000'000LL,
          "complete long chart timing survives staging growth");
  require(wrapper.startDevice().success, "the complete long chart starts audio");
  wrapper.seekClock(0);
  stopwatch.start();
  std::array<std::int16_t, 8> output{};
  control->renderCallback(output.data(), 4, 2, control->renderUserData);
  require(state.scheduledSoundCount == events - 1 && output.front() != 0,
          "the first scheduled sound plays without losing later events");
  const auto sound = wrapper.resolveRealtimeSound(path);
  const auto reservation = wrapper.tryReserveRealtimeSoundCommand();
  require(sound && reservation && wrapper.commitRealtimeKeysound(*reservation, *sound),
          "the first touch can reserve and commit its keysound after startup");
  control->renderCallback(output.data(), 4, 2, control->renderUserData);
  require(output.front() != 0, "the first realtime keysound reaches audio output");
  // Jukebox seeking drains and restages only the remaining schedule.
  const long long tailMicros = state.scheduledSounds[state.scheduledSoundCount - 1].startMicros;
  require(wrapper.stopSounds().success &&
              wrapper.stageScheduledSound(path, audio::Bus::Bgm, tailMicros) &&
              wrapper.startDevice().success,
          "seeking restages the retained tail in the grown schedule storage");
  wrapper.seekClock(tailMicros);
  stopwatch.start();
  output.fill(0);
  control->renderCallback(output.data(), 4, 2, control->renderUserData);
  require(state.scheduledSoundCount == 0 && output.front() != 0,
          "the tail after one hour remains playable");
}

void testNativeOutputTimestampAnchorsPresentationWithoutMovingSchedule() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  require(control->timingCallback != nullptr,
          "native timing is connected before starting the stream");
  auto *data = static_cast<UserData *>(control->renderUserData);
  wrapper.seekClock(1'000'000);
  stopwatch.start();
  std::vector<short> output(882);
  control->timingCallback({.outputSteadyMicros = 5'000'000,
                          .outputTimestampKnown = true}, control->timingUserData);
  control->renderCallback(output.data(), 441, 2, control->renderUserData);
  require(data->audioClockAnchorWallMicros->load() == 5'000'000 &&
              data->audioClockAnchorMicros->load() == 1'000'000 &&
              data->audioClockFrameCursor->load() == 441,
          "native presentation time anchors the unchanged generated frame cursor");
  require(wrapper.songTimeMicrosAtSteadyMicros(4'995'000) == 995'000,
          "input before DAC presentation retains its real age");
  control->renderCallback(output.data(), 0, 2, control->renderUserData);
  require(data->audioClockAnchorWallMicros->load() == 5'000'000,
          "an empty callback does not replace the presentation anchor");
  control->renderCallback(output.data(), 441, 2, control->renderUserData);
  require(data->audioClockAnchorWallMicros->load() != 5'000'000 &&
              data->audioClockAnchorMicros->load() == 1'010'000,
          "missing native timing uses receipt time, never stale timing or an offset");
  stopwatch.pause();
}

void testNativePresentationHistoryPreservesInputAcrossOutputGaps() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  wrapper.seekClock(1'000'000);
  stopwatch.start();
  std::array<short, 882> output{};
  for (const long long wall : {5'000'000LL, 5'030'000LL, 5'040'000LL}) {
    control->timingCallback({.outputSteadyMicros = wall,
                            .outputTimestampKnown = true}, control->timingUserData);
    control->renderCallback(output.data(), 441, 2, control->renderUserData);
  }
  require(wrapper.songTimeMicrosAtSteadyMicros(5'005'000) == 1'005'000,
          "older input uses the actual rendered segment despite later callback jitter");
  require(wrapper.songTimeMicrosAtSteadyMicros(5'020'000) == 1'010'000,
          "a native output gap holds the previous segment end instead of rewinding");
  require(wrapper.songTimeMicrosAtSteadyMicros(5'032'000) == 1'012'000 &&
              wrapper.songTimeMicrosAtSteadyMicros(5'045'000) == 1'025'000 &&
              wrapper.songTimeMicrosAtSteadyMicros(6'000'000) == 1'030'000,
          "multiple queued native segments retain their own presentation intervals");
  wrapper.seekClock(2'000'000);
  auto *data = static_cast<UserData *>(control->renderUserData);
  require(wrapper.songTimeMicrosAtSteadyMicros(
              data->audioClockAnchorWallMicros->load()) == 2'000'000,
          "seek invalidates every native segment from the previous timeline");
  stopwatch.pause();
}

void testNativePresentationClockDoesNotRewindDuringAnOutputGap() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  wrapper.seekClock(1'000'000);
  stopwatch.start();
  std::array<short, 882> output{};
  const auto now = std::chrono::duration_cast<std::chrono::microseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
  control->timingCallback({.outputSteadyMicros = now - 20'000,
                          .outputTimestampKnown = true}, control->timingUserData);
  control->renderCallback(output.data(), 441, 2, control->renderUserData);
  require(wrapper.getTimeMicros() == 1'010'000,
          "the first native segment has already reached its output end");
  control->timingCallback({.outputSteadyMicros = now + 1'000'000,
                          .outputTimestampKnown = true}, control->timingUserData);
  control->renderCallback(output.data(), 441, 2, control->renderUserData);
  require(wrapper.getTimeMicros() == 1'010'000,
          "a future native segment cannot rewind the currently audible clock");
  stopwatch.pause();
}

void testNativePresentationHistoryIsBoundedAndInvalidatesUnknownTiming() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  wrapper.seekClock(0);
  stopwatch.start();
  std::array<short, 882> output{};
  for (int index = 0; index < 1100; ++index) {
    control->timingCallback({.outputSteadyMicros = 5'000'000 + index * 10'000LL,
                            .outputTimestampKnown = true}, control->timingUserData);
    control->renderCallback(output.data(), 441, 2, control->renderUserData);
  }
  require(!wrapper.songTimeMicrosAtSteadyMicros(5'005'000).has_value(),
          "input older than retained native history reports unavailable mapping");
  require(wrapper.songTimeMicrosAtSteadyMicros(7'005'000) == 2'005'000,
          "native history wrap preserves recent segments without moving or allocating them");
  control->renderCallback(output.data(), 441, 2, control->renderUserData);
  auto *data = static_cast<UserData *>(control->renderUserData);
  require(wrapper.songTimeMicrosAtSteadyMicros(
              data->audioClockAnchorWallMicros->load() + 5000) == 11'005'000,
          "an untimestamped callback invalidates native history and uses its receipt anchor");
  stopwatch.pause();
}

void testNativePresentationHistoryResetsBeforeBackendRestart() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  wrapper.seekClock(1'000'000);
  stopwatch.start();
  std::array<short, 882> output{};
  control->timingCallback({.outputSteadyMicros = 5'000'000,
                          .outputTimestampKnown = true}, control->timingUserData);
  control->renderCallback(output.data(), 441, 2, control->renderUserData);
  require(wrapper.stopSounds().success && wrapper.startDevice().success,
          "native history fixture stops and restarts its backend");
  require(!wrapper.songTimeMicrosAtSteadyMicros(5'005'000).has_value() &&
              wrapper.getTimeMicros() == 1'010'000,
          "restarting invalidates old output timestamps while preserving the stopped position");
  control->timingCallback({.outputSteadyMicros = 9'000'000,
                          .outputTimestampKnown = true}, control->timingUserData);
  control->renderCallback(output.data(), 441, 2, control->renderUserData);
  require(wrapper.songTimeMicrosAtSteadyMicros(9'005'000) == 1'015'000,
          "the restarted native clock maps its first newly rendered segment");
  require(wrapper.stopSounds().success, "reconfiguration fixture stops audio");
  std::string error;
  require(wrapper.restart({.sampleRate = 44100}, error) &&
              !wrapper.songTimeMicrosAtSteadyMicros(9'005'000).has_value(),
          "a replacement stream cannot reuse the previous stream's native timestamps");
  stopwatch.pause();
}

void testNativePresentationHistoryUsesRateAndPauseTimelineResets() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  wrapper.seekClock(1'000'000);
  stopwatch.start();
  std::array<short, 882> output{};
  control->timingCallback({.outputSteadyMicros = 5'000'000,
                          .outputTimestampKnown = true}, control->timingUserData);
  control->renderCallback(output.data(), 441, 2, control->renderUserData);
  wrapper.pauseClock();
  require(wrapper.isClockPaused() && wrapper.getTimeMicros() == 1'010'000,
          "a stopped rate transition begins at the explicit frozen audible position");
  std::string error;
  require(wrapper.stopSounds().success &&
              wrapper.setPlaybackRate({.percent = 200}, error) &&
              wrapper.startDevice().success, "native clock fixture changes rate while stopped");
  wrapper.resumeClock();
  require(!wrapper.isClockPaused(), "rate transition and resume clear the frozen override");
  control->timingCallback({.outputSteadyMicros = 9'000'000,
                          .outputTimestampKnown = true}, control->timingUserData);
  control->renderCallback(output.data(), 441, 2, control->renderUserData);
  require(wrapper.songTimeMicrosAtSteadyMicros(9'005'000) == 1'020'000,
          "new native segments use the rebased two-times chart rate");
  wrapper.seekClock(wrapper.getTimeMicros());
  stopwatch.pause();
  control->timingCallback({.outputSteadyMicros = 10'000'000,
                          .outputTimestampKnown = true}, control->timingUserData);
  control->renderCallback(output.data(), 441, 2, control->renderUserData);
  require(wrapper.getTimeMicros() == 1'030'000,
          "a paused callback cannot add a new native gameplay segment");
}

void testNativePresentationHistoryReadersSeeCompleteSegments() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  wrapper.seekClock(1'000'000);
  stopwatch.start();
  std::array<short, 882> output{};
  control->timingCallback({.outputSteadyMicros = 5'000'000,
                          .outputTimestampKnown = true}, control->timingUserData);
  control->renderCallback(output.data(), 441, 2, control->renderUserData);
  std::atomic<bool> done{false};
  auto reader = std::async(std::launch::async, [&] {
    do {
      if (wrapper.songTimeMicrosAtSteadyMicros(5'005'000) != 1'005'000) return false;
    } while (!done.load(std::memory_order_acquire));
    return true;
  });
  for (int index = 1; index < 300; ++index) {
    control->timingCallback({.outputSteadyMicros = 5'000'000 + index * 11'000LL,
                            .outputTimestampKnown = true}, control->timingUserData);
    control->renderCallback(output.data(), 441, 2, control->renderUserData);
  }
  done.store(true, std::memory_order_release);
  require(reader.get(), "concurrent native history readers never observe a partial segment");
  stopwatch.pause();
}

void testNativePauseStaysFrozenWhileCallbacksContinue() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  wrapper.seekClock(1'000'000);
  stopwatch.start();
  std::atomic_bool done{false};
  std::atomic<unsigned> callbacks{0};
  auto renderer = std::async(std::launch::async, [&] {
    std::array<short, 882> output{};
    while (!done.load(std::memory_order_acquire)) {
      const auto wall = std::chrono::duration_cast<std::chrono::microseconds>(
          std::chrono::steady_clock::now().time_since_epoch()).count();
      control->timingCallback({.outputSteadyMicros = wall + 100'000,
                              .outputTimestampKnown = true}, control->timingUserData);
      control->renderCallback(output.data(), 441, 2, control->renderUserData);
      callbacks.fetch_add(1, std::memory_order_release);
    }
  });
  bool frozen = true;
  for (int cycle = 0; cycle < 100; ++cycle) {
    wrapper.pauseClock();
    const auto position = wrapper.getTimeMicros();
    const auto target = callbacks.load(std::memory_order_acquire) + 10;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (callbacks.load(std::memory_order_acquire) < target &&
           std::chrono::steady_clock::now() < deadline) {
      frozen = frozen && wrapper.getTimeMicros() == position;
      std::this_thread::yield();
    }
    frozen = frozen && callbacks.load(std::memory_order_acquire) >= target &&
             wrapper.getTimeMicros() == position;
    wrapper.resumeClock();
  }
  done.store(true, std::memory_order_release);
  renderer.get();
  require(frozen,
          "in-flight and paused callbacks cannot change the explicitly frozen UI position");
  wrapper.pauseClock();
}

void testOversizedCallbacksUseBoundedScratchAndPreserveScheduledOnsets() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&stopwatch,
                       std::make_unique<FakeConfigurableFactory>(control));
  auto *data = static_cast<UserData *>(control->renderUserData);
  const auto capacity = data->mixBuffer->capacity();
  require(capacity > 0, "scratch storage is allocated before stream startup");
  const path_t path = path_t("bounded-scratch.wav");
  require(wrapper.loadGeneratedSound(path, std::vector<short>(44100 * 2, 16000),
                                     2, 44100), "large scratch fixture loads");
  require(wrapper.stopSounds().success &&
              wrapper.stageScheduledSound(path, audio::Bus::Bgm, 200'000) &&
              wrapper.startDevice().success, "onset is staged in a later scratch chunk");
  wrapper.seekClock(0);
  stopwatch.start();
  std::vector<short> output(44100 * 2);
  control->renderCallback(output.data(), 44100, 2, control->renderUserData);
  require(data->mixBuffer->capacity() == capacity,
          "oversized callbacks never grow realtime scratch storage");
  require(output[8819 * 2] == 0 && output[8820 * 2] != 0 && output.back() != 0,
          "chunked mixing preserves exact scheduled onset and the complete tail");
  require(data->audioClockFrameCursor->load() == 44100,
          "one oversized callback advances the clock by its complete frame count");
  stopwatch.pause();
  require(wrapper.stopSounds().success &&
              wrapper.stageScheduledSound(path, audio::Bus::Bgm, 92'891) &&
              wrapper.startDevice().success, "fractional scratch-boundary onset is staged");
  wrapper.seekClock(0);
  stopwatch.start();
  control->renderCallback(output.data(), 44100, 2, control->renderUserData);
  require(output[4095 * 2] == 0 && output[4096 * 2] != 0,
          "scratch chunks round scheduled onset once against the original callback origin");
  stopwatch.pause();
}

void testChartUnloadLeavesSystemPlaybackRunning() {
  Stopwatch stopwatch;
  auto control = std::make_shared<FactoryControl>();
  audio::ApplicationAudio audio(&stopwatch,
                               std::make_unique<FakeConfigurableFactory>(control));
  auto &gameplay = audio.gameplay();
  auto &system = audio.systemSounds();
  const path_t systemPath = PATH("independent-system-loop");
  require(system.loadGeneratedSound(systemPath, {1000, 2000, 3000, 4000}, 1, 44100),
          "system fixture loads distinct PCM");
  std::atomic_bool cancelled{false};
  const auto loaded = system.loadSkinSound(systemPath, cancelled, 1024, 1024);
  require(loaded.handle && system.playSkinSound(*loaded.handle, 1.0F, true),
          "system loop is admitted");
  std::array<short, 2> output{};
  control->renderCallback(output.data(), 1, 2, control->renderUserData);
  require(output[0] == 899, "first system frame is audible");
  control->events.clear();
  require(gameplay.unloadSounds().success, "chart owners can be unloaded");
  require(control->events.empty(), "chart unload never stops the native output");
  control->renderCallback(output.data(), 1, 2, control->renderUserData);
  require(output[0] == 1799, "system playback continues at its next frame after chart unload");
  require(system.playSkinSound(*loaded.handle, 1.0F, true),
          "chart unload does not invalidate a system handle");
}

void testSfxVolumesReachActiveApplicationVoices() {
  Stopwatch clock;
  auto control = std::make_shared<FactoryControl>();
  audio::ApplicationAudio audio(&clock, std::make_unique<FakeConfigurableFactory>(control));
  auto &system = audio.systemSounds();
  const path_t path = PATH("sfx-volume-loop");
  require(system.loadGeneratedSound(path, std::vector<short>(64, 16000), 1, 44100),
          "SFX volume fixture loads");
  std::atomic_bool cancelled{false};
  const auto sound = system.loadSkinSound(path, cancelled, 1024, 1024);
  require(sound.handle &&
              system.playSkinSound(*sound.handle, 1.0F, true, audio::Bus::MenuSfx) &&
              system.playSkinSound(*sound.handle, 1.0F, true, audio::Bus::GameplaySfx),
          "both SFX categories admit a voice from the shared cache");
  const auto render = [&](float master, float menu, float gameplay) {
    audio.setVolumes({.master = master, .menuSfx = menu, .gameplaySfx = gameplay});
    std::array<short, 2> output{};
    control->renderCallback(output.data(), 1, 2, control->renderUserData);
    return output[0];
  };
  require(std::abs(render(0.5F, 0.25F, 0.0F) - 1800) <= 1,
          "menu SFX uses master once and its own volume while the chart is stopped");
  require(std::abs(render(0.5F, 0.0F, 0.75F) - 5400) <= 1,
          "live volume updates independently mute menu and change gameplay SFX");
  require(render(0.0F, 1.0F, 1.0F) == 0,
          "master mute silences both active SFX voices");
  require(system.playSkinSound(*sound.handle, 0.25F, true),
          "legacy music/preview voice retains its source-gain contract");
  require(std::abs(render(1.0F, 0.0F, 0.0F) - 3600) <= 1,
          "muting SFX leaves the preview/system music bus audible");
  require(control->opens.size() == 1,
          "SFX changes do not restart the audio output");
}

void testSystemSubmixIgnoresGameplayRateAndQueuePressure() {
  Stopwatch clock;
  auto control = std::make_shared<FactoryControl>();
  audio::ApplicationAudio audio(&clock, std::make_unique<FakeConfigurableFactory>(control));
  auto &gameplay = audio.gameplay();
  auto &system = audio.systemSounds();
  const path_t key = PATH("same-name-independent-owners");
  require(gameplay.loadGeneratedSound(key, std::vector<short>(32, 0), 1, 44100) &&
              system.loadGeneratedSound(key, {1000, 2000, 3000, 4000}, 1, 44100),
          "identical paths can hold independent chart and system PCM");
  require(gameplay.stopSounds().success, "gameplay can suspend independently");
  std::string error;
  require(gameplay.setPlaybackRate({.percent = 200}, error) &&
              gameplay.startDevice().success, "gameplay uses double speed");
  clock.start();
  for (std::size_t i = 0; i < kAudioCommandQueueSize; ++i)
    require(gameplay.playSound(key, audio::Bus::Keysound), "fill gameplay commands");
  require(!gameplay.playSound(key, audio::Bus::Keysound), "gameplay command queue is full");
  std::atomic_bool cancelled{false};
  const auto sound = system.loadSkinSound(key, cancelled, 1024, 1024);
  require(sound.handle && system.playSkinSound(*sound.handle, 1, true),
          "gameplay command pressure cannot reject a system cue");
  std::array<short, 4> pcm{};
  resampling_test::renderAllocations = 0;
  resampling_test::countRenderAllocations = true;
  control->renderCallback(pcm.data(), 2, 2, control->renderUserData);
  resampling_test::countRenderAllocations = false;
  require(resampling_test::renderAllocations == 0, "shared render never allocates for queued gameplay and SFX");
  require(pcm[0] == 899 && pcm[2] == 1799,
          "system frames advance at normal speed during double-speed gameplay");
  require(gameplay.pruneSounds({key}).success, "chart PCM can be pruned independently");
  control->renderCallback(pcm.data(), 2, 2, control->renderUserData);
  require(pcm[0] == 2699 && pcm[2] == 3599,
          "same-path system PCM survives chart pruning at its original cursor");
  require(control->opens.size() == 1 && control->liveStreams == 1,
          "both domains use exactly one native output");
}

void testSharedOutputPreservesFloatHeadroomAndCallbackTiming() {
  auto control = std::make_shared<FactoryControl>();
  audio::SharedAudioOutput output(std::make_unique<FakeConfigurableFactory>(control));
  struct Source {
    float value;
    bool additive = false;
    std::vector<std::pair<std::int64_t, unsigned>> calls;
    audio::RenderTiming timing;
  } first{1.5F}, second{-1.0F, true};
  const auto render = [](void *output, unsigned frames, int channels, void *data) {
    auto &source = *static_cast<Source *>(data);
    source.calls.emplace_back(source.timing.outputSteadyMicros, frames);
    auto *samples = static_cast<float *>(output);
    for (std::size_t i = 0; i < static_cast<std::size_t>(frames) * channels; ++i) {
      if (source.additive) samples[i] += source.value;
      else samples[i] = source.value;
    }
  };
  const auto timing = [](audio::RenderTiming value, void *data) {
    static_cast<Source *>(data)->timing = value;
  };
  std::string error;
  auto a = output.createSubmixFactory(0)->open({}, render, &first, error);
  auto b = output.createSubmixFactory(1)->open({}, render, &second, error);
  require(a && b, "software nodes attach without opening native devices");
  output.recoverStalledOutput(0);
  require(control->stalledOutputChecks == 0, "disabled gameplay leaves native output alone");
  a->setRenderTimingCallback(timing, &first);
  b->setRenderTimingCallback(timing, &second);
  require(a->start(error) && b->start(error), "software nodes start");
  output.recoverStalledOutput(0);
  require(control->stalledOutputChecks == 1, "active gameplay checks its shared native output");
  control->timingCallback({.outputSteadyMicros = 1'000'000, .outputTimestampKnown = true},
                          control->timingUserData);
  std::vector<short> pcm(5000 * 2);
  control->renderCallback(pcm.data(), 5000, 2, control->renderUserData);
  require(std::all_of(pcm.begin(), pcm.end(), [](short value) { return value == 16383; }),
          "submix headroom is combined before a single final clip and conversion");
  require(first.calls == std::vector<std::pair<std::int64_t, unsigned>>{
              {1'000'000, 4096}, {1'092'879, 904}} && first.calls == second.calls,
          "bounded submix chunks preserve each frame's native presentation time");
  control->timingCallback({.fallbackSteadyMicros = 2'000'000}, control->timingUserData);
  control->renderCallback(pcm.data(), 5000, 2, control->renderUserData);
  require(!first.timing.outputTimestampKnown && !second.timing.outputTimestampKnown &&
              first.timing.outputSteadyMicros == 0 &&
              first.timing.fallbackSteadyMicros == 2'092'879 &&
              second.timing.fallbackSteadyMicros == first.timing.fallbackSteadyMicros,
          "both submixes receive offset fallback timing without a fabricated hardware timestamp");
  control->events.clear();
  require(a->stop(error), "one node can stop");
  control->renderCallback(pcm.data(), 1, 2, control->renderUserData);
  require(pcm[0] == -32767 && control->events.empty(),
          "stopping a node leaves the other node and native output running");
}

void testApplicationAudioReconfigurationPreservesSystemHandles() {
  Stopwatch clock;
  auto control = std::make_shared<FactoryControl>();
  control->rejectConcurrentStreams = true;
  audio::ApplicationAudio audio(&clock, std::make_unique<FakeConfigurableFactory>(control));
  auto &system = audio.systemSounds();
  const path_t key = PATH("device-change-system");
  require(system.loadGeneratedSound(key, std::vector<short>(44100, 4000), 1, 44100),
          "system PCM is retained across output changes");
  std::atomic_bool cancelled{false};
  const auto sound = system.loadSkinSound(key, cancelled, 1024, 200000);
  require(sound.handle && system.playSkinSound(*sound.handle, 1, true), "system loop starts");
  std::array<short, 4> pcm{};
  control->renderCallback(pcm.data(), 2, 2, control->renderUserData);
  const auto original = audio.runtimeState();
  std::string error;
  require(audio.restart({.deviceId = "usb", .sampleRate = 48000, .bufferFrames = 128}, error),
          "both submixes reconfigure before native output starts: " + error);
  control->renderCallback(pcm.data(), 2, 2, control->renderUserData);
  require(pcm[0] == 3599 && audio.runtimeState().effectiveSampleRate == 48000,
          "system playback survives a new output rate");
  audio.setApplicationSuspended(true);
  control->renderCallback(pcm.data(), 2, 2, control->renderUserData);
  require(pcm[0] == 0 && pcm[2] == 0, "application suspension covers system playback");
  audio.setApplicationSuspended(false);
  control->openResults = {false, true};
  require(!audio.restart(original.request, error), "a native open failure is reported");
  require(audio.restore(original, error), "rollback reopens the original output");
  control->renderCallback(pcm.data(), 2, 2, control->renderUserData);
  require(pcm[0] == 3599 && control->liveStreams == 1,
          "rollback resumes safe system playback on one native stream: pcm=" +
              std::to_string(pcm[0]) + ", streams=" + std::to_string(control->liveStreams));
  require(system.stopSkinSound(*sound.handle), "rollback retains the system identity");
  control->startResults = {false, true};
  require(!audio.restart({.sampleRate = 48000}, error), "a native start failure is reported");
  require(audio.restore(original, error), "rollback also recovers native start failure");
  require(system.playSkinSound(*sound.handle, 1, true), "start failure keeps system owners alive");
}

void testSystemLoadRevalidatesRateAfterConcurrentOutputChange() {
  Stopwatch clock;
  auto control = std::make_shared<FactoryControl>();
  audio::ApplicationAudio audio(&clock, std::make_unique<FakeConfigurableFactory>(control));
  resampling_test::AllocationGate gate;
  std::atomic_bool cancelled{false};
  auto loading = std::async(std::launch::async, [&] {
    resampling_test::decodeMemoryFixture = true;
    resampling_test::allocationGate = &gate;
    return audio.systemSounds().loadSkinSound(PATH("concurrent-system-load"),
        cancelled, 1024 * 1024, 1024 * 1024);
  });
  const bool entered = gate.waitUntilEntered();
  std::string error;
  const bool changed = entered && audio.restart({.sampleRate = 48000}, error);
  gate.release();
  const auto loaded = loading.get();
  require(entered && changed && loaded.handle, "output changes while system PCM conversion is in flight");
  require(audio.systemSounds().playSkinSound(*loaded.handle, 1, false), "late system load plays");
  std::vector<short> pcm(48010 * 2);
  control->renderCallback(pcm.data(), 48010, 2, control->renderUserData);
  require(pcm[47998 * 2] != 0 && pcm[48001 * 2] == 0,
          "late system load retains one-second duration at the new output sample rate");
}

void testEncodedAudioReleasedBeforePreparation() {
  Stopwatch clock;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&clock, std::make_unique<FakeConfigurableFactory>(control));
  std::atomic_bool cancelled{false};
  std::vector<unsigned char> bytes(177, 1);
  resampling_test::watchedEncodedAllocation = bytes.data();
  resampling_test::encodedAllocationFreed = false;
  resampling_test::decodeMemoryFixture = true;
  bool releasedBeforePreparation = false;
  const bool loaded = wrapper.loadSoundFromMemory(PATH("owned-encoded.wav"), std::move(bytes), cancelled,
      [&](const auto &) {
        releasedBeforePreparation = resampling_test::encodedAllocationFreed;
        return true;
      });
  resampling_test::watchedEncodedAllocation = nullptr;
  resampling_test::decodeMemoryFixture = false;
  require(loaded && releasedBeforePreparation,
          "encoded allocation is freed before dependent preparation or output resampling");
}

void testAudioPreparationBudgetAdmissionAndCancellation() {
  audio::AudioPreparationBudget budget(100);
  audio::AudioPreparationBudget::Reservation first(budget), second(budget);
  std::atomic_bool cancelled{false};
  require(first.acquire(70, cancelled) && second.acquire(30, cancelled),
          "small sources can fill the shared preparation budget concurrently");
  std::promise<void> started;
  auto waiting = std::async(std::launch::async, [&] {
    audio::AudioPreparationBudget::Reservation next(budget);
    started.set_value();
    return next.acquire(1, cancelled);
  });
  started.get_future().wait();
  const bool blocked = waiting.wait_for(20ms) == std::future_status::timeout;
  cancelled = true;
  const bool rejected = !waiting.get();
  first.release();
  second.release();
  require(blocked && rejected, "queued preparation exits on cancellation without admission");
  cancelled = false;
  require(first.acquire(1000, cancelled), "one oversized source is admitted when idle");
  std::stop_source stop;
  auto stopped = std::async(std::launch::async, [&] {
    audio::AudioPreparationBudget::Reservation next(budget);
    return next.acquire(1, cancelled, stop.get_token());
  });
  const bool exclusive = stopped.wait_for(20ms) == std::future_status::timeout;
  stop.request_stop();
  const bool stopRejected = !stopped.get();
  first.release();
  require(exclusive && stopRejected && second.acquire(100, cancelled),
          "oversized sources run alone; stop and release return all admission capacity");

  audio::AudioPreparationScope source(cancelled, 48000);
  require(source.reserve(100000000, 2, 44100), "source reserves exclusive preparation");
  audio::AudioPreparationScope slice(cancelled, 48000);
  require(slice.reserve(100, 2, 44100), "nested slices reuse their source reservation");
}

void testSkinBudgetCountsOnlyRetainedOutput() {
  Stopwatch clock;
  auto control = std::make_shared<FactoryControl>();
  AudioWrapper wrapper(&clock, std::make_unique<FakeConfigurableFactory>(control));
  std::atomic_bool cancelled{false};
  const auto key = PATH("skin-shared-budget");
  require(wrapper.loadGeneratedSound(key, std::vector<short>(32, 1000), 1, 44100),
          "prepare shared skin sound");
  const auto shared = wrapper.loadSkinSound(key, cancelled, 1024, 64);
  require(shared.handle && shared.decodedBytes == 64,
          "aliased source and output count as one retained allocation");
  resampling_test::decodeMemoryFixture = true;
  const auto converted = wrapper.loadSkinSound(PATH("skin-decoded-budget"),
      cancelled, 1024 * 1024, 64 + 44100 * sizeof(short));
  resampling_test::decodeMemoryFixture = false;
  require(converted.handle && converted.decodedBytes == 44100 * sizeof(short),
          "converted skin sound budget counts retained output, not discarded native PCM");
  std::string error;
  require(wrapper.stopSounds().success && wrapper.restart({.sampleRate = 22050}, error),
          "select decoder fixture native rate");
  resampling_test::decodeMemoryFixture = true;
  resampling_test::countedAllocationBytes = 22050 * sizeof(short);
  resampling_test::matchingAllocations = 0;
  const auto native = wrapper.loadSkinSound(PATH("skin-native-budget"), cancelled,
      1024 * 1024, (16 + 22050 + 22050) * sizeof(short));
  const auto allocations = resampling_test::matchingAllocations;
  resampling_test::countedAllocationBytes = 0;
  resampling_test::decodeMemoryFixture = false;
  require(native.handle && native.decodedBytes == 22050 * sizeof(short) && allocations == 1,
          "same-rate skin loading retains the decoder allocation without a PCM copy");
}

void testSubmixStopWaitsForItsActiveCallbackWithoutStoppingDevice() {
  auto control = std::make_shared<FactoryControl>();
  audio::SharedAudioOutput output(std::make_unique<FakeConfigurableFactory>(control));
  struct BlockingSource {
    std::promise<void> entered, release;
    std::shared_future<void> resume = release.get_future().share();
  } source;
  std::string error;
  auto node = output.createSubmixFactory(0)->open({},
      [](void *output, unsigned frames, int channels, void *data) {
        auto &source = *static_cast<BlockingSource *>(data);
        source.entered.set_value();
        source.resume.wait();
        std::fill_n(static_cast<float *>(output), static_cast<std::size_t>(frames) * channels, 0.5F);
      }, &source, error);
  auto system = output.createSubmixFactory(1)->open({},
      [](void *output, unsigned frames, int channels, void *) {
        auto *samples = static_cast<float *>(output);
        for (std::size_t i = 0; i < static_cast<std::size_t>(frames) * channels; ++i)
          samples[i] += 0.25F;
      }, nullptr, error);
  require(node && system && node->start(error) && system->start(error), "drain fixture starts both nodes");
  std::array<short, 2> pcm{};
  auto render = std::async(std::launch::async, [&] {
    control->renderCallback(pcm.data(), 1, 2, control->renderUserData);
  });
  source.entered.get_future().wait();
  std::promise<void> stopping;
  auto stop = std::async(std::launch::async, [&] {
    stopping.set_value();
    return node->stop(error);
  });
  stopping.get_future().wait();
  const auto pending = stop.wait_for(20ms);
  source.release.set_value();
  render.get();
  require(pending == std::future_status::timeout && stop.get(),
          "node stop waits until the already admitted render releases its PCM");
  control->events.clear();
  node.reset();
  control->renderCallback(pcm.data(), 1, 2, control->renderUserData);
  require(pcm[0] == 8191 && control->events.empty(),
          "retired gameplay callback is never entered again while system output continues");
}

void testMissingNativeOutputCanBeRetried() {
  Stopwatch clock;
  auto control = std::make_shared<FactoryControl>();
  control->openResults = {false, true, false, false, true};
  audio::ApplicationAudio audio(&clock, std::make_unique<FakeConfigurableFactory>(control));
  require(!audio.runtimeState().outputAvailable && !audio.gameplay().startDevice().success,
          "initially missing hardware does not claim to play");
  std::string error;
  require(audio.restart({}, error) && audio.runtimeState().outputAvailable,
          "the default output can be opened after an initial failure");
  auto &system = audio.systemSounds();
  const auto key = PATH("recovered-output");
  require(system.loadGeneratedSound(key, std::vector<short>(44100, 4000), 1, 44100),
          "retain PCM across failed device changes");
  std::atomic_bool cancelled{false};
  const auto sound = system.loadSkinSound(key, cancelled, 1024, 200000);
  require(sound.handle && system.playSkinSound(*sound.handle, 1, true), "start system loop");
  const auto original = audio.runtimeState();
  require(!audio.restart({.deviceId = "usb"}, error) && !audio.restore(original, error) &&
              !audio.runtimeState().outputAvailable && !audio.gameplay().startDevice().success,
          "a failed open and rollback cannot leave submix startup deferred");
  require(audio.restart(original.request, error) && audio.runtimeState().outputAvailable &&
              control->opens.size() == 5 && control->liveStreams == 1,
          "retry the original output exactly once");
  std::array<short, 4> pcm{};
  control->renderCallback(pcm.data(), 2, 2, control->renderUserData);
  require(pcm[0] == 3599, "the restored native callback renders retained system PCM");
  control->authoritativeSampleRate = std::numeric_limits<std::uint32_t>::max();
  require(!audio.restart({.deviceId = "usb"}, error) && !audio.restore(original, error) &&
              !audio.runtimeState().outputAvailable && control->liveStreams == 0 &&
              !system.startDevice().success,
          "failed PCM conversion cannot leave another submix reporting a deferred start");
  control->authoritativeSampleRate.reset();
  require(audio.restart(original.request, error) && audio.runtimeState().outputAvailable &&
              control->liveStreams == 1, "retry after a failed conversion opens a fresh output");
}

void testApplicationAudioRecoversInitialDeviceStartFailure() {
  Stopwatch clock;
  auto control = std::make_shared<FactoryControl>();
  control->startResults = {false, false, true};
  audio::ApplicationAudio audio(&clock, std::make_unique<FakeConfigurableFactory>(control));
  std::string error;
  require(audio.restart({.deviceId = "usb", .sampleRate = 48000}, error),
          "saved output settings can recover an initial default-device start failure");
  require(audio.runtimeState().request.deviceId == "usb" && control->liveStreams == 1,
          "startup recovery selects the saved output without concurrent native streams");
}

void testSharedGameplayMatchesStandaloneSamplesAndTimeline() {
  for (const bool nativeTiming : {false, true}) {
    for (const int speed : {50, 100, 200}) {
      Stopwatch directClock, sharedClock;
      auto directControl = std::make_shared<FactoryControl>();
      auto sharedControl = std::make_shared<FactoryControl>();
      AudioWrapper standalone(&directClock, std::make_unique<FakeConfigurableFactory>(directControl));
      audio::ApplicationAudio audio(&sharedClock, std::make_unique<FakeConfigurableFactory>(sharedControl));
      auto &shared = audio.gameplay();
      std::vector<short> wave(20000);
      for (std::size_t i = 0; i < wave.size(); ++i) wave[i] = static_cast<short>((i % 100) * 200 - 10000);
      for (auto *processor : {&standalone, &shared}) {
        require(processor->loadGeneratedSound(PATH("timing-wave"), wave, 1, 44100) &&
                    processor->stopSounds().success, "timing fixture prepares chart PCM");
        std::string error;
        require(processor->setPlaybackRate({.percent = speed}, error), "timing fixture selects speed");
        require(processor->stageScheduledSound(PATH("timing-wave"), audio::Bus::Bgm, 113) &&
                    processor->stageScheduledSound(PATH("timing-wave"), audio::Bus::Keysound, 92'891) &&
                    processor->startDevice().success, "onsets straddle an oversized callback chunk");
        processor->seekClock(0);
      }
      directClock.start(); sharedClock.start();
      const auto now = std::chrono::duration_cast<std::chrono::microseconds>(
          std::chrono::steady_clock::now().time_since_epoch()).count();
      const auto origin = now + 10000;
      const audio::RenderTiming timing{.outputSteadyMicros = nativeTiming ? origin : 0,
          .outputTimestampKnown = nativeTiming, .fallbackSteadyMicros = nativeTiming ? 0 : origin};
      directControl->timingCallback(timing, directControl->timingUserData);
      sharedControl->timingCallback(timing, sharedControl->timingUserData);
      std::vector<short> expected(5000 * 2), actual(5000 * 2);
      directControl->renderCallback(expected.data(), 5000, 2, directControl->renderUserData);
      sharedControl->renderCallback(actual.data(), 5000, 2, sharedControl->renderUserData);
      require(actual == expected, "shared output does not add, drop, delay or change gameplay samples");
      for (const long long offset : {0LL, 1000LL, 92880LL, 100000LL}) {
        const auto directTime = standalone.songTimeMicrosAtSteadyMicros(origin + offset);
        const auto sharedTime = shared.songTimeMicrosAtSteadyMicros(origin + offset);
        require(directTime && sharedTime && std::abs(*directTime - *sharedTime) <= 2,
                "shared output preserves native and fallback chart-time mapping within integer microsecond rounding");
      }
      require(static_cast<UserData *>(directControl->renderUserData)->audioPresentationSegmentCount.load() ==
                  (nativeTiming ? 1U : 0U),
              "software fallback does not fabricate native presentation history");
    }
  }
}

void testSharedUnknownTimingKeepsNativeCallbackClockOrigin() {
  for (const int speed : {50, 100, 200}) {
    Stopwatch clock;
    auto control = std::make_shared<FactoryControl>();
    audio::ApplicationAudio audio(&clock, std::make_unique<FakeConfigurableFactory>(control));
    auto &gameplay = audio.gameplay();
    require(gameplay.stopSounds().success, "stop gameplay to configure fallback clock rate");
    std::string error;
    require(gameplay.setPlaybackRate({.percent = speed}, error) &&
                gameplay.startDevice().success, "configure fallback clock rate");
    gameplay.seekClock(1'000'000);
    clock.start();
    std::vector<short> pcm(5000 * 2);
    const auto before = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    control->renderCallback(pcm.data(), 5000, 2, control->renderUserData);
    const auto mapped = gameplay.songTimeMicrosAtSteadyMicros(before);
    require(mapped && *mapped <= 1'000'002,
            "unknown-time oversized callback must not shift the clock ahead by its final chunk");
  }
}

int runRenderBenchmark() {
  using Clock = std::chrono::steady_clock;
  struct Renderer {
    Stopwatch clock;
    std::shared_ptr<FactoryControl> control = std::make_shared<FactoryControl>();
    std::unique_ptr<AudioWrapper> standalone;
    std::unique_ptr<audio::ApplicationAudio> shared;
    AudioWrapper *gameplay = nullptr;
    explicit Renderer(bool split) {
      if (split) {
        shared = std::make_unique<audio::ApplicationAudio>(
            &clock, std::make_unique<FakeConfigurableFactory>(control));
        gameplay = &shared->gameplay();
      } else {
        standalone = std::make_unique<AudioWrapper>(
            &clock, std::make_unique<FakeConfigurableFactory>(control));
        gameplay = standalone.get();
      }
      require(gameplay->loadGeneratedSound(PATH("benchmark"),
          std::vector<short>(600000, 100), 1, 44100), "benchmark PCM loads");
    }
    double measure(unsigned frames, unsigned voices) {
      clock.pause();
      require(gameplay->stopSounds().success, "benchmark playback resets");
      for (unsigned i = 0; i < voices; ++i)
        require(gameplay->stageScheduledSound(PATH("benchmark"), audio::Bus::Bgm, 0),
                "benchmark stages simultaneous voices");
      require(gameplay->startDevice().success, "benchmark playback starts");
      gameplay->seekClock(0);
      clock.start();
      std::array<short, 512> pcm{};
      for (unsigned i = 0; i < 128; ++i)
        control->renderCallback(pcm.data(), frames, 2, control->renderUserData);
      const auto begin = Clock::now();
      for (unsigned i = 0; i < 2000; ++i)
        control->renderCallback(pcm.data(), frames, 2, control->renderUserData);
      const auto end = Clock::now();
      require(pcm[0] > 0, "benchmark retains active voices throughout measurement");
      return std::chrono::duration<double, std::micro>(end - begin).count() / 2000;
    }
  };
  Renderer direct(false), shared(true);
  std::cout << "frames,voices,standalone_us,shared_us,ratio\n";
  for (const unsigned frames : {64, 128, 256}) {
    for (const unsigned voices : {1, 32, 128}) {
      std::array<double, 5> baseline{}, split{};
      for (unsigned run = 0; run < baseline.size(); ++run) {
        if (run % 2) {
          split[run] = shared.measure(frames, voices);
          baseline[run] = direct.measure(frames, voices);
        } else {
          baseline[run] = direct.measure(frames, voices);
          split[run] = shared.measure(frames, voices);
        }
      }
      std::sort(baseline.begin(), baseline.end());
      std::sort(split.begin(), split.end());
      std::cout << frames << ',' << voices << ',' << baseline[2] << ','
                << split[2] << ',' << split[2] / baseline[2] << '\n';
    }
  }
  return 0;
}

int main(int argc, char **argv) {
  try {
    if (argc == 2 && std::string_view(argv[1]) == "--benchmark") return runRenderBenchmark();
    testConvertedCacheHandoffPreservesOriginalDuration();
    testSharedUnknownTimingKeepsNativeCallbackClockOrigin();
    testMissingNativeOutputCanBeRetried();
    testApplicationAudioRecoversInitialDeviceStartFailure();
    testSharedGameplayMatchesStandaloneSamplesAndTimeline();
    testEncodedAudioReleasedBeforePreparation();
    testAudioPreparationBudgetAdmissionAndCancellation();
    testSkinBudgetCountsOnlyRetainedOutput();
    testSystemLoadRevalidatesRateAfterConcurrentOutputChange();
    testSubmixStopWaitsForItsActiveCallbackWithoutStoppingDevice();
    testChartUnloadLeavesSystemPlaybackRunning();
    testSfxVolumesReachActiveApplicationVoices();
    testSystemSubmixIgnoresGameplayRateAndQueuePressure();
    testSharedOutputPreservesFloatHeadroomAndCallbackTiming();
    testApplicationAudioReconfigurationPreservesSystemHandles();
    testMonoAudioFoldsFinalOutputAndCanReturnToStereo();
    testApplicationSuspensionSilencesEveryBusWithoutConsumingPcm();
    testApplicationSuspensionKeepsNewVoicesSilentAndDrainsStops();
    testBackgroundGameplayKeepsClockRunningAndPreservesExplicitPause();
    testRestartCommitsRateBeforeSynchronousFirstCallback();
    testNativePresentationHistoryResetsBeforeBackendRestart();
    testNativePresentationHistoryUsesRateAndPauseTimelineResets();
    testNativePresentationHistoryReadersSeeCompleteSegments();
    testNativePauseStaysFrozenWhileCallbacksContinue();
    testNativePresentationHistoryPreservesInputAcrossOutputGaps();
    testNativePresentationClockDoesNotRewindDuringAnOutputGap();
    testNativePresentationHistoryIsBoundedAndInvalidatesUnknownTiming();
    testNativeOutputTimestampAnchorsPresentationWithoutMovingSchedule();
    testOversizedCallbacksUseBoundedScratchAndPreserveScheduledOnsets();
    testLongChartScheduleStartsAndAcceptsRealtimeKeysounds();
    testResamplingDoesNotBlockPublishedSoundsOrOtherLoads();
    testResamplingRetriesAcrossOutputRateChanges();
    testUnloadInvalidatesPendingResamplingOnlyAfterConfirmedDrain();
    testConcurrentDuplicateResamplingKeepsFirstPublishedOwner();
    testCancellationDuringResamplingDoesNotPublish();
    testUnloadOneSerializesDrainClearAndEraseAgainstPlay();
    testUnloadAllSerializesDrainClearAndEraseAgainstPlay();
    testBatchPruneNoOpDoesNotObserveOrDrainBackend();
    testPruneDrainsQueuedPlaybackBeforeErasingOwners();
    testPrunePreservesSelectAudioAcrossConfirmedDrain();
    testPruneRejectsRetainedRealtimeHandleAfterDrain();
    testPruneWaitsForRealtimeReservationBeforeDrain();
    testPruneFailedConfirmationRetainsQueuedOwner();
    testPruneSelectRestartFailureKeepsAdvertisedOwners();
    testBatchPruneUsesOneConfirmationForEveryCandidate();
    testBatchPruneFailureKeepsOldMapAndPartiallyLoadedNewOwner();
    testBatchPruneSerializesProducerAgainstWholeErase();
    testConcurrentStartThenUnloadUsesOneLockOrder();
    testFailedStopRetainsSingleAndAllStorage();
    testUnloadAdmissionRetainsStorageUntilAllOwnersAccept();
    testDestructorReleasesBackendBeforeDependentStorageOnStopFailure();
    testJukeboxLifecycleActionsRunOnlyAfterConfirmation();
    testPlayingSeekAtomicallyExcludesStaleSchedulerAndReaders();
    testPlayingSeekFailureLeavesSchedulerAndReadersStopped();
    testSeekTransitionSerializesConcurrentPlayAndStopEntry();
    testJukeboxProductionStateTransitionsFailClosed();
    testPlaybackSnapshotClockModesRestoreWithoutPrematureEligibility();
    testPlaybackModesScaleChartClockAndPreserveExpectedPitch();
    testPausedMidBufferRateTransitionPreservesPublishedPosition();
    testRunningMidBufferStopAndRateTransitionDoesNotJump();
    testSettingsToneIsAudibleWithoutStartingGameplayClock();
    testStoppedClockStillMixesSystemSoundWhileBgmStaysSilent();
    testWallInterpolationUsesTheRatePublishedWithItsAnchor();
    testClockAnchorReaderWaitsForACompleteGeneration();
    testNativeTimestampClampsToPublishedAudioBuffer();
    testConfigurableWrapperRestartsAndRestoresRetainedPcm();
    testConfigurableWrapperReleasesOldStreamBeforeOpenAndRollback();
    testBufferCapabilitySelectionUsesCachedNativeLimits();
    testConfigurableWrapperRecoversFromAuthoritativeExternalStop();
    testSoundSubmissionsRecoverFromAuthoritativeExternalStop();
    testRealtimeKeysoundHandleCommitsWithoutLookupOrLifecycleWork();
    testRealtimeReservationExcludesLifecycleResetUntilCommit();
    testRealtimeReservationDoesNotContendOnUnrelatedLifecycleWork();
    testPreviewFileLimitsAndLiveMaster();
    testPreviewFileMetersAudibleOutputAndRetiresOldSelection();
    testLuaSkinProductionAdapterPreservesUnrelatedAudioOwnership();
    testReplayLuaAudioBackendIsExplicitlyNoOutputAndCancellable();
    testLuaSkinRetirementWaitsForCallbackWhileChartClockContinues();
    testLuaSkinDisposeAcknowledgesWhileCallbackIsStopped();
    testLuaSkinDisposeRetriesAfterCommandQueueCapacityReturns();
    testLuaSkinBackendTeardownRetriesQueueFullRetirement();
    testLuaSkinUnknownBackendTeardownTransfersOwnerWithoutSpinning();
    testLuaSkinStopSurvivesOrdinaryCommandQueuePressure();
    testLuaSkinRepeatedStopCoalescesOwnerControlPressure();
    testLuaSkinOwnerControlPressureNeverInterruptsSharedDevice(
        audio::playback::BackendRunState::Running);
    testLuaSkinOwnerControlPressureNeverInterruptsSharedDevice(
        audio::playback::BackendRunState::Stopped);
    testLuaSkinOwnerControlPressureNeverInterruptsSharedDevice(
        audio::playback::BackendRunState::Unknown);
    return 0;
  } catch (const std::exception &error) {
    std::cerr << "audio_wrapper_lifecycle_tests: " << error.what() << '\n';
    return 1;
  }
}
