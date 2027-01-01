#include "bms_parser.hpp"
#include "scene/play/RealtimeGameplayWorker.h"
#include "scene/play/QuickRetry.h"
#include "scene/play/RhythmState.h"
#include <atomic>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>

using namespace gameplay;
using namespace bms_parser;
using namespace std::chrono_literals;

static void add(Measure *m, long long t, Note *n) {
  auto *row = new TimeLine(8, false);
  row->Timing = t;
  row->SetNote(1, n);
  m->TimeLines.push_back(row);
}

static void startingGauge(GameplayRuleset ruleset, int start) {
  Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 2;
  auto *m = new Measure();
  chart.Measures.push_back(m);
  add(m, 1'000'000, new Note(1));
  add(m, 2'000'000, new Note(2));
  RhythmState initial(&chart, false, ruleset);
  initial.configureGauge(GaugeType::Hard, GaugeAutoShiftMode::None);
  initial.setStartingGaugePercent(start);
  const auto definition = buildGameplayDefinition(chart, 1);
  GameplaySimulation simulation(definition, {
      .judge = CompiledGameplayJudge::from(compileGameplayJudgeRules(ruleset, 2)),
      .allowedNoteRange = GameplayTimeRange{500'000, 2'500'000},
      .attempt = {.initialGaugeType = GaugeType::Hard, .carriedGauge = initial.gaugeSnapshot()}});
  simulation.advanceTo(1'300'000, 1'300'000);
  const auto afterMiss = simulation.terminalReason();
  simulation.applyPressAt(1, 1, {.songTimeMicros = 2'000'000});
  simulation.finalizePracticeRange(2'499'999, 2'499'999);
  std::cout << gameplayRulesetLabel(ruleset) << " start=" << start
            << " initialFailed=" << initial.activeGaugeFailed()
            << " survivalStopped=" << (afterMiss == GameplayTerminalReason::SurvivalGaugeFailed)
            << " practiceComplete=" << (simulation.terminalReason() == GameplayTerminalReason::PracticeComplete)
            << " EX=" << simulation.snapshot().score
            << " gauge=" << simulation.snapshot().gauge << '\n';
}

static void retry(GameplayRuleset ruleset) {
  Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 2;
  chart.Meta.LnMode = 3;
  chart.Meta.Total = 300;
  chart.Meta.HasTotal = true;
  auto *m = new Measure();
  chart.Measures.push_back(m);
  auto *head = new LongNote(1, LongNoteType::HellChargeNote);
  auto *tail = new LongNote(2, LongNoteType::HellChargeNote);
  head->Tail = tail;
  tail->Head = head;
  add(m, 1'000'000, head);
  add(m, 1'460'000, tail);
  const auto definition = buildGameplayDefinition(chart, 3);
  struct Clock {
    std::atomic<std::int64_t> time{1'211'000};
    std::atomic<int> samples{0};
  } clock;
  RealtimeGameplayWorkerConfig config{
      .simulation = {.judge = CompiledGameplayJudge::from(compileGameplayJudgeRules(ruleset, 2)),
                     .trackQuickRetry = true},
      .clock = {.context = &clock, .currentSongTime = [](void *ctx) -> std::optional<std::int64_t> {
        auto &clock = *static_cast<Clock *>(ctx);
        auto t = clock.time.load();
        ++clock.samples;
        return t;
      }},
      .inputTriggeredKeysounds = false, .publishQuickRetryProjection = true};
  GameplaySimulation direct(definition, config.simulation);
  auto worker = std::make_unique<RealtimeGameplayWorker>(definition, config);
  if (!worker->start()) throw std::runtime_error("start");
  for (long long stamp : {1'211'000, 1'270'000, 1'430'000}) {
    direct.advanceTo(stamp, stamp);
    clock.time.store(stamp);
    int target = clock.samples.load() + 4;
    for (int i = 0; i < 2000 && clock.samples.load() < target; ++i)
      std::this_thread::sleep_for(1ms);
    const auto snapshot = worker->acquireLatestSnapshot();
    if (clock.samples.load() < target || !snapshot || worker->fault() != RealtimeGameplayFault::None ||
        snapshot->attempt.gauge != direct.snapshot().gauge ||
        snapshot->attempt.judgeCounts != direct.snapshot().judgeCounts)
      throw std::runtime_error("inconsistent state");
    const auto compare = [&](quick_retry::Projection projection) {
      std::cout << " ticks=" << projection.hellChargeTicks << " retry="
                << quick_retry::shouldRetry(direct.scoreState(), 2,
                     {.requireGaugeClear = true}, projection);
    };
    std::cout << gameplayRulesetLabel(ruleset) << " t=" << stamp
              << " gauge=" << snapshot->attempt.gauge << " direct";
    compare(direct.quickRetryProjection());
    std::cout << " worker";
    compare(snapshot->quickRetryProjection);
    std::cout << '\n';
  }
  worker->stop();
}

int main() {
  for (auto ruleset : {GameplayRuleset::LR2, GameplayRuleset::Beatoraja}) {
    for (int start : {0, 1, 2}) startingGauge(ruleset, start);
    retry(ruleset);
  }
}
