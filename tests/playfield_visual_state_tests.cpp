#include "scene/play/PlayfieldChartVisualModel.h"
#include "scene/play/PlayfieldVisualState.h"
#include "scene/play/TouchVisualization.h"

#include "bms_parser.hpp"
#include "support/AllocationFailure.h"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>

namespace {

void require(bool condition, const char *message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}

void testPresentationMetadataCacheAndSnapshotLifetime() {
  PlayfieldPresentationMetadataCache cache;
  PlayfieldPlayOptionSelection options{.option = "RANDOM", .seed = 123};
  std::array<std::string_view, 2> titles{
      "First course title long enough to allocate",
      "Second course title long enough to allocate"};
  int formatCalls = 0;
  const auto format = [&](const PlayfieldPlayOptionSelection &selection) {
    ++formatCalls;
    return selection.option.value_or("NORMAL") + " #" +
           std::to_string(selection.seed.value_or(0)) + " / " +
           selection.option2.value_or("NORMAL") + " #" +
           std::to_string(selection.seed2.value_or(0));
  };
  const auto original = cache.get(options, titles, format);
  std::size_t allocations = 0;
  bool reused = true;
  {
    test_support::AllocationSizeObserver observer;
    for (int frame = 0; frame < 4; ++frame) {
      reused = reused && cache.get(options, titles, format) == original;
      PlayfieldAuthorityUpdate authority;
      authority.presentationMetadata = original;
      const auto copied = authority;
      reused = reused && copied.presentationMetadata == original;
    }
    allocations = observer.count();
  }
  require(reused && allocations == 0 && formatCalls == 1,
          "unchanged metadata shares storage without formatting or allocations");
  const auto originalLabel = original->playOptionLabel;
  options.seed = 456;
  auto changed = cache.get(options, titles, format);
  require(changed != original && changed->playOptionLabel != originalLabel &&
              original->playOptionLabel == originalLabel,
          "seed changes replace metadata while preserving retained labels");
  options.option = "MIRROR";
  auto previous = changed;
  changed = cache.get(options, titles, format);
  require(changed != previous && changed->playOptionLabel == "MIRROR #456 / NORMAL #0",
          "first-player option alone invalidates metadata");
  options.option2 = "S-RANDOM";
  previous = changed;
  changed = cache.get(options, titles, format);
  require(changed != previous && changed->playOptionLabel == "MIRROR #456 / S-RANDOM #0",
          "second-player option alone invalidates metadata");
  options.seed2 = 789;
  previous = changed;
  changed = cache.get(options, titles, format);
  require(changed != previous && changed->playOptionLabel == "MIRROR #456 / S-RANDOM #789",
          "second-player seed alone invalidates metadata");
  titles[1] = "Replacement course stage";
  const auto nextCourse = cache.get(options, titles, format);
  require(nextCourse->courseStageTitles[1] == titles[1] &&
              original->courseStageTitles[1] != titles[1],
          "title changes replace metadata without mutating old course frames");
  const auto singleChart = cache.get(options, {}, format);
  require(singleChart->courseStageTitles.empty() &&
              nextCourse->courseStageTitles.size() == 2,
          "leaving a course clears current titles but retains old course data");

  PlayfieldAuthorityUpdate shared;
  shared.presentationMetadata = original;
  PlayfieldAuthorityUpdate legacy;
  legacy.playOptionLabel = original->playOptionLabel;
  legacy.courseStageTitles = original->courseStageTitles;
  require(shared == legacy, "authority equality compares effective metadata values");
  shared.goalPacemakerSelected = true;
  require(!(shared == legacy), "GOAL override participates in authority equality");
  shared.goalPacemakerSelected = false;
  PlayfieldChartVisualModel model;
  PlayfieldVisualStateStore store(model);
  store.applyAuthorityUpdate(shared);
  const auto retained = store.capture({.serial = 1});
  shared.presentationMetadata = singleChart;
  require(!(shared == legacy), "new metadata content changes authority equality");
  store.applyAuthorityUpdate(shared);
  const auto nextFrame = store.capture({.serial = 2});
  require(retained.authority.presentationMetadata == original &&
              nextFrame.authority.presentationMetadata == singleChart &&
              retained.authority.resolvedCourseStageTitles().size() == 2 &&
              nextFrame.authority.resolvedCourseStageTitles().empty(),
          "store captures retain immutable metadata across authority updates");
  shared.presentationMetadata.reset();
  shared.playOptionLabel = "Legacy preview";
  shared.courseStageTitles = {"Legacy stage"};
  require(shared.resolvedPlayOptionLabel() == "Legacy preview" &&
              shared.resolvedCourseStageTitles() == std::vector<std::string>{"Legacy stage"},
          "clearing shared metadata restores preview/export owning-field fallback");
}

bms_parser::TimeLine *addTimeline(bms_parser::Measure &measure,
                                  long long timingMicros, double beat,
                                  double bpm, double scroll = 1.0) {
  auto *timeline = new bms_parser::TimeLine(8, false);
  timeline->Timing = timingMicros;
  timeline->BeatPosition = beat;
  timeline->Bpm = bpm;
  timeline->Scroll = scroll;
  measure.TimeLines.push_back(timeline);
  return timeline;
}

struct ChartFixture {
  bms_parser::Chart chart;
  bms_parser::Note *normal = nullptr;
  bms_parser::Note *invisible = nullptr;
  bms_parser::LandmineNote *mine = nullptr;
  bms_parser::LongNote *longHead = nullptr;
  bms_parser::LongNote *longTail = nullptr;

  ChartFixture() {
    chart.Meta.SHA256 = std::string(64, 'a');
    chart.Meta.KeyMode = 7;
    chart.Meta.Title = "Snapshot Song";
    chart.Meta.SubTitle = "Immutable Mix";
    chart.Meta.Artist = "Pointer Free";
    chart.Meta.SubArtist = "Value Copy";
    chart.Meta.Genre = "TEST";
    chart.Meta.Bpm = 120.0;

    auto *measure = new bms_parser::Measure();
    auto *first = addTimeline(*measure, 0, 0.0, 120.0, 1.0);
    first->IsFirstInMeasure = true;
    normal = new bms_parser::Note(1);
    invisible = new bms_parser::Note(2);
    mine = new bms_parser::LandmineNote(12.0F);
    first->SetNote(1, normal);
    first->SetInvisibleNote(2, invisible);
    first->SetLandmineNote(3, mine);

    auto *bgaOnly = addTimeline(*measure, 500'000, 1.0, 120.0, 2.0);
    bgaOnly->BgaBase = 7;

    auto *headTimeline =
        addTimeline(*measure, 1'000'000, 2.0, 150.0, 2.0);
    auto *tailTimeline =
        addTimeline(*measure, 2'000'000, 4.0, 150.0, 0.5);
    longHead = new bms_parser::LongNote(
        3, bms_parser::LongNoteType::HellChargeNote);
    longTail = new bms_parser::LongNote(
        3, bms_parser::LongNoteType::HellChargeNote);
    longHead->Tail = longTail;
    longTail->Head = longHead;
    headTimeline->SetNote(4, longHead);
    tailTimeline->SetNote(4, longTail);
    chart.Measures.push_back(measure);
  }
};

const ChartVisualNote *noteFor(const PlayfieldChartVisualModel &model,
                               int lane, ChartVisualNoteKind kind) {
  for (const auto &note : model.notes) {
    if (note.lane == lane && note.kind == kind) {
      return &note;
    }
  }
  return nullptr;
}

const PresentationTouchPoint *touchFor(
    const std::vector<PresentationTouchPoint> &touches, long long fingerId,
    ReplayTouchAction action) {
  const auto it = std::ranges::find_if(
      touches, [fingerId, action](const PresentationTouchPoint &touch) {
        return touch.fingerId == fingerId && touch.action == action;
      });
  return it == touches.end() ? nullptr : &*it;
}

void testGameplaySkinIrProviderNameUsesFirstConfiguredProvider() {
  std::map<std::string, ir::IrProviderSettings> providers{
      {"tachi", {.enabled = false}}};
  require(gameplaySkinFirstIrProviderName(providers) == "tachi",
          "gameplay irname retains the first persisted provider even when it "
          "is disabled");

  providers.clear();
  require(gameplaySkinFirstIrProviderName(providers).empty(),
          "gameplay irname remains empty when no provider configuration "
          "exists");
}

void testChartModelOwnsStablePointerFreeValues() {
  ChartFixture fixture;
  const auto model = buildPlayfieldChartVisualModel(fixture.chart, 0);

  require(model.chartSha256 == std::string(64, 'a') && model.keyCount == 7,
          "chart identity and key count are copied");
  require(model.laneOrder == fixture.chart.Meta.GetTotalLaneIndices(),
          "authored lane order is copied by value");
  require(model.text.title == "Snapshot Song" &&
              model.text.subtitle == "Immutable Mix" &&
              model.text.artist == "Pointer Free" &&
              model.text.subartist == "Value Copy" &&
              model.text.fullArtist == "Pointer Free Value Copy" &&
              model.text.genre == "TEST",
          "all gameplay chart strings, including Beatoraja fullartist, are copied");
  require(model.text.auditedStringProperties.at(12) ==
              "Snapshot Song Immutable Mix" &&
              model.text.auditedStringProperties.at(13) == "TEST" &&
              model.text.auditedStringProperties.at(14) == "Pointer Free" &&
              model.text.auditedStringProperties.at(15) == "Value Copy",
          "Task 1 audited chart string properties are preserved exactly");
  require(model.runtimeStrings() ==
              std::vector<std::string>{"Snapshot Song", "Immutable Mix",
                                       "Pointer Free", "Value Copy",
                                       "Pointer Free Value Copy", "TEST",
                                       "Snapshot Song Immutable Mix"},
          "runtime glyph strings are stable and deduplicated");
  require(model.timelines.size() == 4 && model.scrollPrefix.size() == 4 &&
              model.timelines[1].bgaOnly &&
              model.timelines[0].sectionLine &&
              model.timelines[2].scrollPosition == 3.0 &&
              model.scrollPrefix[3] == 7.0,
          "timeline identities, BGA-only rows, and scroll prefixes are copied");

  const auto *normal = noteFor(model, 1, ChartVisualNoteKind::Normal);
  const auto *invisible = noteFor(model, 2, ChartVisualNoteKind::Invisible);
  const auto *mine = noteFor(model, 3, ChartVisualNoteKind::Mine);
  const ChartVisualNote *head = nullptr;
  const ChartVisualNote *tail = nullptr;
  for (const auto &note : model.notes) {
    if (note.kind == ChartVisualNoteKind::LongHead) {
      head = &note;
    } else if (note.kind == ChartVisualNoteKind::LongTail) {
      tail = &note;
    }
  }
  require(normal != nullptr && normal->kind == ChartVisualNoteKind::Normal &&
              invisible != nullptr &&
              invisible->kind == ChartVisualNoteKind::Invisible &&
              mine != nullptr && mine->mineDamage == 12 &&
              head != nullptr && tail != nullptr &&
              head->pairId == tail->id && tail->pairId == head->id &&
              head->longNoteMode == ChartLongNoteMode::HCN &&
              tail->longNoteMode == ChartLongNoteMode::HCN,
          "normal, invisible, and paired HCN values use stable IDs");

  fixture.chart.Meta.Title = "Mutated Host Title";
  fixture.normal->IsDead = true;
  require(model.text.title == "Snapshot Song" && !model.notes.empty(),
          "model values do not alias parser or chart state");
}

void testLongNoteModeUsesChartThenOverridePrecedence() {
  ChartFixture fixture;
  fixture.longHead->SetType(bms_parser::LongNoteType::Undefined);
  fixture.longTail->SetType(bms_parser::LongNoteType::Undefined);

  fixture.chart.Meta.LnMode = 2;
  const auto chartMode = buildPlayfieldChartVisualModel(fixture.chart, 3);
  const auto *chartModeHead =
      noteFor(chartMode, 4, ChartVisualNoteKind::LongHead);
  require(chartModeHead != nullptr &&
              chartModeHead->longNoteMode == ChartLongNoteMode::CN,
          "authored chart LN mode takes precedence over the user override");

  fixture.chart.Meta.LnMode = 0;
  const auto overrideMode = buildPlayfieldChartVisualModel(fixture.chart, 3);
  const auto *overrideHead =
      noteFor(overrideMode, 4, ChartVisualNoteKind::LongHead);
  require(overrideHead != nullptr &&
              overrideHead->longNoteMode == ChartLongNoteMode::HCN,
          "user LN mode resolves undefined chart long notes");

  const auto defaultMode = buildPlayfieldChartVisualModel(fixture.chart, 0);
  const auto *defaultHead =
      noteFor(defaultMode, 4, ChartVisualNoteKind::LongHead);
  require(defaultHead != nullptr &&
              defaultHead->longNoteMode == ChartLongNoteMode::LN,
          "undefined long-note mode has a stable classic-LN fallback");
}

void testChartModelPublishesPinnedGraphSourceShapes() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.Bpm = 120.0;
  chart.Meta.MinBpm = 60.0;
  chart.Meta.MaxBpm = 180.0;
  chart.Meta.TotalNotes = 4;
  auto *measure = new bms_parser::Measure();

