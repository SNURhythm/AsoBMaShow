#pragma once

#include "CompiledGameplayJudge.h"
#include "GameplayCandidateRules.h"
#include "GameplayDefinition.h"
#include "GameplayScoreState.h"
#include "QuickRetryProjection.h"
#include "SkinGameplayGraphState.h"
#include "../../AppSettings.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace gameplay {

[[nodiscard]] std::vector<SkinGameplayGraphNote>
makeSkinGameplayGraphNotes(const GameplayDefinition &definition);

struct NoteRuntimeState {
  bool played = false;
  bool dead = false;
  bool holding = false;
  bool hasNonvanishingJudge = false;
  std::int64_t playedTimeMicros = 0;
  std::int64_t releaseTimeMicros = 0;
  JudgeResult acceptedHeadJudge = JudgeResult(None, 0);
};

// A bounded journal shared by the authority and its independent snapshot/read
// cursors. Overrun falls back to the complete state, never drops a mutation.
// Visitors may receive the same id more than once. Reset reader cursors to zero
// when replacing the attempt (including a seek that creates a new worker).
struct NoteStateChanges {
  static constexpr std::size_t capacity = 4096;
  std::array<NoteId, capacity> ids{};
  // Zero is reserved for a reader that has never synchronized this attempt.
  std::uint64_t revision = 1;

  void record(NoteId id) noexcept {
    ids[++revision % capacity] = id;
  }

  template <typename Visitor>
  void forEachSince(std::uint64_t previous, std::size_t noteCount,
                    Visitor visitor) const {
    if (previous == 0 || previous > revision || revision - previous > capacity) {
      for (NoteId id = 0; id < noteCount; ++id) {
        visitor(id);
      }
      return;
    }
    for (auto sequence = previous; sequence < revision;) {
      visitor(ids[++sequence % capacity]);
    }
  }

  void catchUpTo(const NoteStateChanges &source) noexcept {
    if (revision == 0 || revision > source.revision ||
        source.revision - revision > capacity) {
      ids = source.ids;
    } else {
      for (auto sequence = revision; sequence < source.revision;) {
        ++sequence;
        ids[sequence % capacity] = source.ids[sequence % capacity];
      }
    }
    revision = source.revision;
  }
};

struct GameplayTimeRange {
  std::int64_t startMicros = 0;
  std::int64_t endMicros = 0;

  [[nodiscard]] bool contains(std::int64_t timingMicros) const noexcept {
    return startMicros <= timingMicros && timingMicros < endMicros;
  }
};

struct GameplayAttemptOptions {
  GaugeType initialGaugeType = GaugeType::Normal;
  GaugeAutoShiftMode gaugeAutoShift = GaugeAutoShiftMode::None;
  GaugeProfile gaugeProfile = GaugeProfile::Standard;
  GaugeType gaugeAutoShiftLowerBound = GaugeType::AssistedEasy;
  std::optional<int> startingGaugePercent;
  std::optional<GaugeStateSnapshot> carriedGauge;
  int carriedCombo = 0;
  int carriedMaxCombo = 0;
  bool assistClearMark = false;
  bool lightAssistClearMark = false;
  bool autoPlay = false;
  std::size_t replayCapacity = 4096;
  std::size_t automaticResultCapacity = 4096;
  std::size_t gaugeHistoryCapacity = 4096;
};

struct GameplayAttemptSnapshot {
  std::array<int, JudgementCount> judgeCounts{};
  int combo = 0;
  int maxCombo = 0;
  int comboBreak = 0;
  int stageCombo = 0;
  int stagePassedNotes = 0;
  int score = 0;
  float gauge = 0.0F;
  GaugeType gaugeType = GaugeType::Normal;
  int clearTypeRank = kClearTypeFailedRank;
};

