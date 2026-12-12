#pragma once

#include "../../AppSettings.h"
#include "CompiledGameplayJudge.h"

[[nodiscard]] inline gameplay::CandidateSelectionMode
candidateSelectionForNotePriority(AppSettings::NotePriorityMode mode) {
  switch (mode) {
  case AppSettings::NotePriorityMode::Combo:
    return gameplay::CandidateSelectionMode::Combo;
  case AppSettings::NotePriorityMode::Duration:
    return gameplay::CandidateSelectionMode::Duration;
  case AppSettings::NotePriorityMode::Score:
    return gameplay::CandidateSelectionMode::Score;
  case AppSettings::NotePriorityMode::Lowest:
  default:
    return gameplay::CandidateSelectionMode::Lowest;
  }
}

[[nodiscard]] inline AppSettings::NotePriorityMode
notePriorityForCandidateSelection(gameplay::CandidateSelectionMode mode) {
  switch (mode) {
  case gameplay::CandidateSelectionMode::LR2:
  case gameplay::CandidateSelectionMode::Combo:
    return AppSettings::NotePriorityMode::Combo;
  case gameplay::CandidateSelectionMode::Duration:
    return AppSettings::NotePriorityMode::Duration;
  case gameplay::CandidateSelectionMode::Score:
    return AppSettings::NotePriorityMode::Score;
  case gameplay::CandidateSelectionMode::Lowest:
    return AppSettings::NotePriorityMode::Lowest;
  }
  return AppSettings::NotePriorityMode::Lowest;
}

namespace gameplay {

// Compare the already judged input-minus-note offsets. Callers retain their
// own rules for played notes, window context, and out-of-window candidates.
[[nodiscard]] inline bool preferPressCandidate(
    AppSettings::NotePriorityMode mode, const CompiledGameplayJudge &judge,
    JudgeWindowContext context, std::int64_t currentDiff, std::int64_t nextDiff) noexcept {
  switch (mode) {
  case AppSettings::NotePriorityMode::Duration:
    return timingMagnitude(currentDiff) > timingMagnitude(nextDiff);
  case AppSettings::NotePriorityMode::Combo:
  case AppSettings::NotePriorityMode::Score: {
    const auto window = judge.window(context,
        mode == AppSettings::NotePriorityMode::Combo ? Good : Great);
    return window && currentDiff > window->lateMicros && nextDiff >= window->earlyMicros;
  }
  case AppSettings::NotePriorityMode::Lowest:
    return false;
  }
  return false;
}

} // namespace gameplay
