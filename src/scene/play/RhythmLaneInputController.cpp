#include "RhythmLaneInputController.h"
#include "GameplayCandidateSelection.h"
#include "GameplayNoteJudgeRole.h"
#include "LongNoteJudgement.h"
#include "ManualKeysoundSelection.h"
#include "../../ChartTiming.h"
#include "../../CoursePlaySession.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <span>
#include <utility>

namespace {
struct PressLaneCandidate {
  int lane = 0;
  bms_parser::Note *note = nullptr;
  JudgeResult judge = JudgeResult(None, 0);
};

long long noteTimingMicros(const bms_parser::Note *note);

JudgeResult judgeInputNote(const gameplay::CompiledGameplayJudge &judge,
                          const bms_parser::Note *note,
                          gameplay::NoteJudgeRole role, long long inputTime) {
  const long long diff = chart_timing::subtract(inputTime, noteTimingMicros(note));
  const auto context = gameplay::windowContextForRole(role);
  if (note->IsPlayed) {
    const auto poor = judge.window(context, Kpoor);
    return JudgeResult(judge.rules().repeatedKpoor && poor.has_value() &&
                           poor->earlyMicros <= diff && diff <= poor->lateMicros
                           ? Kpoor : None, diff);
  }
  if (judge.rules().singleMiss && note->PlayedTime != 0) {
    const auto good = judge.window(context, Good);
    if (!good.has_value() || diff < good->earlyMicros || diff > good->lateMicros) {
      return JudgeResult(None, diff);
    }
  }
  return judge.judgeAt(role, noteTimingMicros(note), inputTime);
}

JudgeResult judgeClassicLongNoteRelease(
    GameplayRuleset ruleset, const JudgeResult &acceptedHeadJudge,
    const JudgeResult &tailJudge) {
  const JudgeResult normalizedTail =
      tailJudge.judgement == None || tailJudge.judgement == Kpoor
          ? JudgeResult(Poor, tailJudge.Diff) : tailJudge;
  const JudgeResult combined = gameplay::worseLongNoteJudge(acceptedHeadJudge, normalizedTail);
  // LR2 caps classic LN failure at BAD. Beatoraja caps early releases only.
  return ruleset == GameplayRuleset::LR2 || combined.Diff < 0
             ? gameplay::normalizeLongNoteReleaseJudge(combined) : combined;
}

long long noteTimingMicros(const bms_parser::Note *note) {
  return note != nullptr && note->Timeline != nullptr ? note->Timeline->Timing
                                                      : 0;
}

void setReplayEvent(RhythmLaneInputController::Result &result,
                    ReplayEventAction action, int lane,
                    const bms_parser::Note *note, long long songTimeMicros,
                    long long judgeTimeMicros,
                    const JudgeResult &judgeResult) {
  result.hasReplayEvent = true;
  result.replayEvent = {action, lane, note, songTimeMicros, judgeTimeMicros,
                        judgeResult};
}
} // namespace

RhythmLaneInputController::RhythmLaneInputController(
    bms_parser::Chart *chart, IPlayfieldPresentationEvents *events,
    std::unordered_map<int, bool> &lanePressed, Judge effectiveJudge,
    int longNoteModeOverride,
    std::optional<NoteTimeRange> allowedNoteRange)
    : RhythmLaneInputController(
          chart, events, lanePressed,
          gameplay::CompiledGameplayJudge::from(effectiveJudge),
          longNoteModeOverride, std::move(allowedNoteRange)) {}

RhythmLaneInputController::RhythmLaneInputController(
    bms_parser::Chart *chart, IPlayfieldPresentationEvents *events,
    std::unordered_map<int, bool> &lanePressed,
    gameplay::CompiledGameplayJudge effectiveJudge, int longNoteModeOverride,
    std::optional<NoteTimeRange> allowedNoteRange)
    : chart(chart), events(events), lanePressed(lanePressed),
      longNoteModeOverride(longNoteModeOverride),
      judge(std::move(effectiveJudge)),
      allowedNoteRange(std::move(allowedNoteRange)) {
  for (const auto context : {gameplay::JudgeWindowContext::Normal,
                              gameplay::JudgeWindowContext::Scratch}) {
    for (const auto &window : judge.rules().contexts[static_cast<std::size_t>(context)].windows) {
      latePoorTiming = std::max(latePoorTiming, static_cast<long long>(window.lateMicros));
    }
  }
  resetLaneStates();
}

