#include "ReplayAutoPlay.h"
#include "old_auto.h"
#include "ReplayRecordFilters.h"
#include "scene/play/GameplayRulesetPolicy.h"
#include <iostream>
using namespace bms_parser;
using namespace gameplay;
int main(){
 for (auto ruleset:{GameplayRuleset::Beatoraja,GameplayRuleset::LR2}) for(bool hold:{false,true}) {
  std::string text = hold ? R"({"version":"1.0.0","info":{"title":"test","ln_type":1,"init_bpm":120,"resolution":240,"total":20},"sound_channels":[{"name":"a.wav","notes":[{"x":1,"y":480,"l":480,"t":3}]}]})"
    : R"({"version":"1.0.0","info":{"title":"test","init_bpm":120,"resolution":240,"total":100},"sound_channels":[{"name":"a.wav","notes":[{"x":1,"y":480},{"x":1,"y":960}]}]})";
  std::vector<unsigned char> bytes(text.begin(),text.end()); std::atomic_bool cancel=false;
  auto scanned=bmson::Parse(bytes,false,true,cancel); auto chart=bmson::Parse(bytes,false,false,cancel);
  if(!scanned||!chart) return 1;
  auto meta=scanned->Meta;
  if(!meta.LnMode) meta.LnMode=3;
  applyEffectiveLongNoteModeToChart(*chart,3);
  auto s=replay_autoplay::BuildSummary(meta,GaugeType::Normal,GaugeAutoShiftMode::None,{},{},{},{},assist_options::kOff,{},ruleset);
  auto old=old_autoplay::BuildSummary(meta,GaugeType::Normal,GaugeAutoShiftMode::None,{},{},{},{},assist_options::kOff,{},ruleset);
  auto row=makeAutoPlayResultRecord(s);
  auto data=replay_autoplay::BuildReplayData(*chart,GaugeType::Normal,GaugeAutoShiftMode::None,{},{},{},{},{},assist_options::kOff,false,GaugeType::AssistedEasy,ruleset);
  auto def=buildGameplayDefinition(*chart,chart->Meta.LnMode);
  auto policy=buildGameplayRulesetPolicy(chart->Meta,{.ruleset=ruleset,.sourceRank=chart->Meta.Rank});
  GameplaySimulation simulation(def,{.judge=policy.policy->judge,.gaugeRules=policy.policy->gauge,.attempt={.autoPlay=true}});
  for(long long n=0;n<=2'500'000;n+=1000) simulation.advanceTo(n,n);
  auto &live=simulation.scoreState();
  std::cout<<gameplayRulesetLabel(ruleset)<<" t3="<<hold<<" originalMode="<<scanned->Meta.LnMode<<" summaryMode="<<meta.LnMode<<" count="<<meta.TotalNotes<<" holds="<<meta.TotalLongNotes<<" old="<<old.finalGauge<<"/"<<old.clearType<<" summary="<<s.finalGauge<<"/"<<s.clearType<<" rankAvailable="<<row.clearRankAvailable
     <<" MAXfilter="<<replay_record_filters::matches(row,{.clearMarkRank=800})<<" FAILEDfilter="<<replay_record_filters::matches(row,{.clearMarkRank=0})
     <<" export="<<data.finalGauge<<"/"<<data.clearType<<" live="<<live.currentGauge<<"/"<<live.completedClearTypeRank(chart->Meta.TotalNotes,{})<<" EX="<<live.getScore()<<std::endl;
 }
}
