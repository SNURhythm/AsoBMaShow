#include "scene/play/BMSRenderer.h"
#include "scene/play/BuiltInPlayfieldPresentation.h"
#include "scene/play/CompiledGameplayJudge.h"
#include "scene/play/GameplayDefinition.h"
#include "scene/play/GameplayCandidateRules.h"
#include "scene/play/GameplayJudgeRules.h"
#include "scene/play/GameplayNoteJudgeRole.h"
#include "scene/play/GameplaySimulation.h"
#include "scene/play/Judge.h"
#include "scene/play/QuickRetry.h"
#include "scene/play/ManualKeysoundSelection.h"
#include "scene/play/PlayfieldPresentationEvents.h"
#include "scene/play/PlayfieldPresentation.h"
#include "scene/play/PlayfieldProjection.h"
#include "scene/play/RealtimeGameplayAuthorityPolicy.h"
#include "scene/play/RhythmLaneInputController.h"

#include "bms_parser.hpp"
#include "BmsonReleaseFixture.h"
#include "audio/AudioMix.h"

#include <algorithm>
#include <array>
#include <concepts>
#include <cstdlib>
#include <iostream>
#include <unordered_map>
#include <atomic>
#include <memory>

namespace {
static_assert(std::derived_from<BMSRenderer, BuiltInPlayfieldPresentation>);
static_assert(requires(BMSRenderer &renderer,
                       const PlayfieldPresentationConfig &configuration,
                       const PlayfieldVisualState &state,
                       const PlayfieldProjectionResult &projection,
                       RenderContext &context) {
  { renderer.configure(configuration) } -> std::same_as<void>;
  { renderer.prepareFrame(state, projection) } ->
      std::same_as<PresentationFrameOutcome>;
  { renderer.render(context) } -> std::same_as<PresentationFrameResult>;
  { renderer.reset() } -> std::same_as<void>;
  { renderer.refreshGeometry() } -> std::same_as<void>;
  { renderer.activeMode() } noexcept -> std::same_as<PresentationMode>;
  { renderer.lastFailure() } ->
      std::same_as<std::optional<PresentationFailure>>;
  { renderer.projectionTraversal() } ->
      std::same_as<BuiltInRendererTraversal>;
  { renderer.onJudge(JudgeResult(PGreat, 0), 1, 2,
                     PlayfieldJudgeEventClock{}, true) } ->
      std::same_as<void>;
});
static_assert(requires(BuiltInPlayfieldPresentationCreateInfo creation) {
  { createBuiltInPlayfieldPresentation(std::move(creation)) } ->
      std::same_as<std::unique_ptr<BuiltInPlayfieldPresentation>>;
});

void require(bool condition, const char *message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}

struct RecordingPresentationEvents final : IPlayfieldPresentationEvents {
  int pressCount = 0;
  int releaseCount = 0;
  int judgeCount = 0;
  int lastLane = -1;
  long long lastEventMicros = 0;

  void onLanePressed(int lane, JudgeResult, long long eventMicros) override {
    ++pressCount;
    lastLane = lane;
    lastEventMicros = eventMicros;
  }

  void onLaneReleased(int lane, long long eventMicros) override {
    ++releaseCount;
    lastLane = lane;
    lastEventMicros = eventMicros;
  }

  void onJudge(JudgeResult, int, int, PlayfieldJudgeEventClock,
               bool) override {
    ++judgeCount;
  }
};

bool sameAttemptSnapshot(const gameplay::GameplayAttemptSnapshot &left,
                         const gameplay::GameplayAttemptSnapshot &right) {
  return left.judgeCounts == right.judgeCounts &&
         left.combo == right.combo && left.maxCombo == right.maxCombo &&
         left.comboBreak == right.comboBreak &&
         left.stageCombo == right.stageCombo &&
         left.stagePassedNotes == right.stagePassedNotes &&
         left.score == right.score &&
         left.gauge == right.gauge && left.gaugeType == right.gaugeType &&
         left.clearTypeRank == right.clearTypeRank;
}

void requireSameScoreState(const GameplayScoreState &left,
                           const GameplayScoreState &right) {
  require(left.isPlaying == right.isPlaying &&
              left.isEnding == right.isEnding &&
              left.passedMeasureCount == right.passedMeasureCount &&
              left.passedTimelineCount == right.passedTimelineCount,
          "score lifecycle state matches standalone commits");
  require(left.judgeCount == right.judgeCount &&
              left.judgementFastSlowCount == right.judgementFastSlowCount &&
              left.combo == right.combo && left.maxCombo == right.maxCombo &&
              left.comboBreak == right.comboBreak &&
              left.getScore() == right.getScore(),
          "judge, score, and combo state matches standalone commits");
  require(left.gaugeHistory == right.gaugeHistory &&
              left.gaugeHistories == right.gaugeHistories &&
              left.currentGauge == right.currentGauge &&
              left.gaugeType == right.gaugeType &&
              left.selectedGaugeType == right.selectedGaugeType &&
              left.gaugeAutoShiftLowerBound ==
                  right.gaugeAutoShiftLowerBound &&
              left.gaugeProfile == right.gaugeProfile &&
              left.gaugeAutoShift == right.gaugeAutoShift &&
              left.assistClearMark == right.assistClearMark &&
              left.lightAssistClearMark == right.lightAssistClearMark &&
              left.gaugeValues == right.gaugeValues &&
              left.gaugeSurvivalFailed == right.gaugeSurvivalFailed &&
              left.getClearTypeRank() == right.getClearTypeRank() &&
              left.gaugeHistoryOverflowed() ==
                  right.gaugeHistoryOverflowed(),
          "gauge and clear state matches standalone commits");
  require(left.fastCount == right.fastCount &&
              left.slowCount == right.slowCount,
          "fast and slow totals match standalone commits");
}

bms_parser::TimeLine *addTimeline(bms_parser::Measure &measure,
                                  long long timingMicros) {
  auto *timeline = new bms_parser::TimeLine(8, false);
  timeline->Timing = timingMicros;
  measure.TimeLines.push_back(timeline);
  return timeline;
}

bms_parser::LongNote *addLongNote(bms_parser::Measure &measure,
                                  long long headMicros,
                                  long long tailMicros, int lane,
                                  bms_parser::LongNoteType type) {
  auto *headTimeline = addTimeline(measure, headMicros);
  auto *tailTimeline = addTimeline(measure, tailMicros);
  auto *head = new bms_parser::LongNote(7, type);
  auto *tail = new bms_parser::LongNote(7, type);
  head->Tail = tail;
  tail->Head = head;
  headTimeline->SetNote(lane, head);
  tailTimeline->SetNote(lane, tail);
  return head;
}

gameplay::GameplayDefinition makeGraphRingDefinition() {
  bms_parser::Chart chart;
  chart.Meta.TotalNotes = 105;
  chart.Meta.KeyMode = 7;
  auto *measure = new bms_parser::Measure();
  for (int index = 0; index < 105; ++index) {
    addTimeline(*measure, static_cast<long long>(index + 1) * 1'000'000)
        ->SetNote(1, new bms_parser::Note(index + 1));
  }
  chart.Measures.push_back(measure);
  return gameplay::buildGameplayDefinition(chart, 0);
}

void testGameplayGraphAuthorityUsesPinnedBucketsRingAndReplayOrder() {
  const auto definition = makeGraphRingDefinition();
  const auto judge = gameplay::CompiledGameplayJudge::from(Judge(3));
  gameplay::GameplaySimulation simulation(
      definition, {.judge = judge,
                   .attempt = {.gaugeHistoryCapacity = 256}});

  for (int index = 0; index < 105; ++index) {
    const auto noteTime = static_cast<long long>(index + 1) * 1'000'000;
    const auto inputTime = noteTime + static_cast<long long>(index + 1) * 1'000;
    (void)simulation.advanceTo(inputTime, inputTime);
    const auto pressed = simulation.pressLane(
        1, {.songTimeMicros = inputTime,
            .laneBeamTimeMicros = inputTime});
    require(pressed.hasJudge,
            "graph ring fixture accepts every authored note judgement");
    (void)simulation.releaseLane(
        1, {.songTimeMicros = inputTime + 100,
            .laneBeamTimeMicros = inputTime + 100});
  }

  const auto &graph = simulation.skinGameplayGraphState();
  require(graph.judgementDistribution.size() == 106 &&
              graph.judgementDistribution[1][1] == 1 &&
              graph.judgementDistribution[21][2] == 1 &&
              graph.judgementDistribution[61][3] == 1 &&
              graph.earlyLateDistribution[1][1] == 1 &&
              graph.earlyLateDistribution[21][6] == 1 &&
              graph.earlyLateDistribution[61][7] == 1,
          "accepted notes move through the exact six and ten source buckets");
  require(graph.recentJudgeTimingIndex == 5 &&
              graph.recentJudgeTimingsMillis[0] == -100 &&
              graph.recentJudgeTimingsMillis[1] == -101 &&
              graph.recentJudgeTimingsMillis[5] == -105 &&
              graph.recentJudgeTimingsMillis[6] == -6 &&
              graph.recentJudgeTimingsMillis[99] == -99,
          "105 accepted judgements retain the latest 100 in source index order");
  require(graph.judgeWindows[0] ==
                  SkinJudgeWindow{.judgement = PGreat,
                                  .minimumTimingMillis = -20,
                                  .maximumTimingMillis = 20} &&
              graph.judgeWindows[3] ==
                  SkinJudgeWindow{.judgement = Bad,
                                  .minimumTimingMillis = -280,
                                  .maximumTimingMillis = 220} &&
              std::ranges::all_of(
                  graph.gaugeHistories,
                  [](const auto &history) { return history.size() == 211; }) &&
              graph.gaugeSupported &&
              graph.gaugeMaximum == 100.0F,
          "graph authority retains exact judge endpoints and gauge metadata");

  SkinGameplayGraphAccumulator replayGraph(
      makeSkinGameplayGraphNotes(definition), 106, graph.judgeWindows, 256);
  GameplayScoreState replayGauge(
      {.gaugeRules = simulation.scoreState().gaugeRules(), .keyMode = 7});
  (void)replayGraph.updateGaugeState(
      replayGauge.gaugeValues, replayGauge.gaugeType,
      replayGauge.gaugeRules());
  for (const auto &event : simulation.replayEvents()) {
    if (event.judgement == None) {
      continue;
    }
    (void)replayGraph.advanceGaugeHistoryTo(event.songTimeMicros);
    replayGraph.applyJudge(event.noteId,
                           JudgeResult(event.judgement, event.diffMicros));
    replayGauge.applyGaugeJudgement(event.judgement);
    replayGauge.gaugeType = event.gaugeType;
    replayGauge.currentGauge = event.gauge;
    replayGauge.gaugeValues[static_cast<std::size_t>(
        gaugeTypeIndex(event.gaugeType))] = event.gauge;
    (void)replayGraph.updateGaugeState(
        replayGauge.gaugeValues, event.gaugeType,
        simulation.scoreState().gaugeRules());
  }
  require(replayGraph.state() == graph,
          "live and replay-driven graph producers publish identical snapshots");

  gameplay::GameplaySimulation reset(
      definition, {.judge = judge,
                   .attempt = {.gaugeHistoryCapacity = 256}});
  const auto &initial = reset.skinGameplayGraphState();
  require(initial.recentJudgeTimingIndex == 0 &&
              std::ranges::all_of(
                  initial.recentJudgeTimingsMillis,
                  [](std::int64_t value) {
                    return value == kSkinEmptyJudgeTimingMillis;
                  }) &&
              initial.judgementDistribution[1][0] == 1 &&
              std::ranges::all_of(
                  initial.gaugeHistories,
                  [](const auto &history) {
                    return history.size() == 1;
                  }),
          "a new gameplay attempt resets graph histories and unjudged buckets");
}

void testGameplayGraphGaugeHistorySamplesEveryTypeEveryHalfSecond() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 1;
  auto *measure = new bms_parser::Measure();
  addTimeline(*measure, 10'000'000)
      ->SetNote(1, new bms_parser::Note(1));
  chart.Measures.push_back(measure);

  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(
      definition,
      {.judge = gameplay::CompiledGameplayJudge::from(Judge(3)),
       .attempt = {.gaugeAutoShift = GaugeAutoShiftMode::BestClear,
                   .gaugeHistoryCapacity = 3}});

  const auto &initial = simulation.skinGameplayGraphState();
  const auto normalIndex =
      static_cast<std::size_t>(gaugeTypeIndex(GaugeType::Normal));
  const auto hardIndex =
      static_cast<std::size_t>(gaugeTypeIndex(GaugeType::Hard));
  require(initial.gaugeHistories[normalIndex] == std::vector<float>{20.0F} &&
              initial.gaugeHistories[hardIndex] ==
                  std::vector<float>{100.0F},
          "gauge graph starts every gauge type with its time-zero sample");

  (void)simulation.advanceTo(1'100'000, 1'100'000);
  const auto &sampled = simulation.skinGameplayGraphState();
  require(sampled.gaugeHistories[normalIndex] ==
                  std::vector<float>({20.0F, 20.0F, 20.0F}) &&
              sampled.gaugeHistories[hardIndex] ==
                  std::vector<float>({100.0F, 100.0F, 100.0F}),
          "flat gauge intervals remain sampled for every type at 500 ms");

  SkinGameplayGraphState graphState{
      .dynamic = std::make_shared<SkinGameplayDynamicGraphState>(sampled)};
  const auto view = skinGameplayGraphStateView(graphState);
  const auto activeIndex = static_cast<std::size_t>(
      gaugeTypeIndex(sampled.gaugeType));
  require(view.gaugeHistory.data() ==
              graphState.dynamic->gaugeHistories[activeIndex].data(),
          "the renderer view selects the active type's complete history "
          "without copying it");

  (void)simulation.advanceTo(2'100'000, 2'100'000);
  require(std::ranges::all_of(
              simulation.skinGameplayGraphState().gaugeHistories,
              [](const auto &history) { return history.empty(); }) &&
              simulation.skinGameplayGraphState().gaugeHistoryOmitted &&
              !simulation.scoreState().gaugeHistoryOverflowed(),
          "exhausted sampled graph is omitted without a partial axis or event overflow");
}

struct KeysoundEntry {
  std::int64_t timingMicros = 0;
  int identity = 0;
};