void RhythmLaneInputController::prepareOrdinaryInput() {
  if (ordinaryInputPrepared || chart == nullptr) return;
  indexKeysoundNotes();
  // Only LR2 collects candidate arrays. A press examines at most its own
  // lane and one compensation lane, never all chart lanes.
  std::size_t capacity = 0;
  if (judge.rules().multiBad) {
    for (const auto &[lane, notes] : keysoundNotesByLane) {
      (void)lane;
      capacity = std::max(capacity, notes.size() * 2);
    }
    judgeCandidateNotes.reserve(capacity);
    judgeCandidates.reserve(capacity);
    multiBadSourceIndices.reserve(capacity);
  }
  inputTransactions.reserve(std::max<std::size_t>(2, capacity + 1));
  ordinaryInputPrepared = true;
}

void RhythmLaneInputController::trackHeldTail(bms_parser::LongNote *head) {
  auto *tail = head->Tail;
  if (!tail || !tail->IsHolding || tail->IsPlayed) return;
  auto &held = heldTailsByLane[head->Lane];
  std::erase_if(held, [](const auto *item) {
    return !item->IsHolding || item->IsPlayed;
  });
  if (std::ranges::find(held, tail) != held.end()) return;
  const auto position = std::ranges::upper_bound(
      held, noteTimingMicros(head), {}, [](const auto *item) {
        return noteTimingMicros(item->Head);
      });
  held.insert(position, tail);
}

void RhythmLaneInputController::indexKeysoundNotes() {
  keysoundNotesByLane.clear();
  hellChargeHeadsByLane.clear();
  if (chart == nullptr) {
    return;
  }
  for (const auto *measure : chart->Measures) {
    if (measure == nullptr) {
      continue;
    }
    for (const auto *timeline : measure->TimeLines) {
      if (timeline == nullptr) {
        continue;
      }
      for (auto *note : timeline->Notes) {
        if (note == nullptr || note->IsLandmineNote()) {
          continue;
        }
        auto *longNote = dynamic_cast<bms_parser::LongNote *>(note);
        if (longNote != nullptr) {
          if (longNote->IsTail()) continue;
          trackHeldTail(longNote);
        }
        keysoundNotesByLane[note->Lane].push_back(note);
        if (longNote != nullptr && effectiveLongNoteIsHellCharge(longNote, chart, longNoteModeOverride))
          hellChargeHeadsByLane[note->Lane].push_back(note);
      }
      for (auto *note : timeline->InvisibleNotes) {
        if (note != nullptr) {
          keysoundNotesByLane[note->Lane].push_back(note);
        }
      }
    }
  }
  for (auto &[lane, notes] : keysoundNotesByLane) {
    (void)lane;
    std::stable_sort(notes.begin(), notes.end(),
                     [](const bms_parser::Note *left,
                        const bms_parser::Note *right) {
                       return noteTimingMicros(left) <
                              noteTimingMicros(right);
                     });
  }
}

bms_parser::Note *RhythmLaneInputController::selectFallbackKeysound(
    int mainLane, int compensateLane, long long inputTime) const {
  const auto notesFor = [&](int lane, bool available) {
    if (!available) {
      return std::span<bms_parser::Note *const>();
    }
    const auto found = keysoundNotesByLane.find(lane);
    return found == keysoundNotesByLane.end()
               ? std::span<bms_parser::Note *const>()
               : std::span<bms_parser::Note *const>(found->second);
  };
  const auto mainState = lanePressed.find(mainLane);
  const auto compensationState = lanePressed.find(compensateLane);
  const auto mainNotes = notesFor(
      mainLane, mainState != lanePressed.end() && !mainState->second);
  const auto compensationNotes = notesFor(
      compensateLane,
      compensateLane != mainLane && compensationState != lanePressed.end() &&
          !compensationState->second);
  const long long rangeStart =
      allowedNoteRange.has_value()
          ? allowedNoteRange->startMicros
          : std::numeric_limits<long long>::min();
  const long long rangeEnd =
      allowedNoteRange.has_value()
          ? allowedNoteRange->endMicros
          : std::numeric_limits<long long>::max();
  const auto selected = gameplay::selectManualKeysound<bms_parser::Note *>(
      mainNotes, compensationNotes, inputTime, rangeStart, rangeEnd,
      [](const bms_parser::Note *note) {
        return noteTimingMicros(note);
      });
  switch (selected.lane) {
  case gameplay::ManualKeysoundLane::Main:
    return mainNotes[selected.index];
  case gameplay::ManualKeysoundLane::Compensation:
    return compensationNotes[selected.index];
  case gameplay::ManualKeysoundLane::None:
    return nullptr;
  }
  return nullptr;
}

