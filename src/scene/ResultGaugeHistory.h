#pragma once

#include "../rendering/Color.h"
#include "play/GameplayScoreState.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <vector>

struct ResultGaugeSeries {
  std::vector<std::optional<float>> points;
  std::optional<std::string> label;
  std::optional<int> clearRank;
  float maximum = 100.0F;

  bool operator==(const ResultGaugeSeries &) const = default;
};

namespace result_gauge_history {

struct ResultGaugeGraphPoint {
  std::size_t index = 0;
  float normalizedX = 0.0F;
  float normalizedY = 0.0F;
  float value = 0.0F;
  Color color;
};

struct ResultGaugeGraphGeometry {
  // Original sample indices encode every gap without copying adjacent points.
  std::vector<ResultGaugeGraphPoint> points;
  std::vector<std::size_t> markerIndices;
  std::size_t stripCount = 0;
  float guide80Y = 0.2F;
  float guide30Y = 0.7F;

  [[nodiscard]] std::size_t segmentCount() const { return points.size() - stripCount; }

  template <class Emit>
  void forEachSegment(std::size_t columns, Emit emit) const {
    columns = std::max<std::size_t>(1, columns);
    const auto column = [&](std::size_t i) {
      return std::min(columns - 1, static_cast<std::size_t>(points[i].normalizedX * columns));
    };
    std::size_t previous = 0;
    const auto connect = [&](std::size_t i) {
      if (i > previous) emit(points[previous], points[i]);
      previous = i;
    };
    for (std::size_t first = 0; first < points.size();) {
      if (first && points[first - 1].index + 1 != points[first].index)
        previous = first;
      connect(first);
      const auto x = column(first);
      auto low = first, high = first, end = first + 1;
      while (end < points.size() && points[end - 1].index + 1 == points[end].index &&
             column(end) == x) {
        if (points[end].value < points[low].value) low = end;
        if (points[end].value > points[high].value) high = end;
        ++end;
      }
      if (end - first <= 4) {
        for (auto i = first + 1; i < end; ++i) connect(i);
      } else {
        // Preserve both extrema in time order, including a brief peak or
        // failure between equal endpoints in the same screen column.
        connect(std::min(low, high));
        connect(std::max(low, high));
        connect(end - 1);
      }
      first = end;
    }
  }
};

struct ResultGaugeGraphLabel {
  std::string text;
  Color background;
};

struct ResultGaugeGraph {
  std::size_t seriesIndex = 0;
  ResultGaugeGraphGeometry geometry;
  std::optional<ResultGaugeGraphLabel> label;
};

[[nodiscard]] std::vector<ResultGaugeSeries>
seriesFor(const GameplayScoreState &state);

[[nodiscard]] std::size_t
nextSeriesIndex(std::span<const ResultGaugeSeries> series,
                std::size_t current);

[[nodiscard]] bool hasPresentPoints(const ResultGaugeSeries &series) noexcept;

[[nodiscard]] std::optional<ResultGaugeGraph>
graphFor(std::span<const ResultGaugeSeries> series, std::size_t selectedIndex);

} // namespace result_gauge_history
