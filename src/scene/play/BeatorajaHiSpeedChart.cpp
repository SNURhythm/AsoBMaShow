#include "BeatorajaHiSpeedChart.h"

#include "BeatorajaMainBpm.h"

namespace gameplay_hispeed {

ChartBpmSummary summarizeChartBpm(const bms_parser::Chart &chart) {
  return calculateChartBpm(chart, chart.Meta.LnMode).hispeed;
}

} // namespace gameplay_hispeed
