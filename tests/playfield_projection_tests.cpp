#include "scene/play/PlayfieldProjection.h"
#include "scene/play/GamePlayTiming.h"
#include "bms_parser.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <atomic>
#include <memory>

namespace {

bool closeTo(double actual, double expected) {
  return std::abs(actual - expected) < 0.00001;
}

bool containsNote(const std::vector<ProjectedPlayfieldNote> &notes,
                  ChartVisualId id) {
  return std::ranges::any_of(
      notes, [id](const auto &note) { return note.noteId == id; });
}

bool testPassedNormalNotesDoNotRemainInTheSkinProjection() {
  // Pinned LaneRenderer only draws a normal note at or above the judgement
  // line.  Its optional PlayerConfig.showpastnote is off by default, so an
  // unhandled past normal must not be retained merely because it remains
  // inside an explicitly wider projection window. Mines remain future-only
  // and keep their dedicated SkinNote kind.
  PlayfieldChartVisualModel model;
  model.laneOrder = {0};
  model.timelines = {
      {.id = 1,
       .timeMicros = 0,
       .scrollPosition = 0.0,
       .retainedForProjection = true,
       .authoredOrdinal = 0,
       .retainedOrdinal = 0},
      {.id = 2,
       .timeMicros = 100,
       .scrollPosition = 1.0,
       .retainedForProjection = true,
       .authoredOrdinal = 1,
       .retainedOrdinal = 1},
  };
  model.notes = {
      {.id = 10, .timelineId = 1, .lane = 0, .authoredOrdinal = 0},
      {.id = 11,
       .timelineId = 2,
       .lane = 0,
       .kind = ChartVisualNoteKind::Mine,
       .source = ChartVisualNoteSource::Mine,
       .authoredOrdinal = 1},
  };
  PlayfieldVisualState state;
  state.clock = {.serial = 1, .visualTimeMicros = 50};

  PlayfieldProjection projection;
  const auto result = projection.project(
      model, state,
      {.visibleScrollBefore = 1.0, .visibleScrollAfter = 1.0});
  const auto skin = adaptPlayfieldProjectionForSkin(result);
  return !containsNote(result.notes, 10) && containsNote(result.notes, 11) &&
         skin.notes.size() == 1 &&
         skin.notes.front().kind == skin::SkinProjectedNoteKind::Mine;
}

bool testNoteDisplayTimeIsScopedToProjection() {
  // PlayerConfig.judgetiming is a LaneRenderer-only offset. Projection must
  // accept it without changing the frame clock observed by skins and events.
  PlayfieldChartVisualModel model;
  model.laneOrder = {0};
  model.timelines = {
      {.id = 1,
       .timeMicros = 0,
       .scrollPosition = 0.0,
       .retainedForProjection = true,
       .authoredOrdinal = 0,
       .retainedOrdinal = 0},
      {.id = 2,
       .timeMicros = 100,
       .scrollPosition = 1.0,
       .retainedForProjection = true,
       .authoredOrdinal = 1,
       .retainedOrdinal = 1},
  };
  model.notes = {
      {.id = 10, .timelineId = 1, .lane = 0, .authoredOrdinal = 0},
  };
  PlayfieldVisualState state;
  state.clock = {.serial = 1, .visualTimeMicros = 50};

  PlayfieldProjection projection;
  const auto result = projection.project(
      model, state,
      {.noteDisplayTimeMicros = 0,
       .visibleScrollBefore = 1.0,
       .visibleScrollAfter = 1.0});
  return state.clock.visualTimeMicros == 50 && containsNote(result.notes, 10);
}

bool testShowPastNotesKeepsOnlyAnUnprocessedPastNormalNote() {
  // Pinned LaneRenderer's optional showpastnote path is deliberately narrow:
  // it retains an already-past NormalNote only while its source state is 0.
  // A resolved note must stay absent, and mines never participate.
  PlayfieldChartVisualModel model;
  model.laneOrder = {0};
  model.timelines = {
      {.id = 1,
       .timeMicros = 0,
       .scrollPosition = 0.0,
       .retainedForProjection = true,
       .authoredOrdinal = 0,
       .retainedOrdinal = 0},
      {.id = 2,
       .timeMicros = 10,
       .scrollPosition = 0.1,
       .retainedForProjection = true,
       .authoredOrdinal = 1,
       .retainedOrdinal = 1},
      {.id = 3,
       .timeMicros = 20,
       .scrollPosition = 0.2,
       .retainedForProjection = true,
       .authoredOrdinal = 2,
       .retainedOrdinal = 2},
  };
  model.notes = {
      {.id = 10, .timelineId = 1, .lane = 0, .authoredOrdinal = 0},
      {.id = 11, .timelineId = 2, .lane = 0, .authoredOrdinal = 1},
      {.id = 12,
       .timelineId = 3,
       .lane = 0,
       .kind = ChartVisualNoteKind::Mine,
       .source = ChartVisualNoteSource::Mine,
       .authoredOrdinal = 2},
  };
  PlayfieldVisualState state;
  state.clock = {.serial = 1, .visualTimeMicros = 30};
  state.notes = {
      {.id = 10},
      {.id = 11, .judged = true},
      {.id = 12},
  };

  PlayfieldProjection projection;
  const auto result = projection.project(
      model, state,
      {.visibleScrollBefore = 1.0,
       .visibleScrollAfter = 1.0,
       .showPastNormalNotes = true});
  return containsNote(result.notes, 10) && !containsNote(result.notes, 11) &&
         !containsNote(result.notes, 12);
}

bool testSelectedSkinScrollAtJudgementLine() {
  PlayfieldChartVisualModel model;
  model.laneOrder = {0, 1, 2, 3};
  model.timelines = {
      {.id = 1, .timeMicros = 0, .beat = 0, .scrollPosition = 0, .bpm = 120,
       .retainedForProjection = true, .authoredOrdinal = 0, .retainedOrdinal = 0},
      {.id = 2, .timeMicros = 500'000, .beat = 0.25, .scrollPosition = 0.25, .bpm = 120,
       .retainedForProjection = true, .authoredOrdinal = 1, .retainedOrdinal = 1}};
  model.notes = {
      {.id = 10, .timelineId = 1, .lane = 0},
      {.id = 11, .timelineId = 1, .lane = 1},
      {.id = 12, .timelineId = 1, .lane = 2, .kind = ChartVisualNoteKind::Mine},
      {.id = 13, .timelineId = 1, .lane = 3, .kind = ChartVisualNoteKind::Invisible},
      {.id = 14, .timelineId = 2, .lane = 0}};
  PlayfieldVisualState state;
  state.notes = {{.id = 10}, {.id = 11, .judged = true}, {.id = 12}, {.id = 13}, {.id = 14}};
  PlayfieldProjection projection;
  PlayfieldProjectionRequest request{
      .includeInvisibleNotes = true, .latePoorTimingMicros = 200'000, .buildBuiltInPlan = false,
      .builtInTraversal = BuiltInRendererTraversal{
          .judgeY = 0, .upperBound = 100, .rxhs = 200, .hispeed = 2}};
  state.clock.visualTimeMicros = -500'000;
  const auto lead = projection.project(model, state, request);
  if (lead.timelines.size() != 2 || !closeTo(lead.timelines[0].scrollDelta, 0.25) ||
      !closeTo(lead.timelines[1].scrollDelta, 0.5)) return false;
  state.clock.visualTimeMicros = 50'000;
  if (containsNote(projection.project(model, state, request).notes, 10)) return false;
  request.showPastNormalNotes = true;
  const auto past = projection.project(model, state, request);
  if (past.notes.size() != 2 || past.notes.front().noteId != 10 ||
      !closeTo(past.notes.front().scrollDelta, -0.025) || !containsNote(past.notes, 14)) return false;
  request.pmsPoorDestination = PmsPoorDestinationGeometry{10, 100, -50};
  for (const auto time : {-1, 0, 1, 499'999, 500'000, 500'001}) {
    state.clock.visualTimeMicros = time;
    const auto frame = projection.project(model, state, request);
    const auto id = time < 2 ? 10U : 14U;
    const auto hitTime = id == 10 ? 0 : 500'000;
    const auto match = std::ranges::find(frame.notes, id, &ProjectedPlayfieldNote::noteId);
    if (std::ranges::count(frame.notes, id, &ProjectedPlayfieldNote::noteId) != 1 ||
        match->pmsPoorYDisplacement.has_value() != (time > hitTime) ||
        containsNote(frame.notes, 11)) return false;
  }
  return true;
}

bool testPmsDst2ProjectsSourceLatePoorDescent() {
  // Removing the dedicated PMS path, treating its late-BAD hold as moving
  // time, or reusing a processed-note visual must all make this fail.
  // LaneRenderer holds a note for the BAD late window, then drops it at
  // no-speed velocity across the Lift-shortened 75px lane:
  // 500,000us * 120 BPM / 240,000,000 * 75px = 18.75px.
  PlayfieldChartVisualModel model;
  model.laneOrder = {0};
  model.timelines = {
      {.id = 1,
       .timeMicros = 0,
       .scrollPosition = 0.0,
       .bpm = 120.0,
       .retainedForProjection = true,
       .authoredOrdinal = 0,
       .retainedOrdinal = 0},
      {.id = 2,
       .timeMicros = 1'000'000,
       .scrollPosition = 4.0,
       .bpm = 120.0,
       .retainedForProjection = true,
       .authoredOrdinal = 1,
       .retainedOrdinal = 1},
  };
  model.notes = {
      {.id = 10, .timelineId = 1, .lane = 0, .authoredOrdinal = 0},
      {.id = 11, .timelineId = 1, .lane = 0, .authoredOrdinal = 1},
      {.id = 12, .timelineId = 1, .lane = 0, .authoredOrdinal = 2},
  };
  PlayfieldVisualState state;
  state.clock = {.serial = 1, .visualTimeMicros = 1'000'000};
  state.authority.liftEnabled = true;
  state.authority.liftRatio = 0.25F;
  state.notes = {
      {.id = 10},
      {.id = 11, .judged = true},
      {.id = 12, .judged = true, .dead = true},
  };

  PlayfieldProjection projection;
  const auto result = projection.project(
      model, state,
      {.latePoorTimingMicros = 500'000,
       .pmsPoorDestination = PmsPoorDestinationGeometry{
           .laneOriginY = 10.0,
           .laneHeight = 100.0,
           .secondaryDestinationY = -20.0},
       .buildBuiltInPlan = false});
  const auto skin = adaptPlayfieldProjectionForSkin(result);
  const auto descent = [](const auto &notes, std::uint32_t id) {
    const auto found = std::ranges::find(notes, id,
                                         &skin::SkinProjectedNoteView::visualId);
    return found == notes.end() ? std::optional<double>{}
                                : found->pmsPoorYDisplacement;
  };
  return skin.notes.size() == 2 && descent(skin.notes, 10).has_value() &&
         closeTo(*descent(skin.notes, 10), -18.75) &&
         !descent(skin.notes, 11).has_value() &&
         descent(skin.notes, 12).has_value() &&
         closeTo(*descent(skin.notes, 12), -18.75);
}

bool testPmsDst2DescentTraversesBeforeRetainedCursor() {
  // LaneRenderer uses `pos` only to find its current timeline. Its dst2
  // descent then walks all the way back to timeline zero, so a previous frame
  // having advanced `pos` must not hide an older missed POOR.
  PlayfieldChartVisualModel model;
  model.laneOrder = {0};
  model.timelines = {
      {.id = 1,
       .timeMicros = 0,
       .scrollPosition = 0.0,
       .bpm = 120.0,
       .retainedForProjection = true,
       .authoredOrdinal = 0,
       .retainedOrdinal = 0},
      {.id = 2,
       .timeMicros = 100'000,
       .scrollPosition = 1.0,
       .bpm = 120.0,
       .retainedForProjection = true,
       .authoredOrdinal = 1,
       .retainedOrdinal = 1},
      {.id = 3,
       .timeMicros = 2'000'000,
       .scrollPosition = 2.0,
       .bpm = 120.0,
       .retainedForProjection = true,
       .authoredOrdinal = 2,
       .retainedOrdinal = 2},
  };
  model.notes = {{.id = 10, .timelineId = 1, .lane = 0}};
  const auto request = PlayfieldProjectionRequest{
      .pmsPoorDestination = PmsPoorDestinationGeometry{
          .laneOriginY = 0.0,
          .laneHeight = 100.0,
          .secondaryDestinationY = -100.0},
      .buildBuiltInPlan = false};

  PlayfieldVisualState state;
  PlayfieldProjection projection;
  state.clock = {.serial = 1, .visualTimeMicros = 1'000'000};
  [[maybe_unused]] const auto first = projection.project(model, state, request);
  state.clock = {.serial = 2, .visualTimeMicros = 1'500'000};
  const auto result = projection.project(model, state, request);
  const auto note = std::ranges::find(result.notes, ChartVisualId{10},
                                      &ProjectedPlayfieldNote::noteId);
  return note != result.notes.end() && note->pmsPoorYDisplacement.has_value() &&
         closeTo(*note->pmsPoorYDisplacement, -75.0);
}

// Use the same small visible prefix with differently sized untouched suffixes.
// Every row is retained by the ordinary traversal, as in production charts.
PlayfieldChartVisualModel pmsCursorFixture(std::size_t count) {
  PlayfieldChartVisualModel model;
  model.laneOrder = {0};
  for (std::size_t index = 0; index < count; ++index) {
    const auto id = static_cast<ChartVisualId>(index + 1U);
    model.timelines.push_back(
        {.id = id,
         .timeMicros = static_cast<long long>(index) * 100'000,
         .beat = static_cast<double>(index),
         .scrollPosition = static_cast<double>(index),
         .bpm = 120.0,
         .retainedForProjection = true,
         .authoredOrdinal = static_cast<std::uint32_t>(index),
         .retainedOrdinal = static_cast<std::uint32_t>(index)});
    model.notes.push_back(
        {.id = id, .timelineId = id, .lane = 0,
         .authoredOrdinal = static_cast<std::uint32_t>(index)});
  }
  return model;
}

PlayfieldProjectionRequest pmsCursorRequest() {
  return {.pmsPoorDestination = PmsPoorDestinationGeometry{
              .laneOriginY = 0.0,
              .laneHeight = 100.0,
              .secondaryDestinationY = -100.0},
          .buildBuiltInPlan = false,
          .builtInTraversal = BuiltInRendererTraversal{
              .lowerBound = -1.0F, .judgeY = 0.0F, .upperBound = 1.0F,
              .rxhs = 1.0F, .hispeed = 1.0F}};
}

bool testPmsDst2CursorWorkStopsAtFutureAndRetainedRows() {
  for (const std::size_t count : {32U, 4'096U}) {
    auto model = pmsCursorFixture(count);
    PlayfieldVisualState state;
    auto request = pmsCursorRequest();
    PlayfieldProjection projection;
    for (int frame = 0; frame < 3; ++frame) {
      state.clock.visualTimeMicros = -1;
      (void)projection.project(model, state, request);
      const auto future = projection.lastWorkStatsForTesting();
      if (future.pmsPoorCursorRowsExamined != 1U ||
          future.pmsPoorCursor != 0U || future.noteDescriptorsExamined > 6U) {
        std::cerr << "future PMS cursor: rows=" << future.pmsPoorCursorRowsExamined
                  << " cursor=" << future.pmsPoorCursor
                  << " notes=" << future.noteDescriptorsExamined << '\n';
        return false;
      }
    }
    request.showPastNormalNotes = true;
    for (int frame = 0; frame < 3; ++frame) {
      state.clock.visualTimeMicros = 250'000;
      (void)projection.project(model, state, request);
      const auto retained = projection.lastWorkStatsForTesting();
      // Row zero is skipped despite its unresolved note. Row one retains the
      // cursor; neither the remaining past row nor the future suffix is read.
      if (retained.pmsPoorCursorRowsExamined != 2U ||
          retained.pmsPoorCursor != 0U) {
        return false;
      }
    }
    // A resolved long head still retains on its future tail. This must also
    // stop before a large suffix when showpastnote is disabled.
    model.notes[1].kind = ChartVisualNoteKind::LongHead;
    model.notes[1].pairId = static_cast<ChartVisualId>(count);
    model.notes.back().kind = ChartVisualNoteKind::LongTail;
    model.notes.back().pairId = 2;
    state.notes = {{.id = 2, .judged = true, .dead = true}};
    request.showPastNormalNotes = false;
    projection.reset();
    for (int frame = 0; frame < 3; ++frame) {
      (void)projection.project(model, state, request);
      const auto retained = projection.lastWorkStatsForTesting();
      if (retained.pmsPoorCursorRowsExamined != 2U ||
          retained.pmsPoorCursor != 0U) return false;
    }
  }
  return true;
}

bool testPmsDst2CursorBoundariesReleaseRewindAndReset() {
  auto model = pmsCursorFixture(8);
  model.timelines[2].timeMicros = 100'000; // Equal-time authored rows.
  model.notes[2].kind = ChartVisualNoteKind::LongHead;
  model.notes[2].pairId = 4;
  model.notes[3].kind = ChartVisualNoteKind::LongTail;
  model.notes[3].pairId = 3;
  PlayfieldVisualState state;
  state.notes = {{.id = 2}, {.id = 4, .judged = true}};
  auto request = pmsCursorRequest();
  request.showPastNormalNotes = true;
  PlayfieldProjection projection;
  const auto check = [&](long long time, std::size_t cursor, std::size_t rows) {
    state.clock.visualTimeMicros = time;
    (void)projection.project(model, state, request);
    const auto work = projection.lastWorkStatsForTesting();
    if (work.pmsPoorCursor != cursor ||
        work.pmsPoorCursorRowsExamined != rows) {
      std::cerr << "PMS cursor at " << time << ": cursor=" << work.pmsPoorCursor
                << " (expected " << cursor << "), rows="
                << work.pmsPoorCursorRowsExamined << " (expected " << rows
                << ")\n";
      return false;
    }
    return true;
  };
  // Equality is future. Once past, the first unresolved row is a barrier.
  if (!check(100'000, 0, 2) || !check(100'001, 0, 2)) return false;
  state.notes[0].judged = true;
  // The normal releases but the equal-time long head retains until strictly
  // after its tail, irrespective of the tail's judged state.
  if (!check(100'001, 1, 3) || !check(300'000, 1, 2) ||
      !check(300'001, 3, 4)) return false;
  // Rewind alone preserves the prior-row cursor, as the source did. Reset
  // (or replacement of the chart) starts traversal again at row zero.
  if (!check(50'000, 3, 1)) return false;
  projection.reset();
  if (!check(50'000, 0, 2)) return false;
  request.showPastNormalNotes = false;
  if (!check(650'000, 6, 8) || !check(650'000, 6, 2) ||
      !check(800'000, 7, 2) || !check(800'000, 7, 1)) return false;
  const auto replacement = pmsCursorFixture(8);
  state.clock.visualTimeMicros = 50'000;
  (void)projection.project(replacement, state, request);
  return projection.lastWorkStatsForTesting().pmsPoorCursor == 0U &&
         projection.lastWorkStatsForTesting().pmsPoorCursorRowsExamined == 2U;
}

bool testPmsDescentSkipsBackgroundRowsAcrossTempoAndStop() {
  for (const int step : {100'000, 500}) {
    PlayfieldChartVisualModel model;
    model.laneOrder = {0};
    for (int time = 0; time <= 1'000'000; time += step) {
      if (time > 400'000 && time < 500'000) continue;
      const auto ordinal = static_cast<std::uint32_t>(model.timelines.size());
      model.timelines.push_back({.id = ordinal + 1, .timeMicros = time,
          .bpm = time < 400'000 ? 120.0 : 240.0,
          .stopMicros = time == 400'000 ? 100'000 : 0,
          .bgaOnly = time != 0, .retainedForProjection = time == 0,
          .authoredOrdinal = ordinal, .retainedOrdinal = 0});
    }
    model.notes = {{.id = 1, .timelineId = 1, .lane = 0}};
    auto request = pmsCursorRequest();
    request.latePoorTimingMicros = 200'000;
    PlayfieldProjection projection;
    PlayfieldVisualState state;
    state.clock.visualTimeMicros = 1'000'000;
    (void)projection.project(model, state, request);
    const auto result = projection.project(model, state, request);
    // 0.2 s at 120 BPM, then 0.5 s at 240 BPM, excluding the 0.1 s STOP.
    if (result.notes.size() != 1 || !result.notes.front().pmsPoorYDisplacement ||
        !closeTo(*result.notes.front().pmsPoorYDisplacement, -60.0) ||
        projection.lastWorkStatsForTesting().pmsDescentRowsExamined != 1) return false;
  }
  return true;
}

bool testPmsDst2DescentInheritsTheLastConstantFade() {
  // LaneRenderer resets the sprite to white before its primary note pass.
  // Its subsequent dst2 pass does not reset that color, so a past missed POOR
  // inherits the last primary future-row Constant fade (here 50%).
  PlayfieldChartVisualModel model;
  model.laneOrder = {0};
  model.timelines = {
      {.id = 1,
       .timeMicros = 0,
       .scrollPosition = 0.0,
       .bpm = 120.0,
       .retainedForProjection = true,
       .authoredOrdinal = 0,
       .retainedOrdinal = 0},
      {.id = 2,
       .timeMicros = 1'050'000,
       .scrollPosition = 0.5,
       .bpm = 120.0,
       .retainedForProjection = true,
       .authoredOrdinal = 1,
       .retainedOrdinal = 1},
      {.id = 3,
       .timeMicros = 1'100'000,
       .scrollPosition = 0.5,
       .bpm = 120.0,
       .retainedForProjection = true,
       .authoredOrdinal = 2,
       .retainedOrdinal = 2},
  };
  model.notes = {{.id = 10, .timelineId = 1, .lane = 0}};
  PlayfieldVisualState state;
  state.clock = {.serial = 1, .visualTimeMicros = 700'000};
  PlayfieldProjection projection;
  const auto result = projection.project(
      model, state,
      {.constantScroll = true,
       .constantDurationMilliseconds = 300,
       .constantFadeInMilliseconds = 100,
       .pmsPoorDestination = PmsPoorDestinationGeometry{
           .laneOriginY = 0.0,
           .laneHeight = 100.0,
           .secondaryDestinationY = -100.0},
       .buildBuiltInPlan = false,
       .builtInTraversal = BuiltInRendererTraversal{
           .lowerBound = -100.0F,
           .judgeY = 0.0F,
           .upperBound = 100.0F,
           .rxhs = 100.0F,
           .hispeed = 1.0F,
           .startRetainedOrdinal = 0}});
  const auto note = std::ranges::find(result.notes, ChartVisualId{10},
                                      &ProjectedPlayfieldNote::noteId);
  return note != result.notes.end() && note->pmsPoorYDisplacement.has_value() &&
         closeTo(note->opacity, 0.5);
}

bool testNotesDisplayTimingAutoAdjustUsesPinnedJudgeStep() {
  // JudgeManager adjusts only PGREAT/GREAT/GOOD within ±150 ms. Java integer
  // division truncates toward zero after applying its sign-specific 15 ms
  // half-step; no configuration clamp occurs in this update path.
  return gameplay_timing::nextNotesDisplayTimingMilliseconds(
             7, true, true, PGreat, 15'000) == 6 &&
         gameplay_timing::nextNotesDisplayTimingMilliseconds(
             7, true, true, Great, -15'000) == 8 &&
         gameplay_timing::nextNotesDisplayTimingMilliseconds(
             7, true, true, Good, 150'000) == 2 &&
         gameplay_timing::nextNotesDisplayTimingMilliseconds(
             7, true, true, Bad, 30'000) == 7 &&
         gameplay_timing::nextNotesDisplayTimingMilliseconds(
             7, true, false, PGreat, 30'000) == 7 &&
         gameplay_timing::nextNotesDisplayTimingMilliseconds(
             7, true, true, PGreat, 150'001) == 7;
}

bool testConstantProjectionUsesPinnedPositiveFadeWindow() {
  // LaneRenderer starts its Constant cutoff at visual time + duration. With a
  // positive fade it keeps the target row fully opaque, fades only the strict
  // interval after it, and skips the exact fade endpoint.
  PlayfieldChartVisualModel model;
  model.laneOrder = {0};
  model.timelines = {
      {.id = 1, .timeMicros = 900'000, .scrollPosition = 0.9,
       .retainedForProjection = true, .authoredOrdinal = 0,
       .retainedOrdinal = 0},
      {.id = 2, .timeMicros = 1'000'000, .scrollPosition = 1.0,
       .retainedForProjection = true, .authoredOrdinal = 1,
       .retainedOrdinal = 1},
      {.id = 3, .timeMicros = 1'050'000, .scrollPosition = 1.05,
       .sectionLine = true,
       .retainedForProjection = true, .authoredOrdinal = 2,
       .retainedOrdinal = 2},
      {.id = 4, .timeMicros = 1'100'000, .scrollPosition = 1.1,
       .retainedForProjection = true, .authoredOrdinal = 3,
       .retainedOrdinal = 3},
      {.id = 5, .timeMicros = 1'200'000, .scrollPosition = 1.2,
       .retainedForProjection = true, .authoredOrdinal = 4,
       .retainedOrdinal = 4},
  };
  model.notes = {
      {.id = 10, .timelineId = 1, .lane = 0, .authoredOrdinal = 0},
      {.id = 11, .timelineId = 2, .lane = 0, .authoredOrdinal = 1},
      {.id = 12, .timelineId = 3, .lane = 0, .authoredOrdinal = 2},
      {.id = 13, .timelineId = 4, .lane = 0, .authoredOrdinal = 3},
      {.id = 14,
       .timelineId = 3,
       .pairId = 15,
       .lane = 0,
       .kind = ChartVisualNoteKind::LongHead,
       .authoredOrdinal = 4},
      {.id = 15,
       .timelineId = 5,
       .pairId = 14,
       .lane = 0,
       .kind = ChartVisualNoteKind::LongTail,
       .authoredOrdinal = 5},
  };
  PlayfieldVisualState state;
  state.clock = {.serial = 1, .visualTimeMicros = 0};
  PlayfieldProjection projection;
  const auto result = projection.project(
      model, state,
      {.visibleScrollAfter = 2.0,
       .constantScroll = true,
       .constantDurationMilliseconds = 1'000,
       .constantFadeInMilliseconds = 100});
  const auto note = [&](ChartVisualId id) -> const ProjectedPlayfieldNote * {
    const auto found = std::ranges::find(result.notes, id,
                                         &ProjectedPlayfieldNote::noteId);
    return found == result.notes.end() ? nullptr : &*found;
  };
  const auto line = std::ranges::find(result.lines, ChartVisualId{3},
                                      &ProjectedLineDescriptor::timelineId);
  const auto longNote = std::ranges::find(result.longNotes, ChartVisualId{14},
                                          &ProjectedLongNoteDescriptor::headId);
  return note(10) != nullptr && closeTo(note(10)->opacity, 1.0) &&
         note(11) != nullptr && closeTo(note(11)->opacity, 1.0) &&
         note(12) != nullptr && closeTo(note(12)->opacity, 0.5) &&
         note(13) == nullptr && line != result.lines.end() &&
         closeTo(line->opacity, 0.5) && longNote != result.longNotes.end() &&
         closeTo(longNote->opacity, 0.5);
}

bool testFinalMeasureTailContinuesScrollWithoutParserRows() {
  bms_parser::Chart chart;
  chart.Meta.TotalLength = 2'000'000;
  auto *measure = new bms_parser::Measure();
  measure->Scale = 1.0;
  chart.Measures.push_back(measure);
  const auto appendTimeline = [measure](long long timeMicros, double beat) {
    auto *timeline = new bms_parser::TimeLine(8, false);
    timeline->Timing = timeMicros;
    timeline->BeatPosition = beat;
    timeline->Bpm = 120.0;
    measure->TimeLines.push_back(timeline);
    return timeline;
  };
  auto *measureStart = appendTimeline(0, 0.0);
  measureStart->IsFirstInMeasure = true;
  auto *lastPlayable = appendTimeline(1'000'000, 0.5);
  lastPlayable->SetNote(0, new bms_parser::Note(1));
  // This mirrors a final #mmm01 BGM object. The remaining end-of-measure
  // region has no parser timeline, but still has chart time and beat distance.
  appendTimeline(1'750'000, 0.875);

  const auto model = buildPlayfieldChartVisualModel(chart, 0);
  if (!closeTo(scrollPositionAtTime(model, 1'900'000), 0.95)) {
    std::cerr << "final measure tail must keep skin scroll moving after the "
                 "last parser timeline\n";
    return false;
  }
  return true;
}

bool testBpmGuideControlsAuxiliarySkinLines() {
  PlayfieldChartVisualModel model;
  model.timelines = {
      {.id = 1,
       .timeMicros = 0,
       .scrollPosition = 0.0,
       .bpm = 120.0,
       .sectionLine = true,
       .retainedForProjection = true,
       .authoredOrdinal = 0,
       .retainedOrdinal = 0},
      {.id = 2,
       .timeMicros = 1'000'000,
       .scrollPosition = 4.0,
       .bpm = 120.0,
       .stopMicros = 200'000,
       .retainedForProjection = true,
       .authoredOrdinal = 1,
       .retainedOrdinal = 1},
      {.id = 3,
       .timeMicros = 2'000'000,
       .scrollPosition = 8.0,
       .bpm = 180.0,
       .retainedForProjection = true,
       .authoredOrdinal = 2,
       .retainedOrdinal = 2},
  };
  PlayfieldVisualState state;
  state.clock = {.serial = 1, .visualTimeMicros = 0};
  PlayfieldProjection projection;

  const auto withoutGuide = projection.project(
      model, state, {.bpmGuideEnabled = false});
  const auto withGuide = projection.project(model, state,
                                             {.bpmGuideEnabled = true});
  const auto countLines = [](const PlayfieldProjectionResult &result,
                             ProjectedLineKind kind) {
    return std::count_if(result.lines.begin(), result.lines.end(),
                         [kind](const auto &line) { return line.kind == kind; });
  };
  if (countLines(withoutGuide, ProjectedLineKind::Section) != 1 ||
      countLines(withoutGuide, ProjectedLineKind::BpmChange) != 0 ||
      countLines(withoutGuide, ProjectedLineKind::Stop) != 0 ||
      countLines(withGuide, ProjectedLineKind::Section) != 1 ||
      countLines(withGuide, ProjectedLineKind::BpmChange) != 1 ||
      countLines(withGuide, ProjectedLineKind::Stop) != 1) {
    std::cerr << "BPM Guide must gate BPM and STOP skin lines without hiding "
                 "measure lines\n";
    return false;
  }
  return true;
}

bool testLaneTraversalCullsSkinDtosOutsideTheVisibleLane() {
  // LaneRenderer starts at the judgement line and stops its forward walk at
  // the lane's upper edge.  With Hi-Speed 4, that is exactly 0.25 abstract
  // scroll units; the note just beyond it must never reach SkinNote lowering.
  PlayfieldChartVisualModel model;
  model.laneOrder = {0};
  model.timelines = {
      {.id = 1,
       .timeMicros = -1,
       .scrollPosition = -0.01,
       .retainedForProjection = true,
       .authoredOrdinal = 0,
       .retainedOrdinal = 0},
      {.id = 2,
       .timeMicros = 0,
       .scrollPosition = 0.0,
       .retainedForProjection = true,
       .authoredOrdinal = 1,
       .retainedOrdinal = 1},
      {.id = 3,
       .timeMicros = 100,
       .scrollPosition = 0.24,
       .retainedForProjection = true,
       .authoredOrdinal = 2,
       .retainedOrdinal = 2},
      {.id = 4,
       .timeMicros = 200,
       .scrollPosition = 0.25,
       .retainedForProjection = true,
       .authoredOrdinal = 3,
       .retainedOrdinal = 3},
      {.id = 5,
       .timeMicros = 300,
       .scrollPosition = 0.251,
       .retainedForProjection = true,
       .authoredOrdinal = 4,
       .retainedOrdinal = 4},
  };
  model.notes = {
      {.id = 11, .timelineId = 1, .lane = 0, .authoredOrdinal = 0},
      {.id = 12, .timelineId = 2, .lane = 0, .authoredOrdinal = 1},
      {.id = 13, .timelineId = 3, .lane = 0, .authoredOrdinal = 2},
      {.id = 14, .timelineId = 4, .lane = 0, .authoredOrdinal = 3},
      {.id = 15, .timelineId = 5, .lane = 0, .authoredOrdinal = 4},
  };
  PlayfieldVisualState state;
  state.clock.visualTimeMicros = 0;
  PlayfieldProjection projection;
  const auto result = projection.project(
      model, state,
      {.builtInTraversal = BuiltInRendererTraversal{.hispeed = 4.0F}});
  const std::vector<ChartVisualId> ids = [&result] {
    std::vector<ChartVisualId> values;
    values.reserve(result.notes.size());
    for (const auto &note : result.notes) {
      values.push_back(note.noteId);
    }
    return values;
  }();
  if (ids != std::vector<ChartVisualId>({12, 13, 14})) {
    std::cerr << "lane traversal must not project past or off-lane skin "
                 "notes\n";
    return false;
  }
  return true;
}

bool testLaneTraversalCullsEverySkinPlayareaDto() {
  // Keep all per-timeline skin DTO categories at the same LaneRenderer
  // boundary: measure/BPM/STOP lines, normal, mine, hidden, and long notes.
  PlayfieldChartVisualModel model;
  model.laneOrder = {0};
  model.timelines = {
      {.id = 1,
       .timeMicros = -100,
       .scrollPosition = -0.2,
       .bpm = 120.0,
       .retainedForProjection = true,
       .authoredOrdinal = 0,
       .retainedOrdinal = 0},
      {.id = 2,
       .timeMicros = 0,
       .scrollPosition = 0.0,
       .bpm = 120.0,
       .sectionLine = true,
       .retainedForProjection = true,
       .authoredOrdinal = 1,
       .retainedOrdinal = 1},
      {.id = 3,
       .timeMicros = 100,
       .scrollPosition = 0.25,
       .bpm = 150.0,
       .stopMicros = 50,
       .sectionLine = true,
       .retainedForProjection = true,
       .authoredOrdinal = 2,
       .retainedOrdinal = 2},
      {.id = 4,
       .timeMicros = 200,
       .scrollPosition = 0.251,
       .bpm = 180.0,
       .stopMicros = 50,
       .sectionLine = true,
       .retainedForProjection = true,
       .authoredOrdinal = 3,
       .retainedOrdinal = 3},
      {.id = 5,
       .timeMicros = 300,
       .scrollPosition = 0.4,
       .bpm = 180.0,
       .retainedForProjection = true,
       .authoredOrdinal = 4,
       .retainedOrdinal = 4},
  };
  model.notes = {
      {.id = 11,
       .timelineId = 1,
       .pairId = 12,
       .lane = 0,
       .kind = ChartVisualNoteKind::LongHead,
       .longNoteMode = ChartLongNoteMode::LN,
       .authoredOrdinal = 0},
      {.id = 12,
       .timelineId = 3,
       .pairId = 11,
       .lane = 0,
       .kind = ChartVisualNoteKind::LongTail,
       .longNoteMode = ChartLongNoteMode::LN,
       .authoredOrdinal = 1},
      {.id = 13, .timelineId = 3, .lane = 0, .authoredOrdinal = 2},
      {.id = 14,
       .timelineId = 3,
       .lane = 0,
       .kind = ChartVisualNoteKind::Mine,
       .source = ChartVisualNoteSource::Mine,
       .authoredOrdinal = 3},
      {.id = 15,
       .timelineId = 3,
       .lane = 0,
       .kind = ChartVisualNoteKind::Invisible,
       .source = ChartVisualNoteSource::Invisible,
       .authoredOrdinal = 4},
      {.id = 16, .timelineId = 4, .lane = 0, .authoredOrdinal = 5},
      {.id = 17,
       .timelineId = 4,
       .lane = 0,
       .kind = ChartVisualNoteKind::Mine,
       .source = ChartVisualNoteSource::Mine,
       .authoredOrdinal = 6},
      {.id = 18,
       .timelineId = 4,
       .lane = 0,
       .kind = ChartVisualNoteKind::Invisible,
       .source = ChartVisualNoteSource::Invisible,
       .authoredOrdinal = 7},
      {.id = 19,
       .timelineId = 4,
       .pairId = 20,
       .lane = 0,
       .kind = ChartVisualNoteKind::LongHead,
       .longNoteMode = ChartLongNoteMode::LN,
       .authoredOrdinal = 8},
      {.id = 20,
       .timelineId = 5,
       .pairId = 19,
       .lane = 0,
       .kind = ChartVisualNoteKind::LongTail,
       .longNoteMode = ChartLongNoteMode::LN,
       .authoredOrdinal = 9},
  };
  PlayfieldVisualState state;
  state.clock.visualTimeMicros = 0;
  PlayfieldProjection projection;
  const auto result = projection.project(
      model, state,
      {.includeInvisibleNotes = true,
       .bpmGuideEnabled = true,
       .builtInTraversal = BuiltInRendererTraversal{.hispeed = 4.0F}});
  const std::vector<ChartVisualId> noteIds = [&result] {
    std::vector<ChartVisualId> values;
    values.reserve(result.notes.size());
    for (const auto &note : result.notes) {
      values.push_back(note.noteId);
    }
    return values;
  }();
  const std::vector<ChartVisualId> lineIds = [&result] {
    std::vector<ChartVisualId> values;
    values.reserve(result.lines.size());
    for (const auto &line : result.lines) {
      values.push_back(line.timelineId);
    }
    return values;
  }();
  if (noteIds != std::vector<ChartVisualId>({13, 14, 15}) ||
      result.longNotes.size() != 1U || result.longNotes.front().headId != 11 ||
      lineIds != std::vector<ChartVisualId>({2, 3, 3, 3})) {
    std::cerr << "lane traversal must cull every off-lane skin playarea "
                 "DTO\n";
    return false;
  }
  return true;
}

bool testSkinLongNoteExtendsToViewportWhenTailIsOutsideBoundedWalk() {
  // LaneRenderer draws an unresolved long-note body from its visible head to
  // the lane's upper edge even when its actual tail lies beyond the bounded
  // forward walk. The built-in plan already retains that upper-edge body;
  // selected-skin DTOs must carry the same span rather than waiting for the
  // tail timeline to enter the walk.
  PlayfieldChartVisualModel model;
  model.laneOrder = {0};
  model.timelines = {
      {.id = 1,
       .timeMicros = 0,
       .beat = 0.0,
       .scrollPosition = 0.0,
       .retainedForProjection = true,
       .authoredOrdinal = 0,
       .retainedOrdinal = 0},
      {.id = 2,
       .timeMicros = 100,
       .beat = 1.0,
       .scrollPosition = 1.0,
       .retainedForProjection = true,
       .authoredOrdinal = 1,
       .retainedOrdinal = 1},
      {.id = 3,
       .timeMicros = 200,
       .beat = 2.0,
       .scrollPosition = 2.0,
       .retainedForProjection = true,
       .authoredOrdinal = 2,
       .retainedOrdinal = 2},
  };
  model.notes = {
      {.id = 11,
       .timelineId = 1,
       .pairId = 12,
       .lane = 0,
       .kind = ChartVisualNoteKind::LongHead,
       .longNoteMode = ChartLongNoteMode::CN,
       .authoredOrdinal = 0},
      {.id = 12,
       .timelineId = 3,
       .pairId = 11,
       .lane = 0,
       .kind = ChartVisualNoteKind::LongTail,
       .longNoteMode = ChartLongNoteMode::CN,
       .authoredOrdinal = 1},
  };
  PlayfieldVisualState state;
  state.clock.visualTimeMicros = 0;
  PlayfieldProjection projection;
  const auto result = projection.project(
      model, state,
      {.buildBuiltInPlan = false,
       .builtInTraversal = BuiltInRendererTraversal{.lowerBound = -1.0F,
                                                     .judgeY = 0.0F,
                                                     .upperBound = 1.0F,
                                                     .rxhs = 4.0F,
                                                     .hispeed = 4.0F}});
  const auto skin = adaptPlayfieldProjectionForSkin(result);
  return result.longNotes.size() == 1U &&
         result.longNotes.front().headId == 11U &&
         result.longNotes.front().tailId == 12U &&
         closeTo(result.longNotes.front().headScrollDelta, 0.0) &&
         closeTo(result.longNotes.front().tailScrollDelta, 0.25) &&
         skin.longNotes.size() == 1U &&
         skin.longNotes.front().headVisualId == 11U &&
         skin.longNotes.front().tailVisualId == 12U &&
         closeTo(skin.longNotes.front().headAuthoredYDisplacement, 0.0) &&
         closeTo(skin.longNotes.front().tailAuthoredYDisplacement, 0.25);
}

bool testPracticeCountInKeepsNotesAtOrAfterStart() {
  // Count-in must hide only the range already skipped by the practice start.
  // Notes exactly at the boundary and later still scroll. A long pair that
  // began before the boundary remains skipped with its later tail.
  PlayfieldChartVisualModel model;
  model.laneOrder = {0};
  model.timelines = {
      {.id = 1,
       .timeMicros = 0,
       .scrollPosition = 0.0,
       .sectionLine = true,
       .retainedForProjection = true,
       .authoredOrdinal = 0,
       .retainedOrdinal = 0},
      {.id = 2,
       .timeMicros = 100,
       .scrollPosition = 0.1,
       .retainedForProjection = true,
       .authoredOrdinal = 1,
       .retainedOrdinal = 1},
      {.id = 3,
       .timeMicros = 200,
       .scrollPosition = 0.2,
       .retainedForProjection = true,
       .authoredOrdinal = 2,
       .retainedOrdinal = 2},
  };
  model.notes = {
      {.id = 10, .timelineId = 1, .lane = 0, .authoredOrdinal = 0},
      {.id = 11,
       .timelineId = 2,
       .lane = 0,
       .authoredOrdinal = 1},
      {.id = 12,
       .timelineId = 1,
       .pairId = 15,
       .lane = 0,
       .kind = ChartVisualNoteKind::LongHead,
       .authoredOrdinal = 2},
      {.id = 13,
       .timelineId = 2,
       .pairId = 14,
       .lane = 0,
       .kind = ChartVisualNoteKind::LongHead,
       .authoredOrdinal = 3},
      {.id = 14,
       .timelineId = 3,
       .pairId = 13,
       .lane = 0,
       .kind = ChartVisualNoteKind::LongTail,
       .authoredOrdinal = 4},
      {.id = 15,
       .timelineId = 2,
       .pairId = 12,
       .lane = 0,
       .kind = ChartVisualNoteKind::LongTail,
       .authoredOrdinal = 5},
  };
  PlayfieldVisualState state;
  state.clock = {.serial = 1, .visualTimeMicros = 0};

  PlayfieldProjection projection;
  const auto result = projection.project(
      model, state,
      {.minimumVisibleNoteTimeMicros = 100,
       .buildBuiltInPlan = false,
       .builtInTraversal = BuiltInRendererTraversal{.judgeY = 0.0F,
                                                     .upperBound = 1.0F,
                                                     .rxhs = 1.0F,
                                                     .hispeed = 1.0F}});
  const auto skin = adaptPlayfieldProjectionForSkin(result);
  if (result.notes.size() != 1U || result.notes.front().noteId != 11U ||
      result.longNotes.size() != 1U || result.longNotes.front().headId != 13U ||
      result.longNotes.front().tailId != 14U || skin.notes.size() != 1U ||
      skin.notes.front().visualId != 11U || skin.longNotes.size() != 1U ||
      skin.longNotes.front().headVisualId != 13U ||
      skin.longNotes.front().tailVisualId != 14U) {
    std::cerr << "practice count-in must keep notes at or after the start "
                 "while omitting skipped pairs\n";
    return false;
  }
  return true;
}

bool testConstantStopsAtFadeButRetainsLongTails() {
  PlayfieldChartVisualModel model;
  model.laneOrder = {0, 1, 2};
  for (std::uint32_t row = 0; row < 8192; ++row) {
    const bool stopped = row < 6965;
    model.timelines.push_back({.id = row + 1, .timeMicros = row * 10'000LL,
        .beat = row * 0.01, .scrollPosition = stopped ? 0 : (row - 6965) * 0.01,
        .bpm = 120.0, .scrollRate = stopped ? 0.0 : 1.0,
        .retainedForProjection = true, .authoredOrdinal = row, .retainedOrdinal = row});
    model.notes.push_back({.id = row + 1, .timelineId = row + 1, .lane = 2,
                           .authoredOrdinal = row});
  }
  model.notes.push_back({.id = 9001, .timelineId = 6, .pairId = 9002, .lane = 0,
                         .kind = ChartVisualNoteKind::LongHead});
  model.notes.push_back({.id = 9002, .timelineId = 7001, .pairId = 9001, .lane = 0,
                         .kind = ChartVisualNoteKind::LongTail});
  model.notes.push_back({.id = 9003, .timelineId = 7, .pairId = 9004, .lane = 1,
                         .kind = ChartVisualNoteKind::LongHead});
  model.notes.push_back({.id = 9004, .timelineId = 8001, .pairId = 9003, .lane = 1,
                         .kind = ChartVisualNoteKind::LongTail});
  PlayfieldProjection projection;
  PlayfieldVisualState state;
  PlayfieldProjectionRequest request{
      .constantScroll = true, .constantDurationMilliseconds = 500,
      .constantFadeInMilliseconds = 100, .buildBuiltInPlan = false,
      .builtInTraversal = BuiltInRendererTraversal{.judgeY = 0, .upperBound = 100,
                                                   .rxhs = 200, .hispeed = 2}};
  for (int fade : {100, 0, -100}) {
    request.constantFadeInMilliseconds = fade;
    const auto frame = projection.project(model, state, request);
    const auto expected = fade > 0 ? 60U : 50U;
    if (frame.notes.size() != expected || frame.longNotes.size() != 2 ||
        !closeTo(frame.longNotes[0].tailScrollDelta, 0.35) ||
        !closeTo(frame.longNotes[1].tailScrollDelta, 0.5) ||
        projection.lastWorkStatsForTesting().timelineRowsExamined != expected) return false;
  }
  return true;
}

bool testConstantTailAtFirstTraversalOvershoot() {
  PlayfieldChartVisualModel model;
  model.laneOrder = {0};
  for (std::uint32_t row = 0; row <= 221; ++row) {
    const auto beat = row * 0.005;
    model.timelines.push_back({.id = row + 1, .timeMicros = row * 10'000LL,
        .beat = beat, .scrollPosition = std::max(0.0, beat - 120 * 0.005),
        .bpm = 120.0, .scrollRate = row < 120 ? 0.0 : 1.0,
        .retainedForProjection = true, .authoredOrdinal = row, .retainedOrdinal = row});
  }
  model.notes = {{.id = 1, .timelineId = 132, .pairId = 2, .lane = 0,
                  .kind = ChartVisualNoteKind::LongHead},
                 {.id = 2, .timelineId = 222, .pairId = 1, .lane = 0,
                  .kind = ChartVisualNoteKind::LongTail}};
  PlayfieldProjection projection;
  PlayfieldVisualState state;
  state.clock.visualTimeMicros = 955'000;
  PlayfieldProjectionRequest request{
      .constantScroll = true, .constantDurationMilliseconds = 500,
      .constantFadeInMilliseconds = -100, .buildBuiltInPlan = true,
      .builtInTraversal = BuiltInRendererTraversal{.judgeY = 0, .upperBound = 100,
          .rxhs = 200, .hispeed = 2, .startRetainedOrdinal = 82}};
  const auto full = projection.project(model, state, request);
  request.buildBuiltInPlan = false;
  const auto skin = projection.project(model, state, request);
  return full.longNotes.size() == 1 && skin.longNotes.size() == 1 &&
         closeTo(full.longNotes.front().tailScrollDelta, 0.505) &&
         full.longNotes.front().tailScrollDelta == skin.longNotes.front().tailScrollDelta;
}

bool testSkinTransitionsKeepSharedLaneOrderAndCursor() {
  PlayfieldChartVisualModel model;
  model.laneOrder = {1, 0};
  for (std::uint32_t i = 0; i < 4; ++i) {
    model.timelines.push_back({.id = i + 1, .timeMicros = i * 100'000LL,
        .beat = i * 0.05, .scrollPosition = i * 0.05, .bpm = 120.0,
        .retainedForProjection = true, .authoredOrdinal = i, .retainedOrdinal = i});
  }
  model.notes = {{.id = 5, .timelineId = 4, .lane = 1},
                 {.id = 6, .timelineId = 4, .lane = 0}};
  const auto order = std::make_shared<const std::vector<int>>(std::vector<int>{0, 1});
  PlayfieldProjectionRequest request{
      .latePoorTimingMicros = 10'000,
      .builtInTraversal = BuiltInRendererTraversal{.judgeY = 0, .upperBound = 100,
          .rxhs = 200, .hispeed = 2, .playableLaneOrder = order}};
  PlayfieldVisualState state;
  state.clock.visualTimeMicros = 250'000;
  PlayfieldProjection projection;
  for (bool builtIn : {false, true, false, true}) {
    request.buildBuiltInPlan = builtIn;
    const auto frame = projection.project(model, state, request);
    const auto &plan = frame.builtInPlan;
    if (!frame.builtInTraversal || frame.builtInTraversal->playableLaneOrder != order ||
        plan.nextStartRetainedOrdinal != 2 || frame.notes.size() != 2 ||
        frame.notes.front().noteId != 5) return false;
    if (builtIn) {
      if (plan.entries.size() != 2 ||
          plan.notes[plan.entries.front().descriptorIndex].noteId != 6) return false;
    } else if (!plan.entries.empty() || !plan.timelines.empty()) {
      return false;
    }
    request.builtInTraversal->startRetainedOrdinal = plan.nextStartRetainedOrdinal;
  }
  return true;
}

bool testSpanningLongNotesDoNotPinTheRowCursor() {
  PlayfieldChartVisualModel model;
  model.laneOrder = {0, 1, 2};
  for (std::uint32_t row = 0; row < 4096; ++row) {
    model.timelines.push_back({.id = row + 1, .timeMicros = row * 1'000LL,
        .beat = row * 0.01, .scrollPosition = row * 0.01, .bpm = 120.0,
        .retainedForProjection = true, .authoredOrdinal = row, .retainedOrdinal = row});
    model.notes.push_back({.id = row + 1, .timelineId = row + 1, .lane = 2,
                           .authoredOrdinal = row});
  }
  model.notes.push_back({.id = 5001, .timelineId = 1, .pairId = 5002, .lane = 0,
                         .kind = ChartVisualNoteKind::LongHead});
  model.notes.push_back({.id = 5002, .timelineId = 3021, .pairId = 5001, .lane = 0,
                         .kind = ChartVisualNoteKind::LongTail});
  model.notes.push_back({.id = 5003, .timelineId = 101, .pairId = 5004, .lane = 1,
                         .kind = ChartVisualNoteKind::LongHead});
  model.notes.push_back({.id = 5004, .timelineId = 4001, .pairId = 5003, .lane = 1,
                         .kind = ChartVisualNoteKind::LongTail});
  PlayfieldVisualState state;
  state.clock.visualTimeMicros = 3'000'000;
  PlayfieldProjectionRequest request{
      .latePoorTimingMicros = 10'000, .buildBuiltInPlan = false,
      .builtInTraversal = BuiltInRendererTraversal{.judgeY = 0, .upperBound = 100,
                                                   .rxhs = 200, .hispeed = 2}};
  PlayfieldProjection projection;
  const auto initial = projection.project(model, state, request);
  request.builtInTraversal->startRetainedOrdinal = initial.builtInPlan.nextStartRetainedOrdinal;
  if (request.builtInTraversal->startRetainedOrdinal != 2989 ||
      initial.longNotes.size() != 2) return false;
  for (bool builtIn : {false, true, false}) {
    request.buildBuiltInPlan = builtIn;
    const auto frame = projection.project(model, state, request);
    if (frame.longNotes.size() != 2 || frame.longNotes[0].headId != 5001 ||
        !closeTo(frame.longNotes[0].tailScrollDelta, 0.2) ||
        frame.longNotes[1].headId != 5003 || !closeTo(frame.longNotes[1].tailScrollDelta, 0.5) ||
        projection.lastWorkStatsForTesting().timelineRowsExamined > 150 ||
        (builtIn && frame.builtInPlan.longNotes.size() != 2)) return false;
  }
  state.clock.visualTimeMicros = 3'021'000;
  const auto afterLift = projection.project(model, state, request);
  return afterLift.longNotes.size() == 1 && afterLift.longNotes.front().headId == 5003;
}

bool testReplayProjectionDoesNotRescanOffscreenChartRowsEachFrame() {
  // Replay watch and video export both call this same projection boundary.
  // LaneRenderer advances a retained cursor and stops at the upper lane edge;
  // an oversized gimmick chart must not turn that bounded walk back into a
  // whole-chart pass for every encoded frame.
  constexpr std::size_t kTimelineCount = 75'000;
  constexpr int kFrames = 40;
  PlayfieldChartVisualModel model;
  model.laneOrder = {0};
  model.timelines.reserve(kTimelineCount);
  model.notes.reserve(kTimelineCount);
  PlayfieldVisualState state;
  state.notes.reserve(kTimelineCount);
  for (std::size_t index = 0; index < kTimelineCount; ++index) {
    const auto id = static_cast<ChartVisualId>(index + 1U);
    model.timelines.push_back(
        {.id = id,
         .timeMicros = static_cast<long long>(index) * 1'000,
         .beat = static_cast<double>(index) * 0.25,
         .scrollPosition = static_cast<double>(index) * 0.25,
         .retainedForProjection = true,
         .authoredOrdinal = static_cast<std::uint32_t>(index),
         .retainedOrdinal = static_cast<std::uint32_t>(index)});
    model.notes.push_back(
        {.id = id,
         .timelineId = id,
         .pairId = index % 2U == 0U ? id + 1U : id - 1U,
         .lane = 0,
         .kind = index % 2U == 0U ? ChartVisualNoteKind::LongHead
                                  : ChartVisualNoteKind::LongTail,
         .longNoteMode = ChartLongNoteMode::LN,
         .authoredOrdinal = static_cast<std::uint32_t>(index)});
    state.notes.push_back({.id = id});
  }

  const PlayfieldProjectionRequest request{
      .builtInTraversal = BuiltInRendererTraversal{.lowerBound = -1.0F,
                                                    .judgeY = 0.0F,
                                                    .upperBound = 1.0F,
                                                    .rxhs = 1.0F,
                                                    .hispeed = 1.0F,
                                                    .startRetainedOrdinal =
                                                        70'500}};
  PlayfieldProjection projection;
  // Build immutable lookup tables before timing the frame loop.
  (void)projection.project(model, state, request);

  for (int frame = 0; frame < kFrames; ++frame) {
    state.clock = {.serial = static_cast<std::uint64_t>(frame + 1),
                   .visualTimeMicros = 70'500'000};
    const auto result = projection.project(model, state, request);
    if (result.builtInPlan.traversedTimelineOrdinals.size() > 6U) {
      std::cerr << "oversized replay chart escaped the bounded lane walk\n";
      return false;
    }
    if (result.builtInPlan.nextStartRetainedOrdinal < 70'500U) {
      std::cerr << "skin-only projection must retain the shared traversal "
                   "cursor for the next frame\n";
      return false;
    }
  }
  const auto &work = projection.lastWorkStatsForTesting();
  if (work.timelineRowsExamined > 18U || work.noteDescriptorsExamined > 12U ||
      work.longHeadsExamined > 3U) {
    std::cerr << "replay projection rescanned offscreen chart rows for every "
                 "frame\n";
    return false;
  }
  return true;
}

bool testRealtimeHcnProjectionDerivesActivityFromClockAndLane() {
  PlayfieldChartVisualModel model;
  model.laneOrder = {0};
  model.timelines = {
      {.id = 1, .timeMicros = 100, .scrollPosition = 1.0, .retainedForProjection = true},
      {.id = 2, .timeMicros = 200, .scrollPosition = 2.0, .retainedForProjection = true}};
  model.notes = {
      {.id = 10, .timelineId = 1, .pairId = 11, .lane = 0,
       .kind = ChartVisualNoteKind::LongHead, .longNoteMode = ChartLongNoteMode::HCN},
      {.id = 11, .timelineId = 2, .pairId = 10, .lane = 0,
       .kind = ChartVisualNoteKind::LongTail, .longNoteMode = ChartLongNoteMode::HCN}};
  PlayfieldVisualState state;
  state.clock = {.serial = 1, .visualTimeMicros = 99};
  state.notes = {{.id = 10}, {.id = 11}};
  state.realtimeLongNoteLanes = std::vector<LongNoteLaneActivity>{{.lane = 0, .pressed = true}};
  PlayfieldProjection projection;
  const auto check = [&](long long displayTime, bool active, bool reactive, bool damaged) {
    const auto result = projection.project(model, state,
        {.noteDisplayTimeMicros = displayTime,
         .visibleScrollBefore = 10.0, .visibleScrollAfter = 10.0});
    return result.longNotes.size() == 1 && result.longNotes.front().active == active &&
        result.longNotes.front().reactive == reactive && result.longNotes.front().damaged == damaged;
  };
  if (!check(99, false, false, false) || !check(100, true, true, false)) return false;
  state.realtimeLongNoteLanes->front().pressed = false;
  if (!check(100, false, false, true) || !check(99, false, false, false)) return false;
  state.notes.front().judged = true;
  state.notes.front().longActive = true;
  if (!check(99, true, false, false)) return false;
  state.notes.front().longActive = false;
  return check(99, false, false, true);
}

} // namespace

bool testConstantOpacityDoesNotWrapNearMaximumTime() {
  PlayfieldChartVisualModel model;
  model.laneOrder = {0};
  constexpr auto time = std::numeric_limits<long long>::max() - 1024;
  model.timelines = {{.id = 1, .timeMicros = time, .scrollPosition = 0.0,
                     .bpm = 120.0, .retainedForProjection = true, .retainedOrdinal = 0}};
  model.notes = {{.id = 2, .timelineId = 1, .lane = 0}};
  PlayfieldVisualState state;
  state.clock = {.serial = 1, .visualTimeMicros = time};
  PlayfieldProjection projection;
  const auto result = projection.project(model, state,
      {.constantScroll = true, .constantDurationMilliseconds = 100,
       .constantFadeInMilliseconds = 100});
  return result.notes.size() == 1 && result.notes.front().opacity == 1.0;
}

bool testMalformedLongNotesRenderAsNormal() {
  for (const bool detachHead : {false, true}) {
    const std::string input = std::string("#BPM 120\n#00051:0101\n#00011:") +
                              (detachHead ? "02\n" : "0002\n");
    std::vector<unsigned char> bytes(input.begin(), input.end());
    bms_parser::Parser parser;
    bms_parser::Chart *raw = nullptr;
    std::atomic_bool cancelled{false};
    parser.Parse(bytes, &raw, false, false, cancelled);
    std::unique_ptr<bms_parser::Chart> chart(raw);
    if (!chart || !chart->DetachedNotes.empty()) return false;
    const auto model = buildPlayfieldChartVisualModel(*chart, 1);
    PlayfieldVisualState state;
    state.clock = {.serial = 1, .visualTimeMicros = 0};
    PlayfieldProjection projection;
    const auto result = projection.project(model, state,
        {.visibleScrollBefore = 2.0, .visibleScrollAfter = 2.0});
    if (!result.longNotes.empty() || !result.builtInPlan.longNotes.empty() ||
        result.notes.size() != 2) return false;
  }
  return true;
}

int main() {
  if (!testConstantOpacityDoesNotWrapNearMaximumTime()) {
    std::cerr << "constant visibility offsets must saturate near maximum time\n";
    return EXIT_FAILURE;
  }
  if (!testMalformedLongNotesRenderAsNormal()) {
    std::cerr << "malformed LN endpoints must render as normal notes\n";
    return EXIT_FAILURE;
  }
  if (!testRealtimeHcnProjectionDerivesActivityFromClockAndLane()) {
    std::cerr << "realtime HCN activity must track display time, lane state and early resolution\n";
    return EXIT_FAILURE;
  }
  if (!testPassedNormalNotesDoNotRemainInTheSkinProjection()) {
    std::cerr << "passed normal notes must not remain in the default skin "
                 "projection, while mines retain their Mine visual kind\n";
    return EXIT_FAILURE;
  }
  if (!testNoteDisplayTimeIsScopedToProjection()) {
    std::cerr << "note display timing must not change the frame clock\n";
    return EXIT_FAILURE;
  }
  if (!testShowPastNotesKeepsOnlyAnUnprocessedPastNormalNote()) {
    std::cerr << "showpastnote must retain only source-state-zero normal notes\n";
    return EXIT_FAILURE;
  }
  if (!testSelectedSkinScrollAtJudgementLine()) {
    std::cerr << "selected skin pre-roll, showpastnote or dst2 boundary failed\n";
    return EXIT_FAILURE;
  }
  if (!testPmsDst2ProjectsSourceLatePoorDescent()) {
    std::cerr << "PMS dst2 late-POOR descent projection failed\n";
    return EXIT_FAILURE;
  }
  if (!testPmsDst2DescentTraversesBeforeRetainedCursor()) {
    std::cerr << "PMS dst2 descent must traverse before the retained cursor\n";
    return EXIT_FAILURE;
  }
  if (!testPmsDst2CursorWorkStopsAtFutureAndRetainedRows() ||
      !testPmsDst2CursorBoundariesReleaseRewindAndReset()) {
    std::cerr << "PMS dst2 cursor must preserve boundaries with bounded work\n";
    return EXIT_FAILURE;
  }
  if (!testPmsDescentSkipsBackgroundRowsAcrossTempoAndStop()) {
    std::cerr << "PMS descent must integrate BPM and STOP without rescanning BGA rows\n";
    return EXIT_FAILURE;
  }
  if (!testPmsDst2DescentInheritsTheLastConstantFade()) {
    std::cerr << "PMS dst2 descent must inherit the Constant fade\n";
    return EXIT_FAILURE;
  }
  if (!testNotesDisplayTimingAutoAdjustUsesPinnedJudgeStep()) {
    std::cerr << "notes-display timing auto-adjust must use the pinned "
                 "JudgeManager step formula\n";
    return EXIT_FAILURE;
  }
  if (!testConstantProjectionUsesPinnedPositiveFadeWindow()) {
    std::cerr << "Constant projection must use LaneRenderer's positive fade "
                 "window\n";
    return EXIT_FAILURE;
  }
  if (!testFinalMeasureTailContinuesScrollWithoutParserRows()) {
    return EXIT_FAILURE;
  }
  if (!testBpmGuideControlsAuxiliarySkinLines()) {
    return EXIT_FAILURE;
  }
  if (!testLaneTraversalCullsSkinDtosOutsideTheVisibleLane()) {
    return EXIT_FAILURE;
  }
  if (!testLaneTraversalCullsEverySkinPlayareaDto()) {
    return EXIT_FAILURE;
  }
  if (!testSkinLongNoteExtendsToViewportWhenTailIsOutsideBoundedWalk()) {
    std::cerr << "skin long notes must extend through the visible lane before "
                 "their tail timeline enters the bounded traversal\n";
    return EXIT_FAILURE;
  }
  if (!testPracticeCountInKeepsNotesAtOrAfterStart()) {
    return EXIT_FAILURE;
  }
  if (!testConstantStopsAtFadeButRetainsLongTails()) {
    std::cerr << "Constant must bound flat scroll work without clipping visible long tails\n";
    return EXIT_FAILURE;
  }
  if (!testConstantTailAtFirstTraversalOvershoot()) {
    std::cerr << "Constant must keep the incremental first overshoot for long tails\n";
    return EXIT_FAILURE;
  }
  if (!testSkinTransitionsKeepSharedLaneOrderAndCursor()) {
    std::cerr << "skin transitions must reuse lane order and retained cursor\n";
    return EXIT_FAILURE;
  }
  if (!testSpanningLongNotesDoNotPinTheRowCursor()) {
    std::cerr << "active long notes must keep both endpoints without rewinding other lanes\n";
    return EXIT_FAILURE;
  }
  if (!testReplayProjectionDoesNotRescanOffscreenChartRowsEachFrame()) {
    return EXIT_FAILURE;
  }
  PlayfieldChartVisualModel model;
  model.laneOrder = {1, 2};
  model.timelines = {
      {.id = 1,
       .timeMicros = 0,
       .scrollPosition = 0.0,
       .bpm = 120.0,
       .sectionLine = true,
       .retainedForProjection = true,
       .authoredOrdinal = 0,
       .retainedOrdinal = 0},
      {.id = 2,
       .timeMicros = 1'000'000,
       .scrollPosition = 4.0,
       .bpm = 120.0,
       .stopMicros = 200'000,
       .retainedForProjection = true,
       .authoredOrdinal = 1,
       .retainedOrdinal = 1},
      {.id = 3,
       .timeMicros = 2'000'000,
       .scrollPosition = 7.2,
       .bpm = 180.0,
       .scrollRate = 0.8,
       .retainedForProjection = true,
       .authoredOrdinal = 2,
       .retainedOrdinal = 2},
      {.id = 4,
       .timeMicros = 3'000'000,
       .scrollPosition = 10.4,
       .bpm = 180.0,
       .scrollRate = 0.8,
       .sectionLine = true,
       .retainedForProjection = true,
       .authoredOrdinal = 3,
       .retainedOrdinal = 3},
  };
  model.notes = {
      {.id = 11,
       .timelineId = 1,
       .lane = 1,
       .kind = ChartVisualNoteKind::Invisible,
       .source = ChartVisualNoteSource::Invisible,
       .authoredOrdinal = 0},
      {.id = 12,
       .timelineId = 3,
       .lane = 1,
       .kind = ChartVisualNoteKind::Normal,
       .authoredOrdinal = 1},
      {.id = 13,
       .timelineId = 3,
       .lane = 2,
       .kind = ChartVisualNoteKind::Mine,
       .source = ChartVisualNoteSource::Mine,
       .authoredOrdinal = 2},
      {.id = 20,
       .timelineId = 2,
       .pairId = 21,
       .lane = 1,
       .kind = ChartVisualNoteKind::LongHead,
       .longNoteMode = ChartLongNoteMode::HCN,
       .authoredOrdinal = 3},
      {.id = 21,
       .timelineId = 4,
       .pairId = 20,
       .lane = 1,
       .kind = ChartVisualNoteKind::LongTail,
       .longNoteMode = ChartLongNoteMode::HCN,
       .authoredOrdinal = 4},
      {.id = 22,
       .timelineId = 3,
       .lane = 2,
       .kind = ChartVisualNoteKind::LongHead,
       .authoredOrdinal = 5},
      {.id = 23,
       .timelineId = 3,
       .pairId = 24,
       .lane = 2,
       .kind = ChartVisualNoteKind::LongHead,
       .authoredOrdinal = 6},
      {.id = 24,
       .timelineId = 4,
       .pairId = 23,
       .lane = 2,
       .kind = ChartVisualNoteKind::LongHead,
       .authoredOrdinal = 7},
      {.id = 30,
       .timelineId = 2,
       .pairId = 31,
       .lane = 2,
       .kind = ChartVisualNoteKind::LongHead,
       .longNoteMode = ChartLongNoteMode::LN,
       .authoredOrdinal = 8},
      {.id = 31,
       .timelineId = 3,
       .pairId = 30,
       .lane = 2,
       .kind = ChartVisualNoteKind::LongTail,
       .longNoteMode = ChartLongNoteMode::LN,
       .authoredOrdinal = 9},
      {.id = 40,
       .timelineId = 2,
       .pairId = 41,
       .lane = 2,
       .kind = ChartVisualNoteKind::LongHead,
       .longNoteMode = ChartLongNoteMode::CN,
       .authoredOrdinal = 10},
      {.id = 41,
       .timelineId = 4,
       .pairId = 40,
       .lane = 2,
       .kind = ChartVisualNoteKind::LongTail,
       .longNoteMode = ChartLongNoteMode::CN,
       .authoredOrdinal = 11},
  };
  const auto originalModel = model;

  PlayfieldVisualState state;
  state.clock = {.serial = 42, .visualTimeMicros = 1'100'000};
  state.notes = {
      {.id = 20,
       .judged = true,
       .longActive = true,
       .longDamaged = true,
       .longReactive = true},
      {.id = 21, .dead = true},
  };
  const auto originalState = state;

  PlayfieldProjection projection;
  const auto result = projection.project(model, state,
                                         {.visibleScrollBefore = 10.0,
                                          .visibleScrollAfter = 10.0,
                                          .includeInvisibleNotes = true,
                                          .bpmGuideEnabled = true});

  if (result.frameSerial != 42 || !closeTo(result.currentScrollPosition, 4.0) ||
      !closeTo(scrollPositionAtTime(model, 1'100'000), 4.0) ||
      result.timelines.size() != 4 || result.longNotes.size() != 3 ||
      containsNote(result.notes, 11) || !containsNote(result.notes, 12) ||
      !containsNote(result.notes, 13) || !containsNote(result.notes, 22) ||
      model != originalModel ||
      state.clock.serial != originalState.clock.serial ||
      state.clock.visualTimeMicros != originalState.clock.visualTimeMicros ||
      state.notes != originalState.notes) {
    std::cerr << "projection state, stop, invisible, or retained timeline "
                 "contract failed\n";
    return EXIT_FAILURE;
  }

  const auto &longNote = result.longNotes.front();
  if (longNote.headId != 20 || longNote.tailId != 21 ||
      longNote.headTimelineId != 2 || longNote.tailTimelineId != 4 ||
      longNote.headTimeMicros != 1'000'000 ||
      longNote.tailTimeMicros != 3'000'000 ||
      longNote.headRetainedOrdinal != 1 || longNote.tailRetainedOrdinal != 3 ||
      longNote.headSource != ChartVisualNoteSource::Playable ||
      longNote.tailSource != ChartVisualNoteSource::Playable ||
      longNote.mode != ChartLongNoteMode::HCN || !longNote.active ||
      !longNote.damaged || !longNote.reactive || !longNote.headJudged ||
      !longNote.tailJudged || longNote.submissionOrdinal <= 181U) {
    std::cerr << "long-note endpoint/state/order contract failed\n";
    return EXIT_FAILURE;
  }
  if (result.longNotes[1].mode != ChartLongNoteMode::LN ||
      result.longNotes[2].mode != ChartLongNoteMode::CN ||
      result.notes.size() != 5 || result.notes[0].noteId != 12 ||
      result.notes[0].submissionOrdinal != 181U ||
      result.notes[1].noteId != 13 ||
      result.notes[1].submissionOrdinal != 182U) {
    std::cerr << "projection mode or deterministic ordering contract failed\n";
    return EXIT_FAILURE;
  }
  if (result.timelines[1].timelineId != 2 ||
      result.timelines[1].timeMicros != 1'000'000 ||
      result.timelines[1].authoredOrdinal != 1 ||
      result.timelines[1].retainedOrdinal != 1 ||
      result.notes[0].timelineId != 3 ||
      result.notes[0].timeMicros != 2'000'000 ||
      result.notes[0].retainedTimelineOrdinal != 2 ||
      result.notes[0].source != ChartVisualNoteSource::Playable) {
    std::cerr << "projection value DTO contract failed\n";
    return EXIT_FAILURE;
  }

  PlayfieldChartVisualModel invisibleLongModel;
  invisibleLongModel.laneOrder = {1};
  invisibleLongModel.timelines = {
      {.id = 100,
       .timeMicros = 1'000'000,
       .scrollPosition = 1.0,
       .retainedForProjection = true,
       .authoredOrdinal = 7,
       .retainedOrdinal = 0},
      {.id = 101,
       .timeMicros = 2'000'000,
       .scrollPosition = 2.0,
       .retainedForProjection = true,
       .authoredOrdinal = 8,
       .retainedOrdinal = 1},
  };
  invisibleLongModel.notes = {
      {.id = 1001,
       .timelineId = 100,
       .pairId = 1002,
       .lane = 1,
       .kind = ChartVisualNoteKind::LongHead,
       .source = ChartVisualNoteSource::Invisible,
       .longNoteMode = ChartLongNoteMode::CN,
       .authoredOrdinal = 3},
      {.id = 1002,
       .timelineId = 101,
       .pairId = 1001,
       .lane = 1,
       .kind = ChartVisualNoteKind::LongTail,
       .source = ChartVisualNoteSource::Invisible,
       .longNoteMode = ChartLongNoteMode::CN,
       .authoredOrdinal = 4},
  };
  PlayfieldVisualState invisibleLongState;
  invisibleLongState.clock.visualTimeMicros = 500'000;
  const auto invisibleLongResult = projection.project(
      invisibleLongModel, invisibleLongState, {.includeInvisibleNotes = true});
  // Projection descriptors are parser-free value snapshots: disposing of the
  // input model cannot alter the endpoint data retained for this frame.
  invisibleLongModel = {};
  if (invisibleLongResult.longNotes.size() != 0 ||
      invisibleLongResult.notes.size() != 2 ||
      invisibleLongResult.notes[0].source != ChartVisualNoteSource::Invisible ||
      invisibleLongResult.notes[0].kind != ChartVisualNoteKind::LongHead ||
      invisibleLongResult.notes[0].longNoteMode != ChartLongNoteMode::CN ||
      invisibleLongResult.notes[0].pairId != 1002 ||
      invisibleLongResult.notes[0].timelineId != 100 ||
      invisibleLongResult.notes[0].timeMicros != 1'000'000 ||
      invisibleLongResult.notes[0].builtInDepth != 183U ||
      invisibleLongResult.notes[1].source != ChartVisualNoteSource::Invisible ||
      invisibleLongResult.notes[1].kind != ChartVisualNoteKind::LongTail ||
      invisibleLongResult.notes[1].pairId != 1001 ||
      invisibleLongResult.notes[1].retainedTimelineOrdinal != 1 ||
      invisibleLongResult.notes[1].builtInDepth != 184U) {
    std::cerr << "invisible long endpoint source contract failed\n";
    return EXIT_FAILURE;
  }

  const auto lineKindCount = [&result](ProjectedLineKind kind) {
    return std::count_if(
        result.lines.begin(), result.lines.end(),
        [kind](const auto &line) { return line.kind == kind; });
  };
  if (lineKindCount(ProjectedLineKind::Section) != 2 ||
      lineKindCount(ProjectedLineKind::BpmChange) != 1 ||
      lineKindCount(ProjectedLineKind::Stop) != 1 ||
      lineKindCount(ProjectedLineKind::Time) != 0) {
    std::cerr << "line descriptor contract failed\n";
    return EXIT_FAILURE;
  }

  const auto views = adaptPlayfieldProjectionForSkin(result);
  const auto hasSkinLineKind = [&views](skin::SkinProjectedLineKind kind) {
    return std::ranges::any_of(
        views.lines, [kind](const auto &line) { return line.kind == kind; });
  };
  if (views.longNotes.size() != 3 ||
      views.lines.size() != result.lines.size() ||
      views.longNotes.front().headVisualId != 20 ||
      views.longNotes.front().tailVisualId != 21 ||
      !views.longNotes.front().active || !views.longNotes.front().damaged ||
      !views.longNotes.front().reactive ||
      views.longNotes.front().submissionOrdinal != longNote.submissionOrdinal ||
      !closeTo(views.longNotes.front().headAuthoredYDisplacement,
               longNote.headScrollDelta) ||
      views.lines.front().submissionOrdinal !=
          result.lines.front().submissionOrdinal ||
      !hasSkinLineKind(skin::SkinProjectedLineKind::Group) ||
      !hasSkinLineKind(skin::SkinProjectedLineKind::Bpm) ||
      !hasSkinLineKind(skin::SkinProjectedLineKind::Stop) ||
      hasSkinLineKind(skin::SkinProjectedLineKind::Time)) {
    std::cerr << "Task 14 projection adapter contract failed\n";
    return EXIT_FAILURE;
  }
  if (views.lines.empty() || views.lines.front().submissionOrdinal == 0) {
    std::cerr << "Task 14 adapter requires nonzero line submission ordinals\n";
    return EXIT_FAILURE;
  }

  // JsonPlaySkin's SkinNote/LaneRenderer indexes the BMS timeline directly:
  // getNote(0) selects note.dst[0] and getNote(7) selects note.dst[7]. The
  // scratch-first UI lane order is only a built-in presentation concern and
  // must not be applied to the skin-facing DTO.
  PlayfieldChartVisualModel beatorajaLaneModel;
  beatorajaLaneModel.laneOrder = {7, 0, 1, 2, 3, 4, 5, 6};
  beatorajaLaneModel.timelines = {
      {.id = 600,
       .timeMicros = 1'000'000,
       .scrollPosition = 1.0,
       .retainedForProjection = true,
       .authoredOrdinal = 0,
       .retainedOrdinal = 0},
  };
  beatorajaLaneModel.notes = {
      {.id = 601, .timelineId = 600, .lane = 0, .authoredOrdinal = 0},
      {.id = 602, .timelineId = 600, .lane = 7, .authoredOrdinal = 1},
  };
  PlayfieldVisualState beatorajaLaneState;
  beatorajaLaneState.clock.visualTimeMicros = 0;
  const auto beatorajaLaneResult =
      projection.project(beatorajaLaneModel, beatorajaLaneState, {});
  const auto beatorajaLaneViews =
      adaptPlayfieldProjectionForSkin(beatorajaLaneResult);
  if (beatorajaLaneResult.notes.size() != 2U ||
      beatorajaLaneResult.notes[0].lane != 0 ||
      beatorajaLaneResult.notes[1].lane != 7 ||
      beatorajaLaneViews.notes.size() != 2U ||
      beatorajaLaneViews.notes[0].lane != 0 ||
      beatorajaLaneViews.notes[1].lane != 7) {
    std::cerr << "skin note lanes must retain their direct BMS indices\n";
    return EXIT_FAILURE;
  }

  for (int keys : {4, 6}) {
    auto sparse = beatorajaLaneModel;
    sparse.keyCount = keys;
    sparse.laneOrder = keys == 4 ? std::vector<int>{0, 1, 3, 4}
                                : std::vector<int>{0, 1, 2, 4, 5, 6};
    sparse.notes.clear();
    for (int lane : sparse.laneOrder) {
      sparse.notes.push_back({.id = static_cast<ChartVisualId>(700 + lane),
                              .timelineId = 600, .lane = lane,
                              .authoredOrdinal = static_cast<std::uint32_t>(lane)});
    }
    PlayfieldProjection sparseProjection;
    const auto result = sparseProjection.project(sparse, beatorajaLaneState, {});
    const auto views = adaptPlayfieldProjectionForSkin(result);
    std::vector<int> lanes;
    for (const auto &note : views.notes) lanes.push_back(note.lane);
    if (lanes != sparse.laneOrder) {

      std::cerr << "4K/6K notes must keep original channels without scratch or the middle key\n";
      return EXIT_FAILURE;
    }
  }

  // SkinNote/LaneRenderer consumes the abstract scroll delta with its own
  // note.dst lane height and the captured hispeed. The adapter must preserve
  // that speed rather than publishing the built-in renderer's pixel rxhs.
  PlayfieldProjectionResult skinSpeedProjection;
  skinSpeedProjection.builtInTraversal = BuiltInRendererTraversal{
      .rxhs = 900.0F, .hispeed = 2.25F};
  skinSpeedProjection.notes = {{.noteId = 501,
                                .lane = 0,
                                .scrollDelta = 0.25,
                                .submissionOrdinal = 1}};
  skinSpeedProjection.longNotes = {{.headId = 502,
                                    .tailId = 503,
                                    .lane = 0,
                                    .headScrollDelta = 0.25,
                                    .tailScrollDelta = 0.5,
                                    .submissionOrdinal = 2}};
  skinSpeedProjection.lines = {{.timelineId = 504,
                                .scrollDelta = 0.25,
                                .submissionOrdinal = 3}};
  const auto skinSpeedViews = adaptPlayfieldProjectionForSkin(skinSpeedProjection);
  if (skinSpeedViews.notes.size() != 1U ||
      skinSpeedViews.longNotes.size() != 1U ||
      skinSpeedViews.lines.size() != 1U ||
      !skinSpeedViews.notes.front().scrollSpeed ||
      !skinSpeedViews.longNotes.front().scrollSpeed ||
      !skinSpeedViews.lines.front().scrollSpeed ||
      !closeTo(*skinSpeedViews.notes.front().scrollSpeed, 2.25) ||
      !closeTo(*skinSpeedViews.longNotes.front().scrollSpeed, 2.25) ||
      !closeTo(*skinSpeedViews.lines.front().scrollSpeed, 2.25) ||
      !closeTo(skinSpeedViews.notes.front().authoredYDisplacement, 0.25) ||
      !closeTo(skinSpeedViews.longNotes.front().headAuthoredYDisplacement,
               0.25) ||
      !closeTo(skinSpeedViews.lines.front().authoredYDisplacement, 0.25)) {
    std::cerr << "skin projection must preserve LaneRenderer hispeed and "
                 "abstract scroll deltas\n";
    return EXIT_FAILURE;
  }

  for (float speed : {0.0F, -2.0F}) {
    skinSpeedProjection.builtInTraversal->hispeed = speed;
    const auto views = adaptPlayfieldProjectionForSkin(skinSpeedProjection);
    if (views.notes.front().scrollSpeed != speed ||
        views.longNotes.front().scrollSpeed != speed || views.lines.front().scrollSpeed != speed) {
      std::cerr << "zero and negative SPEED remain unitless multipliers\n";
      return EXIT_FAILURE;
    }
  }
  skinSpeedProjection.builtInTraversal.reset();
  const auto pixels = adaptPlayfieldProjectionForSkin(skinSpeedProjection);
  if (pixels.notes.front().scrollSpeed || pixels.longNotes.front().scrollSpeed ||
      pixels.lines.front().scrollSpeed) {
    std::cerr << "a projection with no traversal keeps authored pixel units\n";
    return EXIT_FAILURE;
  }

  PlayfieldVisualState crossingState = state;
  crossingState.clock.visualTimeMicros = 2'000'000;
  const auto crossingWindow = projection.project(
      model, crossingState,
      {.visibleScrollBefore = 1.0, .visibleScrollAfter = 4.0});
  if (crossingWindow.longNotes.size() != 3) {
    std::cerr << "long notes crossing the viewport boundary were culled\n";
    return EXIT_FAILURE;
  }

  const auto narrowWindow = projection.project(
      model, state, {.visibleScrollBefore = 0.1, .visibleScrollAfter = 0.1});
  if (!narrowWindow.notes.empty() || containsNote(narrowWindow.notes, 12) ||
      narrowWindow.longNotes.size() != 3) {
    std::cerr << "projection visible-window boundary contract failed\n";
    return EXIT_FAILURE;
  }

  PlayfieldChartVisualModel budgetModel;
  budgetModel.laneOrder = {1};
  budgetModel.timelines = {
      {.id = 1,
       .timeMicros = 2'000'000,
       .scrollPosition = 0.0,
       .retainedForProjection = true}};
  budgetModel.notes = {{.id = 1,
                        .timelineId = 1,
                        .lane = 1,
                        .kind = ChartVisualNoteKind::Normal},
                       {.id = 2,
                        .timelineId = 1,
                        .lane = 1,
                        .kind = ChartVisualNoteKind::Normal}};
  const auto budgetResult = projection.project(
      budgetModel, state,
      {.visibleScrollBefore = 1.0, .visibleScrollAfter = 1.0, .maxNotes = 1});
  if (budgetResult.notes.size() != 1 || !budgetResult.budgetExceeded) {
    std::cerr << "projection note budget contract failed\n";
    return EXIT_FAILURE;
  }

  // Desired DTO contract: ProjectedPlayfieldNote::builtInDepth gives a
  // same-row normal and mine the legacy row-primary depth together, while an
  // invisible note receives its own later built-in depth. Submission ordinals
  // remain a unique authored stream for Skin2DRenderer.
  PlayfieldChartVisualModel sharedRowDepthModel;
  sharedRowDepthModel.laneOrder = {1, 2};
  sharedRowDepthModel.timelines = {
      {.id = 50,
       .timeMicros = 2'000'000,
       .scrollPosition = 10.0,
       .retainedForProjection = true,
       .authoredOrdinal = 0},
  };
  sharedRowDepthModel.notes = {
      {.id = 501,
       .timelineId = 50,
       .lane = 1,
       .kind = ChartVisualNoteKind::Normal,
       .authoredOrdinal = 0},
      {.id = 502,
       .timelineId = 50,
       .lane = 2,
       .kind = ChartVisualNoteKind::Mine,
       .authoredOrdinal = 1},
      {.id = 503,
       .timelineId = 50,
       .lane = 1,
       .kind = ChartVisualNoteKind::Invisible,
       .authoredOrdinal = 2},
  };
  PlayfieldVisualState sharedRowDepthState;
  sharedRowDepthState.clock.visualTimeMicros = 1'000'000;
  const auto sharedRowDepthResult =
      projection.project(sharedRowDepthModel, sharedRowDepthState,
                         {.includeInvisibleNotes = true});
  if (sharedRowDepthResult.notes.size() != 3 ||
      sharedRowDepthResult.notes[0].noteId != 501 ||
      sharedRowDepthResult.notes[0].submissionOrdinal != 181U ||
      sharedRowDepthResult.notes[1].noteId != 502 ||
      sharedRowDepthResult.notes[1].submissionOrdinal != 182U ||
      sharedRowDepthResult.notes[2].noteId != 503 ||
      sharedRowDepthResult.notes[2].submissionOrdinal != 183U ||
      sharedRowDepthResult.notes[0].builtInDepth != 183U ||
      sharedRowDepthResult.notes[1].builtInDepth != 183U ||
      sharedRowDepthResult.notes[2].builtInDepth != 184U) {
    std::cerr << "same-row playable and invisible depth contract failed\n";
    return EXIT_FAILURE;
  }

  PlayfieldChartVisualModel pastLongDepthModel;
  pastLongDepthModel.laneOrder = {1};
  pastLongDepthModel.timelines = {
      {.id = 60,
       .timeMicros = 0,
       .scrollPosition = 0.0,
       .retainedForProjection = true,
       .authoredOrdinal = 0},
      {.id = 61,
       .timeMicros = 1'000'000,
       .scrollPosition = 1.0,
       .retainedForProjection = true,
       .authoredOrdinal = 1},
  };
  pastLongDepthModel.notes = {
      {.id = 601,
       .timelineId = 60,
       .pairId = 602,
       .lane = 1,
       .kind = ChartVisualNoteKind::LongHead,
       .longNoteMode = ChartLongNoteMode::LN,
       .authoredOrdinal = 0},
      {.id = 602,
       .timelineId = 61,
       .pairId = 601,
       .lane = 1,
       .kind = ChartVisualNoteKind::LongTail,
       .longNoteMode = ChartLongNoteMode::LN,
       .authoredOrdinal = 1},
  };
  PlayfieldVisualState pastLongDepthState;
  pastLongDepthState.clock.visualTimeMicros = 0;
  const auto pastLongDepthResult =
      projection.project(pastLongDepthModel, pastLongDepthState, {});
  // Desired DTO contract: the always pre-reserved past-long body/endpoint
  // depths are 181/182, so the first authored long note exposes body 183 and
  // endpoint 184 while its submission ordinal remains a separate, unique
  // authored-stream value.
  if (pastLongDepthResult.longNotes.size() != 1 ||
      pastLongDepthResult.longNotes[0].bodyDepth != 183U ||
      pastLongDepthResult.longNotes[0].endpointDepth != 184U ||
      pastLongDepthResult.longNotes[0].submissionOrdinal == 0U) {
    std::cerr << "past long-note depth reservation contract failed\n";
    return EXIT_FAILURE;
  }

  // The generic skin DTO is future-only, but BMSRenderer retains an
  // unjudged playable note through the active late-POOR deadline.  Replay
  // watch/export consume the immutable built-in plan, so the two contracts
  // must remain deliberately distinct.
  PlayfieldChartVisualModel latePoorNormalModel;
  latePoorNormalModel.laneOrder = {1};
  latePoorNormalModel.timelines = {
      {.id = 80,
       .timeMicros = 0,
       .scrollPosition = 0.0,
       .retainedForProjection = true,
       .authoredOrdinal = 0,
       .retainedOrdinal = 0},
  };
  latePoorNormalModel.notes = {
      {.id = 801,
       .timelineId = 80,
       .lane = 1,
       .kind = ChartVisualNoteKind::Normal,
       .source = ChartVisualNoteSource::Playable,
       .authoredOrdinal = 0},
      {.id = 802,
       .timelineId = 80,
       .lane = 1,
       .kind = ChartVisualNoteKind::Mine,
       .source = ChartVisualNoteSource::Mine,
       .authoredOrdinal = 1},
      {.id = 803,
       .timelineId = 80,
       .lane = 1,
       .kind = ChartVisualNoteKind::Invisible,
       .source = ChartVisualNoteSource::Invisible,
       .authoredOrdinal = 2},
  };
  PlayfieldVisualState latePoorNormalState;
  latePoorNormalState.clock.visualTimeMicros = 100'000;
  const auto latePoorNormalResult = projection.project(
      latePoorNormalModel, latePoorNormalState,
      {.includeInvisibleNotes = true, .latePoorTimingMicros = 200'000});
  if (!latePoorNormalResult.notes.empty() ||
      latePoorNormalResult.builtInPlan.notes.size() != 1 ||
      latePoorNormalResult.builtInPlan.notes.front().noteId != 801U) {
    std::cerr << "built-in plan must retain only playable late-POOR notes\n";
    return EXIT_FAILURE;
  }

  // BMSRenderer reserves 181/182 for every long body whose head has already
  // passed the late-poor window.  Those rows must not consume an additional
  // per-row depth before the current/future traversal begins.  This exact
  // sequence characterizes the historical prepass drift: one past long head
  // used to shift three live long rows and two normal rows by two depths.
  PlayfieldChartVisualModel pastHeadDepthModel;
  pastHeadDepthModel.laneOrder = {1};
  pastHeadDepthModel.timelines = {
      {.id = 90, .timeMicros = 0, .scrollPosition = 0.0,
       .retainedForProjection = true, .authoredOrdinal = 0},
      {.id = 91, .timeMicros = 1'000'000, .scrollPosition = 1.0,
       .retainedForProjection = true, .authoredOrdinal = 1},
      {.id = 92, .timeMicros = 1'100'000, .scrollPosition = 1.1,
       .retainedForProjection = true, .authoredOrdinal = 2},
      {.id = 93, .timeMicros = 1'200'000, .scrollPosition = 1.2,
       .retainedForProjection = true, .authoredOrdinal = 3},
      {.id = 94, .timeMicros = 1'300'000, .scrollPosition = 1.3,
       .retainedForProjection = true, .authoredOrdinal = 4},
      {.id = 95, .timeMicros = 1'400'000, .scrollPosition = 1.4,
       .retainedForProjection = true, .authoredOrdinal = 5},
      {.id = 96, .timeMicros = 1'500'000, .scrollPosition = 1.5,
       .retainedForProjection = true, .authoredOrdinal = 6},
      {.id = 97, .timeMicros = 1'600'000, .scrollPosition = 1.6,
       .retainedForProjection = true, .authoredOrdinal = 7},
      {.id = 98, .timeMicros = 1'700'000, .scrollPosition = 1.7,
       .retainedForProjection = true, .authoredOrdinal = 8},
  };
  pastHeadDepthModel.notes = {
      {.id = 901, .timelineId = 90, .pairId = 902, .lane = 1,
       .kind = ChartVisualNoteKind::LongHead, .authoredOrdinal = 0},
      {.id = 903, .timelineId = 91, .pairId = 904, .lane = 1,
       .kind = ChartVisualNoteKind::LongHead, .authoredOrdinal = 1},
      {.id = 904, .timelineId = 92, .pairId = 903, .lane = 1,
       .kind = ChartVisualNoteKind::LongTail, .authoredOrdinal = 2},
      {.id = 905, .timelineId = 93, .pairId = 906, .lane = 1,
       .kind = ChartVisualNoteKind::LongHead, .authoredOrdinal = 3},
      {.id = 906, .timelineId = 94, .pairId = 905, .lane = 1,
       .kind = ChartVisualNoteKind::LongTail, .authoredOrdinal = 4},
      {.id = 907, .timelineId = 95, .pairId = 908, .lane = 1,
       .kind = ChartVisualNoteKind::LongHead, .authoredOrdinal = 5},
      {.id = 908, .timelineId = 96, .pairId = 907, .lane = 1,
       .kind = ChartVisualNoteKind::LongTail, .authoredOrdinal = 6},
      {.id = 909, .timelineId = 97, .lane = 1,
       .kind = ChartVisualNoteKind::Normal, .authoredOrdinal = 7},
      {.id = 910, .timelineId = 98, .lane = 1,
       .kind = ChartVisualNoteKind::Normal, .authoredOrdinal = 8},
      {.id = 902, .timelineId = 97, .pairId = 901, .lane = 1,
       .kind = ChartVisualNoteKind::LongTail, .authoredOrdinal = 9},
  };
  PlayfieldVisualState pastHeadDepthState;
  pastHeadDepthState.clock.visualTimeMicros = 1'000'000;
  const auto pastHeadDepthResult = projection.project(
      pastHeadDepthModel, pastHeadDepthState,
      {.latePoorTimingMicros = 200'000});
  if (pastHeadDepthResult.longNotes.size() != 4 ||
      pastHeadDepthResult.longNotes[0].bodyDepth != 181U ||
      pastHeadDepthResult.longNotes[0].endpointDepth != 182U ||
      pastHeadDepthResult.longNotes[1].bodyDepth != 183U ||
      pastHeadDepthResult.longNotes[1].endpointDepth != 184U ||
      pastHeadDepthResult.longNotes[2].bodyDepth != 185U ||
      pastHeadDepthResult.longNotes[2].endpointDepth != 186U ||
      pastHeadDepthResult.longNotes[3].bodyDepth != 187U ||
      pastHeadDepthResult.longNotes[3].endpointDepth != 188U ||
      pastHeadDepthResult.notes.size() != 2 ||
      pastHeadDepthResult.notes[0].builtInDepth != 189U ||
      pastHeadDepthResult.notes[1].builtInDepth != 190U) {
    std::cerr << "past long heads must not shift live built-in depths\n";
    return EXIT_FAILURE;
  }

  PlayfieldChartVisualModel spanningLongModel;
  spanningLongModel.laneOrder = {1};
  spanningLongModel.timelines = {
      {.id = 70,
       .timeMicros = 0,
       .scrollPosition = -3.0,
       .retainedForProjection = true,
       .authoredOrdinal = 0},
      {.id = 71,
       .timeMicros = 500'000,
       .scrollPosition = 0.0,
       .retainedForProjection = true,
       .authoredOrdinal = 1},
      {.id = 72,
       .timeMicros = 1'000'000,
       .scrollPosition = 3.0,
       .retainedForProjection = true,
       .authoredOrdinal = 2},
  };
  spanningLongModel.notes = {
      {.id = 701,
       .timelineId = 70,
       .pairId = 702,
       .lane = 1,
       .kind = ChartVisualNoteKind::LongHead,
       .longNoteMode = ChartLongNoteMode::LN,
       .authoredOrdinal = 0},
      {.id = 702,
       .timelineId = 72,
       .pairId = 701,
       .lane = 1,
       .kind = ChartVisualNoteKind::LongTail,
       .longNoteMode = ChartLongNoteMode::LN,
       .authoredOrdinal = 1},
  };
  PlayfieldVisualState spanningLongState;
  spanningLongState.clock.visualTimeMicros = 500'000;
  const auto spanningLongResult = projection.project(
      spanningLongModel, spanningLongState,
      {.visibleScrollBefore = 1.0, .visibleScrollAfter = 1.0});
  if (spanningLongResult.longNotes.size() != 1 ||
      spanningLongResult.longNotes[0].headId != 701 ||
      spanningLongResult.longNotes[0].tailId != 702) {
    std::cerr << "long note spanning both viewport bounds was culled\n";
    return EXIT_FAILURE;
  }

  PlayfieldChartVisualModel longStateModel;
  longStateModel.laneOrder = {1};
  longStateModel.timelines = {
      {.id = 80,
       .timeMicros = 0,
       .scrollPosition = 0.0,
       .retainedForProjection = true,
       .authoredOrdinal = 0},
      {.id = 81,
       .timeMicros = 1'000'000,
       .scrollPosition = 1.0,
       .retainedForProjection = true,
       .authoredOrdinal = 1},
  };
  longStateModel.notes = {
      {.id = 801,
       .timelineId = 80,
       .pairId = 802,
       .lane = 1,
       .kind = ChartVisualNoteKind::LongHead,
       .longNoteMode = ChartLongNoteMode::LN,
       .authoredOrdinal = 0},
      {.id = 802,
       .timelineId = 81,
       .pairId = 801,
       .lane = 1,
       .kind = ChartVisualNoteKind::LongTail,
       .longNoteMode = ChartLongNoteMode::LN,
       .authoredOrdinal = 1},
      {.id = 803,
       .timelineId = 80,
       .pairId = 804,
       .lane = 1,
       .kind = ChartVisualNoteKind::LongHead,
       .longNoteMode = ChartLongNoteMode::CN,
       .authoredOrdinal = 2},
      {.id = 804,
       .timelineId = 81,
       .pairId = 803,
       .lane = 1,
       .kind = ChartVisualNoteKind::LongTail,
       .longNoteMode = ChartLongNoteMode::CN,
       .authoredOrdinal = 3},
      {.id = 805,
       .timelineId = 80,
       .pairId = 806,
       .lane = 1,
       .kind = ChartVisualNoteKind::LongHead,
       .longNoteMode = ChartLongNoteMode::CN,
       .authoredOrdinal = 4},
      {.id = 806,
       .timelineId = 81,
       .pairId = 805,
       .lane = 1,
       .kind = ChartVisualNoteKind::LongTail,
       .longNoteMode = ChartLongNoteMode::CN,
       .authoredOrdinal = 5},
  };
  PlayfieldVisualState longState;
  longState.clock.visualTimeMicros = 500'000;
  longState.notes = {
      {.id = 801, .dead = true},
      {.id = 803, .judged = true},
      {.id = 804, .judged = true, .playedTimeMicros = 500'000},
      {.id = 805, .judged = true},
      {.id = 806, .judged = true, .dead = true, .playedTimeMicros = 1'000'000},
  };
  const auto longStateResult =
      projection.project(longStateModel, longState, {});
  // Desired DTO contract: ProjectedLongNoteDescriptor::headDead and
  // ::tailDead preserve death independently from judgement, so a dead-head
  // orphan, an early-release CN tail, and a dead resolved tail do not collapse
  // to the same pair of judged booleans.
  if (longStateResult.longNotes.size() != 3 ||
      !longStateResult.longNotes[0].headJudged ||
      longStateResult.longNotes[0].tailJudged ||
      !longStateResult.longNotes[0].headDead ||
      longStateResult.longNotes[0].tailDead ||
      longStateResult.longNotes[1].mode != ChartLongNoteMode::CN ||
      !longStateResult.longNotes[1].headJudged ||
      !longStateResult.longNotes[1].tailJudged ||
      longStateResult.longNotes[1].headDead ||
      longStateResult.longNotes[1].tailDead ||
      !longStateResult.longNotes[1].tailPlayed ||
      longStateResult.longNotes[1].tailPlayedTimeMicros != 500'000 ||
      !longStateResult.longNotes[1].tailReleasedEarly ||
      longStateResult.longNotes[1].tailMissedWithHead ||
      longStateResult.longNotes[1].tailResolvedAtOrAfterTiming ||
      !longStateResult.longNotes[2].headJudged ||
      !longStateResult.longNotes[2].tailJudged ||
      longStateResult.longNotes[2].headDead ||
      !longStateResult.longNotes[2].tailDead ||
      longStateResult.longNotes[2].tailReleasedEarly ||
      !longStateResult.longNotes[2].tailResolvedAtOrAfterTiming) {
    std::cerr << "long-note dead and resolved state preservation failed\n";
    return EXIT_FAILURE;
  }

  PlayfieldChartVisualModel reverseStopModel;
  reverseStopModel.laneOrder = {1};
  reverseStopModel.timelines = {
      {.id = 90,
       .timeMicros = 0,
       .scrollPosition = 0.0,
       .bpm = 120.0,
       .retainedForProjection = true,
       .authoredOrdinal = 0},
      {.id = 91,
       .timeMicros = 1'000'000,
       .scrollPosition = -1.0,
       .bpm = 120.0,
       .stopMicros = 500'000,
       .retainedForProjection = true,
       .authoredOrdinal = 1},
      {.id = 92,
       .timeMicros = 1'000'000,
       .scrollPosition = -1.0,
       .bpm = 120.0,
       .retainedForProjection = true,
       .authoredOrdinal = 2},
      {.id = 93,
       .timeMicros = 2'000'000,
       .scrollPosition = -2.0,
       .bpm = 120.0,
       .retainedForProjection = true,
       .authoredOrdinal = 3},
  };
  reverseStopModel.notes = {
      {.id = 901,
       .timelineId = 91,
       .lane = 1,
       .kind = ChartVisualNoteKind::Normal,
       .authoredOrdinal = 0},
      {.id = 902,
       .timelineId = 92,
       .lane = 1,
       .kind = ChartVisualNoteKind::Mine,
       .authoredOrdinal = 1},
  };
  PlayfieldVisualState reverseStopState;
  reverseStopState.clock.visualTimeMicros = 1'250'000;
  const auto reverseStopResult = projection.project(
      reverseStopModel, reverseStopState,
      {.visibleScrollBefore = 0.25, .visibleScrollAfter = 0.25});
  if (!closeTo(reverseStopResult.currentScrollPosition, -1.25) ||
      reverseStopResult.timelines.size() != 2 ||
      reverseStopResult.timelines[0].timelineId != 91 ||
      reverseStopResult.timelines[1].timelineId != 92 ||
      !reverseStopResult.notes.empty()) {
    std::cerr
        << "reverse scroll, stop, and passed-note visibility contract failed\n";
    return EXIT_FAILURE;
  }

  // The built-in path must retain its own unbounded traversal plan even when
  // generic skin DTO limits would drop the same rows.  The forward stop tests
  // the previous future row, so the first row beyond the upper boundary is
  // still visited; the next is not.
  PlayfieldChartVisualModel builtInPlanModel;
  builtInPlanModel.laneOrder = {1};
  builtInPlanModel.timelines = {
      {.id = 1000, .timeMicros = 0, .beat = 0.0, .scrollPosition = 0.0,
       .retainedForProjection = true, .authoredOrdinal = 0,
       .retainedOrdinal = 0},
      {.id = 1001, .timeMicros = 100, .beat = 1.0, .scrollPosition = 1.0,
       .retainedForProjection = true, .authoredOrdinal = 1,
       .retainedOrdinal = 1},
      {.id = 1002, .timeMicros = 300, .beat = 2.0, .scrollPosition = 2.0,
       .sectionLine = true, .retainedForProjection = true,
       .authoredOrdinal = 2, .retainedOrdinal = 2},
      {.id = 1003, .timeMicros = 400, .beat = 3.0, .scrollPosition = 3.0,
       .retainedForProjection = true, .authoredOrdinal = 3,
       .retainedOrdinal = 3},
      {.id = 1004, .timeMicros = 500, .beat = 4.0, .scrollPosition = 4.0,
       .retainedForProjection = true, .authoredOrdinal = 4,
       .retainedOrdinal = 4},
      {.id = 1005, .timeMicros = 600, .beat = 5.0, .scrollPosition = 5.0,
       .retainedForProjection = true, .authoredOrdinal = 5,
       .retainedOrdinal = 5},
  };
  builtInPlanModel.notes = {
      {.id = 1110, .timelineId = 1001, .pairId = 1111, .lane = 1,
       .kind = ChartVisualNoteKind::LongHead, .authoredOrdinal = 0},
      {.id = 1102, .timelineId = 1002, .lane = 1,
       .kind = ChartVisualNoteKind::Normal, .authoredOrdinal = 1},
      {.id = 1103, .timelineId = 1003, .lane = 1,
       .kind = ChartVisualNoteKind::Normal, .authoredOrdinal = 2},
      {.id = 1104, .timelineId = 1004, .lane = 1,
       .kind = ChartVisualNoteKind::Normal, .authoredOrdinal = 3},
      {.id = 1105, .timelineId = 1005, .lane = 1,
       .kind = ChartVisualNoteKind::Normal, .authoredOrdinal = 4},
      {.id = 1111, .timelineId = 1005, .pairId = 1110, .lane = 1,
       .kind = ChartVisualNoteKind::LongTail, .authoredOrdinal = 5},
  };
  PlayfieldVisualState builtInPlanState;
  builtInPlanState.clock.visualTimeMicros = 200;
  const auto builtInPlanResult = projection.project(
      builtInPlanModel, builtInPlanState,
      {.maxTimelines = 1,
       .maxNotes = 1,
       .builtInTraversal = BuiltInRendererTraversal{.judgeY = 0.0F,
                                                     .upperBound = 1.5F,
                                                     .rxhs = 1.0F,
                                                     .hispeed = 1.25F}});
  if (builtInPlanResult.builtInPlan.traversedTimelineOrdinals !=
          std::vector<std::uint32_t>({0, 1, 2, 3, 4}) ||
      builtInPlanResult.builtInPlan.nextStartRetainedOrdinal != 1U ||
      builtInPlanResult.builtInPlan.entries.size() != 5U ||
      builtInPlanResult.builtInPlan.entries[0].kind !=
          BuiltInRendererPlanEntryKind::SectionLine ||
      builtInPlanResult.builtInPlan.entries[1].kind !=
          BuiltInRendererPlanEntryKind::Note ||
      builtInPlanResult.builtInPlan.entries[3].descriptorIndex != 2U ||
      builtInPlanResult.builtInPlan.entries[4].kind !=
          BuiltInRendererPlanEntryKind::LongNote ||
      !builtInPlanResult.builtInPlan.entries[4].tailAtUpperBound ||
      builtInPlanResult.builtInPlan.entries[4].renderY != -1.0F ||
      builtInPlanResult.builtInPlan.entries[4].tailRenderY != 1.5F ||
      !builtInPlanResult.builtInTraversal ||
      builtInPlanResult.builtInTraversal->hispeed != 1.25F) {
    std::cerr << "built-in plan must preserve bounded traversal independently "
                 "of skin DTO limits and retain its renderer hispeed\n";
    return EXIT_FAILURE;
  }
  // A missed/dead head inside the late-POOR window must retain its live
  // body's lower-bound anchor, just as the mutable renderer's orphan path
  // does. A live or merely played head keeps the authored traversal position.
  for (const auto mode : {ChartLongNoteMode::LN, ChartLongNoteMode::CN,
                          ChartLongNoteMode::HCN}) {
    auto deadHeadModel = builtInPlanModel;
    deadHeadModel.notes.front().longNoteMode = mode;
    deadHeadModel.notes.back().longNoteMode = mode;
    // The projection index retains pointers into this immutable model.
    PlayfieldProjection deadHeadProjection;
    PlayfieldProjectionRequest request{
        .latePoorTimingMicros = 150,
        .builtInTraversal = BuiltInRendererTraversal{
            .judgeY = 0.0F, .upperBound = 1.5F, .rxhs = 1.0F}};
    auto liveState = builtInPlanState;
    const auto live = deadHeadProjection.project(deadHeadModel, liveState, request);
    if (live.builtInPlan.entries.empty()) {
      std::cerr << "fixture must retain a live LN plan entry\n";
      return EXIT_FAILURE;
    }
    const auto &liveEntry = live.builtInPlan.entries.back();
    if (liveEntry.kind != BuiltInRendererPlanEntryKind::LongNote ||
        liveEntry.renderY == request.builtInTraversal->lowerBound) {
      std::cerr << "fixture must retain a live LN head inside the judgement window\n";
      return EXIT_FAILURE;
    }
    liveState.notes = {{.id = 1110, .judged = true, .dead = true,
                        .playedTimeMicros = 150}};
    const auto missed = deadHeadProjection.project(deadHeadModel, liveState, request);
    if (missed.builtInPlan.entries.empty() ||
        missed.builtInPlan.longNotes.empty()) {
      std::cerr << "dead LN heads must retain their body plan\n";
      return EXIT_FAILURE;
    }
    const auto &missedEntry = missed.builtInPlan.entries.back();
    if (missedEntry.renderY != request.builtInTraversal->lowerBound ||
        missedEntry.tailRenderY != liveEntry.tailRenderY ||
        !missed.builtInPlan.longNotes.back().headDead) {
      std::cerr << "dead LN heads must anchor retained bodies at the lower bound\n";
      return EXIT_FAILURE;
    }
    liveState.notes.front().dead = false;
    const auto played = deadHeadProjection.project(deadHeadModel, liveState, request);
    if (played.builtInPlan.entries.empty() ||
        played.builtInPlan.entries.back().renderY != liveEntry.renderY) {
      std::cerr << "played live LN heads must retain their traversal geometry\n";
      return EXIT_FAILURE;
    }
  }

  const auto repeatedBuiltInPlanResult = projection.project(
      builtInPlanModel, builtInPlanState,
      {.builtInTraversal = BuiltInRendererTraversal{
           .judgeY = 0.0F,
           .upperBound = 1.5F,
           .rxhs = 1.0F,
           .startRetainedOrdinal =
               builtInPlanResult.builtInPlan.nextStartRetainedOrdinal}});
  if (repeatedBuiltInPlanResult.builtInPlan.traversedTimelineOrdinals !=
          std::vector<std::uint32_t>({1, 2, 3, 4}) ||
      repeatedBuiltInPlanResult.builtInPlan.nextStartRetainedOrdinal != 1U) {
    std::cerr << "built-in plan must preserve the renderer-owned cursor "
                 "across frames\n";
    return EXIT_FAILURE;
  }

  // A later immutable frame starts from the renderer-owned cursor.  Its LN
  // head is deliberately before that cursor while the tail remains ahead of
  // the visual clock, so the plan must retain the spanning body with a
  // lower-bound head.  BMSRenderer consumes the resulting entry directly;
  // this guards against reintroducing a head-traversed-only draw condition.
  PlayfieldVisualState laterBuiltInPlanState = builtInPlanState;
  laterBuiltInPlanState.clock.visualTimeMicros = 300;
  const auto laterBuiltInPlanResult = projection.project(
      builtInPlanModel, laterBuiltInPlanState,
      {.latePoorTimingMicros = 0,
       .builtInTraversal = BuiltInRendererTraversal{
           .lowerBound = -1.0F,
           .judgeY = 0.0F,
           .upperBound = 1.5F,
           .rxhs = 1.0F,
           .startRetainedOrdinal =
               builtInPlanResult.builtInPlan.nextStartRetainedOrdinal}});
  if (laterBuiltInPlanResult.builtInPlan.traversedTimelineOrdinals.empty() ||
      laterBuiltInPlanResult.builtInPlan.traversedTimelineOrdinals.front() !=
          1U ||
      laterBuiltInPlanResult.builtInPlan.longNotes.size() != 1U ||
      laterBuiltInPlanResult.builtInPlan.longNotes.front().headId != 1110U ||
      laterBuiltInPlanResult.builtInPlan.entries.empty() ||
      laterBuiltInPlanResult.builtInPlan.entries.back().kind !=
          BuiltInRendererPlanEntryKind::LongNote ||
      laterBuiltInPlanResult.builtInPlan.entries.back().renderY != -1.0F) {
    std::cerr << "cursor-advanced built-in plan must retain a spanning "
                 "long-note body\n";
    return EXIT_FAILURE;
  }

  // Equal-time future rows make the legacy incremental denominator zero. The
  // NaN row itself is visited, then the prior-row comparison halts before the
  // next row; the plan must retain that nonfinite Y rather than recomputing an
  // absolute scroll delta in BMSRenderer.
  PlayfieldChartVisualModel nonfinitePlanModel;
  nonfinitePlanModel.laneOrder = {1};
  nonfinitePlanModel.timelines = {
      {.id = 1200, .timeMicros = 0, .beat = 0.0, .scrollPosition = 0.0,
       .retainedForProjection = true, .authoredOrdinal = 0,
       .retainedOrdinal = 0},
      {.id = 1201, .timeMicros = 100, .beat = 1.0, .scrollPosition = 1.0,
       .retainedForProjection = true, .authoredOrdinal = 1,
       .retainedOrdinal = 1},
      {.id = 1202, .timeMicros = 100, .beat = 2.0, .scrollPosition = 2.0,
       .retainedForProjection = true, .authoredOrdinal = 2,
       .retainedOrdinal = 2},
      {.id = 1203, .timeMicros = 200, .beat = 3.0, .scrollPosition = 3.0,
       .retainedForProjection = true, .authoredOrdinal = 3,
       .retainedOrdinal = 3},
  };
  nonfinitePlanModel.notes = {
      {.id = 1210, .timelineId = 1202, .lane = 1,
       .kind = ChartVisualNoteKind::Normal, .authoredOrdinal = 0},
  };
  PlayfieldVisualState nonfinitePlanState;
  nonfinitePlanState.clock.visualTimeMicros = 100;
  const auto nonfinitePlanResult = projection.project(
      nonfinitePlanModel, nonfinitePlanState,
      {.builtInTraversal = BuiltInRendererTraversal{
           .judgeY = 0.0F, .upperBound = 10.0F, .rxhs = 1.0F}});
  if (nonfinitePlanResult.builtInPlan.traversedTimelineOrdinals !=
          std::vector<std::uint32_t>({0, 1, 2}) ||
      nonfinitePlanResult.builtInPlan.entries.size() != 1U ||
      std::isfinite(nonfinitePlanResult.builtInPlan.entries[0].renderY)) {
    std::cerr << "built-in plan must freeze equal-time nonfinite traversal\n";
    return EXIT_FAILURE;
  }

  // A selected skin must use that exact forward traversal too.  Its note
  // projection is scaled into the skin's lane geometry later, but an
  // equal-time row that has no finite built-in position must not be drawn as
  // an ordinary scroll-position delta.
  const auto nonfiniteSkinResult = projection.project(
      nonfinitePlanModel, nonfinitePlanState,
      {.buildBuiltInPlan = false,
       .builtInTraversal = BuiltInRendererTraversal{.judgeY = 0.0F,
                                                     .upperBound = 10.0F,
                                                     .rxhs = 1.0F,
                                                     .hispeed = 1.0F}});
  if (!nonfiniteSkinResult.notes.empty() ||
      !adaptPlayfieldProjectionForSkin(nonfiniteSkinResult).notes.empty()) {
    std::cerr << "skin projection must share the built-in forward traversal "
                 "for equal-time gimmick rows\n";
    return EXIT_FAILURE;
  }

  // A selected skin consumes the generic skin DTOs, not BMSRenderer's
  // compatibility plan.  It must retain those DTOs while omitting the
  // otherwise duplicate built-in traversal work.
  const auto skinOnlyResult = projection.project(
      builtInPlanModel, builtInPlanState,
      {.maxTimelines = 1,
       .maxNotes = 1,
       .buildBuiltInPlan = false,
       .builtInTraversal = BuiltInRendererTraversal{.judgeY = 0.0F,
                                                     .upperBound = 1.5F,
                                                     .rxhs = 1.0F,
                                                     .hispeed = 1.25F}});
  if (skinOnlyResult.notes.size() != builtInPlanResult.notes.size() ||
      skinOnlyResult.longNotes.size() != builtInPlanResult.longNotes.size() ||
      skinOnlyResult.lines.size() != builtInPlanResult.lines.size() ||
      (!skinOnlyResult.notes.empty() &&
       skinOnlyResult.notes.front().noteId !=
           builtInPlanResult.notes.front().noteId) ||
      !skinOnlyResult.builtInPlan.traversedTimelineOrdinals.empty() ||
      !skinOnlyResult.builtInPlan.entries.empty()) {
    std::cerr << "skin-only projection must preserve visible DTOs without "
                 "building the unused built-in plan\n";
    return EXIT_FAILURE;
  }

  const auto hidden = projection.project(
      builtInPlanModel, builtInPlanState,
      {.hideNotes = true,
       .builtInTraversal = BuiltInRendererTraversal{.judgeY = 0.0F,
           .upperBound = 1.5F, .rxhs = 1.0F, .hispeed = 1.25F}});
  if (!hidden.notes.empty() || !hidden.longNotes.empty() ||
      !hidden.builtInPlan.notes.empty() || !hidden.builtInPlan.longNotes.empty() ||
      hidden.lines.size() != builtInPlanResult.lines.size() ||
      hidden.builtInPlan.traversedTimelineOrdinals.empty()) {
    std::cerr << "hidden notes must preserve lane lines and timeline traversal\n";
    return EXIT_FAILURE;
  }

  return EXIT_SUCCESS;
}
