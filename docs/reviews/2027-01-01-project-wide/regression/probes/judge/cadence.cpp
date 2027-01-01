#include "ReplayAutoPlay.h"
#include "old_auto.h"
#include "ReplayRecordFilters.h"
#include "scene/play/GameplayRulesetPolicy.h"
#include <iostream>
using namespace bms_parser;
using namespace gameplay;
int main(){
 for (auto ruleset:{GameplayRuleset::Beatoraja,GameplayRuleset::LR2}) for(int step:{100,1000,1500,2000}) {
  std::string text = R"({"version":"1.0.0","info":{"title":"test","ln_type":3,"init_bpm":120,"resolution":5000,"total":33},"sound_channels":[{"name":"a.wav","notes":[{"x":1,"y":10001,"l":2001,"t":3}]}]})";
  std::vector<unsigned char> bytes(text.begin(),text.end()); std::atomic_bool cancel=false;
  auto scanned=bmson::Parse(bytes,false,true,cancel); auto chart=bmson::Parse(bytes,false,false,cancel);
  if(!scanned||!chart) return 1;
  auto meta=scanned->Meta;
  if(!meta.LnMode) meta.LnMode=3;
  applyEffectiveLongNoteModeToChart(*chart,3);
  auto data=replay_autoplay::BuildReplayData(*chart,GaugeType::Normal,GaugeAutoShiftMode::None,{},{},{},{},{},assist_options::kOff,false,GaugeType::AssistedEasy,ruleset);
  auto old=old_autoplay::BuildReplayData(*chart,GaugeType::Normal,GaugeAutoShiftMode::None,{},{},{},{},{},assist_options::kOff,false,GaugeType::AssistedEasy,ruleset);
  auto def=buildGameplayDefinition(*chart,chart->Meta.LnMode);
  auto policy=buildGameplayRulesetPolicy(chart->Meta,{.ruleset=ruleset,.sourceRank=chart->Meta.Rank});
  GameplaySimulation simulation(def,{.judge=policy.policy->judge,.gaugeRules=policy.policy->gauge,.attempt={.autoPlay=true}});
  for(long long n=0;n<=2'500'000;n+=step) simulation.advanceTo(n,n);
  auto &live=simulation.scoreState();
  std::cout<<gameplayRulesetLabel(ruleset)<<" step="<<step<<"us time="<<def.note(def.chronologicalNotes().front()).timingMicros<<".."<<def.note(def.chronologicalNotes().back()).timingMicros<<" old="<<old.finalGauge<<"/"<<old.clearType
     <<" export="<<data.finalGauge<<"/"<<data.clearType<<" live="<<live.currentGauge<<"/"<<live.completedClearTypeRank(chart->Meta.TotalNotes,{})<<" EX="<<live.getScore()<<std::endl;
 }
}
