#include "scene/play/RhythmLaneInputController.h"
#include <atomic>
#include <iostream>
using namespace bms_parser;
int main(){
for(int x:{1,8}) for(bool eager:{false,true}){
 std::string text=R"({"version":"1.0.0","info":{"title":"test","mode_hint":"beat-7k","ln_type":2,"init_bpm":120,"resolution":240,"total":100},"sound_channels":[{"name":"a.wav","notes":[{"x":X,"y":480,"l":480,"t":2}]}]})";
 text[text.find("X")]='0'+x;
 std::vector<unsigned char> bytes(text.begin(),text.end());std::atomic_bool cancel=false;
 auto chart=bmson::Parse(bytes,false,false,cancel); if(!chart)return 1;
 LongNote *head=nullptr;
 for(auto *m:chart->Measures)for(auto *t:m->TimeLines)for(auto *n:t->Notes)
   if(auto*h=dynamic_cast<LongNote*>(n);h&&!h->IsTail())head=h;
 if(!head)return 2;
 head->Press(head->Timeline->Timing);
 std::unordered_map<int,bool> held;RhythmLaneInputController controller(chart.get(),nullptr,held,Judge(1));
 held[head->Lane]=true;
 if(eager)controller.prepareOrdinaryInput();
 const auto result=controller.releaseLane(head->Lane,{.songTimeMicros=head->Tail->Timeline->Timing},x==8);
 std::cout<<"x="<<x<<" lane="<<head->Lane<<" total="<<chart->Meta.TotalNotes<<" totalLN="<<chart->Meta.TotalLongNotes<<" totalBS="<<chart->Meta.TotalBackSpinNotes<<" eager="<<eager<<" tail="<<(result.note==head->Tail)<<" PG="<<(result.judge.judgement==PGreat)<<" stillHolding="<<head->Tail->IsHolding<<std::endl;
}
}
