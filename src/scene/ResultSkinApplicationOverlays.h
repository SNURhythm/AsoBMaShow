#pragma once

// Chart and course saves can both intentionally omit the replay document.
// A pending score can recover independently of the replay attachment.
[[nodiscard]] bool resultReplayUnavailable(const auto &attempt, const auto &outcome) {
  if (!attempt || !attempt->replay || !outcome || outcome->replayAttached) return false;
  if (outcome->saved()) return true;
  const auto &receipt = outcome->receipt;
  return receipt && receipt->resultId > 0 && !receipt->createdAt.empty() &&
         !receipt->attemptId.empty() && receipt->attemptId == attempt->result.attemptId;
}

struct ResultSkinApplicationOverlayState {
  bool selectedSkin = false;
  bool hasPersistenceResult = false;
  bool courseStage = false;
  bool savedResultBrowsing = false;
};

struct ResultSkinApplicationOverlays {
  bool showsPersistenceRecovery = false;
  bool buildsCourseExitConfirmation = false;
};

[[nodiscard]] constexpr ResultSkinApplicationOverlays
makeResultSkinApplicationOverlays(const ResultSkinApplicationOverlayState &state) {
  return {.showsPersistenceRecovery = state.hasPersistenceResult,
          .buildsCourseExitConfirmation =
              state.courseStage && !state.savedResultBrowsing};
}
