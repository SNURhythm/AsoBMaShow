#include "scene/play/PlayfieldProjection.h"
#include <iostream>
#include <cmath>
#include <algorithm>
int main(){
 int cases=0,mismatches=0,carried=0;
 for(int mode:{0,1,2,3}){
  PlayfieldChartVisualModel m;m.laneOrder={0,1,2};
  double scroll=0;long long time=0;
  for(std::uint32_t i=0;i<96;++i){
    double rate= mode==0?1.0: i>12 && i<42 ?0.0: (i>59 && mode>1? -1.0:1.0);
    long long stop=(mode==3 && i==24)?200000:0;
    m.timelines.push_back({.id=i+1,.timeMicros=time,.beat=i*0.005,.scrollPosition=scroll,
                           .bpm=120,.scrollRate=rate,.stopMicros=stop,.retainedForProjection=true,.authoredOrdinal=i,.retainedOrdinal=i});
    m.notes.push_back({.id=i+10,.timelineId=i+1,.lane=2,.authoredOrdinal=i+10});scroll+=rate*0.005;time+=10000+stop;
  }
  for(std::uint32_t i=0;i<2;i++){
    m.notes.push_back({.id=i*2+1,.timelineId=3+i*5,.pairId=i*2+2,.lane=(int)i,.kind=ChartVisualNoteKind::LongHead,.authoredOrdinal=i*2+1});
    m.notes.push_back({.id=i*2+2,.timelineId=83+i*8,.pairId=i*2+1,.lane=(int)i,.kind=ChartVisualNoteKind::LongTail,.authoredOrdinal=i*2+2});
  }
  PlayfieldProjection projection; PlayfieldVisualState s;
  for(float speed:{-1.f,0.f,0.5f,2.f,4.f})for(int fade:{-100,0,100})for(int t=-100000;t<1090000;t+=10000){
    s.clock.visualTimeMicros=t;
    unsigned c=0;for(const auto&r:m.timelines)if(r.timeMicros<t-90000)c=r.retainedOrdinal;
    PlayfieldProjectionRequest req{.constantScroll=true,.constantDurationMilliseconds=120,.constantFadeInMilliseconds=fade,.latePoorTimingMicros=90000,.buildBuiltInPlan=true,
         .builtInTraversal=BuiltInRendererTraversal{.judgeY=15,.upperBound=115,.rxhs=100*speed,.hispeed=speed,.startRetainedOrdinal=c}};
    auto full=projection.project(m,s,req);req.buildBuiltInPlan=false;auto skin=projection.project(m,s,req);
    auto match=[&](const auto& a,const auto&b){
      return a.headId==b.headId && std::abs(a.tailScrollDelta-b.tailScrollDelta)<0.00001 && std::abs(a.headScrollDelta-b.headScrollDelta)<0.00001;};
    ++cases;
    if(!std::ranges::equal(full.longNotes,skin.longNotes,match)||full.notes.size()!=skin.notes.size()){
      if(++mismatches<=6)std::cout<<"mode="<<mode<<" speed="<<speed<<" fade="<<fade<<" t="<<t<<" c="<<c<<" full="<<full.longNotes.size()<<" skin="<<skin.longNotes.size()<<"\n";
    }
    req.builtInTraversal->startRetainedOrdinal=0;auto fromStart=projection.project(m,s,req);
    for(const auto& a:fromStart.longNotes)if(a.tailTimeMicros>=t&&!std::ranges::any_of(skin.longNotes,[&](const auto&b){return match(a,b);})){
      if(++carried<=6)std::cout<<"drop/delta mode="<<mode<<" speed="<<speed<<" fade="<<fade<<" t="<<t<<" c="<<c<<" head="<<a.headId<<" tail="<<a.tailScrollDelta<<"\n";
    }
  }
 }
 std::cout<<"cases="<<cases<<" full_vs_constant="<<mismatches<<" cursor_vs_from_start="<<carried<<"\n";
}
