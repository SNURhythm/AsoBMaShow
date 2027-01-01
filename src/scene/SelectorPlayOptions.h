#pragma once

#include "../AppSettings.h"
#include "../AssistOptionUtils.h"
#include "../CourseConstraintUtils.h"

namespace selector_play_options {

// Only adjust the displayed selection. Profile choices still belong to songs.
template <class Selection>
void applyCourse(Selection &selection, const CourseConstraintSettings &constraints) {
  selection.doublePlayLocked = coursePlayOptionLocksSelection(constraints);
  selection.playOption = coursePlayOptionsForConstraints(
      selection.playOption, "NORMAL", false, constraints).player1;
  if (constraints.rules.longNoteMode != CourseLongNoteMode::Unspecified) {
    selection.longNoteMode = long_note_mode::idFromValue(
        courseLongNoteModeToChartMetaValue(constraints.rules.longNoteMode),
        AppSettings::kDefaultLnMode);
    selection.longNoteModeLocked = true;
  }
  selection.assistOption = assist_options::kOff;
  selection.assistOptionLocked = true;
  selection.scrollSpeedLocked = constraints.rules.noSpeed;
}

inline bool allowed(const std::string &option, const CourseConstraintSettings &constraints) {
  return coursePlayOptionsForConstraints(option, "NORMAL", false, constraints).player1 ==
         play_options::normalizePlayOption(option);
}

template <class Selection>
void applyChart(Selection &selection, const bms_parser::ChartMeta &meta) {
  selection.chartBpm = std::pair{meta.MinBpm, meta.MaxBpm};
  const int mode = normalizeChartLongNoteModeValue(meta.LnMode);
  if (mode > 0) {
    selection.longNoteMode = long_note_mode::idFromValue(mode, AppSettings::kDefaultLnMode);
    selection.longNoteModeLocked = true;
  }
}

} // namespace selector_play_options