  auto *normal = addTimeline(*measure, 0, 0.0, 120.0);
  normal->SetNote(1, new bms_parser::Note(1));
  normal->SetNote(2, new bms_parser::Note(4));
  auto *stop = addTimeline(*measure, 1'000'000, 1.0, 180.0, -0.5);
  stop->StopLength = 144.0;
  stop->SetNote(7, new bms_parser::Note(2));
  addTimeline(*measure, 1'500'000, 1.5, 180.0, -0.5);
  auto *headTimeline = addTimeline(*measure, 2'000'000, 2.0, 60.0, 4.0);
  auto *tailTimeline = addTimeline(*measure, 4'000'000, 4.0, 60.0, 4.0);
  auto *head = new bms_parser::LongNote(
      3, bms_parser::LongNoteType::LongNote);
  auto *tail = new bms_parser::LongNote(
      3, bms_parser::LongNoteType::LongNote);
  head->Tail = tail;
  tail->Head = head;
  headTimeline->SetNote(2, head);
  tailTimeline->SetNote(2, tail);
  auto *mine = addTimeline(*measure, 5'000'000, 5.0, 60.0, 4.0);
  mine->SetLandmineNote(3, new bms_parser::LandmineNote(5.0F));
  chart.Measures.push_back(measure);

  const auto model = buildPlayfieldChartVisualModel(chart, 1);
  const auto &graph = model.skinGameplayGraph;
  require(graph.normalDistribution.size() == 7 &&
              graph.normalDistribution[0][5] == 2 &&
              graph.normalDistribution[1][2] == 1 &&
              graph.normalDistribution[2][3] == 1 &&
              graph.normalDistribution[2][4] == 0 &&
              graph.normalDistribution[3][4] == 1 &&
              graph.normalDistribution[4][4] == 1 &&
              graph.normalDistribution[5][6] == 1 &&
              graph.normalDistribution[6] == SkinNormalDistribution{},
          "normal distribution retains the pinned seven source buckets");
  require(graph.mainBpm == 120.0 && graph.minimumBpm == 120.0 &&
              graph.maximumBpm == 240.0,
          "BPM graph derives extrema from emitted BPM-scroll speeds and "
          "ignores non-positive speeds for its minimum");
  require(graph.bpmSeries.size() == 8 &&
              graph.bpmSeries[0].synthetic &&
              graph.bpmSeries[0].graphSpeed == 120.0 &&
              graph.bpmSeries[2].chartTimeMicros == 1'000'000 &&
              graph.bpmSeries[2].sourceOrder == 1 &&
              graph.bpmSeries[2].bpmTimesScroll == -90.0 &&
              graph.bpmSeries[2].stopMicros == 1'000'000 &&
              graph.bpmSeries[2].emitsGraphPoint &&
              graph.bpmSeries[2].graphSpeed == 0.0 &&
              graph.bpmSeries[3].chartTimeMicros == 1'500'000 &&
              graph.bpmSeries[3].graphSpeed == -90.0 &&
              graph.bpmSeries[4].chartTimeMicros == 2'000'000 &&
              graph.bpmSeries[4].graphSpeed == 240.0 &&
              graph.bpmSeries.back().synthetic &&
              graph.bpmSeries.back().chartTimeMicros == 5'000'000,
          "BPM graph retains source order, negative scroll, stop, transitions, and terminal point");
}

void testVisualStateGraphSnapshotsDetachAtProducerUpdates() {
  ChartFixture fixture;
  const auto model = buildPlayfieldChartVisualModel(fixture.chart, 0);
  PlayfieldVisualStateStore store(model);
  SkinGameplayDynamicGraphState dynamic;
  dynamic.judgementDistribution.assign(
      model.skinGameplayGraph.judgementDistributionSeconds, {});
  dynamic.earlyLateDistribution.assign(
      model.skinGameplayGraph.judgementDistributionSeconds, {});
  dynamic.judgementDistribution[0][1] = 3;
  const auto normalIndex =
      static_cast<std::size_t>(gaugeTypeIndex(GaugeType::Normal));
  dynamic.gaugeHistories[normalIndex] = {20.0F, 44.0F};
  store.applyGameplayGraphState(dynamic);

  const auto captured = store.capture({.serial = 1});
  dynamic.judgementDistribution[0][1] = 9;
  dynamic.gaugeHistories[normalIndex].back() = 99.0F;
  store.applyGameplayGraphState(dynamic);

  require(captured.skinGameplayGraph.chart != nullptr &&
              captured.skinGameplayGraph.dynamic != nullptr &&
              captured.skinGameplayGraph.dynamic
                      ->judgementDistribution[0][1] == 3 &&
              captured.skinGameplayGraph.dynamic
                      ->gaugeHistories[normalIndex]
                      .back() == 44.0F,
          "captured graph state remains immutable after a later producer update");
}

struct ObservingPresentation final : IPlayfieldPresentationEvents {
  const PlayfieldVisualStateStore *store = nullptr;
  int pressCount = 0;
  int releaseCount = 0;
  int judgeCount = 0;
  bool observedStoreFirst = true;

  void onLanePressed(int lane, JudgeResult, long long eventMicros) override {
    ++pressCount;
    const auto snapshot = store->capture({});
    observedStoreFirst =
        observedStoreFirst && snapshot.lanes.at(2).pressed &&
        snapshot.lanes.at(2).pressMicros == eventMicros && lane == 1;
  }

  void onLaneReleased(int lane, long long eventMicros) override {
    ++releaseCount;
    const auto snapshot = store->capture({});
    observedStoreFirst =
        observedStoreFirst && !snapshot.lanes.at(2).pressed &&
        snapshot.lanes.at(2).releaseMicros == eventMicros && lane == 1;
  }

