#include "scene/play/BMSRenderer.h"
#include "scene/play/GamePlayStartOptions.h"
#include "scene/play/NoteTimeRange.h"
#include "scene/play/PracticeNoteFinalizer.h"
#include "scene/play/RhythmLaneInputController.h"
#include "practice/PracticeAnalytics.h"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <unordered_map>
#include <vector>

void BMSRenderer::onLanePressed(int, const JudgeResult, long long) {}
void BMSRenderer::onLaneReleased(int, long long) {}

namespace {

void require(bool condition, const char *message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}

bms_parser::TimeLine *addTimeline(bms_parser::Measure &measure,
                                  long long timingMicros) {
  auto *timeline = new bms_parser::TimeLine(8, false);
  timeline->Timing = timingMicros;
  measure.TimeLines.push_back(timeline);
  return timeline;
}

bms_parser::Note *addNote(bms_parser::Measure &measure, long long timingMicros,
                          int lane) {
  auto *timeline = addTimeline(measure, timingMicros);
  auto *note = new bms_parser::Note(1);
  timeline->SetNote(lane, note);
  return note;
}

bms_parser::LongNote *addLongNote(bms_parser::Measure &measure,
                                  long long headMicros, long long tailMicros,
                                  int lane, bms_parser::LongNoteType type) {
  auto *headTimeline = addTimeline(measure, headMicros);
  auto *tailTimeline = addTimeline(measure, tailMicros);
  auto *head = new bms_parser::LongNote(1, type);
  auto *tail = new bms_parser::LongNote(1, type);
  head->Tail = tail;
  tail->Head = head;
  headTimeline->SetNote(lane, head);
  tailTimeline->SetNote(lane, tail);
  return head;
}

Judgement pressWithJudge(Judge effectiveJudge, long long diffMicros) {
  constexpr long long noteMicros = 1'000'000;
  bms_parser::Chart chart;
  chart.Meta.Rank = 1;
  auto *measure = new bms_parser::Measure();
  auto *note = addNote(*measure, noteMicros, 1);
  chart.Measures.push_back(measure);
  std::unordered_map<int, bool> lanePressed{{1, false}};
  RhythmLaneInputController controller(&chart, nullptr, lanePressed,
                                       std::move(effectiveJudge));
  lanePressed[1] = false;
  const auto result = controller.pressLane(
      1, {.songTimeMicros = noteMicros + diffMicros,
          .laneBeamTimeMicros = noteMicros + diffMicros});
  require(result.note == note, "resolved Judge selects the expected note");
  return result.judge.judgement;
}

Judgement releaseWithJudge(Judge effectiveJudge, long long diffMicros) {
  constexpr long long headMicros = 900'000;
  constexpr long long tailMicros = 1'000'000;
  bms_parser::Chart chart;
  chart.Meta.Rank = 1;
  auto *measure = new bms_parser::Measure();
  auto *head = addLongNote(*measure, headMicros, tailMicros, 1,
                           bms_parser::LongNoteType::ChargeNote);
  chart.Measures.push_back(measure);
  head->Press(headMicros);
  std::unordered_map<int, bool> lanePressed{{1, true}};
  RhythmLaneInputController controller(&chart, nullptr, lanePressed,
                                       std::move(effectiveJudge));
  lanePressed[1] = true;
  const auto result = controller.releaseLane(
      1, {.songTimeMicros = tailMicros + diffMicros,
          .laneBeamTimeMicros = tailMicros + diffMicros});
  require(result.note == head->Tail,
          "resolved Judge selects the expected long-note tail");
  return result.judge.judgement;
}

void testControllerUsesResolvedEffectiveJudge() {
  StartOptions identityOptions;
  require(pressWithJudge(makeEffectiveJudgeAtPlayStart(identityOptions, 1),
                         20'000) == Great,
          "100/100 live input preserves rank windows");
  require(releaseWithJudge(makeEffectiveJudgeAtPlayStart(identityOptions, 1),
                           20'000) == Great,
          "100/100 live release preserves rank windows");

  StartOptions halfRate;
  halfRate.playback.percent = 50;
  require(pressWithJudge(makeEffectiveJudgeAtPlayStart(halfRate, 1), 20'000) ==
              Good,
          "50 percent playback narrows live input windows");
  require(releaseWithJudge(makeEffectiveJudgeAtPlayStart(halfRate, 1),
                           20'000) == Good,
          "50 percent playback narrows live release windows");

  StartOptions doubleRate;
  doubleRate.playback.percent = 200;
  require(pressWithJudge(makeEffectiveJudgeAtPlayStart(doubleRate, 1),
                         50'000) == Great,
          "200 percent playback widens live input windows");

  StartOptions halfJudgeScale;
  halfJudgeScale.judgeWindowScalePercent = 50;
  require(pressWithJudge(makeEffectiveJudgeAtPlayStart(halfJudgeScale, 1),
                         20'000) == Good,
          "practice judge scale affects live input");

  StartOptions compensatingScale;
  compensatingScale.playback.percent = 50;
  compensatingScale.judgeWindowScalePercent = 200;
  require(pressWithJudge(makeEffectiveJudgeAtPlayStart(compensatingScale, 1),
                         20'000) == Great,
          "50 playback and 200 judge scale compose to identity");

  StartOptions courseConstrained;
  courseConstrained.courseConstraints.judgement =
      CourseJudgementConstraint::NoGood;
  require(pressWithJudge(
              makeEffectiveJudgeAtPlayStart(courseConstrained, 1), 50'000) ==
              Bad,
          "course judgement constraint affects live input");

  bms_parser::ChartMeta replayMeta;
  replayMeta.Rank = 1;
  replayMeta.MD5 = "replay-window-md5";
  replayMeta.SHA256 = std::string(64, 'a');
  StartOptions replayOptions;
  replayOptions.replayRulesetOverride = ScoreStageProvenance{
      .chartMd5 = replayMeta.MD5,
      .chartSha256 = replayMeta.SHA256,
      .effectiveJudgeWindows = {
          {.judgement = PGreat, .earlyMicros = -123, .lateMicros = 123},
          {.judgement = Great, .earlyMicros = -456, .lateMicros = 456},
          {.judgement = Good, .earlyMicros = -789, .lateMicros = 789},
          {.judgement = Bad, .earlyMicros = -1'000, .lateMicros = 1'000},
          {.judgement = Kpoor,
           .earlyMicros = -1'200,
           .lateMicros = 1'200},
      },
  };
  const Judge replayJudge =
      makeEffectiveJudgeAtPlayStart(replayOptions, replayMeta);
  require(pressWithJudge(replayJudge, 123) == PGreat,
          "replay exact window includes its boundary");
  require(pressWithJudge(replayJudge, 124) == Great,
          "replay exact windows replace rank windows for live input");
  require(releaseWithJudge(replayJudge, 124) == Great,
          "replay exact windows apply to live release judgement");
}

void testActualInputAndJudgeRange() {
  constexpr long long startMicros = 500'000;
  constexpr long long endMicros = 1'000'000;
  bms_parser::Chart chart;
  auto *measure = new bms_parser::Measure();
  auto *lastValid = addNote(*measure, endMicros - 1, 1);
  auto *atEnd = addNote(*measure, endMicros, 2);
  chart.Measures.push_back(measure);

  std::unordered_map<int, bool> lanePressed{{1, false}, {2, false}};
  RhythmLaneInputController controller(
      &chart, nullptr, lanePressed, Judge(chart.Meta.Rank), 0,
      NoteTimeRange{.startMicros = startMicros, .endMicros = endMicros});
  lanePressed[1] = false;
  lanePressed[2] = false;

  const auto earlyBoundaryAttempt = controller.pressLane(
      2, {.songTimeMicros = endMicros - 100'000,
          .laneBeamTimeMicros = 1,
          .notePriorityMode = AppSettings::NotePriorityMode::Lowest});
  require(earlyBoundaryAttempt.note == nullptr && !atEnd->IsPlayed,
          "an early input cannot select the note exactly at end");

  lanePressed[2] = false;
  const auto lastValidHit = controller.pressLane(
      1, {.songTimeMicros = endMicros - 1, .laneBeamTimeMicros = 2});
  require(lastValidHit.note == lastValid && lastValid->IsPlayed,
          "the note immediately before end remains hittable");

  const std::vector<std::pair<long long, long long>> offsetClocks = {
      {900'000, 100'000},
      {1'100'000, -100'000},
  };
  for (const auto [rawSongTimeMicros, audioOffsetMicros] : offsetClocks) {
    lanePressed[1] = false;
    const auto eventBeforeUpdate = controller.pressLane(
        1, {.songTimeMicros = rawSongTimeMicros + audioOffsetMicros,
            .laneBeamTimeMicros = 3,
            .inputDelay = 0.2});
    require(eventBeforeUpdate.note == nullptr &&
                !eventBeforeUpdate.hasReplayEvent && !lanePressed[1],
            "offset-adjusted boundary input cannot mutate before update");
  }

  lanePressed[1] = true;
  const auto releaseBeforeUpdate = controller.releaseLane(
      1, {.songTimeMicros = endMicros,
          .laneBeamTimeMicros = 4,
          .inputDelay = 0.2});
  require(releaseBeforeUpdate.note == nullptr &&
              !releaseBeforeUpdate.hasReplayEvent && lanePressed[1],
          "boundary release is blocked before lane mutation");

  atEnd->Reset();
  std::unordered_map<int, bool> unrestrictedPressed{{2, false}};
  RhythmLaneInputController unrestricted(
      &chart, nullptr, unrestrictedPressed, Judge(chart.Meta.Rank));
  unrestrictedPressed[2] = false;
  const auto ordinaryHit = unrestricted.pressLane(
      2, {.songTimeMicros = endMicros, .laneBeamTimeMicros = 5});
  require(ordinaryHit.note == atEnd && atEnd->IsPlayed,
          "ordinary gameplay remains unrestricted");
}

void testOrdinaryIndexesAreDeferredUntilManualInput() {
  struct ObservedNote final : bms_parser::Note {
    ObservedNote() : Note(1) {}
    int queries = 0;
    bool IsLandmineNote() override { ++queries; return false; }
  };
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 1;
  auto *measure = new bms_parser::Measure();
  auto *note = new ObservedNote();
  addTimeline(*measure, 1000000)->SetNote(1, note);
  chart.Measures.push_back(measure);
  std::unordered_map<int, bool> pressed;
  RhythmLaneInputController controller(&chart, nullptr, pressed, Judge(1));
  require(pressed.contains(1) && !pressed.at(1) && note->queries == 0,
          "realtime setup initializes lanes without walking ordinary notes");
  const auto preparation = controller.pressLaneForPreparation(1, 1, {});
  require(preparation.keySoundNote == note && note->queries > 0,
          "the first preparation press already has its fallback keysound");
  controller.resetLaneStates();
  const auto hit = controller.pressLane(1, {.songTimeMicros = 1000000});
  require(hit.note == note && hit.judge.judgement == PGreat,
          "practice restart retains first-press judgement and identity");
}

void testHeldPairSurvivesDisplacedSlots() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  auto *measure = new bms_parser::Measure();
  auto *head = addLongNote(*measure, 1000000, 2000000, 1,
                           bms_parser::LongNoteType::ChargeNote);
  chart.Measures.push_back(measure);
  std::unordered_map<int, bool> pressed;
  RhythmLaneInputController controller(&chart, nullptr, pressed, Judge(1));
  require(controller.pressLane(1, {.songTimeMicros = 1000000}).note == head,
          "the lane owns the accepted head");
  for (auto *note : {head, head->Tail}) {
    note->Timeline->Notes[1] = nullptr;
    chart.DetachedNotes.emplace_back(note);
  }
  const auto result = controller.releaseLane(1, {.songTimeMicros = 2000000});
  require(result.note == head->Tail && result.judge.judgement == PGreat &&
              result.replayEvent.note == head->Tail && !head->IsHolding,
          "release resolves the accepted pair even after slot displacement");
  pressed[1] = true;
  require(!controller.releaseLane(1, {.songTimeMicros = 2000001}).hasJudge,
          "a displaced tail is judged once");
}

void testManualKeysoundFallbackRespectsPracticeRangeAndDeadHeads() {
  constexpr long long startMicros = 1'000'000;
  constexpr long long endMicros = 2'000'000;
  bms_parser::Chart chart;
  auto *measure = new bms_parser::Measure();
  auto *before = addNote(*measure, 500'000, 1);
  before->Wav = 5;
  auto *inside = addLongNote(*measure, 1'500'000, 1'700'000, 1,
                             bms_parser::LongNoteType::ChargeNote);
  inside->Wav = 15;
  inside->Tail->Wav = 17;
  auto *atEnd = addNote(*measure, endMicros, 1);
  atEnd->Wav = 20;
  auto *mineTimeline = addTimeline(*measure, 1'800'000);
  mineTimeline->SetLandmineNote(1, new bms_parser::LandmineNote(5.0F));
  chart.Measures.push_back(measure);

  inside->IsPlayed = true;
  inside->IsDead = true;
  inside->Tail->IsPlayed = true;
  inside->Tail->IsDead = true;
  std::unordered_map<int, bool> lanePressed;
  RhythmLaneInputController controller(
      &chart, nullptr, lanePressed, Judge(chart.Meta.Rank), 0,
      NoteTimeRange{.startMicros = startMicros, .endMicros = endMicros});
  const auto result = controller.pressLane(
      1, {.songTimeMicros = endMicros - 1,
          .laneBeamTimeMicros = endMicros - 1});

  require(result.note == nullptr && result.keySoundNote == inside &&
              result.keySoundNote != before &&
              result.keySoundNote != inside->Tail &&
              result.keySoundNote != atEnd,
          "practice fallback includes the dead head but excludes outside, "
          "tail, and mine identities");
}

void testExactPendingNoteFinalization() {
  constexpr long long startMicros = 500'000;
  constexpr long long endMicros = 1'000'000;
  const NoteTimeRange range{.startMicros = startMicros,
                            .endMicros = endMicros};
  bms_parser::Chart chart;
  auto *measure = new bms_parser::Measure();
  auto *lastValid = addNote(*measure, endMicros - 1, 1);
  auto *atEnd = addNote(*measure, endMicros, 2);
  auto *afterEnd = addNote(*measure, endMicros + 1, 3);
  auto *chargeHead =
      addLongNote(*measure, endMicros - 20, endMicros - 10, 4,
                  bms_parser::LongNoteType::ChargeNote);
  auto *hellChargeHead =
      addLongNote(*measure, endMicros - 25, endMicros - 15, 7,
                  bms_parser::LongNoteType::HellChargeNote);
  auto *classicHead =
      addLongNote(*measure, endMicros - 30, endMicros + 10, 5,
                  bms_parser::LongNoteType::LongNote);
  auto *fullClassicHead =
      addLongNote(*measure, endMicros - 50, endMicros - 40, 0,
                  bms_parser::LongNoteType::LongNote);
  auto *heldClassicHead =
      addLongNote(*measure, endMicros - 40, endMicros + 20, 6,
                  bms_parser::LongNoteType::LongNote);
  heldClassicHead->Press(endMicros - 40);
  auto *outsideStartHead =
      addLongNote(*measure, startMicros - 10, startMicros + 10, 1,
                  bms_parser::LongNoteType::LongNote);
  outsideStartHead->IsPlayed = true;
  outsideStartHead->IsDead = true;
  outsideStartHead->Tail->IsPlayed = true;
  outsideStartHead->Tail->IsDead = true;
  auto *mineTimeline = addTimeline(*measure, endMicros - 2);
  auto *mine = new bms_parser::LandmineNote(5.0f);
  mineTimeline->SetLandmineNote(7, mine);
  chart.Measures.push_back(measure);

  const auto misses = finalizePendingPracticeNotes(
      chart, range, endMicros - 1, 0);
  require(misses.size() == 7,
          "normal, charge/HCN identities, and unpressed classic heads finalize");
  require(lastValid->IsPlayed && lastValid->IsDead,
          "end-1 pending note becomes a miss");
  require(chargeHead->IsPlayed && chargeHead->IsDead &&
              chargeHead->Tail->IsPlayed && chargeHead->Tail->IsDead,
          "in-range charge identities each finalize as misses");
  require(hellChargeHead->IsPlayed && hellChargeHead->IsDead &&
              hellChargeHead->Tail->IsPlayed && hellChargeHead->Tail->IsDead,
          "in-range Hell Charge identities each finalize as misses");
  require(classicHead->IsPlayed && classicHead->IsDead &&
              !classicHead->Tail->IsPlayed,
          "unpressed crossing classic head finalizes as a miss");
  require(fullClassicHead->IsPlayed && fullClassicHead->IsDead &&
              fullClassicHead->Tail->IsPlayed,
          "fully in-range classic long note retains one miss");
  require(heldClassicHead->IsPlayed && !heldClassicHead->IsDead &&
              !heldClassicHead->Tail->IsPlayed &&
              !heldClassicHead->IsHolding &&
              !heldClassicHead->Tail->IsHolding,
          "pressed crossing classic keeps its head judgement without holding");
  require(outsideStartHead->IsPlayed && outsideStartHead->IsDead &&
              outsideStartHead->Tail->IsPlayed &&
              outsideStartHead->Tail->IsDead,
          "long note starting outside remains skipped");
  require(!atEnd->IsPlayed && !afterEnd->IsPlayed && !mine->IsPlayed &&
              !mine->IsDead,
          "at/after notes and mines are never finalized as misses");

  const auto duplicate = finalizePendingPracticeNotes(
      chart, range, endMicros - 1, 0);
  require(duplicate.empty(), "practice finalization is idempotent");
}

void testPressedCrossingClassicReplayAnalyticsStream() {
  constexpr long long startMicros = 500'000;
  constexpr long long endMicros = 1'000'000;
  const NoteTimeRange range{.startMicros = startMicros,
                            .endMicros = endMicros};
  bms_parser::Chart chart;
  chart.Meta.Rank = 1;
  chart.Meta.TotalLength = endMicros + 100'000;
  auto *measure = new bms_parser::Measure();
  auto *head = addLongNote(*measure, endMicros - 100'000,
                           endMicros + 50'000, 1,
                           bms_parser::LongNoteType::LongNote);
  chart.Measures.push_back(measure);

  std::unordered_map<int, bool> lanePressed{{1, false}};
  RhythmLaneInputController controller(&chart, nullptr, lanePressed,
                                       Judge(chart.Meta.Rank), 0, range);
  lanePressed[1] = false;
  const auto press = controller.pressLane(
      1, {.songTimeMicros = endMicros - 100'000,
          .laneBeamTimeMicros = endMicros - 100'000});
  require(press.note == head && press.hasReplayEvent &&
              press.replayEvent.action == ReplayEventAction::Press &&
              press.replayEvent.judge.judgement == PGreat,
          "crossing classic records its in-range head Press judgement");
  const auto outsideRelease = controller.releaseLane(
      1, {.songTimeMicros = head->Tail->Timeline->Timing,
          .laneBeamTimeMicros = head->Tail->Timeline->Timing});
  require(outsideRelease.note == nullptr &&
              !outsideRelease.hasReplayEvent && !head->Tail->IsPlayed &&
              lanePressed[1],
          "crossing classic tail is unavailable outside practice range");

  ReplayData replay;
  replay.events.push_back({
      .action = press.replayEvent.action,
      .lane = press.replayEvent.lane,
      .noteTimeMicros = head->Timeline->Timing,
      .songTimeMicros = press.replayEvent.songTimeMicros,
      .judgeTimeMicros = press.replayEvent.judgeTimeMicros,
      .judgement = press.replayEvent.judge.judgement,
      .diffMicros = press.replayEvent.judge.Diff,
  });
  for (auto *missed : finalizePendingPracticeNotes(
           chart, range, endMicros - 1, 0)) {
    replay.events.push_back({
        .action = ReplayEventAction::Miss,
        .lane = missed->Lane,
        .noteTimeMicros = missed->Timeline->Timing,
        .songTimeMicros = endMicros - 1,
        .judgeTimeMicros = endMicros - 1,
        .judgement = Poor,
        .diffMicros = endMicros - 1 - missed->Timeline->Timing,
    });
  }

  const auto missCount =
      std::ranges::count_if(replay.events, [](const auto &event) {
        return event.action == ReplayEventAction::Miss;
      });
  require(replay.events.size() == 1 && missCount == 0,
          "pressed crossing classic stream retains Press and emits zero Miss");
  const practice::Analysis analysis = practice::analyze(chart, replay);
  require(analysis.overall.samples == 1 && analysis.overall.misses == 0,
          "analytics consumes one Press sample and zero crossing misses");
  require(!head->IsHolding && !head->Tail->IsHolding,
          "crossing classic finalization clears held state");
  head->Reset();
  head->Tail->Reset();
  require(!head->IsHolding && !head->Tail->IsHolding,
          "crossing classic held state stays clear across reset");
}

void testReferenceLongNoteReleaseSemantics() {
  const auto release = [](GameplayRuleset ruleset, int rank,
                          bms_parser::LongNoteType type, int lane,
                          long long headDiff, long long tailDiff,
                          Judgement expected, bool holding) {
    bms_parser::Chart chart;
    chart.Meta.KeyMode = 7;
    auto *measure = new bms_parser::Measure();
    auto *head = addLongNote(*measure, 1000000, 2000000, lane, type);
    chart.Measures.push_back(measure);
    std::unordered_map<int, bool> pressed;
    const auto judge = gameplay::CompiledGameplayJudge::from(
        gameplay::compileGameplayJudgeRules(ruleset, rank));
    RhythmLaneInputController controller(&chart, nullptr, pressed, judge);
    controller.pressLane(lane, {.songTimeMicros = 1000000 + headDiff});
    const auto result = controller.releaseLane(lane, {.songTimeMicros = 2000000 + tailDiff});
    require(result.judge.judgement == expected,
            "release uses rank-specific tail windows and worse head/tail judgement");
    require(head->Tail->IsHolding == holding,
            "scratch release within the tail window retains holding state");
    if (expected != None && type == bms_parser::LongNoteType::LongNote) {
      require(result.judge.Diff == (std::llabs(headDiff) > std::llabs(tailDiff) ? headDiff : tailDiff),
              "classic LN timing independently preserves the larger absolute error");
    }
  };
  release(GameplayRuleset::LR2, 0, bms_parser::LongNoteType::LongNote,
          1, 0, -60000, Bad, false);
  release(GameplayRuleset::Beatoraja, 3, bms_parser::LongNoteType::LongNote,
          1, 40000, -100000, Great, false);
  release(GameplayRuleset::Beatoraja, 3, bms_parser::LongNoteType::LongNote,
          1, 40000, -40000, Great, false);
  release(GameplayRuleset::LR2, 2, bms_parser::LongNoteType::ChargeNote,
          1, 0, -250000, Poor, false);
  release(GameplayRuleset::LR2, 2, bms_parser::LongNoteType::ChargeNote,
          7, 0, -50000, None, true);
}

void testRepeatedEmptyPoorAndPmsBadPersistence() {
  for (int keys : {7, 9}) {
    bms_parser::Chart chart;
    chart.Meta.KeyMode = keys;
    auto *measure = new bms_parser::Measure();
    auto *note = addNote(*measure, 1000000, 1);
    chart.Measures.push_back(measure);
    std::unordered_map<int, bool> pressed;
    const auto judge = gameplay::CompiledGameplayJudge::from(
        gameplay::compileGameplayJudgeRules(GameplayRuleset::Beatoraja, 2,
            100, 100, CourseJudgementConstraint::None,
            gameplay::CandidateSelectionMode::Lowest, keys));
    RhythmLaneInputController controller(&chart, nullptr, pressed, judge);
    if (keys == 7) {
      require(controller.pressLane(1, {.songTimeMicros = 1000000}).judge.judgement == PGreat,
              "initial keypress judges normally");
      controller.releaseLane(1, {.songTimeMicros = 1001000});
      require(controller.pressLane(1, {.songTimeMicros = 1002000}).judge.judgement == Kpoor,
              "a repeated keypress on a consumed note is empty POOR");
    } else {
      require(controller.pressLane(1, {.songTimeMicros = 850000}).judge.judgement == Bad && !note->IsPlayed,
              "PMS BAD leaves the note available for a later good hit");
      controller.releaseLane(1, {.songTimeMicros = 851000});
      require(!controller.pressLane(1, {.songTimeMicros = 852000}).hasJudge,
              "PMS suppresses repeated misses on the same note");
      controller.releaseLane(1, {.songTimeMicros = 853000});
      require(controller.pressLane(1, {.songTimeMicros = 1000000}).judge.judgement == PGreat,
              "PMS permits recovery after a nonvanishing BAD");
    }
  }
}

} // namespace

int main() {
  testRepeatedEmptyPoorAndPmsBadPersistence();
  testReferenceLongNoteReleaseSemantics();
  testControllerUsesResolvedEffectiveJudge();
  testActualInputAndJudgeRange();
  testOrdinaryIndexesAreDeferredUntilManualInput();
  testHeldPairSurvivesDisplacedSlots();
  testManualKeysoundFallbackRespectsPracticeRangeAndDeadHeads();
  testExactPendingNoteFinalization();
  testPressedCrossingClassicReplayAnalyticsStream();
  return 0;
}
