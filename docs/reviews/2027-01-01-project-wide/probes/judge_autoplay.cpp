#include "PlayOptionUtils.h"
#include "ReplayAutoPlay.h"
#include "ReplayRecordFilters.h"
#include "scene/play/GameplaySimulation.h"
#include <iostream>
using namespace gameplay;
using namespace bms_parser;

static void dp(bool records, bool flip) {
  Chart chart;
  chart.Meta.IsDP = true;
  chart.Meta.KeyMode = 14;
  chart.Meta.TotalNotes = 2;
  auto *measure = new Measure();
  chart.Measures.push_back(measure);
  auto *r = new TimeLine(16, false);
  r->Timing = 1'000'000;
  measure->TimeLines.push_back(r);
  Note *left = new Note(1), *right = new Note(2);
  r->SetNote(0, left);
  r->SetNote(9, right);
  auto info = records ? play_options::applySelectedPlayOptions(chart, "NORMAL")
                      : play_options::applySelectedPlayOptions(chart, "NORMAL", "MIRROR", flip);
  auto data = replay_autoplay::BuildReplayData(chart, GaugeType::Normal, GaugeAutoShiftMode::None,
      {}, info.option, info.seed, info.option2, info.seed2);
  std::cout << "records=" << records << " flip=" << flip << " left=" << left->Lane
            << " right=" << right->Lane << " 2P=" << data.playOption2.value_or("NORMAL")
            << " exported flip=" << data.provenance.doublePlayFlip << '\n';
}

static void gauge(GameplayRuleset ruleset, bool hell) {
  Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 2;
  chart.Meta.LnMode = hell ? 3 : 2;
  chart.Meta.Total = 40;
  chart.Meta.HasTotal = true;
  auto *measure = new Measure();
  chart.Measures.push_back(measure);
  auto *r = new TimeLine(8, false);
  auto *s = new TimeLine(8, false);
  r->Timing = 1'000'000;
  s->Timing = 2'000'000;
  measure->TimeLines.push_back(r);
  measure->TimeLines.push_back(s);
  const auto type = hell ? LongNoteType::HellChargeNote : LongNoteType::ChargeNote;
  auto *head = new LongNote(1, type), *tail = new LongNote(2, type);
  head->Tail = tail;
  tail->Head = head;
  r->SetNote(1, head);
  s->SetNote(1, tail);
  const auto chartDef = buildGameplayDefinition(chart, chart.Meta.LnMode);
  GameplaySimulation live(chartDef, {
      .judge = CompiledGameplayJudge::from(compileGameplayJudgeRules(ruleset, 2)),
      .attempt = {.autoPlay = true}});
  for (long long t = 0; t < 3'000'000; t += 1'000) live.advanceTo(t, t);
  const auto liveResult = live.snapshot();
  const auto data = replay_autoplay::BuildReplayData(chart, GaugeType::Normal,
      GaugeAutoShiftMode::None, {}, {}, {}, {}, {}, "OFF", false, GaugeType::AssistedEasy, ruleset);
  const auto summary = replay_autoplay::BuildSummary(chart.Meta, GaugeType::Normal,
      GaugeAutoShiftMode::None, {}, {}, {}, {}, "OFF", {}, ruleset);
  const auto record = makeAutoPlayResultRecord(summary);
  std::cout << gameplayRulesetLabel(ruleset) << " hcn=" << hell << " live=" << liveResult.score
            << "/" << liveResult.gauge << "/" << live.scoreState().completedClearTypeRank(chart.Meta.TotalNotes) << " events="
            << live.replayEvents().size() << " export=" << data.finalScore << "/" << data.finalGauge
            << "/" << data.clearType << " events=" << data.events.size() << " summary="
            << summary.finalScore << "/" << summary.finalGauge << "/" << summary.clearType
            << " MAX filter=" << replay_record_filters::matches(record, {.clearMarkRank = kClearTypeMaxRank})
            << " FAILED filter=" << replay_record_filters::matches(record, {.clearMarkRank = kClearTypeFailedRank}) << '\n';
}

int main() {
  for (bool flip : {false, true}) {
    dp(false, flip);
    dp(true, flip);
  }
  for (auto ruleset : {GameplayRuleset::LR2, GameplayRuleset::Beatoraja})
    for (bool hell : {false, true}) gauge(ruleset, hell);
}
