#include "PlayOptionUtils.h"
#include "scene/play/BeatorajaHiSpeedChart.h"
#include "scene/play/PlayfieldChartVisualModel.h"
#include "practice/PracticeLaunchRequest.h"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <sstream>
#include <stdexcept>

using namespace bms_parser;
using namespace gameplay_hispeed;
std::unique_ptr<Chart> readDemo(const std::string &text, const char *path) {
  const std::vector<unsigned char> bytes(text.begin(), text.end());
  std::atomic_bool cancel = false;
  Parser parser;
  Chart *raw = nullptr;
  parser.Parse(bytes, &raw, false, false, cancel, path);
  std::unique_ptr<Chart> chart(raw);
  if (chart && chart_playability::error(*chart)) throw std::runtime_error("unplayable");
  return chart;
}
std::string keyboard(const std::string &mode) {
  return R"({"version":"1.0.0","info":{"init_bpm":120,"mode_hint":")" + mode +
         R"("},"sound_channels":[{"name":"a.wav","notes":[{"x":1,"y":0}]}]})";
}
std::string ramp(int count, bool distinct) {
  std::ostringstream out;
  out << R"({"version":"1.0.0","info":{"init_bpm":120},"bpm_events":[)";
  for (int i = 0; i < count; ++i) {
    if (i) out << ',';
    out << R"({"y":)" << i * 24 << R"(,"bpm":)" << 120 + (distinct ? i : 0) * 0.01 << '}';
  }
  out << R"(],"sound_channels":[{"name":"a.wav","notes":[{"x":1,"y":0}]}]})";
  return out.str();
}
void summary(const char *label, std::string text, const char *path) {
  auto c = readDemo(text, path);
  auto bpms = summarizeChartBpm(*c);
  auto state = State(Settings{.mode = FixMode::Main}, bpms);
  auto start = State(Settings{.mode = FixMode::Start}, bpms);
  std::cout << label << " notes=" << c->Meta.TotalNotes << " mines=" << c->Meta.TotalLandmineNotes
            << " bpm=" << bpms.start << '/' << bpms.main
            << " speed=" << start.hispeed() << '/' << state.hispeed()
            << " level=" << c->Meta.PlayLevel << '/' << beatorajaParseInt(c->Meta.PlayLevelText).value_or(0)
            << '\n';
}
int main() {
  const std::string base = "#BPM 120\n#00011:01\n#00103:B4\n#00111:0101\n";
  summary("bms", base, "demo.bms");
  summary("bms-mines", base + "#000D2:0A\n#000D3:0A\n", "demo.bms");
  summary("json-mines", R"({"version":"1.0.0","info":{"init_bpm":120},
    "bpm_events":[{"y":960,"bpm":180}],
    "sound_channels":[{"name":"a.wav","notes":[{"x":1,"y":0},{"x":1,"y":960},{"x":1,"y":1440}]}],
    "mine_channels":[{"name":"b.wav","notes":[{"x":2,"y":0,"damage":10},{"x":3,"y":0,"damage":10}]}]})", "demo.bmson");
  summary("origin", "#00003:78\n#00011:0102\n", "demo.bms");
  summary("level", "#CHARSET UTF-8\n#PLAYLEVEL １２\n" + base, "demo.bms");
  for (const char *path : {"demo.bms", "demo.pms"}) {
    for (const char *comment : {"{artist memo}\n", "(artist memo)\n"}) {
      auto c = readDemo(comment + base, path);
      std::cout << path << ' ' << comment[0] << " notes=" << (c ? c->Meta.TotalNotes : -1) << '\n';
    }
  }
  for (const char *mode : {"beat-14k", "popn-5k", "keyboard-24k", "keyboard-24k-double"}) {
    auto c = readDemo(keyboard(mode), "demo.bmson");
    auto order = play_options::defaultLaneAssignNotation(c->Meta);
    std::string error;
    bool valid = play_options::validateLaneAssignOption(c->Meta, play_options::makeLaneAssignOption(order), &error);
    std::cout << mode << " lanes=" << c->Meta.GetTotalLaneCount() << " order=" << order
              << " valid=" << valid << ' ' << error << '\n';
  }
  auto song = "#BPM 120\n#00011:01\n#00029:0001\n";
  auto replayChart = readDemo(song, "demo.bms");
  auto viewer = readDemo(song, "demo.bms");
  ReplayData replay;
  replay.provenance.doublePlayFlip = true;
  replay.playOption2 = "MIRROR";
  if (!play_options::applyReplayPlayOptions(*replayChart, replay)) return 1;
  const auto opts = practice::launchPlayOptionsFromReplay(replay);
  play_options::applySelectedPlayOptions(*viewer, opts.playOption.value_or("NORMAL"), opts.playOption2.value_or("NORMAL"));
  for (auto *c : {replayChart.get(), viewer.get()}) {
    std::cout << "dp lanes=";
    for (auto *tl : c->Measures.front()->TimeLines) for (auto *note : tl->Notes)
      if (note) std::cout << note->Lane << ',';
    std::cout << '\n';
  }
  for (const int n : {512, 1024, 2048, 4096}) {
    for (const bool distinct : {false, true}) {
      auto c = readDemo(ramp(n, distinct), "demo.bmson");
      std::vector<double> ms;
      double sink = 0;
      for (int i = 0; i < 3; ++i) {
        const auto t = std::chrono::steady_clock::now();
        sink += summarizeChartBpm(*c).main;
        ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count());
      }
      std::ranges::sort(ms);
      std::cout << "n=" << n << " distinct=" << distinct << " ms=" << ms[1] << " sum=" << sink << '\n';
    }
  }
}
