#pragma once

#include <algorithm>
#include <cstddef>
#include <vector>

namespace chart_viewer_layout {

struct MeasureLayout {
  int measureIndex = 0;
  int column = 0;
  float x = 0.0f;
  float y = 0.0f;
  float height = 0.0f;
  double beatStart = 0.0;
  double scale = 1.0;

  [[nodiscard]] float yAtBeat(double beat) const {
    const double local = scale <= 0 ? 0.0 : std::clamp((beat - beatStart) / scale, 0.0, 1.0);
    return y + height - static_cast<float>(local) * height;
  }

  [[nodiscard]] double beatAtY(float contentY) const {
    const double local = std::clamp(
        static_cast<double>(y + height - contentY) / static_cast<double>(height), 0.0, 1.0);
    return beatStart + scale * local;
  }
};

struct ColumnLayout {
  float x = 0.0f;
  float yTop = 0.0f;
  float yBottom = 0.0f;
};

struct Geometry {
  float left;
  float width;
  float availableHeight;
  float baseMeasureHeight;
  float topPadding;
  float bottomPadding;
};

struct Extent {
  double totalBeats;
  float height;
};

inline Extent layoutColumns(const Geometry &geometry, std::size_t count,
                            const auto &scaleAt, std::vector<MeasureLayout> &measures,
                            std::vector<ColumnLayout> &columns) {
  measures.clear();
  columns.clear();
  measures.reserve(count);
  double beat = 0.0;
  float tallest = geometry.availableHeight;
  for (std::size_t first = 0; first < count;) {
    const auto column = static_cast<int>(columns.size());
    const auto x = geometry.left + static_cast<float>(column) * geometry.width;
    float groupHeight = 0.0f;
    while (measures.size() < count) {
      const auto index = measures.size();
      const double scale = scaleAt(index);
      const float height = std::max(
          22.0f, geometry.baseMeasureHeight * static_cast<float>(std::max(0.05, scale)));
      if (index > first && groupHeight + height > geometry.availableHeight) break;
      measures.push_back({static_cast<int>(index), column, x, 0.0f, height, beat, scale});
      groupHeight += height;
      beat += scale;
    }
    // A single measure can exceed the viewport. Keep its top reachable and
    // use its full height when clamping scroll, without changing column breaks.
    const float height = std::max(geometry.availableHeight, groupHeight);
    tallest = std::max(tallest, height);
    const float bottom = geometry.topPadding + height;
    float y = bottom;
    for (; first < measures.size(); ++first) {
      y -= measures[first].height;
      measures[first].y = y;
    }
    columns.push_back({x, y, bottom});
  }
  return {beat, geometry.topPadding + tallest + geometry.bottomPadding};
}
} // namespace chart_viewer_layout