bms_parser::LongNote *RhythmLaneInputController::passingHellChargeHead(
    int lane, long long time) const {
  const auto found = hellChargeHeadsByLane.find(lane);
  if (found == hellChargeHeadsByLane.end()) return nullptr;
  const auto &notes = found->second;
  auto end = std::ranges::upper_bound(notes, time, {}, noteTimingMicros);
  while (end != notes.begin()) {
    auto *head = dynamic_cast<bms_parser::LongNote *>(*--end);
    if (head == nullptr || head->IsTail() ||
        !effectiveLongNoteIsHellCharge(head, chart, longNoteModeOverride)) continue;
    return head->Tail != nullptr && noteAllowed(head) && time < noteTimingMicros(head->Tail)
               ? head : nullptr;
  }
  return nullptr;
}

void RhythmLaneInputController::trackHeadVoice(bms_parser::Note *note) {
  auto *head = dynamic_cast<bms_parser::LongNote *>(note);
  if (head != nullptr && !head->IsTail() && head->Wav != bms_parser::Parser::NoWav)
    headVoices[head].muted = false;
}

void RhythmLaneInputController::setHeadVoiceGain(Result &result,
    bms_parser::LongNote *head, bool muted) {
  const auto voice = headVoices.find(head);
  if (voice == headVoices.end() || voice->second.muted == muted) return;
  voice->second.muted = muted;
  result.gainNote = head;
  result.keysoundGain = muted ? 0.0F : 1.0F;
}

RhythmLaneInputController::Result RhythmLaneInputController::onMissedNote(
    bms_parser::Note *note, long long songTimeMicros) {
  Result result;
  auto *head = dynamic_cast<bms_parser::LongNote *>(note);
  const auto voice = headVoices.find(head);
  if (head == nullptr || voice == headVoices.end() ||
      passingHellChargeHead(head->Lane, songTimeMicros) != head) return result;
  voice->second.missed = true;
  updateHellChargeVoice(result, head->Lane, songTimeMicros, lanePressed[head->Lane]);
  return result;
}

void RhythmLaneInputController::updateHellChargeVoice(Result &result,
    int lane, long long time, bool pressed) {
  auto *head = passingHellChargeHead(lane, time);
  if (head == nullptr || !head->IsPlayed) return;
  const auto found = acceptedChargeTailJudges.find(head->Tail);
  const auto voice = headVoices.find(head);
  if ((voice != headVoices.end() && voice->second.missed) ||
      (found != acceptedChargeTailJudges.end() &&
       (found->second == Bad || found->second == Poor)))
    setHeadVoiceGain(result, head, !pressed);
}

std::span<const RhythmLaneInputController::Result>
RhythmLaneInputController::advanceHellChargeVoices(long long time) {
  pendingTransactions.clear();
  for (const auto &[lane, heads] : hellChargeHeadsByLane) {
    Result result;
    const auto pressed = lanePressed.find(lane);
    updateHellChargeVoice(result, lane, time,
                         pressed != lanePressed.end() && pressed->second);
    if (result.gainNote != nullptr) pendingTransactions.push_back(result);
  }
  return pendingTransactions;
}

RhythmLaneInputController::Result RhythmLaneInputController::resolveRelease(
    bms_parser::LongNote *tail, const JudgeResult &applied,
    long long releasedTime, long long songTime, bool mute) {
  Result result;
  result.note = tail;
  resolveQuickRetryNote(tail);
  tail->Release(releasedTime);
  result.keySoundNote = tail;
  if (mute) setHeadVoiceGain(result, tail->Head, true);
  if (effectiveLongNoteIsCharge(tail, chart, longNoteModeOverride))
    acceptedChargeTailJudges[tail] = applied.judgement;
  result.judge = applied;
  result.hasJudge = true;
  setReplayEvent(result, ReplayEventAction::Release, tail->Lane, tail,
                 songTime, releasedTime, applied);
  return result;
}

std::span<const RhythmLaneInputController::Result>
RhythmLaneInputController::advancePendingReleases(long long time) {
  pendingTransactions.clear();
  for (auto it = pendingReleases.begin(); it != pendingReleases.end();) {
    if (it->second.deadline > time) { ++it; continue; }
    const auto pending = it->second;
    it = pendingReleases.erase(it);
    if (pending.tail->IsPlayed || !pending.tail->IsHolding) continue;
    pendingTransactions.push_back(resolveRelease(pending.tail, pending.judge,
        pending.releasedTime, time, true));
  }
  return pendingTransactions;
}