enum class GameplayTerminalReason {
  None,
  ChartComplete,
  PracticeComplete,
  SurvivalGaugeFailed,
  ReplayCapacityExceeded,
  AutomaticResultCapacityExceeded,
  GaugeHistoryCapacityExceeded,
  Aborted,
};

struct GameplayFinalSummary {
  int score = 0;
  int maxCombo = 0;
  int comboBreak = 0;
  int totalNotes = 0;
  float finalGauge = 0.0F;
  int clearTypeRank = kClearTypeFailedRank;
  bool fullComboAchieved = false;
};

struct GameplaySimulationConfig {
  CompiledGameplayJudge judge;
  GameplayGaugeRules gaugeRules;
  AppSettings::NotePriorityMode notePriorityMode =
      AppSettings::NotePriorityMode::Lowest;
  std::optional<GameplayTimeRange> allowedNoteRange;
  GameplayAttemptOptions attempt;
  bool trackQuickRetry = false;
};

struct GameplayInputContext {
  std::int64_t songTimeMicros = 0;
  std::int64_t laneBeamTimeMicros = 0;
  std::int64_t inputDelayMicros = 0;
};

enum class GameplayReplayAction { Press, Release, Miss, Mine, Gauge, MultiBad };

struct GameplayReplayEvent {
  GameplayReplayAction action = GameplayReplayAction::Press;
  NoteId noteId = kInvalidNoteId;
  int lane = -1;
  std::int64_t noteTimeMicros = -1;
  std::int64_t songTimeMicros = 0;
  std::int64_t judgeTimeMicros = 0;
  Judgement judgement = None;
  std::int64_t diffMicros = 0;
  float gauge = 0.0F;
  GaugeType gaugeType = GaugeType::Normal;
  int combo = 0;
  int score = 0;

  bool releaseByBackspin = false;
  bool releaseByHolding = false;
  std::optional<bool> audioLanePressed;

  bool operator==(const GameplayReplayEvent &) const = default;
};

enum class LaneVisualAction { Press, Release };

struct LaneVisualEvent {
  LaneVisualAction action = LaneVisualAction::Press;
  int lane = -1;
  std::int64_t songTimeMicros = 0;
  std::int64_t visualTimeMicros = 0;
  JudgeResult judge = JudgeResult(None, 0);
};

struct GameplayInputResult {
  NoteId noteId = kInvalidNoteId;
  NoteId soundNoteId = kInvalidNoteId;
  NoteId gainNoteId = kInvalidNoteId;
  float keysoundGain = 1.0F;
  bool hasJudge = false;
  JudgeResult judge = JudgeResult(None, 0);
  bool hasReplayEvent = false;
  GameplayReplayEvent replayEvent;
  bool hasLaneVisual = false;
  LaneVisualEvent laneVisual;
};

struct GameplayInputBatch : GameplayInputResult {
  std::span<const GameplayInputResult> transactions;
};

struct GameplayAdvanceResult {
  std::span<const GameplayInputResult> transactions;
  std::int64_t advancedToMicros = 0;
};

struct GameplaySearchStats {
  std::size_t notesExamined = 0;
  // Non-LR2 integration admissions and eligible-head visits, excluding the
  // constant-time cursor boundary check.
  std::size_t hellChargeHeadsExamined = 0;
};

struct GameplayLaneInputState {
  int lane = -1;
  bool pressed = false;
};

class GameplaySimulation {
public:
  static constexpr std::int64_t kHellChargeGaugeTickMicros = 200'000;

  GameplaySimulation(const GameplayDefinition &definition,
                     GameplaySimulationConfig config);

  // Offline replay can span minutes in one update. Drain full chunks without
  // advancing the clock or splitting a judgement transaction. The remaining
  // results are returned by advanceTo as usual. Live workers keep the hard cap.
  using AutomaticResultSink = std::function<void(std::span<const GameplayInputResult>)>;
  void setAutomaticResultSink(AutomaticResultSink sink);

