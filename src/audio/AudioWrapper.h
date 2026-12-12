#pragma once

#include "AudioMix.h"
#include "DecodedAssetCache.h"
#include "AudioDeviceManager.h"
#include "AudioOutputMeter.h"
#include "../settings/AudioVideoSettings.h"

#include <miniaudio.h>
#include <memory>
#include <string>
#include <vector>
#include "../path.h"
#include "../utils/Stopwatch.h"
#include <mutex>
#include <atomic>
#include <array>
#include <cmath>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <stop_token>
#include <unordered_map>

struct ScheduledAudioEvent;

// Simple Biquad Filter
struct Biquad {
  float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
  float z1 = 0.0f, z2 = 0.0f;
  float z1_r = 0.0f, z2_r = 0.0f; // For stereo (right channel)

  void processStereo(float *buffer, size_t frameCount);
  void setLowShelf(float fs, float f0, float gainDb, float Q = 0.707f);
  void setHighShelf(float fs, float f0, float gainDb, float Q = 0.707f);
};

// Reverb Helper Structures
struct CombFilter {
  std::vector<float> buffer;
  size_t index = 0;
  float feedback = 0.8f;
  float damp = 0.2f;
  float filterStore = 0.0f;

  void init(size_t size);
  float process(float input);
};

struct AllPassFilter {
  std::vector<float> buffer;
  size_t index = 0;
  float feedback = 0.5f;

  void init(size_t size);
  float process(float input);
};

struct PlateReverb {
  // Dattorro Plate Reverb constants
  AllPassFilter inputDiffuser[2];
  AllPassFilter decayDiffuser[2]; // In loop
  // Delays for tank
  // We need modulated delay lines for a true Dattorro, but for now we'll use
  // fixed delays to avoid complexity of LFO implementation in this step.
  // Enhanced structure: Pre-delay -> Input Diffusers -> Tank (Loops with
  // AllPass + Delay + LowPass)

  // Tank components
  CombFilter
      tankComb[2]; // Recycling simple combs as delays with feedback/damping
  AllPassFilter tankAllPass[2];

  float wet = 0.0f;
  float decay = 0.5f; // Reverb time
  bool initialized = false;

  void init(int sampleRate);
  void processStereo(float *buffer, size_t frameCount);
  void setMix(float mix);
  void setDecay(float decayTime);
};

struct SoftKneeCompressor {
  float thresholdDb = 0.0f;
  float ratio = 1.0f;
  float attack = 0.01f;
  float release = 0.1f;
  float envelope = 0.0f;
  float kneeWidthDb = 12.0f; // Soft knee width
  int sampleRate = 44100;
  bool enabled = false;

  void init(int rate);
  void processStereo(float *buffer, size_t frameCount);
  void setParams(float threshold, float ratio, float attack, float release);
};

struct AudioPresentationSegment {
  std::atomic<long long> micros{0};
  std::atomic<long long> wallMicros{0};
  std::atomic<long long> endMicros{0};
  std::atomic<long long> wallEndMicros{0};
  std::atomic<int> ratePercent{100};
};

constexpr size_t kAudioPresentationHistoryCapacity = 1024;

struct UserData {
  audio::AudioOutputMeter outputMeter;
  audio::RenderTiming pendingRenderTiming{};
  std::atomic_bool applicationSuspended{false};
  // Atomic tuples share the anchor's seqlock. Readers can inspect old native
  // presentation intervals while the callback replaces the oldest ring slot.
  std::array<AudioPresentationSegment, kAudioPresentationHistoryCapacity>
      audioPresentationHistory;
  std::atomic<std::uint64_t> audioPresentationSegmentCount{0};
  std::atomic<std::uint64_t> audioClockTimelineGeneration{0};
  Stopwatch *stopwatch;
  AudioCallbackState *callbackState;
  std::atomic<int> *sampleRate;
  std::atomic<long long> *audioClockBaseMicros;
  std::atomic<int64_t> *audioClockFrameCursor;
  std::atomic<long long> *audioClockAnchorMicros;
  std::atomic<long long> *audioClockAnchorWallMicros;
  std::atomic<long long> *audioClockAnchorEndMicros;
  std::atomic<int> *audioClockAnchorRatePercent;
  std::atomic<std::uint64_t> *audioClockAnchorSequence;
  std::atomic_flag *audioClockAnchorWriter;
  std::atomic<audio::PlaybackRate> *playbackRate;
  std::atomic<float> *bgmGain;
  std::atomic<float> *keysoundGain;
  std::atomic<float> *menuSfxGain = nullptr;
  std::atomic<float> *gameplaySfxGain = nullptr;
  std::atomic_bool *monoAudio;
  std::vector<float> *mixBuffer;
  Biquad *bassFilter;
  Biquad *trebleFilter;
  PlateReverb *reverb;
  SoftKneeCompressor *compressor;
};

