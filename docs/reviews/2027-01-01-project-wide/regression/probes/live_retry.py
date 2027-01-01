"""Compare retrying the active chart with and without a successful score save."""
from review_probe import BUILD, ROOT, original, replace, run_probe


def before():
    method = original("src/scene/ResultScene.cpp").split("void ResultScene::startRetry(bool samePattern) {")[1]
    source = method[method.index("  ReplayData retrySource;"):method.index("  if (local->practiceOptions.enabled)")]
    parse = method[method.index("        std::atomic_bool parseCancelled = false;"):method.index("        StartOptions options;")]
    media = method[method.index("        context.jukebox.stop();"):method.index("        if (ownedRetryChart != nullptr)")]
    # On this path an owned chart already has its layout applied. The option copy and
    # scene presentation between these sections do not alter chart or media selection.
    return """
bool SavedRetryFixture::before(bool samePattern) {
  auto *local = &result;
  const auto retryPracticeSession = nullptr;
""" + source + """
  context.jukebox.stop();
  return ![&]() {
""" + parse + media + """
    launched = std::move(ownedRetryChart);
    return false;
  }();
}
"""


MAIN = r"""
int main() {
  const std::filesystem::path path = std::filesystem::current_path() / "live.bms";
  std::ofstream(path) << "#PLAYER 1\n#BPM 120\n#WAV01 hit.wav\n#00011:01\n";
  std::atomic_bool cancelled{false};
  for (bool after : {false, true}) {
    for (bool durable : {false, true}) {
      for (bool fail : {false, true}) {
        SavedRetryFixture scene;
        auto &result = scene.result;
        auto &media = scene.context.jukebox;
        if (!durable) result.modernReplayAttemptId.reset();
        result.ownedReusableRetryChart = play_options::parseChart(path, {}, {}, {}, cancelled);
        result.reusableRetryChart = result.ownedReusableRetryChart.get();
        require(result.reusableRetryChart != nullptr, "parse live chart");
        result.meta = result.reusableRetryChart->Meta;
        ReplayData recorded;
        recorded.chartMeta = result.meta;
        result.retryData = recorded;
        media.sounds = result.reusableRetryChart->ReferencedWavTable;
        require(media.sounds.contains(1), "the same sound is already present");
        media.failNext = fail;
        const bool success = after ? scene.prepare(true) : scene.before(true);
        std::cout << (after ? "head" : "base") << " durable=" << durable
                  << " failNext=" << fail << " mediaLoads=" << media.loads
                  << " launched=" << (scene.launched != nullptr) << '\n';
        require(success == (scene.launched != nullptr), "handoff matches status");
        require(media.loads == int(after && durable), "unexpected load count");
        require(success == !(after && durable && fail), "unexpected retry result");
      }
    }
  }
}
"""
unit = "gameplay_terminal_scene_fixture.cpp"
fixture = (BUILD / unit).read_text().split("int main(int argc, char **argv) {")[0]
header = (ROOT / "tests/dp_flip_preparation_fixture.h").read_text().removeprefix("#pragma once")
declaration = "  bool prepare(bool samePattern);"
header = replace(header, declaration, declaration + "\n  bool before(bool samePattern);")
fixture = replace(fixture, '#include "dp_flip_preparation_fixture.h"', header)
run_probe("gameplay_terminal_scene_tests", unit, fixture + before() + MAIN)