RhythmLaneInputController::ResultBatch
RhythmLaneInputController::pressLane(int lane, const InputContext &context) {
  return pressLane(lane, lane, context);
}

RhythmLaneInputController::Result
RhythmLaneInputController::pressLaneForPreparation(
    int mainLane, int compensateLane, const InputContext &context) {
  Result result;
  if (chart == nullptr ||
      (allowedNoteRange.has_value() &&
       context.songTimeMicros >= allowedNoteRange->endMicros)) {
    return result;
  }
  auto mainState = lanePressed.find(mainLane);
  const auto compensationState = lanePressed.find(compensateLane);
  if ((mainState == lanePressed.end() || mainState->second) &&
      (compensateLane == mainLane ||
       compensationState == lanePressed.end() ||
       compensationState->second)) {
    return result;
  }

  prepareOrdinaryInput();
  const long long eventTime = inputTimeMicros(context);
  result.keySoundNote =
      selectFallbackKeysound(mainLane, compensateLane, eventTime);
  trackHeadVoice(result.keySoundNote);
  if (mainState != lanePressed.end()) {
    mainState->second = true;
  }
  if (events != nullptr) {
    events->onLanePressed(mainLane, JudgeResult(None, 0),
                          context.laneBeamTimeMicros);
  }
  setReplayEvent(result, ReplayEventAction::Press, mainLane, nullptr,
                 eventTime, eventTime, JudgeResult(None, 0));
  return result;
}

RhythmLaneInputController::Result
RhythmLaneInputController::releaseLaneForPreparation(
    int lane, const InputContext &context) {
  Result result;
  if (chart == nullptr ||
      (allowedNoteRange.has_value() &&
       context.songTimeMicros >= allowedNoteRange->endMicros)) {
    return result;
  }
  auto laneState = lanePressed.find(lane);
  if (laneState == lanePressed.end() || !laneState->second) {
    return result;
  }
  laneState->second = false;
  if (events != nullptr) {
    events->onLaneReleased(lane, context.laneBeamTimeMicros);
  }
  const long long eventTime = inputTimeMicros(context);
  setReplayEvent(result, ReplayEventAction::Release, lane, nullptr,
                 eventTime, eventTime, JudgeResult(None, 0));
  return result;
}