  GameplayInputBatch pressLane(int lane, const GameplayInputContext &context);
  GameplayInputBatch pressLane(int mainLane, int compensateLane,
                               const GameplayInputContext &context);
  GameplayInputBatch releaseLane(int lane, const GameplayInputContext &context,
                                 bool isBackSpin = false);
  GameplayInputBatch pressScratchKey(int lane, bool clockwise,
                                     const GameplayInputContext &context);
  GameplayInputBatch releaseScratchKey(int lane, bool clockwise,
                                       const GameplayInputContext &context);
  [[nodiscard]] NoteId previewScratchPressSoundNote(
      int lane, const GameplayInputContext &context);
  [[nodiscard]] NoteId previewPreparationPressSoundNote(
      int mainLane, int compensateLane,
      const GameplayInputContext &context) const;
  GameplayInputResult pressLaneForPreparation(
      int mainLane, int compensateLane,
      const GameplayInputContext &context);
  GameplayInputResult releaseLaneForPreparation(
      int lane, const GameplayInputContext &context);
  GameplayInputResult applyScratchKeyForPreparation(
      int lane, bool clockwise, bool pressed, const GameplayInputContext &context);
  GameplayAdvanceResult advanceTo(std::int64_t songTimeMicros,
                                  std::int64_t visualTimeMicros);
  // LR2 updates pass notes/mines and HCN before input, then resolve held LN
  // endings and overdue misses after input. The incoming physical state is
  // already visible to mines/HCN, as in JudgeManager's input snapshot.
  GameplayAdvanceResult beginInputUpdate(int lane, bool pressed,
                                         const GameplayInputContext &context);
  GameplayAdvanceResult beginInputUpdate(std::span<const GameplayLaneInputState> states,
                                         const GameplayInputContext &context);
  GameplayAdvanceResult finishInputUpdate(const GameplayInputContext &context);
  GameplayInputResult applyPressAt(int mainLane, int compensateLane,
                                   const GameplayInputContext &context);
  GameplayInputResult applyReleaseAt(int lane,
                                     const GameplayInputContext &context,
                                     bool isBackSpin = false);
  GameplayAdvanceResult
  finalizePracticeRange(std::int64_t finalizationTimeMicros,
                        std::int64_t visualTimeMicros);
  GameplayAdvanceResult finalizeAbortedAttempt(std::int64_t finalizationTimeMicros);
  // The presentation deadline can precede trailing non-playable timelines.
  // Seal scoring without releasing physical lanes or judging additional notes.
  void completeChart(std::int64_t songTimeMicros);
  [[nodiscard]] NoteId
  previewPressSoundNote(int mainLane, int compensateLane,
                        const GameplayInputContext &context);

