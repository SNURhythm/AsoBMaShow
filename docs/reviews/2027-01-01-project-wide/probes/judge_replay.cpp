#include "bms_parser.hpp"
#include "ReplayData.h"
#include "PreparationPlan.h"
#include "scene/play/RealtimeGameplayWorker.h"
#include "replay/ReplayInputRecorder.h"
#include <chrono>
#include <thread>
#include "replay/ReplayPlaybackMaterializer.h"
#include "replay/ReplaySetupProvenance.h"
#include "scene/play/GameplayRulesetPolicy.h"
#include "scene/play/RealtimeGameplayAuthorityPolicy.h"
#include "scene/play/RhythmState.h"
#include <iostream>
#include <stdexcept>
#include <string_view>

using namespace bms_parser;
using namespace gameplay;

static void compare(std::string_view scenario, GameplayRuleset ruleset) {
  const bool prep = scenario == "preparation";
  const bool dense = scenario == "7-hcn";
  const bool hcn = dense || scenario == "hcn";
  const bool missing = scenario == "miss";
  const bool held = scenario == "held-mine";
  const int lanes = dense ? 7 : 1;
  const long long first = prep ? 0 : 1'000'000;
  const long long last = dense ? 121'000'000 : 2'000'000;
  const int lnMode = hcn ? 3 : 1;
  Chart chart;
  auto &meta = chart.Meta;
  meta.KeyMode = 7;
  meta.LnMode = lnMode;
  meta.TotalNotes = hcn ? 2 * lanes : missing ? 2 : 1;
  meta.Total = hcn ? 40.0 : missing ? 200.0 : 70.0;
  meta.HasTotal = true;
  meta.Rank = 2;
  meta.BmsPath = "synthetic/chart.bms";
  meta.MD5 = std::string(32, 'b');
  meta.SHA256 = std::string(64, 'a');
  auto *measure = new Measure();
  chart.Measures.push_back(measure);
  auto row = [&](long long time) {
    auto *r = new TimeLine(8, false);
    r->Timing = time;
    measure->TimeLines.push_back(r);
    return r;
  };
  auto *before = row(first);
  auto *middle = row(1'500'000);
  auto *after = row(last);
  if (prep) {
    before->SetNote(0, new Note(1));
  } else if (hcn) {
    for (int lane = 0; lane < lanes; ++lane) {
      auto *head = new LongNote(1, LongNoteType::HellChargeNote);
      auto *tail = new LongNote(2, LongNoteType::HellChargeNote);
      head->Tail = tail;
      tail->Head = head;
      before->SetNote(lane, head);
      after->SetNote(lane, tail);
    }
  } else if (missing) {
    before->SetNote(1, new Note(1));
    after->SetNote(0, new Note(2));
  } else {
    (held ? before : after)->SetNote(0, new Note(1));
    middle->SetLandmineNote(0, new LandmineNote(30.0F));
  }
  const auto policy = buildGameplayRulesetPolicy(meta, {.ruleset = ruleset, .sourceRank = 2});
  if (!policy.built()) throw std::runtime_error(policy.diagnostic);
  const auto &judge = policy.policy->judge;
  const auto definition = buildGameplayDefinition(chart, lnMode);
  const auto caps = realtimeGameplayCapacities(definition.noteCount(), last);
  GameplaySimulation live(definition, {.judge = judge, .gaugeRules = policy.policy->gauge,
      .attempt = {.replayCapacity = caps.replayEvents, .automaticResultCapacity = caps.automaticResults,
                  .gaugeHistoryCapacity = caps.gaugeHistory}});
  replay::ReplayChartDocument doc;
  doc.timeBounds.completionSongTimeMicros = last + 5'001'000;
  const auto edge = [&](long long time, bool pressed) {
    for (int lane = 0; lane < lanes; ++lane) {
      doc.playback.input.push_back({.songTimeMicros = time, .control = {
          .kind = replay::LogicalControlKind::Lane, .player = 1, .lane = lane}, .pressed = pressed});
      if (pressed) live.applyPressAt(lane, lane, {.songTimeMicros = time});
      else live.applyReleaseAt(lane, {.songTimeMicros = time});
    }
  };
  if (prep) {
    const auto plan = preparation::buildNormalPlan(chart, true, false, 0, 0, std::nullopt, {});
    const auto activation = plan.laneIndicator.endTimeMicros;
    if (!plan.laneIndicator.enabled() || activation != 0) throw std::runtime_error("activation");
    RealtimeGameplayWorkerConfig config{
        .simulation = {.judge = judge, .gaugeRules = policy.policy->gauge},
        .clock = {.mapSteadyToSong = [](void *, std::int64_t t) -> std::optional<std::int64_t> {
          return t - 1'000'000;
        }, .currentSongTime = [](void *) -> std::optional<std::int64_t> { return -1; }},
        .inputTriggeredKeysounds = false, .activationSongTimeMicros = activation};
    auto worker = std::make_unique<RealtimeGameplayWorker>(definition, config);
    if (!worker->start()) throw std::runtime_error("worker");
    for (bool press : {true, false}) {
      const std::int64_t stamp = press ? -10'000 : -5'000;
      if (!worker->enqueueInput({.type = press ? RealtimeGameplayInputType::Press
                                              : RealtimeGameplayInputType::Release,
                 .lane = 0, .compensateLane = 0, .steadyTimestampMicros = stamp + 1'000'000,
                 .hasReplayControl = true, .replayControl = {
                     .kind = replay::LogicalControlKind::Lane, .player = 1, .lane = 0}}))
        throw std::runtime_error("input");
      if (press) live.pressLaneForPreparation(0, 0, {.songTimeMicros = stamp});
      else live.releaseLaneForPreparation(0, {.songTimeMicros = stamp});
    }
    for (int i = 0; i < 2000 && worker->acquireLatestSnapshot()->transactionSequence < 2; ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    worker->stop();
    if (worker->acquireLatestSnapshot()->attempt.score != 0)
      throw std::runtime_error("worker scored preparation");
    const auto accepted = worker->copyAcceptedReplayInputWhileQuiescent();
    std::string error;
    if (!accepted || accepted->size() != 2) throw std::runtime_error("recording");
    const auto normalized = replay::normalizeReplayInput(*accepted, doc.timeBounds, error);
    if (!normalized) throw std::runtime_error(error);
    doc.playback.input = *normalized;
  }
  if (hcn || held) edge(first, true);
  for (long long t = first + 1'000; t < last; t += 1'000) live.advanceTo(t, t);
  if (!prep && !hcn && !held) edge(last, true);
  if (!prep) edge(hcn || held ? last : last + 10'000, false);
  live.advanceTo(doc.timeBounds.completionSongTimeMicros, doc.timeBounds.completionSongTimeMicros);
  ScoreProvenanceBuildInput input;
  input.chartMeta = meta;
  input.ruleset = RulesetDescriptor::For(ruleset);
  input.longNoteMode = lnMode;
  input.sourceJudgeRank = meta.Rank;
  input.effectiveJudgeContexts = judge.rules().contexts;
  input.candidateSelection = judge.rules().candidateSelection;
  input.totalNotes = meta.TotalNotes;
  input.authoredGaugeTotal = meta.Total;
  input.effectiveGaugeTotal = meta.Total;
  input.inputDevices = {InputDeviceCategory::Keyboard};
  const auto proof = makeScoreProvenance(input);
  std::string diagnostic;
  const auto setup = replay::captureLocalReplaySetup(
      {.chart = {meta.MD5, meta.SHA256, meta.KeyMode}, .longNoteMode = lnMode}, proof, diagnostic);
  if (!setup) throw std::runtime_error(diagnostic);
  doc.playback.setup = *setup;
  RhythmState score(&chart, false, ruleset);
  static_cast<GameplayScoreState &>(score) = live.scoreState();
  const auto result = result_persistence::captureModernChartResult(
      "123e4567-e89b-42d3-a456-426614174000", meta, score, proof, lnMode, 1'700'000'000'123LL, diagnostic);
  if (!result) throw std::runtime_error(diagnostic);
  const auto loaded = replay::ReplayPlaybackMaterializer::materializeForConsumers(doc, *result, chart);
  const auto print = [](const auto &r) {
    std::cout << " EX=" << r.score.score << " gauge=" << r.score.finalGauge
              << " rank=" << r.score.clearType << " history=" << r.adoptedGaugeHistory.size();
  };
  std::cout << gameplayRulesetLabel(ruleset) << ' ' << scenario << " live";
  print(*result);
  std::cout << " -> replay";
  if (loaded.judgedResult) print(*loaded.judgedResult);
  std::cout << " matched=" << loaded.matched() << " playable=" << loaded.playable()
            << " " << loaded.diagnostic << std::endl;
}

int main() {
  for (auto ruleset : {GameplayRuleset::LR2, GameplayRuleset::Beatoraja})
    for (auto scenario : {"held-mine", "free-mine", "hcn", "miss", "preparation"})
      compare(scenario, ruleset);
  compare("7-hcn", GameplayRuleset::Beatoraja);
}