RhythmLaneInputController::ResultBatch RhythmLaneInputController::pressLane(
    int mainLane, int compensateLane, const InputContext &context) {
  inputTransactions.clear();
  judgeCandidateNotes.clear();
  judgeCandidates.clear();
  multiBadSourceIndices.clear();
  Result result;
  if (chart == nullptr ||
      (allowedNoteRange.has_value() &&
       context.songTimeMicros >= allowedNoteRange->endMicros)) {
    return resultBatch(result);
  }

  auto mainLaneIt = lanePressed.find(mainLane);
  std::array<int, 2> candidates{};
  size_t candidateCount = 0;
  if (mainLaneIt != lanePressed.end() && !mainLaneIt->second) {
    candidates[candidateCount++] = mainLane;
  }
  auto compensateLaneIt = lanePressed.find(compensateLane);
  if (compensateLane != mainLane && compensateLaneIt != lanePressed.end() &&
      !compensateLaneIt->second) {
    candidates[candidateCount++] = compensateLane;
  }
  if (candidateCount == 0) {
    return resultBatch(result);
  }

  prepareOrdinaryInput();
  const long long inputTime = inputTimeMicros(context);
  if (const auto pending = pendingReleases.find(mainLane); pending != pendingReleases.end() &&
      inputTime < pending->second.deadline) {
    updateHellChargeVoice(result, mainLane, inputTime, true);
    pendingReleases.erase(pending);
    mainLaneIt->second = true;
    if (events != nullptr) events->onLanePressed(mainLane, JudgeResult(None, 0), context.laneBeamTimeMicros);
    setReplayEvent(result, ReplayEventAction::Press, mainLane, nullptr, inputTime, inputTime, JudgeResult(None, 0));
    inputTransactions.push_back(result);
    return resultBatch(result);
  }
  const auto suppressedPress = suppressedBackspinPressMicros.find(mainLane);
  if (suppressedPress != suppressedBackspinPressMicros.end()) {
    const bool continuation = suppressedPress->second == inputTime;
    suppressedBackspinPressMicros.erase(suppressedPress);
    if (continuation) {
      mainLaneIt->second = true;
      if (events != nullptr) {
        events->onLanePressed(mainLane, JudgeResult(None, 0),
                              context.laneBeamTimeMicros);
      }
      setReplayEvent(result, ReplayEventAction::Press, mainLane, nullptr,
                     inputTime, inputTime, JudgeResult(None, 0));
      inputTransactions.push_back(result);
      return resultBatch(result);
    }
  }
  const long long futureCutoff = std::max(
      judge.latestHittableNoteTiming(gameplay::NoteJudgeRole::Normal, inputTime),
      judge.latestHittableNoteTiming(gameplay::NoteJudgeRole::Scratch, inputTime));
  const auto poorCutoff = chart_timing::subtract(inputTime, latePoorTiming);
  const bool lr2Selection = judge.rules().multiBad;
  bool hasSelectedCandidate = false;
  bool stopScanning = false;
  PressLaneCandidate selectedCandidate;

  for (const auto *measure : chart->Measures) {
    if (measure == nullptr) {
      continue;
    }
    for (const auto *timeline : measure->TimeLines) {
      if (timeline == nullptr) {
        continue;
      }
      if (timeline->Timing < poorCutoff) {
        continue;
      }
      // Match the reference scanner's dmtime >= mjudgeend guard; the raw
      // judgement windows are inclusive, but their outer scan cutoff is not.
      if (timeline->Timing >= futureCutoff) {
        stopScanning = true;
        break;
      }
      for (size_t candidateIdx = 0; candidateIdx < candidateCount;
           ++candidateIdx) {
        const int lane = candidates[candidateIdx];
        if (lane < 0 || static_cast<size_t>(lane) >= timeline->Notes.size()) {
          continue;
        }
        auto *note = timeline->Notes[lane];
        const auto *longNote =
            dynamic_cast<const bms_parser::LongNote *>(note);
        if (note == nullptr || note->IsLandmineNote() ||
            (longNote != nullptr && longNote->IsTail()) ||
            !noteAllowed(note)) {
          continue;
        }
        const auto role = gameplay::judgeRoleFor(note, chart->Meta, longNoteModeOverride);
        const JudgeResult noteJudge = judgeInputNote(judge, note, role, inputTime);
        if (lr2Selection) {
          const std::size_t sourceIndex = judgeCandidateNotes.size();
          judgeCandidateNotes.push_back(note);
          judgeCandidates.push_back({
              .sourceIndex = sourceIndex,
              .timingMicros = noteTimingMicros(note),
              .longNoteHead = longNote != nullptr && !longNote->IsTail(),
              .judge = !note->IsPlayed && noteJudge.judgement == None && longNote != nullptr
                           ? judge.judgeAt(chartLaneIsScratch(chart->Meta, lane)
                                               ? gameplay::NoteJudgeRole::Scratch
                                               : gameplay::NoteJudgeRole::Normal,
                                           noteTimingMicros(note), inputTime)
                           : noteJudge,
              .selectable = noteJudge.judgement != None,
              .played = note->IsPlayed,
          });
          continue;
        }
        const PressLaneCandidate candidate{lane, note, noteJudge};
        if (hasSelectedCandidate && !selectedCandidate.note->IsPlayed &&
            (note->IsPlayed || !gameplay::preferPressCandidate(
                context.notePriorityMode, judge, gameplay::windowContextForRole(role),
                selectedCandidate.judge.Diff, noteJudge.Diff))) {
          continue;
        }
        if (noteJudge.judgement == None) {
          hasSelectedCandidate = false;
          continue;
        }
        if (noteJudge.judgement != Kpoor || !hasSelectedCandidate ||
            gameplay::timingMagnitude(selectedCandidate.judge.Diff) >
                gameplay::timingMagnitude(noteJudge.Diff)) {
          selectedCandidate = candidate;
          hasSelectedCandidate = true;
        }
      }
      if (stopScanning) {
        break;
      }
    }
    if (stopScanning) {
      break;
    }
  }

  if (lr2Selection) {
    multiBadSourceIndices.resize(judgeCandidates.size());
    const auto windowContext = chartLaneIsScratch(chart->Meta, mainLane)
                                   ? gameplay::JudgeWindowContext::Scratch
                                   : gameplay::JudgeWindowContext::Normal;
    const auto resolution = gameplay::resolveLr2Candidates(
        judgeCandidates, multiBadSourceIndices,
        judge.rules().contexts[static_cast<std::size_t>(windowContext)],
        judge.rules().candidateSelection);
    multiBadSourceIndices.resize(resolution.multiBadCount);
    if (resolution.selectedSourceIndex.has_value() &&
        *resolution.selectedSourceIndex < judgeCandidateNotes.size()) {
      const std::size_t selectedIndex = *resolution.selectedSourceIndex;
      selectedCandidate = {
          .lane = judgeCandidateNotes[selectedIndex]->Lane,
          .note = judgeCandidateNotes[selectedIndex],
          .judge = judgeCandidates[selectedIndex].judge,
      };
      hasSelectedCandidate = true;
    }
  }

  if (hasSelectedCandidate) {
    for (const std::size_t sourceIndex : multiBadSourceIndices) {
      if (sourceIndex >= judgeCandidateNotes.size()) {
        continue;
      }
      auto *multiBadNote = judgeCandidateNotes[sourceIndex];
      if (multiBadNote == nullptr || multiBadNote->IsPlayed) {
        continue;
      }
      multiBadNote->Play(inputTime);
      if (multiBadNote->IsLongNote()) {
        auto *longNote = static_cast<bms_parser::LongNote *>(multiBadNote);
        if (!effectiveLongNoteIsCharge(longNote, chart, longNoteModeOverride) &&
            !longNote->IsTail() && longNote->Tail != nullptr &&
            !longNote->Tail->IsPlayed) {
          longNote->Tail->Play(inputTime);
        }
      }
      Result multiBad;
      multiBad.note = multiBadNote;
      multiBad.hasJudge = true;
      multiBad.judge =
          JudgeResult(Bad, chart_timing::subtract(inputTime, noteTimingMicros(multiBadNote)));
      setReplayEvent(multiBad, ReplayEventAction::MultiBad,
                     multiBadNote->Lane, multiBadNote, inputTime, inputTime,
                     multiBad.judge);
      inputTransactions.push_back(multiBad);
    }
    result = pressNote(selectedCandidate.note, inputTime, inputTime);
    updateHellChargeVoice(result, mainLane, inputTime, true);
    result.note = selectedCandidate.note;
    if (auto pressedIt = lanePressed.find(selectedCandidate.lane);
        pressedIt != lanePressed.end()) {
      pressedIt->second = true;
    }
    if (events != nullptr) {
      events->onLanePressed(selectedCandidate.lane, result.judge,
                            context.laneBeamTimeMicros);
    }
    inputTransactions.push_back(result);
    return resultBatch(result);
  }

  if (passingHellChargeHead(mainLane, inputTime) == nullptr)
    result.keySoundNote = selectFallbackKeysound(mainLane, compensateLane, inputTime);
  trackHeadVoice(result.keySoundNote);
  updateHellChargeVoice(result, mainLane, inputTime, true);
  if (mainLaneIt != lanePressed.end()) {
    mainLaneIt->second = true;
  }
  if (events != nullptr) {
    events->onLanePressed(mainLane, JudgeResult(None, 0),
                          context.laneBeamTimeMicros);
  }
  setReplayEvent(result, ReplayEventAction::Press, mainLane, nullptr,
                 inputTime, inputTime, JudgeResult(None, 0));
  inputTransactions.push_back(result);
  return resultBatch(result);
}

