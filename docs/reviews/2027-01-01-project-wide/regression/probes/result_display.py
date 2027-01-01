"""Inspect an ambiguous IR job, completion feedback and sparse gauge graph geometry."""
from review_probe import ROOT, original, run_probe

unit = "tests/ir_result_presentation_tests.cpp"
fixture = (ROOT / unit).read_text().split("int main() {")[0]
driver = fixture + r"""
int main() {
  for (const auto code : {"malformed_response", "ambiguous_partial_import", "missing_api_key"}) {
    auto input = baseInput();
    input.snapshot.found = true;
    input.snapshot.rowId = 42;
    input.snapshot.state = ir::IrOutboxState::BlockedConfiguration;
    input.snapshot.errorCode = code;
    input.snapshot.diagnostic = "job result pending";
    const auto view = ir::makeIrResultPresentation(std::move(input));
    std::cout << "job=" << code << " requiresAuth="
              << (view.state == ir::IrResultState::AuthenticationRequired)
              << " notice=" << view.detailText << std::endl;
  }
}
"""
run_probe("ir_result_presentation_tests", unit, driver)

unit = "tests/ir_uploads_controller_tests.cpp"
fixture = (ROOT / unit).read_text().split("int main(")[0]
test = fixture.split("void testSelectionSnapshotLockAndFinalSummary() {")[1]
driver = fixture + "\nint main() {" + test[:test.index("  controller.replaceCandidates({candidate(3)")] + r"""
  std::cout << "summary before=" << controller.statusText();
  controller.replaceCandidates({candidate(3), candidate(4)});
  std::cout << " afterEmpty=" << controller.statusText().empty() << std::endl;
  return failures != 0;
}
"""
run_probe("ir_uploads_controller_tests", unit, driver)

header = "src/scene/ResultGaugeHistory.h"
for old in (True, False):
    definition = original(header) if old else (ROOT / header).read_text()
    definition = definition.removeprefix("#pragma once").replace('"../', '"').replace('"play/', '"scene/play/')
    driver = definition + r"""
#include <iostream>
int main() {
  ResultGaugeSeries series;
  for (int i = 0; i < 50000; ++i) {
    series.points.push_back(i == 49999 ? 100.0F : 50.0F);
    series.points.push_back(std::nullopt);
  }
  const auto graph = result_gauge_history::graphFor(std::span(&series, 1), 0);
  if (!graph) return 1;
  const auto count = graph->geometry.MARKERS.size();
  std::cout << "markers=" << count << " vertexBytes=" << count * 21 * 16
            << " indexBytes=" << count * 60 * 2 << std::endl;
}
"""
    driver = driver.replace("MARKERS", "markers" if old else "markerIndices")
    files = (header, "src/scene/ResultGaugeHistory.cpp") if old else ()
    print("old graph" if old else "current graph", flush=True)
    run_probe("result_gauge_history_tests", "tests/result_gauge_history_tests.cpp", driver, baseline=files)
