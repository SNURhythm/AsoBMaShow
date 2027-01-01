#include "practice/PracticeResultModel.h"

#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

namespace {

void require(bool condition, const char *message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}

bms_parser::TimeLine *addNote(bms_parser::Measure &measure,
                              long long timingMicros, int lane) {
  auto *timeline = new bms_parser::TimeLine(8, false);
  timeline->Timing = timingMicros;
  auto *note = new bms_parser::Note(1);
  note->Lane = lane;
  note->Timeline = timeline;
  timeline->Notes.push_back(note);
  measure.TimeLines.push_back(timeline);
  return timeline;
}

bms_parser::Chart makeChart() {
  bms_parser::Chart chart;
  chart.Meta.SHA256 = std::string(64, 'a');
  chart.Meta.MD5 = std::string(32, 'b');
  chart.Meta.PlayLength = 3'000'000;
  chart.Meta.TotalLength = 3'000'000;
  for (int index = 0; index < 3; ++index) {
    auto *measure = new bms_parser::Measure();
    measure->Timing = static_cast<long long>(index) * 1'000'000;
    addNote(*measure, measure->Timing, index + 1);
    chart.Measures.push_back(measure);
  }
  return chart;
}

std::vector<JudgeWindowProvenance> windows(long long early = -10'000) {
  return {{.judgement = PGreat,
           .earlyMicros = early,
           .lateMicros = 10'000},
          {.judgement = Great,
           .earlyMicros = -30'000,
           .lateMicros = 30'000}};
}

ReplayData makeAttempt(int lane, long long noteMicros, long long diffMicros,
                       int playbackPercent = 100, bool autoPlay = false) {
  ReplayData replay;
  replay.autoPlay = autoPlay;
  replay.provenance.playback.percent = playbackPercent;
  replay.provenance.judgeWindowScalePercent = 100;
  replay.provenance.stages = {{
      .chartMd5 = std::string(32, 'b'),
      .chartSha256 = std::string(64, 'a'),
      .effectiveJudgeWindows = windows(),
  }};
  replay.events.push_back({.action = ReplayEventAction::Press,
                           .lane = lane,
                           .noteTimeMicros = noteMicros,
                           .judgement = Great,
                           .diffMicros = diffMicros});
  return replay;
}

void testAggregatesOnlyCompatibleCompletedAttempts() {
  auto chart = makeChart();
  std::vector<ReplayData> attempts = {
      makeAttempt(1, 0, -5'000),
      makeAttempt(2, 1'000'000, 5'000),
      makeAttempt(3, 2'000'000, 10'000, 75),
  };

  practice::ResultModel model(chart, attempts, 1);
  require(model.completedAttempts() == 3, "completed attempt count");
  require(model.abandonedAttempts() == 1, "abandoned attempt count");
  require(model.compatibilityGroups().size() == 2,
          "incompatible timing conditions remain separate");
  require(model.displayedAnalysis().overall.samples == 2,
          "default aggregate contains only its compatible group");
  require(
      model.compatibilityGroups()[0].label.find("100%") != std::string::npos &&
          model.compatibilityGroups()[1].label.find("75%") != std::string::npos,
      "group labels expose playback compatibility conditions");
  require(model.compatibilityGroups()[0].label.starts_with("Group 1") &&
              model.compatibilityGroups()[1].label.starts_with("Group 2"),
          "compatibility groups have stable visible labels");

  model.selectAggregateGroup(1);
  require(model.displayedAnalysis().overall.samples == 1,
          "alternate aggregate selects exactly one compatibility group");
}

void testAttemptSelectionAndAutoLabels() {
  auto chart = makeChart();
  std::vector<ReplayData> attempts = {
      makeAttempt(1, 0, -5'000),
      makeAttempt(2, 1'000'000, 7'000, 100, true),
  };
  practice::ResultModel model(chart, attempts, 2);

  model.selectAttempt(1);
  require(model.selectedAttempt() == std::optional<std::size_t>(1),
          "attempt selection is retained");
  require(model.displayedAnalysis().overall.samples == 1,
          "attempt selection displays one loop");
  require(model.attemptLabel(1).find("Auto") != std::string::npos,
          "auto-play loop is explicitly labeled Auto");
  require(model.attemptLabel(1).find("Group 1") != std::string::npos,
          "individual loops expose their compatibility group");
  require(model.displayedIsAuto(), "auto attempt state is exposed to the UI");

  model.selectAttempt(99);
  require(!model.selectedAttempt().has_value(),
          "invalid attempt selection returns to aggregate");
}

void testLoopStatisticsShareOnlyTheChartLayout() {
  auto chart = makeChart();
  auto *timeline = chart.Measures[1]->TimeLines.front();
  auto *tail = new bms_parser::LongNote(1, bms_parser::LongNoteType::ChargeNote);
  tail->Lane = 1;
  tail->Timeline = timeline;
  timeline->Notes.push_back(tail);
  auto loop = makeAttempt(1, 0, -5'000);
  loop.events.push_back({.action = ReplayEventAction::Release,
                         .lane = 1,
                         .noteTimeMicros = 1'000'000,
                         .judgement = PGreat,
                         .diffMicros = 15'000});
  std::vector<ReplayData> attempts(4, loop);
  attempts[1].autoPlay = true;
  attempts[2].provenance.playback.percent = 50;
  attempts[3].provenance.stages.front().effectiveJudgeWindows = windows(-12'000);
  practice::ResultModel model(chart, attempts, 0);
  require(model.compatibilityGroups().size() == 3 &&
              model.displayedContainsAuto() &&
              model.displayedAnalysis().overall.samples == 4 &&
              model.displayedAnalysis().sections.at(1).timing.samples == 2 &&
              model.displayedAnalysis().overall.meanMillis == 5,
          "only compatible loops contribute to each section and group");
  for (std::size_t i = 0; i < attempts.size(); ++i) {
    model.selectAttempt(i);
    const auto &analysis = model.displayedAnalysis();
    require(analysis.overall.samples == 2 &&
                analysis.overall.meanMillis == (i == 2 ? 10 : 5) &&
                analysis.sections.at(1).timing.samples == 1 &&
                model.displayedIsAuto() == (i == 1),
            "individual loops retain their own rates and release samples");
  }
  model.selectAggregateGroup(1);
  require(model.displayedAnalysis().overall.meanMillis == 10 &&
              model.displayedAnalysis().overall.samples == 2,
          "single-attempt group agrees with the slowed loop");
}

void testSectionSelectionUsesExactMeasureBoundaries() {
  auto chart = makeChart();
  std::vector<ReplayData> attempts = {makeAttempt(1, 0, -5'000)};
  practice::ResultModel model(chart, attempts, 0);

  model.selectSection(2, 1);
  require(model.selectedRange() == std::optional<practice::RangeSelection>({
                                       .startMicros = 1'000'000,
                                       .endMicros = 3'000'000,
                                       .active = practice::Marker::Start,
                                   }),
          "reversed drag snaps to exact original measure boundaries");

  model.selectSection(50, 51);
  require(!model.selectedRange().has_value(),
          "out-of-range section selection is cleared");
}

} // namespace

int main() {
  testAggregatesOnlyCompatibleCompletedAttempts();
  testAttemptSelectionAndAutoLabels();
  testLoopStatisticsShareOnlyTheChartLayout();
  testSectionSelectionUsesExactMeasureBoundaries();
  return 0;
}
