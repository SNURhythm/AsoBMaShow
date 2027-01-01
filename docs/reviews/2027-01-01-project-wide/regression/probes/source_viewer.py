"""Compare source highlighting and timing estimates with only generated text charts."""
from review_probe import ROOT, original, run_probe

old = original("src/scene/ChartSourceDocument.h").removeprefix("#pragma once")
old = old.replace('"../', '"').replace("chart_source", "previous")
practice = (ROOT / "src/practice/PracticeConfiguration.cpp").read_text()
default_count = practice[practice.index("int defaultCountInBeatsForChart("):
                         practice.index("int defaultStartingGaugePercent(")]
driver = r"""
#include "PrepMetronome.h"
#include "scene/ChartSourceDocument.h"
#include <cassert>
#include <iostream>
#include <memory>
#include <sstream>
""" + old + "\n" + default_count + r"""

auto parse(const std::string &text, int branch = 2, bool legacy = false, bool json = false) {
  bms_parser::Parser parser;
  parser.SetRandomValues({branch});
  parser.SetLegacyBmsHeaders(legacy);
  bms_parser::Chart *raw = nullptr;
  std::atomic_bool cancelled{false};
  parser.Parse(std::vector<unsigned char>(text.begin(), text.end()), &raw,
               false, false, cancelled, json ? "chart.bmson" : "chart.bms");
  assert(raw);
  return std::unique_ptr<bms_parser::Chart>(raw);
}

int main() {
  const std::string branches = "#RANDOM 2\n#IF 1\n#BPM 120\n#00011:01\n#ENDIF\n"
                               "#IF 2\n#00003:78\n#00011:0102\n#ENDIF\n#ENDRANDOM\n";
  for (int branch : {1, 2}) {
    for (bool legacy : {false, true}) {
      const auto chart = parse(branches, branch, legacy);
      const auto &m = chart->Meta;
      std::cout << "branch=" << branch << " legacy=" << legacy << " notes=" << m.TotalNotes
                << " bpm=" << m.Bpm << "/" << m.MinBpm << "/" << m.MaxBpm
                << " revised=" << m.UsesRevisedBmsHeaders << std::endl;
    }
  }
  for (std::string tag : {"", "%bmson.version custom\n", "@bmson.version 1.0.0\n"}) {
    const auto source = tag + "#BPM 120\n#RANDOM 2\n#IF 1\n#00011:01\n#ENDIF\n"
                              "#IF 2\n#00011:02\n#ENDIF\n#ENDRANDOM\n";
    const auto chart = parse(source);
    const auto options = chart_source::randomOptions({source.begin(), source.end()}, chart->Meta);
    std::cout << "tag=" << !tag.empty() << " random=" << chart->Meta.RandomValues.size()
              << " options=" << options.size()
              << " before=" << previous::highlights(source, *chart, 0, 300000).size()
              << " after=" << chart_source::highlights(source, *chart, 0, 300000).size() << std::endl;
  }
  for (std::string scale : {"0.0000015", "0.000001", "0.002"}) {
    const auto source = "#BPM 120\n#STOP01 192\n#00009:01\n#00002:" + scale +
                        "\n#00011:0102\n#00112:03\n";
    const auto chart = parse(source);
    const auto start = chart->Measures.at(0)->TimeLines.at(1)->Timing;
    std::cout << "scale=" << scale << " start=" << start << " old=";
    for (auto r : previous::highlights(source, *chart, start, start + 300000))
      std::cout << source.substr(r.begin, r.end - r.begin) << ",";
    std::cout << " new=";
    for (auto r : chart_source::highlights(source, *chart, start, start + 300000))
      std::cout << source.substr(r.begin, r.end - r.begin) << ",";
    std::cout << std::endl;
  }
  for (const auto [bars, notes] : {std::pair{4,6}, std::pair{5,3}, std::pair{5,6}}) {
    std::ostringstream text;
    text << R"({"version":"1.0.0","info":{"init_bpm":120,"resolution":240},"lines":[)";
    for (int i = 0; i <= bars; ++i)
      text << (i ? "," : "") << "{\"y\":" << i * 720 << "}";
    text << R"(],"sound_channels":[{"name":"one.wav","notes":[)";
    for (int i = 0; i < bars * notes; ++i)
      text << (i ? "," : "") << "{\"x\":1,\"y\":" << i * (720 / notes) << "}";
    text << "]}]}";
    const auto chart = parse(text.str(), 1, false, true);
    const auto plan = prep_metronome::buildPlan(*chart, true, false, 0);
    const auto count = defaultCountInBeatsForChart(chart->Meta.GuessedBeatsPerMeasure);
    const auto practicePlan = prep_metronome::buildPracticeCountInPlan(*chart, 0, count, {});
    std::cout << "bars=" << bars << " notes=" << notes << " beats=" << count
              << " bpm=" << plan.bpm << " prep=" << plan.leadInMicros
              << " practice=" << practicePlan.leadInMicros << std::endl;
  }
}
"""
run_probe("prep_metronome_tests", "tests/prep_metronome_tests.cpp", driver)
