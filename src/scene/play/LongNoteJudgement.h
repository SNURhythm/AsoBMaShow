#pragma once

#include "GameplayJudgeRules.h"

namespace gameplay {

[[nodiscard]] constexpr Judgement normalizeLongNoteJudgement(Judgement judgement) noexcept {
  return judgement == None || judgement == Kpoor || judgement == Poor ? Bad : judgement;
}

[[nodiscard]] inline JudgeResult normalizeLongNoteReleaseJudge(const JudgeResult &judge) noexcept {
  return {normalizeLongNoteJudgement(judge.judgement), judge.Diff};
}

[[nodiscard]] constexpr int longNoteJudgeSeverity(Judgement judgement) noexcept {
  switch (judgement) {
  case PGreat:
    return 0;
  case Great:
    return 1;
  case Good:
    return 2;
  case Bad:
    return 3;
  case Kpoor:
  case Poor:
    return 4;
  case None:
  case JudgementCount:
    return 5;
  }
  return 5;
}

// Grade and timing are independent. Equal timing errors use the tail's sign.
[[nodiscard]] inline JudgeResult worseLongNoteJudge(
    const JudgeResult &head, const JudgeResult &tail) noexcept {
  const bool worseTail = longNoteJudgeSeverity(tail.judgement) >
                         longNoteJudgeSeverity(head.judgement);
  return {worseTail ? tail.judgement : head.judgement,
          timingMagnitude(tail.Diff) >= timingMagnitude(head.Diff) ? tail.Diff : head.Diff};
}

} // namespace gameplay
