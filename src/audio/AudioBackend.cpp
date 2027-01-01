#include "AudioBackend.h"
#include "DesktopAudioRoute.h"
#include "../StableHash.h"

#include "../targets.h"

#include <miniaudio.h>
#if TARGET_OS_IPHONE
#include <AudioToolbox/AudioToolbox.h>
#include <os/log.h>
#include <pthread.h>
#include "../input/AppleInputTimestamp.h"
#include "../iOSNatives.hpp"
#endif

#if TARGET_OS_ANDROID
#include "../AndroidNatives.h"
#include <dlfcn.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <exception>
#include <limits>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if TARGET_OS_DESKTOP || TARGET_OS_LINUX
#include <portaudio.h>
#include "PortAudioEndpoints.h"
#include <mutex>
#endif
#if TARGET_OS_WINDOWS
#include <pa_asio.h>
#endif

namespace audio {

namespace {

bool nativeBufferCanUseFrames(const NativeBufferFrameLimits &limits,
                              std::uint32_t frames) {
  if (frames == 0) {
    return true;
  }
  if (limits.minimum == 0 || limits.maximum < limits.minimum ||
      limits.granularity < -1) {
    return false;
  }
  if (limits.granularity == 0) {
    return limits.preferred >= limits.minimum &&
           limits.preferred <= limits.maximum &&
           limits.preferred % frames == 0;
  }
  if (limits.granularity == -1) {
    for (std::uint64_t nativeFrames = limits.minimum;
         nativeFrames <= limits.maximum; nativeFrames *= 2) {
      if (nativeFrames % frames == 0) {
        return true;
      }
      if (nativeFrames == 0 || nativeFrames > limits.maximum / 2) {
        break;
      }
    }
    return false;
  }

  const std::uint64_t step =
      static_cast<std::uint32_t>(limits.granularity);
  for (std::uint64_t nativeFrames = limits.minimum;
       nativeFrames <= limits.maximum; nativeFrames += step) {
    if (nativeFrames % frames == 0) {
      return true;
    }
    if (nativeFrames > limits.maximum -
                           std::min<std::uint64_t>(step, limits.maximum)) {
      break;
    }
  }
  return false;
}

} // namespace

std::vector<std::uint32_t>
SelectPortAudioBufferFrameOptions(
    std::span<const std::uint32_t> candidates,
    std::optional<NativeBufferFrameLimits> nativeLimits) {
  std::vector<std::uint32_t> supported;
  supported.reserve(candidates.size());
  for (const std::uint32_t frames : candidates) {
    if (!nativeLimits.has_value() ||
        nativeBufferCanUseFrames(*nativeLimits, frames)) {
      supported.push_back(frames);
    }
  }
  return supported;
}

namespace {

constexpr int kOutputChannels = 2;

std::int64_t steadyMicros() noexcept {
  return std::chrono::duration_cast<std::chrono::microseconds>(
             std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Callback format remains available to playback and audio settings.
struct CallbackFormat {
  std::atomic<std::uint32_t> frames{0}, callbackSampleRate{0};

  void record(std::uint32_t frameCount, std::uint32_t sampleRate) noexcept {
    frames.store(frameCount, std::memory_order_relaxed);
    callbackSampleRate.store(sampleRate, std::memory_order_relaxed);
  }

  RuntimeState read(RuntimeState state) const noexcept {
    state.effectiveBufferFrames = frames.load(std::memory_order_relaxed);
    state.effectiveCallbackSampleRate = callbackSampleRate.load(std::memory_order_relaxed);
    return state;
  }
};

void fillSilence(void *output, std::uint32_t frameCount, int channels) {
  if (output == nullptr || channels <= 0) {
    return;
  }
  std::fill_n(static_cast<std::int16_t *>(output),
              static_cast<std::size_t>(frameCount) *
                  static_cast<std::size_t>(channels),
              0);
}

class MiniaudioStream final : public IBackend {
public:
  MiniaudioStream(const StreamRequest &request, RenderCallback renderCallback,
                  void *renderUserData, std::string &errorMessage)
      : request_(request), renderCallback_(renderCallback),
        renderUserData_(renderUserData) {
    ma_device_config config = ma_device_config_init(ma_device_type_playback);
    config.playback.format = ma_format_s16;
    config.playback.channels = kOutputChannels;
    config.sampleRate = 0;
#if TARGET_OS_IPHONE
    config.periodSizeInFrames = request.bufferFrames == 0 ? 128 : request.bufferFrames;
    // Preserve the AudioUnit callback's first-frame timestamp through conversion.
    config.noFixedSizedCallback = MA_TRUE;
#endif
#if TARGET_OS_ANDROID
    config.performanceProfile = ma_performance_profile_low_latency;
    config.noFixedSizedCallback = MA_TRUE;
    config.periods = 2;
    config.playback.shareMode = ma_share_mode_exclusive;
    config.aaudio.usage = ma_aaudio_usage_game;
    config.aaudio.enableCompatibilityWorkarounds = MA_TRUE;
    // Let AAudio choose callback frames, then size the active queue from the
    // opened route's hardware burst. The backend reapplies this on reroutes.
    config.aaudio.bufferSizeInBursts = 2;
#endif
#if TARGET_OS_ANDROID
    config.notificationCallback = [](const ma_device_notification *notification) {
      auto *self = static_cast<MiniaudioStream *>(notification->pDevice->pUserData);
      if (notification->type == ma_device_notification_type_rerouted ||
          notification->type == ma_device_notification_type_started)
        self->captureAndroidOutputId();
    };
#endif
    config.dataCallback = &MiniaudioStream::dataCallback;
    config.pUserData = this;

#if TARGET_OS_IPHONE
    ma_context_config contextConfig = ma_context_config_init();
    // AVAudioSessionCategoryAmbient: the app's audio (select SEs/BGM, previews,
    // gameplay keysounds) is silenced when the iPad's Silent/Mute switch is on,
    // and does not play in the background. The select-audio bugs were fixed at
    // the mixer (Bus::System plays while the gameplay clock is stopped) and the
    // preview default path, not by the session category; keep Ambient so the
    // app respects the ringer switch and background policy.
    contextConfig.coreaudio.sessionCategory = ma_ios_session_category_ambient;
    contextConfig.coreaudio.sessionCategoryOptions =
        ma_ios_session_category_option_mix_with_others;
    // Preview and gameplay retain independent devices but share the app's
    // AVAudioSession. Retiring either device must not deactivate the session
    // beneath the other; app/native playback transitions own session policy.
    contextConfig.coreaudio.noAudioSessionDeactivate = MA_TRUE;
    const ma_result result =
        ma_device_init_ex(nullptr, 0, &contextConfig, &config, &device_);
#elif TARGET_OS_ANDROID
    const ma_backend aaudioBackend = ma_backend_aaudio;
    ma_result result = ma_device_init_ex(&aaudioBackend, 1, nullptr, &config, &device_);
    if (result != MA_SUCCESS) {
      // AAudio retries shared internally. Use OpenSL ES if AAudio is unavailable;
      // an unrestricted backend list could succeed with the silent null backend.
      const ma_backend openslBackend = ma_backend_opensl;
      config.playback.shareMode = ma_share_mode_shared;
      result = ma_device_init_ex(&openslBackend, 1, nullptr, &config, &device_);
    }
#else
    const ma_result result = ma_device_init(nullptr, &config, &device_);
#endif
    if (result != MA_SUCCESS) {
      errorMessage = std::string("Miniaudio device initialization failed: ") +
                     ma_result_description(result);
      return;
    }
    // The last implicit miniaudio backend may consume callbacks without
    // producing audio. Keep it out of real output and preview transactions.
#if TARGET_OS_IPHONE
    const bool silent = !device_.pContext || device_.pContext->backend != ma_backend_coreaudio;
#else
    const bool silent = !device_.pContext || device_.pContext->backend == ma_backend_null;
#endif
    if (silent) {
      ma_device_uninit(&device_);
      errorMessage = "No physical audio output is available";
      return;
    }
    initialized_ = true;
#if TARGET_OS_ANDROID
    captureAndroidOutputId();
#endif
#if TARGET_OS_IPHONE
    if (device_.pContext->backend == ma_backend_coreaudio) {
      device_.coreaudio.outputBoundaryCallback = &MiniaudioStream::outputBoundary;
    }
#endif
    state_.request = request_;
    state_.effectiveSampleRate = device_.sampleRate;
    // Callback period is observed at render time. CoreAudio does not expose a
    // complete output-latency estimate here; leave it explicitly unknown.
  }

  ~MiniaudioStream() override {
    if (initialized_) {
      ma_device_uninit(&device_);
    }
  }

  [[nodiscard]] bool valid() const { return initialized_; }

#if TARGET_OS_IPHONE
  void recoverStalledOutput() override {
    if (!initialized_ || device_.pContext->backend != ma_backend_coreaudio) return;
    // Defer while miniaudio is changing state. Its iOS start/stop lock is a
    // pthread mutex, also held by its audio-session interruption handler.
    if (pthread_mutex_trylock(&device_.startStopLock) != 0) return;
    bool restarted = false;
    if (ma_device_get_state(&device_) == ma_device_state_started) {
      const auto unit = static_cast<AudioUnit>(device_.coreaudio.audioUnitPlayback);
      UInt32 running = 0, size = sizeof(running);
      if (unit && AudioUnitGetProperty(unit, kAudioOutputUnitProperty_IsRunning,
              kAudioUnitScope_Global, 0, &running, &size) == noErr && running == 0) {
        // ma_device_start would return immediately for this logical state.
        restarted = AudioOutputUnitStart(unit) == noErr;
      }
    }
    pthread_mutex_unlock(&device_.startStopLock);
    if (restarted) os_log(OS_LOG_DEFAULT, "Restarted stopped gameplay audio output");
  }
#endif

  bool start(std::string &errorMessage) override {
    if (!initialized_) {
      errorMessage = "Miniaudio device is unavailable";
      return false;
    }
    const auto observed = observeState();
    if (observed.state == audio::playback::BackendRunState::Running) {
      return true;
    }
    if (observed.state == audio::playback::BackendRunState::Unknown) {
      errorMessage = observed.diagnostic;
      return false;
    }
    const ma_result result = ma_device_start(&device_);
    if (result != MA_SUCCESS) {
      errorMessage = std::string("Miniaudio start failed: ") +
                     ma_result_description(result);
      return false;
    }
    return true;
  }

  bool stop(std::string &errorMessage) override {
    if (!initialized_) {
      return true;
    }
    const auto observed = observeState();
    if (observed.state == audio::playback::BackendRunState::Stopped) {
      return true;
    }
    if (observed.state == audio::playback::BackendRunState::Unknown) {
      errorMessage = observed.diagnostic;
      return false;
    }
    const ma_result result = ma_device_stop(&device_);
    if (result != MA_SUCCESS) {
      errorMessage = std::string("Miniaudio stop failed: ") +
                     ma_result_description(result);
      return false;
    }
    return true;
  }

  [[nodiscard]] bool isStarted() const override {
    return observeState().state == audio::playback::BackendRunState::Running;
  }

  [[nodiscard]] audio::playback::BackendStateObservation
  observeState() const override {
    if (!initialized_) {
      return {.state = audio::playback::BackendRunState::Unknown,
              .diagnostic = "Miniaudio device is unavailable"};
    }
    switch (ma_device_get_state(&device_)) {
    case ma_device_state_stopped:
      return {.state = audio::playback::BackendRunState::Stopped};
    case ma_device_state_started:
      return {.state = audio::playback::BackendRunState::Running};
    default:
      return {.state = audio::playback::BackendRunState::Unknown,
              .diagnostic = "Miniaudio device is transitioning or unavailable"};
    }
  }

  void setRenderTimingCallback(RenderTimingCallback callback, void *userData) override {
    timingCallback_ = callback;
    timingUserData_ = userData;
  }

  [[nodiscard]] RuntimeState runtimeState() const override { return callbackFormat_.read(state_); }
  [[nodiscard]] std::optional<bool> outputIsBluetooth([[maybe_unused]] bool refresh = false) const override {
#if TARGET_OS_IPHONE
    return IOSAudioOutputIsBluetooth();
#elif TARGET_OS_ANDROID
    return AndroidAudioOutputIsBluetooth(androidOutputId_.load());
#elif TARGET_OS_WINDOWS || TARGET_OS_LINUX
    if (!isStarted()) return std::nullopt;
    return desktopProcessOutputIsBluetooth(refresh);
#else
    return std::nullopt;
#endif
  }


private:
#if TARGET_OS_ANDROID
  // Capture only while the backend owns a stable stream (initialization or
  // start/reroute notification); polling the raw stream can race its replacement.
  void captureAndroidOutputId() {
    int id = -1;
    if (device_.pContext && device_.pContext->backend == ma_backend_aaudio &&
        device_.aaudio.pStreamPlayback) {
      using GetDeviceId = int32_t (*)(void *);
      auto query = reinterpret_cast<GetDeviceId>(dlsym(device_.pContext->aaudio.hAAudio,
                                                      "AAudioStream_getDeviceId"));
      if (query) id = query(device_.aaudio.pStreamPlayback);
    }
    androidOutputId_.store(id);
  }
  std::atomic<int> androidOutputId_{-1};
#endif

#if TARGET_OS_IPHONE
  static void outputBoundary(ma_device *device, ma_bool32 begin,
                              ma_uint32 frameCount) {
    auto *self = static_cast<MiniaudioStream *>(device->pUserData);
    if (begin) {
      self->callbackFormat_.record(frameCount, device->playback.internalSampleRate);
    }
  }
#endif
  static void dataCallback(ma_device *device, void *output, const void *,
                           ma_uint32 frameCount) {
    auto *self = static_cast<MiniaudioStream *>(device->pUserData);
    if (self == nullptr || self->renderCallback_ == nullptr) {
      fillSilence(output, frameCount,
                  static_cast<int>(device->playback.channels));
      return;
    }
    RenderTiming timing;
    bool nativeBoundary = false;
#if TARGET_OS_IPHONE
    nativeBoundary = device->pContext->backend == ma_backend_coreaudio;
    if (nativeBoundary && device->coreaudio.outputHostTimeValid && device->sampleRate > 0 &&
        device->sampleRate == device->playback.internalSampleRate) {
      timing.outputSteadyMicros = self->hostTimestampSession_.toSteadyMicros(
          input::apple::hostTicksToMicros(device->coreaudio.outputHostTime)) +
          static_cast<std::int64_t>(device->coreaudio.outputAppFramesRendered *
                                    1000000ULL / device->sampleRate);
      timing.outputTimestampKnown = true;
    }
    if (nativeBoundary) device->coreaudio.outputAppFramesRendered += frameCount;
#endif
    if (!nativeBoundary) self->callbackFormat_.record(
        frameCount, device->sampleRate);
    if (self->timingCallback_) self->timingCallback_(timing, self->timingUserData_);
    self->renderCallback_(output, frameCount,
                          static_cast<int>(device->playback.channels),
                          self->renderUserData_);
  }

  StreamRequest request_;
  RenderCallback renderCallback_ = nullptr;
  void *renderUserData_ = nullptr;
  RenderTimingCallback timingCallback_ = nullptr;
  void *timingUserData_ = nullptr;
  CallbackFormat callbackFormat_;
#if TARGET_OS_IPHONE
  input::apple::HostToSteadyTimestampSession hostTimestampSession_;
#endif
  ma_device device_{};
  RuntimeState state_;
  bool initialized_ = false;
};

class MiniaudioFactory final : public IBackendFactory {
public:
  [[nodiscard]] Capabilities capabilities() const override {
#if TARGET_OS_IPHONE
    return {.canSelectBufferFrames = true,
            .outputDevices = {{.name = "System Output", .isDefault = true,
                               .bufferFrames = {0, 64, 128, 256, 512, 1024}}}};
#else
    return {.outputDevices = {{.name = "System Output", .isDefault = true}}};
#endif
  }

  std::unique_ptr<IBackend> open(const StreamRequest &request,
                                 RenderCallback renderCallback,
                                 void *renderUserData,
                                 std::string &errorMessage) override {
    errorMessage.clear();
    const bool supportedBuffer =
#if TARGET_OS_IPHONE
        request.bufferFrames == 0 || request.bufferFrames == 64 ||
        request.bufferFrames == 128 || request.bufferFrames == 256 ||
        request.bufferFrames == 512 || request.bufferFrames == 1024;
#else
        request.bufferFrames == 0;
#endif
    if (!request.deviceId.empty() || request.sampleRate != 0 || !supportedBuffer) {
      errorMessage =
          "This platform uses the system-managed audio device and latency";
      return nullptr;
    }
    auto stream = std::make_unique<MiniaudioStream>(
        request, renderCallback, renderUserData, errorMessage);
    return stream->valid() ? std::move(stream) : nullptr;
  }
};

#if TARGET_OS_DESKTOP || TARGET_OS_LINUX

// PortAudio enumeration is fixed at initialization. The gameplay and
// preview factories share one lifetime and may only reset it when every
// stream has closed. No callback enters this control mutex.
struct PortAudioCatalog {
  std::recursive_mutex mutex;
  unsigned factories = 0, streams = 0;
  bool initialized = false;
  std::string session;
  std::map<std::string, std::vector<std::uint32_t>> rates;
  bool prepare(std::string &error) {
    if (initialized && streams == 0) {
      (void)Pa_Terminate();
      initialized = false;
      rates.clear();
    }
    if (initialized) return true;
    const auto result = Pa_Initialize();
    if (result == paNoError) {
      initialized = true;
      return true;
    }
    error = std::string("PortAudio init failed: ") + Pa_GetErrorText(result);
    return false;
  }
  void releaseUnused() {
    if (initialized && !factories && !streams) {
      (void)Pa_Terminate();
      initialized = false;
      rates.clear();
    }
  }
};

PortAudioCatalog &portAudioCatalog() {
  static PortAudioCatalog catalog;
  return catalog;
}

struct PortAudioDeviceRecord {
  DeviceInfo info;
  bool native = false;
  std::string address;
  PaDeviceIndex index = paNoDevice;
  double defaultSampleRate = 0.0;
  double defaultLowOutputLatency = 0.0;
};

std::vector<PortAudioDeviceRecord> enumeratePortAudioDevices(bool queryRates) {
  constexpr std::array<std::uint32_t, 6> sampleRates{44100, 48000,  88200,
                                                     96000, 176400, 192000};
  constexpr std::array<std::uint32_t, 7> bufferFrames{0,   64,   128, 256,
                                                      512, 1024, 2048};

  std::vector<PortAudioDeviceRecord> result;
  const int deviceCount = Pa_GetDeviceCount();
  if (deviceCount < 0) {
    return result;
  }
  const PaDeviceIndex defaultOutput = Pa_GetDefaultOutputDevice();
  std::optional<std::vector<portaudio_endpoints::Endpoint>> endpoints;
  std::string nativeHost;
  std::map<std::string, unsigned> labels;
  for (PaDeviceIndex index = 0; index < deviceCount; ++index) {
    const PaDeviceInfo *device = Pa_GetDeviceInfo(index);
    if (device == nullptr || device->maxOutputChannels <= 0) {
      continue;
    }
    const PaHostApiInfo *host = Pa_GetHostApiInfo(device->hostApi);
    const std::string hostName =
        host != nullptr && host->name != nullptr ? host->name : "unknown";
    const std::string deviceName =
        device->name != nullptr ? device->name : "Unnamed Output";
    const auto label = hostName + " — " + deviceName;
    PortAudioDeviceRecord record;
    record.info.name = label;
    record.info.isDefault = index == defaultOutput;
    if (host && host->type == portaudio_endpoints::nativeHost) {
      if (nativeHost.empty()) {
        nativeHost = hostName;
        endpoints = portaudio_endpoints::snapshot();
      }
      if (endpoints) {
        const auto address = portaudio_endpoints::address(index, deviceName);
        if (!address.empty()) {
          const auto endpoint = std::ranges::find_if(*endpoints, [&](const auto &entry) {
            return entry.address == address;
          });
          if (endpoint == endpoints->end()) continue; // Unplugged since Pa_Initialize.
          record.address = address;
          record.info.id = portaudio_endpoints::identifier(endpoint->key);
          record.native = !record.info.id.empty();
          record.info.isDefault = endpoint->isDefault;
          endpoints->erase(endpoint);
        }
      }
    }
    // Consume known mono endpoints above so they cannot be mistaken for
    // newly attached outputs that PortAudio has not enumerated yet.
    if (device->maxOutputChannels < kOutputChannels) continue;
    if (record.info.id.empty()) {
      // No durable identifier was provided. Allow an explicit choice in
      // this session, never restore a prior catalog's ordinal automatically.
      record.info.id = "portaudio-session:" + portAudioCatalog().session + ":" +
          stable_hash::hex64(stable_hash::fnv1a64(label)) + ":" + std::to_string(index);
    }

    PaStreamParameters parameters{};
    parameters.device = index;
    parameters.channelCount = kOutputChannels;
    parameters.sampleFormat = paInt16;
    parameters.suggestedLatency = device->defaultLowOutputLatency;

    if (queryRates) {
      auto &rates = portAudioCatalog().rates;
      const auto cacheKey = record.info.id + ":" + std::to_string(index) + ":" +
          std::to_string(device->defaultSampleRate);
      auto [cached, first] = rates.try_emplace(cacheKey);
      if (first) {
        for (const auto rate : sampleRates) {
          if (Pa_IsFormatSupported(nullptr, &parameters, static_cast<double>(rate)) ==
              paFormatIsSupported) cached->second.push_back(rate);
        }
      }
      record.info.sampleRates = cached->second;
    }
    record.index = index;
    record.defaultSampleRate = device->defaultSampleRate;
    record.defaultLowOutputLatency = device->defaultLowOutputLatency;
    std::optional<NativeBufferFrameLimits> nativeBufferLimits;
#if TARGET_OS_WINDOWS
    if (host != nullptr && host->type == paASIO) {
      long minimum = 0;
      long maximum = 0;
      long preferred = 0;
      long granularity = 0;
      if (PaAsio_GetAvailableBufferSizes(index, &minimum, &maximum, &preferred,
                                         &granularity) == paNoError &&
          minimum > 0 && maximum >= minimum && preferred > 0 &&
          maximum <= std::numeric_limits<std::uint32_t>::max() &&
          preferred <= std::numeric_limits<std::uint32_t>::max() &&
          granularity >= -1 &&
          granularity <= std::numeric_limits<std::int32_t>::max()) {
        nativeBufferLimits = {
            .minimum = static_cast<std::uint32_t>(minimum),
            .maximum = static_cast<std::uint32_t>(maximum),
            .preferred = static_cast<std::uint32_t>(preferred),
            .granularity = static_cast<std::int32_t>(granularity),
        };
      }
    }
#endif
    record.info.bufferFrames =
        SelectPortAudioBufferFrameOptions(bufferFrames, nativeBufferLimits);
    ++labels[record.info.name];
    result.push_back(std::move(record));
  }
  // Hot-plugged devices are visible while the old stream is still live.
  // Automatic rate/buffer are always available. Reopen enumerates PortAudio
  // again after the old stream closes, before using a new native index.
  if (endpoints && queryRates && portAudioCatalog().streams > 0) {
    for (const auto &endpoint : *endpoints) {
      if (endpoint.key.empty()) continue;
      PortAudioDeviceRecord record;
      record.info.id = portaudio_endpoints::identifier(endpoint.key);
      record.info.name = nativeHost + " — " + endpoint.name;
      record.address = endpoint.address;
      record.info.isDefault = endpoint.isDefault;
      record.native = true;
      ++labels[record.info.name];
      result.push_back(std::move(record));
    }
  }
  std::map<std::string, unsigned> ids;
  const bool hasSystemDefault = std::ranges::any_of(result, [](const auto &record) {
    return record.native && record.info.isDefault;
  });
  for (const auto &record : result) ++ids[record.info.id];
  for (auto &record : result) {
    if (hasSystemDefault && !record.native) record.info.isDefault = false;
    if (ids[record.info.id] > 1) {
      record.native = false;
      record.info.id = "portaudio-session:" + portAudioCatalog().session + ":" +
          std::to_string(record.index);
    }
    if (labels[record.info.name] <= 1) continue;
    if (record.native) record.info.name += " [" + record.info.id.substr(record.info.id.size() - 6) + "]";
    else record.info.name += " [" + std::to_string(record.index + 1) + "]";
  }
  return result;
}

class PortAudioStream final : public IBackend {
public:
  PortAudioStream(const PortAudioDeviceRecord &device,
                  const StreamRequest &request, RenderCallback renderCallback,
                  void *renderUserData, std::string &errorMessage)
      : renderCallback_(renderCallback), renderUserData_(renderUserData) {
    PaStreamParameters parameters{};
    parameters.device = device.index;
    parameters.channelCount = kOutputChannels;
    parameters.sampleFormat = paInt16;
    parameters.suggestedLatency = device.defaultLowOutputLatency;
    const double sampleRate = request.sampleRate == 0
                                  ? device.defaultSampleRate
                                  : static_cast<double>(request.sampleRate);
    if (request.bufferFrames != 0 && sampleRate > 0.0) {
      parameters.suggestedLatency = request.bufferFrames / sampleRate;
    }
    const unsigned long frames = request.bufferFrames == 0
                                     ? paFramesPerBufferUnspecified
                                     : request.bufferFrames;
    const PaError result =
        Pa_OpenStream(&stream_, nullptr, &parameters, sampleRate, frames,
                      paNoFlag, &PortAudioStream::callback, this);
    if (result != paNoError) {
      errorMessage =
          std::string("PortAudio open failed: ") + Pa_GetErrorText(result);
      stream_ = nullptr;
      return;
    }
#if TARGET_OS_OSX
    // Name matching only proposes a CoreAudio index. Never start the
    // candidate unless the opened stream actually owns the selected UID.
    if (device.native && portaudio_endpoints::streamIdentifier(stream_) != device.info.id) {
      (void)Pa_CloseStream(stream_);
      stream_ = nullptr;
      errorMessage = "Requested CoreAudio output changed";
      return;
    }
#endif
    ++portAudioCatalog().streams;
    state_.request = request;
    state_.activeDeviceId = device.info.id;
    state_.effectiveSampleRate = static_cast<std::uint32_t>(sampleRate + 0.5);
    state_.effectiveBufferFrames = request.bufferFrames;
    if (const PaStreamInfo *info = Pa_GetStreamInfo(stream_); info != nullptr) {
      state_.effectiveSampleRate =
          static_cast<std::uint32_t>(info->sampleRate + 0.5);
      state_.effectiveLatencyMs = info->outputLatency * 1000.0;
    }
  }

  ~PortAudioStream() override {
    if (stream_ != nullptr) {
      auto &catalog = portAudioCatalog();
      std::lock_guard lock(catalog.mutex);
      if (!stopped_ && observeState().state != audio::playback::BackendRunState::Stopped) {
        (void)Pa_AbortStream(stream_);
      }
      (void)Pa_CloseStream(stream_);
      --catalog.streams;
      catalog.releaseUnused();
    }
  }

  [[nodiscard]] bool valid() const { return stream_ != nullptr; }

  bool start(std::string &errorMessage) override {
    if (stream_ == nullptr) {
      errorMessage = "PortAudio stream is unavailable";
      return false;
    }
    // Pa_OpenStream creates a stopped stream. An unrelated detached
    // device can temporarily make status queries fail even on a fresh one.
    if (!stopped_) {
      const auto observed = observeState();
      if (observed.state == audio::playback::BackendRunState::Running) return true;
      if (observed.state == audio::playback::BackendRunState::Unknown) {
        errorMessage = observed.diagnostic;
        return false;
      }
    }
    // Calibrate API clock epochs outside the callback. DAC time itself comes
    // from PortAudio; outputLatency is never added to the playback clock.
    const auto before = steadyMicros();
    const double nativeNow = Pa_GetStreamTime(stream_);
    const auto after = steadyMicros();
    nativeEpochSeconds_ = nativeNow;
    steadyEpochMicros_ = before + (after - before) / 2;
    nativeEpochValid_ = std::isfinite(nativeNow) && nativeNow > 0.0;
    stopped_ = false;
    const PaError result = Pa_StartStream(stream_);
    if (result != paNoError) {
      errorMessage =
          std::string("PortAudio start failed: ") + Pa_GetErrorText(result);
      return false;
    }
    return true;
  }

  bool stop(std::string &errorMessage) override {
    if (stream_ == nullptr) {
      return true;
    }
    const auto observed = observeState();
    if (observed.state == audio::playback::BackendRunState::Stopped) {
      stopped_ = true;
      return true;
    }
    // A disconnected device may reject status queries indefinitely.
    // Wait for abort to quiesce its callback before the caller closes it.
    const PaError result = observed.state == audio::playback::BackendRunState::Unknown
                               ? Pa_AbortStream(stream_) : Pa_StopStream(stream_);
    if (result != paNoError && result != paStreamIsStopped) {
      errorMessage =
          std::string("PortAudio stop failed: ") + Pa_GetErrorText(result);
      return false;
    }
    stopped_ = true;
    return true;
  }

  [[nodiscard]] bool isStarted() const override {
    return observeState().state == audio::playback::BackendRunState::Running;
  }

  [[nodiscard]] audio::playback::BackendStateObservation
  observeState() const override {
    if (stream_ == nullptr) {
      return {.state = audio::playback::BackendRunState::Unknown,
              .diagnostic = "PortAudio stream is unavailable"};
    }
    const PaError state = Pa_IsStreamStopped(stream_);
    return audio::playback::InterpretStoppedQueryResult(
        state, state < 0 ? std::string("PortAudio state query failed: ") +
                               Pa_GetErrorText(state)
                         : std::string{});
  }

  void setRenderTimingCallback(RenderTimingCallback callback, void *userData) override {
    timingCallback_ = callback;
    timingUserData_ = userData;
  }

  [[nodiscard]] RuntimeState runtimeState() const override { return callbackFormat_.read(state_); }
  [[nodiscard]] std::optional<bool> outputIsBluetooth(bool refresh = false) const override {
    return desktopOutputIsBluetooth(stream_, refresh);
  }


private:
  static int callback(const void *, void *output, unsigned long frameCount,
                      const PaStreamCallbackTimeInfo *timeInfo, PaStreamCallbackFlags flags,
                      void *userData) {
    auto *self = static_cast<PortAudioStream *>(userData);
    if (self == nullptr || self->renderCallback_ == nullptr ||
        frameCount > std::numeric_limits<std::uint32_t>::max()) {
      fillSilence(output,
                  static_cast<std::uint32_t>(std::min<unsigned long>(
                      frameCount, std::numeric_limits<std::uint32_t>::max())),
                  kOutputChannels);
      return paContinue;
    }
    RenderTiming timing;
    if (self->nativeEpochValid_ && timeInfo != nullptr &&
        std::isfinite(timeInfo->outputBufferDacTime) && timeInfo->outputBufferDacTime > 0.0) {
      const double deltaMicros = (timeInfo->outputBufferDacTime -
                                  self->nativeEpochSeconds_) * 1000000.0;
      if (std::isfinite(deltaMicros) && std::abs(deltaMicros) < 1.0e15) {
        timing.outputSteadyMicros = self->steadyEpochMicros_ +
                                    static_cast<std::int64_t>(deltaMicros);
        timing.outputTimestampKnown = true;
      }
    }
    (void)flags;
    self->callbackFormat_.record(static_cast<std::uint32_t>(frameCount),
        self->state_.effectiveSampleRate);
    if (self->timingCallback_) self->timingCallback_(timing, self->timingUserData_);
    self->renderCallback_(output, static_cast<std::uint32_t>(frameCount),
                          kOutputChannels, self->renderUserData_);
    return paContinue;
  }

  RenderCallback renderCallback_ = nullptr;
  void *renderUserData_ = nullptr;
  RenderTimingCallback timingCallback_ = nullptr;
  void *timingUserData_ = nullptr;
  CallbackFormat callbackFormat_;
  double nativeEpochSeconds_ = 0.0;
  std::int64_t steadyEpochMicros_ = 0;
  bool nativeEpochValid_ = false;
  bool stopped_ = true;
  PaStream *stream_ = nullptr;
  RuntimeState state_;
};

class PortAudioFactory final : public IBackendFactory {
public:
  PortAudioFactory() {
    auto &catalog = portAudioCatalog();
    std::lock_guard lock(catalog.mutex);
    if (!catalog.factories) {
      static std::uint64_t sequence = 0;
      catalog.session = std::to_string(steadyMicros()) + "-" + std::to_string(++sequence);
    }
    ++catalog.factories;
  }

  ~PortAudioFactory() override {
    auto &catalog = portAudioCatalog();
    std::lock_guard lock(catalog.mutex);
    --catalog.factories;
    catalog.releaseUnused();
  }

  [[nodiscard]] Capabilities capabilities() const override {
    auto &catalog = portAudioCatalog();
    std::lock_guard lock(catalog.mutex);
    std::string error;
    if (!catalog.prepare(error)) return {};
    Capabilities result{.canSelectOutputDevice = true,
                        .canSelectSampleRate = true,
                        .canSelectBufferFrames = true};
    for (const auto &record : enumeratePortAudioDevices(true)) {
      result.outputDevices.push_back(record.info);
    }
    return result;
  }

  std::unique_ptr<IBackend> open(const StreamRequest &request,
                                 RenderCallback renderCallback,
                                 void *renderUserData,
                                 std::string &errorMessage) override {
    errorMessage.clear();
    auto &catalog = portAudioCatalog();
    std::lock_guard lock(catalog.mutex);
    if (!catalog.prepare(errorMessage)) return nullptr;
    const auto devices = enumeratePortAudioDevices(false);
    const PortAudioDeviceRecord *selected = nullptr;
    if (request.deviceId.empty()) {
      const auto defaultDevice = std::find_if(
          devices.begin(), devices.end(),
          [](const auto &device) { return device.info.isDefault; });
      if (defaultDevice != devices.end()) {
        selected = &*defaultDevice;
      } else if (!devices.empty()) {
        selected = &devices.front();
      }
    } else {
      const auto exact = std::find_if(
          devices.begin(), devices.end(), [&](const auto &device) {
            return device.info.id == request.deviceId;
          });
      if (exact != devices.end()) {
        selected = &*exact;
      }
    }
    if (selected == nullptr || selected->index == paNoDevice) {
      errorMessage = request.deviceId.empty()
                         ? "No PortAudio output device is available"
                         : "Requested PortAudio output device is unavailable";
      return nullptr;
    }
    if (request.bufferFrames != 0 &&
        !std::ranges::contains(selected->info.bufferFrames,
                               request.bufferFrames)) {
      errorMessage = "Requested PortAudio buffer size is unsupported";
      return nullptr;
    }
    auto stream = std::make_unique<PortAudioStream>(
        *selected, request, renderCallback, renderUserData, errorMessage);
#if TARGET_OS_OSX
    // A pair of identical names may be ordered differently by the two
    // enumerators. Check each candidate's actual UID before starting it.
    if (!stream->valid() && selected->native) {
      for (const auto &other : devices) {
        if (!other.native || other.index == paNoDevice || other.index == selected->index ||
            other.address != selected->address) continue;
        auto candidate = other;
        candidate.info.id = selected->info.id;
        stream = std::make_unique<PortAudioStream>(
            candidate, request, renderCallback, renderUserData, errorMessage);
        if (stream->valid()) {
          errorMessage.clear();
          break;
        }
      }
    }
#endif
    return stream->valid() ? std::move(stream) : nullptr;
  }
};

class DesktopAudioFactory final : public IBackendFactory {
public:
  DesktopAudioFactory() {
    try {
      portAudio_ = std::make_unique<PortAudioFactory>();
    } catch (const std::exception &) {
      portAudio_.reset();
    }
  }

  [[nodiscard]] Capabilities capabilities() const override {
    if (portAudio_ != nullptr) {
      auto result = portAudio_->capabilities();
      if (!result.outputDevices.empty()) {
        return result;
      }
    }
    return fallback_.capabilities();
  }

  std::unique_ptr<IBackend> open(const StreamRequest &request,
                                 RenderCallback renderCallback,
                                 void *renderUserData,
                                 std::string &errorMessage) override {
    if (portAudio_ != nullptr) {
      auto stream = portAudio_->open(request, renderCallback, renderUserData,
                                     errorMessage);
      if (stream != nullptr) {
        return stream;
      }
    }
    const bool isDefaultRequest = request.deviceId.empty() &&
                                  request.sampleRate == 0 &&
                                  request.bufferFrames == 0;
    if (!isDefaultRequest) {
      if (errorMessage.empty()) {
        errorMessage = "Requested PortAudio configuration is unavailable";
      }
      return nullptr;
    }
    std::string fallbackError;
    auto fallback =
        fallback_.open(request, renderCallback, renderUserData, fallbackError);
    if (fallback != nullptr) {
      errorMessage.clear();
      return fallback;
    }
    if (errorMessage.empty()) {
      errorMessage = std::move(fallbackError);
    }
    return nullptr;
  }

private:
  std::unique_ptr<PortAudioFactory> portAudio_;
  MiniaudioFactory fallback_;
};

#endif

} // namespace

std::unique_ptr<IBackendFactory> CreatePlatformBackendFactory() {
#if TARGET_OS_DESKTOP || TARGET_OS_LINUX
  return std::make_unique<DesktopAudioFactory>();
#else
  return std::make_unique<MiniaudioFactory>();
#endif
}

} // namespace audio
