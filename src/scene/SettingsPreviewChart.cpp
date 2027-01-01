#include "SettingsPreviewChart.h"
#include "OffsetCalibration.h"
#include "../bms_parser.hpp"
#include <algorithm>
#include <stdexcept>

namespace settings_scene {
namespace {
std::unique_ptr<bms_parser::TimeLine>
makePreviewTimeline(int lanes, long long timingMicros, bool firstInMeasure = false) {
  auto timeline =
      std::make_unique<bms_parser::TimeLine>(lanes, false);
  timeline->Timing = timingMicros;
  timeline->BeatPosition = static_cast<double>(timingMicros) / 2000000.0;
  timeline->Bpm = kPreviewBpm;
  timeline->Scroll = 1.0;
  timeline->IsFirstInMeasure = firstInMeasure;
  return timeline;
}

void addPreviewNote(bms_parser::TimeLine *timeline, int lane) {
  auto note = std::make_unique<bms_parser::Note>(bms_parser::Parser::NoWav);
  timeline->SetNote(lane, note.release());
}

void addPreviewLongNote(bms_parser::TimeLine *headTimeline,
                        bms_parser::TimeLine *tailTimeline, int lane,
                        bms_parser::LongNoteType type) {
  auto head = std::make_unique<bms_parser::LongNote>(bms_parser::Parser::NoWav, type);
  auto tail = std::make_unique<bms_parser::LongNote>(bms_parser::Parser::NoWav, type);
  head->Tail = tail.get();
  tail->Head = head.get();
  headTimeline->SetNote(lane, head.release());
  tailTimeline->SetNote(lane, tail.release());
}

} // namespace

std::unique_ptr<bms_parser::Chart> makePreviewChart(int keyMode) {
  if (std::ranges::find(kPreviewKeyModes, keyMode) == kPreviewKeyModes.end())
    throw std::invalid_argument("Unsupported preview key mode");
  auto chart = std::make_unique<bms_parser::Chart>();
  chart->Meta.Title = "Settings Preview";
  chart->Meta.SubTitle = "Sample Chart";
  chart->Meta.Artist = "AsoBMaShow";
  chart->Meta.SubArtist = "AsoBMaShow Preview";
  chart->Meta.Genre = "PRACTICE";
  chart->Meta.PlayLevelText = "5";
  chart->Meta.Difficulty = 2;
  chart->Meta.Bpm = kPreviewBpm;
  chart->Meta.MinBpm = kPreviewBpm;
  chart->Meta.MaxBpm = kPreviewBpm;
  chart->Meta.KeyMode = std::abs(keyMode);
  chart->Meta.IsDP = keyMode == 10 || keyMode == 14 || keyMode == 48;
  chart->Meta.Rank = 3;
  chart->Meta.PlayLength = 0;
  chart->Meta.TotalLength = kPreviewLoopMicros;
  const auto lanes = keyMode < 0 ? chart->Meta.GetKeyLaneIndices()
                                 : chart->Meta.GetTotalLaneIndices();
  const int timelineLanes = std::max(16, *std::ranges::max_element(lanes) + 1);

  auto measure = std::make_unique<bms_parser::Measure>();
  measure->Timing = 0;
  measure->Scale = 16.0;
  measure->Pos = 0.0;

  auto appendTimeline = [&measure, timelineLanes](long long timingMicros,
                                   bool firstInMeasure = false) {
    auto timeline = makePreviewTimeline(timelineLanes, timingMicros, firstInMeasure);
    auto *timelinePtr = timeline.get();
    measure->TimeLines.push_back(timelinePtr);
    (void)timeline.release();
    return timelinePtr;
  };

  constexpr std::array longTypes{bms_parser::LongNoteType::LongNote,
                                 bms_parser::LongNoteType::ChargeNote,
                                 bms_parser::LongNoteType::HellChargeNote};
  // Two complete all-lane sequences retain the 33-second preview and its
  // 32.5-second last event, including time to inspect all three hold types.
  for (int cycle = 0; cycle < 2; ++cycle) {
    const long long start = cycle * 16'000'000LL;
    auto *normal = appendTimeline(start + 1'500'000);
    for (const int lane : lanes) addPreviewNote(normal, lane);
    for (std::size_t index = 0; index < longTypes.size(); ++index) {
      const long long headTime = start + 3'500'000 + index * 4'000'000LL;
      auto *head = appendTimeline(headTime);
      auto *tail = appendTimeline(headTime + 2'000'000);
      for (const int lane : lanes) addPreviewLongNote(head, tail, lane, longTypes[index]);
    }
    auto *mines = appendTimeline(start + 16'500'000);
    for (const int lane : lanes) {
      auto mine = std::make_unique<bms_parser::LandmineNote>(5.0F);
      mines->SetLandmineNote(lane, mine.release());
    }
  }

  // Regular bar lines make measure-line appearance visible throughout the preview.
  for (long long time = 0; time < kPreviewLoopMicros; time += 2'000'000) {
    auto *bar = appendTimeline(time, true);
    // Leave judgement and hold timings alone. The first bar after the tap
    // chord in each cycle has space for the invisible-note style sample.
    if (time % 16'000'000 == 2'000'000) {
      for (int lane : lanes) {
        bar->SetInvisibleNote(lane, new bms_parser::Note(bms_parser::Parser::NoWav));
      }
    }
  }
  std::ranges::sort(measure->TimeLines, {}, &bms_parser::TimeLine::Timing);
  const auto scratches = chart->Meta.GetScratchLaneIndices();
  for (const auto *timeline : measure->TimeLines) {
    for (const auto *note : timeline->Notes) {
      if (note == nullptr) continue;
      chart->Meta.PlayLength = std::max(chart->Meta.PlayLength, timeline->Timing);
      const auto *longNote = dynamic_cast<const bms_parser::LongNote *>(note);
      if (longNote && longNote->IsTail() &&
          longNote->Type == bms_parser::LongNoteType::LongNote) continue;
      ++chart->Meta.TotalNotes;
      const bool scratch = std::ranges::find(scratches, note->Lane) != scratches.end();
      if (longNote) {
        if (scratch) ++chart->Meta.TotalBackSpinNotes;
        else ++chart->Meta.TotalLongNotes;
      } else if (scratch) ++chart->Meta.TotalScratchNotes;
    }
    for (const auto *mine : timeline->LandmineNotes) {
      if (!mine) continue;
      ++chart->Meta.TotalLandmineNotes;
      chart->Meta.PlayLength = std::max(chart->Meta.PlayLength, timeline->Timing);
    }
  }

  chart->Measures.push_back(measure.get());
  (void)measure.release();
  return chart;
}
std::unique_ptr<bms_parser::Chart> makeCalibrationChart(int keyMode, CalibrationChartOptions options) {
  if (std::ranges::find(kPreviewKeyModes, keyMode) == kPreviewKeyModes.end())
    throw std::invalid_argument("Unsupported calibration key mode");
  options.bpm = std::clamp(options.bpm, 40, 300);
  const auto timing = calibrationTiming(options.bpm, options.beatsPerMeasure);
  const int beatsPerMeasure = options.beatsPerMeasure == 3 ? 3 : 4;
  const int notesPerBeat = calibrationNotesPerBeat(options.subdivision);
  auto chart = std::make_unique<bms_parser::Chart>();
  chart->Meta.Title = "Offset Calibration";
  chart->Meta.Artist = "AsoBMaShow";
  chart->Meta.Bpm = chart->Meta.MinBpm = chart->Meta.MaxBpm = options.bpm;
  chart->Meta.KeyMode = std::abs(keyMode);
  chart->Meta.IsDP = keyMode == 10 || keyMode == 14 || keyMode == 48;
  chart->Meta.Rank = 3;
  chart->Meta.TotalLength = timing.loopMicros;
  const auto keys = chart->Meta.GetKeyLaneIndices();
  const auto lanes = keyMode < 0 ? keys : chart->Meta.GetTotalLaneIndices();
  const auto scratches = chart->Meta.GetScratchLaneIndices();
  const int laneCount = std::max(16, *std::ranges::max_element(lanes) + 1);
  const int lane = std::ranges::find(lanes, options.lane) != lanes.end()
      ? options.lane : keys[keys.size() / 2];
  auto measure = std::make_unique<bms_parser::Measure>();
  measure->Timing = 0;
  measure->Scale = timing.loopMicros / (4.0 * timing.beatMicros);
  measure->Pos = 0.0;
  const int firstNoteTick = (2 + beatsPerMeasure) * notesPerBeat;
  const int totalTicks = firstNoteTick + kCalibrationBeats * notesPerBeat;
  for (int tick = 0; tick < totalTicks; ++tick) {
    const auto time = tick * timing.beatMicros / notesPerBeat;
    auto timeline = makePreviewTimeline(laneCount, time,
        tick >= 2 * notesPerBeat && (tick - 2 * notesPerBeat) % (beatsPerMeasure * notesPerBeat) == 0);
    timeline->Bpm = options.bpm;
    timeline->BeatPosition = tick / (4.0 * notesPerBeat);
    if (tick >= firstNoteTick) {
      const auto index = static_cast<std::size_t>(tick - firstNoteTick);
      const auto add = [&](int target) {
        addPreviewNote(timeline.get(), target);
        timeline->Notes[target]->Wav = kCalibrationKeysoundWav;
        ++chart->Meta.TotalNotes;
        if (std::ranges::find(scratches, target) != scratches.end()) ++chart->Meta.TotalScratchNotes;
      };
      switch (options.pattern) {
      case CalibrationPattern::SingleLane: add(lane); break;
      case CalibrationPattern::Stairs: add(lanes[index % lanes.size()]); break;
      case CalibrationPattern::ReverseStairs: add(lanes[lanes.size() - 1 - index % lanes.size()]); break;
      case CalibrationPattern::Denim:
        for (std::size_t i = index % 2; i < keys.size(); i += 2) add(keys[i]);
        break;
      }
      chart->Meta.PlayLength = time;
    }
    measure->TimeLines.push_back(timeline.get());
    timeline.release();
  }
  chart->Measures.push_back(measure.get());
  measure.release();
  return chart;
}
} // namespace settings_scene
