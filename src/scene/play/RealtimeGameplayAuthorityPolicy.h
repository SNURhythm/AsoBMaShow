#pragma once

#include "GameplaySimulation.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>

namespace gameplay {

struct RealtimeGameplayAuthorityPolicyInput {
  // Native adapters and the legacy input bridge both feed the same worker.
  bool nativeManualInputAvailable = false;
  bool autoPlay = false;
  bool inputHandlerAvailable = false;
  bool replayPlayback = false;
  bool practiceMode = false;
  std::optional<GameplayTimeRange> practiceRange;
  std::int64_t startPositionMicros = 0;
  std::optional<std::int64_t> preparationActivationSongTimeMicros;
};

struct RealtimeGameplayAuthorityPolicy {
  bool eligible = false;
  std::optional<GameplayTimeRange> allowedNoteRange;
  std::optional<std::int64_t> practiceCompletionSongTimeMicros;
  std::optional<std::int64_t> activationSongTimeMicros;
};

enum class RealtimeGameplayTerminalAction {
  Wait,
  CompleteChart,
  CompletePractice,
  SurvivalGaugeFailed,
  Abort,
  IntegrityFailure,
};

[[nodiscard]] RealtimeGameplayAuthorityPolicy
makeRealtimeGameplayAuthorityPolicy(
    const RealtimeGameplayAuthorityPolicyInput &input) noexcept;

[[nodiscard]] constexpr bool fallbackJudgementInvalidatesRanking(
    Judgement judgement, bool realtimeAuthority, bool replayPlayback) noexcept {
  return judgement != None && !realtimeAuthority && !replayPlayback;
}

[[nodiscard]] constexpr bool shouldAttemptRealtimeGameplayReset(
    bool laneControllerAvailable, bool inputHandlerAvailable,
    bool autoPlay) noexcept {
  return laneControllerAvailable && (inputHandlerAvailable || autoPlay);
}

[[nodiscard]] constexpr bool
shouldSuspendRealtimeGameplayForPause(bool pausePlayback) noexcept {
  return pausePlayback;
}

// A skin session publishes authored lane and control geometry only after its
// first submitted frame. Mobile touch input authority retries at that boundary,
// never against an empty startup layout.
[[nodiscard]] constexpr bool
shouldRetryRealtimeGameplayAuthorityAfterSkinFrame(
    bool awaitingSkinGeometry, bool skinLaneGeometryPublished) noexcept {
  return awaitingSkinGeometry && skinLaneGeometryPublished;
}

struct RealtimeGameplayCapacities {
  std::size_t replayEvents;
  std::size_t automaticResults;
  std::size_t gaugeHistory;
};

[[nodiscard]] constexpr RealtimeGameplayCapacities realtimeGameplayCapacities(
    std::size_t noteCount,
    std::int64_t finalTimelineTimeMicros) noexcept {
  constexpr std::size_t baseCapacity = 4096;
  constexpr std::size_t eventsPerSecond = 256;
  constexpr std::size_t durationCapacityLimit = 1U << 20U;
  constexpr std::size_t maximum = std::numeric_limits<std::size_t>::max();

  const std::size_t noteCapacity =
      noteCount > (maximum - 1024) / 3 ? maximum : noteCount * 3 + 1024;
  const std::uint64_t durationMicros =
      finalTimelineTimeMicros > 0
          ? static_cast<std::uint64_t>(finalTimelineTimeMicros)
          : 0;
  const std::uint64_t durationSeconds =
      durationMicros / 1'000'000U +
      (durationMicros % 1'000'000U != 0 ? 1U : 0U);
  const std::size_t maximumDurationSeconds =
      (durationCapacityLimit - baseCapacity) / eventsPerSecond;
  const std::size_t boundedDurationSeconds =
      durationSeconds > maximumDurationSeconds
          ? maximumDurationSeconds
          : static_cast<std::size_t>(durationSeconds);
  const std::size_t durationCapacity =
      baseCapacity + boundedDurationSeconds * eventsPerSecond;
  // Repeated KPoor judgements can each update the gauge for the same note.
  // Allow one history entry per replay event. Score history grows on demand
  // and the skin graph keeps its separate sample cap.
  const auto replayEvents = std::max(noteCapacity, durationCapacity);
  return {.replayEvents = replayEvents,
          .automaticResults = std::max(baseCapacity, noteCapacity),
          .gaugeHistory = replayEvents};
}

[[nodiscard]] RealtimeGameplayTerminalAction
classifyRealtimeGameplayTerminal(GameplayTerminalReason reason,
                                 bool sessionBackedPractice,
                                 bool sourcePlaytimeElapsed = false,
                                 bool allNotesHandled = false) noexcept;

// BMSPlayer PLAY/REPLAY use getLastNoteTime(); separately launched AUTOPLAY
// uses getLastTime(), including BGM, BGA and hidden notes but not empty rows.
[[nodiscard]] constexpr std::int64_t terminalMicrosForGameplayMode(
    std::int64_t lastPlayableNoteMicros,
    std::int64_t lastEventMicros, bool autoPlay) noexcept {
  return autoPlay ? lastEventMicros : lastPlayableNoteMicros;
}

// BMSPlayer's PLAY and REPLAY modes leave STATE_PLAY on their play timer;
// trailing BGA, background, and empty chart rows are not a completion source.
// Legacy practice has no source playtime and therefore retains its range's
// timeline completion rule.
[[nodiscard]] constexpr bool shouldCompleteLegacyGameplayState(
    bool hasSourcePlaytime, bool sourcePlaytimeElapsed,
    bool passedAllTimelines) noexcept {
  return hasSourcePlaytime ? sourcePlaytimeElapsed : passedAllTimelines;
}

[[nodiscard]] constexpr bool preparationInputUsesVisualOnlyPath(
    bool indicatorActive, bool sessionBackedPractice) noexcept {
  return indicatorActive && !sessionBackedPractice;
}

} // namespace gameplay
