#pragma once

#include "GameplaySimulation.h"
#include "CompletionCelebration.h"
#include "../../input/LanePressHistory.h"
#include "../../replay/ReplayPlayback.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <semaphore>
#include <span>
#include <thread>
#include <type_traits>
#include <vector>

namespace gameplay {

inline constexpr std::size_t kRealtimeGameplayIngressSize = 4096;
inline constexpr std::size_t kRealtimeGameplayTransactionHistorySize = 256;

enum class RealtimeGameplayInputType : std::uint8_t { Press, Release };

enum class RealtimeGameplayInputSource : std::uint8_t {
  Independent,
  Physical,
  Touch,
  LegacyAdapter,
};

struct TouchPress {
  enum class State : std::uint8_t { None, AwaitDirection, Pending, Accepted, Rejected };
  State state = State::None;
  std::uint64_t ticket = 0;
  bool operator==(const TouchPress &) const = default;
};

struct RealtimeGameplayInput {
  std::uint64_t epoch = 0;
  RealtimeGameplayInputType type = RealtimeGameplayInputType::Press;
  RealtimeGameplayInputSource source =
      RealtimeGameplayInputSource::Independent;
  int lane = -1;
  int compensateLane = -1;
  bool backSpin = false;
  // Analog turntables keep their gameplay direction held independently, but
  // Start/Select controls must consume their discrete position ticks rather
  // than frame-time repeats.
  bool analogScratch = false;
  std::int64_t steadyTimestampMicros = 0;
  std::int64_t inputDelayMicros = 0;
  bool hasReplayControl = false;
  replay::LogicalControl replayControl;
  bool replayOnly = false;
  std::uint64_t touchPressTicket = 0;
};

struct RealtimeGameplayAudioReservation {
  std::uintptr_t value = 0;
  bool requiresCommit = false;
};

struct RealtimeGameplayClock {
  void *context = nullptr;
  std::optional<std::int64_t> (*mapSteadyToSong)(void *, std::int64_t) =
      nullptr;
  std::optional<std::int64_t> (*currentSongTime)(void *) = nullptr;
};

struct RealtimeGameplayAudioSink {
  void *context = nullptr;
  bool (*reserve)(void *, NoteId, RealtimeGameplayAudioReservation &) =
      nullptr;
  bool (*commit)(void *, RealtimeGameplayAudioReservation, NoteId) = nullptr;
  void (*cancel)(void *, RealtimeGameplayAudioReservation, NoteId) = nullptr;
  bool (*setGain)(void *, RealtimeGameplayAudioReservation, NoteId, float) = nullptr;
};

enum class RealtimeGameplayFault : std::uint8_t {
  None,
  IngressOverflow,
  ClockUnavailable,
  AudioCapacityUnavailable,
  AudioCommitFailed,
  InternalConsistency,
};

struct RealtimeGameplayWorkerConfig {
  std::uint64_t epoch = 0;
  GameplaySimulationConfig simulation;
  RealtimeGameplayClock clock;
  RealtimeGameplayAudioSink audio;
  // Runs on the worker before input draining, never while suspended.
  struct InputMaintenance {
    void *context = nullptr;
    void (*run)(void *, std::int64_t steadyTimestampMicros) = nullptr;
  } inputMaintenance;
  bool inputTriggeredKeysounds = true;
  std::int64_t chatteringWindowMicros = 0;
  bool publishQuickRetryProjection = false;
  std::size_t maximumReplayInputTransitions =
      replay::kReplayLimits.maxInputTransitions;
  // Zero disables supplemental recording. Raw replay input remains independent.
  std::size_t maximumReplayJudgementUpdates = 0;
  std::optional<std::int64_t> activationSongTimeMicros;
  std::optional<std::int64_t> practiceCompletionSongTimeMicros;
};

struct RealtimeGameplayTransaction {
  std::uint64_t sequence = 0;
  GameplayInputResult result;
};

struct RealtimeGameplaySnapshot {
  std::uint64_t generation = 0;
  std::uint64_t transactionSequence = 0;
  // Complete compatibility state; publication and presentation use the journal
  // to update only changed identities while readers keep independent cursors.
  std::vector<NoteRuntimeState> noteStates;
  NoteStateChanges noteChanges;
  std::vector<bool> lanePressed;
  std::vector<bool> longNoteHoldingByLane;
  GameplayAttemptSnapshot attempt;
  // Retained independently of the bounded presentation transaction history.
  // The timestamp is song time here; the scene applies its visual offset.
  completion_celebration::State completionCelebration;
  quick_retry::Projection quickRetryProjection;
  SkinGameplayDynamicGraphState skinGameplayGraph;
  GaugeStateSnapshot gaugeState;
  std::array<JudgementFastSlowCount, JudgementCount> fastSlowCounts{};
  int fastCount = 0;
  int slowCount = 0;
  GameplayInputResult latestTransaction;
  std::array<RealtimeGameplayTransaction,
             kRealtimeGameplayTransactionHistorySize>
      transactions{};
  std::size_t transactionCount = 0;
  std::size_t replayEventCount = 0;
  GameplayTerminalReason terminalReason = GameplayTerminalReason::None;
};

template <typename T, std::size_t Capacity> class BoundedMpscQueue {
  static_assert(Capacity > 0);
  static_assert(std::is_trivially_copyable_v<T>);

public:
  BoundedMpscQueue() noexcept {
    for (std::size_t index = 0; index < Capacity; ++index) {
      slots_[index].sequence.store(index, std::memory_order_relaxed);
    }
  }

  bool tryPush(const T &value) noexcept {
    std::size_t position = enqueuePosition_.load(std::memory_order_relaxed);
    for (;;) {
      Slot &slot = slots_[position % Capacity];
      const std::size_t sequence =
          slot.sequence.load(std::memory_order_acquire);
      const auto difference = static_cast<std::intptr_t>(sequence) -
                              static_cast<std::intptr_t>(position);
      if (difference == 0) {
        if (enqueuePosition_.compare_exchange_weak(
                position, position + 1, std::memory_order_relaxed,
                std::memory_order_relaxed)) {
          slot.value = value;
          slot.sequence.store(position + 1, std::memory_order_release);
          return true;
        }
      } else if (difference < 0) {
        return false;
      } else {
        position = enqueuePosition_.load(std::memory_order_relaxed);
      }
    }
  }

  bool tryPop(T &result) noexcept {
    Slot &slot = slots_[dequeuePosition_ % Capacity];
    const std::size_t sequence =
        slot.sequence.load(std::memory_order_acquire);
    const auto difference = static_cast<std::intptr_t>(sequence) -
                            static_cast<std::intptr_t>(dequeuePosition_ + 1);
    if (difference != 0) {
      return false;
    }
    result = slot.value;
    slot.sequence.store(dequeuePosition_ + Capacity,
                        std::memory_order_release);
    ++dequeuePosition_;
    return true;
  }

private:
  struct Slot {
    std::atomic<std::size_t> sequence{0};
    T value{};
  };

  std::array<Slot, Capacity> slots_{};
  alignas(64) std::atomic<std::size_t> enqueuePosition_{0};
  alignas(64) std::size_t dequeuePosition_ = 0;
};

class RealtimeGameplayWorker {
public:
  class SnapshotLease {
  public:
    SnapshotLease() = default;
    SnapshotLease(const SnapshotLease &) = delete;
    SnapshotLease &operator=(const SnapshotLease &) = delete;
    SnapshotLease(SnapshotLease &&other) noexcept;
    SnapshotLease &operator=(SnapshotLease &&other) noexcept;
    ~SnapshotLease();