  [[nodiscard]] const NoteRuntimeState &noteState(NoteId id) const;
  [[nodiscard]] const NoteStateChanges &noteChanges() const noexcept {
    return noteChanges_;
  }
  [[nodiscard]] bool lanePressed(int lane) const noexcept;
  [[nodiscard]] GameplaySearchStats lastSearchStats() const noexcept;
  [[nodiscard]] GameplaySearchStats lastAdvanceStats() const noexcept;
  [[nodiscard]] const GameplayScoreState &scoreState() const noexcept;
  [[nodiscard]] const SkinGameplayDynamicGraphState &
  skinGameplayGraphState() const noexcept;
  [[nodiscard]] GameplayAttemptSnapshot snapshot() const noexcept;
  [[nodiscard]] std::span<const GameplayReplayEvent>
  replayEvents() const noexcept;
  [[nodiscard]] bool replayOverflowed() const noexcept;
  [[nodiscard]] std::span<const GameplayInputResult>
  automaticResults() const noexcept;
  [[nodiscard]] bool automaticResultOverflowed() const noexcept;
  [[nodiscard]] std::span<const std::int64_t>
  hellChargeBalances() const noexcept;
  [[nodiscard]] const quick_retry::Projection &quickRetryProjection() const noexcept;
  [[nodiscard]] GameplayTerminalReason terminalReason() const noexcept;
  [[nodiscard]] bool terminal() const noexcept;
  [[nodiscard]] GameplayAttemptSnapshot terminalSnapshot() const noexcept;
  [[nodiscard]] GameplayFinalSummary finalSummary() const noexcept;

private:
  GameplayAdvanceResult finalizePendingNotes(
      const GameplayTimeRange &range, std::int64_t finalizationTimeMicros,
      bool aborted);
  struct LaneRuntimeState {
    int lane = -1;
    bool pressed = false;
    std::size_t cursor = 0;
    NoteId heldTailId = kInvalidNoteId;
    NoteId pendingReleaseTailId = kInvalidNoteId;
    std::int64_t pendingReleaseDeadline = 0;
    JudgeResult pendingReleaseJudge = JudgeResult(None, 0);
    NoteId passingHellChargeHeadId = kInvalidNoteId;
    NoteId quickRetrySkippedHellChargeHeadId = kInvalidNoteId;
    std::vector<NoteId> hellChargeHeads;
    std::int64_t hellChargeBalanceMicros = 0;
    std::size_t missCursor = 0;
    std::optional<std::int64_t> suppressedBackspinPressMicros;
    std::array<bool, 2> scratchKeysPressed{};
    bool scratchKeysKnown = false;
    int scratchProcessingKey = -1;

    [[nodiscard]] bool scratchHeld() const noexcept {
      return scratchKeysPressed[0] || scratchKeysPressed[1];
    }
  };

  [[nodiscard]] NoteId passingHellChargeHead(int lane, std::int64_t time) const;
  void trackHeadVoice(NoteId id);
  void setHeadVoiceGain(GameplayInputResult &result, NoteId headId, bool muted);
  void updateHellChargeVoice(GameplayInputResult &result, int lane,
                             std::int64_t time, bool pressed);
  [[nodiscard]] bool lanePressedForAudio(int lane, bool fallback) const noexcept;
  std::vector<bool> mutedHeadVoices_;
  std::vector<bool> triggeredHeadVoices_;
  [[nodiscard]] LaneRuntimeState *findLane(int lane) noexcept;
  [[nodiscard]] const LaneRuntimeState *findLane(int lane) const noexcept;
  [[nodiscard]] std::int64_t
  inputTime(const GameplayInputContext &context) const noexcept;
  [[nodiscard]] NoteId selectPressCandidate(int mainLane, int compensateLane,
                                            std::int64_t inputTimeMicros);
  [[nodiscard]] GameplayInputBatch
  inputBatch(const GameplayInputResult &selected = {}) const noexcept;
  [[nodiscard]] NoteId
  selectFallbackPressSoundNote(int mainLane, int compensateLane,
                               std::int64_t inputTimeMicros) const;
  [[nodiscard]] NoteId selectReleaseCandidate(int lane,
                                              std::int64_t inputTimeMicros);
  void commitJudge(NoteId id, const JudgeResult &judge);
  void applyGaugeDelta(float delta);
  void applyGaugeJudgementRate(Judgement judgement, float rate);
  void observeGaugeMutation(bool wasSurvivalFailed,
                            bool wasGaugeHistoryOverflowed);
  bool recordReplay(GameplayReplayEvent &event);
  bool recordAutomaticResult(const GameplayInputResult &result);
  void markIdentityResolved(NoteId id);
  void finishTransaction(std::int64_t boundaryTimeMicros);
  void latchTerminal(GameplayTerminalReason reason,
                     std::int64_t boundaryTimeMicros);
  void maybeLatchChartComplete(std::int64_t songTimeMicros);
  [[nodiscard]] GameplayAdvanceResult emptyAdvanceResult() const noexcept;
  void markMissed(NoteId id, std::int64_t judgeTimeMicros, bool dead);
  void clearPairHolding(NoteId id);
  GameplayInputResult commitMiss(NoteId id, std::int64_t songTimeMicros,
                                 std::int64_t judgeTimeMicros);
  GameplayInputResult commitMiss(NoteId id, std::int64_t songTimeMicros,
                                 std::int64_t judgeTimeMicros,
                                 const JudgeResult &judge);
  GameplayInputResult commitAutomaticRelease(NoteId tailId,
                                             std::int64_t songTimeMicros,
                                             std::int64_t visualTimeMicros,
                                             std::optional<JudgeResult> releaseJudge = std::nullopt);
  void initializeAt(std::int64_t startMicros);
  [[nodiscard]] bool noteAllowed(NoteId id) const noexcept;
  void processAtTiming(NoteId id, std::int64_t songTimeMicros,
                       std::int64_t visualTimeMicros);
  void processLatePoor(NoteId id, std::int64_t songTimeMicros);
  [[nodiscard]] bool hellChargeActiveAt(NoteId headId,
                                        std::int64_t timeMicros) const;
  void integrateHellChargeInterval(std::int64_t fromMicros,
                                   std::int64_t toMicros);
  void beginLr2Update(std::int64_t songTimeMicros,
                       std::int64_t visualTimeMicros,
                       std::span<const GameplayLaneInputState> states = {});
  void finishLr2Update(std::int64_t songTimeMicros,
                        std::int64_t visualTimeMicros);
  [[nodiscard]] bool lanePressedAtUpdate(int lane) const noexcept;
  void commitGaugeTick(Judgement judgement,
                       std::int64_t songTimeMicros);

