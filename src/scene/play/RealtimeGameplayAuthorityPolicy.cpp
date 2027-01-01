#include "RealtimeGameplayAuthorityPolicy.h"

#include <limits>

namespace gameplay {

RealtimeGameplayAuthorityPolicy makeRealtimeGameplayAuthorityPolicy(
    const RealtimeGameplayAuthorityPolicyInput &input) noexcept {
  RealtimeGameplayAuthorityPolicy result;
  const bool sessionBackedPractice = input.practiceRange.has_value();
  const bool legacyPractice = input.practiceMode && !sessionBackedPractice;
  result.eligible =
      !input.replayPlayback && !legacyPractice &&
      (input.autoPlay || input.inputHandlerAvailable);
  if (sessionBackedPractice) {
    result.allowedNoteRange = input.practiceRange;
    result.practiceCompletionSongTimeMicros = input.practiceRange->endMicros;
  } else {
    if (input.startPositionMicros > 0) {
      result.allowedNoteRange = GameplayTimeRange{
          .startMicros = input.startPositionMicros,
          .endMicros = std::numeric_limits<std::int64_t>::max(),
      };
    }
    result.activationSongTimeMicros =
        input.preparationActivationSongTimeMicros;
  }
  return result;
}

RealtimeGameplayTerminalAction classifyRealtimeGameplayTerminal(
    GameplayTerminalReason reason, bool sessionBackedPractice,
    bool sourcePlaytimeElapsed, bool allNotesHandled) noexcept {
  switch (reason) {
  case GameplayTerminalReason::None:
    // A long late window may still accept an input after the skin margin.
    // Trailing empty rows, on the other hand, need not delay a settled score.
    return sourcePlaytimeElapsed && allNotesHandled && !sessionBackedPractice
               ? RealtimeGameplayTerminalAction::CompleteChart
               : RealtimeGameplayTerminalAction::Wait;
  case GameplayTerminalReason::ChartComplete:
    // Scoring can stop before the presentation's end-of-notes margin.
    return sourcePlaytimeElapsed ? RealtimeGameplayTerminalAction::CompleteChart
                                 : RealtimeGameplayTerminalAction::Wait;
  case GameplayTerminalReason::PracticeComplete:
    return sessionBackedPractice
               ? RealtimeGameplayTerminalAction::CompletePractice
               : RealtimeGameplayTerminalAction::IntegrityFailure;
  case GameplayTerminalReason::SurvivalGaugeFailed:
    return RealtimeGameplayTerminalAction::SurvivalGaugeFailed;
  case GameplayTerminalReason::Aborted:
    return RealtimeGameplayTerminalAction::Abort;
  case GameplayTerminalReason::ReplayCapacityExceeded:
  case GameplayTerminalReason::AutomaticResultCapacityExceeded:
  case GameplayTerminalReason::GaugeHistoryCapacityExceeded:
    return RealtimeGameplayTerminalAction::IntegrityFailure;
  }
  return RealtimeGameplayTerminalAction::IntegrityFailure;
}

} // namespace gameplay
