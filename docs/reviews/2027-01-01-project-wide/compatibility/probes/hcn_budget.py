"""Test a bounded HCN capacity estimate on the audit's original 7-lane fixture."""
from pathlib import Path
import re
from tempfile import TemporaryDirectory

from run import runner

BASE = runner.ROOT / "src/replay"
EXTRA = r"""
  // Add a conservative allowance for the authored HCN holds, capped by the
  // existing work budget. Only the scratch class uses this estimate.
  if (*selectedRuleset == GameplayRuleset::Beatoraja) {
    for (auto id : definition.hellChargeHeads()) {
      const auto &head = definition.note(id);
      if (head.pairId >= definition.noteCount()) continue;
      const auto length = chart_timing::subtract(
          definition.note(head.pairId).timingMicros, head.timingMicros);
      if (length <= 0) continue;
      const auto allowance = static_cast<std::size_t>(length / 200'000 + 1);
      capacity += std::min(eventBudget - capacity, allowance);
    }
  }
"""
OBSERVATION = r"""
  replay::BeatorajaReplayCodec codec;
  const auto raw = codec.encodeChart(doc, result->playedAtUnixMillis, diagnostic);
  if (!raw) throw std::runtime_error(diagnostic);
  const auto decoded = codec.decode(*raw, {.stageKeyModes = {7}});
  if (!decoded.chart || *decoded.chart != doc) throw std::runtime_error("BRD round trip");
  const auto baseline = replay::ReplayPlaybackMaterializer::materializeForConsumers(
      *decoded.chart, *result, chart);
  const auto sized = replay::SizedMaterializer::materializeForConsumers(*decoded.chart, *result, chart);
  const auto limited = replay::SizedMaterializer::materializeForConsumers(*decoded.chart, *result, chart, 4096);
  const auto count = result->adoptedGaugeHistory.size();
  const auto same = sized.judgedResult && sized.judgedResult->adoptedGaugeHistory == result->adoptedGaugeHistory;
  std::cout << "HCN seconds=" << (last-first) / 1e6 << " history=" << count
            << " baseline=" << baseline.playable() << " sized=" << sized.playable()
            << " same-history=" << same << " matched=" << sized.matched()
            << " capped4096=" << limited.playable()
            << " EX=" << (sized.judgedResult ? sized.judgedResult->score.score : -1) << std::endl;
  if (!same || !sized.matched() || !sized.playable() || *decoded.chart != doc ||
      (count > 4096 && limited.playable()))
    throw std::runtime_error("review bounded sizing assumptions");
}

int main() {
  for (auto length : {1'000'000LL, 116'600'000LL, 116'800'000LL, 117'000'000LL, 120'000'000LL})
    compare("7-hcn", GameplayRuleset::Beatoraja, length);
}
"""


def source():
    fixture = (Path(__file__).resolve().parents[2] / "probes/judge_replay.cpp").read_text()
    fixture = fixture[:fixture.index("  const auto loaded = replay::ReplayPlaybackMaterializer")]
    fixture = fixture.replace("GameplayRuleset ruleset) {", "GameplayRuleset ruleset, long long length) {")
    fixture = fixture.replace("dense ? 121'000'000", "dense ? first + length")
    body = (BASE / "ReplayPlaybackMaterializer.cpp").read_text()
    header = (BASE / "ReplayPlaybackMaterializer.h").read_text()
    declaration = header[header.index("class ReplayPlaybackMaterializer {"):header.rindex("} // namespace replay")]
    body = body.replace("const std::size_t capacity =", "std::size_t capacity =")
    marker = "  const AssistClearMark assistClearMark ="
    if body.count(marker) != 1:
        raise ValueError("Check the capacity calculation in this revision.")
    body = body.replace(marker, EXTRA + marker)
    body = re.sub(r'^#include "([^"]+)"', lambda m: '#include "src/replay/' + m[1] + '"',
                  body, flags=re.MULTILINE)
    body = body.replace("ReplayPlaybackMaterializer::", "SizedMaterializer::")
    declaration = declaration.replace("class ReplayPlaybackMaterializer", "class SizedMaterializer")
    preamble = '#include "replay/ReplayPlaybackMaterializer.h"\nnamespace replay {\n' + declaration + '}\n'
    return preamble + body + "\n" + fixture + OBSERVATION


if __name__ == "__main__":
    with TemporaryDirectory(prefix="hcn-budget-") as temp:
        runner.HERE = Path(temp)
        (runner.HERE / "hcn_budget.cpp").write_text(source())
        runner.observe("hcn_budget", runner.HERE)