    [[nodiscard]] explicit operator bool() const noexcept {
      return snapshot_ != nullptr;
    }
    [[nodiscard]] const RealtimeGameplaySnapshot *operator->() const noexcept {
      return snapshot_;
    }
    [[nodiscard]] const RealtimeGameplaySnapshot &operator*() const noexcept {
      return *snapshot_;
    }

  private:
    friend class RealtimeGameplayWorker;
    SnapshotLease(const RealtimeGameplayWorker *owner, std::size_t index,
                  const RealtimeGameplaySnapshot *snapshot) noexcept;
    void release() noexcept;

    const RealtimeGameplayWorker *owner_ = nullptr;
    std::size_t index_ = 0;
    const RealtimeGameplaySnapshot *snapshot_ = nullptr;
  };

  RealtimeGameplayWorker(GameplayDefinition definition,
                         RealtimeGameplayWorkerConfig config);
  ~RealtimeGameplayWorker();
  RealtimeGameplayWorker(const RealtimeGameplayWorker &) = delete;
  RealtimeGameplayWorker &operator=(const RealtimeGameplayWorker &) = delete;

  bool start();
  void stop();
  // Producer-safe request; the main thread must join it with suspend() before
  // calling resume(). A request cannot be cancelled before acknowledgment.
  bool requestSuspend() noexcept;
  bool suspend();
  bool resume();
  bool completeChartWhileSuspended(std::int64_t songTimeMicros);
  bool enqueueInput(const RealtimeGameplayInput &input, TouchPress *touchPress = nullptr) noexcept;
  [[nodiscard]] TouchPress::State touchPressResult(std::uint64_t ticket) const noexcept;
  [[nodiscard]] SnapshotLease acquireLatestSnapshot() const noexcept;
  [[nodiscard]] RealtimeGameplayFault fault() const noexcept;
  [[nodiscard]] bool running() const noexcept;
  // Owner-thread reads require stop() or an acknowledged suspend().
  [[nodiscard]] std::vector<GameplayReplayEvent>
  copyReplayEventsWhileQuiescent() const;
  [[nodiscard]] std::optional<std::vector<replay::InputTransition>>
  copyAcceptedReplayInputWhileQuiescent() const;
  [[nodiscard]] std::optional<replay::ReplayJudgementTimeline>
  copyJudgementTimelineWhileQuiescent() const;
  [[nodiscard]] std::vector<float> copyGaugeHistoryWhileQuiescent() const;
  [[nodiscard]] GaugeHistoryCollection copyGaugeHistoriesWhileQuiescent() const;

private:
  static constexpr std::size_t kOwnedInputSourceCount = 3;

