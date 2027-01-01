#pragma once

#include "../bms_parser.hpp"

namespace chart_viewer_notes {
// BMS stores mines in the ordinary slot. bmson exposes effective mines in
// a separate slot, after the parser has removed note and hold conflicts.
inline const bms_parser::Note *visibleLaneNote(
    const bms_parser::TimeLine &timeline, int lane) {
  if (lane < 0) return nullptr;
  const auto index = static_cast<std::size_t>(lane);
  if (index < timeline.Notes.size() && timeline.Notes[index])
    return timeline.Notes[index];
  if (index >= timeline.LandmineNotes.size()) return nullptr;
  const auto *mine = timeline.LandmineNotes[index];
  return mine && mine->Lane == lane && mine->Timeline == &timeline ? mine : nullptr;
}
} // namespace chart_viewer_notes
