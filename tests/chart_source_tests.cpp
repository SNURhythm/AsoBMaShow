#include "scene/ChartSourceDocument.h"
#include "scene/ChartViewerNotes.h"
#include <atomic>
#include <cassert>
#include <memory>

void testVisibleMines() {
  for (const bool bmson : {false, true}) {
    const std::string source = bmson
        ? R"({"version":"1.0.0","info":{"init_bpm":120},
              "sound_channels":[{"name":"a.wav","notes":[{"x":1,"y":0}]}],
              "mine_channels":[{"name":"b.wav","notes":[{"x":1,"y":0,"damage":5},
                                                         {"x":2,"y":480,"damage":10}]}]})"
        : "#BPM 120\n#00011:01\n#000D2:000A\n";
    bms_parser::Parser parser;
    bms_parser::Chart *raw = nullptr;
    std::atomic_bool cancelled = false;
    parser.Parse(std::vector<unsigned char>(source.begin(), source.end()), &raw,
                 false, false, cancelled, bmson ? "demo.bmson" : "demo.bms");
    std::unique_ptr<bms_parser::Chart> chart(raw);
    assert(chart && chart->Meta.TotalNotes == 1 && chart->Meta.TotalLandmineNotes == 1);
    int mines = 0;
    for (const auto *measure : chart->Measures) {
      for (auto *timeline : measure->TimeLines) {
        for (int lane : chart->Meta.GetTotalLaneIndices()) {
          const auto *note = chart_viewer_notes::visibleLaneNote(*timeline, lane);
          if (const auto *mine = dynamic_cast<const bms_parser::LandmineNote *>(note)) {
            ++mines;
            assert(lane == 1 && timeline->Timing == 1'000'000 && mine->Damage == 10);
            if (bmson) {
              timeline->Notes[lane] = timeline->LandmineNotes[lane];
              assert(chart_viewer_notes::visibleLaneNote(*timeline, lane) == mine);
              timeline->Notes[lane] = nullptr;
            }
          }
        }
      }
    }
    assert(mines == 1);
  }
}

void testViewerTimelineBoundaries() {
  using namespace chart_viewer_timing;
  bms_parser::TimeLine first(8, false), second(8, false), third(8, false), last(8, false);
  const std::vector<const bms_parser::TimeLine *> timelines{&first, &second, &third, &last};
  first.Timing = 100;
  first.ParsedStopDuration = 100;
  first.BeatPosition = 0.25;
  second.Timing = third.Timing = 300;
  second.BeatPosition = 0.5;
  third.BeatPosition = 0.75;
  last.Timing = 500;
  last.BeatPosition = 1;
  const auto beat = [&](long long time) { return timeToBeatPosition(timelines, 900, 2, time); };
  const auto time = [&](double position) { return beatToTimeMicros(timelines, 900, 2, position); };
  assert(beat(-1) == 0 && beat(50) == 0.125);
  assert(beat(100) == 0.25 && beat(150) == 0.25 && beat(200) == 0.25);
  assert(beat(250) == 0.375 && beat(300) == 0.5 && beat(400) == 0.875);
  assert(beat(500) == 1 && beat(700) == 1.5 && beat(901) == 2);
  assert(time(0.25) == 100 && time(0.375) == 250);
  assert(time(0.5) == 300 && time(0.75) == 300 && time(1.5) == 700);
  MarkerIndex index;
  index.reset(timelines, 900);
  assert((index.times == std::vector<long long>{100, 300, 300, 500}) && index.endMicros == 900);
  index.reset(Timelines(timelines).first(2), 400);
  assert((index.times == std::vector<long long>{100, 300}) && index.endMicros == 400);
  index.reset({}, 0);
  assert(index.times.empty() && !index.endMicros);
}

void testRestAtMarkerBoundary() {
  for (const std::string last : {"00", "02"}) {
    const std::string source = "#BPM 140\n#00011:01\n#00111:010000" + last +
        "\n#00112:00000000\n#00211:01\n";
    bms_parser::Parser parser;
    bms_parser::Chart *raw = nullptr;
    std::atomic_bool cancelled = false;
    parser.Parse(std::vector<unsigned char>(source.begin(), source.end()),
                 &raw, false, false, cancelled);
    std::unique_ptr<bms_parser::Chart> chart(raw);
    assert(chart);
    const auto ranges = chart_source::highlights(source, *chart, 3'000'000, 3'200'000);
    assert(ranges.size() == 2);
    assert(source.substr(ranges[0].begin, ranges[0].end - ranges[0].begin) == last);
    assert(source.substr(ranges[1].begin, ranges[1].end - ranges[1].begin) == "00");
    assert(chart_source::highlights(source, *chart, 2'999'999, 3'000'000).empty());
  }
}

