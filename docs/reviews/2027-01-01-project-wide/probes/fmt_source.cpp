// Extract the methods unchanged apart from the host name at the reviewed revision.
// sed -n '317,328p;4777,4958p' src/scene/ChartViewerScene.cpp | sed 's/ChartViewerScene::/Drawer::/g' > fmt_drawer.inc
// sed -n '1542,1661p;1782,1833p' src/scene/ChartViewerScene.cpp > fmt_canvas.inc
#include "scene/ChartSourceDocument.h"
#include "ArchiveFile.h"
#include "ChartPlayability.h"
#include <cassert>
#include <iostream>
#include <sstream>
#include <iomanip>
#include <chrono>
#include <algorithm>

using Bytes = std::vector<unsigned char>;
struct Drawer {
  struct RandomOption { size_t index; int maxValue, selectedValue, depth; size_t sourceLine; };
  struct { bms_parser::ChartMeta meta; } record;
  Bytes chartSourceBytes;
  std::vector<int> selectedRandomValues;
  std::vector<RandomOption> scanActiveRandomOptions(const Bytes *) const;
};
#include "fmt_drawer.inc"
struct Canvas {
  bms_parser::Chart *chart;
  std::vector<int> laneOrder;
  std::vector<const bms_parser::TimeLine *> orderedTimelines;
  double totalBeatLength = 0;
  explicit Canvas(bms_parser::Chart *c) : chart(c), laneOrder(c->Meta.GetTotalLaneIndices()) {
    for (auto *m : c->Measures) {
      totalBeatLength += m->Scale;
      for (auto *tl : m->TimeLines) orderedTimelines.push_back(tl);
    }
  }
#include "fmt_canvas.inc"
};
std::unique_ptr<bms_parser::Chart> parse(const Bytes &bytes, std::string path, std::vector<int> choices = {}) {
  std::atomic_bool cancelled = false;
  bms_parser::Parser p;
  bms_parser::Chart *raw = nullptr;
  p.SetRandomValues(choices);
  p.Parse(bytes, &raw, false, false, cancelled, path);
  if (raw && chart_playability::error(*raw)) throw std::runtime_error("fixture rejected");
  return std::unique_ptr<bms_parser::Chart>(raw);
}
void check(std::string name, std::string source, std::string path = "demo.bms") {
  const Bytes bytes(source.begin(), source.end());
  auto c = parse(bytes, path, {2,1,3});
  if (!c) { std::cout << "rejected " << name << "\n"; return; } Canvas canvas(c.get());
  Drawer drawer;
  drawer.record.meta.BmsPath = path;
  drawer.selectedRandomValues = c->Meta.RandomValues;
  const auto doc = chart_source::decode(bytes);
  auto ranges = chart_source::highlights(doc, *c, 0, c->Meta.TotalLength);
  std::cout << name << " title=" << c->Meta.Title << " decoded=" << (doc == source)
            << " bpm=" << c->Meta.Bpm << '/' << c->Meta.MinBpm << '/' << c->Meta.MaxBpm
            << " first=" << canvas.orderedTimelines.front()->Bpm
            << " notes=" << c->Meta.TotalNotes << " parser=";
  for (auto v : c->Meta.RandomValues) std::cout << v << ',';
  std::cout << " drawer=";
  for (const auto &option : drawer.scanActiveRandomOptions(&bytes))
    std::cout << option.sourceLine << '=' << option.selectedValue << '/' << option.maxValue << ',';
  std::cout << " highlight=";
  for (auto r : ranges) std::cout << doc.substr(r.begin, r.end - r.begin) << ',';
  std::cout << " lanes=";
  int mines = 0;
  const auto visit = [&](int lane, const auto *note, const auto *) {
    if (dynamic_cast<const bms_parser::LandmineNote *>(note)) ++mines;
    else std::cout << lane << ',';
  };
  canvas.forEachNote(visit);
  canvas.forEachInvisibleNote(visit);
  std::cout << " mines=" << mines << '/' << c->Meta.TotalLandmineNotes << '\n';
  if (name.starts_with("json")) std::cout << doc.substr(0, 65) << '\n';
}
int main() {
  std::string branch = "#BPM 120\n#RANDOM 2\n#IF 1\n#00011:01\n#ENDIF\n#IF 2\n#00012:02\n#ENDIF\n#ENDRANDOM\n";
  check("normal", branch);
  std::string mac = branch;
  std::ranges::replace(mac, '\n', '\r');
  check("mac", mac, "demo.pms");
  std::string utf16("\xff\xfe",2);
  for (char c : "\n" + branch) { utf16 += c; utf16 += '\0'; }
  check("utf16", utf16);
  check("digits", "#CHARSET UTF-8\n#BPM 120\n#RANDOM ２\n#IF １\n#00011:01\n#ENDIF\n#IF ２\n#00012:02\n#ENDIF\n#ENDRANDOM\n");
  check("nested", "#BPM 120\n#RANDOM 2\n#IF 1\n#RANDOM 2\n#IF 1\n#00011:01\n#ENDIF\n#ENDRANDOM\n#ENDIF\n#ENDRANDOM\n#RANDOM 3\n#IF 1\n#00012:02\n#ENDIF\n#IF 3\n#00013:03\n#ENDIF\n#ENDRANDOM\n");
  check("origin", "#00003:78\n#00011:0102\n");
  check("origin-extended", "#BPM01 120\n#00008:01\n#00011:0102\n");
  check("utf8-bom", "\xef\xbb\xbf#TITLE Melody\n#BPM 120\n#00011:0102\n");
  check("bom-first-bpm", "\xef\xbb\xbf#BPM 120\n#TITLE Melody\n#00011:0102\n");
  check("no-bom-first-bpm", "#BPM 120\n#TITLE Melody\n#00011:0102\n");
  check("bms", "#BPM 120\n#00011:01\n#000D2:000A\n");
  for (const std::string title : {"Melody", "한글", "夜", "風", "星", "노래"}) {
    check("json-" + title, R"({"version":"1.0.0","info":{"title":")" + title +
         R"(","init_bpm":120},"sound_channels":[{"name":"a.wav","notes":[{"x":1,"y":0}]}],"mine_channels":[{"name":"b.wav","notes":[{"x":2,"y":480,"damage":10}]}]})", "demo.bmson");
  }
  for (int count : {1000, 2000, 4000, 8000}) {
    std::ostringstream source;
    source << "#BPM 120\n";
    for (int i = 0; i < count / 16; ++i) source << '#' << std::setfill('0') << std::setw(3) << i << "11:01010101010101010101010101010101\n";
    auto text = source.str();
    auto c = parse(Bytes(text.begin(), text.end()), "probe.bms");
    Canvas canvas(c.get());
    std::vector<double> ms;
    double sink = 0;
    for (int trial = 0; trial < 5; ++trial) {
      auto start = std::chrono::steady_clock::now();
      for (auto *tl : canvas.orderedTimelines) sink += canvas.timeToBeatPosition(tl->Timing);
      ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now()-start).count());
    }
    std::ranges::sort(ms);
    std::cout << "timeline count=" << canvas.orderedTimelines.size() << " ms=" << ms[2] << " sum=" << sink << '\n';
  }
  for (std::string last : {"00", "02"}) {
    const auto text = "#BPM 140\n#00011:01\n#00111:010000" + last + "\n#00112:00000000\n#00211:01\n";
    auto c = parse(Bytes(text.begin(), text.end()), "demo.bms");
    Canvas canvas(c.get());
    std::cout << "rest=" << last << " cursor=" << canvas.beatToTimeMicros(1.75);
    for (const long long start : {2999999LL, 3000000LL}) {
      std::cout << " start=" << start << " cells=";
      for (auto r : chart_source::highlights(text, *c, start, 3200000))
        std::cout << text.substr(r.begin, r.end - r.begin) << ',';
    }
    std::cout << '\n';
  }
  for (int count : {1000,4000,8000,16000}) {
    std::ostringstream source;
    source << R"({"version":"1.0.0","info":{"title":"Demo","init_bpm":120},"sound_channels":[{"name":"a.wav","notes":[)";
    for (int i = 0; i < count; ++i) {
      if (i) source << ',';
      source << R"({"x":)" << 1+i%7 << R"(,"y":)" << i*60 << R"(,"l":0,"c":false})";
    }
    source << "]}]}";
    const auto text = source.str();
    const Bytes bytes(text.begin(), text.end());
    auto c = parse(bytes, "demo.bmson");
    if (!c || c->Meta.TotalNotes != count) return 3;
    Drawer d;
    d.record.meta = c->Meta;
    d.record.meta.BmsPath = "demo.bmson";
    d.selectedRandomValues = c->Meta.RandomValues;
    std::vector<double> ms;
    std::size_t choices = 0;
    for (int trial = 0; trial < 5; ++trial) {
      auto start = std::chrono::steady_clock::now();
      choices += d.scanActiveRandomOptions(&bytes).size();
      ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now()-start).count());
    }
    std::ranges::sort(ms);
    std::cout << "bmson notes=" << count << " bytes=" << bytes.size() << " options=" << choices << " scan_ms=" << ms[2] << '\n';
  }
}
