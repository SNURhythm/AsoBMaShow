#include "bms_parser.hpp"
#include "scene/play/GameplayRulesetPolicy.h"
#include "scene/play/RealtimeGameplayWorker.h"
#include "scene/play/RealtimeGameplayAuthorityPolicy.h"
#include <atomic>
#include <chrono>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <map>

using namespace bms_parser;
using namespace gameplay;
using namespace std::chrono_literals;
using Clock = std::atomic<std::int64_t>;

static GameplayDefinition oneNote(long long timing = 1'000'000) {
  Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 1;
  auto *measure = new Measure();
  chart.Measures.push_back(measure);
  auto *r = new TimeLine(8, false);
  r->Timing = timing;
  r->SetNote(1, new Note(1));
  measure->TimeLines.push_back(r);
  return buildGameplayDefinition(chart, 1);
}

static void terminalUpdates(GameplayRuleset ruleset) {
  Clock time{500'000};
  RealtimeGameplayWorkerConfig config{
      .simulation = {.judge = CompiledGameplayJudge::from(compileGameplayJudgeRules(ruleset, 2))},
      .clock = {.context = &time, .currentSongTime = [](void *ctx) -> std::optional<std::int64_t> {
        return static_cast<Clock *>(ctx)->load();
      }},
      .inputTriggeredKeysounds = false};
  auto worker = std::make_unique<RealtimeGameplayWorker>(oneNote(), config);
  if (!worker->start()) throw std::runtime_error("start");
  const auto read = [&] {
    const auto snapshot = worker->acquireLatestSnapshot();
    if (!snapshot || worker->fault() != RealtimeGameplayFault::None)
      throw std::runtime_error("fault");
    return std::tuple{snapshot->generation, snapshot->transactionSequence, snapshot->terminalReason};
  };
  const auto observe = [&] {
    const auto [start, t1, a] = read();
    std::this_thread::sleep_for(100ms);
    const auto [end, t2, b] = read();
    std::cout << gameplayRulesetLabel(ruleset) << " terminal=" << static_cast<int>(a)
              << " published=" << end - start << " transactions=" << t2 - t1 << '\n';
  };
  std::this_thread::sleep_for(20ms);
  observe();
  time.store(1'500'000);
  for (int i = 0; i < 2'000 && std::get<2>(read()) == GameplayTerminalReason::None; ++i)
    std::this_thread::sleep_for(1ms);
  observe();
  worker->stop();
}

static void deadline(bool forceFinish) {
  auto definition = oneNote();
  ChartMeta meta;
  meta.KeyMode = 7;
  meta.TotalNotes = 1;
  meta.RankType = JudgeRankType::DefExRank;
  meta.Rank = 3000;
  const auto policy = buildGameplayRulesetPolicy(
      meta, {.ruleset = GameplayRuleset::Beatoraja, .sourceRank = meta.Rank});
  if (!policy.built()) throw std::runtime_error(policy.diagnostic);
  const auto &judge = policy.policy->judge;
  GameplaySimulation simulation(definition,
    {.judge = judge, .gaugeRules = policy.policy->gauge,
     .attempt = {.initialGaugeType = GaugeType::Hazard}});
  simulation.advanceTo(6'002'000, 6'002'000);
  auto action = classifyRealtimeGameplayTerminal(simulation.terminalReason(), false, true);
  if (forceFinish && action == RealtimeGameplayTerminalAction::CompleteChart)
    simulation.completeChart(6'002'000);
  simulation.advanceTo(8'000'000, 8'000'000);
  const auto s = simulation.snapshot();
  std::cout << "forceFinish=" << forceFinish << " bad="
            << judge.automaticPoorLateMicros(NoteJudgeRole::Normal)
            << " passed=" << s.stagePassedNotes << " poor=" << s.judgeCounts[Poor]
            << " gauge=" << s.gauge << " rank=" << s.clearTypeRank << '\n';
}

static void growth() {
  Clock time{0};
  RealtimeGameplayWorkerConfig config{
      .simulation = {.judge = CompiledGameplayJudge::from(
          compileGameplayJudgeRules(GameplayRuleset::Beatoraja, 2))},
      .clock = {.context = &time, .currentSongTime = [](void *ctx) -> std::optional<std::int64_t> {
        return static_cast<Clock *>(ctx)->load();
      }},
      .inputTriggeredKeysounds = false};
  auto worker = std::make_unique<RealtimeGameplayWorker>(oneNote(301'000'000), config);
  if (!worker->start()) throw std::runtime_error("start");
  std::map<const RealtimeGameplaySnapshot *, std::array<std::size_t, kGaugeTypeCount>> seen;
  std::size_t growths = 0;
  for (std::size_t i = 1; i <= 240; ++i) {
    time.store(i * 500'000);
    for (int poll = 0; ; ++poll) {
      std::this_thread::sleep_for(1ms);
      auto snapshot = worker->acquireLatestSnapshot();
      if (poll >= 2000 || !snapshot || worker->fault() != RealtimeGameplayFault::None)
        throw std::runtime_error("snapshot");
      const auto &g = snapshot->skinGameplayGraph.gaugeHistories;
      if (g.front().size() != i + 1) continue;
      auto &last = seen[&*snapshot];
      for (std::size_t n = 0; n < g.size(); ++n) {
        if (last[n] != 0 && g[n].capacity() > last[n]) ++growths;
        last[n] = g[n].capacity();
      }
      break;
    }
  }
  worker->stop();
  std::cout << "samples=240 buffers=" << seen.size() << " gauges=" << kGaugeTypeCount
            << " capacity growths=" << growths << '\n';
}

int main() {
  for (auto ruleset : {GameplayRuleset::LR2, GameplayRuleset::Beatoraja})
    terminalUpdates(ruleset);
  deadline(false);
  deadline(true);
  growth();
}
