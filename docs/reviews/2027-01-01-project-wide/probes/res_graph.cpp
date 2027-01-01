#include "scene/ResultGaugeHistory.h"
#include <iostream>

int main() {
  for (int prefix : {78, 79}) {
    ResultGaugeSeries series;
    series.points.assign(prefix, 20.0F);
    series.points.emplace_back(std::nullopt);
    series.points.emplace_back(95.0F);
    const auto graph = result_gauge_history::graphFor(std::span(&series, 1), 0);
    if (!graph) return 2;
    const auto &g = graph->geometry;
    std::cout << "present=" << prefix + 1
              << " strips=" << g.strips.size()
              << " final index=" << g.strips.back().points.back().index
              << " final value=" << g.strips.back().points.back().value
              << " last segment index=" << g.segments.back().to.index
              << " last marker index=" << g.markers.back().index << '\n';
  }
  ResultGaugeSeries series;
  series.points.assign(100'000, 50.0F);
  const auto graph = result_gauge_history::graphFor(std::span(&series, 1), 0);
  if (!graph) return 3;
  const auto &g = graph->geometry;
  using Point = result_gauge_history::ResultGaugeGraphPoint;
  using Segment = result_gauge_history::ResultGaugeGraphSegment;
  std::cout << "point bytes=" << sizeof(Point)
            << " segment bytes=" << sizeof(Segment)
            << " strip count=" << g.strips.size()
            << " strip reserved bytes=" << g.strips.front().points.capacity() * sizeof(Point)
            << " segments=" << g.segments.size()
            << " segment reserved bytes=" << g.segments.capacity() * sizeof(Segment)
            << " markers=" << g.markers.size()
            << " marker reserved bytes=" << g.markers.capacity() * sizeof(Point) << '\n';
}
