#pragma once

#include "SimpleBatchRenderer.h"
#include "../scene/ResultGaugeHistory.h"
#include "../view/AppTheme.h"

namespace rendering {

inline void drawResultGaugeGraphPrimitive(
    rendering::SimpleBatchRenderer &batch,
    const result_gauge_history::ResultGaugeGraph &graph, float x, float y,
    float w, float h) {
  batch.addRect(x, y, w, h, app_theme::resultPanelSubtle().toABGR());

  const float padding = 8.0f;
  const float graphX = x + padding;
  const float graphY = y + padding;
  const float graphW = std::max(1.0f, w - padding * 2.0f);
  const float graphH = std::max(1.0f, h - padding * 2.0f);
  const auto pointX = [graphX, graphW](const auto &point) {
    return graphX + point.normalizedX * graphW;
  };
  const auto pointY = [graphY, graphH](const auto &point) {
    return graphY + point.normalizedY * graphH;
  };

  const uint32_t guideColor = app_theme::hairlineSubtle().toABGR();
  const float guide80Y = graphY + graph.geometry.guide80Y * graphH;
  const float guide30Y = graphY + graph.geometry.guide30Y * graphH;
  batch.addLine(graphX, guide80Y, graphX + graphW, guide80Y, 1.0F,
                guideColor);
  batch.addLine(graphX, guide30Y, graphX + graphW, guide30Y, 1.0F,
                guideColor);

  graph.geometry.forEachSegment(static_cast<std::size_t>(graphW),
      [&](const auto &from, const auto &to) {
        batch.addLine(pointX(from), pointY(from), pointX(to), pointY(to), 3.0F,
                      to.color.toABGR());
      });

  const float markerRadius = graph.geometry.segmentCount() == 0 ? 3.5F : 2.5F;
  for (const auto index : graph.geometry.markerIndices) {
    const auto &marker = graph.geometry.points[index];
    batch.addCircle(pointX(marker), pointY(marker), markerRadius,
                    marker.color.toABGR());
  }
}

} // namespace rendering