class AudioWrapper;

namespace audio {

class ApplicationAudio;

struct VoiceRestorePosition {
  long long triggerMicros;
  long long originMicros;
};

struct SkinSoundHandle {
  std::uint64_t value = 0;
  [[nodiscard]] explicit operator bool() const noexcept { return value != 0; }
  auto operator<=>(const SkinSoundHandle &) const = default;
};

struct SkinSoundLoadResult {
  std::optional<SkinSoundHandle> handle;
  std::size_t decodedBytes = 0;
};

class RealtimeSoundHandle {
public:
  [[nodiscard]] bool valid() const noexcept {
    return soundData_ != nullptr &&
           !soundData_->retired.load(std::memory_order_acquire);
  }

private:
  friend class ::AudioWrapper;
  explicit RealtimeSoundHandle(std::shared_ptr<SoundData> soundData)
      : soundData_(std::move(soundData)) {}

  std::shared_ptr<SoundData> soundData_;
};

} // namespace audio

class AudioWrapper : public audio::IAudioRuntime {
public:
  AudioWrapper(Stopwatch *stopwatch);
  AudioWrapper(Stopwatch *stopwatch,
               std::unique_ptr<audio::IBackendFactory> injectedFactory);
  AudioWrapper(
      Stopwatch *stopwatch,
      std::unique_ptr<audio::playback::IBackendLifecycle> injectedBackend);
  ~AudioWrapper();
  // Loader-only reuse of the active preview session's immutable PCM buffers.
  void setDecodedAssetCache(std::shared_ptr<audio::DecodedAssetCache> cache);
  [[nodiscard]] bool hasCachedDecodedAsset(const path_t &path) const;
  [[nodiscard]] std::shared_ptr<audio::DecodedAssetCache> decodedAssetCacheSnapshot() const;
  // Loader-only snapshot of retained output PCM, including rate and duration.
  [[nodiscard]] std::shared_ptr<const audio::DecodedAssetCache::DecodedSound>
  decodedSoundSnapshot(const path_t &path) const;
  // Loader has validated the archive batch; retain only the ready output PCM.
  bool loadPreparedSound(const path_t &path,
                         const audio::DecodedAssetCache::DecodedSound &sound,
                         std::atomic<bool> &isCancelled, bool monophonic = false);
  bool loadSoundGroup(const path_t &path, const std::vector<path_t> &layers,
                       std::atomic<bool> &isCancelled);
  // Loader-only callback prepares dependent BMSON slices before native PCM is
  // released. It must finish synchronously and must not retain the source.
  // Slice-only sources pass retainSource=false to omit full-track playback PCM.
  using NativeSoundConsumer = std::function<bool(
      const std::shared_ptr<const audio::DecodedAssetCache::DecodedSound> &)>;
  bool loadSound(const path_t &path, std::atomic<bool> &isCancelled,
                 const NativeSoundConsumer &consumeNative = {}, bool retainSource = true);
  bool loadSoundFromMemory(const path_t &path,
                           std::vector<unsigned char> bytes,
                           std::atomic<bool> &isCancelled,
                           const NativeSoundConsumer &consumeNative = {}, bool retainSource = true,
                           const audio::DecodedAssetCache::ArchiveBatch *batch = nullptr);
  bool loadGeneratedSound(const path_t &path, std::vector<short> pcmData,
                          int channels, int sampleRate);
  void preloadSounds(const std::vector<path_t> &paths,
                     std::atomic<bool> &isCancelled);
  bool playSound(const path_t &path, audio::Bus bus,
                 long long startOffsetMicros = 0);
  bool playSound(const path_t &path, audio::Bus bus,
                 long long startOffsetMicros, float gain, std::uint64_t voiceId = 0,
                 std::optional<audio::VoiceRestorePosition> restore = std::nullopt);
  bool setKeysoundVoiceGain(std::uint64_t voiceId, float gain);
  [[nodiscard]] audio::SkinSoundLoadResult
  loadSkinSound(const path_t &path, std::atomic<bool> &isCancelled,
                std::size_t maximumEncodedBytes,
                std::size_t maximumTotalDecodedBytes,
                std::stop_token stop = {}) noexcept;
  bool playSkinSound(audio::SkinSoundHandle handle, float gain,
                     bool loop, audio::Bus bus = audio::Bus::System) noexcept;
  bool stopSkinSound(audio::SkinSoundHandle handle) noexcept;
  bool disposeSkinSound(audio::SkinSoundHandle handle) noexcept;
  bool retireSkinSoundForTeardown(audio::SkinSoundHandle handle) noexcept;
  bool playSkinSound(const path_t &path, float gain, bool loop);
  audio::playback::BackendOperationResult stopSkinSound(const path_t &path);
  audio::playback::BackendOperationResult disposeSkinSound(const path_t &path);
  bool scheduleSound(const path_t &path, audio::Bus bus, long long startMicros);
  bool stageScheduledSound(const path_t &path, audio::Bus bus,
                           long long startMicros, std::uint64_t voiceId = 0,
                           bool setVoiceGain = false, float gain = 1.0F);
  // Stopped backend only. Skip unmapped WAVs, but every mapped sound must
  // already have a playback owner before any part of the schedule is staged.
  bool stageScheduledSounds(std::span<const ScheduledAudioEvent> events,
                            const std::unordered_map<int, path_t> &paths);
  [[nodiscard]] std::optional<audio::RealtimeSoundHandle>
  resolveRealtimeSound(const path_t &path) const;
  [[nodiscard]] std::optional<RealtimeAudioCommandReservation>
  tryReserveRealtimeSoundCommand() const noexcept;
  bool commitRealtimeKeysound(RealtimeAudioCommandReservation reservation,
                              const audio::RealtimeSoundHandle &handle,
                              size_t startFrame = 0,
                              std::uint64_t voiceId = 0) noexcept;
  bool commitRealtimeVoiceGain(RealtimeAudioCommandReservation reservation,
                               std::uint64_t voiceId, float gain) noexcept;
  void cancelRealtimeSoundCommand(
      RealtimeAudioCommandReservation reservation) noexcept;
  std::optional<long long> getSoundDurationMicros(const path_t &path) const;
  bool canRestoreSound(const path_t &path, audio::VoiceRestorePosition position) const;
  long long getTimeMicros() const;
  [[nodiscard]] std::optional<long long>
  songTimeMicrosAtSteadyMicros(long long steadyMicros) const noexcept;
  void pauseClock();
  void resumeClock();
  // Platform lifecycle suspension covers System sounds as well as chart audio.
  // The callback still drains commands so owners can retire sounds safely.
  void setApplicationSuspended(bool suspended) noexcept {
    userData.applicationSuspended.store(suspended, std::memory_order_release);
  }
  [[nodiscard]] bool isClockPaused() const noexcept {
    return audioClockFrozen.load(std::memory_order_acquire);
  }
  void seekClock(long long micros);
  bool setPlaybackRate(audio::PlaybackRate rate, std::string &errorMessage);
  [[nodiscard]] audio::PlaybackRate playbackRate() const;
  audio::playback::BackendOperationResult startDevice();
  audio::playback::BackendOperationResult stopSounds();
  audio::playback::BackendOperationResult unloadSound(const path_t &path);
  audio::playback::BackendOperationResult
  pruneSounds(const std::vector<path_t> &paths);

