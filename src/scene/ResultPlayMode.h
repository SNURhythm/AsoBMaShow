#pragma once

#include "ResultScene.h"
#include "../PlayOptionUtils.h"

[[nodiscard]] inline play_options::PlayModeDisplayLabel
resultPlayModeDisplayLabel(const LocalResultSource &source) {
  const auto &practiceOptions = source.practiceOptions;
  const auto &meta = source.meta;
  const auto &presentationReplay = source.presentationReplay;
  const auto &retryData = source.retryData;
  if (practiceOptions.enabled) {
    return play_options::formatPlayModeDisplayLabel(
        meta, practiceOptions.playOption, practiceOptions.playOptionSeed,
        practiceOptions.playOption2, practiceOptions.playOption2Seed);
  }
  if (presentationReplay.has_value()) {
    return play_options::formatPlayModeDisplayLabel(*presentationReplay);
  }
  if (retryData.has_value()) {
    return play_options::formatPlayModeDisplayLabel(*retryData);
  }
  const auto &saved = source.attemptProvenance;
  return play_options::formatPlayModeDisplayLabel(
      meta, saved.player1.option, saved.player1.seed, saved.player2.option, saved.player2.seed);
}