  const GameplayDefinition &definition_;
  GameplaySimulationConfig config_;
  GameplayScoreState scoreState_;
  SkinGameplayGraphAccumulator skinGameplayGraph_;
  std::vector<NoteRuntimeState> noteStates_;
  NoteStateChanges noteChanges_;
  std::vector<std::int64_t> hellChargeBalanceMicros_;
  quick_retry::ProjectionCache quickRetryCache_;
  void updateQuickRetryHellCharge(NoteId id, std::int64_t time);
  std::size_t hellChargeAdmissionCursor_ = 0;
  std::vector<NoteId> eligibleHellChargeHeads_;
  std::vector<LaneRuntimeState> laneStates_;
  std::vector<GameplayReplayEvent> replayEvents_;
  std::vector<GameplayInputResult> automaticResults_;
  AutomaticResultSink automaticResultSink_;
  std::vector<GameplayInputResult> inputTransactions_;
  std::vector<JudgeCandidateDescriptor> pressCandidates_;
  std::vector<std::size_t> multiBadSourceIndices_;
  std::vector<NoteId> passingUpdateNotes_;
  bool lr2UpdateOpen_ = false;
  std::vector<GameplayLaneInputState> updateInputStates_;
  bool replayOverflowed_ = false;
  bool automaticResultOverflowed_ = false;
  bool transactionSurvivalFailed_ = false;
  bool transactionReplayCapacityExceeded_ = false;
  bool transactionAutomaticResultCapacityExceeded_ = false;
  bool transactionGaugeHistoryCapacityExceeded_ = false;
  std::size_t atTimingCursor_ = 0;
  std::size_t latePoorCursor_ = 0;
  std::vector<NoteId> atTimingNoteIds_;
  std::vector<NoteId> latePoorNoteIds_;
  std::size_t resolvedIdentityCount_ = 0;
  std::int64_t lastAdvancedMicros_ = 0;
  bool hasAdvanced_ = false;
  bool practiceRangeFinalized_ = false;
  GameplayTerminalReason terminalReason_ = GameplayTerminalReason::None;
  GameplayAttemptSnapshot terminalSnapshot_;
  GameplayFinalSummary finalSummary_;
  GameplaySearchStats lastSearchStats_;
  GameplaySearchStats lastAdvanceStats_;
};

} // namespace gameplay