  void setBassBoost(float db);
  void setTrebleBoost(float db);
  void setReverbMix(float mix);
  void setCompressor(float threshold, float ratio);
  [[nodiscard]] audio::Capabilities capabilities() const override;
  [[nodiscard]] audio::RuntimeState runtimeState() const override;
  [[nodiscard]] std::optional<bool> outputIsBluetooth(bool refresh = false) const override;
  bool restart(const audio::StreamRequest &request,
               std::string &errorMessage) override;
  bool restore(const audio::RuntimeState &previous,
               std::string &errorMessage) override;
  void setVolumes(const audio::Volumes &volumes) override;
  void setMonoAudio(bool enabled) override;
  void setVolumes(const player_settings::AudioSettings &settings);

  void setOutputAnalysisEnabled(bool enabled) noexcept { userData.outputMeter.setEnabled(enabled); }
  [[nodiscard]] float outputLevel() const noexcept { return userData.outputMeter.level(); }
  audio::Spectrum outputSpectrum() { return userData.outputMeter.spectrum(); }

  // Called after confirmed stop, before owner release, under the lifecycle lock.
  // The callback must not reenter this wrapper or restart the shared backend.
  audio::playback::BackendOperationResult unloadSounds(
      const std::function<audio::playback::BackendOperationResult()> &beforeDiscard = {});

private:
  friend class audio::ApplicationAudio;
  bool restartWithLifecycleLocked(const audio::StreamRequest &request,
                                   std::string &errorMessage);
  audio::playback::BackendOperationResult suspendRenderingWithLifecycleLocked();
  void openRealtimeSoundGate() noexcept;
  void closeRealtimeSoundGateAndWait() noexcept;
  void releaseRealtimeSoundReservation() const noexcept;
  template <typename FindPath>
  bool stageScheduledSoundsImpl(std::span<const ScheduledAudioEvent> events,
                                FindPath findPath);