RhythmLaneInputController::ResultBatch
RhythmLaneInputController::releaseLane(int lane,
                                       const InputContext &context,
                                       bool isBackSpin) {
  inputTransactions.clear();
  Result result;
  if (chart == nullptr ||
      (allowedNoteRange.has_value() &&
       context.songTimeMicros >= allowedNoteRange->endMicros)) {
    return resultBatch(result);
  }
  auto laneIt = lanePressed.find(lane);
  if (laneIt == lanePressed.end() || !laneIt->second) {
    return resultBatch(result);
  }
  laneIt->second = false;
  if (events != nullptr) {
    events->onLaneReleased(lane, context.laneBeamTimeMicros);
  }

  const long long inputTime = inputTimeMicros(context);
  // An external controller can hand off a chart with a head already held
  // before our first press. Fully counted tap-only charts need no such index.
  if (!ordinaryInputPrepared && !heldTailsByLane.contains(lane) &&
      (chart->Meta.TotalLongNotes > 0 || chart->Meta.TotalNotes == 0)) {
    prepareOrdinaryInput();
  }
  updateHellChargeVoice(result, lane, inputTime, isBackSpin);
  if (auto found = heldTailsByLane.find(lane); found != heldTailsByLane.end()) {
    auto &held = found->second;
    std::erase_if(held, [](const auto *tail) {
      return !tail->IsHolding || tail->IsPlayed;
    });
    for (auto *tail : held) {
      if (!noteAllowed(tail)) continue;
      // The accepted head owns its tail even if a later chart row has
      // displaced that endpoint. A prior HCN may also need muting here.
      if (result.gainNote != nullptr) inputTransactions.push_back(result);
      result = releaseNote(tail, inputTime, inputTime, isBackSpin);
      if (!result.hasReplayEvent) {
        setReplayEvent(result, ReplayEventAction::Release, lane, nullptr,
                       inputTime, inputTime, result.judge);
      }
      inputTransactions.push_back(result);
      return resultBatch(result);
    }
  }

  setReplayEvent(result, ReplayEventAction::Release, lane, nullptr, inputTime,
                 inputTime, JudgeResult(None, 0));
  inputTransactions.push_back(result);
  return resultBatch(result);
}

