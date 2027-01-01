#pragma once

#include "PagedPcmSound.h"
#include "PlaybackRate.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace player_settings {
struct AudioSettings;
}

namespace audio {

namespace time_stretch { class Cursor; }

enum class Bus : std::uint8_t { Bgm, Keysound, System, MenuSfx, GameplaySfx, Preview };

// These voices outlive the chart clock and remain audible while it is stopped.
constexpr bool IsSystemBus(Bus bus) noexcept {
  return bus == Bus::System || bus == Bus::MenuSfx || bus == Bus::GameplaySfx ||
         bus == Bus::Preview;
}

struct Volumes {
  float master = 1.0f;
  float bgm = 1.0f;
  float keysound = 1.0f;
  float menuSfx = 1.0f;
  float gameplaySfx = 1.0f;
};

float EffectiveGain(Bus bus, const Volumes &volumes);
Volumes VolumesFromSettings(const player_settings::AudioSettings &settings);

std::optional<std::size_t>
ProjectedResampledPcmSampleCount(std::size_t sourceSamples, int channels,
                                 int sourceRate, int targetRate) noexcept;
bool ResampledPcmFitsSampleBudget(std::size_t sourceSamples, int channels,
                                  int sourceRate, int targetRate,
                                  std::size_t maximumCombinedSamples) noexcept;
// Cancellation discards the output; no partial PCM is returned.
std::vector<short> ResamplePcm(std::span<const short> source, int channels,
                               int sourceRate, int targetRate,
                               const std::atomic_bool *cancelled = nullptr,
                               std::size_t durationFrames = 0,
                               int durationSampleRate = 0);

} // namespace audio

struct SoundData {
  SoundData() = default;
  SoundData(const SoundData &) = delete;
  SoundData &operator=(const SoundData &) = delete;

  size_t currentFrame = 0;
  int channels = 0;
  int sourceSampleRate = 0;
  bool playing = false;
  bool monophonic = false;
  // Immutable loader-owned elementary sounds. Callback expansion allocates nothing.
  std::vector<std::shared_ptr<SoundData>> layers;
  // Callback-owned (or accessed with the backend stopped). Monotonic for this
  // owner's lifetime: false proves no scheduled entry can refer to this owner.
  bool hasBeenScheduled = false;
  // During loading this may hold native PCM. Published owners alias outputData;
  // subsequent device-rate changes resample the retained output, not the file.
  bool sourceIsOriginal = true;
  // Keep the original duration as integers so repeated device-rate changes do
  // not accumulate ceil-rounding frames after the original samples are freed.
  size_t durationFrameCount = 0;
  int durationSampleRate = 0;
  audio::SharedPcmBuffer sourceData;
  audio::SharedPcmBuffer outputData;
  // Install before callbacks start; producer publishes through this fixed owner.
  // Paged metadata supplies channels/frame count instead of the fields below.
  std::shared_ptr<audio::PagedPcmSound> pagedOutput;
  size_t sourceFrameCount = 0;
  size_t outputFrameCount = 0;
  // Loader/confirmed-stopped-backend only. Does not touch callback playback state.
  void retainOutputPcm(int rate) {
    if (!layers.empty() || pagedOutput) return;
    if (durationSampleRate == 0 && channels > 0) {
      durationFrameCount = sourceData.size() / static_cast<size_t>(channels);
      durationSampleRate = sourceSampleRate;
    }
    sourceIsOriginal = sourceIsOriginal && sourceSampleRate == rate;
    sourceData = outputData;
    sourceSampleRate = rate;
    sourceFrameCount = outputFrameCount;
  }
  std::atomic_bool retired{false};
  std::atomic<std::uint64_t> ownerControlAcknowledgedSequence{0};
};