void testBmsonSourceUsesParsedFormat() {
  for (const std::string title : {"한글", "風"}) {
    for (const bool bom : {false, true}) {
      for (const bool compact : {false, true}) {
        const std::string document = std::string("{") + (compact ? "" : "\n") +
            R"("version":"1.0.0","info":{"title":")" + title +
            R"(","init_bpm":120},"sound_channels":[{"name":"a.wav","notes":[{"x":1,"y":0}]}]})";
        const auto source = (bom ? "\xef\xbb\xbf" : "") + document;
        const std::vector<unsigned char> bytes(source.begin(), source.end());
        std::atomic_bool cancelled = false;
        bms_parser::Parser parser;
        bms_parser::Chart *raw = nullptr;
        parser.Parse(bytes, &raw, false, false, cancelled, "title.bmson");
        std::unique_ptr<bms_parser::Chart> chart(raw);
        assert(chart && chart_source::isBmson(chart->Meta) && chart->Meta.Title == title);
        assert(chart_source::randomOptions(bytes, chart->Meta).empty());
        const auto text = chart_source::decode(bytes, chart_source::isBmson(chart->Meta));
        assert(text == document && chart_source::highlights(text, *chart, 0, 2'000'000).empty());
      }
    }
  }
}

void testRandomChoicePositionsAndEncodings() {
  const std::string nested = "#BPM 120\n#RANDOM 2\n#IF 1\n#RANDOM 2\n#IF 1\n"
      "#00011:01\n#ENDIF\n#ENDRANDOM\n#ENDIF\n#ENDRANDOM\n#RANDOM 3\n"
      "#IF 1\n#00012:02\n#ENDIF\n#IF 3\n#00013:03\n#ENDIF\n#ENDRANDOM\n";
  bms_parser::Parser parser;
  parser.SetRandomValues({2, 1, 3});
  bms_parser::Chart *raw = nullptr;
  std::atomic_bool cancelled = false;
  const std::vector<unsigned char> bytes(nested.begin(), nested.end());
  parser.Parse(bytes, &raw, false, false, cancelled);
  std::unique_ptr<bms_parser::Chart> chart(raw);
  assert(chart && chart->Meta.RandomValues == (std::vector{2, 1, 3}));
  const auto options = chart_source::randomOptions(bytes, chart->Meta);
  assert(options.size() == 2 && options[1].index == 2 && options[1].sourceLine == 11 &&
         options[1].selectedValue == 3 && options[1].maxValue == 3);

  for (const std::string newline : {"\n", "\r", "\r\n"}) {
    for (const bool utf16 : {false, true}) {
      std::string source = newline;
      for (const auto *line : {"#BPM 120", "#RANDOM 2", "#IF 1", "#00011:01",
                               "#ENDIF", "#IF 2", "#00012:02", "#ENDIF", "#ENDRANDOM"})
        source += line + newline;
      std::vector<unsigned char> encoded;
      if (utf16) encoded = {0xff, 0xfe};
      for (const char c : source) {
        encoded.push_back(c);
        if (utf16) encoded.push_back(0);
      }
      const auto original = encoded;
      raw = nullptr;
      parser.Parse(encoded, &raw, false, false, cancelled);
      chart.reset(raw);
      assert(chart && chart->Meta.RandomValues == std::vector{2});
      const auto menu = chart_source::randomOptions(encoded, chart->Meta);
      assert(menu.size() == 1 && menu.front().sourceLine == 3 &&
             menu.front().selectedValue == 2 && encoded == original);
      const auto text = chart_source::decode(encoded);
      const auto ranges = chart_source::highlights(text, *chart, 0, 1);
      assert(ranges.size() == 1 && text.substr(ranges[0].begin, 2) == "02");
    }
  }
  const std::string bom = "\xef\xbb\xbf#RANDOM 2\n#BPM 120\n#IF 1\n#00011:01\n"
                          "#ENDIF\n#IF 2\n#00012:02\n#ENDIF\n#ENDRANDOM\n";
  const std::vector<unsigned char> bomBytes(bom.begin(), bom.end());
  raw = nullptr;
  parser.Parse(bomBytes, &raw, false, false, cancelled);
  chart.reset(raw);
  assert(chart && chart->Meta.RandomValues == std::vector{2});
  const auto bomMenu = chart_source::randomOptions(bomBytes, chart->Meta);
  const auto bomRanges = chart_source::highlights(chart_source::decode(bomBytes), *chart, 0, 1);
  assert(bomMenu.size() == 1 && bomMenu[0].sourceLine == 1 && bomMenu[0].selectedValue == 2);
  assert(bomRanges.size() == 1 && bom.substr(bomRanges[0].begin, 2) == "02");
  const std::string digits = "#CHARSET UTF-8\n#BPM 120\n#RANDOM ２\n#IF １\n"
      "#00011:01\n#ENDIF\n#IF 2\n#00012:02\n#ENDIF\n#ENDRANDOM\n";
  const std::vector<unsigned char> unicode(digits.begin(), digits.end());
  raw = nullptr;
  parser.Parse(unicode, &raw, false, false, cancelled);
  chart.reset(raw);
  assert(chart && chart->Meta.RandomValues == std::vector{2});
  const auto menu = chart_source::randomOptions(unicode, chart->Meta);
  const auto ranges = chart_source::highlights(digits, *chart, 0, 1);
  assert(menu.size() == 1 && menu[0].selectedValue == 2 && menu[0].maxValue == 2);
  assert(ranges.size() == 1 && digits.substr(ranges[0].begin, 2) == "02");
}