bool RhythmLaneInputController::chargeTailJudgedSuccessfully(
    const bms_parser::LongNote *tail) const {
  const auto found = acceptedChargeTailJudges.find(tail);
  return found != acceptedChargeTailJudges.end() &&
         (found->second == PGreat || found->second == Great ||
          found->second == Good);
}

void RhythmLaneInputController::resetLaneStates() {
  lanePressed.clear();
  acceptedLongHeadJudges.clear();
  heldTailsByLane.clear();
  quickRetryProjection_ = {};
  acceptedChargeTailJudges.clear();
  suppressedBackspinPressMicros.clear();
  pendingReleases.clear();
  headVoices.clear();
  if (chart == nullptr) {
    return;
  }
  for (const auto lane : chart->Meta.GetTotalLaneIndices()) {
    lanePressed[lane] = false;
  }
}

long long RhythmLaneInputController::inputTimeMicros(
    const InputContext &context) const {
  const auto delay = chart_timing::rounded(std::trunc(context.inputDelay * 1'000'000.0));
  return chart_timing::subtract(context.songTimeMicros, delay);
}

bool RhythmLaneInputController::noteAllowed(
    const bms_parser::Note *note) const {
  return note != nullptr &&
         (!allowedNoteRange.has_value() ||
          allowedNoteRange->contains(note));
}

RhythmLaneInputController::ResultBatch
RhythmLaneInputController::resultBatch(const Result &selected) const {
  ResultBatch result;
  static_cast<Result &>(result) = selected;
  result.transactions = inputTransactions;
  return result;
}

const quick_retry::Projection &RhythmLaneInputController::quickRetryProjection() const noexcept {
  return quickRetryProjection_;
}

void RhythmLaneInputController::resolveQuickRetryNote(const bms_parser::Note *note) {
  const auto *longNote = dynamic_cast<const bms_parser::LongNote *>(note);
  if (longNote == nullptr) return;
  const auto *head = longNote->IsTail() ? longNote->Head : longNote;
  const auto found = acceptedLongHeadJudges.find(head);
  if (found == acceptedLongHeadJudges.end() || !found->second.pending) return;
  const auto judgement = found->second.judge.judgement;
  --quickRetryProjection_.pendingClassicJudgements[gameplay::normalizeLongNoteJudgement(judgement)];
  found->second.pending = false;
}

void RhythmLaneInputController::rememberAcceptedLongHeadJudge(
    bms_parser::LongNote *head, const JudgeResult &judgeResult) {
  resolveQuickRetryNote(head);
  trackHeldTail(head);
  const bool pending = head->Tail != nullptr && !head->Tail->IsPlayed &&
                       effectiveLongNoteIsClassic(head, chart, longNoteModeOverride);
  acceptedLongHeadJudges.insert_or_assign(head, AcceptedLongHeadJudge{judgeResult, pending});
  if (pending) quickRetryProjection_.acceptClassicHead(judgeResult.judgement);
}

JudgeResult RhythmLaneInputController::acceptedLongHeadJudge(
    const bms_parser::LongNote *tail) const {
  if (tail == nullptr || tail->Head == nullptr) return JudgeResult(None, 0);
  const auto found = acceptedLongHeadJudges.find(tail->Head);
  if (found != acceptedLongHeadJudges.end()) return found->second.judge;
  return judge.judgeAt(
      gameplay::judgeRoleFor(tail->Head, chart->Meta, longNoteModeOverride),
      noteTimingMicros(tail->Head), tail->Head->PlayedTime);
}