struct PlayingSound {
  SoundData *soundData = nullptr;
  SoundData *groupOwner = nullptr;
  audio::Bus bus = audio::Bus::Bgm;
  std::uint64_t sourceFrameQ32 = 0;
  std::uint32_t outputOffsetFrames = 0;
  std::uint32_t outputEndOffsetFrames = std::numeric_limits<std::uint32_t>::max();
  float gain = 1.0F;
  bool loop = false;
  std::uint64_t voiceId = 0;
};

struct ScheduledSound {
  SoundData *soundData = nullptr;
  audio::Bus bus = audio::Bus::Bgm;
  long long startMicros = 0;
  std::uint64_t sequence = 0;
  size_t startFrame = 0;
  std::uint32_t startFractionQ32 = 0;
  float gain = 1.0F;
  bool loop = false;
  std::uint64_t voiceId = 0;
  bool setVoiceGain = false;
};

enum class AudioCommandType : std::uint8_t {
  PlayNow,
  Schedule,
  SetVoiceGain,
  StopOwner,
  StopAll
};

enum class AudioCommandAdmission : std::uint8_t {
  Ordinary,
  OwnerControl,
  OwnerRetirement,
};

struct AudioCommand {
  AudioCommandType type = AudioCommandType::StopAll;
  SoundData *soundData = nullptr;
  audio::Bus bus = audio::Bus::Bgm;
  long long startMicros = 0;
  std::uint64_t sequence = 0;
  size_t startFrame = 0;
  std::uint32_t startFractionQ32 = 0;
  float gain = 1.0F;
  bool loop = false;
  std::uint64_t voiceId = 0;
  std::atomic_bool *acknowledgement = nullptr;
  std::uint64_t submissionSequence = 0;
  AudioCommandAdmission admission = AudioCommandAdmission::Ordinary;
};

constexpr size_t kMaxActiveSounds = 512;
constexpr size_t kInitialScheduledSoundCapacity = 65536;
constexpr size_t kAudioCommandQueueSize = 4096;
constexpr size_t kOwnerControlCommandQueueSize = 4096;
constexpr size_t kCombinedAudioCommandQueueSize =
    kAudioCommandQueueSize + 2 * kOwnerControlCommandQueueSize;
constexpr size_t kRealtimeAudioCommandQueueSize = 1024;

struct RealtimeAudioCommandReservation {
  std::uint32_t cursor = 0;
};

// Indexing is relative to the first pending event, even after the storage wraps.
// Advancing the schedule never relocates future events or allocates memory.
class ScheduledSoundBuffer {
public:
  explicit ScheduledSoundBuffer(size_t capacity)
      : storage_(std::make_unique<ScheduledSound[]>(capacity)),
        capacity_(capacity) {}

  ScheduledSound &operator[](size_t index) noexcept {
    return storage_[physicalIndex(index)];
  }
  const ScheduledSound &operator[](size_t index) const noexcept {
    return storage_[physicalIndex(index)];
  }

  // Allocation identity only; pending events are not necessarily contiguous.
  const ScheduledSound *get() const noexcept { return storage_.get(); }

  void consume(size_t count) noexcept { readCursor_ = physicalIndex(count); }
  void reset() noexcept { readCursor_ = 0; }

private:
  size_t physicalIndex(size_t index) const noexcept {
    const size_t position = readCursor_ + index;
    return position < capacity_ ? position : position - capacity_;
  }

  std::unique_ptr<ScheduledSound[]> storage_;
  size_t capacity_;
  size_t readCursor_ = 0;
};

struct AudioCallbackState {
  AudioCallbackState();
  ~AudioCallbackState();