  void onJudge(JudgeResult judge, int combo, int score,
               PlayfieldJudgeEventClock clock,
               bool) override {
    ++judgeCount;
    const auto snapshot = store->capture({});
    observedStoreFirst =
        observedStoreFirst && snapshot.lastJudge.judgement == judge.judgement &&
        snapshot.combo == combo && snapshot.score == score &&
        snapshot.lastJudgeVisualMicros == clock.visualTimeMicros;
  }
};

void testVisualStateCaptureAndFanoutAreCoherentValueSnapshots() {
  ChartFixture fixture;
  const auto model = buildPlayfieldChartVisualModel(fixture.chart, 0);
  PlayfieldVisualStateStore store(model);

  PlayfieldPresentationConfig configuration{
      .visibleTimeDurationMilliseconds = 875,
      .visibleTimeUseMilliseconds = true,
      .hispeedFixMode = AppSettings::HiSpeedFixMode::Main,
      .playAreaWidth = 6.5F,
      .scratchLaneOnRight = true,
      .laneBeamsEnabled = false,
      .laneCoverHispeedFactor = 0.78F,
      .laneBeamLengthPercent = 73,
      .noteStartPositionPercent = 22,
      .laneBeamClockUsesRenderTime = true,
      .showInvisibleNotes = true,
      .judgementIndicatorEnabled = false,
      .judgementIndicatorY = 0.25F,
      .judgementIndicatorWidthScale = 1.5F,
      .judgementIndicatorHudMode = true,
      .judgementIndicatorRangeMilliseconds = 180,
      .judgementTextY = 0.35F,
      .judgementTimingY = 0.45F,
      .judgementTextSizePercent = 150,
      .judgementTextBold = true,
      .judgementTimingSizePercent = 75,
      .judgementTimingBold = true,
      .pacemakerDiffY = 0.75F,
      .pacemakerDiffSizePercent = 450,
      .pacemakerDiffBold = false,
      .judgementCounterEnabled = true,
      .judgementCounterPosition =
          AppSettings::JudgementCounterPosition::Left,
      .fastSlowCriteria =
          AppSettings::JudgementTimingDisplayCriteria::BadOrBelow,
      .millisecondsCriteria =
          AppSettings::JudgementTimingDisplayCriteria::PGreatOrBelow,
      .gaugeBarPosition = AppSettings::GaugeBarPosition::Right,
      .touchVisualizationEnabled = true,
      .replayGhostRenderingEnabled = false,
  };
  store.setConfiguration(configuration);

  PlayfieldAuthorityUpdate authority;
  authority.currentBpm = 175.0;
  authority.judgementCounters[PGreat] = 4;
  authority.comboBreak = 2;
  authority.gaugeType = GaugeType::Hard;
  authority.gaugeAutoShift = GaugeAutoShiftMode::SurvivalToGroove;
  authority.currentGauge = 64.5F;
  authority.gaugeRules.totalNotes = 321;
  authority.pacemakerTarget = {.enabled = true, .label = "AA"};
  authority.pacemakerStatus = {.enabled = true, .label = "AA", .delta = 12};
  authority.playOptionLabel = "MIRROR";
  authority.autoPlayMarkVisible = true;
  authority.startLaneIndicators = {1, 2};
  authority.startLaneIndicatorsVisible = true;
  authority.laneCoverPercent = 24;
  authority.resetLaneCoverVisibleTimeReference = true;
  store.applyAuthorityUpdate(authority);
  store.setSceneStartMicros(10);
  store.setPlayStartMicros(20);

  const auto firstNoteId = model.notes.front().id;
  store.setNoteState({.id = firstNoteId,
                      .judged = true,
                      .dead = false,
                      .longActive = false,
                      .longDamaged = false,
                      .longReactive = false});
  const auto *longHead = noteFor(model, 4, ChartVisualNoteKind::LongHead);
  const auto *mine = noteFor(model, 3, ChartVisualNoteKind::Mine);
  require(longHead != nullptr && mine != nullptr,
          "fixture exposes stable long-note and mine identities");
  store.setNoteState({.id = longHead->id,
                      .judged = true,
                      .dead = false,
                      .playedTimeMicros = 777,
                      .longActive = true,
                      .longDamaged = true,
                      .longReactive = true});
  store.setNoteState({.id = mine->id, .judged = true, .dead = true});
  store.setLiveTouchPoint(9, ReplayTouchAction::Down, 0.25F, 0.75F, 33);

  ObservingPresentation first;
  first.store = &store;
  ObservingPresentation second;
  second.store = &store;
  PlayfieldPresentationEventFanout fanout(store, first);
  fanout.onLanePressed(1, JudgeResult(PGreat, -250), 0);
  fanout.onJudge(JudgeResult(Great, 1'500), 7, 42,
                 {.songTimeMicros = 100,
                  .visualTimeMicros = 125,
                  .bgaTimeMicros = 150},
                 true);
  fanout.onLaneReleased(1, 200);
  fanout.setPresentationSink(second);
  fanout.onLanePressed(1, JudgeResult(None, 0), 300);

  const PlayfieldFrameClock clock{.serial = 99,
                                  .visualTimeMicros = 1'000,
                                  .gameplayTimeMicros = 900,
                                  .replayTouchTimeMicros = 800,
                                  .bgaTimeMicros = 700};
  const auto captured = store.capture(clock);
  const auto capturedLong = std::ranges::find_if(
      captured.notes,
      [longHead](const auto &note) { return note.id == longHead->id; });
  const auto capturedMine = std::ranges::find_if(
      captured.notes,
      [mine](const auto &note) { return note.id == mine->id; });
  require(first.pressCount == 1 && first.releaseCount == 1 &&
              first.judgeCount == 1 && second.pressCount == 1 &&
              second.releaseCount == 0 && second.judgeCount == 0 &&
              first.observedStoreFirst && second.observedStoreFirst,
          "fanout updates the store first and forwards once to only its current sink");
  require(captured.clock.serial == 99 && captured.configuration == configuration &&
              captured.authority == authority && captured.lanes.at(2).pressed &&
              captured.lanes.at(2).lastPressedJudge.judgement == None &&
              captured.lanes.at(2).pressMicros == 300 &&
              captured.lanes.at(2).releaseMicros == 200 &&
              captured.lanes.at(2).bombMicros == 0 &&
              captured.lastJudge.judgement == Great &&
              captured.lastJudgeVisualMicros == 125 && captured.combo == 7 &&
              captured.score == 42 && captured.fastSlowMicros == 1'500 &&
              captured.notes.front().id == firstNoteId &&
              captured.notes.front().judged &&
              capturedLong != captured.notes.end() &&
              capturedLong->playedTimeMicros == 777 &&
              capturedLong->longActive && capturedLong->longDamaged &&
              capturedLong->longReactive &&
              capturedMine != captured.notes.end() && capturedMine->judged &&
              capturedMine->dead && captured.touches.size() == 1 &&
              captured.touches.front().fingerId == 9 &&
              captured.sceneStartMicros == 10 && captured.playStartMicros == 20,
          "captured frame contains the coherent configuration, authority, event, note, touch, and timer values");

  store.clearLiveTouchPoints();
  store.setSceneStartMicros(999);
  fanout.onLaneReleased(1, 400);
  require(captured.touches.size() == 1 && captured.sceneStartMicros == 10 &&
              captured.lanes.at(2).releaseMicros == 200,
          "a captured DTO remains immutable after later store changes");
  require(captured.lanes.at(2).keybomb.judgement == PGreat &&
              captured.lanes.at(2).keybomb.timeMicros == 0,
          "empty presses and releases preserve the judged burst");
  store.onLaneJudge(1, JudgeResult(Poor, 0), 0, 42,
                    {.visualTimeMicros = 450}, false);
  const auto miss = store.capture({});
  require(miss.lanes.at(2).keybomb.judgement == Poor &&
              miss.lanes.at(2).keybomb.timeMicros == 450,
          "misses publish a lane burst without a key press");
  require(captured.lanes.at(2).bombMicros == 0,
          "time zero is a valid bomb timestamp rather than the OFF sentinel");
  require(captured.lanes.front().pressMicros ==
              std::numeric_limits<long long>::min(),
          "untouched lane timestamps use the shared OFF sentinel");
}

void testGameplayModeAndLaneCoverAuthorityAreCapturedByValue() {
  ChartFixture fixture;
  const auto model = buildPlayfieldChartVisualModel(fixture.chart, 0);
  PlayfieldVisualStateStore store(model);

  PlayfieldAuthorityUpdate authority;
  authority.gameplayMode = PlayfieldGameplayMode::Practice;
  authority.loadingState = PlayfieldLoadingState::Loading;
  authority.laneCoverEnabled = true;
  authority.laneCoverPercent = 60;
  authority.liftEnabled = true;
  authority.liftRatio = 0.25F;
  authority.hiddenEnabled = true;
  authority.hiddenRatio = 0.40F;
  store.applyAuthorityUpdate(authority);

  const auto captured = store.capture({.serial = 41});
  authority.gameplayMode = PlayfieldGameplayMode::Replay;
  authority.loadingState = PlayfieldLoadingState::Loaded;
  authority.laneCoverEnabled = false;
  authority.laneCoverPercent = 0;
  authority.liftEnabled = false;
  authority.liftRatio = 0.0F;
  authority.hiddenEnabled = false;
  authority.hiddenRatio = 0.0F;
  store.applyAuthorityUpdate(authority);
  const auto replayCaptured = store.capture({.serial = 42});
  authority.gameplayMode = PlayfieldGameplayMode::Play;
  store.applyAuthorityUpdate(authority);
  const auto playCaptured = store.capture({.serial = 43});

  require(captured.authority.gameplayMode ==
                  PlayfieldGameplayMode::Practice &&
              captured.authority.loadingState ==
                  PlayfieldLoadingState::Loading &&
              captured.authority.laneCoverEnabled &&
              captured.authority.laneCoverPercent == 60 &&
              captured.authority.liftEnabled &&
              captured.authority.liftRatio == 0.25F &&
              captured.authority.hiddenEnabled &&
              captured.authority.hiddenRatio == 0.40F,
          "captured gameplay mode and lane-cover authority remain an "
          "immutable frame value");
  require(replayCaptured.authority.gameplayMode ==
                  PlayfieldGameplayMode::Replay &&
              replayCaptured.authority.loadingState ==
                  PlayfieldLoadingState::Loaded &&
              playCaptured.authority.gameplayMode ==
                  PlayfieldGameplayMode::Play,
          "play, replay, and practice modes remain explicit and mutually "
          "exclusive");
}

void testLaneCoverAuthorityRemainsEnabledAtZeroAmount() {
  ChartFixture fixture;
  const auto model = buildPlayfieldChartVisualModel(fixture.chart, 0);
  PlayfieldVisualStateStore store(model);

  const auto laneCover = gameplayLaneCoverAuthority(0);
  store.applyAuthorityUpdate({
      .laneCoverPercent = laneCover.percent,
      .laneCoverEnabled = laneCover.enabled,
  });

  const auto captured = store.capture({.serial = 44});
  require(captured.authority.laneCoverEnabled &&
              captured.authority.laneCoverPercent == 0,
          "the gameplay lane-cover authority stays enabled when its amount "
          "is zero");
}

void testLifecycleClocksDefaultAndResetToTheOffSentinel() {
  ChartFixture fixture;
  const auto model = buildPlayfieldChartVisualModel(fixture.chart, 0);
  PlayfieldVisualStateStore store(model);

  const auto beforeStart = store.capture({});
  require(beforeStart.authority.gameplayMode ==
                  PlayfieldGameplayMode::Unknown &&
              beforeStart.authority.loadingState ==
                  PlayfieldLoadingState::Unknown &&
              beforeStart.sceneStartMicros == kPlayfieldTimestampOff &&
              beforeStart.playStartMicros == kPlayfieldTimestampOff,
          "unstarted gameplay authority stays unknown and lifecycle clocks "
          "use the explicit OFF sentinel");

  store.setSceneStartMicros(0);
  store.setPlayStartMicros(-1'500'000);
  store.applyAuthorityUpdate({
      .gameplayMode = PlayfieldGameplayMode::Practice,
      .loadingState = PlayfieldLoadingState::Loaded,
      .laneCoverPercent = 60,
      .laneCoverEnabled = true,
  });
  const auto started = store.capture({});
  require(started.sceneStartMicros == 0 &&
              started.playStartMicros == -1'500'000 &&
              started.authority.gameplayMode == PlayfieldGameplayMode::Practice,
          "zero and negative gameplay lifecycle starts remain exact timestamps");

  store.resetModel(model);
  const auto reset = store.capture({});
  require(reset.sceneStartMicros == kPlayfieldTimestampOff &&
              reset.playStartMicros == kPlayfieldTimestampOff &&
              reset.authority.gameplayMode == PlayfieldGameplayMode::Unknown &&
              reset.authority.loadingState == PlayfieldLoadingState::Unknown &&
              !reset.authority.laneCoverEnabled &&
              reset.authority.laneCoverPercent == 0 &&
              started.sceneStartMicros == 0 &&
              started.playStartMicros == -1'500'000,
          "model reset clears lifecycle clocks and authority without mutating "
          "an older capture");
}

void testPlayTimerAuthorityIsAnImmutablePartOfTheGameplayClock() {
  ChartFixture fixture;
  PlayfieldVisualStateStore store(
      buildPlayfieldChartVisualModel(fixture.chart, 0));

  PlayfieldFrameClock clock{
      .serial = 51,
      .gameplayTimeMicros = 61'999'999,
      .playTimer = {.active = false,
                    .startMicros = 1'500'000,
                    .elapsedMillisExact = true,
                    .playtimeMillis = 130'789},
  };
  const auto inactive = store.capture(clock);

  clock.serial = 52;
  clock.playTimer.active = true;
  const auto active = store.capture(clock);
  clock.playTimer.startMicros = 60'000'000;
  clock.playTimer.playtimeMillis = 1;

  require(!inactive.clock.playTimer.active &&
              inactive.clock.playTimer.startMicros == 1'500'000 &&
              inactive.clock.playTimer.elapsedMillisExact &&
              inactive.clock.playTimer.playtimeMillis == 130'789 &&
              active.clock.playTimer.active &&
              active.clock.playTimer.startMicros == 1'500'000 &&
              active.clock.playTimer.elapsedMillisExact &&
              active.clock.playTimer.playtimeMillis == 130'789,
          "play-timer activation, start, and captured playtime remain exact "
          "immutable frame-clock authority even when initialization is already "
          "present");
}

void testLaneJudgementsSurviveCaptureAndForwardOnce() {
  PlayfieldChartVisualModel model;
  model.keyCount = 14;
  model.laneOrder = {7, 0, 1, 2, 3, 4, 5, 6, 8, 9, 10, 11, 12, 13, 14, 15};
  PlayfieldVisualStateStore store(model);
  struct Sink final : IPlayfieldPresentationEvents {
    int judges = 0;
    void onLanePressed(int, JudgeResult, long long) override {}
    void onLaneReleased(int, long long) override {}
    void onJudge(JudgeResult, int, int, PlayfieldJudgeEventClock, bool) override {
      ++judges;
    }
  } sink;
  PlayfieldPresentationEventFanout fanout(store, sink);
  fanout.onLaneJudge(0, JudgeResult(PGreat, -100), 1, 2,
                    {.visualTimeMicros = 500}, true);
  fanout.onLaneJudge(8, JudgeResult(Great, 200), 2, 3,
                    {.visualTimeMicros = 500}, true);
  const auto captured = store.capture({});
  require(captured.lanes[1].lastJudgement.combo == 1 &&
              captured.lanes[8].lastJudgement.combo == 2 &&
              captured.lanes[8].lastJudgement.sequence == 2 && sink.judges == 2,
          "same-frame DP events preserve lane identity and forward once");
  fanout.onLaneReleased(8, 600);
  fanout.onLaneJudge(15, JudgeResult(Poor, 0), 0, 3,
                    {.visualTimeMicros = 700}, false);
  const auto missed = store.capture({});
  require(missed.lanes[15].lastJudgement.judgement == Poor &&
              missed.lanes[8].lastJudgement.combo == 2 &&
              captured.lanes[15].lastJudgement.judgement == None &&
              missed.lastJudge.judgement == Poor && sink.judges == 3,
          "misses and releases retain independent immutable lane judgements");
  store.resetModel(model);
  require(store.capture({}).lanes[8].lastJudgement.sequence == 0,
          "reset clears lane judgement history");
}

void testJudgeTimingIsClampedToThePublicStateWidth() {
  ChartFixture fixture;
  const auto model = buildPlayfieldChartVisualModel(fixture.chart, 0);
  PlayfieldVisualStateStore store(model);
  store.onJudge(
      JudgeResult(Great, std::numeric_limits<long long>::max()), 1, 2,
      {.songTimeMicros = 10, .visualTimeMicros = 20, .bgaTimeMicros = 30},
      true);
  require(store.capture({}).fastSlowMicros == std::numeric_limits<int>::max(),
          "judge timing is clamped instead of overflowing its DTO field");
}

struct BgaCapturePresentation final : IPlayfieldPresentationEvents {
  const PlayfieldVisualStateStore *store = nullptr;
  bool observedCapturedMissState = false;

  void onLanePressed(int, JudgeResult, long long) override {}
  void onLaneReleased(int, long long) override {}
  void onJudge(JudgeResult, int, int, PlayfieldJudgeEventClock,
               bool) override {
    const auto captured = store->capture({});
    observedCapturedMissState =
        captured.bgaMiss.active && captured.bgaMiss.startedBgaMicros == 321 &&
        captured.bgaMiss.durationMicros == kDefaultMissLayerDurationMicros &&
        captured.bgaMiss.triggerSerial == 1;
  }
};

void testCapturedBgaMissStateTracksJudgesAndResets() {
  ChartFixture fixture;
  const auto model = buildPlayfieldChartVisualModel(fixture.chart, 0);
  PlayfieldVisualStateStore store(model);

  store.onJudge(JudgeResult(None, 0), 0, 0,
                {.songTimeMicros = 1,
                 .visualTimeMicros = 999,
                 .bgaTimeMicros = 123},
                true);
  auto captured = store.capture({});
  require(!captured.bgaMiss.active && captured.bgaMiss.triggerSerial == 0,
          "None judgements do not enter captured BGA miss state");

  store.onJudge(JudgeResult(Great, 0), 0, 1,
                {.songTimeMicros = 2,
                 .visualTimeMicros = 999,
                 .bgaTimeMicros = 0},
                true);
  captured = store.capture({});
  require(captured.bgaMiss.active && captured.bgaMiss.startedBgaMicros == 0 &&
              captured.bgaMiss.durationMicros ==
                  kDefaultMissLayerDurationMicros &&
              captured.bgaMiss.triggerSerial == 1,
          "captured BGA miss state retains a valid zero timestamp");

  store.onJudge(JudgeResult(Kpoor, 0), 0, 2,
                {.songTimeMicros = 3,
                 .visualTimeMicros = 1,
                 .bgaTimeMicros = 456},
                true);
  captured = store.capture({});
  require(captured.bgaMiss.startedBgaMicros == 456 &&
              captured.bgaMiss.triggerSerial == 2,
          "repeated Kpoor-at-zero refreshes the captured BGA miss state");

  store.resetModel(model);
  captured = store.capture({});
  require(!captured.bgaMiss.active && captured.bgaMiss.startedBgaMicros == 0 &&
              captured.bgaMiss.durationMicros ==
                  kDefaultMissLayerDurationMicros &&
              captured.bgaMiss.triggerSerial == 0,
          "model reset clears captured BGA miss state");
}

void testBgaMissStatePropagatesThroughEventFanoutBeforeCapture() {
  ChartFixture fixture;
  PlayfieldVisualStateStore store(
      buildPlayfieldChartVisualModel(fixture.chart, 0));
  BgaCapturePresentation presentation;
  presentation.store = &store;
  PlayfieldPresentationEventFanout fanout(store, presentation);

  fanout.onJudge(JudgeResult(Poor, 0), 0, 1,
                 {.songTimeMicros = 100,
                  .visualTimeMicros = 200,
                  .bgaTimeMicros = 321},
                 true);
  require(presentation.observedCapturedMissState,
          "judge fanout updates BGA miss state before presentation capture");
}

void testEventClockUsesSourceTimeAndIndependentOffsets() {
  const auto clock =
      makePlayfieldJudgeEventClock(1'000'000, 125'000, 50'000);
  require(clock == PlayfieldJudgeEventClock{.songTimeMicros = 1'000'000,
                                             .visualTimeMicros = 875'000,
                                             .bgaTimeMicros = 950'000},
          "judge clocks derive visual and BGA time once from source time");
  require(playfieldVisualEventTimeMicros(1'000'000, 125'000) == 875'000,
          "lane and judge events share the same visual-time domain");
}

void testLateMovesCannotReviveReleasedTouchVisuals() {
  ChartFixture fixture;
  for (const bool replay : {false, true}) {
    for (const bool includeDown : {false, true}) {
      PlayfieldVisualStateStore store(
          buildPlayfieldChartVisualModel(fixture.chart, 0));
      std::vector<ReplayTouchSample> samples{
          {.action = ReplayTouchAction::Down, .fingerId = 13,
           .songTimeMicros = 100'000, .x = 0.1F, .y = 0.2F},
          {.action = ReplayTouchAction::Up, .fingerId = 13,
           .songTimeMicros = 110'000, .x = 0.2F, .y = 0.3F},
          {.action = ReplayTouchAction::Move, .fingerId = 13,
           .songTimeMicros = 170'000, .x = 0.3F, .y = 0.4F}};
      if (!includeDown) samples.erase(samples.begin(), samples.begin() + 2);
      if (replay) store.setReplayTouchSamples(samples);
      else {
        for (const auto &sample : samples) {
          store.setLiveTouchPoint(sample.fingerId, sample.action, sample.x,
                                  sample.y, sample.songTimeMicros);
        }
      }
      require(store.capture({.replayTouchTimeMicros = 300'001}).touches.empty(),
              "late moves cannot leave live or replay touches dangling after lift or without a contact");
    }
  }
}

void testCancelledTouchVisualCanContinueDuringGrace() {
  ChartFixture fixture;
  for (const bool replay : {false, true}) {
    PlayfieldVisualStateStore store(
        buildPlayfieldChartVisualModel(fixture.chart, 0));
    const std::vector<ReplayTouchSample> samples{
        {.action = ReplayTouchAction::Down, .fingerId = 14,
         .songTimeMicros = 100'000, .x = 0.1F, .y = 0.2F},
        {.action = ReplayTouchAction::Cancel, .fingerId = 14,
         .songTimeMicros = 110'000, .x = 0.2F, .y = 0.3F},
        {.action = ReplayTouchAction::Move, .fingerId = 14,
         .songTimeMicros = 170'000, .x = 0.3F, .y = 0.4F},
        {.action = ReplayTouchAction::Up, .fingerId = 14,
         .songTimeMicros = 180'000, .x = 0.4F, .y = 0.5F}};
    if (replay) store.setReplayTouchSamples(samples);
    else {
      for (std::size_t i = 0; i < 3; ++i) {
        const auto &sample = samples[i];
        store.setLiveTouchPoint(sample.fingerId, sample.action, sample.x,
                                sample.y, sample.songTimeMicros);
      }
    }
    const auto resumed = store.capture({.replayTouchTimeMicros = 170'000});
    require(touchFor(resumed.touches, 14, ReplayTouchAction::Move) != nullptr,
            "a valid cancellation continuation retains its active touch visualization");
    if (!replay) {
      const auto &sample = samples.back();
      store.setLiveTouchPoint(sample.fingerId, sample.action, sample.x,
                              sample.y, sample.songTimeMicros);
    }
    require(store.capture({.replayTouchTimeMicros = 360'001}).touches.empty(),
            "a resumed cancelled touch still closes on its real lift");
  }
}

void testCancelledTouchContinuationIsIndependentOfVisualPruning() {
  ChartFixture fixture;
  for (const auto continuation : {ReplayTouchAction::Move, ReplayTouchAction::Down}) {
    const std::vector<ReplayTouchSample> samples{
        {.action = ReplayTouchAction::Down, .fingerId = 15,
         .songTimeMicros = 100'000, .x = 0.1F, .y = 0.2F},
        {.action = ReplayTouchAction::Cancel, .fingerId = 15,
         .songTimeMicros = 110'000, .x = 0.2F, .y = 0.3F},
        {.action = continuation, .fingerId = 15,
         .songTimeMicros = 400'000, .x = 0.3F, .y = 0.4F},
        {.action = ReplayTouchAction::Up, .fingerId = 15,
         .songTimeMicros = 410'000, .x = 0.4F, .y = 0.5F},
        {.action = ReplayTouchAction::Move, .fingerId = 15,
         .songTimeMicros = 420'000, .x = 0.5F, .y = 0.6F}};
    for (const bool replay : {false, true}) {
      PlayfieldVisualStateStore stepped(
          buildPlayfieldChartVisualModel(fixture.chart, 0));
      PlayfieldVisualStateStore direct(
          buildPlayfieldChartVisualModel(fixture.chart, 0));
      if (replay) {
        stepped.setReplayTouchSamples(samples);
        direct.setReplayTouchSamples(samples);
      } else {
        for (std::size_t i = 0; i < 2; ++i) {
          const auto &sample = samples[i];
          stepped.setLiveTouchPoint(sample.fingerId, sample.action, sample.x,
                                    sample.y, sample.songTimeMicros);
          direct.setLiveTouchPoint(sample.fingerId, sample.action, sample.x,
                                   sample.y, sample.songTimeMicros);
        }
      }
      require(stepped.capture({.replayTouchTimeMicros = 300'001}).touches.empty(),
              "cancelled visual finishes fading before delayed continuation");
      if (!replay) {
        const auto &sample = samples[2];
        stepped.setLiveTouchPoint(sample.fingerId, sample.action, sample.x,
                                  sample.y, sample.songTimeMicros);
        direct.setLiveTouchPoint(sample.fingerId, sample.action, sample.x,
                                 sample.y, sample.songTimeMicros);
      }
      require(touchFor(stepped.capture({.replayTouchTimeMicros = 400'000}).touches,
                       15, continuation) != nullptr &&
                  touchFor(direct.capture({.replayTouchTimeMicros = 400'000}).touches,
                           15, continuation) != nullptr,
              "continuation or a new contact is visible with or without intermediate pruning");
      if (!replay) {
        for (std::size_t i = 3; i < samples.size(); ++i) {
          const auto &sample = samples[i];
          stepped.setLiveTouchPoint(sample.fingerId, sample.action, sample.x,
                                    sample.y, sample.songTimeMicros);
        }
      }
      require(stepped.capture({.replayTouchTimeMicros = 600'001}).touches.empty(),
              "real lift retires cancellation eligibility before a stale Move");
      if (replay) {
        require(stepped.capture({.replayTouchTimeMicros = 90'000}).touches.empty() &&
                    touchFor(stepped.capture({.replayTouchTimeMicros = 400'000}).touches,
                             15, continuation) != nullptr,
                "backward seek reconstructs the same continuation ownership");
      }
    }
  }
}

void testChatterLeavesNoLiveOrReplayTouchTrail() {
  ChartFixture fixture;
  const auto model = buildPlayfieldChartVisualModel(fixture.chart, 0);
  PlayfieldVisualStateStore live(model);
  PlayfieldVisualStateStore playback(model);
  std::vector<ReplayTouchSample> recorded;
  gameplay::TouchVisualization points;
  using State = gameplay::TouchPress::State;
  using Action = replay::ReplayTouchAction;
  points.push({Action::Down, 3, 100, .2F, .3F}, {State::Accepted});
  points.push({Action::Up, 3, 200, .2F, .3F});
  points.push({Action::Down, 3, 300, .7F, .8F}, {State::Rejected});
  points.push({Action::Move, 3, 400, .7F, .9F});
  points.push({Action::Cancel, 3, 500, .7F, .9F});
  points.drain([](auto) { return State::Pending; }, [&](const auto &point) {
    const auto action = static_cast<ReplayTouchAction>(point.action);
    live.setLiveTouchPoint(point.fingerId, action, point.x, point.y, point.songTimeMicros);
    recorded.push_back({action, point.fingerId, point.songTimeMicros, point.x, point.y});
  });
  playback.setReplayTouchSamples(recorded);
  for (auto *store : {&live, &playback}) {
    const auto frame = store->capture({.replayTouchTimeMicros = 500});
    require(frame.touches.size() == 1 && frame.touches.front().action == ReplayTouchAction::Up &&
                frame.touches.front().songTimeMicros == 200 && frame.touches.front().normalizedX == .2F,
            "chatter never draws over a genuine release, including during playback");
    require(store->capture({.replayTouchTimeMicros = 180'201}).touches.empty(),
            "a rejected contact never extends the original 180 ms trail");
  }
}

void testLiveReleasedTouchesLingerThenPrune() {
  ChartFixture fixture;
  PlayfieldVisualStateStore store(
      buildPlayfieldChartVisualModel(fixture.chart, 0));

  store.setLiveTouchPoint(3, ReplayTouchAction::Down, 0.25F, 0.75F, 100);
  store.setLiveTouchPoint(3, ReplayTouchAction::Up, 0.50F, 0.60F, 200);
  store.setLiveTouchPoint(4, ReplayTouchAction::Down, 0.10F, 0.20F, 100);
  store.setLiveTouchPoint(4, ReplayTouchAction::Cancel, 0.30F, 0.40F, 200);

  const auto atLingerBoundary = store.capture({.replayTouchTimeMicros = 180'200});
  require(atLingerBoundary.touches.size() == 2 &&
              std::ranges::all_of(atLingerBoundary.touches,
                                  [](const auto &touch) {
                                    return touch.action == ReplayTouchAction::Up ||
                                           touch.action == ReplayTouchAction::Cancel;
                                  }),
          "live Up and Cancel replace active touches and remain through the linger boundary");

  const auto afterLinger = store.capture({.replayTouchTimeMicros = 180'201});
  require(afterLinger.touches.empty(),
          "live released touches prune immediately after the 180ms linger period");
}

void testHiddenReplayTouchesResumeAndRewind() {
  ChartFixture fixture;
  PlayfieldVisualStateStore store(buildPlayfieldChartVisualModel(fixture.chart, 0));
  const std::vector<ReplayTouchSample> samples{
      {.action = ReplayTouchAction::Down, .fingerId = 1,
       .songTimeMicros = 100, .x = 0.1F},
      {.action = ReplayTouchAction::Move, .fingerId = 1,
       .songTimeMicros = 200, .x = 0.3F},
      {.action = ReplayTouchAction::Move, .fingerId = 1,
       .songTimeMicros = 200, .x = 0.5F},
      {.action = ReplayTouchAction::Up, .fingerId = 1,
       .songTimeMicros = 300, .x = 0.8F}};
  auto replay = std::make_shared<ReplayData>(
      ReplayData{.touchSamples = samples, .provenance = {}});
  auto shared = verifiedReplayTouches(replay);
  require(shared && shared->data() == replay->touchSamples.data(),
          "verified touches are shared without a second allocation");
  store.setReplayTouchTimeline(std::move(shared));
  replay.reset();
  store.setConfiguration({.touchVisualizationEnabled = false});
  require(store.capture({.replayTouchTimeMicros = 150}).touches.empty(),
          "hidden touches do not populate frame snapshots");
  store.setConfiguration({.touchVisualizationEnabled = true});
  const auto resumed = store.capture({.replayTouchTimeMicros = 200});
  require(resumed.touches.size() == 1 && resumed.touches[0].normalizedX == 0.5F,
          "enabling touches catches up in stable order at the current time");
  store.setConfiguration({.touchVisualizationEnabled = false});
  require(store.capture({.replayTouchTimeMicros = 400}).touches.empty(),
          "hiding touches drops the previous visible snapshot");
  store.setConfiguration({.touchVisualizationEnabled = true});
  const auto rewound = store.capture({.replayTouchTimeMicros = 120});
  require(rewound.touches.size() == 1 && rewound.touches[0].normalizedX == 0.1F,
          "rewinding while hidden restarts the replay cursor when shown");
}

void testReplayTouchesUseCopiedStableSortedLifecycleValues() {
  ChartFixture fixture;
  PlayfieldVisualStateStore store(
      buildPlayfieldChartVisualModel(fixture.chart, 0));
  std::vector<ReplayTouchSample> samples{
      {.action = ReplayTouchAction::Up,
       .fingerId = 8,
       .songTimeMicros = 300,
       .x = 0.90F,
       .y = 0.80F},
      {.action = ReplayTouchAction::Down,
       .fingerId = 8,
       .songTimeMicros = 100,
       .x = 0.20F,
       .y = 0.30F},
      {.action = ReplayTouchAction::Move,
       .fingerId = 8,
       .songTimeMicros = 200,
       .x = 0.40F,
       .y = 0.50F},
      {.action = ReplayTouchAction::Down,
       .fingerId = 9,
       .songTimeMicros = 200,
       .x = 0.10F,
       .y = 0.20F},
      {.action = ReplayTouchAction::Move,
       .fingerId = 9,
       .songTimeMicros = 200,
       .x = 0.70F,
       .y = 0.80F},
  };
  store.setReplayTouchSamples(samples);
  samples[1].x = 0.99F;

  const auto down = store.capture({.replayTouchTimeMicros = 100});
  const auto *downTouch = touchFor(down.touches, 8, ReplayTouchAction::Down);
  require(downTouch != nullptr && downTouch->normalizedX == 0.20F &&
              downTouch->normalizedY == 0.30F,
          "replay Down advances from a copied, time-sorted touch stream");

  const auto move = store.capture({.replayTouchTimeMicros = 200});
  const auto *moveTouch = touchFor(move.touches, 8, ReplayTouchAction::Move);
  const auto *sameTimeMove =
      touchFor(move.touches, 9, ReplayTouchAction::Move);
  require(moveTouch != nullptr && moveTouch->normalizedX == 0.40F &&
              moveTouch->normalizedY == 0.50F && sameTimeMove != nullptr &&
              sameTimeMove->normalizedX == 0.70F,
          "replay Move replaces active values in stable same-timestamp input order");

  const auto up = store.capture({.replayTouchTimeMicros = 300});
  const auto *upTouch = touchFor(up.touches, 8, ReplayTouchAction::Up);
  require(up.touches.size() == 2 && upTouch != nullptr &&
              upTouch->normalizedX == 0.90F && upTouch->normalizedY == 0.80F,
          "replay Up releases the active touch into the presentation linger state");
}

void testReplayTouchRewindRebuildsLifecycleState() {
  ChartFixture fixture;
  PlayfieldVisualStateStore store(
      buildPlayfieldChartVisualModel(fixture.chart, 0));
  store.setReplayTouchSamples({
      {.action = ReplayTouchAction::Down,
       .fingerId = 12,
       .songTimeMicros = 100,
       .x = 0.25F,
       .y = 0.75F},
      {.action = ReplayTouchAction::Up,
       .fingerId = 12,
       .songTimeMicros = 300,
       .x = 0.50F,
       .y = 0.60F},
  });

  const auto released = store.capture({.replayTouchTimeMicros = 300});
  require(touchFor(released.touches, 12, ReplayTouchAction::Up) != nullptr,
          "replay reaches the released lifecycle before rewind");

  const auto rewound = store.capture({.replayTouchTimeMicros = 100});
  require(rewound.touches.size() == 1 &&
              touchFor(rewound.touches, 12, ReplayTouchAction::Down) != nullptr,
          "replay time rewind clears prior lifecycle state before replaying samples");
}

void testReleasedTouchesStayBoundedAcrossChangingFingerIds() {
  ChartFixture fixture;
  PlayfieldVisualStateStore store(
      buildPlayfieldChartVisualModel(fixture.chart, 0));
  for (long long fingerId = 0; fingerId < 512; ++fingerId) {
    store.setLiveTouchPoint(fingerId, ReplayTouchAction::Down, 0.1F, 0.2F,
                            fingerId);
    store.setLiveTouchPoint(fingerId, ReplayTouchAction::Up, 0.3F, 0.4F,
                            fingerId + 1);
  }

  require(store.capture({.replayTouchTimeMicros = 180'513}).touches.empty(),
          "released touch storage prunes stale changing finger IDs instead of growing unbounded");
}

void testTouchResetClearsLiveAndReplayState() {
  ChartFixture fixture;
  const auto model = buildPlayfieldChartVisualModel(fixture.chart, 0);
  PlayfieldVisualStateStore store(model);
  store.setReplayTouchSamples({{.action = ReplayTouchAction::Down,
                                .fingerId = 1,
                                .songTimeMicros = 0,
                                .x = 0.1F,
                                .y = 0.2F}});
  store.setLiveTouchPoint(2, ReplayTouchAction::Down, 0.3F, 0.4F, 0);
  require(store.capture({}).touches.size() == 2,
          "precondition includes separately captured live and replay touches");

  store.resetModel(model);
  require(store.capture({}).touches.empty(),
          "model reset clears live and replay touch lifecycle state cleanly");
}

void testReplayProgressionsShareAcrossAuthorityCaptureWithoutAllocations() {
  // Isolate target copying from unrelated per-frame lane/map allocations.
  // Two bounded sizes catch both fixed and progression-sized allocation work.
  for (const int notes : {32, 4096}) {
    pacemaker::Target best{.enabled = true,
                           .label = "BEST",
                           .finalScore = notes * 2,
                           .maxScore = notes * 2,
                           .totalNotes = notes,
                           .usesReplayProgression = true};
    std::vector<int> scores(static_cast<std::size_t>(notes) + 1);
    for (int index = 0; index <= notes; ++index) scores[index] = index * 2;
    best.scoreAfterNotes = pacemaker::ScoreProgression(scores);
    auto selected = best;
    selected.scoreAfterNotes = pacemaker::ScoreProgression(std::move(scores));
    require(best.scoreAfterNotes.data() != selected.scoreAfterNotes.data(),
            "fixture has two independently allocated replay progressions");
    judgement_indicator::Colorization colors;
    colors.mode = judgement_indicator::ColorizationMode::PerRange;
    colors.ranges.front().style.color = 0x123456;
    const auto originalColors = judgement_indicator::snapshotColorization(colors);
    PlayfieldVisualStateStore store;
    store.setConfiguration({.judgementIndicatorColorization = originalColors});
    store.applyAuthorityUpdate({.bestScoreTarget = best,
                                .pacemakerTarget = selected});
    auto retained = store.captureForPresentation({});
    {
      test_support::AllocationSizeObserver allocations;
      for (int frame = 1; frame <= 16; ++frame) {
        const PlayfieldAuthorityUpdate authority{
            .bestScoreTarget = best, .pacemakerTarget = selected};
        store.applyAuthorityUpdate(authority);
        store.setConfiguration({.judgementIndicatorColorization =
            judgement_indicator::snapshotColorization(colors, originalColors)});
        const auto captured = store.capture(
            {.serial = static_cast<std::uint64_t>(frame)}, false);
        const auto presented = store.captureForPresentation(captured.clock);
        const auto copied = captured;
        require(presented.authority.bestScoreTarget.scoreAfterNotes.data() ==
                    best.scoreAfterNotes.data() &&
                    presented.authority.pacemakerTarget.scoreAfterNotes.data() ==
                    selected.scoreAfterNotes.data() &&
                    copied.authority.bestScoreTarget.scoreAfterNotes.data() ==
                    best.scoreAfterNotes.data() &&
                    copied.authority.pacemakerTarget.scoreAfterNotes.data() ==
                    selected.scoreAfterNotes.data(),
                "aggregate, store, capture and frame copy share both payloads");
        require(copied.authority == authority,
                "authority equality retains all target values");
        require(copied.configuration.judgementIndicatorColorization == originalColors &&
                    presented.configuration.judgementIndicatorColorization == originalColors,
                "frame copies share the configured color ranges");
      }
      require(allocations.count() == 0 && allocations.totalBytes() == 0,
              "warmed authority/capture target path performs zero allocations");
    }

    colors.ranges.front().style.color = 0x654321;
    const auto changedColors = judgement_indicator::snapshotColorization(colors, originalColors);
    store.setConfiguration({.judgementIndicatorColorization = changedColors});
    require(changedColors != originalColors &&
                store.capture({}).configuration.judgementIndicatorColorization == changedColors &&
                retained.configuration.judgementIndicatorColorization->ranges.front().style.color == 0x123456,
            "settings edits replace color ranges while retained frames keep their original values");

    // Simulate the next course stage replacing both targets, then an attempt
    // reset and producer destruction while the old frame remains retained.
    store.applyAuthorityUpdate({.bestScoreTarget = {},
                                .pacemakerTarget = pacemaker::targetFromGrade(
                                    {.TotalNotes = 3}, "AAA"),
                                .courseMode = true,
                                .courseStageIndex = 1,
                                .courseStageCount = 2});
    const auto nextStage = store.capture({}, false);
    require(nextStage.authority.bestScoreTarget.scoreAfterNotes.empty() &&
                nextStage.authority.pacemakerTarget.label == "AAA",
            "next course stage replaces replay targets with independent rank state");
    store.resetModel({});
    best = {};
    selected = {};
    require(!store.capture({}, false).authority.pacemakerTarget.enabled &&
                pacemaker::targetScoreAtPlayedNotes(
                    retained.authority.bestScoreTarget, notes / 2) == notes &&
                pacemaker::targetScoreAtPlayedNotes(
                    retained.authority.pacemakerTarget, notes) == notes * 2,
            "old frame owns both replay payloads after replacement and reset");
  }
}

void testReplayProgressionValueEqualityAndFallbacks() {
  PlayfieldAuthorityUpdate left;
  left.bestScoreTarget = {.enabled = true, .finalScore = 5, .totalNotes = 3,
                         .usesReplayProgression = true,
                         .scoreAfterNotes = pacemaker::ScoreProgression({0, 2, 3, 5})};
  auto right = left;
  right.bestScoreTarget.scoreAfterNotes = pacemaker::ScoreProgression({0, 2, 3, 5});
  require(left == right, "separate equal progression payloads compare by content");
  right.bestScoreTarget.scoreAfterNotes = pacemaker::ScoreProgression({0, 1, 3, 5});
  require(!(left == right), "equal-sized different progression payloads differ");
  right = left;
  right.bestScoreTarget.finalScore = 6;
  require(!(left == right), "shared progression identity does not hide scalar changes");
  const auto &target = left.bestScoreTarget;
  require(pacemaker::targetScoreAtPlayedNotes(target, -1) == 0 &&
              pacemaker::targetScoreAtPlayedNotes(target, 1) == 2 &&
              pacemaker::targetScoreAtPlayedNotes(target, 9) == 5,
          "replay indexing clamps both endpoints and preserves interior score");
  right = left;
  right.bestScoreTarget.scoreAfterNotes = pacemaker::ScoreProgression({0, 2});
  require(pacemaker::targetScoreAtPlayedNotes(right.bestScoreTarget, 1) == 1,
          "invalid-size replay progression retains linear fallback");
  right.bestScoreTarget.scoreAfterNotes = {};
  require(pacemaker::targetScoreAtPlayedNotes(right.bestScoreTarget, 1) == 1 &&
              pacemaker::ScoreProgression(std::vector<int>{}) ==
                  pacemaker::ScoreProgression{},
          "empty progression has one value and retains linear fallback");
  right.bestScoreTarget.enabled = false;
  require(pacemaker::targetScoreAtPlayedNotes(right.bestScoreTarget, 3) == 0,
          "disabled targets remain off");
}

void testCustomizedPresentationConfigurationCopiesWithoutAllocations() {
  built_in_notes::ModeStyles styles;
  for (int lane = 0; lane < 48; ++lane)
    for (int type = 0; type < 12; ++type)
      styles[lane][static_cast<built_in_notes::Type>(type)] = {0x123456, 80};
  PlayfieldPresentationConfig configuration;
  configuration.builtInNotes = built_in_notes::snapshotModeStyles(styles);
  try {
    test_support::FailNextAllocation fail;
    const auto captured = configuration;
    const auto prepared = captured;
    require(prepared == configuration,
            "frame copies retain all configured note styles");
  } catch (const std::bad_alloc &) {
    require(false, "capturing and preparing customized note styles must not allocate");
  }
}

void testNoteStyleSnapshotsReuseUnchangedSettingsAndPreserveCapturedFrames() {
  using namespace built_in_notes;
  ModeStyles editable{{47, {{Type::Normal, {0x123456, 80}}}}};
  PlayfieldPresentationConfig configuration;
  configuration.builtInNotes = snapshotModeStyles(editable);
  const auto original = configuration.builtInNotes;
  {
    test_support::FailNextAllocation fail;
    configuration.builtInNotes = snapshotModeStyles(editable, original);
  }
  require(configuration.builtInNotes == original,
          "unchanged preview settings reuse the same immutable style snapshot");
  ChartFixture fixture;
  PlayfieldVisualStateStore store(buildPlayfieldChartVisualModel(fixture.chart, 0));
  store.setConfiguration(configuration);
  const auto captured = store.captureForPresentation({.serial = 1});
  editable[47][Type::Normal] = {0xABCDEF, 150};
  configuration.builtInNotes = snapshotModeStyles(editable, original);
  store.setConfiguration(configuration);
  const auto updated = store.captureForPresentation({.serial = 2});
  require(resolve(captured.configuration.builtInNotes, 47, Type::Normal, Palette::Gray) ==
              Style{0x123456, 80} &&
              resolve(updated.configuration.builtInNotes, 47, Type::Normal, Palette::Gray) ==
              Style{0xABCDEF, 150},
          "changing saved styles preserves already captured frames and updates new frames");
  configuration.builtInNotes = snapshotModeStyles({}, configuration.builtInNotes);
  require(!configuration.builtInNotes &&
              resolve(configuration.builtInNotes, 47, Type::Normal, Palette::Gray) ==
                  Style{0xCCCCCC, 100} &&
              resolve(configuration.builtInNotes, 47, Type::LongBodyOff, Palette::Gray).thickness == 80,
          "clearing style overrides restores normal-note and long-body defaults");
}

void testPresentationCaptureKeepsAnImmutableSharedNoteSnapshot() {
  ChartFixture fixture;
  const auto model = buildPlayfieldChartVisualModel(fixture.chart, 0);
  PlayfieldVisualStateStore store(model);
  const auto noteId = model.notes.front().id;
  store.setNoteState({.id = noteId, .judged = true});

  const auto before = store.captureForPresentation({.serial = 1});
  require(before.notes.empty() && before.noteStates().size() == model.notes.size() &&
              before.noteState(noteId) != nullptr &&
              before.noteState(noteId)->judged,
          "presentation capture exposes the complete note state without a "
          "per-frame vector copy");

  store.setNoteState({.id = noteId, .judged = false, .dead = true});
  const auto after = store.captureForPresentation({.serial = 2});
  require(before.noteState(noteId) != nullptr &&
              before.noteState(noteId)->judged &&
              after.noteState(noteId) != nullptr &&
              !after.noteState(noteId)->judged && after.noteState(noteId)->dead,
          "later note-state updates detach instead of mutating an already "
          "prepared presentation frame");
}

void testUnchangedNoteUpdateRetainsSharedStorage() {
  ChartFixture fixture;
  const auto model = buildPlayfieldChartVisualModel(fixture.chart, 0);
  PlayfieldVisualStateStore store(model);
  const auto before = store.captureForPresentation({});
  store.setNoteState(*before.noteState(model.notes.front().id));
  const auto after = store.captureForPresentation({});
  require(before.noteSnapshot == after.noteSnapshot,
          "unchanged note updates must not copy chart-sized shared storage");
}

void testRealtimeLongNoteActivityTracksClockAndLaneWithoutNoteCopies() {
  PlayfieldChartVisualModel model;
  model.laneOrder = {1};
  model.timelines = {{.id = 1, .timeMicros = 100},
                    {.id = 2, .timeMicros = 200}};
  model.notes = {
      {.id = 10, .timelineId = 1, .lane = 1,
       .kind = ChartVisualNoteKind::LongHead, .longNoteMode = ChartLongNoteMode::HCN},
      {.id = 11, .timelineId = 2, .lane = 1,
       .kind = ChartVisualNoteKind::LongHead, .longNoteMode = ChartLongNoteMode::HCN}};
  PlayfieldVisualStateStore store(model);
  auto before = store.captureForPresentation({}, 99);
  require(!before.realtimeLongNoteLanes->front().active &&
              !before.realtimeLongNoteLanes->front().damaged,
          "future HCN heads have no lane activity");
  auto reached = store.captureForPresentation({}, 100);
  require(reached.realtimeLongNoteLanes->front().damaged &&
              reached.noteSnapshot == before.noteSnapshot,
          "clock crossing alone marks HCN damage without copying notes");
  store.onLanePressed(1, JudgeResult(None, 0), 100);
  auto pressed = store.captureForPresentation({}, 100);
  require(pressed.realtimeLongNoteLanes->front().active &&
              pressed.realtimeLongNoteLanes->front().reactive &&
              !pressed.realtimeLongNoteLanes->front().damaged &&
              pressed.noteSnapshot == before.noteSnapshot,
          "lane changes alone reactivate HCN without note conversion");
  store.setNoteState({.id = 11, .judged = true, .longActive = true});
  store.onLaneReleased(1, 101);
  auto overlapping = store.captureForPresentation({}, 100);
  require(overlapping.realtimeLongNoteLanes->front().active &&
              overlapping.realtimeLongNoteLanes->front().damaged &&
              !overlapping.realtimeLongNoteLanes->front().reactive,
          "held early head and reached unheld head retain independent lane flags");
  require(!before.noteState(11)->judged && overlapping.noteState(11)->judged,
          "sparse updates preserve a retained old snapshot");
  auto rewind = store.captureForPresentation({}, 99);
  require(rewind.realtimeLongNoteLanes->front().active &&
              !rewind.realtimeLongNoteLanes->front().damaged,
          "display-clock rewind removes only clock-derived HCN damage");
  store.setNoteState({.id = 11, .judged = true});
  auto earlyReleased = store.captureForPresentation({}, 99);
  require(!earlyReleased.realtimeLongNoteLanes->front().active &&
              earlyReleased.realtimeLongNoteLanes->front().damaged,
          "early resolved head stays reached after release even before its timing");
  store.resetModel(model);
  require(!store.captureForPresentation({}, 99).realtimeLongNoteLanes->front().damaged,
          "attempt reset discards cached HCN reach and holding state");
}

void testLargeRealtimePresentationReusesStorageAfterFrameRelease() {
  PlayfieldChartVisualModel model;
  model.laneOrder = {1};
  for (ChartVisualId id = 1; id <= 100'000; ++id) {
    model.notes.push_back({.id = id, .lane = 1});
  }
  PlayfieldVisualStateStore store(model);
  auto previous = store.captureForPresentation({}, 0);
  const auto *storage = previous.noteSnapshot.get();
  previous.noteSnapshot.reset();
  store.setNoteState({.id = 50'000, .judged = true});
  for (int frame = 1; frame <= 8; ++frame) {
    const auto current = store.captureForPresentation({.serial = static_cast<std::uint64_t>(frame)}, frame);
    require(current.noteSnapshot.get() == storage && current.notes.empty() &&
                current.noteState(50'000)->judged && !current.noteState(100'000)->judged &&
                current.realtimeLongNoteLanes->size() == 1,
            "100k-note realtime frames reuse sparse state and only capture lane activity");
  }
}

void testFinishWaitsForAuthoredLongNoteTails() {
  using completion_celebration::Achievement;
  PlayfieldChartVisualModel model;
  model.staticMetadata.totalNotes = 2;
  model.laneOrder = {0, 1};
  model.timelines = {{.id = 1, .timeMicros = 1'000},
                     {.id = 2, .timeMicros = 2'000},
                     {.id = 3, .timeMicros = 5'000}};
  model.notes = {
      {.id = 1, .timelineId = 1, .pairId = 2, .lane = 0, .kind = ChartVisualNoteKind::LongHead},
      {.id = 2, .timelineId = 2, .pairId = 1, .lane = 0, .kind = ChartVisualNoteKind::LongTail,
       .inActiveSlot = false},
      {.id = 3, .timelineId = 1, .pairId = 4, .lane = 1, .kind = ChartVisualNoteKind::LongHead,
       .inActiveSlot = false},
      {.id = 4, .timelineId = 3, .pairId = 3, .lane = 1, .kind = ChartVisualNoteKind::LongTail,
       .inActiveSlot = false}};
  PlayfieldVisualStateStore store(model);
  PlayfieldAuthorityUpdate authority;
  authority.completionCelebrationEligible = true;
  for (const bool worker : {false, true}) {
    for (const long long offset : {-200, 200}) {
      for (const long long resolved : {1'200, 2'200}) {
        store.resetModel(model);
        store.applyAuthorityUpdate(authority);
        if (worker) store.setAuthoritativeCompletionCelebration({Achievement::Finish, resolved - offset});
        else store.observeCompletionProgress(2, resolved - offset);
        const auto before = store.capture({.visualTimeMicros = 1'500 - offset, .gameplayTimeMicros = 1'500});
        const auto expected = std::max(2'000LL, resolved) - offset;
        require(before.completionCelebration == completion_celebration::State{Achievement::Finish, expected} &&
                    before.completionCelebration.startMicros > before.clock.visualTimeMicros,
                "Finish waits for an active head's tail, including pair-only tails and visual offsets");
        const auto after = store.capture({.visualTimeMicros = 2'500 - offset, .gameplayTimeMicros = 2'500});
        require(after.completionCelebration == before.completionCelebration,
                "crossing the tail preserves the scheduled onset; late resolution is never moved earlier");
      }
    }
  }
  store.resetModel(model);
  store.applyAuthorityUpdate(authority);
  store.setAuthoritativeCompletionCelebration({Achievement::Max, 1'200});
  const PlayfieldFrameClock clock{.visualTimeMicros = 1'500, .gameplayTimeMicros = 1'500};
  require(store.capture(clock).completionCelebration.startMicros == 1'200,
          "the Finish tail gate does not change earned achievement timing");
  authority.completionCelebrationEligible = false;
  authority.completionFinishEligible = true;
  store.applyAuthorityUpdate(authority);
  require(store.capture(clock).completionCelebration == completion_celebration::State{Achievement::Finish, 2'000},
          "assisted achievements downgraded to Finish also wait for the tail");
  model.notes.clear();
  store.resetModel(model);
  store.applyAuthorityUpdate(authority);
  store.observeCompletionProgress(2, 1'200);
  require(store.capture(clock).completionCelebration.startMicros == 1'200,
          "a new chart without long notes does not retain the previous tail deadline");
}

void testCompletionCelebrationLifecycle() {
  using completion_celebration::Achievement;
  PlayfieldChartVisualModel model;
  model.staticMetadata.totalNotes = 2;
  PlayfieldVisualStateStore store(model);
  PlayfieldAuthorityUpdate authority;
  authority.completionCelebrationEligible = true;
  authority.gameplayMode = PlayfieldGameplayMode::Play;
  store.applyAuthorityUpdate(authority);
  store.onJudge({PGreat, 0}, 1, 2, makePlayfieldJudgeEventClock(100'000, 20'000), true);
  require(store.capture({}).completionCelebration.achievement == Achievement::None,
          "a chart prefix must not celebrate");
  // Classic LN heads publish input timing, not a scoring judgement.
  store.onTimingSample({PGreat, 0}, makePlayfieldJudgeEventClock(200'000, 20'000));
  require(store.capture({}).completionCelebration.achievement == Achievement::None,
          "a final long-note head must wait for its resolved tail");
  store.onJudge({Great, 0}, 2, 3, makePlayfieldJudgeEventClock(300'000, 20'000), false);
  const auto completed = store.capture({}).completionCelebration;
  require(completed.achievement == Achievement::Perfect && completed.startMicros == 280'000,
          "PGREAT/GREAT completion uses Perfect and the judgement visual clock");
  store.onJudge({Kpoor, 0}, 0, 3, makePlayfieldJudgeEventClock(400'000, 20'000), true);
  require(store.capture({}).completionCelebration == completed,
          "later empty poor must not retrigger or rewrite the celebration");
  store.resetModel(model);
  store.applyAuthorityUpdate(authority);
  require(store.capture({}).completionCelebration.achievement == Achievement::None,
          "retry/seek reset clears completion state");
  store.onJudge({PGreat, 0}, 1, 2, {100, 80, 100}, true);
  store.onJudge({PGreat, 0}, 2, 4, {200, 180, 200}, true);
  require(store.capture({}).completionCelebration ==
              completion_celebration::State{Achievement::Max, 180},
          "all-PGREAT completion earns MAX on the final visual clock");
  authority.completionCelebrationEligible = false;
  authority.completionFinishEligible = true;
  store.applyAuthorityUpdate(authority);
  require(store.capture({}).completionCelebration.achievement == Achievement::Finish,
          "assisted MAX is presented as neutral Finish");
  store.resetModel(model);
  authority.completionCelebrationEligible = true;
  authority.completionFinishEligible = false;
  store.applyAuthorityUpdate(authority);
  store.onJudge({Good, 0}, 1, 0, {}, true);
  store.onJudge({PGreat, 0}, 2, 2, {10, 10, 10}, true);
  require(store.capture({}).completionCelebration.achievement == Achievement::FullCombo,
          "GOOD completion earns Full Combo, not Perfect");
  authority.completionCelebrationEligible = false;
  store.applyAuthorityUpdate(authority);
  require(store.capture({}).completionCelebration.achievement == Achievement::None,
          "practice/assist eligibility suppresses the native celebration");
  authority.completionFinishEligible = true;
  store.applyAuthorityUpdate(authority);
  require(store.capture({}).completionCelebration.achievement == Achievement::Finish,
          "assisted whole-chart play acknowledges Finish without claiming Full Combo");
  authority.completionFinishEligible = false;
  for (const auto failure : {Bad, Poor}) {
    store.resetModel(model);
    authority.completionCelebrationEligible = true;
    store.applyAuthorityUpdate(authority);
    store.onJudge({failure, 0}, 0, 0, {}, true);
    store.observeCompletionProgress(1, 0);
    require(store.capture({}).completionCelebration.achievement == Achievement::None,
            "an incomplete failed attempt has no finish cue");
    store.onJudge({PGreat, 0}, 1, 2, {10, 10, 10}, true);
    store.observeCompletionProgress(2, 10);
    require(store.capture({}).completionCelebration == completion_celebration::State{Achievement::Finish, 10},
            "a completed chart with misses gets a neutral finish at final resolution");
    authority.failureAnimationActive = true;
    store.applyAuthorityUpdate(authority);
    require(store.capture({}).completionCelebration.achievement == Achievement::None,
            "failure presentation suppresses Finish as well as achievements");
    authority.failureAnimationActive = false;
  }
  store.resetModel(model);
  authority.gaugeRules.ruleset = GameplayRuleset::Beatoraja;
  store.applyAuthorityUpdate(authority);
  store.onJudge({PGreat, 0}, 1, 2, {}, true);
  store.onJudge({Kpoor, 0}, 0, 2, {5, 5, 5}, true);
  store.onJudge({PGreat, 0}, 1, 4, {10, 10, 10}, true);
  store.observeCompletionProgress(2, 10);
  require(store.capture({}).completionCelebration.achievement == Achievement::Finish,
          "combo-breaking empty poor gives Finish rather than a Beatoraja achievement");
  store.resetModel(model);
  store.applyAuthorityUpdate(authority);
  store.onJudge({PGreat, 0}, 2, 4, {100, 80, 100}, false);
  store.setAuthoritativeCompletionCelebration({Achievement::Perfect, 80});
  require(store.captureForPresentation({}).completionCelebration ==
              completion_celebration::State{Achievement::Perfect, 80},
          "worker completion replaces incomplete visual event history without retiming");
  authority.failureAnimationActive = true;
  store.applyAuthorityUpdate(authority);
  require(store.capture({}).completionCelebration.achievement == Achievement::None,
          "active failure suppresses a previously latched completion");
  authority.failureAnimationActive = false;
  model.staticMetadata.totalNotes = 0;
  store.resetModel(model);
  store.applyAuthorityUpdate(authority);
  store.onJudge({Kpoor, 0}, 0, 0, {}, true);
  require(store.capture({}).completionCelebration.achievement == Achievement::None,
          "empty charts must not celebrate");
}

} // namespace

int main() {
  testCompletionCelebrationLifecycle();
  testFinishWaitsForAuthoredLongNoteTails();
  testPresentationMetadataCacheAndSnapshotLifetime();
  testReplayProgressionsShareAcrossAuthorityCaptureWithoutAllocations();
  testReplayProgressionValueEqualityAndFallbacks();
  testCustomizedPresentationConfigurationCopiesWithoutAllocations();
  testNoteStyleSnapshotsReuseUnchangedSettingsAndPreserveCapturedFrames();
  testLateMovesCannotReviveReleasedTouchVisuals();
  testCancelledTouchVisualCanContinueDuringGrace();
  testCancelledTouchContinuationIsIndependentOfVisualPruning();
  testLargeRealtimePresentationReusesStorageAfterFrameRelease();
  testRealtimeLongNoteActivityTracksClockAndLaneWithoutNoteCopies();
  testUnchangedNoteUpdateRetainsSharedStorage();
  testGameplaySkinIrProviderNameUsesFirstConfiguredProvider();
  testChartModelOwnsStablePointerFreeValues();
  testLongNoteModeUsesChartThenOverridePrecedence();
  testChartModelPublishesPinnedGraphSourceShapes();
  testVisualStateGraphSnapshotsDetachAtProducerUpdates();
  testVisualStateCaptureAndFanoutAreCoherentValueSnapshots();
  testGameplayModeAndLaneCoverAuthorityAreCapturedByValue();
  testLaneCoverAuthorityRemainsEnabledAtZeroAmount();
  testLifecycleClocksDefaultAndResetToTheOffSentinel();
  testPlayTimerAuthorityIsAnImmutablePartOfTheGameplayClock();
  testLaneJudgementsSurviveCaptureAndForwardOnce();
  testJudgeTimingIsClampedToThePublicStateWidth();
  testCapturedBgaMissStateTracksJudgesAndResets();
  testBgaMissStatePropagatesThroughEventFanoutBeforeCapture();
  testEventClockUsesSourceTimeAndIndependentOffsets();
  testChatterLeavesNoLiveOrReplayTouchTrail();
  testLiveReleasedTouchesLingerThenPrune();
  testHiddenReplayTouchesResumeAndRewind();
  testReplayTouchesUseCopiedStableSortedLifecycleValues();
  testReplayTouchRewindRebuildsLifecycleState();
  testReleasedTouchesStayBoundedAcrossChangingFingerIds();
  testTouchResetClearsLiveAndReplayState();
  testPresentationCaptureKeepsAnImmutableSharedNoteSnapshot();
  return 0;
}