RhythmLaneInputController::Result
RhythmLaneInputController::pressNote(bms_parser::Note *note,
                                     long long pressedTime,
                                     long long songTimeMicros) {
  Result result;
  result.note = note;
  if (note == nullptr) {
    return result;
  }
  result.keySoundNote = note;
  trackHeadVoice(note);

  const JudgeResult judgeResult = judgeInputNote(judge, note,
      gameplay::judgeRoleFor(note, chart->Meta, longNoteModeOverride), pressedTime);
  result.judge = judgeResult;
  if (judgeResult.judgement == None) {
    return result;
  }
  if (judge.rules().singleMiss && judgeResult.judgement == Kpoor) {
    note->PlayedTime = pressedTime != 0 ? pressedTime : 1;
  }
  if (judgeResult.judgement == Bad && !judge.rules().vanishBad) {
    note->PlayedTime = pressedTime != 0 ? pressedTime : 1;
    result.hasJudge = true;
    setReplayEvent(result, ReplayEventAction::Press, note->Lane, note,
                   songTimeMicros, pressedTime, judgeResult);
    return result;
  }
  if (judgeResult.isNotePlayed()) {
    if (note->IsLongNote()) {
      auto *longNote = static_cast<bms_parser::LongNote *>(note);
      if (!longNote->IsTail()) {
        longNote->Press(pressedTime);
        rememberAcceptedLongHeadJudge(longNote, judgeResult);
        result.hasJudge =
            effectiveLongNoteIsCharge(longNote, chart, longNoteModeOverride);
        setReplayEvent(result, ReplayEventAction::Press, note->Lane, note,
                       songTimeMicros, pressedTime, judgeResult);
      }
      return result;
    }
    note->Press(pressedTime);
  }
  result.hasJudge = true;
  setReplayEvent(result, ReplayEventAction::Press, note->Lane, note,
                 songTimeMicros, pressedTime, judgeResult);
  return result;
}

RhythmLaneInputController::Result
RhythmLaneInputController::releaseNote(bms_parser::Note *note,
                                       long long releasedTime,
                                       long long songTimeMicros,
                                       bool isBackSpin) {
  Result result;
  result.note = note;
  auto *tail = dynamic_cast<bms_parser::LongNote *>(note);
  if (tail == nullptr || !tail->IsTail() || !tail->IsHolding) return result;
  const auto tailJudge = judge.judgeAt(
      gameplay::judgeRoleFor(tail, chart->Meta, longNoteModeOverride),
      noteTimingMicros(tail), releasedTime);
  const bool charge = effectiveLongNoteIsCharge(tail, chart, longNoteModeOverride);
  const bool scratch = chart->Meta.KeyMode != 24 && chart->Meta.KeyMode != 48 &&
                       chartLaneIsScratch(chart->Meta, tail->Lane);
  if (charge && scratch && !isBackSpin && tailJudge.judgement != None &&
      tailJudge.judgement != Kpoor && tailJudge.judgement != Poor) return result;
  auto applied = tailJudge;
  if (!charge) {
    applied = tail->Head
        ? judgeClassicLongNoteRelease(judge.rules().ruleset, acceptedLongHeadJudge(tail), tailJudge)
        : JudgeResult(None, 0);
  } else if (tailJudge.judgement == None || tailJudge.judgement == Kpoor ||
             (scratch && !isBackSpin)) {
    applied = JudgeResult(Poor, tailJudge.Diff);
  }
  const bool failedRelease = (applied.judgement == Bad || applied.judgement == Poor) &&
      !(isBackSpin && scratch && charge);
  const bool failedEarly = applied.Diff < 0 && failedRelease;
  if (failedEarly && !charge && judge.rules().ruleset == GameplayRuleset::LR2)
    applied = JudgeResult(Bad, tailJudge.Diff);
  const auto margin = scratch ? judge.rules().scratchReleaseMarginMicros
                              : judge.rules().normalReleaseMarginMicros;
  if (failedEarly && margin > 0) {
    pendingReleases[tail->Lane] = {tail, chart_timing::add(releasedTime, margin), releasedTime, applied};
    return result;
  }
  if (judge.rules().ruleset == GameplayRuleset::LR2 && charge && scratch && isBackSpin)
    suppressedBackspinPressMicros[tail->Lane] = releasedTime;
  return resolveRelease(tail, applied, releasedTime, songTimeMicros, failedRelease);
}