  std::unique_ptr<PlayingSound[]> playingSounds;
  // Same slots as playingSounds, kept out of the preview preflight stack copy.
  std::unique_ptr<audio::time_stretch::Cursor[]> stretchCursors;
  size_t playingSoundCount = 0;
  ScheduledSoundBuffer scheduledSounds;
  size_t scheduledSoundCapacity = kInitialScheduledSoundCapacity;
  size_t scheduledSoundCount = 0;
  // Activate records one callback/chunk origin; Mix consumes the existing ring
  // at sample boundaries, reusing slots only after their audible prefix is mixed.
  bool scheduledMixPending = false;
  std::int64_t scheduledMixOriginFrame = 0;
  int scheduledMixSampleRate = 0;
  int scheduledMixRatePercent = 100;
  std::uint32_t scheduledMixFrames = 0;
  std::uint32_t scheduledMixBufferOffset = 0;
  std::unique_ptr<AudioCommand[]> commandQueue;
  std::atomic<std::uint32_t> commandReadCursor{0};
  std::atomic<std::uint32_t> commandWriteCursor{0};
  std::atomic<std::uint32_t> ordinaryCommandCount{0};
  std::atomic<std::uint32_t> ownerControlCommandCount{0};
  std::atomic<std::uint32_t> ownerRetirementCommandCount{0};
  std::atomic<std::uint64_t> nextCommandSubmissionSequence{1};
  std::atomic<float> previewGain{1.0F};
  std::atomic<std::uint32_t> activeNonSystemVoices{0};
  std::atomic<std::uint32_t> scheduledNonSystemSounds{0};
  std::unique_ptr<AudioCommand[]> realtimeCommandQueue;
  std::atomic<std::uint32_t> realtimeCommandReadCursor{0};
  std::atomic<std::uint32_t> realtimeCommandWriteCursor{0};
};

