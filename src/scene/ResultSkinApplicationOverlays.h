#pragma once

// Chart and course saves can both intentionally omit the replay document.
// Only a completed save that lost a supplied document warrants a notice.
[[nodiscard]] bool resultReplayUnavailable(const auto &attempt, const auto &outcome) {
  return attempt && attempt->replay && outcome && outcome->saved() && !outcome->replayAttached;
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
