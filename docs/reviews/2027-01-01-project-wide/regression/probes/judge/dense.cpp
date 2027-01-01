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
 meta.KeyMode=7; meta.LnMode=1; meta.TotalNotes=2; meta.Total=200; meta.HasTotal=true;meta.Rank=2;
 meta.BmsPath="synthetic/chart.bms"; meta.MD5=std::string(32,'b'); meta.SHA256=std::string(64,'a');
 auto* measure=new Measure();chart.Measures.push_back(measure);
 for(int j=0;j<2;j++){auto* r=new TimeLine(8,false);r->Timing=(j+1)*1000000;measure->TimeLines.push_back(r);r->SetNote(j,new Note(j+1));}
 for(auto ruleset:{GameplayRuleset::Beatoraja,GameplayRuleset::LR2}){
  for(bool abort:{false,true})for(int percent:{50,100,150,200}){
    std::cout<<gameplayRulesetLabel(ruleset)<<" abort="<<abort<<" rate="<<percent<<std::flush;
    const auto policy = buildGameplayRulesetPolicy(meta, {.ruleset = ruleset,.playbackRatePercent=percent});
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
    proof.inputDevices = {InputDeviceCategory::Keyboard};
    const auto definition = buildGameplayDefinition(chart, meta.LnMode);
    GameplaySimulation live(definition,
        {.judge = policy.policy->judge, .gaugeRules = policy.policy->gauge});
    ReplayChartDocument doc;
    doc.timeBounds={abort?1'500'000:7'001'000,abort};
    proof.playback.percent=percent;doc.playback.setup.playback=proof.playback;
    doc.playback.setup.chart = {meta.MD5,meta.SHA256,meta.KeyMode};
    doc.playback.setup.ruleset = proof.ruleset;
    doc.playback.setup.candidateSelection = proof.candidateSelection;
    doc.playback.setup.longNoteMode = meta.LnMode;
    std::atomic<Time> now=1'010'000;
    auto w=std::make_unique<RealtimeGameplayWorker>(buildGameplayDefinition(chart,1),RealtimeGameplayWorkerConfig{
     .epoch=7,.simulation={.judge=policy.policy->judge,.gaugeRules=policy.policy->gauge},
     .clock={.context=&now,.mapSteadyToSong=[](void*,Time s)->std::optional<Time>{return s;},.currentSongTime=[](void*p)->std::optional<Time>{return static_cast<std::atomic<Time>*>(p)->load();}},
     .inputTriggeredKeysounds=false,.maximumReplayJudgementUpdates=100000});
    const auto push=[&](int lane,bool pressed,Time raw){
      check(w->enqueueInput({.epoch=7,.type=pressed?RealtimeGameplayInputType::Press:RealtimeGameplayInputType::Release,.source=RealtimeGameplayInputSource::Physical,.lane=lane,.compensateLane=lane,.steadyTimestampMicros=raw,.hasReplayControl=true,.replayControl={.lane=lane}}),"enqueue");
      GameplayInputContext c{.songTimeMicros=raw,.laneBeamTimeMicros=raw};
      live.beginInputUpdate(lane,pressed,c);if(pressed)live.pressLane(lane,lane,c);else live.releaseLane(lane,c);live.finishInputUpdate(c);
    };
    for(int i=0;i<4080;i++) push(3,!(i%2),100000+i*100);
    push(0,true,1000000);push(0,false,1010000);
    check(w->start(),"start");waitFor([&]{return w->acquireLatestSnapshot()->attempt.judgeCounts[PGreat]==1;});
    check(w->suspend(),"pause");
    check(w->copyAcceptedReplayInputWhileQuiescent()->size()==4082,"drain");
    push(2,true,1100000);push(2,false,1101000);
    now=doc.timeBounds.completionSongTimeMicros;
    check(w->resume(),"resume");
    if(abort){check(w->suspend(),"pause2");}else waitFor([&]{return w->acquireLatestSnapshot()->attempt.judgeCounts[Poor]==1;});
    w->stop();
    live.advanceTo(now,now);
    auto input=w->copyAcceptedReplayInputWhileQuiescent();check(input&&input->size()==4084,"raw input");
    bool equal=std::ranges::equal(w->copyReplayEventsWhileQuiescent(),live.replayEvents());
    std::cout<<" raw="<<input->size()<<" eventsEqual="<<equal<<std::flush;
    if(abort)live.finalizeAbortedAttempt(now);
    RhythmState state(&chart, false, ruleset);
    static_cast<GameplayScoreState &>(state)=live.scoreState();
    std::string why;
    const auto saved=result_persistence::captureModernChartResult("123e4567-e89b-42d3-a456-426614174000",meta,state,makeScoreProvenance(proof),meta.LnMode,1'700'000'000'123LL,why);
    check(saved.has_value(),why);
    auto norm=normalizeReplayInput(*input,doc.timeBounds,why);check(norm.has_value(),why);
    doc.playback.input=*norm;
    doc.playback.judgementTimeline=w->copyJudgementTimelineWhileQuiescent();finalizeLocalJudgementTimeline(doc.playback,doc.timeBounds);
    check(doc.playback.judgementTimeline.has_value(),"timeline");
    for(bool v5:{true,false}){
      if(!v5){doc.playback.judgementTimeline.reset();for(auto&e:doc.playback.input){e.lr2UpdateIndex=0;e.beatorajaInputDelayMicros=0;}}
      BeatorajaReplayCodec codec;auto bytes=codec.encodeChart(doc,1'700'000'000'123LL,why);check(bytes.has_value(),why);
      auto dec=codec.decode(*bytes,{{7},{doc.timeBounds}});check(dec.chart.has_value(),dec.diagnostic);
      auto outcome=ReplayPlaybackMaterializer::materializeForConsumers(*dec.chart,*saved,chart);
      check(outcome.judgedResult.has_value(),outcome.diagnostic);
      std::cout<<(v5?" v5=":" inputOnly=")<<outcome.judgedResult->score.score<<" matched="<<outcome.matched()<<" "<<result_persistence::describeChartScoreDifference(saved->score,outcome.judgedResult->score)<<std::flush;
    }
    std::cout<<std::endl;
  }
 }
}
