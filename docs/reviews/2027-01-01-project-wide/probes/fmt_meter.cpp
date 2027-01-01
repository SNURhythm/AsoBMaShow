#include "PlayOptionUtils.h"
#include "PrepMetronome.h"
#include "practice/PracticeConfiguration.h"
#include <iostream>
#include <stdexcept>

using namespace bms_parser;
std::unique_ptr<Chart> parse(const std::string &text, const char *path,
                             const std::vector<int> &random = {}) {
  const std::vector<unsigned char> bytes(text.begin(), text.end());
  std::atomic_bool cancel = false;
  Parser parser;
  parser.SetRandomSeed(1);
  parser.SetRandomValues(random);
  Chart *raw = nullptr;
  parser.Parse(bytes, &raw, false, false, cancel, path);
  std::unique_ptr<Chart> chart(raw);
  if (!chart || chart_playability::error(*chart)) throw std::runtime_error("unplayable");
  return chart;
}
void showMeter(const std::string &text, const char *path) {
  auto chart = parse(text, path);
  auto &meta = chart->Meta;
  auto plan = prep_metronome::buildPlan(*chart, true, false, 0);
  std::cout << path << " notes=" << meta.TotalNotes << " count="
            << practice::defaultCountInBeatsForChart(meta.GuessedBeatsPerMeasure)
            << " beat=" << plan.bpm << " lead=" << plan.leadInMicros << " scales=";
  for (auto m : chart->Measures) std::cout << m->Scale << ',';
  std::cout << '\n';
}
int main() {
  showMeter("#BPM 120\n#00002:0.75\n#00011:010101\n#00102:0.75\n#00111:010101\n"
            "#00202:0.75\n#00211:010101\n#00302:0.75\n#00311:01\n", "demo.bms");
  showMeter(R"({"version":"1.0.0","info":{"init_bpm":120,"resolution":240},
    "lines":[{"y":0},{"y":720},{"y":1440},{"y":2160}],
    "sound_channels":[{"name":"a.wav","notes":[{"x":1,"y":0},{"x":1,"y":240},
    {"x":1,"y":480},{"x":1,"y":720},{"x":1,"y":960},{"x":1,"y":1200},
    {"x":1,"y":1440},{"x":1,"y":1680},{"x":1,"y":1920},{"x":1,"y":2160}]}]})", "demo.bmson");

  const auto song = "#BPM 120\n#RANDOM 3\n#IF 1\n#LNMODE 1\n#00051:0101\n#00019:01\n#ENDIF\n"
                    "#IF 2\n#LNMODE 2\n#00051:0101\n#00012:01\n#ENDIF\n"
                    "#IF 3\n#00051:0101\n#00012:01\n#ENDIF\n#ENDRANDOM\n";
  auto first = parse(song, "demo.bms", {1});
  const auto option = play_options::makeLaneAssignOption(play_options::defaultLaneAssignNotation(first->Meta));
  for (int i : {1,2,3}) {
    auto c = parse(song, "demo.bms", {i});
    std::string error;
    bool valid = play_options::validateLaneAssignOption(c->Meta, option, &error);
    std::optional<std::string> applied;
    std::optional<long long> seed;
    bool modified = play_options::applyPlayOptionModifier(*c, option, std::nullopt, 0, applied, seed, "probe");
    std::cout << "modified=" << modified << " branch=" << i << " lanes=" << c->Meta.GetTotalLaneCount()
              << " order=" << option << " valid=" << valid << ' ' << error
              << " fixed=" << c->Meta.LnMode << " notes=" << c->Meta.TotalNotes;
    c = parse(song, "demo.bms", {i});
    applyEffectiveLongNoteModeToChart(*c, c->Meta.LnMode ? c->Meta.LnMode : 3);
    std::cout << " viewerNotes=" << c->Meta.TotalNotes;
    auto launched = parse(song, "demo.bms", {i});
    applyEffectiveLongNoteModeToChart(*launched, first->Meta.LnMode);
    std::cout << " launchNotes=" << launched->Meta.TotalNotes << '\n';
  }
  const auto independent = "#BPM 120\n#RANDOM 2\n#IF 1\n#00011:01\n#ENDIF\n#IF 2\n#00012:01\n#ENDIF\n#ENDRANDOM\n"
                           "#RANDOM 2\n#IF 1\n#00111:01\n#ENDIF\n#IF 2\n#00112:01\n#ENDIF\n#ENDRANDOM\n";
  for (std::vector<int> values : std::vector<std::vector<int>>{{1,2},{2},{2,2}}) {
    auto c = parse(independent, "demo.bms", values);
    std::cout << "in=";
    for (int v : values) std::cout << v;
    std::cout << " out=";
    for (int v : c->Meta.RandomValues) std::cout << v;
    std::cout << '\n';
  }
  const auto sides = "#BPM 120\n#RANDOM 2\n#IF 1\n#00011:01\n#00029:0001\n#ENDIF\n"
                     "#IF 2\n#00011:01\n#00019:0001\n#ENDIF\n#ENDRANDOM\n";
  for (int branch : {1, 2}) {
    for (const auto *p2 : {"MIRROR", "NORMAL"}) {
      auto c = parse(sides, "demo.bms", {branch});
      play_options::applySelectedPlayOptions(*c, "MIRROR", p2);
      std::cout << "dp=" << c->Meta.IsDP << " p2=" << p2 << " lanes=";
      for (auto *tl : c->Measures.front()->TimeLines) for (auto *note : tl->Notes)
        if (note) std::cout << note->Lane << ',';
      std::cout << '\n';
    }
  }
  const auto ln = "#BPM 120\n#00051:0101\n#00012:01\n";
  for (const bool useReplayMode : {false, true}) {
    auto c = parse(ln, "demo.bms");
    ReplayData replay;
    replay.chartMeta.LnMode = 3;
    if (!play_options::applyReplayPlayOptions(*c, replay)) return 2;
    if (useReplayMode) applyEffectiveLongNoteModeToChart(*c, replay.chartMeta.LnMode);
    std::cout << "useReplayMode=" << useReplayMode << " notes=" << c->Meta.TotalNotes << '\n';
  }
}
