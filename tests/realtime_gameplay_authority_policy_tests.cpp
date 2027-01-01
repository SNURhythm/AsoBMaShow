#include "scene/play/RealtimeGameplayAuthorityPolicy.h"

#include <cstdlib>
#include <iostream>
#include <limits>

namespace {

void require(bool condition, const char *message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}

void testFallbackJudgementInvalidatesRankingOnlyWhenScoringBegins() {
  require(gameplay::fallbackJudgementInvalidatesRanking(PGreat, false, false),
          "a live fallback judgement invalidates the canonical ranking proof");
  require(!gameplay::fallbackJudgementInvalidatesRanking(None, false, false) &&
              !gameplay::fallbackJudgementInvalidatesRanking(PGreat, true, false) &&
              !gameplay::fallbackJudgementInvalidatesRanking(PGreat, false, true),
          "deferred startup, canonical authority, and recalled replays preserve their proof");
}

void testSessionBackedPracticeEligibility() {
  const gameplay::GameplayTimeRange range{.startMicros = 1'000'000,
                                          .endMicros = 2'000'000};
  const auto manual = gameplay::makeRealtimeGameplayAuthorityPolicy({
      .nativeManualInputAvailable = true,
      .autoPlay = false,
      .inputHandlerAvailable = true,
      .practiceMode = true,
      .practiceRange = range,
      .startPositionMicros = range.startMicros,
      .preparationActivationSongTimeMicros = range.startMicros,
  });
  require(manual.eligible && manual.allowedNoteRange.has_value() &&
              manual.allowedNoteRange->startMicros == range.startMicros &&
              manual.allowedNoteRange->endMicros == range.endMicros &&
              manual.practiceCompletionSongTimeMicros == range.endMicros &&
              !manual.activationSongTimeMicros.has_value(),
          "session-backed manual practice uses exact realtime boundaries");

  const auto autoplay = gameplay::makeRealtimeGameplayAuthorityPolicy({
      .nativeManualInputAvailable = false,
      .autoPlay = true,
      .inputHandlerAvailable = false,
      .practiceMode = true,
      .practiceRange = range,
      .startPositionMicros = range.startMicros,
      .preparationActivationSongTimeMicros = range.startMicros,
  });
  require(autoplay.eligible,
          "practice autoplay does not require native input or an input handler");
  require(!gameplay::preparationInputUsesVisualOnlyPath(true, true) &&
              gameplay::preparationInputUsesVisualOnlyPath(true, false),
          "only session-backed practice judges through preparation");
}

void testExistingExclusionsAndNormalActivationRemain() {
  const auto legacyPractice =
      gameplay::makeRealtimeGameplayAuthorityPolicy({
          .nativeManualInputAvailable = true,
          .autoPlay = false,
          .inputHandlerAvailable = true,
          .practiceMode = true,
      });
  require(!legacyPractice.eligible,
          "legacy practice without a session remains excluded");

  const auto replay = gameplay::makeRealtimeGameplayAuthorityPolicy({
      .nativeManualInputAvailable = true,
      .autoPlay = false,
      .inputHandlerAvailable = true,
      .replayPlayback = true,
  });
  require(!replay.eligible, "replay playback remains excluded");

  const auto bridgedManual =
      gameplay::makeRealtimeGameplayAuthorityPolicy({
          .nativeManualInputAvailable = false,
          .autoPlay = false,
          .inputHandlerAvailable = true,
          .practiceMode = true,
          .practiceRange = gameplay::GameplayTimeRange{
              .startMicros = 1'000'000, .endMicros = 2'000'000},
      });
  require(bridgedManual.eligible,
          "manual practice uses the canonical simulation through the legacy input bridge");

  const auto bridgedNormal = gameplay::makeRealtimeGameplayAuthorityPolicy({
      .nativeManualInputAvailable = false,
      .inputHandlerAvailable = true,
  });
  require(bridgedNormal.eligible,
          "desktop and Android manual play use canonical simulation without a native adapter");
  const auto missingInput = gameplay::makeRealtimeGameplayAuthorityPolicy({});
  require(!missingInput.eligible,
          "manual authority still requires an input handler");

  require(gameplay::shouldAttemptRealtimeGameplayReset(true, false, true) &&
              gameplay::shouldAttemptRealtimeGameplayReset(true, true, false) &&
              !gameplay::shouldAttemptRealtimeGameplayReset(false, true, true),
          "loop reset restarts only with a controller and an input authority");

  require(gameplay::classifyRealtimeGameplayTerminal(
              gameplay::GameplayTerminalReason::PracticeComplete, true) ==
              gameplay::RealtimeGameplayTerminalAction::CompletePractice &&
              gameplay::classifyRealtimeGameplayTerminal(
                  gameplay::GameplayTerminalReason::PracticeComplete, false) ==
                  gameplay::RealtimeGameplayTerminalAction::IntegrityFailure,
          "PracticeComplete is accepted only for a session-backed attempt");

  const auto normal = gameplay::makeRealtimeGameplayAuthorityPolicy({
      .nativeManualInputAvailable = true,
      .autoPlay = false,
      .inputHandlerAvailable = true,
      .startPositionMicros = 500'000,
      .preparationActivationSongTimeMicros = 500'000,
  });
  require(normal.eligible && normal.allowedNoteRange.has_value() &&
              normal.allowedNoteRange->startMicros == 500'000 &&
              normal.allowedNoteRange->endMicros ==
                  std::numeric_limits<std::int64_t>::max() &&
              normal.activationSongTimeMicros == 500'000,
          "ordinary partial starts retain open range and activation gate");

  require(gameplay::shouldSuspendRealtimeGameplayForPause(true) &&
              !gameplay::shouldSuspendRealtimeGameplayForPause(false),
          "realtime scoring suspends only when playback also pauses");

  require(gameplay::shouldRetryRealtimeGameplayAuthorityAfterSkinFrame(
              true, true) &&
              !gameplay::shouldRetryRealtimeGameplayAuthorityAfterSkinFrame(
                  false, true) &&
              !gameplay::shouldRetryRealtimeGameplayAuthorityAfterSkinFrame(
                  true, false),
          "a deferred mobile authority starts only after a skin publishes lane "
          "geometry");

  const auto sparse = gameplay::realtimeGameplayCapacities(2, 600'000'000);
  require(sparse.replayEvents > 4096 && sparse.gaugeHistory == sparse.replayEvents &&
              sparse.automaticResults == 4096,
          "long sparse charts allow repeated judgements without enlarging the automatic result buffer");
  require(gameplay::realtimeGameplayCapacities(
              2, std::numeric_limits<std::int64_t>::max()).replayEvents ==
              (1U << 20U) &&
              gameplay::realtimeGameplayCapacities(400'000, 0).replayEvents ==
                  1'201'024,
          "duration-based replay reserve is bounded without truncating a "
          "larger note-derived requirement");
}

void testSourcePlaytimeCompletesBeforeTrailingWorkerTimeline() {
  require(gameplay::classifyRealtimeGameplayTerminal(
              gameplay::GameplayTerminalReason::ChartComplete, false, false) ==
              gameplay::RealtimeGameplayTerminalAction::Wait &&
              gameplay::classifyRealtimeGameplayTerminal(
                  gameplay::GameplayTerminalReason::ChartComplete, false, true) ==
                  gameplay::RealtimeGameplayTerminalAction::CompleteChart,
          "a completed scoring worker must still wait for the five-second playtime margin");
  require(gameplay::classifyRealtimeGameplayTerminal(
              gameplay::GameplayTerminalReason::None, false, true) ==
              gameplay::RealtimeGameplayTerminalAction::Wait &&
              gameplay::classifyRealtimeGameplayTerminal(
                  gameplay::GameplayTerminalReason::SurvivalGaugeFailed, false, true) ==
                  gameplay::RealtimeGameplayTerminalAction::SurvivalGaugeFailed,
          "the margin cannot truncate unresolved judgments or mask a late gauge failure");
  require(gameplay::classifyRealtimeGameplayTerminal(
              gameplay::GameplayTerminalReason::None, false, true, true) ==
              gameplay::RealtimeGameplayTerminalAction::CompleteChart &&
              gameplay::classifyRealtimeGameplayTerminal(
                  gameplay::GameplayTerminalReason::None, true, true, true) ==
                  gameplay::RealtimeGameplayTerminalAction::Wait,
          "a normal attempt finishes at the source playtime even while the "
          "realtime worker advances trailing empty timelines");
}

void testReplayStatePlayCompletesBeforeTrailingTimeline() {
  require(gameplay::shouldCompleteLegacyGameplayState(
              true, true, false) &&
              !gameplay::shouldCompleteLegacyGameplayState(
                  true, false, true) &&
              gameplay::shouldCompleteLegacyGameplayState(
                  false, false, true),
          "BMSPlayer REPLAY ends at its source playtime instead of waiting "
          "for trailing chart timelines; legacy practice retains its "
          "timeline-bound completion");
}

void testAutoplayUsesLastEventWhilePlayAndReplayUseLastNote() {
  constexpr std::int64_t lastPlayableNoteMicros = 10'000'000;
  constexpr std::int64_t lastEventMicros = 80'000'000;
  require(gameplay::terminalMicrosForGameplayMode(lastPlayableNoteMicros,
                                                   lastEventMicros, false) ==
              lastPlayableNoteMicros,
          "normal play and replay use the final playable note");
  require(gameplay::terminalMicrosForGameplayMode(lastPlayableNoteMicros,
                                                   lastEventMicros, true) ==
              lastEventMicros,
          "separately launched autoplay waits for the final chart event");
}

} // namespace

int main() {
  testFallbackJudgementInvalidatesRankingOnlyWhenScoringBegins();
  testSessionBackedPracticeEligibility();
  testExistingExclusionsAndNormalActivationRemain();
  testSourcePlaytimeCompletesBeforeTrailingWorkerTimeline();
  testReplayStatePlayCompletesBeforeTrailingTimeline();
  testAutoplayUsesLastEventWhilePlayAndReplayUseLastNote();
  return 0;
}
