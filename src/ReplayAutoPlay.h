#pragma once

#include "CoursePlaySession.h"
#include "ChartTiming.h"
#include "ResultContracts.h"
#include "replay/ReplayLimits.h"
#include "repositories/ReplayRepository.h"
#include "scene/play/GameplaySimulation.h"

#include <algorithm>
#include <stdexcept>

namespace replay_autoplay {
inline constexpr int kReplayId = -1;
inline constexpr const char *kLabel = "AUTO PLAY";

inline bool isAutoPlayReplayId(int replayId) { return replayId == kReplayId; }

inline void applyAutoPlayJudge(RhythmState &state,
                               const JudgeResult &judgeResult) {
  state.judgeCount[judgeResult.judgement]++;
  if (judgeResult.isComboBreak()) {
    state.combo = 0;
    state.comboBreak++;
  } else if (judgeResult.judgement != Kpoor) {
    state.combo++;
    state.maxCombo = std::max(state.maxCombo, state.combo);
  }
  state.recordFastSlow(judgeResult);
  state.applyGaugeJudgement(judgeResult.judgement);
}

inline ReplayEvent makeAutoPlayEvent(ReplayEventAction action,
                                     const bms_parser::Note *note,
                                     long long songTimeMicros,
                                     const JudgeResult &judgeResult,
                                     const RhythmState &state) {
  ReplayEvent event;
  event.action = action;
  event.lane = note != nullptr ? note->Lane : -1;
  event.noteTimeMicros = note != nullptr && note->Timeline != nullptr
                             ? note->Timeline->Timing
                             : -1;
  event.songTimeMicros = songTimeMicros;
  event.judgeTimeMicros = songTimeMicros;
  event.judgement = judgeResult.judgement;
  event.diffMicros = judgeResult.Diff;
  event.gauge = state.currentGauge;
  event.gaugeType = state.gaugeType;
  event.combo = state.combo;
  event.score = state.getScore();
  return event;
}

inline bool hasEstimatedGauge(const ReplaySummary &summary) {
  // The selector has no chart body from which to derive HCN durations.
  return summary.autoPlay && isAutoPlayReplayId(summary.id) &&
         summary.chartMeta && summary.chartMeta->LnMode == 3;
}

inline ReplaySummary BuildSummary(
    const bms_parser::ChartMeta &meta, GaugeType gaugeType, GaugeAutoShiftMode gaugeAutoShift,
    const std::optional<std::string> &playOption = std::nullopt,
    const std::optional<long long> &playOptionSeed = std::nullopt,
    const std::optional<std::string> &playOption2 = std::nullopt,
    const std::optional<long long> &playOption2Seed = std::nullopt,
    const std::string &assistOption = assist_options::kOff,
    audio::PlaybackRate playback = {},
    GameplayRuleset ruleset = kDefaultGameplayRuleset,
    GaugeType gaugeAutoShiftLowerBound = GaugeType::AssistedEasy) {
  ReplaySummary summary;
  summary.id = kReplayId;
  summary.autoPlay = true;
  summary.initialGaugeType = gaugeType;
  summary.gaugeAutoShift = gaugeAutoShift;
  summary.finalScore =
      result_contract::maximumScoreForNotes(meta.TotalNotes).value_or(0);
  summary.maxScore = summary.finalScore;
  summary.maxCombo = std::max(0, meta.TotalNotes);
  bms_parser::Chart chart;
  chart.Meta = meta;
  RhythmState state(&chart, false, ruleset);
  state.configureGauge(gaugeType, gaugeAutoShift, GaugeProfile::Standard,
                       gaugeAutoShiftLowerBound);
  state.setAssistClearMark(clear_policy::assistClearMarkRequired(
      assistOption, meta.MinBpm, meta.MaxBpm, playback));
  for (int note = 0; note < meta.TotalNotes; ++note)
    applyAutoPlayJudge(state, JudgeResult(PGreat, 0));
  summary.finalGauge = state.currentGauge;
  summary.clearType = state.completedClearTypeRank(meta.TotalNotes, playback);
  summary.createdAt = kLabel;
  summary.eventCount = std::max(0, meta.TotalNotes);
  summary.touchSampleCount = 0;
  summary.chartMeta = meta;
  summary.playOption = playOption;
  summary.playOptionSeed = playOptionSeed;
  summary.playOption2 = playOption2;
  summary.playOption2Seed = playOption2Seed;
  summary.assistOption = assist_options::normalize(assistOption);
  summary.playback = playback;
  return summary;
}

inline ReplayData BuildReplayData(
    bms_parser::Chart &chart, GaugeType gaugeType,
    GaugeAutoShiftMode gaugeAutoShift, audio::PlaybackRate playback = {},
    const std::optional<std::string> &playOption = std::nullopt,
    const std::optional<long long> &playOptionSeed = std::nullopt,
    const std::optional<std::string> &playOption2 = std::nullopt,
    const std::optional<long long> &playOption2Seed = std::nullopt,
    const std::string &assistOption = assist_options::kOff,
    bool clubMode = false,
    GaugeType gaugeAutoShiftLowerBound = GaugeType::AssistedEasy,
    GameplayRuleset ruleset = kDefaultGameplayRuleset,
    bool doublePlayFlip = false) {
  ReplayData replay;
  replay.id = kReplayId;
  replay.autoPlay = true;
  replay.chartMeta = chart.Meta;
  replay.randomSeed = chart.Meta.RandomSeed;
  replay.randomPrng = chart.Meta.RandomPrng;
  replay.randomValues = chart.Meta.RandomValues;
  replay.playOption = playOption;
  replay.playOptionSeed = playOptionSeed;
  replay.playOption2 = playOption2;
  replay.playOption2Seed = playOption2Seed;
  replay.assistOption = assist_options::normalize(assistOption);
  replay.initialGaugeType = gaugeType;
  replay.gaugeAutoShift = gaugeAutoShift;
  replay.gaugeAutoShiftLowerBound = gaugeAutoShiftLowerBound;
  replay.provenance.playback = playback;
  replay.provenance.ruleset = RulesetDescriptor::For(ruleset);
  replay.provenance.autoPlay = true;
  replay.provenance.doublePlayFlip = chart.Meta.IsDP && doublePlayFlip;
  replay.provenance.clubMode = clubMode;
  replay.createdAt = kLabel;
  replay.events.reserve(static_cast<size_t>(std::max(0, chart.Meta.TotalNotes)) *
                        2U);

  RhythmState state(&chart, false, ruleset);
  state.configureGauge(gaugeType, gaugeAutoShift, GaugeProfile::Standard,
                       gaugeAutoShiftLowerBound);
  state.setAssistClearMark(clear_policy::assistClearMarkRequired(
      replay.assistOption, chart.Meta.MinBpm, chart.Meta.MaxBpm,
      replay.provenance.playback));
  const JudgeResult perfect(PGreat, 0);
  const JudgeResult noJudge(None, 0);

  std::vector<const bms_parser::Note *> eventNotes;
  std::vector<long long> gaugeTicks;
  const bool lr2 = ruleset == GameplayRuleset::LR2;
  constexpr auto interval = gameplay::GameplaySimulation::kHellChargeGaugeTickMicros;
  for (auto *measure : chart.Measures) {
    if (measure == nullptr) {
      continue;
    }
    for (auto *timeline : measure->TimeLines) {
      if (timeline == nullptr) {
        continue;
      }
      for (auto *note : timeline->Notes) {
        if (note == nullptr || note->IsLandmineNote()) {
          continue;
        }
        const auto *longNote = dynamic_cast<const bms_parser::LongNote *>(note);
        if (longNote && !longNote->IsTail() && longNote->Tail &&
            longNote->Tail->Timeline && effectiveLongNoteIsHellCharge(longNote, chart)) {
          // A perfect synthetic hold crosses the strict 200ms threshold
          // repeatedly. LR2 includes the update landing on the head and
          // removes the hold before its tail update. Beatoraja integrates
          // through the tail before processing the release.
          const auto start = timeline->Timing;
          const auto end = longNote->Tail->Timeline->Timing;
          const auto duration = chart_timing::subtract(end, start);
          for (long long offset = interval; offset < duration; offset += interval) {
            if (gaugeTicks.size() >= replay::kReplayLimits.maxInputTransitions)
              throw std::length_error("Too many autoplay gauge events");
            const auto tick = chart_timing::add(start, offset + (lr2 && start > 0 ? 0 : 1));
            if (!lr2 || tick < end) gaugeTicks.push_back(tick);
          }
        }
        if (longNote != nullptr && !effectiveLongNoteIsCharge(longNote, chart)) {
          // Java never judges an unheld classic end through the lane scan.
          if (longNote->IsTail() && !replay_note::hasActiveIdentity(longNote->Head)) {
            continue;
          }
          eventNotes.push_back(note);
          // Held classic ends follow the direct pair, including displaced ends.
          if (!longNote->IsTail() && longNote->Tail != nullptr &&
              !replay_note::hasActiveIdentity(longNote->Tail)) {
            eventNotes.push_back(longNote->Tail);
          }
          continue;
        }
        eventNotes.push_back(note);
      }
    }
  }
  std::stable_sort(eventNotes.begin(), eventNotes.end(),
      [](const auto *left, const auto *right) {
        return left->Timeline->Timing < right->Timeline->Timing;
      });
  std::ranges::sort(gaugeTicks);
  auto tick = gaugeTicks.begin();
  for (const auto *note : eventNotes) {
    replay.consumerIdentityCompatible &= replay_note::hasActiveIdentity(note);
    const auto time = note->Timeline->Timing;
    while (tick != gaugeTicks.end() && (*tick < time || (!lr2 && *tick == time))) {
      state.applyGaugeJudgementRate(Great, 0.5F);
      replay.events.push_back(makeAutoPlayEvent(
          ReplayEventAction::Gauge, nullptr, *tick++, JudgeResult(Great, 0), state));
    }
    if (const auto *longNote = dynamic_cast<const bms_parser::LongNote *>(note)) {
      if (longNote->IsTail() || effectiveLongNoteIsCharge(longNote, chart)) {
        applyAutoPlayJudge(state, perfect);
      }
      replay.events.push_back(makeAutoPlayEvent(
          longNote->IsTail() ? ReplayEventAction::Release : ReplayEventAction::Press,
          note, time, perfect, state));
      continue;
    }
    applyAutoPlayJudge(state, perfect);
    replay.events.push_back(makeAutoPlayEvent(
        ReplayEventAction::Press, note, time, perfect, state));
    replay.events.push_back(makeAutoPlayEvent(
        ReplayEventAction::Release, note, time, noJudge, state));
  }

  replay.finalScore = state.getScore();
  replay.maxCombo = state.maxCombo;
  replay.finalGauge = state.currentGauge;
  replay.clearType = state.completedClearTypeRank(chart.Meta.TotalNotes, replay.provenance.playback);
  return replay;
}
} // namespace replay_autoplay
