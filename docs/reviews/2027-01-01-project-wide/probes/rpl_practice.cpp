#include "practice/PracticePresetStore.h"
#include "practice/PracticeResultModel.h"
#include <chrono>
#include <iostream>
#include <stdexcept>

int main() {
  const auto path = std::filesystem::current_path() / "practice_synthetic";
  if (!std::filesystem::create_directory(path)) return 1;
  const std::string hash(64,'a');
  practice::PresetStore store(path);
  std::string problem;
  practice::Configuration c{.chartSha256=hash,.startMicros=60'000'000,.endMicros=90'000'000};
  if (!store.saveLastUsed(hash,c,problem) || !store.saveNamed(hash,"Finish",c,problem)) throw std::runtime_error(problem);
  auto print = [&] {
    const auto loaded=store.load(hash,120'000'000);
    if (!loaded.usable() || loaded.data.named.empty()) throw std::runtime_error("unreadable");
    auto &last=loaded.data.lastUsed;
    auto &first=loaded.data.named.front().configuration;
    std::cout << "last=" << last.startMicros << ".." << last.endMicros
              << " first=" << first.startMicros << ".." << first.endMicros << '\n';
  };
  print();
  c.startMicros=1'000'000;
  c.endMicros=5'000'000;
  if (!store.saveNamed(hash,"Start",c,problem)) throw std::runtime_error(problem);
  print();
  std::string korean;
  for (int i=0;i<43;++i) korean+="곡";
  auto id=store.saveNamed(hash,korean,c,problem);
  std::cout << "43 character Korean name=" << bool(id) << " " << problem << '\n';

  bms_parser::Chart chart;
  chart.Meta.TotalLength=200'000'000;
  chart.Meta.SHA256=hash;
  for (int i=0; i<200; ++i) {
    auto *measure = new bms_parser::Measure();
    measure->Timing = 1'000'000LL * i;
    for (int j=0; j<20; ++j) {
      auto *timeline = new bms_parser::TimeLine(8,false);
      timeline->Timing = measure->Timing + j*50'000;
      auto *note = new bms_parser::Note(1);
      note->Lane = 0;
      note->Timeline = timeline;
      timeline->Notes[0] = note;
      measure->TimeLines.push_back(timeline);
    }
    chart.Measures.push_back(measure);
  }
  ReplayData data;
  data.provenance=ScoreProvenance::Legacy();
  for (int j=0; j<20; ++j)
    data.events.push_back({.action=ReplayEventAction::Press,.lane=0,.noteTimeMicros=j*50'000LL,.judgement=PGreat});
  for (int n:{1,10,100}) {
    const std::vector<ReplayData> attempts(n,data);
    std::vector<double> elapsed;
    for(int repeat=0;repeat<3;++repeat) {
      auto t=std::chrono::steady_clock::now();
      practice::ResultModel model(chart,attempts,0);
      elapsed.push_back(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t).count());
      if (model.displayedAnalysis().overall.samples != 20*n) return 3;
    }
    std::sort(elapsed.begin(),elapsed.end());
    std::cout << "attempts=" << n << " ms=" << elapsed[1] << '\n';
  }
}
