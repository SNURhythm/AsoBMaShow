// Same BRD document, two different schedules of the real simulation.
// The extra schedule is a *test-only* observation, never inserted into a BRD.
#include "replay/BeatorajaReplayCodec.h"
#include "replay/ReplayInputRecorder.h"
#include "replay/ReplayPlaybackMaterializer.h"
#include "replay/ReplaySetupProvenance.h"
#include "scene/play/GamePlayStartOptions.h"
#include "scene/play/GameplaySimulation.h"
#include "scene/play/RhythmState.h"
#include <iostream>
#include <stdexcept>

using namespace bms_parser;
using namespace gameplay;
using Time = std::int64_t;
using Result = result_persistence::ModernChartResult;

struct History {
  std::vector<Time> updates;
  std::optional<Time> activation;
};

struct Observation {
  Result result;
  std::vector<GameplayReplayEvent> events;
  replay::ReplayChartDocument recorded;
  bool operator==(const Observation &) const = default;
};

static void compare(std::string_view name) {
  const bool prep = name == "guide";
  const bool hcn = name == "HCN";
  const bool missing = name == "miss";
  const bool held = name == "held";
  const int lnMode = hcn ? 3 : 1;
  const Time first = prep ? 0 : 1'000'000, last = 2'000'000;
  Chart chart;
  auto &meta = chart.Meta;
  meta.KeyMode = 7;
  meta.LnMode = lnMode;
  meta.TotalNotes = hcn || missing ? 2 : 1;
  meta.Total = hcn ? 40 : missing ? 200 : 70;
  meta.HasTotal = true;
  meta.Rank = 2;
  meta.BmsPath = "synthetic/chart.bms";
  meta.MD5 = std::string(32, 'b');
  meta.SHA256 = std::string(64, 'a');
  auto *measure = new Measure();
  chart.Measures.push_back(measure);
  const auto row = [&](Time t) {
    auto *r = new TimeLine(8, false);
    r->Timing = t;
    measure->TimeLines.push_back(r);
    return r;
  };
  auto *before = row(first), *middle = row(1'500'000), *after = row(last);
  if (prep) {
    before->SetNote(0, new Note(1));
  } else if (hcn) {
    auto *head = new LongNote(1, LongNoteType::HellChargeNote);
    auto *tail = new LongNote(2, LongNoteType::HellChargeNote);
    head->Tail = tail;
    tail->Head = head;
    before->SetNote(0, head);
    after->SetNote(0, tail);
  } else if (missing) {
    before->SetNote(1, new Note(1));
    after->SetNote(0, new Note(2));
  } else {
    (held ? before : after)->SetNote(0, new Note(1));
    middle->SetLandmineNote(0, new LandmineNote(30.0F));
  }
  StartOptions options;
  options.ruleset = GameplayRuleset::LR2;
  options.inputDeviceCategories = {InputDeviceCategory::Keyboard};
  options.longNoteMode = lnMode;
  const auto rules = buildGameplayRulesetPolicyAtPlayStart(options, chart, AppSettings::NotePriorityMode::Lowest);
  if (!rules.built()) throw std::runtime_error(rules.diagnostic);
  const auto proof = captureScoreProvenanceAtPlayStart(options, meta, *rules.policy);
  const auto definition = buildGameplayDefinition(chart, lnMode);
  std::string diagnostic;
  const auto setup = replay::captureLocalReplaySetup(
      {.chart = {meta.MD5, meta.SHA256, meta.KeyMode}, .longNoteMode = lnMode}, proof, diagnostic);
  if (!setup) throw std::runtime_error(diagnostic);
  replay::ReplayChartDocument doc;
  doc.playback.setup = *setup;
  doc.timeBounds.completionSongTimeMicros = last + 5'001'000;
  doc.playback.input = {
      {.songTimeMicros = prep ? -10'000 : held || hcn ? first : last, .control = {.lane = 0}, .pressed = true},
      {.songTimeMicros = prep ? -5'000 : held || hcn ? last : last + 10'000, .control = {.lane = 0}}};
  const Time played = 1'700'000'000'123LL;

  const auto run = [&](const replay::ReplayChartDocument &source, const History &timeline) {
    GameplaySimulation sim(definition, {.judge = rules.policy->judge, .gaugeRules = rules.policy->gauge});
    replay::ReplayInputRecorder recorder;
    auto update = timeline.updates.begin();
    for (const auto &edge : source.playback.input) {
      const Time t = edge.songTimeMicros;
      while (update != timeline.updates.end() && *update < t) {
        sim.advanceTo(*update, *update);
        ++update;
      }
      if (!recorder.recordSongTime(t, edge.control, edge.pressed, diagnostic))
        throw std::runtime_error(diagnostic);
      if (timeline.activation && t < *timeline.activation) {
        if (edge.pressed) sim.pressLaneForPreparation(0, 0, {.songTimeMicros = t});
        else sim.releaseLaneForPreparation(0, {.songTimeMicros = t});
      } else if (edge.pressed) {
        sim.applyPressAt(0, 0, {.songTimeMicros = t});
      } else {
        sim.applyReleaseAt(0, {.songTimeMicros = t});
      }
    }
    if (update != timeline.updates.end()) throw std::runtime_error("unexpected extra update");
    const auto end = source.timeBounds.completionSongTimeMicros;
    sim.advanceTo(end, end);
    if (sim.replayOverflowed()) throw std::runtime_error("observation overflow");
    RhythmState state(&chart, false, options.ruleset);
    static_cast<GameplayScoreState &>(state) = sim.scoreState();
    const auto value = result_persistence::captureModernChartResult(
        "123e4567-e89b-42d3-a456-426614174000", meta, state, proof, lnMode, played, diagnostic);
    if (!value) throw std::runtime_error(diagnostic);
    auto transitions = recorder.finish(source.timeBounds, diagnostic);
    if (!transitions) throw std::runtime_error(diagnostic);
    replay::ReplayChartDocument recorded;
    recorded.playback.setup = *setup;
    recorded.playback.input = std::move(*transitions);
    recorded.timeBounds = source.timeBounds;
    return Observation{*value, {sim.replayEvents().begin(), sim.replayEvents().end()}, std::move(recorded)};
  };

  History extra;
  if (prep) extra.activation = 0;
  else if (hcn) extra.updates = {1'201'000, 1'402'000, 1'603'000, 1'804'000};
  else extra.updates = {1'501'000};
  const replay::BeatorajaReplayCodec codec;
  const auto a = run(doc, {});
  const auto aBytes = codec.encodeChart(a.recorded, played, diagnostic);
  const auto b = run(doc, extra);
  const auto bBytes = codec.encodeChart(b.recorded, played, diagnostic);
  if (!aBytes || !bBytes || *aBytes != *bBytes) throw std::runtime_error("BRD encoding: " + diagnostic);
  const auto read = codec.decode(*bBytes, {.stageKeyModes = {7}});
  if (!read.chart || *read.chart != doc) throw std::runtime_error("BRD decoding: " + read.diagnostic);
  const bool restored = run(*read.chart, {}) == a && run(*read.chart, extra) == b;
  const bool differs = a.result.resultFingerprint != b.result.resultFingerprint;
  const auto current = replay::ReplayPlaybackMaterializer::materializeForConsumers(*read.chart, b.result, chart);
  if (!current.judgedResult) throw std::runtime_error(current.diagnostic);
  const auto print = [](const Result &r) {
    std::cout << r.score.score << "/" << r.score.finalGauge << "/" << r.score.clearType;
  };
  std::cout << "timing " << name << " without=";
  print(a.result);
  std::cout << " with=";
  print(b.result);
  std::cout << " current=";
  print(*current.judgedResult);
  std::cout << " same-BRD=1 distinct-results=" << differs
            << " restored-facts-and-events=" << restored << std::endl;
  if (!restored || !differs) throw std::runtime_error("review schedule assumptions");
}

int main() {
  for (auto name : {"held", "unheld", "HCN", "miss", "guide"}) compare(name);
}
