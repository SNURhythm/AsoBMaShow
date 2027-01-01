#include "scene/ChartViewerNoteGeometry.h"
#include "scene/ChartViewerLayout.h"

#include <cmath>
#include <cstddef>
#include <iostream>

namespace {

bool near(float actual, float expected) {
  return std::fabs(actual - expected) < 0.0001F;
}

} // namespace

int main() {
  using namespace chart_viewer_note_geometry;
  int failures = 0;
  const auto check = [&](bool value, const char *label) {
    if (!value) {
      std::cerr << "FAIL: " << label << '\n';
      ++failures;
    }
  };

  std::vector<chart_viewer_layout::MeasureLayout> measures;
  std::vector<chart_viewer_layout::ColumnLayout> columns;
  for (float viewport : {600.0f, 450.0f, 1480.0f}) {
    const auto extent = chart_viewer_layout::layoutColumns(
        {80, 300, viewport - 40, 272 * 5, 16, 24}, 1, [](std::size_t) { return 1.0; },
        measures, columns);
    check(measures.size() == 1 && columns.size() == 1 &&
              near(extent.height, std::max(1400.0f, viewport)),
          "5x zoom scroll includes the full measure and its padding after resize");
    const auto &measure = measures.front();
    for (const double beat : {0.0, 0.75, 1.0}) {
      const float y = measure.yAtBeat(beat);
      const float scroll = std::clamp(y - viewport / 2, 0.0f, extent.height - viewport);
      const float tap = y - scroll;
      check(tap >= 0 && tap <= viewport && measure.beatAtY(tap + scroll) == beat,
            "first, fourth and final beat positions can be tapped after scrolling");
    }
  }
  for (const float zoom : {0.5f, 1.0f, 5.0f}) {
    const auto scale = [](std::size_t index) {
      return index % 3 == 0 ? 0.7 : (index % 3 == 1 ? 1.0 / 3 : 1.25);
    };
    std::size_t calls = 0;
    const auto extent = chart_viewer_layout::layoutColumns(
        {80, 300, 460, 272 * zoom, 16, 24}, 1000,
        [&](std::size_t index) { ++calls; return scale(index); }, measures, columns);
    check(columns.size() > 1 && measures.size() == 1000 && calls < 2000,
          "zooming across many columns only visits each measure and column break once");
    double beatStart = 0;
    for (std::size_t i = 0; i < measures.size(); ++i) {
      const auto &measure = measures[i];
      check(measure.beatStart == beatStart && measure.y >= 0 &&
                measure.y + measure.height <= extent.height,
            "fractional measures retain their original cumulative beat and fit the scroll range");
      const double interior = beatStart + scale(i) / 2;
      check(std::abs(measure.beatAtY(measure.yAtBeat(interior)) - interior) < 0.000001,
            "drawn and selected beat agree after regrouping fractional measures");
      beatStart += scale(i);
    }
    check(extent.totalBeats == beatStart, "final beat uses the original addition order");
  }

  const auto normal =
      invisibleNoteRectangles(10.0F, 20.0F, 8.0F, 6.0F,
                              6.0F * kInvisibleNoteBorderHeightRatio, false);
  check(normal.count == 4,
        "a normal invisible note produces four border rectangles");
  check(near(normal.rectangles[0].height, 0.9F),
        "the chart-viewer invisible-note border uses the thicker ratio");
  bool centerCovered = false;
  for (std::size_t i = 0; i < normal.count; ++i) {
    const auto &rectangle = normal.rectangles[i];
    centerCovered =
        centerCovered ||
        (14.0F > rectangle.x &&
         14.0F < rectangle.x + rectangle.width &&
         23.0F > rectangle.y &&
         23.0F < rectangle.y + rectangle.height);
  }
  check(!centerCovered, "a normal invisible note leaves its center empty");

  const auto longNote =
      invisibleNoteRectangles(10.0F, 20.0F, 8.0F, 6.0F,
                              6.0F * kInvisibleNoteBorderHeightRatio, true);
  check(longNote.count == 1,
        "an invisible long note produces one solid rectangle");
  check(near(longNote.rectangles[0].x, 10.0F) &&
            near(longNote.rectangles[0].y, 20.0F) &&
            near(longNote.rectangles[0].width, 8.0F) &&
            near(longNote.rectangles[0].height, 6.0F),
        "the invisible long-note rectangle covers the full marker");

  const auto narrow =
      invisibleNoteRectangles(0.0F, 0.0F, 0.5F, 6.0F,
                              6.0F * kInvisibleNoteBorderHeightRatio, false);
  check(narrow.count == 4,
        "a narrow normal invisible note retains four border rectangles");
  check(near(narrow.rectangles[0].height, 0.25F) &&
            near(narrow.rectangles[2].width, 0.25F),
        "outline thickness is clamped to half the marker width");

  return failures == 0 ? 0 : 1;
}
