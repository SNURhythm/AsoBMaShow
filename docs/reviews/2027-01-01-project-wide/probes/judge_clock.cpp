#include "bms_parser.hpp"
#include "scene/play/GameplaySimulation.h"
#include "scene/play/QuickRetry.h"
#include <iostream>

using namespace gameplay;
using namespace bms_parser;

static GameplayDefinition makeDefinition(long long start, bool charge = false) {
  Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 2;
  auto *measure = new Measure();
  chart.Measures.push_back(measure);
  auto add = [&](long long time, Note *note) {
    auto *row = new TimeLine(8, false);
    row->Timing = time;
    row->SetNote(1, note);
    measure->TimeLines.push_back(row);
  };
  if (charge) {
    auto *head = new LongNote(1, LongNoteType::ChargeNote);
    auto *tail = new LongNote(2, LongNoteType::ChargeNote);
    head->Tail = tail;
    tail->Head = head;
    add(start, head);
    add(2'000'000, tail);
  } else {
    add(start, new Note(1));
    add(2'000'000, new Note(2));
  }
  return buildGameplayDefinition(chart, 0);
}

int main() {
  const auto run = [](GameplayRuleset ruleset, long long start, bool seek,
                      bool charge, long long lag) {
    const auto chart = makeDefinition(start, charge);
    GameplaySimulationConfig config{
        .judge = CompiledGameplayJudge::from(compileGameplayJudgeRules(ruleset, 2)),
        .attempt = {.autoPlay = true}};
    if (seek) config.allowedNoteRange = GameplayTimeRange{start, 3'000'000};
    GameplaySimulation simulation(chart, config);
    for (auto t : {start, 2'000'000LL + lag, 2'350'000LL})
      simulation.advanceTo(t, t);
    const auto state = simulation.snapshot();
    const auto &graph = simulation.skinGameplayGraphState();
    std::cout << gameplayRulesetLabel(ruleset) << " start=" << start
              << " seek=" << seek << " CN=" << charge << " lag=" << lag
              << " EX=" << state.score << " PG=" << state.judgeCounts[PGreat]
              << " BAD=" << state.judgeCounts[Bad] << " POOR=" << state.judgeCounts[Poor]
              << " gauge=" << state.gauge << " samples=";
    for (float x : graph.gaugeHistories[gaugeTypeIndex(state.gaugeType)])
      std::cout << x << ',';
    std::cout << '\n';
  };
  for (auto rule : {GameplayRuleset::LR2, GameplayRuleset::Beatoraja}) {
    run(rule, 1'000'000, false, false, 0);
    run(rule, 0, false, false, 0);
    run(rule, 1'000'000, true, false, 0);
    run(rule, 1'000'000, true, true, 0);
    run(rule, 1'000'000, false, true, 0);
    run(rule, 1'000'000, false, true, 100'001);
  }
}
