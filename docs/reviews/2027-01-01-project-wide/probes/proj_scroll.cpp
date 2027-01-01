#include "scene/play/PlayfieldProjection.h"
#include "scene/play/GameplayScrollGeometry.h"
#include "ChartPlayability.h"
#include <chrono>
#include <iostream>
#include <sstream>
#include <stdexcept>
using namespace bms_parser;

PlayfieldChartVisualModel parse(const std::string &text, const char *path = "demo.bms") {
  std::atomic_bool cancel = false;
  Parser parser;
  Chart *raw = nullptr;
  parser.Parse(std::vector<unsigned char>(text.begin(), text.end()), &raw, false, false, cancel, path);
  std::unique_ptr<Chart> c(raw);
  if (!c || chart_playability::error(*c)) throw std::runtime_error("invalid input");
  return buildPlayfieldChartVisualModel(*c, 1);
}
PlayfieldProjectionRequest request(bool dst2 = false) {
  PlayfieldProjectionRequest r{.latePoorTimingMicros = 200000, .buildBuiltInPlan = false,
    .builtInTraversal = BuiltInRendererTraversal{.judgeY = 0, .upperBound = 100, .rxhs = 200, .hispeed = 2}};
  if (dst2) r.pmsPoorDestination = PmsPoorDestinationGeometry{10, 100, -50};
  return r;
}
void dump(const PlayfieldChartVisualModel &m, long long time, PlayfieldProjectionRequest r) {
  PlayfieldProjection p;
  PlayfieldVisualState s;
  s.clock.visualTimeMicros = time;
  auto result = p.project(m,s,r);
  auto skin = adaptPlayfieldProjectionForSkin(result);
  std::cout << "time=" << time << " past=" << r.showPastNormalNotes << " dst2=" << bool(r.pmsPoorDestination)
            << " scroll=" << result.currentScrollPosition << " notes=" << skin.notes.size();
  for (const auto &n : skin.notes)
    std::cout << " (" << n.visualId << ',' << n.authoredYDisplacement << ',' << bool(n.pmsPoorYDisplacement) << ')';
  std::cout << '\n';
}
void bench(const PlayfieldChartVisualModel &m, long long time, bool dst2, bool constant=false) {
  PlayfieldProjection p;
  PlayfieldVisualState s;
  auto r = request(dst2);
  r.constantScroll = constant;
  s.clock.visualTimeMicros = time;
  auto result = p.project(m,s,r);
  r.builtInTraversal->startRetainedOrdinal = result.builtInPlan.nextStartRetainedOrdinal;
  std::vector<double> us;
  size_t sink = 0;
  for (int trial = 0; trial < 9; ++trial) {
    ++s.clock.serial;
    s.clock.visualTimeMicros = time + trial*1000;
    auto start = std::chrono::steady_clock::now();
    auto q = p.project(m,s,r);
    us.push_back(std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count());
    sink += q.notes.size()+q.longNotes.size();
    r.builtInTraversal->startRetainedOrdinal = q.builtInPlan.nextStartRetainedOrdinal;
  }
  std::ranges::sort(us);
  std::cout << "rows=" << m.timelines.size() << " dst2=" << dst2 << " cursor="
            << r.builtInTraversal->startRetainedOrdinal << " us=" << us[4] << " sink=" << sink << '\n';
}
int main() {
  auto m = parse("#BPM 120\n#00011:01020304\n", "demo.pms");
  for (long long time : {-1500000LL, -500000LL, -250000LL, 0LL, 50000LL}) dump(m,time,request());
  auto past = request();
  past.showPastNormalNotes = true;
  dump(m,50000,past);
  past.visibleScrollBefore = 1;
  past.visibleScrollAfter = .5;
  dump(m,50000,past);
  for (long long time : {-1LL,0LL,1LL,500000LL,500001LL}) dump(m,time,request(true));
  for (int n : {64,256,1024,2048}) {
    std::ostringstream out;
    out << R"({"version":"1.0.0","info":{"mode_hint":"popn-9k","init_bpm":120,"resolution":)" << n <<
      R"(},"sound_channels":[{"name":"a.wav","notes":[{"x":1,"y":0},{"x":1,"y":)" << n*4 << '}';
    for (int i=1;i<n;++i) out << R"(,{"x":0,"y":)" << i*2 << '}';
    out << "]}]}";
    auto dense = parse(out.str(), "demo.bmson");
    for (bool dst2 : {false,true}) bench(dense,1000000,dst2);
  }
  for (int n : {128,512,2048}) for (bool hold : {false,true}) {
    std::ostringstream out;
    out << R"({"version":"1.0.0","info":{"init_bpm":120,"resolution":240},"sound_channels":[{"name":"a.wav","notes":[{"x":1,"y":)"
        << (hold ? 0 : (n-8)*30) << R"(,"l":)" << (hold ? (n+8)*30 : 16*30) << '}';
    for (int i=0;i<n+16;++i) out << R"(,{"x":2,"y":)" << i*30 << '}';
    out << "]}]}";
    auto model = parse(out.str(), "demo.bmson");
    std::cout << "long=" << hold << " ";
    bench(model,n*62500LL,false);
  }
  for (std::string multiplier : {"1", "0", "-1"}) {
    auto chart = parse("#BPM 120\n#SPEED01 " + multiplier + "\n#SPEED02 1\n#000SP:01010200\n#00011:01020304\n");
    PlayfieldProjection p;
    PlayfieldVisualState s;
    s.clock.visualTimeMicros = 125000;
    auto a = chartVisualTimelineAuthorityAtTime(chart,s.clock.visualTimeMicros);
    auto r = request();
    auto &lane = *r.builtInTraversal;
    lane.hispeed *= static_cast<float>(a.speedMultiplier);
    lane.rxhs = (lane.upperBound - lane.judgeY)*lane.hispeed;
    auto q = p.project(chart,s,r);
    auto skin = adaptPlayfieldProjectionForSkin(q);
    std::cout << "speed=" << a.speedMultiplier << " rxhs=" << lane.rxhs << " notes=" << skin.notes.size();
    for (auto n : skin.notes) {
      auto delta = n.authoredYDisplacement;
      auto skinY = n.scrollSpeed ? delta*100*(*n.scrollSpeed) : delta;
      std::cout << " (capture=" << delta*lane.rxhs << " lowered=" << skinY << ')';
    }
    std::cout << '\n';
  }
  for (int count : {512,2048,8192}) for (int scroll : {1,0}) {
    std::ostringstream out;
    out << R"({"version":"1.0.0","info":{"init_bpm":120,"resolution":240},"scroll_events":[{"y":0,"rate":)"
        << scroll << R"(},{"y":)" << (count-8)*30 << R"(,"rate":1}],"sound_channels":[{"name":"a.wav","notes":[)";
    for (int i=0;i<count;++i) {
      if(i) out << ',';
      out << R"({"x":)" << 1+i%7 << R"(,"y":)" << i*30 << '}';
    }
    out << "]}]}";
    auto chart = parse(out.str(), "demo.bmson");
    std::cout << "constant=1 scroll=" << scroll << " ";
    bench(chart,125000,false,true);
  }
}