int main() {
  testVisibleMines();
  testViewerTimelineBoundaries();
  testRestAtMarkerBoundary();
  testRandomChoicePositionsAndEncodings();
  testBmsonSourceUsesParsedFormat();
  const std::string source =
      "#CHARSET UTF-8\r\n#TITLE 한글\r\n#BPM 120\r\n#STOP01 48\r\n"
      "#00011:01020304\r\n#00009:00010000\r\n"
      "#00102:0.5\r\n#00111:0506\r\n"
      "#RANDOM 2\r\n#IF 1\r\n#00112:0708\r\n#ENDIF\r\n"
      "#IF 2\r\n#00112:090A\r\n#ENDIF\r\n#ENDRANDOM\r\n";
  const std::vector<unsigned char> bytes(source.begin(), source.end());
  bms_parser::Parser parser;
  parser.SetRandomValues({2});
  bms_parser::Chart *raw = nullptr;
  std::atomic_bool cancelled = false;
  parser.Parse(bytes, &raw, false, false, cancelled);
  std::unique_ptr<bms_parser::Chart> chart(raw);
  assert(chart && chart->Measures.size() >= 2);
  const auto document = chart_source::decode(bytes);
  assert(document.find('\r') == std::string::npos);
  assert(document.find("한글") != std::string::npos);
  const auto selected = [&](long long start, long long end) {
    std::vector<std::string> values;
    for (const auto &range : chart_source::highlights(document, *chart, start, end))
      values.push_back(document.substr(range.begin, range.end - range.begin));
    return values;
  };
  // STOP at 0.5 s delays the following cell to 1.5 s; end is exclusive.
  assert((selected(1500000, 2000000) == std::vector<std::string>{"03", "00"}));
  assert((selected(600000, 900000).empty()));
  // A half-length measure and the selected random branch share the loaded timing.
  assert((selected(2500000, 3000000) == std::vector<std::string>{"0.5", "05", "09"}));
  assert((selected(3000000, 3500000) == std::vector<std::string>{"06", "0A"}));
  assert(selected(3000000, 3000000).empty());
  assert(selected(9000000, 10000000).empty());
  assert(chart_source::decode({}).empty());

  const std::string bpmSource = "#BPM 120\n#00003:00F0\n#00011:01020304\n#00006:0102\n";
  const std::vector<unsigned char> bpmBytes(bpmSource.begin(), bpmSource.end());
  raw = nullptr;
  parser.Parse(bpmBytes, &raw, false, false, cancelled);
  std::unique_ptr<bms_parser::Chart> bpmChart(raw);
  auto ranges = chart_source::highlights(bpmSource, *bpmChart, 1250000, 1500000);
  assert(ranges.size() == 1 && bpmSource.substr(ranges[0].begin, ranges[0].end - ranges[0].begin) == "04");
  ranges = chart_source::highlights(bpmSource, *bpmChart, 0, 1);
  assert(ranges.size() == 3 && bpmSource.substr(ranges.back().begin, ranges.back().end - ranges.back().begin) == "0102");

  // The loader evaluates the innermost IF even within a skipped outer IF,
  // consumes nested RANDOMs, and ignores ELSE directives.
  const std::string nested = "#BPM 120\n#RANDOM 2\n#IF 1\n#RANDOM 2\n#IF 2\n"
      "#00011:01\n#ELSE\n#00012:02\n#ENDIF\n#ENDRANDOM\n#00013:03\n#ENDIF\n";
  parser.SetRandomValues({2, 2});
  raw = nullptr;
  parser.Parse(std::vector<unsigned char>(nested.begin(), nested.end()), &raw, false, false, cancelled);
  std::unique_ptr<bms_parser::Chart> nestedChart(raw);
  ranges = chart_source::highlights(nested, *nestedChart, 0, 1000000);
  assert(ranges.size() == 2);
  assert(nested.substr(ranges[0].begin, ranges[0].end - ranges[0].begin) == "01");
  assert(nested.substr(ranges[1].begin, ranges[1].end - ranges[1].begin) == "02");

  // Random directive arguments use the same ASCII/control trimming as the loader.
  parser.SetRandomValues({2});
  for (const auto &[randomArgument, ifArgument] :
       std::vector<std::pair<std::string, std::string>>{
           {" 2", "2"}, {"2\t ", "2"}, {"2", " \t+2\t "},
           {"\t+2\x1f", "\x1f" "2\t"}}) {
    const std::string spaced = "#BPM 120\n#RANDOM " + randomArgument +
        "\n#IF 1\n#00011:01\n#ENDIF\n#IF " + ifArgument +
        "\n#00011:02\n#ENDIF\n#ENDRANDOM\n";
    raw = nullptr;
    parser.Parse(std::vector<unsigned char>(spaced.begin(), spaced.end()), &raw, false, false, cancelled);
    std::unique_ptr<bms_parser::Chart> spacedChart(raw);
    assert(spacedChart && spacedChart->Meta.RandomValues == std::vector<int>{2});
    ranges = chart_source::highlights(spaced, *spacedChart, 0, 1000000);
    assert(ranges.size() == 1);
    assert(spaced.substr(ranges[0].begin, ranges[0].end - ranges[0].begin) == "02");
  }
  const std::string emptyArguments = "#BPM 120\n#RANDOM \t \n#IF \t \n#00011:01\n#ENDIF\n";
  raw = nullptr;
  parser.Parse(std::vector<unsigned char>(emptyArguments.begin(), emptyArguments.end()), &raw, false, false, cancelled);
  std::unique_ptr<bms_parser::Chart> emptyArgumentsChart(raw);
  assert(emptyArgumentsChart && emptyArgumentsChart->Meta.RandomValues.empty());
  ranges = chart_source::highlights(emptyArguments, *emptyArgumentsChart, 0, 1000000);
  assert(ranges.size() == 1);

  // UTF-16 follows the chart loader's BOM detection and CR-only lines work too.
  const std::u16string utf16 = u"#TITLE 日本語\r#BPM 120\r#00011:01\r";
  std::vector<unsigned char> utf16Bytes{0xff, 0xfe};
  for (const auto unit : utf16) {
    utf16Bytes.push_back(unit & 0xff);
    utf16Bytes.push_back(unit >> 8);
  }
  const auto utf16Text = chart_source::decode(utf16Bytes);
  assert(utf16Text.find("日本語") != std::string::npos);
  assert(utf16Text.find('\r') == std::string::npos);
  raw = nullptr;
  parser.Parse(utf16Bytes, &raw, false, false, cancelled);
  std::unique_ptr<bms_parser::Chart> utf16Chart(raw);
  ranges = chart_source::highlights(utf16Text, *utf16Chart, 0, 1000000);
  assert(ranges.size() == 1 && utf16Text.substr(ranges[0].begin, ranges[0].end - ranges[0].begin) == "01");
}
