#include "bms_parser.hpp"
#include "scene/play/GameplaySimulation.h"
#include <iostream>
using namespace gameplay;
using namespace bms_parser;

static GameplayDefinition make(int mode, bool adjacent = false) {
  Chart chart;
  chart.Meta.KeyMode = mode;
  chart.Meta.TotalNotes = 2;
  auto *measure = new Measure();
  chart.Measures.push_back(measure);
  auto add = [&](long long time, Note *note) {
    auto *row = new TimeLine(9, false);
    row->Timing = time;
    row->SetNote(1, note);
    measure->TimeLines.push_back(row);
  };
  const auto pair = [&](long long start, long long end, LongNoteType type) {
    auto *head = new LongNote(1, type);
    auto *tail = new LongNote(2, type);
    head->Tail = tail;
    tail->Head = head;
    add(start, head);
    add(end, tail);
  };
  if (adjacent) {
    pair(1'000'000, 1'100'000, LongNoteType::LongNote);
    pair(1'130'000, 1'230'000, LongNoteType::LongNote);
  } else pair(1'000'000, 2'000'000, LongNoteType::ChargeNote);
  return buildGameplayDefinition(chart, 0);
}

static void print(GameplaySimulation &simulation) {
  const auto s = simulation.snapshot();
  std::cout << " passed=" << s.stagePassedNotes << " EX=" << s.score
            << " PG=" << s.judgeCounts[PGreat] << " GR=" << s.judgeCounts[Great]
            << " GD=" << s.judgeCounts[Good] << " BAD=" << s.judgeCounts[Bad]
            << " PR=" << s.judgeCounts[Poor] << " terminal=" << simulation.terminal() << '\n';
}

static void adjacent(GameplayRuleset ruleset, bool split) {
  const auto chart = make(7, true);
  GameplaySimulation simulation(chart, {
      .judge = CompiledGameplayJudge::from(compileGameplayJudgeRules(ruleset, 2)),
      .attempt = {.autoPlay = true}});
  simulation.advanceTo(1'000'000, 1'000'000);
  simulation.advanceTo(1'100'000, 1'100'000);
  if (split) simulation.advanceTo(1'110'000, 1'110'000);
  simulation.advanceTo(1'130'000, 1'130'000);
  simulation.advanceTo(1'231'000, 1'231'000);
  simulation.advanceTo(1'500'000, 1'500'000);
  std::cout << gameplayRulesetLabel(ruleset) << " adjacent split=" << split;
  print(simulation);
}

static void release(int mode, long long late) {
  const auto chart = make(mode);
  const auto judge = CompiledGameplayJudge::from(compileGameplayJudgeRules(
      GameplayRuleset::Beatoraja, 3, 100, 100, CourseJudgementConstraint::None,
      CandidateSelectionMode::Lowest, mode));
  GameplaySimulation simulation(chart, {.judge = judge});
  simulation.applyPressAt(1, 1, {.songTimeMicros = 1'000'000});
  simulation.applyReleaseAt(1, {.songTimeMicros = 2'000'000 + late});
  simulation.advanceTo(3'000'000, 3'000'000);
  std::cout << mode << "K late=" << late << " windowGood="
            << (judge.judgeAt(NoteJudgeRole::LongNoteTail, 2'000'000,
                              2'000'000 + late).judgement == Good);
  print(simulation);
}

int main() {
  for (auto ruleset : {GameplayRuleset::LR2, GameplayRuleset::Beatoraja})
    for (bool split : {true, false}) adjacent(ruleset, split);
  for (int mode : {5, 7, 9})
    for (long long late : {150'000, 150'001, 183'000, 183'001, 200'000}) release(mode, late);
}