namespace audio::playback {

enum class MixScope : std::uint8_t {
  // Mix every active bus. Used while the gameplay
  // clock is running.
  AllBuses,
  // Mix system music and both SFX groups, skipping Bgm/Keysound. Used while the
  // gameplay clock is stopped so select SEs / BGM / previews remain audible
  // without resuming gameplay audio.
  SystemOnly,
};

struct OutputRateCandidate {
  SoundData *soundData = nullptr;
  SharedPcmBuffer outputData;
  size_t outputFrameCount = 0;
};

struct OutputRateTransition {
  int previousSampleRate = 0;
  int targetSampleRate = 0;
  std::vector<OutputRateCandidate> candidates;
};

enum class BackendRunState : std::uint8_t { Stopped, Running, Unknown };

struct BackendStateObservation {
  BackendRunState state = BackendRunState::Unknown;
  std::string diagnostic;
};

struct BackendOperationResult {
  bool success = false;
  std::string diagnostic;
};

class IBackendLifecycle {
public:
  virtual ~IBackendLifecycle() = default;
  virtual BackendStateObservation observeState() const = 0;
  virtual int outputSampleRate() const = 0;
  virtual BackendOperationResult stopAndDrain() = 0;
  virtual BackendOperationResult start() = 0;
};

BackendStateObservation InterpretStoppedQueryResult(int result,
                                                    std::string diagnostic);
bool CanMutateCallbackStateDirectly(BackendRunState state) noexcept;
BackendOperationResult
ConfirmBackendStopped(IBackendLifecycle &backend,
                      const BackendStateObservation &initialState,
                      std::atomic<BackendRunState> &backendState);
BackendOperationResult EnsureBackendStartedAtOutputRate(
    IBackendLifecycle &backend, std::span<SoundData *const> sounds,
    AudioCallbackState &callbackState, int targetSampleRate,
    std::atomic<int> &currentSampleRate,
    std::atomic<int64_t> &audioClockFrameCursor,
    std::atomic<BackendRunState> &backendState);
BackendOperationResult
StopBackendAndClearCallbackState(IBackendLifecycle &backend,
                                 AudioCallbackState &callbackState,
                                 std::atomic<BackendRunState> &backendState);

size_t RemapFramePosition(size_t frame, int previousSampleRate,
                          int targetSampleRate);
std::optional<OutputRateTransition>
PrepareOutputRateTransition(std::span<SoundData *const> sounds,
                            int previousSampleRate, int targetSampleRate);
void CommitOutputRateTransition(OutputRateTransition transition,
                                AudioCallbackState &state);

bool AppendActiveSound(AudioCallbackState &state, SoundData *soundData, Bus bus,
                       std::uint32_t outputOffsetFrames, size_t startFrame = 0,
                       float gain = 1.0F, bool loop = false,
                       std::uint64_t voiceId = 0, std::uint32_t startFractionQ32 = 0);
bool InsertScheduledSound(AudioCallbackState &state,
                          const ScheduledSound &scheduledSound);
// Only call while the backend is confirmed stopped and callback state is owned
// exclusively. The realtime insertion path never allocates.
bool PrepareScheduledSoundCapacity(AudioCallbackState &state,
                                   size_t requiredCapacity) noexcept;
void ClearCallbackSounds(AudioCallbackState &state,
                          bool preserveSystemSounds = false);
void RemoveSound(AudioCallbackState &state, SoundData *soundData);
bool EnqueueCommand(AudioCallbackState &state, const AudioCommand &command,
                    std::uint64_t *submissionSequence = nullptr);
bool EnqueueOwnerControlCommand(AudioCallbackState &state,
                                const AudioCommand &command,
                                std::uint64_t *submissionSequence = nullptr);
bool EnqueueOwnerRetirementCommand(
    AudioCallbackState &state, const AudioCommand &command,
    std::uint64_t *submissionSequence = nullptr);
std::optional<RealtimeAudioCommandReservation>
TryReserveRealtimeCommand(const AudioCallbackState &state) noexcept;
bool CommitRealtimeCommand(
    AudioCallbackState &state, RealtimeAudioCommandReservation reservation,
    const AudioCommand &command) noexcept;
void DrainRealtimeCommands(AudioCallbackState &state) noexcept;
using CommandDrainSnapshotHook = void (*)(void *context);
void DrainCommands(AudioCallbackState &state,
                   CommandDrainSnapshotHook afterSnapshot = nullptr,
                   void *hookContext = nullptr);
// Read-only preflight for activation followed by mixing AllBuses. A false result
// requires the caller to leave schedule, voices and chart time unchanged. Uses
// no ownership operations, allocations, locks, decoding or file access.
// Admission follows sample boundaries, including monophonic replacement and
// retirement. Chunked callers may additionally preflight even dropped sources.
bool ScheduledMixReady(const AudioCallbackState &state,
                        long long bufferStartMicros, int sampleRate,
                        std::uint32_t frameCount, int playbackRatePercent,
                        std::uint32_t bufferOffsetFrames = 0,
                        bool includeAllDueSounds = false,
                        std::optional<std::int64_t> bufferStartFrame = std::nullopt) noexcept;
// Apply starts at offset zero and retain the common rounding origin. Later
// events are consumed by the following MixActiveSounds at their sample offset.
void ActivateScheduledSounds(AudioCallbackState &state,
                             long long bufferStartMicros, int sampleRate,
                             std::uint32_t frameCount, int playbackRatePercent,
                             std::uint32_t bufferOffsetFrames = 0,
                             std::optional<std::int64_t> bufferStartFrame = std::nullopt);
void MixActiveSounds(AudioCallbackState &state, std::span<float> mixBuffer,
                     std::uint32_t frameCount, int outputChannels,
                     float bgmGain, float keysoundGain,
                     PlaybackRate playback, int sampleRate,
                     MixScope scope = MixScope::AllBuses,
                     float menuSfxGain = 1.0F, float gameplaySfxGain = 1.0F);
inline void MixActiveSounds(AudioCallbackState &state, std::span<float> mixBuffer,
                            std::uint32_t frameCount, int outputChannels,
                            float bgmGain, float keysoundGain, int playbackRatePercent,
                            MixScope scope = MixScope::AllBuses,
                            float menuSfxGain = 1.0F, float gameplaySfxGain = 1.0F) {
  MixActiveSounds(state, mixBuffer, frameCount, outputChannels, bgmGain, keysoundGain,
                  PlaybackRate{.percent = playbackRatePercent}, 0, scope, menuSfxGain, gameplaySfxGain);
}

} // namespace audio::playback