  struct OwnedInputSourceState {
    bool held = false;
    bool hasReplayControl = false;
    replay::LogicalControl replayControl;
    std::uint64_t claimSequence = 0;
  };

  struct OwnedLaneState {
    std::array<OwnedInputSourceState, kOwnedInputSourceCount> sources{};
    input::LanePressHistory pressHistory;
  };

  struct OwnedInputDecision {
    std::array<RealtimeGameplayInput, 2> gameplay{};
    std::size_t gameplayCount = 0;
    std::array<RealtimeGameplayInput, 2> replay{};
    std::size_t replayCount = 0;
  };

  struct QueuedInput {
    RealtimeGameplayInput input;
    std::optional<std::int64_t> songTimeMicros;
  };

  struct GameplayInputWork {
    RealtimeGameplayInput input;
    std::int64_t songTimeMicros = 0;
    std::size_t owner = 0;
    std::size_t sequence = 0;
  };

  struct InputAdmission {
    std::size_t remaining = 0;
    bool accepted = true;
  };

  struct SnapshotBuffer {
    RealtimeGameplaySnapshot snapshot;
    std::vector<std::size_t> holdingNoteCountsByLane;
    mutable std::atomic<std::uint32_t> readers{0};
  };

  void run();
  void signal() noexcept;
  bool processQueuedInputs();
  void processInputBatch(std::span<const QueuedInput> inputs);
  void processInput(const RealtimeGameplayInput &input);
  [[nodiscard]] OwnedInputDecision
  coalesceOwnedInput(const RealtimeGameplayInput &input) noexcept;
  [[nodiscard]] bool processGameplayInput(
      const RealtimeGameplayInput &input, std::int64_t songTimeMicros,
      bool sharedUpdate = false);
  void recordAcceptedReplayInput(const RealtimeGameplayInput &,
                                 std::int64_t songTimeMicros) noexcept;
  void recordLr2Update(std::int64_t songTimeMicros) noexcept;
  bool advanceAutomatic();
  bool advanceScoringClock(std::int64_t songTimeMicros);
  bool finishPracticeBeforeInput(const RealtimeGameplayInput &input,
                                 std::int64_t songTimeMicros);
  bool commitVoiceControl(const GameplayInputResult &transaction);
  bool commitAutomaticTransactions(
      std::span<const GameplayInputResult> transactions);
  void recordTransaction(const GameplayInputResult &result) noexcept;
  void publishSnapshot();
  void latchFault(RealtimeGameplayFault fault) noexcept;
  void releaseSnapshot(std::size_t index) const noexcept;

  GameplayDefinition definition_;
  RealtimeGameplayWorkerConfig config_;
  GameplaySimulation simulation_;
  completion_celebration::Tracker completionTracker_;
  int completionPassedNotes_ = 0;
  std::vector<OwnedLaneState> ownedInputLanes_;
  std::atomic<std::uint64_t> nextTouchPressTicket_{1};
  std::vector<std::atomic<std::uint64_t>> touchPressResults_;
  std::uint64_t ownedInputClaimSequence_ = 0;
  std::vector<QueuedInput> queuedInputs_;
  std::vector<GameplayInputWork> gameplayInputWork_;
  std::vector<GameplayInputWork> replayInputWork_;
  std::vector<InputAdmission> inputAdmissions_;
  std::vector<GameplayLaneInputState> sampledInputStates_;
  std::vector<std::size_t> latestInputOwners_;
  std::vector<std::array<bool, 2>> scratchInputStates_;
  BoundedMpscQueue<RealtimeGameplayInput, kRealtimeGameplayIngressSize>
      ingress_;
  std::array<SnapshotBuffer, 3> snapshots_{};
  mutable std::atomic<std::size_t> latestSnapshot_{0};
  std::uint64_t snapshotGeneration_ = 0;
  bool snapshotPending_ = false;
  std::uint64_t transactionSequence_ = 0;
  GameplayInputResult latestTransaction_;
  std::vector<replay::InputTransition> acceptedReplayInput_;
  bool replayCaptureValid_ = true;
  replay::ReplayJudgementTimeline judgementTimeline_;
  bool judgementTimelineValid_ = false;
  std::array<RealtimeGameplayTransaction,
             kRealtimeGameplayTransactionHistorySize>
      transactionHistory_{};
  std::size_t transactionHistoryCount_ = 0;
  std::binary_semaphore wake_{0};
  std::binary_semaphore suspendAcknowledged_{0};
  std::binary_semaphore resumeAcknowledged_{0};
  std::atomic_bool wakePending_{false};
  std::atomic_bool started_{false};
  std::atomic_bool stopRequested_{false};
  std::atomic_bool suspendRequested_{false};
  std::atomic_bool suspended_{false};
  std::atomic<RealtimeGameplayFault> fault_{RealtimeGameplayFault::None};
  std::thread thread_;
};

} // namespace gameplay