  std::unique_ptr<audio::IBackendFactory> backendFactory;
  std::unique_ptr<audio::playback::IBackendLifecycle> backend;

  std::shared_ptr<audio::DecodedAssetCache> decodedAssetCache;
  std::vector<std::shared_ptr<SoundData>> soundDataList;
  AudioCallbackState callbackState;
  std::atomic<uint64_t> scheduledSoundSequence{0};
  mutable std::mutex deviceLifecycleMutex;
  std::mutex audioCommandMutex;
  std::unordered_map<path_t, size_t>
      soundDataIndexMap; // Map to store index of SoundData in soundDataList
  struct SkinSoundRecord {
    std::shared_ptr<SoundData> soundData;
    std::size_t decodedBytes = 0;
    std::uint64_t lastPlaySequence = 0;
    std::uint64_t pendingStopSequence = 0;
    std::uint64_t retirementSequence = 0;
  };
  std::unordered_map<std::uint64_t, SkinSoundRecord> skinSounds;
  std::vector<SkinSoundRecord> retiredSkinSounds;
  std::size_t skinSoundDecodedBytes = 0;
  std::uint64_t nextSkinSoundHandle = 0;
  mutable std::mutex soundDataListMutex;
  std::uint64_t soundLoadGeneration = 0;
  std::vector<float> mixBuffer;
  Biquad bassFilter;
  Biquad trebleFilter;
  PlateReverb reverb;
  SoftKneeCompressor compressor;
  std::atomic<int> currentSampleRate{44100};
  std::atomic<audio::playback::BackendRunState> backendState{
      audio::playback::BackendRunState::Unknown};
  std::atomic_bool realtimeSoundGateOpen{false};
  mutable std::atomic<std::uint32_t> realtimeSoundReservations{0};
  std::atomic<long long> audioClockBaseMicros{0};
  std::atomic<int64_t> audioClockFrameCursor{0};
  std::atomic<long long> audioClockAnchorMicros{0};
  std::atomic<long long> audioClockAnchorWallMicros{0};
  std::atomic<long long> audioClockAnchorEndMicros{0};
  std::atomic<int> audioClockAnchorRatePercent{100};
  std::atomic<std::uint64_t> audioClockAnchorSequence{0};
  std::atomic_flag audioClockAnchorWriter = ATOMIC_FLAG_INIT;
  mutable std::atomic<long long> audioClockPublishedMicros{0};
  std::atomic<long long> audioClockFrozenMicros{0};
  std::atomic_bool audioClockFrozen{false};
  // Publish mode and percent together to the callback and device snapshots.
  static_assert(std::atomic<audio::PlaybackRate>::is_always_lock_free);
  std::atomic<audio::PlaybackRate> activePlaybackRate{audio::PlaybackRate{}};
  std::atomic<float> bgmGain{1.0f};
  std::atomic<float> keysoundGain{1.0f};
  std::atomic<float> menuSfxGain{1.0f};
  std::atomic<float> gameplaySfxGain{1.0f};
  std::atomic_bool monoAudio{false};
  audio::RuntimeState runtimeState_;

  UserData userData;
  Stopwatch *stopwatch;

  bool loadDecodedSound(const path_t &path, audio::SharedPcmBuffer pcmData,
                        int channels, int sampleRate,
                        std::atomic<bool> &isCancelled,
                        const audio::DecodedAssetCache::DecodedSound *prepared = nullptr,
                         bool monophonic = false);
  void cleanupRetiredSkinSoundsLocked() noexcept;
  void refreshSkinSoundDecodedBytesLocked() noexcept;
  bool retireSkinSound(audio::SkinSoundHandle handle) noexcept;
  void initializeUserData();
  void invalidateNativePresentationHistory();
  void startBackendAfterConstruction();
  audio::playback::BackendOperationResult
  startDeviceWithLifecycleAndSoundLocked();
  audio::playback::BackendOperationResult
  stopSoundsWithLifecycleAndCommandLocked();
  audio::playback::BackendOperationResult
  mutateSkinSound(const path_t &, bool dispose);
  void clearCallbackState();
};
