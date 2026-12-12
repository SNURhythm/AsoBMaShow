#include "GameplayCandidateRules.h"

#include <algorithm>
#include <utility>

namespace gameplay {
namespace {

bool prefersCandidate(const JudgeCandidateDescriptor &current,
                      const JudgeCandidateDescriptor &next,
                      const JudgeWindowSet &windows,
                      CandidateSelectionMode selection) noexcept {
  if (next.played) {
    return false;
  }
  switch (selection) {
  case CandidateSelectionMode::Duration:
    return timingMagnitude(current.judge.Diff) > timingMagnitude(next.judge.Diff);
  case CandidateSelectionMode::LR2:
  case CandidateSelectionMode::Combo:
    return current.judge.Diff > windows.windows[2].lateMicros &&
           next.judge.Diff >= windows.windows[2].earlyMicros;
  case CandidateSelectionMode::Score:
    return current.judge.Diff > windows.windows[1].lateMicros &&
           next.judge.Diff >= windows.windows[1].earlyMicros;
  case CandidateSelectionMode::Lowest:
    return false;
  }
  return false;
}

} // namespace

Lr2CandidateResolution resolveLr2Candidates(
    std::span<const JudgeCandidateDescriptor> candidates,
    std::span<std::size_t> multiBadSourceIndices,
    const JudgeWindowSet &windows, CandidateSelectionMode selection) noexcept {
  Lr2CandidateResolution result;
  const JudgeCandidateDescriptor *selected = nullptr;
  for (const auto &candidate : candidates) {
    if (selected != nullptr && !selected->played &&
        !prefersCandidate(*selected, candidate, windows, selection)) {
      continue;
    }
    // JudgeManager clears the previous candidate when a replacement is
    // rejected, including a long-note head in the late BAD region.
    if (!candidate.selectable || candidate.judge.judgement == None) {
      selected = nullptr;
      continue;
    }
    if (candidate.judge.judgement != Kpoor || selected == nullptr ||
        timingMagnitude(selected->judge.Diff) > timingMagnitude(candidate.judge.Diff)) {
      selected = &candidate;
    }
  }
  if (selected == nullptr) {
    return result;
  }
  result.selectedSourceIndex = selected->sourceIndex;

  // Sort positions in the caller's scratch space so comparison and filtering
  // never need to search the candidate list for a sparse source ID.
  std::size_t count = 0;
  for (std::size_t index = 0; index < candidates.size() &&
                              count < multiBadSourceIndices.size(); ++index) {
    const auto &candidate = candidates[index];
    if (candidate.sourceIndex != selected->sourceIndex && !candidate.played &&
        candidate.judge.judgement == Bad) {
      multiBadSourceIndices[count++] = index;
    }
  }
  const auto positions = multiBadSourceIndices.first(count);
  const auto order = [&](std::size_t index) {
    const auto &candidate = candidates[index];
    return std::pair{candidate.timingMicros, candidate.sourceIndex};
  };
  if (!std::ranges::is_sorted(positions, {}, order)) {
    std::ranges::sort(positions, {}, order);
  }

  const bool precedingOnly = selected->longNoteHead || selected->judge.judgement != Bad;
  for (const auto index : positions) {
    const auto &candidate = candidates[index];
    const bool preceding = candidate.timingMicros < selected->timingMicros;
    if (precedingOnly && !preceding) break;
    if (!result.multiBadCount && preceding && candidate.longNoteHead) continue;
    multiBadSourceIndices[result.multiBadCount++] = candidate.sourceIndex;
  }
  return result;
}

} // namespace gameplay