void testManualKeysoundSelectionUsesFutureThenLastWithMainTies() {
  const std::array main{
      KeysoundEntry{.timingMicros = 100, .identity = 1},
      KeysoundEntry{.timingMicros = 300, .identity = 3},
  };
  const std::array compensation{
      KeysoundEntry{.timingMicros = 200, .identity = 2},
      KeysoundEntry{.timingMicros = 300, .identity = 4},
  };
  const auto timing = [](const KeysoundEntry &entry) {
    return entry.timingMicros;
  };

  const auto between = gameplay::selectManualKeysound(
      std::span<const KeysoundEntry>(main),
      std::span<const KeysoundEntry>(compensation), 150, 0, 1'000, timing);
  require(between.lane == gameplay::ManualKeysoundLane::Compensation &&
              between.index == 0,
          "the earliest future candidate wins across candidate lanes");

  const auto equalTime = gameplay::selectManualKeysound(
      std::span<const KeysoundEntry>(main),
      std::span<const KeysoundEntry>(compensation), 250, 0, 1'000, timing);
  require(equalTime.lane == gameplay::ManualKeysoundLane::Main &&
              equalTime.index == 1,
          "the main lane wins an equal-time future candidate");

  const auto afterAll = gameplay::selectManualKeysound(
      std::span<const KeysoundEntry>(main),
      std::span<const KeysoundEntry>(compensation), 400, 0, 1'000, timing);
  require(afterAll.lane == gameplay::ManualKeysoundLane::Main &&
              afterAll.index == 1,
          "the latest past candidate wins and keeps main-lane ties");

  const auto rangeFiltered = gameplay::selectManualKeysound(
      std::span<const KeysoundEntry>(main),
      std::span<const KeysoundEntry>(compensation), 0, 150, 250, timing);
  require(rangeFiltered.lane ==
                  gameplay::ManualKeysoundLane::Compensation &&
              rangeFiltered.index == 0,
          "half-open range filtering happens before future selection");

  const auto emptyRange = gameplay::selectManualKeysound(
      std::span<const KeysoundEntry>(main),
      std::span<const KeysoundEntry>(compensation), 0, 250, 250, timing);
  require(!emptyRange, "an empty half-open range has no keysound source");
}

void testDefinitionKeysoundIndexExcludesTailsAndLandmines() {
  bms_parser::Chart chart;
  auto *measure = new bms_parser::Measure();
  auto *head = addLongNote(*measure, 1'000'000, 2'000'000, 1,
                           bms_parser::LongNoteType::ChargeNote);
  auto *mineTimeline = addTimeline(*measure, 2'500'000);
  mineTimeline->SetLandmineNote(1, new bms_parser::LandmineNote(5.0F));
  auto *normalTimeline = addTimeline(*measure, 3'000'000);
  auto *normal = new bms_parser::Note(9);
  normalTimeline->SetNote(1, normal);
  chart.Measures.push_back(measure);

  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  const auto keysounds = definition.laneKeysoundNotes(1);
  require(keysounds.size() == 2 &&
              definition.note(keysounds[0]).kind ==
                  gameplay::NoteKind::LongHead &&
              definition.note(keysounds[1]).kind ==
                  gameplay::NoteKind::Normal &&
              definition.note(keysounds[0]).timingMicros ==
                  head->Timeline->Timing &&
              definition.note(keysounds[1]).timingMicros ==
                  normal->Timeline->Timing,
          "keysound index includes pressable notes and excludes tails and "
          "landmines");
}

void testCompiledJudgePreservesResolvedWindows() {
  Judge judge(1);
  judge.applyWindowScale(50, 200);
  const auto compiled = gameplay::CompiledGameplayJudge::from(judge);

  require(compiled.judgeAt(1'000'000, 1'010'000).judgement == PGreat,
          "compiled judge preserves the resolved PGreat window");
  require(compiled.judgeAt(1'000'000, 1'030'000).judgement == Great,
          "compiled judge preserves the resolved Great window");
  require(compiled.window(Bad)->lateMicros == 140'000,
          "compiled judge exposes the Bad late edge");
  require(compiled.latestHittableNoteTiming(1'000'000) == 1'500'000,
          "future cutoff uses the earliest hittable edge");
}

void testReferenceEarlyCandidateCutoffIsExclusive() {
  // Both reference JudgeManagers stop before judging dmtime >= mjudgeend.
  // Their individual window tables are inclusive, but this outer scan is not.
  for (const auto ruleset : {GameplayRuleset::LR2, GameplayRuleset::Beatoraja}) {
    const long long leadMicros = ruleset == GameplayRuleset::LR2 ? 1'000'000 : 500'000;
    for (int rank = 0; rank <= 4; ++rank) {
      for (int lane : {1, 7}) {
        const auto judge = gameplay::CompiledGameplayJudge::from(
            gameplay::compileGameplayJudgeRules(ruleset, rank));
        const auto role = lane == 7 ? gameplay::NoteJudgeRole::Scratch
                                    : gameplay::NoteJudgeRole::Normal;
        constexpr long long noteTime = 2'000'000;
        const long long boundary = noteTime - leadMicros;
        require(judge.judgeAt(role, noteTime, boundary).judgement == Kpoor,
                "raw timing tables include the earliest empty-POOR edge");
        for (long long offset : {-1LL, 0LL, 1LL}) {
          bms_parser::Chart chart;
          chart.Meta.KeyMode = 7;
          auto *measure = new bms_parser::Measure();
          addTimeline(*measure, noteTime)->SetNote(lane, new bms_parser::Note(1));
          chart.Measures.push_back(measure);
          const auto definition = gameplay::buildGameplayDefinition(chart, 0);
          gameplay::GameplaySimulation simulation(definition, {.judge = judge});
          const auto actual = simulation.pressLane(
              lane, {.songTimeMicros = boundary + offset});
          const auto expected = offset > 0 ? Kpoor : None;
          require(actual.hasJudge == (expected != None) &&
                      actual.judge.judgement == expected,
                  "simulation excludes the exact early cutoff and accepts one microsecond inside");
          std::unordered_map<int, bool> pressed;
          RhythmLaneInputController controller(&chart, nullptr, pressed, judge);
          const auto legacy = controller.pressLane(
              lane, {.songTimeMicros = boundary + offset});
          require(legacy.judge.judgement == expected,
                  "lane controller preserves the same exclusive reference cutoff");
        }
      }
    }
  }
}

void testDefinitionSceneLookupAndScratchRoles() {
  for (int keys : {7, 9, 14, 24, 48}) {
    bms_parser::Chart chart;
    chart.Meta.KeyMode = keys;
    chart.Meta.IsDP = keys == 14 || keys == 48;
    auto *measure = new bms_parser::Measure();
    chart.Measures.push_back(measure);
    auto *row = new bms_parser::TimeLine(52, false);
    measure->TimeLines.push_back(row);
    for (int lane : chart.Meta.GetTotalLaneIndices())
      row->SetNote(lane, new bms_parser::Note(1));
    auto *mine = new bms_parser::LandmineNote(5.0F);
    addTimeline(*measure, 500'000)->SetLandmineNote(1, mine);
    recalculateEffectiveLongNoteCounts(chart);
    std::vector<bms_parser::Note *> lookup;
    const auto definition = gameplay::buildGameplayDefinition(chart, 0, &lookup);
    const auto scratches = chart.Meta.GetScratchLaneIndices();
    require(lookup.size() == definition.noteCount() && lookup.back() == mine &&
                definition.note(lookup.size() - 1).kind == gameplay::NoteKind::Landmine &&
                chart.Meta.TotalScratchNotes == static_cast<int>(scratches.size()),
            "scene and definition retain mine IDs and scratch counts");
    for (gameplay::NoteId id = 0; id < lookup.size(); ++id) {
      const auto &note = definition.note(id);
      require(note.lane == lookup[id]->Lane &&
                  note.scratchLane == (std::ranges::find(scratches, note.lane) != scratches.end()),
              "scene lookup and scratch role follow the prepared chart layout");
    }
  }
}

void testDefinitionUsesStableIdsAndLaneIndices() {
  bms_parser::Chart chart;
  auto *measure = new bms_parser::Measure();
  auto *normalTimeline = addTimeline(*measure, 500'000);
  normalTimeline->SetNote(2, new bms_parser::Note(3));
  auto *head = addLongNote(*measure, 700'000, 900'000, 1,
                           bms_parser::LongNoteType::ChargeNote);
  chart.Measures.push_back(measure);

  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  require(definition.noteCount() == 3,
          "normal and both long-note identities receive stable IDs");
  const auto laneOne = definition.laneNotes(1);
  require(laneOne.size() == 2,
          "lane index contains the long-note head and tail");
  const auto &headDefinition = definition.note(laneOne[0]);
  const auto &tailDefinition = definition.note(laneOne[1]);
  require(headDefinition.kind == gameplay::NoteKind::LongHead &&
              tailDefinition.kind == gameplay::NoteKind::LongTail,
          "long-note identities retain head and tail roles");
  require(headDefinition.pairId == tailDefinition.id &&
              tailDefinition.pairId == headDefinition.id,
          "long-note identities point to each other by stable ID");
  require(headDefinition.longNoteRule == gameplay::LongNoteRule::Charge,
          "effective long-note behavior is compiled once");
  require(definition.note(laneOne[0]).timingMicros ==
              head->Timeline->Timing,
          "definition copies timing without retaining mutable note state");
  const auto laneOneKeysounds = definition.laneKeysoundNotes(1);
  require(laneOneKeysounds.size() == 1 &&
              laneOneKeysounds.front() == headDefinition.id,
          "press keysound index includes the long head but excludes its tail");
  const auto laneTwoKeysounds = definition.laneKeysoundNotes(2);
  require(laneTwoKeysounds.size() == 1 &&
              definition.note(laneTwoKeysounds.front()).kind ==
                  gameplay::NoteKind::Normal,
          "press keysound index includes normal notes");
  require(definition.laneNotes(99).empty(),
          "unknown lanes return an empty span without allocation");
  require(definition.laneKeysoundNotes(99).empty(),
          "unknown keysound lanes return an empty span without allocation");
}

void testEmptyValidLaneCommitsPressAndReleaseIntents() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 5;
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  bool everyValidLaneIsEmpty = true;
  for (const int lane : chart.Meta.GetTotalLaneIndices()) {
    const auto emptyLane = std::ranges::find(
        definition.lanes(), lane, &gameplay::LaneDefinition::lane);
    everyValidLaneIsEmpty =
        everyValidLaneIsEmpty && emptyLane != definition.lanes().end() &&
        emptyLane->noteIds.empty();
  }
  require(everyValidLaneIsEmpty &&
              std::ranges::is_sorted(definition.lanes(), {},
                                     &gameplay::LaneDefinition::lane),
          "definition retains an empty span for every chart-valid lane");

  gameplay::GameplaySimulation simulation(
      definition,
      {.judge = gameplay::CompiledGameplayJudge::from(Judge(1))});
  const auto press = simulation.pressLane(
      3, {.songTimeMicros = 1'000'000,
          .laneBeamTimeMicros = 2'000'000,
          .inputDelayMicros = 12'345});

  require(simulation.lanePressed(3),
          "empty valid lane press commits pressed state");
  require(press.noteId == gameplay::kInvalidNoteId &&
              press.soundNoteId == gameplay::kInvalidNoteId &&
              !press.hasJudge,
          "empty valid lane press creates no note, sound, or judgement");
  require(press.hasReplayEvent &&
              press.replayEvent.action == gameplay::GameplayReplayAction::Press &&
              press.replayEvent.lane == 3 &&
              press.replayEvent.noteId == gameplay::kInvalidNoteId,
          "empty valid lane press commits lane-only replay intent");
  require(press.hasLaneVisual &&
              press.laneVisual.action == gameplay::LaneVisualAction::Press &&
              press.laneVisual.lane == 3 &&
              press.laneVisual.songTimeMicros == 987'655 &&
              press.laneVisual.judge.judgement == None,
          "empty valid lane press carries its compensated source time");

  const auto release = simulation.releaseLane(
      3, {.songTimeMicros = 1'100'000,
          .laneBeamTimeMicros = 2'100'000,
          .inputDelayMicros = 12'345});

  require(!simulation.lanePressed(3),
          "empty valid lane release clears pressed state");
  require(release.noteId == gameplay::kInvalidNoteId &&
              release.soundNoteId == gameplay::kInvalidNoteId &&
              !release.hasJudge,
          "empty valid lane release creates no note, sound, or judgement");
  require(release.hasReplayEvent &&
              release.replayEvent.action ==
                  gameplay::GameplayReplayAction::Release &&
              release.replayEvent.lane == 3 &&
              release.replayEvent.noteId == gameplay::kInvalidNoteId,
          "empty valid lane release commits lane-only replay intent");
  require(release.hasLaneVisual &&
              release.laneVisual.action ==
                  gameplay::LaneVisualAction::Release &&
              release.laneVisual.songTimeMicros == 1'087'655 &&
              release.laneVisual.lane == 3 &&
              release.laneVisual.judge.judgement == None,
          "empty valid lane release commits lane-only visual intent");
}

void testCandidateSelectionIsLaneIndexed() {
  bms_parser::Chart chart;
  auto *measure = new bms_parser::Measure();
  for (int index = 0; index < 1'000; ++index) {
    auto *timeline = addTimeline(*measure, index * 10'000LL);
    timeline->SetNote(2, new bms_parser::Note(1));
  }
  auto *targetTimeline = addTimeline(*measure, 5'000'000);
  targetTimeline->SetNote(1, new bms_parser::Note(9));
  chart.Measures.push_back(measure);

  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(
      definition,
      {.judge = gameplay::CompiledGameplayJudge::from(Judge(1)),
       .notePriorityMode = AppSettings::NotePriorityMode::Lowest});

  const auto result = simulation.pressLane(
      1, 1, {.songTimeMicros = 5'000'000,
             .laneBeamTimeMicros = 7'000'000});
  require(result.noteId != gameplay::kInvalidNoteId,
          "target lane resolves its note");
  require(simulation.lastSearchStats().notesExamined <= 2,
          "unrelated lanes are not scanned");
}

void testRejectedTransactionsResetLatestSearchStats() {
  bms_parser::Chart chart;
  auto *measure = new bms_parser::Measure();
  addLongNote(*measure, 1'000'000, 2'000'000, 1,
              bms_parser::LongNoteType::LongNote);
  chart.Measures.push_back(measure);

  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(
      definition,
      {.judge = gameplay::CompiledGameplayJudge::from(Judge(1))});

  simulation.pressLane(1, {.songTimeMicros = 1'000'000});
  const bool acceptedPressSearched =
      simulation.lastSearchStats().notesExamined > 0;
  simulation.pressLane(1, {.songTimeMicros = 1'000'001});
  const bool rejectedPressReset =
      simulation.lastSearchStats().notesExamined == 0;

  const auto release =
      simulation.releaseLane(1, {.songTimeMicros = 1'100'000});
  const bool acceptedReleaseSearched =
      simulation.lastSearchStats().notesExamined > 0;
  simulation.releaseLane(1, {.songTimeMicros = 1'100'001});
  const bool rejectedReleaseReset =
      simulation.lastSearchStats().notesExamined == 0;

  require(acceptedPressSearched && rejectedPressReset &&
              release.hasReplayEvent && acceptedReleaseSearched &&
              rejectedReleaseReset,
          "latest search stats reset for press and release early rejections");
}

void testCompensationAndPriorityMatchCurrentRules() {
  bms_parser::Chart chart;
  auto *measure = new bms_parser::Measure();
  auto *early = addTimeline(*measure, 970'000);
  early->SetNote(1, new bms_parser::Note(1));
  auto *exact = addTimeline(*measure, 1'000'000);
  exact->SetNote(2, new bms_parser::Note(2));
  chart.Measures.push_back(measure);

  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(
      definition,
      {.judge = gameplay::CompiledGameplayJudge::from(Judge(1)),
       .notePriorityMode = AppSettings::NotePriorityMode::Duration});
  const auto result = simulation.pressLane(
      1, 2, {.songTimeMicros = 1'000'000,
             .laneBeamTimeMicros = 2'000'000});
  require(definition.note(result.noteId).lane == 2,
          "duration priority selects the closer compensation-lane note");
}

void testPracticeRangeIsHalfOpenBeforeLaneMutation() {
  bms_parser::Chart chart;
  auto *measure = new bms_parser::Measure();
  auto *inside = addTimeline(*measure, 999'999);
  inside->SetNote(1, new bms_parser::Note(1));
  auto *atEnd = addTimeline(*measure, 1'000'000);
  atEnd->SetNote(2, new bms_parser::Note(2));
  atEnd->SetNote(7, new bms_parser::Note(3));
  chart.Measures.push_back(measure);

  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(
      definition,
      {.judge = gameplay::CompiledGameplayJudge::from(Judge(1)),
       .allowedNoteRange = gameplay::GameplayTimeRange{
           .startMicros = 500'000, .endMicros = 1'000'000}});
  const auto accepted = simulation.pressLane(
      1, {.songTimeMicros = 999'999, .laneBeamTimeMicros = 2'000'000});
  const auto rejected = simulation.pressLane(
      2, {.songTimeMicros = 1'000'000,
          .laneBeamTimeMicros = 2'000'001});
  require(accepted.noteId != gameplay::kInvalidNoteId,
          "the final microsecond inside practice remains hittable");
  require(rejected.noteId == gameplay::kInvalidNoteId &&
              !simulation.lanePressed(2),
          "the exclusive end blocks selection before lane mutation");
  for (const bool initiallyPressed : {false, true}) {
    gameplay::GameplaySimulation scratch(
        definition,
        {.judge = gameplay::CompiledGameplayJudge::from(
             gameplay::compileGameplayJudgeRules(GameplayRuleset::LR2, 2)),
         .allowedNoteRange = gameplay::GameplayTimeRange{
             .startMicros = 500'000, .endMicros = 1'000'000}});
    if (initiallyPressed) scratch.pressScratchKey(7, true, {.songTimeMicros = 999'999});
    const auto released = scratch.releaseScratchKey(7, true, {.songTimeMicros = 1'000'000});
    const auto pressed = scratch.pressScratchKey(7, false, {.songTimeMicros = 1'000'000});
    require(!released.hasJudge && !pressed.hasJudge &&
                scratch.lanePressed(7) == initiallyPressed,
            "scratch direction edges at exclusive practice end preserve physical state");
  }
}

void testEqualTimeLowestKeepsMainLanePrecedence() {
  bms_parser::Chart chart;
  auto *measure = new bms_parser::Measure();
  auto *timeline = addTimeline(*measure, 1'000'000);
  timeline->SetNote(1, new bms_parser::Note(1));
  timeline->SetNote(2, new bms_parser::Note(2));
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(
      definition,
      {.judge = gameplay::CompiledGameplayJudge::from(Judge(1)),
       .notePriorityMode = AppSettings::NotePriorityMode::Lowest});
  const auto result = simulation.pressLane(
      2, 1, {.songTimeMicros = 1'000'000,
             .laneBeamTimeMicros = 2'000'000});
  require(definition.note(result.noteId).lane == 2,
          "Lowest priority keeps equal-time compensation behind the main lane");
}

int selectedEqualTimeLane(AppSettings::NotePriorityMode priorityMode) {
  bms_parser::Chart chart;
  auto *measure = new bms_parser::Measure();
  auto *timeline = addTimeline(*measure, 1'000'000);
  timeline->SetNote(1, new bms_parser::Note(1));
  timeline->SetNote(2, new bms_parser::Note(2));
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(
      definition,
      {.judge = gameplay::CompiledGameplayJudge::from(Judge(1)),
       .notePriorityMode = priorityMode});
  const auto result = simulation.pressLane(
      2, 1, {.songTimeMicros = 1'100'000,
             .laneBeamTimeMicros = 2'000'000});
  return definition.note(result.noteId).lane;
}

void testEqualTimeFollowsLatePriorityModes() {
  const int comboLane =
      selectedEqualTimeLane(AppSettings::NotePriorityMode::Combo);
  const int scoreLane =
      selectedEqualTimeLane(AppSettings::NotePriorityMode::Score);
  require(comboLane == 1 && scoreLane == 1,
          "equal-time Combo and Score selection follows current late-note rules");
}

void testReleaseSearchStopsAtPracticeEnd() {
  bms_parser::Chart chart;
  auto *measure = new bms_parser::Measure();
  auto *inside = addTimeline(*measure, 999'999);
  inside->SetNote(1, new bms_parser::Note(1));
  for (int index = 0; index < 1'000; ++index) {
    auto *timeline = addTimeline(*measure, 1'000'000 + index * 10'000LL);
    timeline->SetNote(1, new bms_parser::Note(1));
  }
  chart.Measures.push_back(measure);

  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(
      definition,
      {.judge = gameplay::CompiledGameplayJudge::from(Judge(1)),
       .allowedNoteRange = gameplay::GameplayTimeRange{
           .startMicros = 0, .endMicros = 1'000'000}});
  const gameplay::GameplayInputContext context{
      .songTimeMicros = 999'999, .laneBeamTimeMicros = 2'000'000};
  const auto press = simulation.pressLane(1, context);
  const auto first = simulation.releaseLane(1, context);
  const auto firstNotesExamined = simulation.lastSearchStats().notesExamined;
  const auto repress = simulation.pressLane(1, context);
  const auto second = simulation.releaseLane(1, context);
  const auto secondNotesExamined = simulation.lastSearchStats().notesExamined;

  require(press.noteId != gameplay::kInvalidNoteId &&
              repress.noteId == press.noteId && repress.judge.judgement == Kpoor,
          "release boundary re-press can empty-POOR only the played in-range note");
  require(first.noteId == gameplay::kInvalidNoteId &&
              second.noteId == gameplay::kInvalidNoteId,
          "notes at the practice end remain excluded from release selection");
  require(firstNotesExamined == 0 && secondNotesExamined == 0,
          "release without a held tail never scans the excluded practice notes");
}

void testPressCommitsStateAndSoundTogether() {
  bms_parser::Chart chart;
  auto *measure = new bms_parser::Measure();
  auto *timeline = addTimeline(*measure, 1'000'000);
  timeline->SetNote(1, new bms_parser::Note(42));
  chart.Measures.push_back(measure);

  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(
      definition,
      {.judge = gameplay::CompiledGameplayJudge::from(Judge(1))});
  const auto first = simulation.pressLane(
      1, {.songTimeMicros = 1'000'000,
          .laneBeamTimeMicros = 9'000'000});

  require(first.noteId != gameplay::kInvalidNoteId &&
              first.soundNoteId == first.noteId,
          "accepted press returns matching note and sound identity");
  require(simulation.noteState(first.noteId).played,
          "accepted press commits note state before returning");
  require(first.hasJudge && first.judge.judgement == PGreat,
          "normal note commits its judgement");
  require(first.hasReplayEvent &&
              first.replayEvent.action == gameplay::GameplayReplayAction::Press,
          "accepted press commits replay intent");
  require(first.hasLaneVisual && simulation.lanePressed(1),
          "accepted press commits lane state and visual intent");

  const auto duplicate = simulation.pressLane(
      1, {.songTimeMicros = 1'000'001,
          .laneBeamTimeMicros = 9'000'001});
  require(duplicate.noteId == gameplay::kInvalidNoteId &&
              duplicate.soundNoteId == gameplay::kInvalidNoteId,
          "held-lane duplicate produces neither note nor sound");
}

void testTransactionsOwnScoreGaugeAndPostStateReplay() {
  bms_parser::Chart chart;
  chart.Meta.TotalNotes = 1;
  chart.Meta.KeyMode = 5;
  chart.Meta.HasTotal = true;
  chart.Meta.Total = 260.0;
  auto *measure = new bms_parser::Measure();
  auto *timeline = addTimeline(*measure, 1'000'000);
  timeline->SetNote(1, new bms_parser::Note(42));
  chart.Measures.push_back(measure);

  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(
      definition,
      {.judge = gameplay::CompiledGameplayJudge::from(Judge(1))});
  const auto press = simulation.pressLane(
      1, {.songTimeMicros = 1'000'000,
          .laneBeamTimeMicros = 2'000'000});

  require(press.hasJudge && simulation.scoreState().getScore() == 2,
          "accepted press commits EX score before return");
  require(simulation.scoreState().combo == 1,
          "accepted press commits combo before return");
  require(press.replayEvent.score == 2 && press.replayEvent.combo == 1 &&
              press.replayEvent.gauge ==
                  simulation.scoreState().currentGauge &&
              press.replayEvent.gaugeType ==
                  simulation.scoreState().gaugeType,
          "replay payload snapshots post-transaction state");
  require(simulation.replayEvents().size() == 1 &&
              simulation.replayEvents().front() == press.replayEvent,
          "simulation owns replay accumulation");

  const auto postJudge = simulation.snapshot();
  require(postJudge.judgeCounts[PGreat] == 1 && postJudge.score == 2 &&
              postJudge.combo == 1 && postJudge.maxCombo == 1 &&
              postJudge.stageCombo == 1 && postJudge.stagePassedNotes == 1 &&
              postJudge.gauge == simulation.scoreState().currentGauge &&
              postJudge.gaugeType == simulation.scoreState().gaugeType &&
              postJudge.clearTypeRank ==
                  simulation.scoreState().getClearTypeRank(),
          "attempt snapshot mirrors the complete committed score state");

  const auto emptyPress = simulation.pressLane(
      3, {.songTimeMicros = 1'100'000,
          .laneBeamTimeMicros = 2'100'000});
  const auto emptyRelease = simulation.releaseLane(
      3, {.songTimeMicros = 1'200'000,
          .laneBeamTimeMicros = 2'200'000});
  require(!emptyPress.hasJudge && !emptyRelease.hasJudge &&
              sameAttemptSnapshot(postJudge, simulation.snapshot()),
          "empty-lane press and release preserve post-judge attempt state");
  require(emptyPress.replayEvent.score == postJudge.score &&
              emptyPress.replayEvent.combo == postJudge.combo &&
              emptyPress.replayEvent.gauge == postJudge.gauge &&
              emptyPress.replayEvent.gaugeType == postJudge.gaugeType &&
              emptyRelease.replayEvent.score == postJudge.score &&
              emptyRelease.replayEvent.combo == postJudge.combo &&
              emptyRelease.replayEvent.gauge == postJudge.gauge &&
              emptyRelease.replayEvent.gaugeType == postJudge.gaugeType,
          "empty-lane replay payloads capture unchanged post-state");
  require(simulation.replayEvents().size() == 3 &&
              simulation.replayEvents()[1] == emptyPress.replayEvent &&
              simulation.replayEvents()[2] == emptyRelease.replayEvent,
          "empty-lane transactions append complete replay events in order");
}

void testBadAndPoorTransactionsMatchStandaloneScoreState() {
  bms_parser::Chart chart;
  chart.Meta.TotalNotes = 4;
  chart.Meta.KeyMode = 7;
  chart.Meta.HasTotal = true;
  chart.Meta.Total = 260.0;
  auto *measure = new bms_parser::Measure();
  auto *first = addTimeline(*measure, 1'000'000);
  first->SetNote(1, new bms_parser::Note(1));
  auto *bad = addTimeline(*measure, 2'000'000);
  bad->SetNote(2, new bms_parser::Note(2));
  addLongNote(*measure, 3'000'000, 3'500'000, 7,
              bms_parser::LongNoteType::ChargeNote);
  chart.Measures.push_back(measure);

  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(
      definition,
      {.judge = gameplay::CompiledGameplayJudge::from(Judge(1))});
  const auto metadata = definition.metadata();
  GameplayScoreState standalone(
      {.gaugeRules = simulation.scoreState().gaugeRules(),
       .keyMode = metadata.keyMode});
  standalone.configureBoundedGaugeHistory(4096);

  const auto commitBoth = [&](const gameplay::GameplayInputResult &result) {
    require(result.hasJudge, "combo parity transaction produces a judgement");
    standalone.commitJudge(result.judge);
    requireSameScoreState(simulation.scoreState(), standalone);
  };

  commitBoth(simulation.pressLane(1, {.songTimeMicros = 1'000'000}));
  const auto badPress =
      simulation.pressLane(2, {.songTimeMicros = 2'120'000});
  require(badPress.judge.judgement == Bad,
          "late normal-note press supplies the Bad combo break");
  commitBoth(badPress);
  commitBoth(simulation.pressLane(7, {.songTimeMicros = 3'000'000}));
  const auto poorRelease =
      simulation.releaseLane(7, {.songTimeMicros = 3'100'000}, false);
  require(poorRelease.judge.judgement == Poor,
          "non-backspin scratch release supplies the Poor combo break");
  commitBoth(poorRelease);

  require(simulation.scoreState().judgeCount.at(Bad) == 1 &&
              simulation.scoreState().judgeCount.at(Poor) == 1 &&
              simulation.scoreState().comboBreak == 2 &&
              simulation.scoreState().combo == 0,
          "Bad and Poor each commit a combo break");
  require(simulation.replayEvents().size() == 4 &&
              simulation.replayEvents().back() == poorRelease.replayEvent &&
              poorRelease.replayEvent.combo == 0 &&
              poorRelease.replayEvent.score ==
                  simulation.scoreState().getScore() &&
              poorRelease.replayEvent.gauge ==
                  simulation.scoreState().currentGauge,
          "combo-break replay snapshots the final post-transaction state");
}

void testClassicLongHeadDefersJudgeButStillCommitsSoundAndHolding() {
  bms_parser::Chart chart;
  auto *measure = new bms_parser::Measure();
  addLongNote(*measure, 1'000'000, 1'500'000, 1,
              bms_parser::LongNoteType::LongNote);
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(
      definition,
      {.judge = gameplay::CompiledGameplayJudge::from(Judge(1))});

  const auto press = simulation.pressLane(
      1, {.songTimeMicros = 1'000'000,
          .laneBeamTimeMicros = 3'000'000});
  const auto &head = definition.note(press.noteId);
  require(press.soundNoteId == press.noteId && !press.hasJudge,
          "classic head sounds now and defers scoring to release");
  require(simulation.noteState(head.id).holding &&
              simulation.noteState(head.pairId).holding,
          "classic head atomically marks both identities holding");
}

void testPressDoesNotClaimLongTail() {
  bms_parser::Chart chart;
  auto *measure = new bms_parser::Measure();
  addLongNote(*measure, 0, 1'000'000, 1,
              bms_parser::LongNoteType::LongNote);
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  const auto laneNotes = definition.laneNotes(1);
  const auto headId = laneNotes[0];
  const auto tailId = laneNotes[1];
  gameplay::GameplaySimulation simulation(
      definition,
      {.judge = gameplay::CompiledGameplayJudge::from(Judge(1))});

  const auto press = simulation.pressLane(
      1, {.songTimeMicros = 1'000'000,
          .laneBeamTimeMicros = 3'000'000});

  require(press.noteId == gameplay::kInvalidNoteId &&
              press.soundNoteId == headId,
          "press near a long tail claims no note and reuses the pressable "
          "head keysound");
  require(simulation.lanePressed(1) &&
              !simulation.noteState(tailId).played &&
              !simulation.noteState(tailId).holding,
          "long-tail ineligibility preserves lane state without note mutation");
  require(!press.hasJudge && press.hasReplayEvent && press.hasLaneVisual &&
              press.replayEvent.noteId == gameplay::kInvalidNoteId,
          "tail-only press returns lane replay and visual intent without a judge");
}

void testLongTailCannotMaskLaterPressCandidateForAnyPriorityMode() {
  bool allPrioritiesSelectedNormal = true;
  for (const auto priority : {
           AppSettings::NotePriorityMode::Lowest,
           AppSettings::NotePriorityMode::Duration,
           AppSettings::NotePriorityMode::Combo,
           AppSettings::NotePriorityMode::Score}) {
    bms_parser::Chart chart;
    auto *measure = new bms_parser::Measure();
    addLongNote(*measure, 0, 990'000, 1,
                bms_parser::LongNoteType::LongNote);
    auto *normalTimeline = addTimeline(*measure, 1'100'000);
    normalTimeline->SetNote(1, new bms_parser::Note(19));
    chart.Measures.push_back(measure);

    const auto definition = gameplay::buildGameplayDefinition(chart, 0);
    gameplay::NoteId tailId = gameplay::kInvalidNoteId;
    gameplay::NoteId normalId = gameplay::kInvalidNoteId;
    for (const auto id : definition.laneNotes(1)) {
      const auto &note = definition.note(id);
      if (note.kind == gameplay::NoteKind::LongTail) {
        tailId = id;
      } else if (note.kind == gameplay::NoteKind::Normal) {
        normalId = id;
      }
    }

    gameplay::GameplaySimulation simulation(
        definition,
        {.judge = gameplay::CompiledGameplayJudge::from(Judge(1)),
         .notePriorityMode = priority});
    const auto press = simulation.pressLane(
        1, {.songTimeMicros = 1'000'000,
            .laneBeamTimeMicros = 2'000'000});

    const bool selectedNormal =
        tailId != gameplay::kInvalidNoteId &&
        normalId != gameplay::kInvalidNoteId && press.noteId == normalId &&
        press.soundNoteId == normalId && press.hasJudge &&
        press.hasReplayEvent && press.replayEvent.noteId == normalId &&
        simulation.noteState(normalId).played &&
        !simulation.noteState(tailId).played && simulation.lanePressed(1);
    allPrioritiesSelectedNormal =
        allPrioritiesSelectedNormal && selectedNormal;
  }

  require(allPrioritiesSelectedNormal,
          "a long tail cannot mask a later playable normal under any priority");
}

void testReferencePlayedNotesCanReceiveEmptyPoor() {
  for (const GameplayRuleset ruleset : {GameplayRuleset::Beatoraja, GameplayRuleset::LR2}) {
    bms_parser::Chart chart;
    chart.Meta.KeyMode = 7;
    chart.Meta.TotalNotes = 1;
    auto *measure = new bms_parser::Measure();
    addTimeline(*measure, 1'000'000)->SetNote(1, new bms_parser::Note(1));
    chart.Measures.push_back(measure);
    const auto definition = gameplay::buildGameplayDefinition(chart, 0);
    gameplay::GameplaySimulation simulation(definition, {.judge =
        gameplay::CompiledGameplayJudge::from(gameplay::compileGameplayJudgeRules(ruleset, 3))});
    simulation.pressLane(1, {.songTimeMicros = 1'000'000});
    simulation.releaseLane(1, {.songTimeMicros = 1'000'001});
    const auto mash = simulation.pressLane(1, {.songTimeMicros = 1'000'002});
    require(ruleset == GameplayRuleset::Beatoraja
                ? mash.hasJudge && mash.judge.judgement == Kpoor
                : !mash.hasJudge,
            "played notes remain eligible only inside their ruleset empty-POOR window");
    require(simulation.snapshot().score == 2 && simulation.snapshot().stagePassedNotes == 1,
            "empty POOR cannot score or advance passed note count twice");
  }
}

void testReferenceChargeMissIsAtomicBeforeSurvivalFailure() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 2;
  auto *measure = new bms_parser::Measure();
  addLongNote(*measure, 1'000'000, 2'000'000, 1,
              bms_parser::LongNoteType::ChargeNote);
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(definition, {.judge =
      gameplay::CompiledGameplayJudge::from(gameplay::compileGameplayJudgeRules(GameplayRuleset::LR2, 3)),
      .attempt = {.initialGaugeType = GaugeType::Hard, .startingGaugePercent = 3}});
  simulation.advanceTo(1'200'001, 1'200'001);
  require(simulation.terminal() && simulation.snapshot().judgeCounts[Poor] == 2 &&
              simulation.noteState(1).played,
          "missing a CN commits both head and tail before survival failure is latched");
}

void testReferenceEmptyPoorRetainsCloserPlayedNote() {
  for (const auto priority : {AppSettings::NotePriorityMode::Lowest,
                              AppSettings::NotePriorityMode::Duration,
                              AppSettings::NotePriorityMode::Combo,
                              AppSettings::NotePriorityMode::Score}) {
    bms_parser::Chart chart;
    chart.Meta.KeyMode = 7;
    chart.Meta.TotalNotes = 2;
    auto *measure = new bms_parser::Measure();
    addTimeline(*measure, 1'000'000)->SetNote(1, new bms_parser::Note(1));
    addTimeline(*measure, 1'400'000)->SetNote(1, new bms_parser::Note(2));
    chart.Measures.push_back(measure);
    const auto definition = gameplay::buildGameplayDefinition(chart, 0);
    gameplay::GameplaySimulation simulation(definition, {
        .judge = gameplay::CompiledGameplayJudge::from(
            gameplay::compileGameplayJudgeRules(GameplayRuleset::Beatoraja, 3)),
        .notePriorityMode = priority});
    simulation.pressLane(1, {.songTimeMicros = 1'000'000});
    simulation.releaseLane(1, {.songTimeMicros = 1'000'001});
    const auto mash = simulation.pressLane(1, {.songTimeMicros = 1'100'000});
    require(mash.hasJudge && mash.noteId == 0 &&
                mash.judge.judgement == Kpoor && mash.judge.Diff == 100'000 &&
                simulation.scoreState().slowCount == 1,
            "Beatoraja empty POOR keeps the closer played note and SLOW timing");
  }
}

void testReferenceLr2EmptyPoorRetainsCloserPlayedNote() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 2;
  auto *measure = new bms_parser::Measure();
  addTimeline(*measure, 1'000'000)->SetNote(1, new bms_parser::Note(1));
  addTimeline(*measure, 1'400'000)->SetNote(1, new bms_parser::Note(2));
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(definition, {
      .judge = gameplay::CompiledGameplayJudge::from(
          gameplay::compileGameplayJudgeRules(GameplayRuleset::LR2, 3))});
  simulation.pressLane(1, {.songTimeMicros = 900'000});
  simulation.releaseLane(1, {.songTimeMicros = 900'001});
  const auto mash = simulation.pressLane(1, {.songTimeMicros = 900'002});
  require(mash.hasJudge && mash.noteId == 0 &&
              mash.judge.judgement == Kpoor && mash.judge.Diff == -99'998,
          "LR2 empty POOR keeps the closer previously played future note");
}

void testReferencePmsSingleMissAndReleaseMargin() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 9;
  chart.Meta.TotalNotes = 2;
  auto *measure = new bms_parser::Measure();
  addTimeline(*measure, 1'000'000)->SetNote(1, new bms_parser::Note(1));
  addLongNote(*measure, 2'000'000, 3'000'000, 2,
              bms_parser::LongNoteType::LongNote);
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  const auto judge = gameplay::CompiledGameplayJudge::from(gameplay::compileGameplayJudgeRules(
      GameplayRuleset::Beatoraja, 3, 100, 100, CourseJudgementConstraint::None,
      gameplay::CandidateSelectionMode::Lowest, 9));
  gameplay::GameplaySimulation simulation(definition, {.judge = judge});
  simulation.applyPressAt(1, 1, {.songTimeMicros = 850'000});
  simulation.applyReleaseAt(1, {.songTimeMicros = 860'000});
  simulation.applyPressAt(1, 1, {.songTimeMicros = 870'000});
  simulation.advanceTo(1'200'000, 1'200'000);
  require(simulation.snapshot().judgeCounts[Bad] == 1 &&
              simulation.snapshot().judgeCounts[Poor] == 0 &&
              simulation.snapshot().stagePassedNotes == 1,
          "PMS nonvanishing BAD suppresses repeated BAD and automatic POOR counts");
  require(simulation.scoreState().gaugeEvidence.recorded &&
              simulation.scoreState().gaugeEvidence.passedNotes == 1,
          "PMS suppressed miss advances gauge evidence without a second penalty");
  require(std::ranges::any_of(simulation.replayEvents(), [](const auto &event) {
            return event.action == gameplay::GameplayReplayAction::Miss &&
                   event.noteId == 0 && event.judgement == None;
          }),
          "PMS suppressed miss records identity consumption without another POOR");
  simulation.applyPressAt(2, 2, {.songTimeMicros = 2'000'000});
  const auto release = simulation.applyReleaseAt(2, {.songTimeMicros = 2'500'000});
  require(!release.hasJudge && simulation.noteState(2).holding,
          "PMS early LN release leaves a recoverable 200ms margin");
  simulation.applyPressAt(2, 2, {.songTimeMicros = 2'650'000});
  simulation.advanceTo(3'000'001, 3'000'001);
  require(simulation.snapshot().judgeCounts[PGreat] == 1 &&
              simulation.snapshot().judgeCounts[Bad] == 1,
          "repressing inside PMS release margin preserves original LN head judgement");
}

void testRecoveryTransactionsLatchReplayCapacityFailure() {
  for (bool scratch : {false, true}) {
    for (bool overflowOnRecovery : {false, true}) {
      bms_parser::Chart chart;
      chart.Meta.KeyMode = scratch ? 7 : 9;
      chart.Meta.TotalNotes = scratch ? 2 : 1;
      const int lane = scratch ? 7 : 1;
      auto *measure = new bms_parser::Measure();
      addLongNote(*measure, 1'000'000, 2'000'000, lane,
                  scratch ? bms_parser::LongNoteType::ChargeNote
                          : bms_parser::LongNoteType::LongNote);
      chart.Measures.push_back(measure);
      const auto definition = gameplay::buildGameplayDefinition(chart, 0);
      const auto judge = gameplay::CompiledGameplayJudge::from(
          gameplay::compileGameplayJudgeRules(GameplayRuleset::Beatoraja, 3,
              100, 100, CourseJudgementConstraint::None,
              gameplay::CandidateSelectionMode::Lowest, chart.Meta.KeyMode));
      const std::size_t capacity = overflowOnRecovery ? 2 : 1;
      gameplay::GameplaySimulation simulation(
          definition, {.judge = judge, .attempt = {.replayCapacity = capacity}});
      simulation.pressLane(lane, {.songTimeMicros = 1'000'000});
      const long long releaseTime = scratch ? 1'950'000 : 1'500'000;
      simulation.releaseLane(lane, {.songTimeMicros = releaseTime});
      if (overflowOnRecovery) {
        require(!simulation.terminal(), "recovery fixture retains both preceding replay edges");
        simulation.pressLane(lane, {.songTimeMicros = releaseTime + 10'000});
      }
      require(simulation.replayOverflowed() && simulation.terminalReason() ==
                  gameplay::GameplayTerminalReason::ReplayCapacityExceeded,
              "replay-only release and recovery latch overflow in the same transaction");
      const auto failed = simulation.terminalSnapshot();
      simulation.advanceTo(4'000'000, 4'000'000);
      require(simulation.terminalReason() ==
                  gameplay::GameplayTerminalReason::ReplayCapacityExceeded &&
                  sameAttemptSnapshot(failed, simulation.terminalSnapshot()),
              "later chart completion cannot replace an incomplete-replay failure");
    }
  }
}

void testReferencePmsBadCanBeRecovered() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 9;
  chart.Meta.TotalNotes = 1;
  auto *measure = new bms_parser::Measure();
  addTimeline(*measure, 1'000'000)->SetNote(1, new bms_parser::Note(1));
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  const auto judge = gameplay::CompiledGameplayJudge::from(gameplay::compileGameplayJudgeRules(
      GameplayRuleset::Beatoraja, 3, 100, 100, CourseJudgementConstraint::None,
      gameplay::CandidateSelectionMode::Lowest, 9));
  gameplay::GameplaySimulation simulation(definition, {.judge = judge});
  const auto bad = simulation.pressLane(1, {.songTimeMicros = 850'000});
  require(bad.hasJudge && bad.judge.judgement == Bad && !simulation.noteState(0).played,
          "PMS BAD damages gauge without consuming the note");
  simulation.releaseLane(1, {.songTimeMicros = 860'000});
  const auto good = simulation.pressLane(1, {.songTimeMicros = 1'000'000});
  require(good.hasJudge && good.judge.judgement == PGreat && simulation.snapshot().score == 2,
          "PMS BAD can be recovered inside GOOD window");
}

void testReferenceScratchMissDeadlineIsIndependent() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 2;
  auto *measure = new bms_parser::Measure();
  addTimeline(*measure, 1'000'000)->SetNote(7, new bms_parser::Note(1));
  addTimeline(*measure, 1'001'000)->SetNote(1, new bms_parser::Note(2));
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  auto rules = gameplay::compileGameplayJudgeRules(GameplayRuleset::Beatoraja, 3);
  gameplay::GameplaySimulation simulation(
      definition, {.judge = gameplay::CompiledGameplayJudge::from(rules)});
  simulation.advanceTo(1'281'001, 1'281'001);
  require(!simulation.noteState(0).played && simulation.noteState(1).played,
          "key misses at 280ms while older scratch retains its 290ms late window");
  simulation.advanceTo(1'290'001, 1'290'001);
  require(simulation.snapshot().judgeCounts[Poor] == 2,
          "scratch expires at its own strict BAD boundary");
}

void testReferenceMultiBadRetainsChargeTailPenalty() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 3;
  auto *measure = new bms_parser::Measure();
  addTimeline(*measure, 850'000)->SetNote(1, new bms_parser::Note(1));
  addLongNote(*measure, 1'150'000, 1'800'000, 2,
              bms_parser::LongNoteType::ChargeNote);
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(definition, {.judge =
      gameplay::CompiledGameplayJudge::from(gameplay::compileGameplayJudgeRules(
          GameplayRuleset::LR2, 2))});
  const auto batch = simulation.pressLane(1, 2, {.songTimeMicros = 1'000'000});
  require(batch.transactions.size() == 2 &&
              !simulation.noteState(2).played,
          "multi-BAD CN head must leave its independently scored tail unresolved");
  simulation.advanceTo(2'000'001, 2'000'001);
  require(simulation.snapshot().judgeCounts[Bad] == 2 &&
              simulation.snapshot().judgeCounts[Poor] == 1,
          "multi-BAD CN head still incurs its tail POOR");
}

void testReferenceScratchReleaseAndChargeTailMiss() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 2;
  auto *measure = new bms_parser::Measure();
  addLongNote(*measure, 1'000'000, 2'000'000, 7,
              bms_parser::LongNoteType::ChargeNote);
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(
      definition, {.judge = gameplay::CompiledGameplayJudge::from(
          gameplay::compileGameplayJudgeRules(GameplayRuleset::LR2, 3))});
  simulation.pressLane(7, {.songTimeMicros = 1'000'000});
  const auto release = simulation.releaseLane(7, {.songTimeMicros = 1'950'000});
  require(!release.hasJudge && !simulation.noteState(1).played &&
              simulation.noteState(1).holding,
          "lifting a scratch inside tail window waits for backspin or late POOR");
  simulation.advanceTo(2'200'001, 2'200'001);
  require(simulation.snapshot().judgeCounts[Poor] == 1,
          "scratch without backspin eventually receives one tail POOR");
}

// Reference JudgeManager combines LN judgement severity independently of timing.
void testReferenceLongNoteReleaseFairness() {
  for (const bool classic : {true, false}) {
    bms_parser::Chart chart;
    chart.Meta.KeyMode = 7;
    chart.Meta.TotalNotes = classic ? 1 : 2;
    auto *measure = new bms_parser::Measure();
    addLongNote(*measure, 1'000'000, 2'000'000, 1,
                classic ? bms_parser::LongNoteType::LongNote
                        : bms_parser::LongNoteType::ChargeNote);
    chart.Measures.push_back(measure);
    const auto definition = gameplay::buildGameplayDefinition(chart, 0);
    auto rules = gameplay::compileGameplayJudgeRules(GameplayRuleset::Beatoraja, 3);
    // Literal EASY 7-key tail windows from JudgeProperty, in input-minus-note time.
    rules.contexts[2].windows = {{{PGreat, -120000, 120000},
                                  {Great, -160000, 160000},
                                  {Good, -200000, 200000},
                                  {Bad, -220000, 280000}, {Kpoor, 0, 0}}};
    gameplay::GameplaySimulation simulation(
        definition, {.judge = gameplay::CompiledGameplayJudge::from(rules)});
    simulation.pressLane(1, {.songTimeMicros = 1'030'000});
    const auto release = simulation.releaseLane(
        1, {.songTimeMicros = classic ? 1'900'000 : 1'500'000});
    require(release.hasJudge &&
                release.judge.judgement == (classic ? Great : Poor),
            classic ? "LN keeps the worse head judgement despite larger PG tail error"
                    : "CN release outside all tail windows is POOR, not BAD");
    if (classic) {
      require(release.judge.Diff == -100000,
              "LN stores the larger timing error independently of judgement");
    }
  }
}

void testQuickRetryAllowsHellChargeBalanceReset() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 100;
  chart.Meta.HasTotal = true;
  chart.Meta.Total = 99.5;
  auto *measure = new bms_parser::Measure();
  for (int i = 0; i < 20; ++i)
    addTimeline(*measure, 10'000 * i)->SetNote(1, new bms_parser::Note(1));
  addLongNote(*measure, 1'000'000, 1'410'000, 0, bms_parser::LongNoteType::HellChargeNote);
  for (int i = 0; i < 78; ++i)
    addTimeline(*measure, 2'000'000 + 100'000 * i)->SetNote(1, new bms_parser::Note(1));
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(definition, {
      .judge = gameplay::CompiledGameplayJudge::from(gameplay::compileGameplayJudgeRules(GameplayRuleset::Beatoraja, 3)),
      .trackQuickRetry = true});
  const auto targets = quick_retry::armReachableTargets(simulation.scoreState(), 100,
      {.requireGaugeClear = true}, simulation.quickRetryProjection());
  require(targets.requireGaugeClear, "HCN recovery target is reachable at startup");
  simulation.applyPressAt(0, 0, {.songTimeMicros = 1'000'000});
  simulation.applyReleaseAt(0, {.songTimeMicros = 1'000'000});
  simulation.advanceTo(1'190'000, 1'190'000);
  require(simulation.scoreState().stagePassedNotes == 22 &&
              simulation.scoreState().currentGauge == 2 &&
              simulation.hellChargeBalances()[definition.hellChargeHeads()[0]] == -190'000,
          "early failed HCN tail leaves negative balance at groove floor");
  const bool retries = quick_retry::shouldRetry(simulation.scoreState(), 100, targets,
                                               simulation.quickRetryProjection());
  simulation.advanceTo(1'200'001, 1'200'001); // BAD resets the balance at the floor.
  simulation.applyPressAt(0, 0, {.songTimeMicros = 1'200'001});
  simulation.advanceTo(1'400'003, 1'400'003); // Reholding still earns one GREAT tick.
  for (int i = 0; i < 78; ++i) {
    const auto time = 2'000'000 + 100'000LL * i;
    simulation.applyPressAt(1, 1, {.songTimeMicros = time});
    simulation.applyReleaseAt(1, {.songTimeMicros = time});
  }
  require(simulation.scoreState().getClearTypeRank() == kClearTypeNormalClearRank,
          "BAD reset followed by rehold and perfect remaining notes really clears");
  require(!retries, "Quick Retry must keep the attainable clear through a negative HCN balance");
}

void testQuickRetryBudgetsLr2EarlyHellChargeCredit() {
  for (const int lane : {0, 7}) {
    for (const bool extended : {false, true}) {
      for (const std::int64_t start : {-1'000'000LL, 0LL, 1'000'000LL}) {
        bms_parser::Chart chart;
        chart.Meta.KeyMode = 7;
        chart.Meta.TotalNotes = 3;
        auto *measure = new bms_parser::Measure();
        addLongNote(*measure, start, start + 400'000, lane, bms_parser::LongNoteType::HellChargeNote);
        addTimeline(*measure, 2'000'000)->SetNote(1, new bms_parser::Note(1));
        chart.Measures.push_back(measure);
        const auto definition = gameplay::buildGameplayDefinition(chart, 0);
        auto rules = gameplay::compileGameplayJudgeRules(GameplayRuleset::LR2, 3);
        if (extended) {
          // Resolved judge snapshots can carry enlarged, context-specific windows.
          auto &windows = rules.contexts[static_cast<std::size_t>(lane == 7
              ? gameplay::JudgeWindowContext::Scratch : gameplay::JudgeWindowContext::Normal)].windows;
          for (auto &window : windows) window.earlyMicros -= 600'000;
        }
        gameplay::GameplaySimulation simulation(definition, {
            .judge = gameplay::CompiledGameplayJudge::from(rules), .trackQuickRetry = true});
        const auto initialTicks = simulation.quickRetryProjection().hellChargeTicks;
        simulation.applyPressAt(lane, lane, {.songTimeMicros = start - (extended ? 599'999 : 5'000)});
        const auto acceptedTicks = simulation.quickRetryProjection().hellChargeTicks;
        for (const auto elapsed : {0, 0, 0, 200'001, 399'999})
          simulation.advanceTo(start + elapsed, start + elapsed);
        const auto actualTicks = std::ranges::count_if(simulation.replayEvents(), [](const auto &event) {
          return event.action == gameplay::GameplayReplayAction::Gauge && event.judgement == Great;
        });
        require(actualTicks >= (extended ? 4 : 2), "LR2 credits pre-head time on admission");
        require(initialTicks >= actualTicks && acceptedTicks >= actualTicks,
                "startup and accepted-head HCN bounds cover realizable pre-head recovery");
      }
    }
  }
}

void testQuickRetryCacheTracksUnpassedZeroTimeHellCharge() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 3;
  auto *measure = new bms_parser::Measure();
  addLongNote(*measure, 0, 2'000'000, 0, bms_parser::LongNoteType::HellChargeNote);
  addTimeline(*measure, 3'000'000)->SetNote(1, new bms_parser::Note(1));
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(definition, {
      .judge = gameplay::CompiledGameplayJudge::from(gameplay::compileGameplayJudgeRules(GameplayRuleset::LR2, 3)),
      .trackQuickRetry = true});
  simulation.pressLane(0, {.songTimeMicros = 0});
  simulation.advanceTo(500'000, 500'000);
  require(simulation.quickRetryProjection().hellChargeTicks == 7,
          "LR2 zero-time HCN potential expires even when passing phase skips its head");
  simulation.advanceTo(2'000'000, 2'000'000);
  require(simulation.quickRetryProjection().hellChargeTicks == 0,
          "skipped zero-time HCN contributes nothing after its tail");
}

void testQuickRetryCacheResolvesManualClassicRelease() {
  for (auto ruleset : {GameplayRuleset::Beatoraja, GameplayRuleset::LR2}) {
    auto chart = bmsonReleaseFixture(1, 1, false);
    const auto definition = gameplay::buildGameplayDefinition(*chart, 0);
    gameplay::GameplaySimulation simulation(definition, {
        .judge = gameplay::CompiledGameplayJudge::from(gameplay::compileGameplayJudgeRules(ruleset, 3)),
        .trackQuickRetry = true});
    simulation.advanceTo(1'050'000, 1'050'000);
    simulation.pressLane(0, {.songTimeMicros = 1'050'000});
    const auto accepted = simulation.noteState(0).acceptedHeadJudge.judgement;
    require(accepted != PGreat && simulation.quickRetryProjection().pendingClassicJudgements[accepted] == 1,
            "imperfect classic head is pending before manual release");
    const auto release = simulation.releaseLane(0, {.songTimeMicros = 2'000'000});
    require(release.hasJudge && simulation.quickRetryProjection().pendingClassicJudgements[accepted] == 0,
            "manual classic release removes the already committed EX loss from projection");
  }
}

void testQuickRetryCacheMatchesLongNoteTransitions() {
  for (auto ruleset : {GameplayRuleset::Beatoraja, GameplayRuleset::LR2}) {
    auto chart = bmsonAdjacentHcnFixture(true);
    const auto definition = gameplay::buildGameplayDefinition(*chart, 0);
    gameplay::GameplaySimulation simulation(definition, {
        .judge = gameplay::CompiledGameplayJudge::from(gameplay::compileGameplayJudgeRules(ruleset, 3)),
        .trackQuickRetry = true});
    const auto check = [&](long long time) {
      std::int64_t expected = 0;
      for (auto id : definition.hellChargeHeads()) {
        const auto &head = definition.note(id);
        const auto &tail = definition.note(head.pairId);
        const auto &state = simulation.noteState(head.pairId);
        if (tail.timingMicros <= time ||
            (state.dead && !(state.played && state.playedTimeMicros < tail.timingMicros))) continue;
        const auto balance = time < head.timingMicros
            ? quick_retry::hellChargeEarlyAllowance(
                gameplay::compileGameplayJudgeRules(ruleset, 3), gameplay::judgeRoleFor(head))
            : std::max<std::int64_t>(0, simulation.hellChargeBalances()[id]);
        expected += std::max<std::int64_t>(0,
            (tail.timingMicros - std::max<std::int64_t>(head.timingMicros, time) + balance - 1) / 200'000);
      }
      require(simulation.quickRetryProjection().hellChargeTicks == expected,
              "incremental HCN projection matches future, active, released and expired notes");
    };
    const auto advance = [&](long long time) { simulation.advanceTo(time, time); check(time); };
    advance(0);
    advance(1'000'000);
    simulation.pressLane(0, {.songTimeMicros = 1'000'000});
    check(1'000'000);
    advance(1'200'001);
    simulation.releaseLane(0, {.songTimeMicros = 1'300'000});
    check(1'300'000);
    advance(1'400'001);
    simulation.pressLane(0, {.songTimeMicros = 1'500'000});
    check(1'500'000);
    advance(2'000'000);
    advance(2'100'000);
    advance(2'400'001);
    advance(2'600'000);
  }
}

void testReferenceHellChargeStartsAfterHeadJudgement() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 2;
  auto *measure = new bms_parser::Measure();
  addLongNote(*measure, 1'000'000, 2'000'000, 1,
              bms_parser::LongNoteType::HellChargeNote);
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  auto rules = gameplay::compileGameplayJudgeRules(GameplayRuleset::LR2, 3);
  gameplay::GameplaySimulation simulation(
      definition, {.judge = gameplay::CompiledGameplayJudge::from(rules)});
  simulation.advanceTo(1'200'001, 1'200'001);
  require(std::ranges::none_of(simulation.replayEvents(), [](const auto &event) {
            return event.action == gameplay::GameplayReplayAction::Gauge;
          }), "unjudged HCN head must not accumulate continuous damage");
}

void testReferenceHellChargeUpdateCadence() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 1000;
  chart.Meta.HasTotal = true;
  chart.Meta.Total = 1000.0;
  auto *measure = new bms_parser::Measure();
  addLongNote(*measure, 1'000'000, 3'000'000, 1,
              bms_parser::LongNoteType::HellChargeNote);
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(
      definition, {.judge = gameplay::CompiledGameplayJudge::from(
          gameplay::compileGameplayJudgeRules(GameplayRuleset::LR2, 2))});
  simulation.applyPressAt(1, 1, {.songTimeMicros = 1'000'000});
  require(simulation.snapshot().gauge == 21.0F,
          "HCN head contributes one ordinary recovery judgement");
  simulation.advanceTo(1'700'000, 1'700'000);
  require(simulation.snapshot().gauge == 21.5F,
          "reference HCN applies at most one half-rate tick per update");
  simulation.advanceTo(1'700'000, 1'700'000);
  require(simulation.snapshot().gauge == 22.0F,
          "reference HCN retains excess balance across zero-time updates");
  simulation.advanceTo(1'700'000, 1'700'000);
  require(simulation.snapshot().gauge == 22.5F,
          "one remaining excess HCN tick is consumed per update");
  simulation.advanceTo(1'700'000, 1'700'000);
  require(simulation.snapshot().gauge == 22.5F,
          "sub-threshold HCN balance does not recover without elapsed time");
  simulation.advanceTo(3'000'000, 3'000'000);
  require(simulation.snapshot().gauge == 22.5F,
          "crossing the HCN tail clears passing state before gauge recovery");
}

void testReferenceHellChargeHeadCrossingUsesUpdateDelta() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 1000;
  chart.Meta.HasTotal = true;
  chart.Meta.Total = 1000.0;
  auto *measure = new bms_parser::Measure();
  addLongNote(*measure, 1'000'000, 3'000'000, 1,
              bms_parser::LongNoteType::HellChargeNote);
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(
      definition, {.judge = gameplay::CompiledGameplayJudge::from(
          gameplay::compileGameplayJudgeRules(GameplayRuleset::LR2, 2))});
  simulation.applyPressAt(1, 1, {.songTimeMicros = 900'000});
  require(simulation.snapshot().gauge == 20.5F,
          "early GOOD HCN head contributes half normal recovery");
  simulation.advanceTo(1'100'000, 1'100'000);
  require(simulation.snapshot().gauge == 20.5F,
          "the HCN threshold is strictly greater than 200ms");
  simulation.advanceTo(1'100'001, 1'100'001);
  require(simulation.snapshot().gauge == 21.0F,
          "reference includes the whole update delta when crossing an already judged head");
}

void testReferenceInputPrecedesAutomaticMisses() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 3;
  auto *measure = new bms_parser::Measure();
  addTimeline(*measure, 1'000'000)->SetNote(0, new bms_parser::Note(1));
  addTimeline(*measure, 1'200'001)->SetNote(1, new bms_parser::Note(2));
  addTimeline(*measure, 3'000'000)->SetNote(2, new bms_parser::Note(3));
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(
      definition, {.judge = gameplay::CompiledGameplayJudge::from(
          gameplay::compileGameplayJudgeRules(GameplayRuleset::LR2, 2))});
  simulation.advanceTo(1'200'000, 1'200'000);
  const auto press = simulation.applyPressAt(
      1, 1, {.songTimeMicros = 1'200'001});
  require(press.hasJudge && press.judge.judgement == PGreat &&
              simulation.snapshot().judgeCounts[Poor] == 1 &&
              simulation.snapshot().combo == 0,
          "reference processes the press before the other lane's overdue POOR");
}

void testClassicReleaseCommitsOneJudgeAndTailSound() {
  bms_parser::Chart chart;
  auto *measure = new bms_parser::Measure();
  addLongNote(*measure, 1'000'000, 1'500'000, 1,
              bms_parser::LongNoteType::LongNote);
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(
      definition,
      {.judge = gameplay::CompiledGameplayJudge::from(Judge(1))});
  const auto press = simulation.pressLane(
      1, {.songTimeMicros = 1'000'000,
          .laneBeamTimeMicros = 2'000'000});
  const auto release = simulation.releaseLane(
      1, {.songTimeMicros = 1'500'000,
          .laneBeamTimeMicros = 2'500'000});

  require(release.noteId == definition.note(press.noteId).pairId,
          "release resolves the held long-note tail");
  require(release.soundNoteId == release.noteId,
          "release creates an input-triggered tail keysound");
  require(release.hasJudge && release.judge.judgement == PGreat,
          "classic release commits its combined judgement");
  require(!simulation.noteState(press.noteId).holding &&
              !simulation.noteState(release.noteId).holding,
          "release clears both long-note holding identities");
  require(!simulation.lanePressed(1) &&
              release.replayEvent.action ==
                  gameplay::GameplayReplayAction::Release,
          "release commits lane and replay state together");
}

void testLegacyAdjacentHcnAudio() {
  for (const auto ruleset : {GameplayRuleset::LR2, GameplayRuleset::Beatoraja})
    for (bool scratch : {false, true}) for (bool nextHcn : {false, true})
    for (bool preHeadRetrigger : {false, true}) {
      auto chart = bmsonAdjacentHcnFixture(nextHcn, scratch);
      std::unordered_map<int, bool> lanes;
      RhythmLaneInputController controller(chart.get(), nullptr, lanes,
          gameplay::CompiledGameplayJudge::from(gameplay::compileGameplayJudgeRules(ruleset, 2)));
      AudioCallbackState state;
      std::array<SoundData, 3> sounds;
      for (std::size_t i = 0; i < sounds.size(); ++i) {
        sounds[i].channels = 1;
        sounds[i].monophonic = true;
        sounds[i].outputData = std::vector<short>(4000, i == 0 ? 1000 : i == 1 ? 200 : 50);
        sounds[i].outputFrameCount = 4000;
      }
      const auto apply = [&](std::span<const RhythmLaneInputController::Result> transactions) {
        for (const auto &transaction : transactions) {
          if (const auto *note = transaction.keySoundNote; note && note->Wav != bms_parser::Parser::NoWav) {
            const auto time = note->Timeline->Timing;
            const int index = time == 1'000'000 ? 0 : time == 2'100'000 ? 1 : 2;
            require(audio::playback::EnqueueCommand(state,
                {.type = AudioCommandType::PlayNow, .soundData = &sounds[index], .bus = audio::Bus::Keysound,
                 .voiceId = reinterpret_cast<std::uintptr_t>(note)}), "legacy adjacent sound queues");
          }
          if (transaction.gainNote)
            require(audio::playback::EnqueueCommand(state,
                {.type = AudioCommandType::SetVoiceGain, .bus = audio::Bus::Keysound,
                 .gain = transaction.keysoundGain, .voiceId = reinterpret_cast<std::uintptr_t>(transaction.gainNote)}),
                "legacy adjacent gain queues");
        }
      };
      const auto mix = [&](int frames) {
        audio::playback::DrainCommands(state);
        std::vector<float> pcm(frames);
        audio::playback::MixActiveSounds(state, pcm, frames, 1, 1, 1, 100);
        return pcm.front() * 32768;
      };
      const int lane = scratch ? 7 : 0;
      if (preHeadRetrigger) {
        apply(controller.pressLane(lane, {.songTimeMicros = 900'000}).transactions);
        require(std::abs(mix(20) - 900) < 1, "legacy early head starts");
        apply(controller.releaseLane(lane, {.songTimeMicros = 920'000}).transactions);
        apply(controller.advancePendingReleases(920'000));
        require(std::abs(mix(30)) < 1, "legacy early failed release mutes");
        apply(controller.pressLane(lane, {.songTimeMicros = 950'000}).transactions);
        require(std::abs(mix(30) - 900) < 1, "legacy pre-head retrigger starts");
        apply(controller.releaseLane(lane, {.songTimeMicros = 980'000}).transactions);
        require(std::abs(mix(30) - 900) < 1, "legacy empty lift before authored head preserves preview");
        apply(controller.advanceHellChargeVoices(1'010'000));
        require(std::abs(mix(90)) < 1, "legacy heartbeat mutes failed retrigger on entering authored HCN");
        continue;
      }
      apply(controller.pressLane(lane, {.songTimeMicros = 1'000'000}).transactions);
      require(std::abs(mix(200) - 900) < 1, "legacy first HCN starts");
      apply(controller.releaseLane(lane, {.songTimeMicros = 1'200'000}).transactions);
      apply(controller.advancePendingReleases(1'200'000));
      require(std::abs(mix(790)) < 1, "legacy failed HCN lift mutes");
      apply(controller.pressLane(lane, {.songTimeMicros = 1'990'000}).transactions);
      require(std::abs(mix(5) - 1080) < 1,
              "legacy judged next note restores prior HCN and starts its independent voice");
      apply(controller.releaseLane(lane, {.songTimeMicros = 1'995'000}).transactions);
      apply(controller.advancePendingReleases(1'995'000));
      require(std::abs(mix(2) - (nextHcn ? 45 : 180)) < 1,
              "legacy lift preserves both HCN mute commands and the next authored tail");
    }
}

void testLegacyLongHeadVoiceControls() {
  for (int type : {1, 2, 3}) for (bool recover : {false, true}) {
    auto chart = bmsonReleaseFixture(type, 1, false, 960);
    auto rules = gameplay::compileGameplayJudgeRules(GameplayRuleset::LR2, 2);
    rules.normalReleaseMarginMicros = 100'000;
    std::unordered_map<int, bool> lanes;
    RhythmLaneInputController controller(chart.get(), nullptr, lanes,
        gameplay::CompiledGameplayJudge::from(rules));
    const auto head = controller.pressLane(0, {.songTimeMicros = 1'000'000}).keySoundNote;
    require(controller.quickRetryProjection().pendingClassicJudgements[PGreat] == (type == 1 ? 1 : 0),
            "legacy retry projection includes only uncommitted classic heads");
    const auto pending = controller.releaseLane(0, {.songTimeMicros = 1'500'000});
    require(!pending.hasJudge && pending.gainNote == nullptr && pending.keySoundNote == nullptr,
            "legacy deferred release leaves head audible and tail silent");
    if (recover) {
      const auto rehold = controller.pressLane(0, {.songTimeMicros = 1'550'000});
      require(rehold.keySoundNote == nullptr && rehold.gainNote == nullptr,
              "legacy release-margin recovery neither retriggers nor controls the voice");
    }
    const auto resolved = controller.advancePendingReleases(1'600'000);
    require(controller.quickRetryProjection().pendingClassicJudgements[PGreat] ==
                (type == 1 && recover ? 1 : 0),
            "resolved classic heads leave retry projection while recovered holds remain");
    require(resolved.size() == (recover ? 0 : 1) &&
                (recover || (resolved[0].gainNote == head && resolved[0].keysoundGain == 0 &&
                             resolved[0].keySoundNote != nullptr &&
                             resolved[0].replayEvent.songTimeMicros == 1'600'000)),
            "legacy failed release mutes head only at resolution and preserves tail playback");
    require(controller.advancePendingReleases(1'700'000).empty(), "legacy resolution is not repeated");
    if (!recover && type == 3) {
      const auto rehold = controller.pressLane(0, {.songTimeMicros = 2'200'000});
      require(rehold.keySoundNote == nullptr && rehold.gainNote == head && rehold.keysoundGain == 1,
              "legacy failed HCN rehold restores original voice without a new sound");
      const auto release = controller.releaseLane(0, {.songTimeMicros = 2'600'000});
      require(release.keySoundNote == nullptr && release.gainNote == head && release.keysoundGain == 0,
              "legacy failed HCN release mutes the original voice again");
      require(controller.releaseLane(0, {.songTimeMicros = 2'700'000}).gainNote == nullptr,
              "legacy duplicate release emits no extra control");
    }
  }
}

void testScratchHcnAudioUsesAggregateHeldState() {
  for (const bool batched : {false, true}) for (const bool triggered : {false, true}) {
    auto chart = bmsonReleaseFixture(3, 8, false, 960);
    const auto definition = gameplay::buildGameplayDefinition(*chart, 0);
    const auto judge = gameplay::CompiledGameplayJudge::from(
        gameplay::compileGameplayJudgeRules(GameplayRuleset::LR2, 2));
    gameplay::GameplaySimulation simulation(definition, {.judge = judge});
    std::vector<std::pair<gameplay::NoteId, float>> gains;
    const auto collectGains = [&](std::span<const gameplay::GameplayInputResult> transactions) {
      for (const auto &event : transactions)
        if (event.gainNoteId != gameplay::kInvalidNoteId)
          gains.emplace_back(event.gainNoteId, event.keysoundGain);
    };
    const auto edge = [&](bool pressed, bool clockwise, long long time, bool held) {
      gains.clear();
      const gameplay::GameplayInputContext context{.songTimeMicros = time};
      const gameplay::GameplayLaneInputState physical{7, held};
      if (batched) collectGains(simulation.beginInputUpdate(std::span(&physical, 1), context).transactions);
      const auto batch = pressed ? simulation.pressScratchKey(7, clockwise, context)
                                 : simulation.releaseScratchKey(7, clockwise, context);
      const gameplay::GameplayInputResult result = batch;
      collectGains(batch.transactions);
      if (batched) collectGains(simulation.finishInputUpdate(context).transactions);
      return result;
    };
    if (!triggered) {
      const auto missed = simulation.advanceTo(1'300'000, 1'300'000);
      require(std::ranges::none_of(missed.transactions, [](const auto &event) {
                return event.gainNoteId != gameplay::kInvalidNoteId;
              }), "an untriggered missed scratch HCN has no voice to control");
    }
    const auto head = edge(true, true, triggered ? 1'000'000 : 1'350'000, true);
    const auto reverse = edge(true, false, triggered ? 1'300'000 : 1'375'000, true);
    require(triggered ? head.judge.judgement == PGreat && reverse.judge.judgement == Poor
                      : head.soundNoteId == gameplay::kInvalidNoteId && !reverse.hasJudge,
            "scratch audio preserves accepted-head/failed-reversal and missed-head judgements");
    const auto partial = edge(false, true, 1'400'000, true);
    require(simulation.lanePressed(7) && gains.empty(),
            "releasing one scratch direction keeps HCN audio while the other is held");
    const auto released = edge(false, false, 1'500'000, false);
    require(!simulation.lanePressed(7) &&
                (triggered ? gains == std::vector<std::pair<gameplay::NoteId, float>>{{head.noteId, 0}}
                           : gains.empty()),
            "only the final scratch lift mutes an existing HCN voice");
    require(partial.replayEvent.audioLanePressed == true &&
                released.replayEvent.audioLanePressed == false,
            "runtime replay retains aggregate scratch state instead of inferring it from Release");
  }
  // Legacy adapters coalesce physical keys: releasing the inactive direction
  // emits no lane edge, and a handoff to the remaining key emits a backspin.
  auto chart = bmsonReleaseFixture(3, 8, false, 960);
  std::unordered_map<int, bool> lanes;
  RhythmLaneInputController controller(chart.get(), nullptr, lanes,
      gameplay::CompiledGameplayJudge::from(
          gameplay::compileGameplayJudgeRules(GameplayRuleset::LR2, 2)));
  const auto head = controller.pressLane(7, {.songTimeMicros = 1'000'000}).keySoundNote;
  const auto reverse = controller.releaseLane(7, {.songTimeMicros = 1'300'000}, true);
  require(reverse.judge.judgement == Poor && reverse.gainNote == nullptr,
          "legacy failed scratch reversal leaves the held HCN head audible");
  controller.pressLane(7, {.songTimeMicros = 1'300'000});
  const auto handoff = controller.releaseLane(7, {.songTimeMicros = 1'400'000}, true);
  const auto continuation = controller.pressLane(7, {.songTimeMicros = 1'400'000});
  require(handoff.gainNote == nullptr && continuation.gainNote == nullptr &&
              handoff.keySoundNote == nullptr && continuation.keySoundNote == nullptr,
          "legacy aggregate scratch handoff neither mutes nor restarts the head");
  const auto released = controller.releaseLane(7, {.songTimeMicros = 1'500'000});
  require(released.gainNote == head && released.keysoundGain == 0,
          "legacy final aggregate lift mutes the existing HCN head");
}

void testLateFailedReleaseHeadVoiceControls() {
  for (const int type : {2, 3}) {
    auto chart = bmsonReleaseFixture(type, 1, false, 960);
    const auto definition = gameplay::buildGameplayDefinition(*chart, 0);
    const auto judge = gameplay::CompiledGameplayJudge::from(
        gameplay::compileGameplayJudgeRules(GameplayRuleset::Beatoraja, 2));
    gameplay::GameplaySimulation simulation(definition, {.judge = judge});
    const auto head = simulation.pressLane(0, {.songTimeMicros = 1'000'000}).noteId;
    simulation.advanceTo(3'180'000, 3'180'000);
    const auto release = simulation.releaseLane(0, {.songTimeMicros = 3'180'000});
    require(release.hasJudge && release.judge.judgement == Bad &&
                release.judge.Diff == 180'000 && release.gainNoteId == head &&
                release.keysoundGain == 0.0F,
            "late BAD CN/HCN release mutes the head in canonical simulation");

    std::unordered_map<int, bool> lanes;
    RhythmLaneInputController controller(chart.get(), nullptr, lanes, judge);
    const auto legacyHead = controller.pressLane(0, {.songTimeMicros = 1'000'000}).keySoundNote;
    const auto legacyRelease = controller.releaseLane(0, {.songTimeMicros = 3'180'000});
    require(legacyRelease.hasJudge && legacyRelease.judge.judgement == Bad &&
                legacyRelease.gainNote == legacyHead && legacyRelease.keysoundGain == 0.0F,
            "legacy late BAD CN/HCN release mutes the same head");
  }
}

void testBmsonAuthoredReleaseSound() {
  for (int type : {1, 2, 3}) for (long long time : {2'000'000LL, 1'500'000LL}) {
    auto chart = bmsonReleaseFixture(type);
    const auto definition = gameplay::buildGameplayDefinition(*chart, 0);
    require(definition.note(0).wav != definition.note(1).wav &&
                chart->WavTable.at(chart->WavSlices.at(definition.note(1).wav)[0].SourceWav) == "tail.wav",
            "parsed bmson retains distinct head and authored release sound");
    const auto judge = gameplay::CompiledGameplayJudge::from(Judge(1));
    gameplay::GameplaySimulation simulation(definition, {.judge = judge});
    simulation.pressLane(0, {.songTimeMicros = 1'000'000});
    const auto release = simulation.releaseLane(0, {.songTimeMicros = time});
    require(release.hasJudge && release.soundNoteId == 1 &&
                release.replayEvent.noteTimeMicros == 2'000'000 &&
                release.replayEvent.noteId == 1,
            "resolved classic/CN/HCN release sounds its tail even for early BAD/POOR; replay identifies tail");
    require(simulation.releaseLane(0, {.songTimeMicros = time + 1}).soundNoteId ==
                gameplay::kInvalidNoteId,
            "repeated release cannot duplicate the tail sound");
    std::unordered_map<int, bool> lanes;
    RhythmLaneInputController controller(chart.get(), nullptr, lanes, judge);
    controller.pressLane(0, {.songTimeMicros = 1'000'000});
    const auto legacy = controller.releaseLane(0, {.songTimeMicros = time});
    require(legacy.hasJudge && legacy.keySoundNote != nullptr &&
                legacy.keySoundNote->Wav == definition.note(1).wav &&
                legacy.replayEvent.note == legacy.keySoundNote,
            "legacy resolved release carries the authored tail sound and identity");
  }
  auto chart = bmsonReleaseFixture(1);
  const auto definition = gameplay::buildGameplayDefinition(*chart, 0);
  auto rules = gameplay::compileGameplayJudgeRules(GameplayRuleset::Beatoraja, 3);
  rules.normalReleaseMarginMicros = 200'000;
  for (bool recover : {false, true}) {
    gameplay::GameplaySimulation simulation(definition, {
        .judge = gameplay::CompiledGameplayJudge::from(rules)});
    simulation.pressLane(0, {.songTimeMicros = 1'000'000});
    const auto pending = simulation.releaseLane(0, {.songTimeMicros = 1'500'000});
    require(!pending.hasJudge && pending.soundNoteId == gameplay::kInvalidNoteId &&
                pending.replayEvent.judgement == None,
            "deferred release does not play before its deadline");
    if (recover) simulation.pressLane(0, {.songTimeMicros = 1'600'000});
    const auto deadline = simulation.advanceTo(1'700'000, 1'700'000);
    require(deadline.transactions.size() == (recover ? 0 : 1) &&
                (recover || deadline.transactions[0].soundNoteId == 1),
            "deferred failure sounds once at resolution; recovery cancels it");
    const auto completion = simulation.advanceTo(2'000'001, 2'000'001);
    require(std::ranges::count_if(completion.transactions, [](const auto &event) {
              return event.soundNoteId == 1;
            }) == (recover ? 1 : 0),
            "held classic completion sounds once without repeating an earlier failure");
  }
  auto scratch = bmsonReleaseFixture(2, 8);
  const auto scratchDefinition = gameplay::buildGameplayDefinition(*scratch, 0);
  gameplay::GameplaySimulation simulation(scratchDefinition, {
      .judge = gameplay::CompiledGameplayJudge::from(Judge(1))});
  simulation.pressLane(7, {.songTimeMicros = 1'000'000});
  const auto rejected = simulation.releaseLane(7, {.songTimeMicros = 2'000'000});
  require(!rejected.hasJudge && rejected.soundNoteId == gameplay::kInvalidNoteId,
          "rejected scratch lift does not prematurely play the tail");
  const auto backspin = simulation.releaseLane(7, {.songTimeMicros = 2'000'000}, true);
  require(backspin.hasJudge && backspin.soundNoteId == 1,
          "accepted backspin plays the authored tail");
}

void testKeyboardWheelChargeTailsReleaseWithoutReversal() {
  for (const int mode : {24, 48}) {
    const std::vector<int> wheels = mode == 24 ? std::vector<int>{24, 25}
                                              : std::vector<int>{24, 25, 50, 51};
    for (int lane : wheels) for (int lnType : {2, 3}) {
      const std::string input = "{\"version\":\"1.0.0\",\"info\":{\"init_bpm\":120,\"mode_hint\":\"" +
          std::string(mode == 24 ? "keyboard-24k" : "keyboard-24k-double") +
          "\",\"ln_type\":" + std::to_string(lnType) +
          "},\"sound_channels\":[{\"name\":\"wheel.wav\",\"notes\":[{\"x\":" +
          std::to_string(lane + 1) + ",\"y\":480,\"l\":240}]}]}";
      for (const auto ruleset : {GameplayRuleset::LR2, GameplayRuleset::Beatoraja}) {
        bms_parser::Parser parser;
        std::atomic_bool cancelled{false};
        bms_parser::Chart *raw = nullptr;
        parser.Parse(std::vector<unsigned char>(input.begin(), input.end()), &raw,
                     false, false, cancelled, "wheel.bmson");
        std::unique_ptr<bms_parser::Chart> chart(raw);
        require(chart && chart->Meta.TotalNotes == 2, "wheel charge chart parses both endpoints");
        const auto definition = gameplay::buildGameplayDefinition(*chart, 0);
        const auto judge = gameplay::CompiledGameplayJudge::from(
            gameplay::compileGameplayJudgeRules(ruleset, 2, 100, 100,
                CourseJudgementConstraint::None, gameplay::CandidateSelectionMode::LR2,
                mode, 100));
        gameplay::GameplaySimulation simulation(definition, {.judge = judge});
        require(simulation.pressLane(lane, {.songTimeMicros = 1'000'000}).hasJudge,
                "keyboard wheel head is playable");
        const auto release = simulation.releaseLane(lane, {.songTimeMicros = 1'500'000});
        require(release.hasJudge && release.judge.judgement == PGreat &&
                    simulation.noteState(1).played && !simulation.noteState(1).holding,
                "keyboard CN/HCN wheel tail completes on ordinary lane release");
        std::unordered_map<int, bool> pressed;
        RhythmLaneInputController controller(chart.get(), nullptr, pressed, judge);
        require(controller.pressLane(lane, {.songTimeMicros = 1'000'000}).hasJudge,
                "legacy keyboard wheel head is playable");
        const auto legacyRelease = controller.releaseLane(lane, {.songTimeMicros = 1'500'000});
        require(legacyRelease.hasJudge && legacyRelease.judge.judgement == PGreat,
                "legacy keyboard CN/HCN wheel tail completes without reversal");
      }
    }
  }
}

void testChargeScratchRequiresBackspinRelease() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  auto *measure = new bms_parser::Measure();
  addLongNote(*measure, 1'000'000, 1'500'000, 7,
              bms_parser::LongNoteType::ChargeNote);
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(
      definition,
      {.judge = gameplay::CompiledGameplayJudge::from(Judge(1))});
  simulation.pressLane(7, {.songTimeMicros = 1'000'000});
  const auto release = simulation.releaseLane(
      7, {.songTimeMicros = 1'500'000}, false);
  require(!release.hasJudge && simulation.noteState(1).holding,
          "non-backspin scratch lift inside tail windows remains unresolved");
}

int legacyManualKeysoundAt(long long inputMicros, bool markLastDead = false) {
  bms_parser::Chart chart;
  auto *measure = new bms_parser::Measure();
  auto *firstTimeline = addTimeline(*measure, 1'000'000);
  firstTimeline->SetNote(1, new bms_parser::Note(11));
  auto *lastTimeline = addTimeline(*measure, 2'000'000);
  auto *last = new bms_parser::Note(22);
  lastTimeline->SetNote(1, last);
  chart.Measures.push_back(measure);
  if (markLastDead) {
    last->IsPlayed = true;
    last->IsDead = true;
  }
  std::unordered_map<int, bool> lanes;
  RhythmLaneInputController controller(&chart, nullptr, lanes, Judge(1));
  const auto result = controller.pressLane(
      1, {.songTimeMicros = inputMicros,
          .laneBeamTimeMicros = inputMicros});
  return result.keySoundNote == nullptr ? bms_parser::Parser::NoWav
                                        : result.keySoundNote->Wav;
}

int simulationManualKeysoundAt(long long inputMicros,
                               bool expireLaneFirst = false) {
  bms_parser::Chart chart;
  auto *measure = new bms_parser::Measure();
  addTimeline(*measure, 1'000'000)->SetNote(1, new bms_parser::Note(11));
  addTimeline(*measure, 2'000'000)->SetNote(1, new bms_parser::Note(22));
  addTimeline(*measure, 10'000'000)->SetNote(2, new bms_parser::Note(33));
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(
      definition,
      {.judge = gameplay::CompiledGameplayJudge::from(Judge(1))});
  if (expireLaneFirst) {
    (void)simulation.advanceTo(3'000'000, 3'000'000);
    const auto laneNotes = definition.laneNotes(1);
    require(!laneNotes.empty() && simulation.noteState(laneNotes.back()).dead,
            "realtime dead-note fallback fixture expires the last lane note");
  }
  const auto result = simulation.pressLane(
      1, {.songTimeMicros = inputMicros,
          .laneBeamTimeMicros = inputMicros});
  return result.soundNoteId == gameplay::kInvalidNoteId
             ? bms_parser::Parser::NoWav
             : definition.keysoundSource(result.soundNoteId).wav;
}

void testManualKeysoundFallbackMatchesAcrossAuthorities() {
  for (const auto [inputMicros, expectedWav] : {
           std::pair{0LL, 11},
           std::pair{1'000'000LL, 11},
           std::pair{1'100'000LL, 11},
           std::pair{1'490'000LL, 22},
           std::pair{3'000'000LL, 22},
       }) {
    require(legacyManualKeysoundAt(inputMicros) == expectedWav &&
                simulationManualKeysoundAt(inputMicros) == expectedWav,
            "legacy and realtime select the same next-or-last keysound");
  }
  require(legacyManualKeysoundAt(3'000'000, true) == 22 &&
              simulationManualKeysoundAt(3'000'000, true) == 22,
          "the last pressed or dead note remains a fallback source");
}

void testInvisibleNotesChangeManualKeysoundWithoutJudgement() {
  bms_parser::Chart chart;
  chart.Meta.TotalNotes = 1;
  auto *measure = new bms_parser::Measure();
  addTimeline(*measure, 1'000'000)
      ->SetNote(1, new bms_parser::Note(11));
  auto *invisibleTimeline = addTimeline(*measure, 2'000'000);
  auto *invisible = new bms_parser::Note(77);
  invisibleTimeline->SetInvisibleNote(1, invisible);
  chart.Measures.push_back(measure);

  std::unordered_map<int, bool> lanes;
  RhythmLaneInputController legacy(&chart, nullptr, lanes, Judge(1));
  const auto legacyResult = legacy.pressLane(
      1, {.songTimeMicros = 2'000'000,
          .laneBeamTimeMicros = 2'000'000});
  require(legacyResult.note == nullptr && !legacyResult.hasJudge &&
              legacyResult.keySoundNote == invisible,
          "legacy lookup honors an invisible keysound without judging it");

  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  const auto keysounds = definition.laneKeysoundNotes(1);
  gameplay::GameplaySimulation simulation(
      definition,
      {.judge = gameplay::CompiledGameplayJudge::from(Judge(1))});
  const auto realtimeResult = simulation.pressLane(
      1, {.songTimeMicros = 2'000'000,
          .laneBeamTimeMicros = 2'000'000});
  require(definition.noteCount() == 1 &&
              definition.keysoundSourceCount() == 2 &&
              definition.laneNotes(1).size() == 1 && keysounds.size() == 2 &&
              realtimeResult.noteId == gameplay::kInvalidNoteId &&
              !realtimeResult.hasJudge &&
              realtimeResult.soundNoteId == keysounds.back() &&
              definition.keysoundSource(realtimeResult.soundNoteId).wav == 77,
          "realtime lookup compiles invisible keysounds outside judgement "
          "identities");
}

void testFallbackTieAndNoWavDoNotSkipSelection() {
  bms_parser::Chart chart;
  auto *measure = new bms_parser::Measure();
  addTimeline(*measure, 2'000'000)
      ->SetNote(1, new bms_parser::Note(41));
  addTimeline(*measure, 2'000'000)
      ->SetNote(2, new bms_parser::Note(bms_parser::Parser::NoWav));
  addTimeline(*measure, 3'000'000)
      ->SetNote(2, new bms_parser::Note(42));
  chart.Measures.push_back(measure);

  std::unordered_map<int, bool> lanes;
  RhythmLaneInputController legacy(&chart, nullptr, lanes, Judge(1));
  const auto oldResult = legacy.pressLane(
      2, 1, {.songTimeMicros = 1'000'000,
             .laneBeamTimeMicros = 1'000'000});
  require(oldResult.keySoundNote != nullptr &&
              oldResult.keySoundNote->Lane == 2 &&
              oldResult.keySoundNote->Wav == bms_parser::Parser::NoWav,
          "main-lane equal-time NoWav is selected without skipping");

  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(
      definition,
      {.judge = gameplay::CompiledGameplayJudge::from(Judge(1))});
  const auto newResult = simulation.pressLane(
      2, 1, {.songTimeMicros = 1'000'000,
             .laneBeamTimeMicros = 1'000'000});
  require(newResult.soundNoteId != gameplay::kInvalidNoteId &&
              definition.note(newResult.soundNoteId).lane == 2 &&
              definition.note(newResult.soundNoteId).wav ==
                  bms_parser::Parser::NoWav,
          "realtime keeps the same main-lane NoWav selection");
}

void testLongTailIsNotAManualPressKeysound() {
  bms_parser::Chart chart;
  auto *measure = new bms_parser::Measure();
  auto *head = addLongNote(*measure, 1'000'000, 2'000'000, 1,
                           bms_parser::LongNoteType::ChargeNote);
  head->Wav = 51;
  head->Tail->Wav = 52;
  chart.Measures.push_back(measure);

  std::unordered_map<int, bool> lanes;
  RhythmLaneInputController legacy(&chart, nullptr, lanes, Judge(1));
  const auto oldResult = legacy.pressLane(
      1, {.songTimeMicros = 2'000'000,
          .laneBeamTimeMicros = 2'000'000});
  require(oldResult.note == nullptr && oldResult.keySoundNote == head,
          "legacy skips a judgeable long tail and falls back to its head");

  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(
      definition,
      {.judge = gameplay::CompiledGameplayJudge::from(Judge(1))});
  const auto newResult = simulation.pressLane(
      1, {.songTimeMicros = 2'000'000,
          .laneBeamTimeMicros = 2'000'000});
  require(newResult.noteId == gameplay::kInvalidNoteId &&
              newResult.soundNoteId != gameplay::kInvalidNoteId &&
              definition.note(newResult.soundNoteId).kind ==
                  gameplay::NoteKind::LongHead,
          "realtime press fallback excludes the long tail");
}

void testPreparationTransactionsOnlyChangeLaneReplayVisualAndSound() {
  bms_parser::Chart chart;
  chart.Meta.TotalNotes = 1;
  auto *measure = new bms_parser::Measure();
  addTimeline(*measure, 1'000'000)->SetNote(1, new bms_parser::Note(61));
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(
      definition,
      {.judge = gameplay::CompiledGameplayJudge::from(Judge(1))});
  const auto before = simulation.snapshot();
  const gameplay::GameplayInputContext preparation{
      .songTimeMicros = 900'000,
      .laneBeamTimeMicros = 90,
      .inputDelayMicros = 12'345,
  };

  const auto preview =
      simulation.previewPreparationPressSoundNote(1, 1, preparation);
  const auto press =
      simulation.pressLaneForPreparation(1, 1, preparation);
  require(preview == press.soundNoteId &&
              press.soundNoteId != gameplay::kInvalidNoteId &&
              press.noteId == gameplay::kInvalidNoteId && !press.hasJudge &&
              press.hasLaneVisual &&
              press.laneVisual.action == gameplay::LaneVisualAction::Press &&
              press.laneVisual.songTimeMicros == 887'655 &&
              press.hasReplayEvent && simulation.lanePressed(1),
          "preparation press publishes sound, lane visual, replay, and held "
          "state only");
  require(!simulation.noteState(0).played &&
              !simulation.noteState(0).dead &&
              sameAttemptSnapshot(before, simulation.snapshot()),
          "preparation press does not resolve gameplay state");

  const auto duplicate =
      simulation.pressLaneForPreparation(1, 1, preparation);
  require(duplicate.soundNoteId == gameplay::kInvalidNoteId &&
              !duplicate.hasLaneVisual && !duplicate.hasReplayEvent,
          "a held preparation lane rejects duplicate presses");

  const auto activeWhileHeld =
      simulation.pressLane(1, {.songTimeMicros = 1'000'000,
                               .laneBeamTimeMicros = 100});
  require(activeWhileHeld.noteId == gameplay::kInvalidNoteId &&
              !simulation.noteState(0).played,
          "a key held through activation cannot judge automatically");

  const auto release = simulation.releaseLaneForPreparation(
      1, {.songTimeMicros = 1'010'000,
          .laneBeamTimeMicros = 101,
          .inputDelayMicros = 12'345});
  require(release.hasLaneVisual &&
              release.laneVisual.action ==
                  gameplay::LaneVisualAction::Release &&
              release.laneVisual.songTimeMicros == 997'655 &&
              release.hasReplayEvent && !release.hasJudge &&
              !simulation.lanePressed(1),
          "preparation release clears the held lane without judgement");

  const auto activeAfterRelease =
      simulation.pressLane(1, {.songTimeMicros = 1'020'000,
                               .laneBeamTimeMicros = 102});
  require(activeAfterRelease.noteId != gameplay::kInvalidNoteId &&
              activeAfterRelease.hasJudge &&
              simulation.noteState(activeAfterRelease.noteId).played,
          "release and repress after activation follows ordinary judgement");
}

void testLegacyPreparationControllerCommitsSoundAndHeldStateOnly() {
  bms_parser::Chart chart;
  auto *measure = new bms_parser::Measure();
  auto *timeline = addTimeline(*measure, 1'000'000);
  auto *note = new bms_parser::Note(71);
  timeline->SetNote(1, note);
  chart.Measures.push_back(measure);
  std::unordered_map<int, bool> lanes;
  RhythmLaneInputController controller(&chart, nullptr, lanes, Judge(1));

  const RhythmLaneInputController::InputContext preparation{
      .songTimeMicros = 900'000,
      .laneBeamTimeMicros = 90,
  };
  const auto press =
      controller.pressLaneForPreparation(1, 1, preparation);
  require(press.note == nullptr && press.keySoundNote == note &&
              !press.hasJudge && press.hasReplayEvent && lanes.at(1) &&
              !note->IsPlayed && !note->IsDead,
          "legacy preparation press commits sound, replay, and held state "
          "without judgement");

  const auto release =
      controller.releaseLaneForPreparation(1, preparation);
  require(release.note == nullptr && release.keySoundNote == nullptr &&
              !release.hasJudge && release.hasReplayEvent && !lanes.at(1) &&
              !note->IsPlayed && !note->IsDead,
          "legacy preparation release clears held state without note "
          "mutation");
}

void testLaneControllerEmitsOnlyLanePresentationEvents() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  auto *measure = new bms_parser::Measure();
  addTimeline(*measure, 1'000'000)->SetNote(
      1, new bms_parser::Note(72));
  chart.Measures.push_back(measure);

  std::unordered_map<int, bool> lanes;
  RecordingPresentationEvents events;
  RhythmLaneInputController controller(&chart, &events, lanes, Judge(1));
  const RhythmLaneInputController::InputContext context{
      .songTimeMicros = 1'000'000,
      .laneBeamTimeMicros = 321,
  };

  (void)controller.pressLane(1, context);
  (void)controller.releaseLane(1, context);

  require(events.pressCount == 1 && events.releaseCount == 1 &&
              events.judgeCount == 0 && events.lastLane == 1 &&
              events.lastEventMicros == 321,
          "lane controller emits one press and release but no judge event");
}

struct NoteIdentity {
  bool present = false;
  int lane = -1;
  long long timingMicros = -1;
  int wav = 0;
  gameplay::NoteKind kind = gameplay::NoteKind::Normal;
  gameplay::LongNoteRule longNoteRule = gameplay::LongNoteRule::None;

  bool operator==(const NoteIdentity &) const = default;
};

gameplay::LongNoteRule
oldLongNoteRule(const bms_parser::LongNote *longNote) {
  if (longNote == nullptr) {
    return gameplay::LongNoteRule::None;
  }
  switch (longNote->GetType()) {
  case bms_parser::LongNoteType::ChargeNote:
    return gameplay::LongNoteRule::Charge;
  case bms_parser::LongNoteType::HellChargeNote:
    return gameplay::LongNoteRule::HellCharge;
  case bms_parser::LongNoteType::Undefined:
  case bms_parser::LongNoteType::LongNote:
    return gameplay::LongNoteRule::Classic;
  }
  return gameplay::LongNoteRule::Classic;
}

NoteIdentity oldNoteIdentity(const bms_parser::Note *note) {
  if (note == nullptr) {
    return {};
  }
  gameplay::NoteKind kind = gameplay::NoteKind::Normal;
  const auto *longNote = dynamic_cast<const bms_parser::LongNote *>(note);
  if (dynamic_cast<const bms_parser::LandmineNote *>(note) != nullptr) {
    kind = gameplay::NoteKind::Landmine;
  } else if (longNote != nullptr) {
    kind = longNote->IsTail() ? gameplay::NoteKind::LongTail
                              : gameplay::NoteKind::LongHead;
  }
  return {
      .present = true,
      .lane = note->Lane,
      .timingMicros = note->Timeline == nullptr ? -1 : note->Timeline->Timing,
      .wav = note->Wav,
      .kind = kind,
      .longNoteRule = oldLongNoteRule(longNote),
  };
}

NoteIdentity newNoteIdentity(const gameplay::GameplayDefinition &definition,
                             gameplay::NoteId id) {
  if (id == gameplay::kInvalidNoteId) {
    return {};
  }
  const auto &note = definition.note(id);
  return {
      .present = true,
      .lane = note.lane,
      .timingMicros = note.timingMicros,
      .wav = note.wav,
      .kind = note.kind,
      .longNoteRule = note.longNoteRule,
  };
}

struct JudgeSummary {
  bool present = false;
  Judgement judgement = None;
  long long diffMicros = 0;

  bool operator==(const JudgeSummary &) const = default;
};

enum class ReplayActionSummary { Press, Release, Miss, Mine, Gauge, MultiBad };

ReplayActionSummary replayActionSummary(ReplayEventAction action) {
  switch (action) {
  case ReplayEventAction::Press:
    return ReplayActionSummary::Press;
  case ReplayEventAction::Release:
    return ReplayActionSummary::Release;
  case ReplayEventAction::Miss:
    return ReplayActionSummary::Miss;
  case ReplayEventAction::Mine:
    return ReplayActionSummary::Mine;
  case ReplayEventAction::Gauge:
    return ReplayActionSummary::Gauge;
  case ReplayEventAction::MultiBad:
    return ReplayActionSummary::MultiBad;
  }
  return ReplayActionSummary::Press;
}

ReplayActionSummary
replayActionSummary(gameplay::GameplayReplayAction action) {
  switch (action) {
  case gameplay::GameplayReplayAction::Press:
    return ReplayActionSummary::Press;
  case gameplay::GameplayReplayAction::Release:
    return ReplayActionSummary::Release;
  case gameplay::GameplayReplayAction::Miss:
    return ReplayActionSummary::Miss;
  case gameplay::GameplayReplayAction::Mine:
    return ReplayActionSummary::Mine;
  case gameplay::GameplayReplayAction::Gauge:
    return ReplayActionSummary::Gauge;
  case gameplay::GameplayReplayAction::MultiBad:
    return ReplayActionSummary::MultiBad;
  }
  return ReplayActionSummary::Press;
}

struct ReplaySummary {
  bool present = false;
  ReplayActionSummary action = ReplayActionSummary::Press;
  int lane = -1;
  NoteIdentity note;
  long long noteTimeMicros = -1;
  long long songTimeMicros = 0;
  long long judgeTimeMicros = 0;
  Judgement judgement = None;
  long long diffMicros = 0;

  bool operator==(const ReplaySummary &) const = default;
};

ReplaySummary oldReplaySummary(
    bool present,
    const RhythmLaneInputController::ReplayEventResult &replay) {
  if (!present) {
    return {};
  }
  const auto note = oldNoteIdentity(replay.note);
  return {
      .present = true,
      .action = replayActionSummary(replay.action),
      .lane = replay.lane,
      .note = note,
      .noteTimeMicros = note.timingMicros,
      .songTimeMicros = replay.songTimeMicros,
      .judgeTimeMicros = replay.judgeTimeMicros,
      .judgement = replay.judge.judgement,
      .diffMicros = replay.judge.Diff,
  };
}

ReplaySummary newReplaySummary(
    bool present, const gameplay::GameplayReplayEvent &replay,
    const gameplay::GameplayDefinition &definition) {
  if (!present) {
    return {};
  }
  return {
      .present = true,
      .action = replayActionSummary(replay.action),
      .lane = replay.lane,
      .note = newNoteIdentity(definition, replay.noteId),
      .noteTimeMicros = replay.noteTimeMicros,
      .songTimeMicros = replay.songTimeMicros,
      .judgeTimeMicros = replay.judgeTimeMicros,
      .judgement = replay.judgement,
      .diffMicros = replay.diffMicros,
  };
}

struct PressSummary {
  NoteIdentity selected;
  NoteIdentity sound;
  JudgeSummary judge;
  ReplaySummary replay;

  bool operator==(const PressSummary &) const = default;
};

struct EmptyLaneTransactionSummary {
  PressSummary press;
  bool pressedAfterPress = false;
  PressSummary release;
  bool pressedAfterRelease = false;

  bool operator==(const EmptyLaneTransactionSummary &) const = default;
};

EmptyLaneTransactionSummary oldEmptyLaneTransactions() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 5;
  std::unordered_map<int, bool> lanes;
  RhythmLaneInputController controller(&chart, nullptr, lanes, Judge(1));
  const auto press = controller.pressLane(
      3, {.songTimeMicros = 1'000'000,
          .laneBeamTimeMicros = 2'000'000});
  const bool pressedAfterPress = lanes.at(3);
  const auto release = controller.releaseLane(
      3, {.songTimeMicros = 1'100'000,
          .laneBeamTimeMicros = 2'100'000});
  return {
      .press = {
          .selected = oldNoteIdentity(press.note),
          .sound = oldNoteIdentity(press.keySoundNote),
          .judge = {.present = press.hasJudge,
                    .judgement = press.judge.judgement,
                    .diffMicros = press.judge.Diff},
          .replay = oldReplaySummary(press.hasReplayEvent, press.replayEvent),
      },
      .pressedAfterPress = pressedAfterPress,
      .release = {
          .selected = oldNoteIdentity(release.note),
          .sound = oldNoteIdentity(release.keySoundNote),
          .judge = {.present = release.hasJudge,
                    .judgement = release.judge.judgement,
                    .diffMicros = release.judge.Diff},
          .replay =
              oldReplaySummary(release.hasReplayEvent, release.replayEvent),
      },
      .pressedAfterRelease = lanes.at(3),
  };
}

EmptyLaneTransactionSummary newEmptyLaneTransactions() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 5;
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(
      definition,
      {.judge = gameplay::CompiledGameplayJudge::from(Judge(1))});
  const auto press = simulation.pressLane(
      3, {.songTimeMicros = 1'000'000,
          .laneBeamTimeMicros = 2'000'000});
  const bool pressedAfterPress = simulation.lanePressed(3);
  const auto release = simulation.releaseLane(
      3, {.songTimeMicros = 1'100'000,
          .laneBeamTimeMicros = 2'100'000});
  return {
      .press = {
          .selected = newNoteIdentity(definition, press.noteId),
          .sound = newNoteIdentity(definition, press.soundNoteId),
          .judge = {.present = press.hasJudge,
                    .judgement = press.judge.judgement,
                    .diffMicros = press.judge.Diff},
          .replay = newReplaySummary(press.hasReplayEvent, press.replayEvent,
                                     definition),
      },
      .pressedAfterPress = pressedAfterPress,
      .release = {
          .selected = newNoteIdentity(definition, release.noteId),
          .sound = newNoteIdentity(definition, release.soundNoteId),
          .judge = {.present = release.hasJudge,
                    .judgement = release.judge.judgement,
                    .diffMicros = release.judge.Diff},
          .replay = newReplaySummary(release.hasReplayEvent,
                                     release.replayEvent, definition),
      },
      .pressedAfterRelease = simulation.lanePressed(3),
  };
}

void testEmptyValidLaneMatchesCurrentController() {
  require(oldEmptyLaneTransactions() == newEmptyLaneTransactions(),
          "empty valid lane transactions match the current controller");
}

PressSummary oldPress(long long diffMicros,
                      AppSettings::NotePriorityMode priority) {
  bms_parser::Chart chart;
  auto *measure = new bms_parser::Measure();
  auto *timeline = addTimeline(*measure, 1'000'000);
  timeline->SetNote(1, new bms_parser::Note(5));
  chart.Measures.push_back(measure);
  std::unordered_map<int, bool> lanes{{1, false}};
  RhythmLaneInputController controller(&chart, nullptr, lanes, Judge(1));
  const auto result = controller.pressLane(
      1, {.songTimeMicros = 1'000'000 + diffMicros,
          .laneBeamTimeMicros = 2'000'000,
          .notePriorityMode = priority});
  return {
      .selected = oldNoteIdentity(result.note),
      .sound = oldNoteIdentity(result.keySoundNote),
      .judge = {.present = result.hasJudge,
                .judgement = result.judge.judgement,
                .diffMicros = result.judge.Diff},
      .replay = oldReplaySummary(result.hasReplayEvent, result.replayEvent),
  };
}

PressSummary newPress(long long diffMicros,
                      AppSettings::NotePriorityMode priority) {
  bms_parser::Chart chart;
  auto *measure = new bms_parser::Measure();
  auto *timeline = addTimeline(*measure, 1'000'000);
  timeline->SetNote(1, new bms_parser::Note(5));
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(
      definition,
      {.judge = gameplay::CompiledGameplayJudge::from(Judge(1)),
       .notePriorityMode = priority});
  const auto result = simulation.pressLane(
      1, {.songTimeMicros = 1'000'000 + diffMicros,
          .laneBeamTimeMicros = 2'000'000});
  PressSummary summary{
      .selected = newNoteIdentity(definition, result.noteId),
      .sound = newNoteIdentity(definition, result.soundNoteId),
      .judge = {.present = result.hasJudge,
                .judgement = result.judge.judgement,
                .diffMicros = result.judge.Diff},
      .replay =
          newReplaySummary(result.hasReplayEvent, result.replayEvent,
                           definition),
  };
  return summary;
}

PressSummary oldTwoLaneEqualTimePress(
    AppSettings::NotePriorityMode priority) {
  bms_parser::Chart chart;
  auto *measure = new bms_parser::Measure();
  auto *timeline = addTimeline(*measure, 1'000'000);
  timeline->SetNote(1, new bms_parser::Note(1));
  timeline->SetNote(2, new bms_parser::Note(2));
  chart.Measures.push_back(measure);
  std::unordered_map<int, bool> lanes{{1, false}, {2, false}};
  RhythmLaneInputController controller(&chart, nullptr, lanes, Judge(1));
  const auto result = controller.pressLane(
      2, 1, {.songTimeMicros = 1'100'000,
             .laneBeamTimeMicros = 2'000'000,
             .notePriorityMode = priority});
  return {
      .selected = oldNoteIdentity(result.note),
      .sound = oldNoteIdentity(result.keySoundNote),
      .judge = {.present = result.hasJudge,
                .judgement = result.judge.judgement,
                .diffMicros = result.judge.Diff},
      .replay = oldReplaySummary(result.hasReplayEvent, result.replayEvent),
  };
}

PressSummary newTwoLaneEqualTimePress(
    AppSettings::NotePriorityMode priority) {
  bms_parser::Chart chart;
  auto *measure = new bms_parser::Measure();
  auto *timeline = addTimeline(*measure, 1'000'000);
  timeline->SetNote(1, new bms_parser::Note(1));
  timeline->SetNote(2, new bms_parser::Note(2));
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(
      definition,
      {.judge = gameplay::CompiledGameplayJudge::from(Judge(1)),
       .notePriorityMode = priority});
  const auto result = simulation.pressLane(
      2, 1, {.songTimeMicros = 1'100'000,
             .laneBeamTimeMicros = 2'000'000});
  return {
      .selected = newNoteIdentity(definition, result.noteId),
      .sound = newNoteIdentity(definition, result.soundNoteId),
      .judge = {.present = result.hasJudge,
                .judgement = result.judge.judgement,
                .diffMicros = result.judge.Diff},
      .replay = newReplaySummary(result.hasReplayEvent, result.replayEvent,
                                 definition),
  };
}

void testTwoLaneEqualTimePressMatchesCurrentController() {
  for (const auto priority : {
           AppSettings::NotePriorityMode::Lowest,
           AppSettings::NotePriorityMode::Duration,
           AppSettings::NotePriorityMode::Combo,
           AppSettings::NotePriorityMode::Score}) {
    const auto oldResult = oldTwoLaneEqualTimePress(priority);
    const auto newResult = newTwoLaneEqualTimePress(priority);
    require(oldResult == newResult,
            "equal-time two-lane press matches current controller outcome");
  }
}

void testParitySummaryDetectsPerturbedIdentityAndPayload() {
  const auto baseline =
      oldPress(0, AppSettings::NotePriorityMode::Lowest);

  auto wrongIdentity = baseline;
  ++wrongIdentity.selected.wav;
  require(wrongIdentity != baseline,
          "parity summary detects a perturbed selected-note identity");

  auto wrongSound = baseline;
  ++wrongSound.sound.timingMicros;
  require(wrongSound != baseline,
          "parity summary detects a perturbed sound-note identity");

  auto wrongJudge = baseline;
  ++wrongJudge.judge.diffMicros;
  require(wrongJudge != baseline,
          "parity summary detects a perturbed JudgeResult diff");

  auto wrongReplay = baseline;
  ++wrongReplay.replay.lane;
  require(wrongReplay != baseline,
          "parity summary detects a perturbed replay payload");
}

void testCurrentPressParityMatrix() {
  for (const auto priority : {
           AppSettings::NotePriorityMode::Lowest,
           AppSettings::NotePriorityMode::Duration,
           AppSettings::NotePriorityMode::Combo,
           AppSettings::NotePriorityMode::Score}) {
    for (const long long diff : {-500'001LL, -500'000LL, -30'000LL, 0LL,
                                 30'000LL, 420'000LL, 420'001LL}) {
      const auto oldResult = oldPress(diff, priority);
      const auto newResult = newPress(diff, priority);
      require(oldResult == newResult,
              "new press transaction matches current controller outcome");
    }
  }
}

struct ReleaseSummary {
  NoteIdentity selected;
  NoteIdentity sound;
  JudgeSummary judge;
  ReplaySummary replay;
  bool headHolding = false;
  bool tailHolding = false;

  bool operator==(const ReleaseSummary &) const = default;
};

ReleaseSummary oldRelease(bms_parser::LongNoteType type, int lane,
                          bool isBackSpin, long long diffMicros) {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  auto *measure = new bms_parser::Measure();
  auto *head = addLongNote(*measure, 1'000'000, 1'500'000, lane, type);
  chart.Measures.push_back(measure);
  std::unordered_map<int, bool> lanes;
  RhythmLaneInputController controller(&chart, nullptr, lanes, Judge(1));
  head->Press(1'000'000);
  lanes[lane] = true;
  const auto result = controller.releaseLane(
      lane, {.songTimeMicros = 1'500'000 + diffMicros,
             .laneBeamTimeMicros = 2'000'000},
      isBackSpin);
  return {
      .selected = oldNoteIdentity(result.note),
      .sound = oldNoteIdentity(result.keySoundNote),
      .judge = {.present = result.hasJudge,
                .judgement = result.judge.judgement,
                .diffMicros = result.judge.Diff},
      .replay = oldReplaySummary(result.hasReplayEvent, result.replayEvent),
      .headHolding = head->IsHolding,
      .tailHolding = head->Tail->IsHolding,
  };
}

ReleaseSummary newRelease(bms_parser::LongNoteType type, int lane,
                          bool isBackSpin, long long diffMicros) {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  auto *measure = new bms_parser::Measure();
  addLongNote(*measure, 1'000'000, 1'500'000, lane, type);
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(
      definition,
      {.judge = gameplay::CompiledGameplayJudge::from(Judge(1))});
  const auto press = simulation.pressLane(
      lane, {.songTimeMicros = 1'000'000,
             .laneBeamTimeMicros = 1'500'000});
  const auto tailId = definition.note(press.noteId).pairId;
  const auto result = simulation.releaseLane(
      lane, {.songTimeMicros = 1'500'000 + diffMicros,
             .laneBeamTimeMicros = 2'000'000},
      isBackSpin);
  return {
      .selected = newNoteIdentity(definition, result.noteId),
      .sound = newNoteIdentity(definition, result.soundNoteId),
      .judge = {.present = result.hasJudge,
                .judgement = result.judge.judgement,
                .diffMicros = result.judge.Diff},
      .replay =
          newReplaySummary(result.hasReplayEvent, result.replayEvent,
                           definition),
      .headHolding = simulation.noteState(press.noteId).holding,
      .tailHolding = simulation.noteState(tailId).holding,
  };
}

void testCurrentReleaseParityMatrix() {
  struct ReleaseCase {
    bms_parser::LongNoteType type;
    int lane;
    bool isBackSpin;
    long long diffMicros;
  };
  for (const auto &entry : {
           ReleaseCase{bms_parser::LongNoteType::LongNote, 1, false, -30'000},
           ReleaseCase{bms_parser::LongNoteType::LongNote, 1, false, 0},
           ReleaseCase{bms_parser::LongNoteType::ChargeNote, 1, false, 30'000},
           ReleaseCase{bms_parser::LongNoteType::HellChargeNote, 1, false, 0},
           ReleaseCase{bms_parser::LongNoteType::ChargeNote, 7, false, 0},
           ReleaseCase{bms_parser::LongNoteType::ChargeNote, 7, true, 0}}) {
    const auto oldResult =
        oldRelease(entry.type, entry.lane, entry.isBackSpin, entry.diffMicros);
    const auto newResult =
        newRelease(entry.type, entry.lane, entry.isBackSpin, entry.diffMicros);
    require(oldResult == newResult,
            "new release transaction matches current controller outcome");
  }
}

gameplay::CompiledGameplayJudge lr2Judge(int rank = 2) {
  return gameplay::CompiledGameplayJudge::from(
      gameplay::compileGameplayJudgeRules(GameplayRuleset::LR2, rank));
}

void testSharedNoteRoleClassification() {
  using gameplay::NoteJudgeRole;
  using gameplay::NoteKind;
  const std::array immutableCases{
      std::pair{gameplay::NoteDefinition{.kind = NoteKind::Normal},
                NoteJudgeRole::Normal},
      std::pair{gameplay::NoteDefinition{.kind = NoteKind::Normal,
                                         .scratchLane = true},
                NoteJudgeRole::Scratch},
      std::pair{gameplay::NoteDefinition{.kind = NoteKind::LongHead},
                NoteJudgeRole::LongNoteHead},
      std::pair{gameplay::NoteDefinition{.kind = NoteKind::LongHead,
                                         .scratchLane = true},
                NoteJudgeRole::LongScratchHead},
      std::pair{gameplay::NoteDefinition{.kind = NoteKind::LongTail},
                NoteJudgeRole::LongNoteTail},
      std::pair{gameplay::NoteDefinition{.kind = NoteKind::LongTail,
                                         .scratchLane = true},
                NoteJudgeRole::LongScratchTail},
  };
  for (const auto &[note, expected] : immutableCases) {
    require(gameplay::judgeRoleFor(note) == expected,
            "immutable notes use the shared judge-role classifier");
  }

  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  auto *measure = new bms_parser::Measure();
  auto *normalTimeline = addTimeline(*measure, 100);
  auto *normal = new bms_parser::Note(1);
  normalTimeline->SetNote(1, normal);
  auto *scratchTimeline = addTimeline(*measure, 200);
  auto *scratch = new bms_parser::Note(2);
  scratchTimeline->SetNote(7, scratch);
  auto *normalLong = addLongNote(*measure, 300, 400, 1,
                                 bms_parser::LongNoteType::LongNote);
  auto *scratchLong = addLongNote(*measure, 500, 600, 7,
                                  bms_parser::LongNoteType::ChargeNote);
  chart.Measures.push_back(measure);
  require(gameplay::judgeRoleFor(normal, chart.Meta, 0) ==
                  NoteJudgeRole::Normal &&
              gameplay::judgeRoleFor(scratch, chart.Meta, 0) ==
                  NoteJudgeRole::Scratch &&
              gameplay::judgeRoleFor(normalLong, chart.Meta, 0) ==
                  NoteJudgeRole::LongNoteHead &&
              gameplay::judgeRoleFor(normalLong->Tail, chart.Meta, 0) ==
                  NoteJudgeRole::LongNoteTail &&
              gameplay::judgeRoleFor(scratchLong, chart.Meta, 0) ==
                  NoteJudgeRole::LongScratchHead &&
              gameplay::judgeRoleFor(scratchLong->Tail, chart.Meta, 0) ==
                  NoteJudgeRole::LongScratchTail,
          "parser notes use the same six judge roles");
}

void testLr2CandidateFilterGoldenClusters() {
  using gameplay::JudgeCandidateDescriptor;
  const gameplay::JudgeWindowSet windows{.windows = {{{PGreat, -18, 18},
      {Great, -40, 40}, {Good, -100, 100}, {Bad, -200, 200}, {Kpoor, -1000, 0}}}};
  std::array<std::size_t, 8> multiBad{};

  const std::array selectedGood{
      JudgeCandidateDescriptor{.sourceIndex = 10,
                               .timingMicros = 800,
                               .judge = JudgeResult(Bad, 200)},
      JudgeCandidateDescriptor{.sourceIndex = 11,
                               .timingMicros = 950,
                               .judge = JudgeResult(Good, 50)},
      JudgeCandidateDescriptor{.sourceIndex = 12,
                               .timingMicros = 1150,
                               .judge = JudgeResult(Bad, -150)},
  };
  auto resolution = gameplay::resolveLr2Candidates(selectedGood, multiBad, windows);
  require(resolution.selectedSourceIndex == 11 &&
              resolution.multiBadCount == 1 && multiBad[0] == 10,
          "LR2 Combo selection keeps preceding late BAD before selected GOOD");

  const std::array selectedBad{
      JudgeCandidateDescriptor{.sourceIndex = 20,
                               .timingMicros = 820,
                               .judge = JudgeResult(Bad, 180)},
      JudgeCandidateDescriptor{.sourceIndex = 21,
                               .timingMicros = 850,
                               .judge = JudgeResult(Bad, 150)},
      JudgeCandidateDescriptor{.sourceIndex = 22,
                               .timingMicros = 1150,
                               .judge = JudgeResult(Bad, -150)},
  };
  resolution = gameplay::resolveLr2Candidates(selectedBad, multiBad, windows);
  require(resolution.selectedSourceIndex == 21 &&
              resolution.multiBadCount == 2 && multiBad[0] == 20 &&
              multiBad[1] == 22,
          "a selected LR2 BAD keeps both sorted surrounding multi-BAD notes");

  const std::array precedingLongNote{
      JudgeCandidateDescriptor{.sourceIndex = 30,
                               .timingMicros = 800,
                               .longNoteHead = true,
                               .judge = JudgeResult(Bad, 200)},
      JudgeCandidateDescriptor{.sourceIndex = 31,
                               .timingMicros = 950,
                               .judge = JudgeResult(Good, 50)},
  };
  resolution = gameplay::resolveLr2Candidates(precedingLongNote, multiBad, windows);
  require(resolution.selectedSourceIndex == 31 &&
              resolution.multiBadCount == 0,
          "leading LR2 long-note heads are removed from multi-BAD");

  const std::array unsorted{
      JudgeCandidateDescriptor{.sourceIndex = 75, .timingMicros = 1000,
                               .judge = JudgeResult(Bad, 150)},
      JudgeCandidateDescriptor{.sourceIndex = 81, .timingMicros = 1300,
                               .judge = JudgeResult(Bad, -150)},
      JudgeCandidateDescriptor{.sourceIndex = 24, .timingMicros = 950,
                               .judge = JudgeResult(Bad, 200)},
      JudgeCandidateDescriptor{.sourceIndex = 9, .timingMicros = 1300,
                               .judge = JudgeResult(Bad, -150)},
  };
  resolution = gameplay::resolveLr2Candidates(
      unsorted, multiBad, windows, gameplay::CandidateSelectionMode::Lowest);
  require(resolution.selectedSourceIndex == 75 && resolution.multiBadCount == 3 &&
              multiBad[0] == 24 && multiBad[1] == 9 && multiBad[2] == 81,
          "multi-BAD orders sparse source IDs by timing, then ID on ties");
  resolution = gameplay::resolveLr2Candidates(
      unsorted, std::span(multiBad).first(2), windows, gameplay::CandidateSelectionMode::Lowest);
  require(resolution.multiBadCount == 2 && multiBad[0] == 24 && multiBad[1] == 81,
          "bounded scratch admits candidates in scan order before sorting");

  const std::array extremeDiffs{
      JudgeCandidateDescriptor{.sourceIndex = 5, .judge = JudgeResult(Bad, INT64_MIN)},
      JudgeCandidateDescriptor{.sourceIndex = 6, .judge = JudgeResult(Bad, INT64_MAX)},
  };
  resolution = gameplay::resolveLr2Candidates(
      extremeDiffs, multiBad, windows, gameplay::CandidateSelectionMode::Duration);
  require(resolution.selectedSourceIndex == 6,
          "duration priority compares INT64_MIN without overflowing its magnitude");
}

void testLr2RepeatedKpoorAndStrictAutomaticPoor() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 5;
  chart.Meta.TotalNotes = 1;
  auto *measure = new bms_parser::Measure();
  addTimeline(*measure, 1'000'000)->SetNote(1, new bms_parser::Note(1));
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(definition, {.judge = lr2Judge()});

  const auto first =
      simulation.pressLane(1, {.songTimeMicros = 100'000});
  require(first.transactions.size() == 1 && first.hasJudge &&
              first.judge.judgement == Kpoor &&
              !simulation.noteState(0).played &&
              !simulation.noteState(0).dead && simulation.snapshot().combo == 0 &&
              simulation.snapshot().comboBreak == 0,
          "early LR2 press emits KPoor without consuming the note or combo");
  simulation.releaseLane(1, {.songTimeMicros = 100'001});
  const auto second =
      simulation.pressLane(1, {.songTimeMicros = 500'000});
  require(second.transactions.size() == 1 && second.hasJudge &&
              second.judge.judgement == Kpoor &&
              simulation.snapshot().judgeCounts[Kpoor] == 2 &&
              !simulation.noteState(0).played,
          "the same future note can emit repeated LR2 KPoor");
  simulation.releaseLane(1, {.songTimeMicros = 500'001});

  const auto atBoundary = simulation.advanceTo(1'200'000, 1'200'000);
  require(atBoundary.transactions.empty() && !simulation.noteState(0).played,
          "LR2 note remains playable at the inclusive +200 ms boundary");
  const auto afterBoundary = simulation.advanceTo(1'200'001, 1'200'001);
  require(afterBoundary.transactions.size() == 1 &&
              afterBoundary.transactions.front().judge.judgement == Poor &&
              simulation.noteState(0).played &&
              simulation.snapshot().judgeCounts[Poor] == 1,
          "LR2 automatic POOR occurs exactly at +200001 microseconds");
}

void testRepeatedChordsFitRealtimeGaugeHistory() {
  // Each early KPoor updates the gauge without consuming the future note.
  // Five presses per lane per second exceed 4096 judgements before song end.
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 120 * 7;
  auto *measure = new bms_parser::Measure();
  chart.Measures.push_back(measure);
  for (int second = 1; second <= 120; ++second) {
    auto *timeline = addTimeline(*measure, second * 1'000'000);
    for (int lane = 0; lane < 7; ++lane) timeline->SetNote(lane, new bms_parser::Note(1));
  }
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  const auto capacities = gameplay::realtimeGameplayCapacities(
      definition.noteCount(), definition.metadata().finalTimelineTimeMicros);
  gameplay::GameplaySimulation simulation(definition, {
      .judge = lr2Judge(),
      .attempt = {.replayCapacity = capacities.replayEvents,
                  .automaticResultCapacity = capacities.automaticResults,
                  .gaugeHistoryCapacity = capacities.gaugeHistory}});
  for (int second = 1; second <= 120; ++second) {
    for (const int early : {900'000, 700'000, 500'000, 300'000, 0}) {
      const auto time = second * 1'000'000 - early;
      for (int lane = 0; lane < 7; ++lane)
        simulation.pressLane(lane, {.songTimeMicros = time});
      for (int lane = 0; lane < 7; ++lane)
        simulation.releaseLane(lane, {.songTimeMicros = time + 50'000});
    }
  }
  require(!simulation.scoreState().gaugeHistoryOverflowed() &&
              simulation.scoreState().gaugeHistory.size() == 4200 &&
              simulation.snapshot().judgeCounts[PGreat] == 840,
          "early chord presses exhausted gauge history before the last judgement");
}

void testLr2MultiBadBatchAndFixedSelection() {
  const auto run = [](AppSettings::NotePriorityMode mode) {
    bms_parser::Chart chart;
    chart.Meta.KeyMode = 5;
    chart.Meta.TotalNotes = 3;
    auto *measure = new bms_parser::Measure();
    addTimeline(*measure, 800'000)->SetNote(1, new bms_parser::Note(1));
    addTimeline(*measure, 950'000)->SetNote(2, new bms_parser::Note(2));
    addTimeline(*measure, 1'150'000)->SetNote(1, new bms_parser::Note(3));
    chart.Measures.push_back(measure);
    const auto definition = gameplay::buildGameplayDefinition(chart, 0);
    gameplay::GameplaySimulation simulation(
        definition, {.judge = lr2Judge(), .notePriorityMode = mode});
    const auto batch = simulation.pressLane(
        1, 2, {.songTimeMicros = 1'000'000,
               .laneBeamTimeMicros = 7});
    require(batch.transactions.size() == 2,
            "LR2 press emits multi-BAD followed by selected transaction");
    const auto &multiBad = batch.transactions[0];
    const auto &selected = batch.transactions[1];
    const auto replayEvents = simulation.replayEvents();
    const auto pressEventCount = std::ranges::count(
        replayEvents, gameplay::GameplayReplayAction::Press,
        &gameplay::GameplayReplayEvent::action);
    require(multiBad.noteId == 0 && multiBad.hasJudge &&
                multiBad.judge.judgement == Bad &&
                multiBad.hasReplayEvent &&
                multiBad.replayEvent.action ==
                    gameplay::GameplayReplayAction::MultiBad &&
                multiBad.soundNoteId == gameplay::kInvalidNoteId &&
                !multiBad.hasLaneVisual && selected.noteId == 1 &&
                selected.judge.judgement == Good &&
                selected.hasReplayEvent &&
                selected.replayEvent.action ==
                    gameplay::GameplayReplayAction::Press &&
                selected.soundNoteId == 1 && selected.hasLaneVisual &&
                batch.noteId == selected.noteId &&
                simulation.noteState(0).played &&
                simulation.noteState(1).played &&
                !simulation.noteState(2).played,
            "LR2 batch ordering and selected-only sound/visual are stable");
    require(replayEvents.size() == 2 && pressEventCount == 1,
            "one LR2 input records one press plus its extra multi-BAD "
            "judgement");
    return std::array{batch.transactions[0].noteId,
                      batch.transactions[1].noteId};
  };

  const auto expected = run(AppSettings::NotePriorityMode::Lowest);
  for (const auto mode : {AppSettings::NotePriorityMode::Combo,
                          AppSettings::NotePriorityMode::Duration,
                          AppSettings::NotePriorityMode::Score}) {
    require(run(mode) == expected,
            "compiled LR2 priority governs selection independently of runtime settings");
  }
}

void testLr2MultiBadCompletesOneInputBeforeSurvivalFailure() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 5;
  chart.Meta.TotalNotes = 2;
  auto *measure = new bms_parser::Measure();
  addTimeline(*measure, 800'000)->SetNote(1, new bms_parser::Note(1));
  addTimeline(*measure, 950'000)->SetNote(2, new bms_parser::Note(2));
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(
      definition,
      {.judge = lr2Judge(),
       .attempt = {.initialGaugeType = GaugeType::Hazard,
                   .startingGaugePercent = 2}});

  const auto batch =
      simulation.pressLane(1, 2, {.songTimeMicros = 1'000'000});
  const auto snapshot = simulation.snapshot();
  require(batch.transactions.size() == 2 &&
              batch.transactions.front().judge.judgement == Bad &&
              batch.transactions.back().judge.judgement == Good &&
              snapshot.judgeCounts[Bad] == 1 &&
              snapshot.judgeCounts[Good] == 1 &&
              simulation.noteState(0).played &&
              simulation.noteState(1).played &&
              simulation.terminalReason() ==
                  gameplay::GameplayTerminalReason::SurvivalGaugeFailed,
          "one LR2 input commits every multi-BAD judgement before its "
          "survival failure becomes terminal");
}

void testLr2MultiBadLongHeadConsumesTail() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 5;
  chart.Meta.TotalNotes = 2;
  auto *measure = new bms_parser::Measure();
  addTimeline(*measure, 850'000)->SetNote(1, new bms_parser::Note(1));
  addLongNote(*measure, 1'150'000, 1'800'000, 2,
              bms_parser::LongNoteType::LongNote);
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(definition, {.judge = lr2Judge()});

  const auto batch =
      simulation.pressLane(1, 2, {.songTimeMicros = 1'000'000});
  require(batch.transactions.size() == 2 &&
              batch.transactions.front().noteId == 1 &&
              batch.transactions.front().hasJudge &&
              batch.transactions.front().judge.judgement == Bad &&
              simulation.noteState(1).played &&
              simulation.noteState(2).played,
          "LR2 multi-BAD consumes a long-note head and its paired tail");

  const auto afterTail = simulation.advanceTo(2'000'001, 2'000'001);
  require(afterTail.transactions.empty() &&
              simulation.snapshot().judgeCounts[Poor] == 0,
          "a multi-BAD long-note tail cannot produce a later automatic POOR");
}

void testBeatorajaStillEmitsOnePrioritySelectedTransaction() {
  const auto run = [](AppSettings::NotePriorityMode mode) {
    bms_parser::Chart chart;
    chart.Meta.KeyMode = 5;
    chart.Meta.TotalNotes = 2;
    auto *measure = new bms_parser::Measure();
    addTimeline(*measure, 800'000)->SetNote(1, new bms_parser::Note(1));
    addTimeline(*measure, 950'000)->SetNote(1, new bms_parser::Note(2));
    chart.Measures.push_back(measure);
    const auto definition = gameplay::buildGameplayDefinition(chart, 0);
    gameplay::GameplaySimulation simulation(
        definition,
        {.judge = gameplay::CompiledGameplayJudge::from(Judge(2)),
         .notePriorityMode = mode});
    return simulation.pressLane(1, {.songTimeMicros = 1'000'000});
  };

  const auto lowest = run(AppSettings::NotePriorityMode::Lowest);
  require(lowest.transactions.size() == 1 && lowest.noteId == 0,
          "Beatoraja Lowest keeps the earliest candidate and one transaction");
  const auto combo = run(AppSettings::NotePriorityMode::Combo);
  require(combo.transactions.size() == 1 && combo.noteId == 1,
          "Beatoraja Combo keeps its existing priority and one transaction");
}

void testLegacyControllerUsesSharedLr2BatchResolution() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 5;
  chart.Meta.TotalNotes = 3;
  auto *measure = new bms_parser::Measure();
  auto *multiBad = new bms_parser::Note(1);
  auto *selected = new bms_parser::Note(2);
  auto *future = new bms_parser::Note(3);
  addTimeline(*measure, 800'000)->SetNote(1, multiBad);
  addTimeline(*measure, 950'000)->SetNote(2, selected);
  addTimeline(*measure, 1'150'000)->SetNote(1, future);
  chart.Measures.push_back(measure);
  std::unordered_map<int, bool> lanes;
  RhythmLaneInputController controller(&chart, nullptr, lanes, lr2Judge());
  const auto batch = controller.pressLane(
      1, 2, {.songTimeMicros = 1'000'000,
             .laneBeamTimeMicros = 1'000'000,
             .notePriorityMode = AppSettings::NotePriorityMode::Score});
  require(batch.transactions.size() == 2 &&
              batch.transactions[0].note == multiBad &&
              batch.transactions[0].judge.judgement == Bad &&
              batch.transactions[0].hasReplayEvent &&
              batch.transactions[0].replayEvent.action ==
                  ReplayEventAction::MultiBad &&
              batch.transactions[0].keySoundNote == nullptr &&
              batch.transactions[1].note == selected &&
              batch.transactions[1].judge.judgement == Good &&
              batch.transactions[1].hasReplayEvent &&
              batch.transactions[1].replayEvent.action ==
                  ReplayEventAction::Press &&
              batch.transactions[1].keySoundNote == selected &&
              batch.note == selected && multiBad->IsPlayed &&
              selected->IsPlayed && !future->IsPlayed,
          "legacy controller consumes the same shared LR2 multi-BAD batch");
}

void testLegacyControllerLr2MultiBadLongHeadConsumesTail() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 5;
  chart.Meta.TotalNotes = 2;
  auto *measure = new bms_parser::Measure();
  auto *selected = new bms_parser::Note(1);
  addTimeline(*measure, 850'000)->SetNote(1, selected);
  auto *multiBadHead = addLongNote(*measure, 1'150'000, 1'800'000, 2,
                                   bms_parser::LongNoteType::LongNote);
  chart.Measures.push_back(measure);
  std::unordered_map<int, bool> lanes;
  RhythmLaneInputController controller(&chart, nullptr, lanes, lr2Judge());

  const auto batch = controller.pressLane(
      1, 2, {.songTimeMicros = 1'000'000,
             .laneBeamTimeMicros = 1'000'000,
             .notePriorityMode = AppSettings::NotePriorityMode::Score});
  require(batch.transactions.size() == 2 &&
              batch.transactions.front().note == multiBadHead &&
              batch.transactions.front().judge.judgement == Bad &&
              multiBadHead->IsPlayed && multiBadHead->Tail != nullptr &&
              multiBadHead->Tail->IsPlayed && selected->IsPlayed,
          "legacy LR2 multi-BAD consumes a long-note head and its paired tail");
}

struct Lr2LongReleaseSummary {
  bool hasJudge = false;
  Judgement judgement = None;
  long long diffMicros = 0;
  JudgeResult acceptedHead = JudgeResult(None, 0);
};

Lr2LongReleaseSummary runLr2SimulationRelease(
    bms_parser::LongNoteType type, int lane, long long headDiffMicros,
    long long tailDiffMicros, bool isBackSpin) {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 2;
  auto *measure = new bms_parser::Measure();
  addLongNote(*measure, 1'000'000, 2'000'000, lane, type);
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(definition, {.judge = lr2Judge()});
  const auto press = simulation.pressLane(
      lane, {.songTimeMicros = 1'000'000 + headDiffMicros});
  require(press.noteId != gameplay::kInvalidNoteId,
          "LR2 long-note boundary setup accepts its head");
  const auto release = simulation.releaseLane(
      lane, {.songTimeMicros = 2'000'000 + tailDiffMicros}, isBackSpin);
  return {
      .hasJudge = release.hasJudge,
      .judgement = release.judge.judgement,
      .diffMicros = release.judge.Diff,
      .acceptedHead = simulation.noteState(press.noteId).acceptedHeadJudge,
  };
}

Lr2LongReleaseSummary runLr2ControllerRelease(
    bms_parser::LongNoteType type, int lane, long long headDiffMicros,
    long long tailDiffMicros, bool isBackSpin) {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 2;
  auto *measure = new bms_parser::Measure();
  addLongNote(*measure, 1'000'000, 2'000'000, lane, type);
  chart.Measures.push_back(measure);
  std::unordered_map<int, bool> lanes;
  RhythmLaneInputController controller(&chart, nullptr, lanes, lr2Judge());
  const auto press = controller.pressLane(
      lane, {.songTimeMicros = 1'000'000 + headDiffMicros});
  require(press.note != nullptr,
          "legacy LR2 long-note boundary setup accepts its head");
  const auto release = controller.releaseLane(
      lane, {.songTimeMicros = 2'000'000 + tailDiffMicros}, isBackSpin);
  return {
      .hasJudge = release.hasJudge,
      .judgement = release.judge.judgement,
      .diffMicros = release.judge.Diff,
      .acceptedHead = press.judge,
  };
}

void testLr2HellChargeBackspinUsesOppositePressedState() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 3;
  auto *measure = new bms_parser::Measure();
  addLongNote(*measure, 1'000'000, 2'000'000, 7,
              bms_parser::LongNoteType::HellChargeNote);
  addTimeline(*measure, 3'000'000)->SetNote(1, new bms_parser::Note(9));
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(definition, {.judge = lr2Judge()});
  (void)simulation.applyPressAt(7, 7, {.songTimeMicros = 1'000'000});
  (void)simulation.applyReleaseAt(7, {.songTimeMicros = 1'900'000}, true);
  (void)simulation.applyPressAt(7, 7, {.songTimeMicros = 1'900'000});
  int gains = 0;
  int losses = 0;
  for (const auto &event : simulation.replayEvents()) {
    if (event.action != gameplay::GameplayReplayAction::Gauge) continue;
    gains += event.judgement == Great;
    losses += event.judgement == Bad;
  }
  require(gains == 1 && losses == 0,
          "HCN backspin pass phase sees the opposite direction already pressed");
}

void testLr2ChargeBackspinConsumesSyntheticPress() {
  for (const auto type : {bms_parser::LongNoteType::ChargeNote,
                          bms_parser::LongNoteType::HellChargeNote}) {
    bms_parser::Chart chart;
    chart.Meta.KeyMode = 7;
    chart.Meta.TotalNotes = 4;
    auto *measure = new bms_parser::Measure();
    addLongNote(*measure, 1'000'000, 2'000'000, 7, type);
    auto *following = new bms_parser::Note(9);
    addTimeline(*measure, 2'050'000)->SetNote(7, following);
    addTimeline(*measure, 3'000'000)->SetNote(1, new bms_parser::Note(10));
    chart.Measures.push_back(measure);
    const auto definition = gameplay::buildGameplayDefinition(chart, 0);
    gameplay::GameplaySimulation simulation(definition, {.judge = lr2Judge()});
    (void)simulation.applyPressAt(7, 7, {.songTimeMicros = 1'000'000});
    const auto tail = simulation.applyReleaseAt(
        7, {.songTimeMicros = 2'000'000}, true);
    require(tail.hasJudge && tail.judge.judgement == PGreat,
            "charge backspin resolves its tail once");
    require(simulation.previewPressSoundNote(
                7, 7, {.songTimeMicros = 2'000'000}) == gameplay::kInvalidNoteId,
            "backspin continuation does not reserve following-note audio");
    const auto continuation = simulation.applyPressAt(
        7, 7, {.songTimeMicros = 2'000'000});
    require(!continuation.hasJudge && simulation.snapshot().combo == 2 &&
                simulation.lanePressed(7),
            "charge reversal press continues held input without a second judgement");
    (void)simulation.applyReleaseAt(7, {.songTimeMicros = 2'000'001});
    const auto next = simulation.applyPressAt(
        7, 7, {.songTimeMicros = 2'050'000});
    require(next.hasJudge && next.judge.judgement == PGreat &&
                simulation.snapshot().combo == 3,
            "independent later scratch press still judges the following note");

    std::unordered_map<int, bool> lanes;
    RhythmLaneInputController controller(&chart, nullptr, lanes, lr2Judge());
    (void)controller.pressLane(7, {.songTimeMicros = 1'000'000});
    const auto legacyTail = controller.releaseLane(
        7, {.songTimeMicros = 2'000'000}, true);
    require(legacyTail.hasJudge && controller.chargeTailJudgedSuccessfully(
                static_cast<const bms_parser::LongNote *>(legacyTail.note)),
            "legacy charge backspin retains its successful tail judgement");
    const auto legacyContinuation = controller.pressLane(
        7, {.songTimeMicros = 2'000'000});
    require(!legacyContinuation.hasJudge && !following->IsPlayed && lanes[7],
            "legacy charge reversal does not consume the following normal note");
    (void)controller.releaseLane(7, {.songTimeMicros = 2'000'001});
    require(controller.pressLane(7, {.songTimeMicros = 2'050'000}).hasJudge,
            "legacy independent later press still consumes the following note");
    controller.resetLaneStates();
    require(!controller.chargeTailJudgedSuccessfully(
                static_cast<const bms_parser::LongNote *>(legacyTail.note)),
            "reset forgets successful tail judgements from the prior attempt");
  }
}

void testLr2LongTailBoundaryTableAcrossAuthorities() {
  struct TailCase {
    long long diffMicros;
    Judgement expected;
  };
  const std::array cases{
      TailCase{-200'001, Poor}, TailCase{-200'000, Bad},
      TailCase{-100'001, Bad}, TailCase{-100'000, PGreat},
      TailCase{0, PGreat},       TailCase{100'000, PGreat},
      TailCase{100'001, Bad},   TailCase{200'000, Bad},
      TailCase{200'001, Poor},
  };
  for (const int lane : {1, 7}) {
    for (const auto &entry : cases) {
      const bool isBackSpin = lane == 7;
      const auto simulation = runLr2SimulationRelease(
          bms_parser::LongNoteType::ChargeNote, lane, 0,
          entry.diffMicros, isBackSpin);
      const auto controller = runLr2ControllerRelease(
          bms_parser::LongNoteType::ChargeNote, lane, 0,
          entry.diffMicros, isBackSpin);
      require(simulation.hasJudge && controller.hasJudge &&
                  simulation.judgement == entry.expected &&
                  controller.judgement == entry.expected &&
                  simulation.diffMicros == entry.diffMicros &&
                  controller.diffMicros == entry.diffMicros,
              "LR2 key and scratch tails share inclusive 100/200 ms edges");
    }
  }

  const auto nonBackSpin = runLr2SimulationRelease(
      bms_parser::LongNoteType::ChargeNote, 7, 0, 0, false);
  const auto controllerNonBackSpin = runLr2ControllerRelease(
      bms_parser::LongNoteType::ChargeNote, 7, 0, 0, false);
  require(!nonBackSpin.hasJudge && !controllerNonBackSpin.hasJudge,
          "LR2 scratch CN lift inside the window waits for backspin");

  const auto classicScratch = runLr2SimulationRelease(
      bms_parser::LongNoteType::LongNote, 7, 50'000, 100'000, false);
  const auto controllerClassicScratch = runLr2ControllerRelease(
      bms_parser::LongNoteType::LongNote, 7, 50'000, 100'000, false);
  require(classicScratch.judgement == Good &&
              controllerClassicScratch.judgement == Good,
          "LR2 classic scratch LN preserves its stored head inside tolerance");
}

void testLr2ClassicLongNoteStoresAndUsesAcceptedHeadJudge() {
  const auto heldGood = [&] {
    bms_parser::Chart chart;
    chart.Meta.KeyMode = 7;
    chart.Meta.TotalNotes = 1;
    auto *measure = new bms_parser::Measure();
    addLongNote(*measure, 1'000'000, 2'000'000, 1,
                bms_parser::LongNoteType::LongNote);
    chart.Measures.push_back(measure);
    const auto definition = gameplay::buildGameplayDefinition(chart, 0);
    gameplay::GameplaySimulation simulation(definition,
                                            {.judge = lr2Judge()});
    const auto press =
        simulation.pressLane(1, {.songTimeMicros = 1'050'000});
    const auto accepted =
        simulation.noteState(press.noteId).acceptedHeadJudge;
    require(!press.hasJudge && press.judge.judgement == Good &&
                accepted.judgement == press.judge.judgement &&
                accepted.Diff == press.judge.Diff,
            "classic LR2 head stores its accepted judgement without scoring");
    const auto atTail = simulation.advanceTo(2'000'000, 2'000'000);
    require(atTail.transactions.empty(),
            "reference classic LN remains pending at its exact tail timestamp");
    const auto advance = simulation.advanceTo(2'000'001, 2'000'001);
    require(advance.transactions.size() == 1 &&
                advance.transactions.front().hasJudge &&
                advance.transactions.front().judge.judgement == Good,
            "holding a classic LR2 LN through its tail preserves head quality");
  };
  heldGood();

  for (const auto &[tailDiff, expected] :
       std::array<std::pair<long long, Judgement>, 5>{
           std::pair{-100'001LL, Bad}, std::pair{-100'000LL, Good},
           std::pair{100'000LL, Good}, std::pair{100'001LL, Bad},
           std::pair{200'001LL, Bad}}) {
    const auto simulation = runLr2SimulationRelease(
        bms_parser::LongNoteType::LongNote, 1, 50'000, tailDiff, false);
    const auto controller = runLr2ControllerRelease(
        bms_parser::LongNoteType::LongNote, 1, 50'000, tailDiff, false);
    require(simulation.judgement == expected &&
                controller.judgement == expected &&
                simulation.acceptedHead.judgement == Good &&
                controller.acceptedHead.judgement == Good,
            "classic LR2 release uses stored head quality inside tolerance and BAD outside");
  }

  const auto earlyBad = runLr2SimulationRelease(
      bms_parser::LongNoteType::LongNote, 1, -150'000, 0, false);
  require(earlyBad.acceptedHead.judgement == Bad &&
              earlyBad.judgement == Bad,
          "early BAD is accepted on an LR2 classic head and remains final");

  bms_parser::Chart chart;
  auto *measure = new bms_parser::Measure();
  addLongNote(*measure, 1'000'000, 2'000'000, 1,
              bms_parser::LongNoteType::LongNote);
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(definition, {.judge = lr2Judge()});
  const auto rejected =
      simulation.pressLane(1, {.songTimeMicros = 1'100'001});
  require(rejected.noteId == gameplay::kInvalidNoteId &&
              !simulation.noteState(0).played,
          "late BAD after LR2 GOOD is rejected for long-note heads");
}

void testLr2RejectedLongHeadClearsEarlierCandidate() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 2;
  auto *measure = new bms_parser::Measure();
  addTimeline(*measure, 800'000)->SetNote(1, new bms_parser::Note(1));
  addLongNote(*measure, 850'000, 2'000'000, 1,
              bms_parser::LongNoteType::LongNote);
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(definition, {.judge = lr2Judge()});
  const auto batch = simulation.pressLane(1, {.songTimeMicros = 1'000'000});
  require(!batch.hasJudge && batch.noteId == gameplay::kInvalidNoteId &&
              simulation.snapshot().judgeCounts[Bad] == 0 &&
              !simulation.noteState(0).played && !simulation.noteState(1).played,
          "rejected late-BAD LN replacement clears the prior normal candidate");
  std::unordered_map<int, bool> lanes;
  RhythmLaneInputController controller(&chart, nullptr, lanes, lr2Judge());
  const auto legacy = controller.pressLane(1, {.songTimeMicros = 1'000'000});
  require(!legacy.hasJudge && legacy.note == nullptr,
          "legacy selection also clears the rejected LN replacement");
}

void testLr2ConfiguredAlgorithmsSelectDifferentCandidates() {
  using gameplay::CandidateSelectionMode;
  for (const auto selection : {CandidateSelectionMode::Lowest, CandidateSelectionMode::Combo,
                               CandidateSelectionMode::Duration, CandidateSelectionMode::Score}) {
    bms_parser::Chart chart;
    chart.Meta.KeyMode = 7;
    chart.Meta.TotalNotes = 2;
    auto *measure = new bms_parser::Measure();
    auto *first = new bms_parser::Note(1);
    auto *second = new bms_parser::Note(2);
    addTimeline(*measure, 950'000)->SetNote(1, first);
    addTimeline(*measure, 1'000'000)->SetNote(1, second);
    chart.Measures.push_back(measure);
    const auto definition = gameplay::buildGameplayDefinition(chart, 0);
    const auto judge = gameplay::CompiledGameplayJudge::from(gameplay::compileGameplayJudgeRules(
        GameplayRuleset::LR2, 2, 100, 100, CourseJudgementConstraint::None, selection));
    const bool preferSecond = selection == CandidateSelectionMode::Duration ||
                              selection == CandidateSelectionMode::Score;
    gameplay::GameplaySimulation simulation(definition, {.judge = judge});
    const auto batch = simulation.pressLane(1, {.songTimeMicros = 1'000'000});
    require(batch.hasJudge && batch.noteId == (preferSecond ? 1 : 0) &&
                batch.judge.judgement == (preferSecond ? PGreat : Good) &&
                batch.transactions.size() == 1,
            "LR2 compiled Lowest/Combo and Duration/Score retain their reference priorities");
    std::unordered_map<int, bool> lanes;
    RhythmLaneInputController controller(&chart, nullptr, lanes, judge);
    const auto legacy = controller.pressLane(1, {.songTimeMicros = 1'000'000});
    require(legacy.hasJudge && legacy.note == (preferSecond ? second : first) &&
                legacy.judge.judgement == (preferSecond ? PGreat : Good),
            "legacy input uses the same compiled LR2 algorithm");
  }
}

void testLr2ScratchCandidatesUseScratchTimingEdges() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 2;
  auto *measure = new bms_parser::Measure();
  auto *first = new bms_parser::Note(1);
  auto *second = new bms_parser::Note(2);
  addTimeline(*measure, 925'000)->SetNote(7, first);
  addTimeline(*measure, 1'000'000)->SetNote(7, second);
  chart.Measures.push_back(measure);
  auto rules = gameplay::compileGameplayJudgeRules(GameplayRuleset::LR2, 2);
  auto &scratch = rules.contexts[static_cast<std::size_t>(gameplay::JudgeWindowContext::Scratch)];
  scratch.windows[2].earlyMicros = -50'000;
  scratch.windows[2].lateMicros = 50'000;
  const auto judge = gameplay::CompiledGameplayJudge::from(rules);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(definition, {.judge = judge});
  const auto batch = simulation.pressLane(7, {.songTimeMicros = 1'000'000});
  require(batch.hasJudge && batch.noteId == 1 && batch.judge.judgement == PGreat,
          "scratch candidate priority uses its custom GOOD edge rather than the normal edge");
  std::unordered_map<int, bool> lanes;
  RhythmLaneInputController controller(&chart, nullptr, lanes, judge);
  const auto legacy = controller.pressLane(7, {.songTimeMicros = 1'000'000});
  require(legacy.hasJudge && legacy.note == second && legacy.judge.judgement == PGreat,
          "legacy scratch candidate priority uses the same scratch GOOD edge");
}

void testLr2ClassicBadReleaseReportsReleaseTiming() {
  for (const int lane : {1, 7}) {
    bms_parser::Chart chart;
    chart.Meta.KeyMode = 7;
    chart.Meta.TotalNotes = 1;
    auto *measure = new bms_parser::Measure();
    addLongNote(*measure, 1'000'000, 2'000'000, lane,
                bms_parser::LongNoteType::LongNote);
    chart.Measures.push_back(measure);
    const auto definition = gameplay::buildGameplayDefinition(chart, 0);
    gameplay::GameplaySimulation simulation(definition, {.judge = lr2Judge()});
    simulation.applyPressAt(lane, lane, {.songTimeMicros = 800'000});
    simulation.applyReleaseAt(lane, {.songTimeMicros = 2'000'001});
    const auto timing = simulation.scoreState().judgementFastSlowCount.at(Bad);
    require(simulation.snapshot().judgeCounts[Bad] == 1 && timing.fast == 0 && timing.slow == 1,
            "LR2 classic BAD inherited from head reports the deferred tail release as SLOW");
    std::unordered_map<int, bool> lanes;
    RhythmLaneInputController controller(&chart, nullptr, lanes, lr2Judge());
    controller.pressLane(lane, {.songTimeMicros = 800'000});
    const auto released = controller.releaseLane(lane, {.songTimeMicros = 2'000'001});
    require(released.hasJudge && released.judge.judgement == Bad && released.judge.Diff == 1,
            "legacy explicit classic BAD release reports release duration rather than head duration");
  }
}

void testLr2ChargeAndHellChargeCommitHeadAndTailSeparately() {
  for (const auto type : {bms_parser::LongNoteType::ChargeNote,
                          bms_parser::LongNoteType::HellChargeNote}) {
    bms_parser::Chart chart;
    chart.Meta.KeyMode = 7;
    chart.Meta.TotalNotes = 2;
    auto *measure = new bms_parser::Measure();
    addLongNote(*measure, 1'000'000, 2'000'000, 1, type);
    chart.Measures.push_back(measure);
    const auto definition = gameplay::buildGameplayDefinition(chart, 0);
    gameplay::GameplaySimulation simulation(definition,
                                            {.judge = lr2Judge()});
    const auto press =
        simulation.applyPressAt(1, 1, {.songTimeMicros = 1'050'000});
    simulation.advanceTo(1'300'000, 1'300'000);
    const auto release =
        simulation.applyReleaseAt(1, {.songTimeMicros = 2'000'000});
    const auto snapshot = simulation.snapshot();
    require(press.hasJudge && press.judge.judgement == Good &&
                release.hasJudge && release.judge.judgement == PGreat &&
                snapshot.judgeCounts[Good] == 1 &&
                snapshot.judgeCounts[PGreat] == 1,
            "LR2 CN and HCN score their head and tail as separate notes");
    if (type == bms_parser::LongNoteType::HellChargeNote) {
      require(std::ranges::any_of(
                  simulation.replayEvents(), [](const auto &event) {
                    return event.action ==
                           gameplay::GameplayReplayAction::Gauge;
                  }),
              "held LR2 HCN emits authoritative gauge ticks");
    }
  }
}

void testFailedPracticeGaugeStopsBeforeFirstNote() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 1;
  auto *measure = new bms_parser::Measure();
  chart.Measures.push_back(measure);
  addTimeline(*measure, 1'000'000)->SetNote(1, new bms_parser::Note(1));
  const auto definition = gameplay::buildGameplayDefinition(chart, 1);
  for (const auto mode : {GaugeAutoShiftMode::None, GaugeAutoShiftMode::Continue}) {
    gameplay::GameplaySimulation simulation(definition, {
        .judge = lr2Judge(),
        .allowedNoteRange = gameplay::GameplayTimeRange{500'000, 2'000'000},
        .attempt = {.initialGaugeType = GaugeType::Hard, .gaugeAutoShift = mode,
                    .startingGaugePercent = 1}});
    simulation.applyPressAt(1, 1, {.songTimeMicros = 1'000'000});
    const bool stop = mode == GaugeAutoShiftMode::None;
    require(simulation.snapshot().score == (stop ? 0 : 2) &&
                (simulation.terminalReason() ==
                 gameplay::GameplayTerminalReason::SurvivalGaugeFailed) == stop,
            "bounded practice honors the initial gauge and explicit Continue mode");
  }
}

void testPracticeSeekSkipsExcludedLanePrefix() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  constexpr int prefix = 1000;
  chart.Meta.TotalNotes = prefix + 1;
  auto *measure = new bms_parser::Measure();
  chart.Measures.push_back(measure);
  for (int i = 0; i < prefix; ++i)
    addTimeline(*measure, i * 50'000)->SetNote(1, new bms_parser::Note(1));
  constexpr auto start = prefix * 50'000 + 1'000'000;
  addTimeline(*measure, start)->SetNote(1, new bms_parser::Note(2));
  const auto definition = gameplay::buildGameplayDefinition(chart, 1);
  for (const auto ruleset : {GameplayRuleset::LR2, GameplayRuleset::Beatoraja}) {
    gameplay::GameplaySimulation simulation(definition, {
        .judge = gameplay::CompiledGameplayJudge::from(
            gameplay::compileGameplayJudgeRules(ruleset, 2)),
        .allowedNoteRange = gameplay::GameplayTimeRange{start, start + 1'000'000}});
    simulation.advanceTo(start, start);
    require(simulation.lastAdvanceStats().notesExamined <= 2,
            "automatic misses skip pre-practice notes");
    require(simulation.previewPressSoundNote(1, 1, {.songTimeMicros = start}) == prefix &&
                simulation.lastSearchStats().notesExamined <= 2,
            "first preview finds the note at the seek boundary without scanning previous notes");
    simulation.pressLane(1, {.songTimeMicros = start});
    require(simulation.snapshot().score == 2 &&
                simulation.lastSearchStats().notesExamined <= 2,
            "first practice press preserves its judgment");
  }
}

void testGaugeGraphUsesPreJudgementSamplesAcrossSeek() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 2;
  auto *measure = new bms_parser::Measure();
  addTimeline(*measure, 1'000'000)->SetNote(1, new bms_parser::Note(1));
  addTimeline(*measure, 2'000'000)->SetNote(2, new bms_parser::Note(2));
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  for (const auto ruleset : {GameplayRuleset::LR2, GameplayRuleset::Beatoraja}) {
    for (const auto start : {0LL, 999'999LL, 1'000'000LL}) {
      gameplay::GameplaySimulation simulation(definition, {
          .judge = gameplay::CompiledGameplayJudge::from(
              gameplay::compileGameplayJudgeRules(ruleset, 2)),
          .allowedNoteRange = gameplay::GameplayTimeRange{start, 3'000'000},
          .attempt = {.autoPlay = true}});
      for (const auto time : {1'000'000, 2'000'000, 2'350'000})
        simulation.advanceTo(time, time);
      const auto &graph = simulation.skinGameplayGraphState();
      require(graph.gaugeHistories[gaugeTypeIndex(GaugeType::Normal)] ==
                  std::vector<float>({20, 20, 20, 100, 100}) &&
                  simulation.scoreState().gaugeHistory.size() == 2,
              "flat and skipped half-seconds use the initial gauge without adding scored events");
    }
  }
}

void testLr2AutoplayStartsAndDelayedUpdates() {
  for (const auto start : {0LL, 1'000'000LL}) {
    for (const auto type : {bms_parser::LongNoteType::LongNote,
                            bms_parser::LongNoteType::ChargeNote,
                            bms_parser::LongNoteType::HellChargeNote}) {
      bms_parser::Chart chart;
      chart.Meta.KeyMode = 7;
      const bool classic = type == bms_parser::LongNoteType::LongNote;
      chart.Meta.TotalNotes = classic ? 4 : 5;
      auto *measure = new bms_parser::Measure();
      addTimeline(*measure, start - 1)->SetNote(0, new bms_parser::Note(1));
      addTimeline(*measure, start)->SetNote(0, new bms_parser::Note(1));
      addLongNote(*measure, start, start + 1'000'000, 1, type);
      addTimeline(*measure, start + 1)->SetNote(2, new bms_parser::Note(1));
      chart.Measures.push_back(measure);
      const auto definition = gameplay::buildGameplayDefinition(chart, 0);
      gameplay::GameplaySimulation autoplay(definition, {
          .judge = lr2Judge(),
          .allowedNoteRange = gameplay::GameplayTimeRange{start, start + 2'000'000},
          .attempt = {.autoPlay = true}});
      autoplay.advanceTo(start, start);
      autoplay.advanceTo(start + 1'100'001, start + 1'100'001);
      autoplay.advanceTo(start + 1'800'000, start + 1'800'000);
      const auto snapshot = autoplay.snapshot();
      require(snapshot.judgeCounts[PGreat] == (classic ? 3 : 4) &&
                  snapshot.judgeCounts[Poor] == 0 && snapshot.judgeCounts[Bad] == 0,
              "LR2 autoplay includes the first microsecond and judges delayed tails on time");
      if (!classic) {
        const auto tail = std::ranges::find(autoplay.replayEvents(),
            gameplay::GameplayReplayAction::Release, &gameplay::GameplayReplayEvent::action);
        require(tail != autoplay.replayEvents().end() && tail->diffMicros == 0 &&
                    tail->judgeTimeMicros == start + 1'000'000,
                "only autoplay uses the authored CN/HCN tail as release time");
      }
    }
  }
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 2;
  auto *measure = new bms_parser::Measure();
  addLongNote(*measure, 1'000'000, 1'100'000, 0, bms_parser::LongNoteType::LongNote);
  addLongNote(*measure, 1'130'000, 1'230'000, 0, bms_parser::LongNoteType::LongNote);
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  for (const auto intermediate : {0LL, 1'100'000LL, 1'110'000LL}) {
    gameplay::GameplaySimulation autoplay(
        definition, {.judge = lr2Judge(), .attempt = {.autoPlay = true}});
    if (intermediate) autoplay.advanceTo(intermediate, intermediate);
    autoplay.advanceTo(1'500'000, 1'500'000);
    require(autoplay.snapshot().score == 4 && autoplay.snapshot().stagePassedNotes == 2,
            "adjacent classic autoplay holds each finish once even in one LR2 update");
  }
}

void testLr2AutoplayAndReplayStyleLongNoteSequences() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 1;
  auto *measure = new bms_parser::Measure();
  addLongNote(*measure, 1'000'000, 2'000'000, 1,
              bms_parser::LongNoteType::LongNote);
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation autoplay(
      definition, {.judge = lr2Judge(), .attempt = {.autoPlay = true}});
  const auto automatic = autoplay.advanceTo(2'000'001, 2'000'001);
  require(automatic.transactions.size() == 2 &&
              autoplay.snapshot().judgeCounts[PGreat] == 1,
          "LR2 autoplay presses and resolves a classic LN once");

  for (const auto type : {bms_parser::LongNoteType::ChargeNote,
                          bms_parser::LongNoteType::HellChargeNote}) {
    bms_parser::Chart longChart;
    longChart.Meta.KeyMode = 7;
    longChart.Meta.TotalNotes = 2;
    auto *longMeasure = new bms_parser::Measure();
    addLongNote(*longMeasure, 1'000'000, 2'000'000, 1, type);
    longChart.Measures.push_back(longMeasure);

    const auto longDefinition = gameplay::buildGameplayDefinition(longChart, 0);
    gameplay::GameplaySimulation longAutoplay(
        longDefinition, {.judge = lr2Judge(), .attempt = {.autoPlay = true}});
    const auto longAutomatic = longAutoplay.advanceTo(2'000'000, 2'000'000);
    const auto longSnapshot = longAutoplay.snapshot();
    require(longAutomatic.transactions.size() >= 2 &&
                longSnapshot.judgeCounts[PGreat] == 2 &&
                longSnapshot.stagePassedNotes == 2 && longSnapshot.score == 4,
            "LR2 autoplay judges both CN/HCN endpoints for the skin score "
            "denominator");
  }

  gameplay::GameplaySimulation direct(definition, {.judge = lr2Judge()});
  gameplay::GameplaySimulation replayed(definition, {.judge = lr2Judge()});
  direct.pressLane(1, {.songTimeMicros = 1'050'000});
  direct.releaseLane(1, {.songTimeMicros = 1'900'000});
  replayed.applyPressAt(1, 1, {.songTimeMicros = 1'050'000});
  replayed.applyReleaseAt(1, {.songTimeMicros = 1'900'000});
  require(sameAttemptSnapshot(direct.snapshot(), replayed.snapshot()) &&
              std::ranges::equal(direct.replayEvents(),
                                 replayed.replayEvents()),
          "LR2 replay-applied press/release sequence matches direct input");
}

void testAutoplayNormalReleaseCarriesSourceTimeWithoutReplay() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  auto *measure = new bms_parser::Measure();
  addTimeline(*measure, 1'000'000)->SetNote(1, new bms_parser::Note(1));
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(
      definition, {.judge = gameplay::CompiledGameplayJudge::from(Judge(1)),
                   .attempt = {.autoPlay = true}});

  const auto automatic = simulation.advanceTo(1'000'000, 9'000'000);
  require(automatic.transactions.size() == 2 &&
              automatic.transactions[1].hasLaneVisual &&
              !automatic.transactions[1].hasReplayEvent &&
              automatic.transactions[1].laneVisual.action ==
                  gameplay::LaneVisualAction::Release &&
              automatic.transactions[1].laneVisual.visualTimeMicros ==
                  9'000'000 &&
              automatic.transactions[1].laneVisual.songTimeMicros ==
                  1'000'000,
          "autoplay normal release carries source time without a replay event");
}
} // namespace

void testExtremeTimelineDeadlinesDoNotWrapIntoThePast() {
  bms_parser::Chart chart;
  chart.Meta.TotalNotes = 1;
  chart.Meta.KeyMode = 7;
  auto *measure = new bms_parser::Measure();
  addTimeline(*measure, std::numeric_limits<long long>::max() - 1024)
      ->SetNote(1, new bms_parser::Note(1));
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  {
    const auto judge = gameplay::CompiledGameplayJudge::from(Judge(3));
    require(judge.latestHittableNoteTiming(std::numeric_limits<long long>::max()) ==
                std::numeric_limits<long long>::max(),
            "near-maximum input candidate window saturates");
    gameplay::GameplaySimulation simulation(definition, {.judge = judge});
    const auto pressed = simulation.pressLane(1,
        {.songTimeMicros = std::numeric_limits<long long>::max() - 1024});
    require(pressed.hasJudge && pressed.judge.judgement == PGreat,
            "near-maximum manual input still selects its exact note");
  }
  for (const bool autoplay : {false, true}) {
    gameplay::GameplaySimulation simulation(definition,
        {.judge = gameplay::CompiledGameplayJudge::from(Judge(3)),
         .attempt = {.autoPlay = autoplay}});
    (void)simulation.advanceTo(0, 0);
    require(!simulation.noteState(0).played && !simulation.terminal() &&
                simulation.snapshot().judgeCounts[Poor] == 0,
            "near-maximum note deadlines saturate instead of judging in the past");
    (void)simulation.advanceTo(std::numeric_limits<long long>::max(),
                              std::numeric_limits<long long>::max());
    require(simulation.terminal() && simulation.noteState(0).played &&
                simulation.snapshot().judgeCounts[autoplay ? PGreat : Poor] == 1,
            "saturated real deadlines do not select an exhausted sentinel phase");
  }
}

void testDefinitionUsesDemotedNormalNote() {
  const std::string input = "#BPM 120\n#00002:5e-324\n#00151:01\n";
  bms_parser::Parser parser;
  bms_parser::Chart *raw = nullptr;
  std::atomic_bool cancelled{false};
  parser.Parse(std::vector<unsigned char>(input.begin(), input.end()),
               &raw, false, false, cancelled);
  const std::unique_ptr<bms_parser::Chart> chart(raw);
  require(chart && chart->Meta.TotalNotes == 1, "parser demotes an unpaired head");
  const auto definition = gameplay::buildGameplayDefinition(*chart, 1);
  require(definition.noteCount() == 1 &&
              definition.note(0).kind == gameplay::NoteKind::Normal &&
              definition.note(0).pairId == gameplay::kInvalidNoteId,
          "definition sees a normal note with no pair");
  gameplay::GameplaySimulation simulation(definition,
      {.judge = gameplay::CompiledGameplayJudge::from(Judge(3)),
       .attempt = {.autoPlay = true}});
  (void)simulation.advanceTo(2'000'000, 2'000'000);
  require(simulation.snapshot().judgeCounts[PGreat] == 1,
          "demoted normal note receives an ordinary autoplay judgement");
}

void testSelectedModeFinalizesMalformedHold() {
  for (const int mode : {1, 2, 3}) {
    const std::string input = "#BPM 120\n#00151:0101\n#00111:0002\n";
    bms_parser::Parser parser;
    bms_parser::Chart *raw = nullptr;
    std::atomic_bool cancelled{false};
    parser.Parse(std::vector<unsigned char>(input.begin(), input.end()),
                 &raw, false, false, cancelled);
    const std::unique_ptr<bms_parser::Chart> chart(raw);
    applyEffectiveLongNoteModeToChart(*chart, mode);
    require(chart->Meta.TotalNotes == 2 && chart->Meta.TotalLongNotes == (mode == 1 ? 1 : 0),
            "chosen mode preserves healthy classic hold and demotes unusable CN/HCN");
    const auto definition = gameplay::buildGameplayDefinition(*chart, mode);
    gameplay::GameplaySimulation simulation(definition,
        {.judge = gameplay::CompiledGameplayJudge::from(Judge(3)),
         .attempt = {.autoPlay = true}});
    (void)simulation.advanceTo(4'000'000, 4'000'000);
    require(simulation.snapshot().judgeCounts[PGreat] == 2,
            "both active scoring notes remain legally judgeable after finalization");
  }
}

void testParsedExtremeTimingRemainsSafeAfterNegativePreroll() {
  const std::string input = "#BPM 1000000000000\n#STOP01 7.378697629483768e+24\n"
                            "#00009:01\n#00111:0101\n";
  std::vector<unsigned char> bytes(input.begin(), input.end());
  bms_parser::Parser parser;
  bms_parser::Chart *raw = nullptr;
  std::atomic_bool cancelled{false};
  parser.Parse(bytes, &raw, false, false, cancelled);
  std::unique_ptr<bms_parser::Chart> chart(raw);
  require(chart != nullptr && !chart_playability::timingError(*chart),
          "near-limit parser fixture remains representable at admission");
  const auto definition = gameplay::buildGameplayDefinition(*chart, 0);
  require(definition.noteCount() == 2, "near-limit fixture contains two active notes");
  for (const bool autoplay : {false, true}) {
    gameplay::GameplaySimulation simulation(definition,
        {.judge = gameplay::CompiledGameplayJudge::from(Judge(3)),
         .attempt = {.autoPlay = autoplay}});
    (void)simulation.advanceTo(-1'000'000, -1'000'000);
    (void)simulation.advanceTo(std::numeric_limits<long long>::max(),
                              std::numeric_limits<long long>::max());
    require(simulation.terminal() &&
                simulation.snapshot().judgeCounts[autoplay ? PGreat : Poor] == 2,
            "parsed near-limit chart safely advances from negative pre-roll");
  }
}

void testDetachedLongNotePartnersFollowReferenceTraversal() {
  for (const auto type : {bms_parser::LongNoteType::LongNote,
                          bms_parser::LongNoteType::ChargeNote,
                          bms_parser::LongNoteType::HellChargeNote}) {
    for (const bool detachHead : {false, true}) {
      bms_parser::Chart chart;
      chart.Meta.KeyMode = 7;
      auto *measure = new bms_parser::Measure();
      auto *head = addLongNote(*measure, 1'000'000, 2'000'000, 1, type);
      auto *tail = head->Tail;
      auto *detached = detachHead ? head : tail;
      detached->Timeline->Notes[1] = nullptr;
      chart.DetachedNotes.emplace_back(detached);
      chart.Measures.push_back(measure);
      recalculateEffectiveLongNoteCounts(chart);
      const bool classic = type == bms_parser::LongNoteType::LongNote;
      require(chart.Meta.TotalNotes == (classic && detachHead ? 0 : 1),
              "detached pair identity does not add an active score note");
      std::vector<bms_parser::Note *> lookup;
      const auto definition = gameplay::buildGameplayDefinition(chart, 0, &lookup);
      require(lookup.size() == 2 && lookup[0] == (detachHead ? tail : head) &&
                  lookup[1] == detached,
              "scene and definition share the active prefix and detached pair IDs");
      require(definition.noteCount() == 2 && definition.chronologicalNotes().size() == 1 &&
                  definition.laneNotes(1).size() == 1 &&
                  definition.note(0).pairId == 1 && definition.note(1).pairId == 0 &&
                  !definition.note(1).inActiveSlot,
              "detached partner remains addressable but outside Java lane traversal");
      gameplay::GameplaySimulation simulation(definition,
          {.judge = gameplay::CompiledGameplayJudge::from(Judge(3)),
           .attempt = {.autoPlay = true}});
      (void)simulation.advanceTo(3'000'000, 3'000'000);
      require(simulation.snapshot().score == (classic && detachHead ? 0 : 2),
              "autoplay follows active heads/CN tails and held classic detached tails");
      require(simulation.noteState(1).played == (classic && !detachHead),
              "autoplay does not synthesize detached head or charge-tail lane events");
      require(head->Tail == tail && tail->Head == head && detached->Timeline != nullptr,
              "definition and simulation leave the parser graph intact");
      require(simulation.terminal(), "pair-only identities do not prevent chart completion");
      if (!detachHead) {
        std::unordered_map<int, bool> pressed;
        RecordingPresentationEvents events;
        RhythmLaneInputController controller(&chart, &events, pressed, Judge(3), 0);
        (void)controller.pressLane(1, 1, {.songTimeMicros = 1'000'000});
        const auto release = controller.releaseLane(1, {.songTimeMicros = 2'000'000});
        require(release.note == tail && release.hasJudge && release.judge.judgement == PGreat,
                "legacy lane input releases detached partner through active head");
      }

    }
  }
}

void testLr2SkippedInitialMineStillAllowsCompletion() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 1;
  auto *measure = new bms_parser::Measure();
  addTimeline(*measure, 0)->SetLandmineNote(0, new bms_parser::LandmineNote(5));
  addTimeline(*measure, 1'000'000)->SetNote(1, new bms_parser::Note(1));
  chart.Measures.push_back(measure);
  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(
      definition, {.judge = gameplay::CompiledGameplayJudge::from(
          gameplay::compileGameplayJudgeRules(GameplayRuleset::LR2, 2))});
  (void)simulation.applyPressAt(0, 0, {.songTimeMicros = 0});
  (void)simulation.applyPressAt(1, 1, {.songTimeMicros = 1'000'000});
  (void)simulation.advanceTo(1'200'001, 1'200'001);
  require(simulation.terminalReason() == gameplay::GameplayTerminalReason::ChartComplete,
          "reference-skipped initial mine cannot keep chart completion pending");
  require(std::ranges::none_of(simulation.replayEvents(), [](const auto &event) {
            return event.action == gameplay::GameplayReplayAction::Mine;
          }), "reference-skipped initial mine does not damage gauge");
}

int main(int argc, char **argv) {
  if (argc > 1) {
    const std::string name = argv[1];
    if (name == "quick-retry-hcn-reset") testQuickRetryAllowsHellChargeBalanceReset();
    else if (name == "quick-retry-hcn-early") testQuickRetryBudgetsLr2EarlyHellChargeCredit();
    else if (name == "scratch-hcn-audio") testScratchHcnAudioUsesAggregateHeldState();
    else if (name == "keyboard-wheel-release") testKeyboardWheelChargeTailsReleaseWithoutReversal();
    else if (name == "initial-mine-completion") testLr2SkippedInitialMineStillAllowsCompletion();
    else if (name == "atomic-charge-miss") testReferenceChargeMissIsAtomicBeforeSurvivalFailure();
    else if (name == "early-cutoff") testReferenceEarlyCandidateCutoffIsExclusive();
    else if (name == "release-search") testReleaseSearchStopsAtPracticeEnd();
    else if (name == "closer-empty-poor") testReferenceEmptyPoorRetainsCloserPlayedNote();
    else if (name == "lr2-closer-empty-poor") testReferenceLr2EmptyPoorRetainsCloserPlayedNote();
    else if (name == "scratch-deadline") testReferenceScratchMissDeadlineIsIndependent();
    else if (name == "multi-bad-tail") testReferenceMultiBadRetainsChargeTailPenalty();
    else if (name == "backspin-hcn-state") testLr2HellChargeBackspinUsesOppositePressedState();
    else if (name == "backspin-continuation") testLr2ChargeBackspinConsumesSyntheticPress();
    else if (name == "scratch-release") testReferenceScratchReleaseAndChargeTailMiss();
    else if (name == "long-release") testReferenceLongNoteReleaseFairness();
    else if (name == "hcn-head") testReferenceHellChargeStartsAfterHeadJudgement();
    else if (name == "hcn-cadence") testReferenceHellChargeUpdateCadence();
    else if (name == "hcn-crossing") testReferenceHellChargeHeadCrossingUsesUpdateDelta();
    else if (name == "input-before-miss") testReferenceInputPrecedesAutomaticMisses();
    else if (name == "played-poor") testReferencePlayedNotesCanReceiveEmptyPoor();
    else if (name == "pms-margin") testReferencePmsSingleMissAndReleaseMargin();
    else if (name == "recovery-capacity") testRecoveryTransactionsLatchReplayCapacityFailure();
    else if (name == "pms-recovery") testReferencePmsBadCanBeRecovered();
    else return 2;
    return 0;
  }
  testQuickRetryAllowsHellChargeBalanceReset();
  testQuickRetryBudgetsLr2EarlyHellChargeCredit();
  testQuickRetryCacheTracksUnpassedZeroTimeHellCharge();
  testQuickRetryCacheResolvesManualClassicRelease();
  testQuickRetryCacheMatchesLongNoteTransitions();
  testLegacyAdjacentHcnAudio();
  testLr2SkippedInitialMineStillAllowsCompletion();
  testDefinitionUsesDemotedNormalNote();
  testSelectedModeFinalizesMalformedHold();
  testParsedExtremeTimingRemainsSafeAfterNegativePreroll();
  testExtremeTimelineDeadlinesDoNotWrapIntoThePast();
  testDetachedLongNotePartnersFollowReferenceTraversal();
  testReferenceChargeMissIsAtomicBeforeSurvivalFailure();
  testReferenceEmptyPoorRetainsCloserPlayedNote();
  testReferenceLr2EmptyPoorRetainsCloserPlayedNote();
  testReferencePlayedNotesCanReceiveEmptyPoor();
  testReferencePmsBadCanBeRecovered();
  testReferencePmsSingleMissAndReleaseMargin();
  testRecoveryTransactionsLatchReplayCapacityFailure();
  testReferenceScratchMissDeadlineIsIndependent();
  testReferenceMultiBadRetainsChargeTailPenalty();
  testReferenceScratchReleaseAndChargeTailMiss();
  testReferenceLongNoteReleaseFairness();
  testReferenceHellChargeStartsAfterHeadJudgement();
  testReferenceHellChargeUpdateCadence();
  testReferenceHellChargeHeadCrossingUsesUpdateDelta();
  testReferenceInputPrecedesAutomaticMisses();
  testCompiledJudgePreservesResolvedWindows();
  testReferenceEarlyCandidateCutoffIsExclusive();
  testGameplayGraphAuthorityUsesPinnedBucketsRingAndReplayOrder();
  testGameplayGraphGaugeHistorySamplesEveryTypeEveryHalfSecond();
  testManualKeysoundSelectionUsesFutureThenLastWithMainTies();
  testDefinitionKeysoundIndexExcludesTailsAndLandmines();
  testDefinitionSceneLookupAndScratchRoles();
  testDefinitionUsesStableIdsAndLaneIndices();
  testEmptyValidLaneCommitsPressAndReleaseIntents();
  testCandidateSelectionIsLaneIndexed();
  testRejectedTransactionsResetLatestSearchStats();
  testCompensationAndPriorityMatchCurrentRules();
  testPracticeRangeIsHalfOpenBeforeLaneMutation();
  testEqualTimeLowestKeepsMainLanePrecedence();
  testEqualTimeFollowsLatePriorityModes();
  testReleaseSearchStopsAtPracticeEnd();
  testPressCommitsStateAndSoundTogether();
  testTransactionsOwnScoreGaugeAndPostStateReplay();
  testBadAndPoorTransactionsMatchStandaloneScoreState();
  testClassicLongHeadDefersJudgeButStillCommitsSoundAndHolding();
  testPressDoesNotClaimLongTail();
  testLongTailCannotMaskLaterPressCandidateForAnyPriorityMode();
  testLegacyLongHeadVoiceControls();
  testScratchHcnAudioUsesAggregateHeldState();
  testLateFailedReleaseHeadVoiceControls();
  testBmsonAuthoredReleaseSound();
  testClassicReleaseCommitsOneJudgeAndTailSound();
  testKeyboardWheelChargeTailsReleaseWithoutReversal();
  testChargeScratchRequiresBackspinRelease();
  testParitySummaryDetectsPerturbedIdentityAndPayload();
  testEmptyValidLaneMatchesCurrentController();
  testTwoLaneEqualTimePressMatchesCurrentController();
  testManualKeysoundFallbackMatchesAcrossAuthorities();
  testInvisibleNotesChangeManualKeysoundWithoutJudgement();
  testFallbackTieAndNoWavDoNotSkipSelection();
  testLongTailIsNotAManualPressKeysound();
  testPreparationTransactionsOnlyChangeLaneReplayVisualAndSound();
  testLegacyPreparationControllerCommitsSoundAndHeldStateOnly();
  testLaneControllerEmitsOnlyLanePresentationEvents();
  testCurrentPressParityMatrix();
  testCurrentReleaseParityMatrix();
  testSharedNoteRoleClassification();
  testLr2CandidateFilterGoldenClusters();
  testLr2RepeatedKpoorAndStrictAutomaticPoor();
  testRepeatedChordsFitRealtimeGaugeHistory();
  testLr2MultiBadBatchAndFixedSelection();
  testLr2MultiBadCompletesOneInputBeforeSurvivalFailure();
  testLr2MultiBadLongHeadConsumesTail();
  testBeatorajaStillEmitsOnePrioritySelectedTransaction();
  testLegacyControllerUsesSharedLr2BatchResolution();
  testLegacyControllerLr2MultiBadLongHeadConsumesTail();
  testLr2HellChargeBackspinUsesOppositePressedState();
  testLr2ChargeBackspinConsumesSyntheticPress();
  testLr2LongTailBoundaryTableAcrossAuthorities();
  testLr2ClassicLongNoteStoresAndUsesAcceptedHeadJudge();
  testLr2RejectedLongHeadClearsEarlierCandidate();
  testLr2ConfiguredAlgorithmsSelectDifferentCandidates();
  testLr2ScratchCandidatesUseScratchTimingEdges();
  testLr2ClassicBadReleaseReportsReleaseTiming();
  testLr2ChargeAndHellChargeCommitHeadAndTailSeparately();
  testFailedPracticeGaugeStopsBeforeFirstNote();
  testPracticeSeekSkipsExcludedLanePrefix();
  testGaugeGraphUsesPreJudgementSamplesAcrossSeek();
  testLr2AutoplayStartsAndDelayedUpdates();
  testLr2AutoplayAndReplayStyleLongNoteSequences();
  testAutoplayNormalReleaseCarriesSourceTimeWithoutReplay();
  return 0;
}
