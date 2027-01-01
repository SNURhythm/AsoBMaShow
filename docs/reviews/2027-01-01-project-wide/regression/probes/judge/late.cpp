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
void check(bool b,std::string why){ if (!b)throw std::runtime_error(why); }
template<class F> void waitFor(F f){ for(int i=0;i<2000;i++){if (f())return;std::this_thread::sleep_for(std::chrono::milliseconds(1));}std::cerr<<"timeout"; std::exit(1);}
int main(int argc,char**argv){ Time lag=argc>1?std::stoll(argv[1]):300000; Time offset=argc>2?std::stoll(argv[2]):10000;
 Chart chart;auto&meta=chart.Meta;
 meta.KeyMode=7; meta.LnMode=1; meta.TotalNotes=2; meta.Total=200; meta.HasTotal=true;meta.Rank=2;
 meta.BmsPath="synthetic/chart.bms"; meta.MD5=std::string(32,'b'); meta.SHA256=std::string(64,'a');
 auto* measure=new Measure();chart.Measures.push_back(measure);
 for(int j=0;j<2;j++){auto* r=new TimeLine(8,false);r->Timing=(j+1)*1000000;measure->TimeLines.push_back(r);r->SetNote(j,new Note(j+1));}
 for(auto ruleset:{GameplayRuleset::Beatoraja,GameplayRuleset::LR2}){
  std::vector<std::byte> ref;
  for(bool late:{false,true}){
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
    proof.inputDevices = {InputDeviceCategory::Keyboard};
    const auto definition = buildGameplayDefinition(chart, meta.LnMode);
    GameplaySimulation live(definition,
        {.judge = policy.policy->judge, .gaugeRules = policy.policy->gauge});
    ReplayChartDocument doc;
    doc.timeBounds = {7'001'000, false};
    doc.playback.setup.chart = {meta.MD5,meta.SHA256,meta.KeyMode};
    doc.playback.setup.ruleset = proof.ruleset;
    doc.playback.setup.candidateSelection = proof.candidateSelection;
    doc.playback.setup.longNoteMode = meta.LnMode;
    std::atomic<Time> now=late?1'000'000+offset+lag:0;
    auto w=std::make_unique<RealtimeGameplayWorker>(buildGameplayDefinition(chart,1),RealtimeGameplayWorkerConfig{
     .epoch=7,.simulation={.judge=policy.policy->judge,.gaugeRules=policy.policy->gauge},
     .clock={.context=&now,.mapSteadyToSong=[](void*,Time s)->std::optional<Time>{return s;},.currentSongTime=[](void*p)->std::optional<Time>{return static_cast<std::atomic<Time>*>(p)->load();}},
     .inputTriggeredKeysounds=false,.maximumReplayJudgementUpdates=100000});
    check(w->start(),"start");
    if(late){waitFor([&]{return w->acquireLatestSnapshot()->attempt.judgeCounts[Poor]>=1;});live.advanceTo(now,now);}
    for(bool pressed:{true,false}){
      Time raw=(pressed?1'000'000:1'010'000)+offset+lag, delay=ruleset==GameplayRuleset::Beatoraja?lag:0;
      check(w->enqueueInput({.epoch=7,.type=pressed?RealtimeGameplayInputType::Press:RealtimeGameplayInputType::Release,.source=RealtimeGameplayInputSource::LegacyAdapter,.lane=0,.compensateLane=0,.steadyTimestampMicros=raw,.inputDelayMicros=delay,.hasReplayControl=true,.replayControl={.lane=0}}),"enqueue");
      GameplayInputContext c{.songTimeMicros=raw,.laneBeamTimeMicros=raw,.inputDelayMicros=delay};
      live.beginInputUpdate(0,pressed,c);if(pressed)live.pressLane(0,0,c);else live.releaseLane(0,c);live.finishInputUpdate(c);
    }
    check(w->suspend(),"suspend");
    now=doc.timeBounds.completionSongTimeMicros;
    check(w->resume(),"resume");
    waitFor([&]{auto s=w->acquireLatestSnapshot();return s->attempt.judgeCounts[Poor]+s->attempt.judgeCounts[PGreat]+s->attempt.judgeCounts[Bad]+s->attempt.judgeCounts[Good]>=2;});w->stop();
    live.advanceTo(now,now);
    auto input=w->copyAcceptedReplayInputWhileQuiescent();check(input&&input->size()==2,"raw input");
    auto s=w->acquireLatestSnapshot();
    std::cout<<gameplayRulesetLabel(ruleset)<<" late="<<late<<" PG="<<s->attempt.judgeCounts[PGreat]<<" poor="<<s->attempt.judgeCounts[Poor]<<" EX="<<live.scoreState().getScore()<<" eventsEqual="<<(std::ranges::equal(w->copyReplayEventsWhileQuiescent(),live.replayEvents()))<<std::flush;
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
      if(v5){if(!late)ref=*bytes;else std::cout<<" v5same="<<(ref==*bytes);}
      auto dec=codec.decode(*bytes,{{7},{doc.timeBounds}});check(dec.chart.has_value(),dec.diagnostic);
      auto outcome=ReplayPlaybackMaterializer::materializeForConsumers(*dec.chart,*saved,chart);
      check(outcome.judgedResult.has_value(),outcome.diagnostic);
      std::cout<<(v5?" v5=":" inputOnly=")<<outcome.judgedResult->score.score<<" matched="<<outcome.matched()<<" "<<result_persistence::describeChartScoreDifference(saved->score,outcome.judgedResult->score)<<std::flush;
    }
    std::cout<<std::endl;
  }
 }
}
