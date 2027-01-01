#include "../src/ReplaySummaryFormatting.h"
#include "../src/ReplayResultStateBuilder.h"
#include "../src/ReplayAutoPlay.h"
#include "../src/ResultPresentationUtils.h"
#include "../src/scene/play/Pacemaker.h"
#include "../src/scene/play/SkinGameplayGraphState.h"

#include <array>
#include <cassert>
#include <cmath>
#include <iostream>

#define ASSERT_CONTAINS(haystack, needle, label)                               \
  if ((haystack).find(needle) == std::string::npos) {                          \
    std::cerr << label << " expected to contain " << (needle) << " in "        \
              << (haystack) << std::endl;                                      \
    return 1;                                                                  \
  }

#define ASSERT_NOT_CONTAINS(haystack, needle, label)                           \
  if ((haystack).find(needle) != std::string::npos) {                          \
    std::cerr << label << " expected not to contain " << (needle) << " in "    \
              << (haystack) << std::endl;                                      \
    return 1;                                                                  \
  }

namespace {
bms_parser::ChartMeta makeSevenKeyMeta() {
  bms_parser::ChartMeta meta;
  meta.KeyMode = 7;
  meta.IsDP = false;
  return meta;
}

void addClassicLongNote(bms_parser::Chart &chart, long long headMicros,
                        long long tailMicros, int lane) {
  auto *measure = new bms_parser::Measure();
  auto *headTimeline = new bms_parser::TimeLine(8, false);
  auto *tailTimeline = new bms_parser::TimeLine(8, false);
  headTimeline->Timing = headMicros;
  tailTimeline->Timing = tailMicros;
  auto *head = new bms_parser::LongNote(
      bms_parser::Parser::NoWav, bms_parser::LongNoteType::LongNote);
  auto *tail = new bms_parser::LongNote(
      bms_parser::Parser::NoWav, bms_parser::LongNoteType::LongNote);
  head->Tail = tail;
  tail->Head = head;
  headTimeline->SetNote(lane, head);
  tailTimeline->SetNote(lane, tail);
  measure->TimeLines.push_back(headTimeline);
  measure->TimeLines.push_back(tailTimeline);
  chart.Measures.push_back(measure);
}

bool testRecoveredPmsLongNoteRetainsHeadBad() {
  for (const int keyMode : {9, 18}) {
    bms_parser::Chart chart;
    chart.Meta.KeyMode = keyMode;
    chart.Meta.LnMode = 1;
    chart.Meta.TotalNotes = 1;
    chart.Meta.TotalLongNotes = 1;
    addClassicLongNote(chart, 1'000'000, 2'000'000, 1);
    ReplayData replay;
    replay.provenance.ruleset =
        RulesetDescriptor::For(GameplayRuleset::Beatoraja);
    replay.resultPassedNotes = 1;
    replay.events = {
        {.action = ReplayEventAction::Press, .lane = 1,
         .noteTimeMicros = 1'000'000, .songTimeMicros = 850'000,
         .judgeTimeMicros = 850'000, .judgement = Bad,
         .diffMicros = -150'000, .gauge = 20.0f},
        {.action = ReplayEventAction::Release, .lane = 1,
         .songTimeMicros = 860'000, .judgeTimeMicros = 860'000,
         .gauge = 20.0f},
        {.action = ReplayEventAction::Press, .lane = 1,
         .noteTimeMicros = 1'000'000, .songTimeMicros = 1'000'000,
         .judgeTimeMicros = 1'000'000, .judgement = PGreat,
         .gauge = 20.0f},
        {.action = ReplayEventAction::Release, .lane = 1,
         .noteTimeMicros = 2'000'000, .songTimeMicros = 2'000'000,
         .judgeTimeMicros = 2'000'000, .judgement = PGreat,
         .gauge = 30.0f, .combo = 1, .score = 2},
    };
    const auto result = replay_result::BuildResultState(chart, replay);
    const int badPoints = result.judgeCount.at(Bad) + result.judgeCount.at(Poor) +
        result.judgeCount.at(Kpoor) + chart.Meta.TotalNotes - result.stagePassedNotes;
    if (result.judgeCount.at(Bad) != 1 || result.judgeCount.at(PGreat) != 1 ||
        badPoints != 1 || result.comboBreak != 1 || result.fastCount != 1) {
      std::cerr << "a recovered PMS classic LN must retain its independent head BAD "
                << "in the exported result (key mode " << keyMode << ")" << std::endl;
      return false;
    }
  }
  return true;
}

bool testContinuingAutoShiftReplayHasNoGaugeCutoff() {
  bms_parser::Chart chart;
  chart.Meta = makeSevenKeyMeta();
  chart.Meta.TotalNotes = 100;
  chart.Meta.Total = 100.0;
  bool passed = true;
  for (const auto profile : {GaugeProfile::Standard, GaugeProfile::CourseDefault}) {
    for (const auto mode : {GaugeAutoShiftMode::BestClear,
                            GaugeAutoShiftMode::SelectToUnder,
                            GaugeAutoShiftMode::SurvivalToGroove}) {
      if (profile == GaugeProfile::Standard &&
          mode == GaugeAutoShiftMode::SurvivalToGroove) continue;
      ReplayData replay;
      replay.provenance.ruleset =
          RulesetDescriptor::For(GameplayRuleset::Beatoraja);
      replay.initialGaugeType = GaugeType::ExHard;
      replay.gaugeAutoShift = mode;
      replay.gaugeAutoShiftLowerBound = GaugeType::Hard;
      auto live = replay_result::BuildInitialGaugeState(chart, replay, profile);
      live.applyGaugeDelta(-200.0f);
      replay.events = {
          {.action = ReplayEventAction::Mine, .songTimeMicros = 1'000'000,
           .gauge = live.currentGauge, .gaugeType = live.gaugeType},
          {.action = ReplayEventAction::Press, .songTimeMicros = 2'000'000,
           .judgement = PGreat, .gauge = live.currentGauge,
           .gaugeType = live.gaugeType, .combo = 1, .score = 2},
      };
      if (live.currentGauge != 0.0f || live.activeGaugeFailed() ||
          replay_result::FindGaugeFailureMicros(chart, replay, profile)) {
        std::cerr << "a continuing auto-shift replay must export past zero gauge "
                  << "(profile " << static_cast<int>(profile) << ", mode "
                  << static_cast<int>(mode) << ")" << std::endl;
        passed = false;
      }
    }
  }
  return passed;
}

bool testAutoPlayHoldRecovery() {
  for (const auto ruleset : {GameplayRuleset::LR2, GameplayRuleset::Beatoraja}) {
    for (bool hell : {false, true}) {
      bms_parser::Chart chart;
      chart.Meta.KeyMode = 7;
      chart.Meta.TotalNotes = 2;
      chart.Meta.TotalLongNotes = 2;
      chart.Meta.LnMode = hell ? 3 : 2;
      chart.Meta.Total = 40;
      chart.Meta.HasTotal = true;
      const auto type = hell ? bms_parser::LongNoteType::HellChargeNote
                             : bms_parser::LongNoteType::ChargeNote;
      auto *measure = new bms_parser::Measure();
      chart.Measures.push_back(measure);
      auto *start = new bms_parser::TimeLine(8, false);
      auto *end = new bms_parser::TimeLine(8, false);
      measure->TimeLines = {start, end};
      start->Timing = 1'000'000;
      end->Timing = 2'000'000;
      auto *head = new bms_parser::LongNote(1, type);
      auto *tail = new bms_parser::LongNote(2, type);
      head->Tail = tail;
      tail->Head = head;
      start->SetNote(1, head);
      end->SetNote(1, tail);
      const auto data = replay_autoplay::BuildReplayData(
          chart, GaugeType::Normal, GaugeAutoShiftMode::None, {}, {}, {}, {}, {},
          assist_options::kOff, false, GaugeType::AssistedEasy, ruleset);
      const auto summary = replay_autoplay::BuildSummary(
          chart.Meta, GaugeType::Normal, GaugeAutoShiftMode::None, {}, {}, {}, {},
          assist_options::kOff, {}, ruleset);
      if (data.finalScore != 4 || data.finalGauge != (hell ? 100 : 60) ||
          data.clearType != (hell ? kClearTypeMaxRank : kClearTypeFailedRank) ||
          data.events.size() != (hell ? 6 : 2) ||
          (!hell && summary.clearType != kClearTypeFailedRank) ||
          replay_summary_ui::detailLabel(summary).contains("Gauge (est.)") != hell) {
        std::cerr << "exported hold recovery and estimated summary gauges must be distinct\n";
        return false;
      }
      if (hell) {
        for (int i = 1; i <= 4; ++i) {
          const auto &tick = data.events[i];
          const auto offset = ruleset == GameplayRuleset::LR2 ? 0 : 1;
          if (tick.action != ReplayEventAction::Gauge || tick.judgement != Great ||
              tick.songTimeMicros != start->Timing + 200'000 * i + offset ||
              tick.score != 2 || tick.combo != 1) return false;
        }
      }
    }
  }
  return true;
}

bool testAutoPlaySelectiveLongNotes() {
  for (const int startMeasure : {0, 1}) for (const int mode : {1, 2, 3}) {
    for (const bool detachHead : {false, true}) {
      bms_parser::Parser parser;
      bms_parser::Chart *raw = nullptr;
      std::atomic_bool cancelled = false;
      const std::string measure = startMeasure == 0 ? "000" : "001";
      const std::string text = "#BPM 120\n#" + measure + "51:0101\n#" + measure + "11:" +
          (detachHead ? "02\n" : "0002\n");
      parser.Parse(std::vector<unsigned char>(text.begin(), text.end()),
                   &raw, false, false, cancelled);
      std::unique_ptr<bms_parser::Chart> chart(raw);
      if (!chart) return false;
      applyEffectiveLongNoteModeToChart(*chart, mode);
      const auto replay = replay_autoplay::BuildReplayData(
          *chart, GaugeType::Normal, GaugeAutoShiftMode::None);
      const bool representable = !(startMeasure == 1 && mode == 1 && !detachHead);
      if (replay.finalScore != 4 || replay.events.size() != 4 ||
          replay.consumerIdentityCompatible != representable) {
        std::cerr << "demoted notes must produce ordinary, replayable judgements\n";
        return false;
      }
      if (!std::is_sorted(replay.events.begin(), replay.events.end(),
              [](const auto &left, const auto &right) {
                return left.songTimeMicros < right.songTimeMicros;
              }) || replay.events.back().score != replay.finalScore) {
        std::cerr << "synthetic autoplay applies scoring in event time order\n";
        return false;
      }

      if (!representable) {
        auto liveState = replay_result::BuildInitialGaugeState(*chart, replay);
        liveState.gaugeHistory = {20.0f, 40.0f, 60.0f};
        const auto chartGraph = replay_result::BuildSkinGameplayChartGraphState(
            *chart, liveState);
        const auto graph = replay_result::BuildSkinGameplayGraphState(
            *chart, replay, liveState);
        if (!graph.chart || !graph.dynamic ||
            *graph.chart != *chartGraph.chart ||
            !graph.dynamic->distributionOmitted ||
            !graph.dynamic->judgementDistribution.empty() ||
            !graph.dynamic->earlyLateDistribution.empty() ||
            graph.dynamic->recentJudgeTimingsMillis !=
                emptySkinRecentJudgeTimings() ||
            graph.dynamic->gaugeHistories != chartGraph.dynamic->gaugeHistories ||
            graph.dynamic->gaugeHistories[static_cast<std::size_t>(
                gaugeTypeIndex(GaugeType::Normal))] != liveState.gaugeHistory ||
            graph.dynamic->gaugeType != chartGraph.dynamic->gaugeType ||
            graph.dynamic->gaugeBorder != chartGraph.dynamic->gaugeBorder ||
            graph.dynamic->gaugeSupported != chartGraph.dynamic->gaugeSupported) {
          std::cerr << "detached classic tail graph must omit ambiguous replay "
                       "judgements and retain authored chart and live gauge history\n";
          return false;
        }
      }
    }
  }
  return true;
}
} // namespace

bool testAutoPlayDemotedUnpairedHead() {
  // The parser now exposes this surviving endpoint as an ordinary normal note.
  const std::string input = "#BPM 120\n#00002:5e-324\n#00151:01\n";
  bms_parser::Parser parser;
  bms_parser::Chart *raw = nullptr;
  std::atomic_bool cancelled{false};
  parser.Parse(std::vector<unsigned char>(input.begin(), input.end()),
               &raw, false, false, cancelled);
  const std::unique_ptr<bms_parser::Chart> chart(raw);
  if (!chart || chart->Meta.TotalNotes != 1) return false;
  const auto replay = replay_autoplay::BuildReplayData(
      *chart, GaugeType::Normal, GaugeAutoShiftMode::None);
  return replay.events.size() == 2 &&
         replay.events.front().action == ReplayEventAction::Press &&
         replay.finalScore == 2 && chart->Meta.TotalNotes == 1;
}

int main() {
  for (const auto ruleset : {GameplayRuleset::Beatoraja, GameplayRuleset::LR2}) {
    for (const int keyMode : {5, 7, 9, 10, 14, 18}) {
      for (const auto finalJudge : {Good, Great, PGreat}) {
        bms_parser::Chart chart;
        chart.Meta.KeyMode = keyMode;
        chart.Meta.TotalNotes = 2;
        ReplayData replay;
        replay.provenance.ruleset = RulesetDescriptor::For(ruleset);
        replay.resultPassedNotes = 2;
        replay.events = {
            {.action = ReplayEventAction::Press, .judgement = PGreat,
             .gauge = 100.0f, .combo = 11},
            {.action = ReplayEventAction::Press, .judgement = finalJudge,
             .gauge = 100.0f, .combo = 12},
        };
        const int expectedRank = finalJudge == Good ? kClearTypeFullComboRank
            : finalJudge == Great ? kClearTypePerfectRank : kClearTypeMaxRank;
        const auto state = replay_result::BuildResultState(
            chart, replay, GaugeProfile::CourseDefault, nullptr, 10, 20);
        if (state.stageCombo != 2 || state.combo != 12 || state.maxCombo != 20 ||
            result_presentation::courseStageClearRank(state, chart.Meta) != expectedRank) {
          std::cerr << "course export must reconstruct the stage combo independently of carried combo\n";
          return 1;
        }
        const bool emptyPoorBreaks = ruleset == GameplayRuleset::Beatoraja &&
            (keyMode == 5 || keyMode == 10 || keyMode == 9 || keyMode == 18);
        replay.events.push_back({.action = ReplayEventAction::Press, .judgement = Kpoor,
                                 .gauge = 100.0f, .combo = emptyPoorBreaks ? 0 : 12});
        const auto broken = replay_result::BuildResultState(
            chart, replay, GaugeProfile::CourseDefault, nullptr, 10, 20);
        if (broken.stageCombo != (emptyPoorBreaks ? 0 : 2) || broken.comboBreak != 0 ||
            result_presentation::courseStageClearRank(broken, chart.Meta) !=
                (emptyPoorBreaks ? kNoClearTypeRank : expectedRank)) {
          std::cerr << "course export must apply ruleset-specific ending empty-POOR behavior\n";
          return 1;
        }
      }
    }
  }
  {
    const pacemaker::Target target{.enabled = true, .finalScore = 180,
                                   .maxScore = 200, .totalNotes = 100};
    RhythmState state(nullptr, false);
    const auto initial = pacemaker::snapshotForState(target, state);
    assert(pacemaker::displayDelta(initial, pacemaker::DisplayMode::ScoreMinus) == 20);
    assert(pacemaker::displayDelta(initial, pacemaker::DisplayMode::ScorePlus) == -180);
    state.stagePassedNotes = 25;
    state.judgeCount[PGreat] = 20;
    state.judgeCount[Poor] = 5;
    auto snapshot = pacemaker::snapshotForState(target, state);
    assert(pacemaker::displayDelta(snapshot, pacemaker::DisplayMode::Pace) == -5);
    assert(pacemaker::displayDelta(snapshot, pacemaker::DisplayMode::ScoreMinus) == 10);
    assert(pacemaker::displayDelta(snapshot, pacemaker::DisplayMode::ScorePlus) == -140);
    quick_retry::Projection pending;
    pending.pendingClassicJudgements[Great] = 1;
    pending.pendingClassicJudgements[Bad] = 1;
    snapshot = pacemaker::snapshotForState(target, state, pending);
    assert(pacemaker::displayDelta(snapshot, pacemaker::DisplayMode::ScoreMinus) == 7);
    state.stagePassedNotes = 100;
    snapshot = pacemaker::snapshotForState(target, state);
    assert(pacemaker::displayDelta(snapshot, pacemaker::DisplayMode::Pace) == -140);
    assert(pacemaker::displayDelta(snapshot, pacemaker::DisplayMode::ScoreMinus) == -140);
    assert(pacemaker::displayDelta(snapshot, pacemaker::DisplayMode::ScorePlus) == -140);
    state.configureGauge(GaugeType::Hard, GaugeAutoShiftMode::None);
    state.stagePassedNotes = 25;
    state.gaugeSurvivalFailed[gaugeTypeIndex(GaugeType::Hard)] = true;
    snapshot = pacemaker::snapshotForState(target, state);
    assert(pacemaker::displayDelta(snapshot, pacemaker::DisplayMode::ScoreMinus) == -140);
  }
  if (!testAutoPlayDemotedUnpairedHead() || !testAutoPlayHoldRecovery()) return 1;
  const bool recoveredPmsResult = testRecoveredPmsLongNoteRetainsHeadBad();
  const bool continuingAutoShift = testContinuingAutoShiftReplayHasNoGaugeCutoff();
  const bool detachedAutoPlay = testAutoPlaySelectiveLongNotes();
  if (!recoveredPmsResult || !continuingAutoShift || !detachedAutoPlay) return 1;

  ReplaySummary summary;
  summary.initialGaugeType = GaugeType::Hard;
  summary.finalGauge = 78.25f;
  summary.eventCount = 1234;
  summary.touchSampleCount = 5678;
  summary.playOption = "MIRROR";
  summary.chartMeta = makeSevenKeyMeta();

  const std::string detail = replay_summary_ui::detailLabel(summary);

  ASSERT_CONTAINS(detail, "HARD", "gauge type");
  ASSERT_CONTAINS(detail, "Gauge 78.2%", "final gauge");
  ASSERT_CONTAINS(detail, "MIRROR", "play option");
  ASSERT_CONTAINS(detail, "Lane S7654321", "lane order");
  ASSERT_NOT_CONTAINS(detail, "Events", "events count");
  ASSERT_NOT_CONTAINS(detail, "Touches", "touch count");

  ReplaySummary normalSummary;
  normalSummary.initialGaugeType = GaugeType::Normal;
  normalSummary.finalGauge = 12.0f;
  normalSummary.chartMeta = makeSevenKeyMeta();
  const std::string normalDetail =
      replay_summary_ui::detailLabel(normalSummary);
  ASSERT_NOT_CONTAINS(normalDetail, "Lane", "normal lane order");

  bms_parser::Chart chart;
  chart.Meta.TotalNotes = 1;
  chart.Meta.Total = 100.0;
  ReplayData practiceGaugeReplay;
  practiceGaugeReplay.initialGaugeType = GaugeType::Normal;
  practiceGaugeReplay.provenance.startingGaugePercent = 37;
  const RhythmState practiceGaugeState =
      replay_result::BuildResultState(chart, practiceGaugeReplay);
  if (practiceGaugeState.currentGauge != 37.0f) {
    std::cerr << "export result state must restore the recorded starting gauge"
              << std::endl;
    return 1;
  }

  practiceGaugeReplay.resultPassedNotes = 0;
  const RhythmState failedPassState =
      replay_result::BuildResultState(chart, practiceGaugeReplay);
  if (failedPassState.stagePassedNotes != 0 ||
      practiceGaugeState.stagePassedNotes != chart.Meta.TotalNotes) {
    std::cerr << "export restores canonical passed notes and preserves historical BP" << std::endl;
    return 1;
  }

  bms_parser::Chart replayGraphChart;
  replayGraphChart.Meta.KeyMode = 7;
  replayGraphChart.Meta.Bpm = 120.0;
  replayGraphChart.Meta.MinBpm = 120.0;
  replayGraphChart.Meta.MaxBpm = 120.0;
  replayGraphChart.Meta.TotalNotes = 2;
  auto *replayGraphMeasure = new bms_parser::Measure();
  const auto addReplayGraphNote = [&](int lane, long long timeMicros) {
    auto *timeline = new bms_parser::TimeLine(8, false);
    timeline->Timing = timeMicros;
    timeline->BeatPosition = static_cast<double>(timeMicros) / 500'000.0;
    timeline->Bpm = 120.0;
    timeline->SetNote(lane, new bms_parser::Note(lane));
    replayGraphMeasure->TimeLines.push_back(timeline);
  };
  addReplayGraphNote(1, 1'000'000);
  addReplayGraphNote(2, 2'000'000);
  replayGraphChart.Measures.push_back(replayGraphMeasure);
  ReplayData replayGraphReplay;
  replayGraphReplay.initialGaugeType = GaugeType::Normal;
  replayGraphReplay.events = {
      {.action = ReplayEventAction::Press,
       .lane = 1,
       .noteTimeMicros = 1'000'000,
       .songTimeMicros = 1'004'000,
       .judgeTimeMicros = 1'004'000,
       .judgement = PGreat,
       .diffMicros = -4'000,
       .gauge = 73.0f,
       .gaugeType = GaugeType::Normal,
       .combo = 1,
       .score = 2},
      {.action = ReplayEventAction::MultiBad,
       .lane = 2,
       .noteTimeMicros = 2'000'000,
       .songTimeMicros = 2'005'000,
       .judgeTimeMicros = 2'005'000,
       .judgement = Great,
       .diffMicros = 5'000,
       .gauge = 67.0f,
       .gaugeType = GaugeType::Normal,
       .combo = 2,
       .score = 3},
  };
  const RhythmState replayGraphResult =
      replay_result::BuildResultState(replayGraphChart, replayGraphReplay);
  const SkinGameplayGraphState replayGraph =
      replay_result::BuildSkinGameplayGraphState(replayGraphChart,
                                                  replayGraphReplay,
                                                  replayGraphResult);
  if (replayGraph.chart == nullptr || replayGraph.dynamic == nullptr ||
      replayGraph.chart->normalDistribution.size() < 3 ||
      replayGraph.chart->normalDistribution[1][5] != 1 ||
      replayGraph.chart->normalDistribution[2][5] != 1 ||
      replayGraph.dynamic->judgementDistribution.size() < 3 ||
      replayGraph.dynamic->judgementDistribution[1][1] != 1 ||
      replayGraph.dynamic->judgementDistribution[2][2] != 1 ||
      replayGraph.dynamic->earlyLateDistribution[1][1] != 1 ||
      replayGraph.dynamic->earlyLateDistribution[2][6] != 1 ||
      replayGraph.dynamic->recentJudgeTimingsMillis[1] != 4 ||
      replayGraph.dynamic->recentJudgeTimingsMillis[2] != -5 ||
      replayGraph.dynamic->gaugeHistories[static_cast<std::size_t>(
          gaugeTypeIndex(GaugeType::Normal))] !=
          replayGraphResult.gaugeHistoryFor(GaugeType::Normal)) {
    std::cerr << "recalled replay graph must retain independent note, "
                 "judgement, early-late, timing, and gauge data"
              << std::endl;
    return 1;
  }
  const SkinGameplayGraphState replayLessGraph =
      replay_result::BuildSkinGameplayChartGraphState(replayGraphChart,
                                                       replayGraphResult);
  if (replayLessGraph.chart == nullptr || replayLessGraph.dynamic == nullptr ||
      replayLessGraph.chart->normalDistribution !=
          replayGraph.chart->normalDistribution ||
      replayLessGraph.chart->bpmSeries != replayGraph.chart->bpmSeries ||
      !replayLessGraph.dynamic->judgementDistribution.empty() ||
      !replayLessGraph.dynamic->earlyLateDistribution.empty() ||
      replayLessGraph.dynamic->gaugeHistories[static_cast<std::size_t>(
          gaugeTypeIndex(GaugeType::Normal))] !=
          replayGraphResult.gaugeHistoryFor(GaugeType::Normal)) {
    std::cerr << "replay-less result graph must retain only authored chart and "
                 "captured gauge data"
              << std::endl;
    return 1;
  }
  const std::array<SkinGameplayGraphState, 2> replayCourseGraphs{
      replayGraph, replayGraph};
  const SkinGameplayGraphState replayCourseGraph =
      combineSkinGameplayGraphStates(replayCourseGraphs);
  if (replayCourseGraph.chart == nullptr || replayCourseGraph.dynamic == nullptr ||
      replayCourseGraph.chart->normalDistribution.size() !=
          replayGraph.chart->normalDistribution.size() * 2 - 1 ||
      replayCourseGraph.dynamic->judgementDistribution.size() !=
          replayGraph.dynamic->judgementDistribution.size() * 2 ||
      replayCourseGraph.dynamic
              ->gaugeHistories[static_cast<std::size_t>(
                  gaugeTypeIndex(GaugeType::Normal))]
              .size() !=
          replayGraph.dynamic
                  ->gaugeHistories[static_cast<std::size_t>(
                      gaugeTypeIndex(GaugeType::Normal))]
                  .size() *
              2 ||
      replayCourseGraph.dynamic->recentJudgeTimingIndex != 4 ||
      replayCourseGraph.dynamic->recentJudgeTimingsMillis[1] != 4 ||
      replayCourseGraph.dynamic->recentJudgeTimingsMillis[2] != -5 ||
      replayCourseGraph.dynamic->recentJudgeTimingsMillis[3] != 4 ||
      replayCourseGraph.dynamic->recentJudgeTimingsMillis[4] != -5) {
    std::cerr << "course replay graph must concatenate the stage graph data"
              << std::endl;
    return 1;
  }

  ReplayData bestClearReplay;
  bestClearReplay.initialGaugeType = GaugeType::Normal;
  bestClearReplay.gaugeAutoShift = GaugeAutoShiftMode::BestClear;
  bestClearReplay.provenance.startingGaugePercent = 37;
  const RhythmState bestClearInitial =
      replay_result::BuildInitialGaugeState(chart, bestClearReplay);
  if (bestClearInitial.gaugeType != GaugeType::Hazard ||
      bestClearInitial.currentGauge != 37.0f) {
    std::cerr << "export HUD must use the effective Best Clear start state"
              << std::endl;
    return 1;
  }

  ReplayData gasHistoryReplay = bestClearReplay;
  gasHistoryReplay.events = {
      {.action = ReplayEventAction::Gauge,
       .songTimeMicros = 500,
       .judgement = Great,
       .gauge = 75.0f,
       .gaugeType = GaugeType::ExHard},
      {.action = ReplayEventAction::Gauge,
       .songTimeMicros = 1000,
       .judgement = Bad,
       .gauge = 50.0f,
       .gaugeType = GaugeType::Hard},
  };
  const RhythmState gasHistoryResult =
      replay_result::BuildResultState(chart, gasHistoryReplay);
  if (gasHistoryResult.gaugeHistoryFor(GaugeType::Hard).size() != 2 ||
      gasHistoryResult.gaugeHistoryFor(GaugeType::Hard).back() != 50.0f ||
      gasHistoryResult.gaugeHistoryFor(GaugeType::ExHard).size() != 2 ||
      gasHistoryResult.gaugeHistoryFor(GaugeType::ExHard).front() != 75.0f) {
    std::cerr << "replay result must rebuild complete per-gauge GAS histories"
              << std::endl;
    return 1;
  }

  ReplayData lr2RulesetReplay;
  lr2RulesetReplay.initialGaugeType = GaugeType::Normal;
  lr2RulesetReplay.gaugeAutoShift = GaugeAutoShiftMode::BestClear;
  lr2RulesetReplay.provenance.ruleset =
      RulesetDescriptor::For(GameplayRuleset::LR2);
  lr2RulesetReplay.events.push_back({.action = ReplayEventAction::Release,
                                     .judgement = Bad,
                                     .gauge = 40.0f,
                                     .gaugeType = GaugeType::Hard});
  const RhythmState lr2RulesetResult =
      replay_result::BuildResultState(chart, lr2RulesetReplay);
  RhythmState directlySimulatedLr2(&chart, false, GameplayRuleset::LR2);
  directlySimulatedLr2.configureGauge(GaugeType::Normal,
                                      GaugeAutoShiftMode::BestClear);
  directlySimulatedLr2.applyGaugeJudgement(Bad);
  if (lr2RulesetResult.gaugeHistoryFor(GaugeType::Easy) !=
      directlySimulatedLr2.gaugeHistoryFor(GaugeType::Easy)) {
    std::cerr << "replay result must rebuild non-active gauge histories with "
                 "the recorded LR2 ruleset"
              << std::endl;
    return 1;
  }
  if (lr2RulesetResult.gaugeRules().ruleset != GameplayRuleset::LR2) {
    std::cerr << "replay result must retain the recorded LR2 gauge ruleset"
              << std::endl;
    return 1;
  }

  bms_parser::Chart multiBadChart;
  multiBadChart.Meta.TotalNotes = 2;
  multiBadChart.Meta.Total = 100.0;
  ReplayData multiBadReplay;
  multiBadReplay.initialGaugeType = GaugeType::Normal;
  multiBadReplay.events = {
      {.action = ReplayEventAction::MultiBad,
       .lane = 1,
       .noteTimeMicros = 800'000,
       .songTimeMicros = 1'000'000,
       .judgeTimeMicros = 1'000'000,
       .judgement = Bad,
       .diffMicros = 200'000,
       .gauge = 18.0f,
       .gaugeType = GaugeType::Normal,
       .combo = 0,
       .score = 0},
      {.action = ReplayEventAction::Press,
       .lane = 2,
       .noteTimeMicros = 950'000,
       .songTimeMicros = 1'000'000,
       .judgeTimeMicros = 1'000'000,
       .judgement = Good,
       .diffMicros = 50'000,
       .gauge = 20.0f,
       .gaugeType = GaugeType::Normal,
       .combo = 1,
       .score = 0},
  };
  const RhythmState multiBadResult =
      replay_result::BuildResultState(multiBadChart, multiBadReplay);
  const auto multiBadProgression =
      pacemaker::buildReplayScoreProgression(multiBadReplay, 2);
  if (multiBadResult.judgeCount.at(Bad) != 1 ||
      multiBadResult.judgeCount.at(Good) != 1 ||
      multiBadResult.maxCombo != 1 || multiBadProgression.size() != 3) {
    std::cerr << "a replay must count every multi-BAD judgement while "
                 "retaining one physical press boundary"
              << std::endl;
    return 1;
  }

  const pacemaker::Target selectedBestTarget{
      .enabled = true,
      .label = "BEST",
      .finalScore = 3,
      .maxScore = 4,
      .totalNotes = 2,
  };
  const pacemaker::Target savedBestGhostTarget{
      .enabled = true,
      .label = "BEST",
      .finalScore = 3,
      .maxScore = 4,
      .totalNotes = 2,
      .usesReplayProgression = true,
      .scoreAfterNotes = pacemaker::ScoreProgression({0, 2, 3}),
  };
  const pacemaker::Snapshot selectedBestSnapshot{
      .enabled = true,
      .label = "BEST",
      .currentScore = 2,
      .targetScore = 1,
      .finalTargetScore = 3,
      .maxScore = 4,
      .delta = 1,
      .playedNotes = 1,
      .totalNotes = 2,
  };
  const auto &builtInBestTarget = pacemaker::targetForBuiltInPresentation(
      selectedBestTarget, savedBestGhostTarget);
  const pacemaker::Snapshot builtInBestSnapshot =
      pacemaker::snapshotForBuiltInPresentation(
          selectedBestTarget, selectedBestSnapshot, savedBestGhostTarget);
  if (&builtInBestTarget != &savedBestGhostTarget ||
      !builtInBestSnapshot.usesReplayProgression ||
      builtInBestSnapshot.targetScore != 2 || builtInBestSnapshot.delta != 0) {
    std::cerr << "built-in BEST pacemaker must reuse the validated best-ghost "
                 "progression"
              << std::endl;
    return 1;
  }

  const pacemaker::Target unavailableBestGhostTarget{
      .enabled = true,
      .label = "BEST",
      .finalScore = 3,
      .maxScore = 4,
      .totalNotes = 2,
  };
  const auto &builtInFallbackBestTarget =
      pacemaker::targetForBuiltInPresentation(selectedBestTarget,
                                              unavailableBestGhostTarget);
  const pacemaker::Snapshot builtInFallbackBestSnapshot =
      pacemaker::snapshotForBuiltInPresentation(
          selectedBestTarget, selectedBestSnapshot,
          unavailableBestGhostTarget);
  if (&builtInFallbackBestTarget != &selectedBestTarget ||
      builtInFallbackBestSnapshot.usesReplayProgression ||
      builtInFallbackBestSnapshot.targetScore != 1 ||
      builtInFallbackBestSnapshot.delta != 1) {
    std::cerr << "built-in BEST pacemaker must retain its linear target when "
                 "the saved-best replay is unavailable"
              << std::endl;
    return 1;
  }

  const pacemaker::Target offTarget;
  const pacemaker::Snapshot offSnapshot;
  const auto &builtInOffTarget = pacemaker::targetForBuiltInPresentation(
      offTarget, savedBestGhostTarget);
  const pacemaker::Snapshot builtInOffSnapshot =
      pacemaker::snapshotForBuiltInPresentation(
          offTarget, offSnapshot, savedBestGhostTarget);
  if (&builtInOffTarget != &offTarget || builtInOffSnapshot.enabled ||
      builtInOffSnapshot.usesReplayProgression) {
    std::cerr << "built-in OFF pacemaker must not enable the saved-best ghost"
              << std::endl;
    return 1;
  }

  const pacemaker::Target gbattleTarget{
      .enabled = true,
      .label = "G-BATTLE",
      .finalScore = 4,
      .maxScore = 4,
      .totalNotes = 2,
      .usesReplayProgression = true,
      .scoreAfterNotes = pacemaker::ScoreProgression({0, 1, 4}),
  };
  const pacemaker::Snapshot gbattleSnapshot{
      .enabled = true,
      .label = "G-BATTLE",
      .currentScore = 2,
      .targetScore = 1,
      .finalTargetScore = 4,
      .maxScore = 4,
      .delta = 1,
      .playedNotes = 1,
      .totalNotes = 2,
      .usesReplayProgression = true,
  };
  const auto &builtInGbattleTarget = pacemaker::targetForBuiltInPresentation(
      gbattleTarget, savedBestGhostTarget);
  const pacemaker::Snapshot builtInGbattleSnapshot =
      pacemaker::snapshotForBuiltInPresentation(
          gbattleTarget, gbattleSnapshot, savedBestGhostTarget);
  if (&builtInGbattleTarget != &gbattleTarget ||
      builtInGbattleSnapshot.targetScore != 1 ||
      builtInGbattleSnapshot.finalTargetScore != 4 ||
      !builtInGbattleSnapshot.usesReplayProgression) {
    std::cerr << "built-in G-BATTLE pacemaker must keep its own progression"
              << std::endl;
    return 1;
  }

  const pacemaker::Target selectedAaTarget{
      .enabled = true,
      .label = "AA",
      .finalScore = 1,
      .maxScore = 4,
      .totalNotes = 2,
  };
  const pacemaker::Snapshot selectedAaSnapshot{
      .enabled = true,
      .label = "AA",
      .currentScore = 2,
      .targetScore = 0,
      .finalTargetScore = 1,
      .maxScore = 4,
      .delta = 2,
      .playedNotes = 1,
      .totalNotes = 2,
  };
  const auto &builtInAaTarget = pacemaker::targetForBuiltInPresentation(
      selectedAaTarget, savedBestGhostTarget);
  const pacemaker::Snapshot builtInAaSnapshot =
      pacemaker::snapshotForBuiltInPresentation(
          selectedAaTarget, selectedAaSnapshot, savedBestGhostTarget);
  if (&builtInAaTarget != &selectedAaTarget ||
      builtInAaSnapshot.usesReplayProgression ||
      builtInAaSnapshot.targetScore != 0 || builtInAaSnapshot.delta != 2) {
    std::cerr << "built-in non-BEST pacemaker must retain its linear target"
              << std::endl;
    return 1;
  }

  ReplayData previousLr2Replay = lr2RulesetReplay;
  previousLr2Replay.provenance.ruleset.version = 3;
  const auto previousLr2Result =
      replay_result::BuildResultState(chart, previousLr2Replay);
  if (previousLr2Result.gaugeRules().ruleset != GameplayRuleset::LR2) {
    std::cerr << "historical LR2 result must retain its ruleset identity"
              << std::endl;
    return 1;
  }

  ReplayData legacyRulesetReplay = lr2RulesetReplay;
  legacyRulesetReplay.provenance = ScoreProvenance::Legacy();
  const RhythmState legacyRulesetResult =
      replay_result::BuildResultState(chart, legacyRulesetReplay);
  if (legacyRulesetResult.gaugeRules().ruleset !=
      GameplayRuleset::Beatoraja) {
    std::cerr << "legacy replay result gauge reconstruction remains Beatoraja"
              << std::endl;
    return 1;
  }

  bms_parser::Chart terminalLongHeadChart;
  terminalLongHeadChart.Meta = makeSevenKeyMeta();
  terminalLongHeadChart.Meta.LnMode = 1;
  terminalLongHeadChart.Meta.TotalNotes = 1;
  terminalLongHeadChart.Meta.TotalLongNotes = 1;
  addClassicLongNote(terminalLongHeadChart, 1'000'000, 2'000'000, 1);
  ReplayData terminalLongHeadReplay;
  terminalLongHeadReplay.provenance.ruleset =
      RulesetDescriptor::For(GameplayRuleset::LR2);
  terminalLongHeadReplay.events.push_back({
      .action = ReplayEventAction::Press,
      .lane = 1,
      .noteTimeMicros = 1'000'000,
      .songTimeMicros = 850'000,
      .judgeTimeMicros = 850'000,
      .judgement = Bad,
      .diffMicros = -150'000,
      .gauge = 80.0f,
      .gaugeType = GaugeType::Normal,
      .combo = 0,
      .score = 0,
  });
  const RhythmState terminalLongHeadResult = replay_result::BuildResultState(
      terminalLongHeadChart, terminalLongHeadReplay);
  if (terminalLongHeadResult.judgeCount.at(Bad) != 1 ||
      terminalLongHeadResult.comboBreak != 1 ||
      terminalLongHeadResult.fastCount != 1) {
    std::cerr << "a terminal LR2 classic long-note head BAD must remain in the "
                 "reconstructed result"
              << std::endl;
    return 1;
  }

  bms_parser::Chart deferredLongHeadChart;
  deferredLongHeadChart.Meta = makeSevenKeyMeta();
  deferredLongHeadChart.Meta.LnMode = 1;
  deferredLongHeadChart.Meta.TotalNotes = 1;
  deferredLongHeadChart.Meta.TotalLongNotes = 1;
  addClassicLongNote(deferredLongHeadChart, 1'000'000, 2'000'000, 1);
  ReplayData deferredLongHeadReplay = terminalLongHeadReplay;
  deferredLongHeadReplay.events.front().judgement = Good;
  deferredLongHeadReplay.events.front().diffMicros = -50'000;
  const RhythmState deferredLongHeadResult = replay_result::BuildResultState(
      deferredLongHeadChart, deferredLongHeadReplay);
  if (deferredLongHeadResult.judgeCount.at(Good) != 0 ||
      deferredLongHeadResult.comboBreak != 0 ||
      deferredLongHeadResult.fastCount != 0) {
    std::cerr << "a classic long-note head without a terminal BAD or tail "
                 "result must remain deferred"
              << std::endl;
    return 1;
  }

  bms_parser::Chart releasedLongNoteChart;
  releasedLongNoteChart.Meta = makeSevenKeyMeta();
  releasedLongNoteChart.Meta.LnMode = 1;
  releasedLongNoteChart.Meta.TotalNotes = 1;
  releasedLongNoteChart.Meta.TotalLongNotes = 1;
  addClassicLongNote(releasedLongNoteChart, 1'000'000, 2'000'000, 1);
  ReplayData releasedLongNoteReplay = terminalLongHeadReplay;
  releasedLongNoteReplay.events.push_back({
      .action = ReplayEventAction::Release,
      .lane = 1,
      .noteTimeMicros = 2'000'000,
      .songTimeMicros = 851'000,
      .judgeTimeMicros = 851'000,
      .judgement = Bad,
      .diffMicros = -1'149'000,
      .gauge = 80.0f,
      .gaugeType = GaugeType::Normal,
      .combo = 0,
      .score = 0,
  });
  const RhythmState releasedLongNoteResult =
      replay_result::BuildResultState(releasedLongNoteChart,
                                      releasedLongNoteReplay);
  if (releasedLongNoteResult.judgeCount.at(Bad) != 1 ||
      releasedLongNoteResult.comboBreak != 1 ||
      releasedLongNoteResult.fastCount != 1) {
    std::cerr << "an LR2 classic long-note head and tail must reconstruct as "
                 "one final BAD"
              << std::endl;
    return 1;
  }

  ReplayData firstCourseStage;
  firstCourseStage.initialGaugeType = GaugeType::Hard;
  firstCourseStage.events.push_back({.action = ReplayEventAction::Gauge,
                                     .songTimeMicros = 500,
                                     .gauge = 42.0f,
                                     .gaugeType = GaugeType::Hard});
  const RhythmState firstCourseResult =
      replay_result::BuildResultState(chart, firstCourseStage);
  const GaugeStateSnapshot carriedGauge = firstCourseResult.gaugeSnapshot();
  ReplayData secondCourseStage;
  secondCourseStage.initialGaugeType = GaugeType::Hard;
  const RhythmState secondCourseInitial =
      replay_result::BuildInitialGaugeState(
          chart, secondCourseStage, GaugeProfile::Standard, &carriedGauge);
  if (secondCourseInitial.gaugeType != GaugeType::Hard ||
      secondCourseInitial.currentGauge != 42.0f) {
    std::cerr << "course export HUD must start from the carried gauge state"
              << std::endl;
    return 1;
  }

  ReplayData failedReplay;
  failedReplay.initialGaugeType = GaugeType::Hard;
  failedReplay.events.push_back({.action = ReplayEventAction::Gauge,
                                 .songTimeMicros = 500,
                                 .gauge = 0.0f,
                                 .gaugeType = GaugeType::Hard});
  const RhythmState failedResult =
      replay_result::BuildResultState(chart, failedReplay);
  const GaugeStateSnapshot failedCarry = failedResult.gaugeSnapshot();
  if (!failedCarry.gaugeSurvivalFailed[gaugeTypeIndex(GaugeType::Hard)] ||
      replay_result::FindGaugeFailureMicros(chart, failedReplay) != 500 ||
      replay_result::FindGaugeFailureMicros(
          chart, failedReplay, GaugeProfile::Standard, &failedCarry) != 0) {
    std::cerr << "course export must carry terminal survival gauge state"
              << std::endl;
    return 1;
  }

  ReplayData continuedReplay;
  continuedReplay.initialGaugeType = GaugeType::Hard;
  continuedReplay.gaugeAutoShift = GaugeAutoShiftMode::Continue;
  continuedReplay.provenance.startingGaugePercent = 0;
  if (replay_result::FindGaugeFailureMicros(chart, continuedReplay)
          .has_value()) {
    std::cerr << "Continue export must not stop at a zero percent start"
              << std::endl;
    return 1;
  }

  ReplayData survivalOnlyReplay;
  survivalOnlyReplay.initialGaugeType = GaugeType::ExHard;
  survivalOnlyReplay.gaugeAutoShift = GaugeAutoShiftMode::SelectToUnder;
  survivalOnlyReplay.gaugeAutoShiftLowerBound = GaugeType::Hard;
  survivalOnlyReplay.provenance.startingGaugePercent = 0;
  if (replay_result::FindGaugeFailureMicros(chart, survivalOnlyReplay).has_value()) {
    std::cerr << "survival-only GAS export continues at a zero percent start"
              << std::endl;
    return 1;
  }

  ReplayData assistedReplay;
  assistedReplay.initialGaugeType = GaugeType::Hard;
  assistedReplay.maxCombo = 1;
  assistedReplay.finalGauge = 100.0f;
  assistedReplay.clearType = kClearTypeFullComboRank;
  assistedReplay.provenance.playback = {
      .percent = 75, .mode = audio::PlaybackMode::PitchShift};
  assistedReplay.provenance.eligibility = ScoreEligibility::Modified;
  assistedReplay.events.push_back({.action = ReplayEventAction::Release,
                                   .judgement = PGreat,
                                   .gauge = 100.0f,
                                   .gaugeType = GaugeType::Hard,
                                   .combo = 1,
                                   .score = 2});
  const RhythmState assistedState =
      replay_result::BuildResultState(chart, assistedReplay);
  if (assistedState.getClearTypeRank() !=
      kClearTypeLightAssistedEasyClearRank) {
    std::cerr << "export result state must retain playback light-assist cap"
              << std::endl;
    return 1;
  }

  ReplayData neutralReplay = assistedReplay;
  neutralReplay.provenance = ScoreProvenance::Legacy();
  const RhythmState neutralState =
      replay_result::BuildResultState(chart, neutralReplay);
  if (neutralState.getClearTypeRank() != kClearTypeHardClearRank) {
    std::cerr << "legacy neutral export result state remains unassisted"
              << std::endl;
    return 1;
  }

  // Autoplay achievement evidence must contain the note promised by metadata.
  chart.Meta.KeyMode = 7;
  auto *autoMeasure = new bms_parser::Measure();
  auto *autoTimeline = new bms_parser::TimeLine(8, false);
  autoTimeline->SetNote(0, new bms_parser::Note(0));
  autoMeasure->TimeLines.push_back(autoTimeline);
  chart.Measures.push_back(autoMeasure);

  const ReplayData autoExport = replay_autoplay::BuildReplayData(
      chart, GaugeType::Normal, GaugeAutoShiftMode::None, {.percent = 200},
      std::nullopt, std::nullopt, std::nullopt, std::nullopt,
      assist_options::kOff, true, GaugeType::Hard);
  if (autoExport.provenance.playback.percent != 200) {
    std::cerr << "synthetic Auto export retains the selected playback rate"
              << std::endl;
    return 1;
  }
  if (!autoExport.provenance.clubMode) {
    std::cerr << "synthetic Auto export retains Club Beat" << std::endl;
    return 1;
  }
  if (autoExport.gaugeAutoShiftLowerBound != GaugeType::Hard) {
    std::cerr << "synthetic Auto export retains the GAS lower bound"
              << std::endl;
    return 1;
  }
  if (autoExport.provenance.ruleset !=
      RulesetDescriptor::For(GameplayRuleset::LR2)) {
    std::cerr << "synthetic Auto export defaults to LR2 provenance"
              << std::endl;
    return 1;
  }
  const ReplayData beatorajaAutoExport = replay_autoplay::BuildReplayData(
      chart, GaugeType::Normal, GaugeAutoShiftMode::None, {}, std::nullopt,
      std::nullopt, std::nullopt, std::nullopt, assist_options::kOff, false,
      GaugeType::AssistedEasy, GameplayRuleset::Beatoraja);
  if (beatorajaAutoExport.provenance.ruleset !=
      RulesetDescriptor::For(GameplayRuleset::Beatoraja)) {
    std::cerr << "synthetic Auto export retains a selected Beatoraja ruleset"
              << std::endl;
    return 1;
  }

  const ReplayData lightAssistAutoExport = replay_autoplay::BuildReplayData(
      chart, GaugeType::Hard, GaugeAutoShiftMode::None, {}, std::nullopt,
      std::nullopt, std::nullopt, std::nullopt, assist_options::kDrag);
  if (lightAssistAutoExport.assistOption != assist_options::kDrag ||
      lightAssistAutoExport.clearType !=
          kClearTypeLightAssistedEasyClearRank) {
    std::cerr << "synthetic Drag replay must retain Light Assist Easy"
              << std::endl;
    return 1;
  }

  chart.Meta.MinBpm = 120.0;
  chart.Meta.MaxBpm = 180.0;
  const ReplayData bpmGuideAutoExport = replay_autoplay::BuildReplayData(
      chart, GaugeType::Hard, GaugeAutoShiftMode::None, {}, std::nullopt,
      std::nullopt, std::nullopt, std::nullopt,
      assist_options::kBpmGuide);
  if (bpmGuideAutoExport.assistOption != assist_options::kBpmGuide ||
      bpmGuideAutoExport.clearType != kClearTypeLightAssistedEasyClearRank) {
    std::cerr << "synthetic BPM Guide replay must retain Light Assist Easy"
              << std::endl;
    return 1;
  }

  chart.Meta.MinBpm = 150.0;
  chart.Meta.MaxBpm = 150.0;
  const ReplayData constantTempoBpmGuideAutoExport =
      replay_autoplay::BuildReplayData(
          chart, GaugeType::Hard, GaugeAutoShiftMode::None, {}, std::nullopt,
          std::nullopt, std::nullopt, std::nullopt,
          assist_options::kBpmGuide);
  const ReplaySummary constantTempoBpmGuideAutoSummary =
      replay_autoplay::BuildSummary(
          chart.Meta, GaugeType::Hard, GaugeAutoShiftMode::None, std::nullopt,
          std::nullopt, std::nullopt, std::nullopt,
          assist_options::kBpmGuide);
  if (constantTempoBpmGuideAutoExport.assistOption !=
          assist_options::kBpmGuide ||
      constantTempoBpmGuideAutoSummary.assistOption !=
          assist_options::kBpmGuide ||
      constantTempoBpmGuideAutoExport.clearType != kClearTypeMaxRank ||
      constantTempoBpmGuideAutoSummary.clearType != kClearTypeMaxRank) {
    std::cerr << "constant-tempo BPM Guide replays retain guide rendering "
                 "without an assisted clear"
              << std::endl;
    return 1;
  }

  const ReplaySummary assistedAutoSummary = replay_autoplay::BuildSummary(
      chart.Meta, GaugeType::Normal, GaugeAutoShiftMode::None, std::nullopt,
      std::nullopt, std::nullopt, std::nullopt, assist_options::kOff,
      {.percent = 200});
  if (assistedAutoSummary.playback.percent != 200 ||
      assistedAutoSummary.clearType != kClearTypeLightAssistedEasyClearRank) {
    std::cerr << "synthetic Auto summary must retain playback light-assist "
                 "limits"
              << std::endl;
    return 1;
  }

  bms_parser::ChartMeta rulesetMeta;
  rulesetMeta.KeyMode = 7;
  rulesetMeta.TotalNotes = 100;
  rulesetMeta.HasTotal = true;
  rulesetMeta.Total = 100.5;
  const ReplaySummary lr2AutoSummary = replay_autoplay::BuildSummary(
      rulesetMeta, GaugeType::Normal, GaugeAutoShiftMode::None);
  bms_parser::Chart rulesetChart;
  rulesetChart.Meta = rulesetMeta;
  RhythmState expectedLr2Auto(&rulesetChart, false, GameplayRuleset::LR2);
  expectedLr2Auto.configureGauge(GaugeType::Normal,
                                 GaugeAutoShiftMode::None);
  for (int note = 0; note < rulesetMeta.TotalNotes; ++note) {
    expectedLr2Auto.applyGaugeJudgement(PGreat);
  }
  if (std::abs(lr2AutoSummary.finalGauge -
               expectedLr2Auto.currentGauge) > 0.01f) {
    std::cerr << "synthetic Auto summary defaults to the LR2 gauge ruleset"
              << std::endl;
    return 1;
  }

  bms_parser::ChartMeta pmsMeta;
  pmsMeta.KeyMode = 9;
  pmsMeta.TotalNotes = 100;
  pmsMeta.HasTotal = true;
  pmsMeta.Total = 100.0;
  const auto buildBeatorajaSummary = [](const bms_parser::ChartMeta &meta) {
    return replay_autoplay::BuildSummary(
        meta, GaugeType::Normal, GaugeAutoShiftMode::None, std::nullopt,
        std::nullopt, std::nullopt, std::nullopt, assist_options::kOff, {},
        GameplayRuleset::Beatoraja);
  };
  const ReplaySummary pmsAutoSummary = buildBeatorajaSummary(pmsMeta);
  if (pmsAutoSummary.finalGauge != 120.0f) {
    std::cerr << "synthetic Auto summary must use the PMS gauge result"
              << std::endl;
    return 1;
  }

  pmsMeta.Total = 10.0;
  const ReplaySummary lowTotalAutoSummary = buildBeatorajaSummary(pmsMeta);
  if (std::abs(lowTotalAutoSummary.finalGauge - 40.0f) > 0.01f) {
    std::cerr << "synthetic Auto summary must respect authored TOTAL"
              << std::endl;
    return 1;
  }

  bms_parser::Parser detachedParser;
  bms_parser::Chart *rawDetached = nullptr;
  std::atomic_bool cancelled = false;
  const std::string detachedText = "#BPM 120\n#00051:0101\n#00011:02\n";
  detachedParser.Parse(std::vector<unsigned char>(detachedText.begin(), detachedText.end()),
                       &rawDetached, false, false, cancelled);
  std::unique_ptr<bms_parser::Chart> detached(rawDetached);
  if (!detached || !detached->DetachedNotes.empty()) return 1;
  detached->Meta.LnMode = 1;
  ReplayData detachedReplay;
  detachedReplay.events = {{.action = ReplayEventAction::Press,
                            .lane = 0, .noteTimeMicros = 0,
                            .judgement = PGreat, .combo = 1, .score = 2}};
  const auto detachedState = replay_result::BuildResultState(*detached, detachedReplay);
  const auto detachedGraph = replay_result::BuildSkinGameplayGraphState(
      *detached, detachedReplay, detachedState);
  if (!detachedGraph.dynamic || detachedGraph.dynamic->judgementDistribution.empty() ||
      detachedGraph.dynamic->judgementDistribution[0][1] != 1) {
    std::cerr << "detached pair must not replace the active normal result graph identity\n";
    return 1;
  }

  return 0;
}
