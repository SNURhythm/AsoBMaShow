#include <utility>
#include <functional>
#include "scene/play/RealtimeGameplayWorker.h"
#include "replay/BeatorajaReplayCodec.h"
#include "replay/ReplayInputRecorder.h"
#include "replay/ReplayPlaybackMaterializer.h"
#include "scene/play/GameplayRulesetPolicy.h"
#include "scene/play/RhythmState.h"
#include "ScoreProvenance.h"
#include "ReplayData.h"
#include <iostream>
using namespace bms_parser;
using namespace gameplay;
using namespace replay;
using Time=std::int64_t;
void check(bool ok,std::string why){if(!ok){std::cerr<<"failed "<<why<<std::endl; std::exit(2);}}
template<class F> void waitFor(F f){ for(int i=0;i<2000;i++){if (f())return;std::this_thread::sleep_for(std::chrono::milliseconds(1));}std::cerr<<"timeout"; std::exit(1);}
int main(){
 Chart chart;auto&meta=chart.Meta;
 meta.KeyMode=7; meta.LnMode=1; meta.TotalNotes=1; meta.Total=70; meta.HasTotal=true;meta.Rank=2;
 meta.BmsPath="synthetic/chart.bms"; meta.MD5=std::string(32,'b'); meta.SHA256=std::string(64,'a');
 auto* measure=new Measure();chart.Measures.push_back(measure);

 auto *m=new TimeLine(8,false);m->Timing=1'500'000;measure->TimeLines.push_back(m);m->SetLandmineNote(0,new LandmineNote(30.0F));
 auto *n=new TimeLine(8,false);n->Timing=1'501'000;measure->TimeLines.push_back(n);n->SetNote(0,new Note(1));
 for(auto ruleset:{GameplayRuleset::LR2,GameplayRuleset::Beatoraja}){
   std::vector<std::byte> ref;
   for(auto kind:{LogicalControlKind::Start,LogicalControlKind::Select})for(int variant:{0,1,2,3}){ bool duplicate=variant==1||variant==2;
    std::cout<<gameplayRulesetLabel(ruleset)<<(kind==LogicalControlKind::Start?" START":" SELECT")<<" variant="<<variant<<std::flush;
    const auto policy = buildGameplayRulesetPolicy(meta, {.ruleset = ruleset});
    check(policy.built(), "recorded clock fixture has a valid live policy");
    if (!policy.built()) continue;
    ScoreProvenanceBuildInput proof;
    proof.chartMeta = meta;
    proof.longNoteMode = meta.LnMode;
    proof.ruleset = RulesetDescriptor::For(ruleset);
    proof.sourceJudgeRank = meta.Rank;
    proof.effectiveJudgeContexts = policy.policy->judge.rules().contexts;
    proof.candidateSelection = policy.policy->judge.rules().candidateSelection;
    proof.totalNotes = meta.TotalNotes;
    proof.authoredGaugeTotal = meta.Total;
    proof.effectiveGaugeTotal = policy.policy->gauge.effectiveTotal;
    proof.inputDevices = {InputDeviceCategory::Keyboard,InputDeviceCategory::Touch};
    const auto definition = buildGameplayDefinition(chart, meta.LnMode);
    GameplaySimulation live(definition,
        {.judge = policy.policy->judge, .gaugeRules = policy.policy->gauge});
    ReplayChartDocument doc;
    doc.timeBounds = {7'001'000, false};
    doc.playback.setup.chart = {meta.MD5,meta.SHA256,meta.KeyMode};
    doc.playback.setup.ruleset = proof.ruleset;
    doc.playback.setup.candidateSelection = proof.candidateSelection;
    doc.playback.setup.longNoteMode = meta.LnMode;
    Time now=doc.timeBounds.completionSongTimeMicros;
    struct Clock {Time end; std::function<void()> atMine;}; Clock clock{now};
    auto w=std::make_unique<RealtimeGameplayWorker>(buildGameplayDefinition(chart,1),RealtimeGameplayWorkerConfig{
     .epoch=7,.simulation={.judge=policy.policy->judge,.gaugeRules=policy.policy->gauge},
     .clock={.context=&clock,.mapSteadyToSong=[](void*,Time s)->std::optional<Time>{return s;},.currentSongTime=[](void*p)->std::optional<Time>{auto*c=static_cast<Clock*>(p);if(c->atMine){auto emit=std::exchange(c->atMine,{});emit();return 1500500;}return c->end;}},
     .inputTriggeredKeysounds=false,.maximumReplayJudgementUpdates=100000});

    const auto command=[&](Time t,bool down,RealtimeGameplayInputSource source){
      check(w->enqueueInput({.epoch=7,.type=down?RealtimeGameplayInputType::Press:RealtimeGameplayInputType::Release,.source=source,.steadyTimestampMicros=t,.hasReplayControl=true,.replayControl={.kind=kind,.player=1,.lane=-1},.replayOnly=source==RealtimeGameplayInputSource::Physical}),"command");
    };
    command(1200000,true,RealtimeGameplayInputSource::Physical);
    if(duplicate)command(variant==1?1500500:1300000,true,RealtimeGameplayInputSource::Touch);
    if(variant==2){
      command(1450000,false,RealtimeGameplayInputSource::Physical);
      command(1500500,false,RealtimeGameplayInputSource::Touch);
    }
    const auto remaining=[&]{
    for(bool pressed:{true,false}){
      Time raw=pressed?1501000:1550000,delay=0;
      check(w->enqueueInput({.epoch=7,.type=pressed?RealtimeGameplayInputType::Press:RealtimeGameplayInputType::Release,.source=RealtimeGameplayInputSource::Physical,.lane=0,.compensateLane=0,.steadyTimestampMicros=raw,.inputDelayMicros=delay,.hasReplayControl=true,.replayControl={.lane=0}}),"enqueue");
      GameplayInputContext c{.songTimeMicros=raw,.laneBeamTimeMicros=raw,.inputDelayMicros=delay};
      live.beginInputUpdate(0,pressed,c);if(pressed)live.pressLane(0,0,c);else live.releaseLane(0,c);live.finishInputUpdate(c);
    }

    if(variant!=2)command(1600000,false,RealtimeGameplayInputSource::Physical);
    if(variant==1)command(1600000,false,RealtimeGameplayInputSource::Touch);
    };
    if(variant==3){
      live.advanceTo(1500500,1500500);
      clock.atMine=remaining;
    }else remaining();
    check(w->start(),"start");
    waitFor([&]{return w->acquireLatestSnapshot()->terminalReason==GameplayTerminalReason::ChartComplete;});
    check(w->suspend(),"pause");
    w->stop();
    live.advanceTo(now,now);
    auto input=w->copyAcceptedReplayInputWhileQuiescent();check(input&&input->size()==4+2*int(duplicate),"raw count");
    bool equal=std::ranges::equal(w->copyReplayEventsWhileQuiescent(),live.replayEvents());
    std::cout<<" raw="<<input->size()<<" eventsEqual="<<equal<<std::flush;
    RhythmState state(&chart, false, ruleset);
    static_cast<GameplayScoreState &>(state)=live.scoreState();
    std::string why;
    const auto saved=result_persistence::captureModernChartResult("123e4567-e89b-42d3-a456-426614174000",meta,state,makeScoreProvenance(proof),meta.LnMode,1'700'000'000'123LL,why);
    check(saved.has_value(),why);
    auto norm=normalizeReplayInput(*input,doc.timeBounds,why);check(norm.has_value(),why);
    doc.playback.input=*norm;
    doc.playback.judgementTimeline=w->copyJudgementTimelineWhileQuiescent();finalizeLocalJudgementTimeline(doc.playback,doc.timeBounds);
    check(doc.playback.judgementTimeline.has_value(),"timeline");

    std::cout<<" norm="<<norm->size()<<" gauges="<<saved->score.finalGauge<<" lamp="<<saved->score.clearType<<" updates=";
    for(auto t:doc.playback.judgementTimeline->lr2Updates)std::cout<<t<<",";
    for(bool v5:{true,false}){
      if(!v5){doc.playback.judgementTimeline.reset();for(auto&e:doc.playback.input){e.lr2UpdateIndex=0;e.beatorajaInputDelayMicros=0;}}
      BeatorajaReplayCodec codec;auto bytes=codec.encodeChart(doc,1'700'000'000'123LL,why);check(bytes.has_value(),why);
      if(variant==1&&v5)ref=*bytes;
      if(variant==3&&v5)std::cout<<" identical_to_variant1="<<(ref==*bytes);
      auto dec=codec.decode(*bytes,{{7},{doc.timeBounds}});check(dec.chart.has_value(),dec.diagnostic);
      auto outcome=ReplayPlaybackMaterializer::materializeForConsumers(*dec.chart,*saved,chart);
      check(outcome.judgedResult.has_value(),outcome.diagnostic);
      std::cout<<(v5?" v5=":" inputOnly=")<<outcome.judgedResult->score.finalGauge<<"/"<<outcome.judgedResult->score.clearType<<" matched="<<outcome.matched()<<" "<<outcome.diagnostic<<std::flush;
    }
    std::cout<<std::endl;
  }
 }
}
