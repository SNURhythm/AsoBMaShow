// Select the archived Parse(bytes, ...) overload. The fixture capture entry
// point is never called; this test only reads the repository's synthetic cases.
#define HISTORICAL_REPLAY_CAPTURE
#define main unused_fixture_entry_point
#include "historical_replay_compatibility.cpp"
#undef main

static void checkOutcome(const std::string &name, const ReplayPlaybackMaterializationOutcome &o,
                         const ModernChartResult &saved, bms_parser::Chart &chart,
                         const Json &expected) {
  require(o.judgedResult && o.replayData, name + " could not be judged: " + o.diagnostic);
  const bool sameResult = o.matched() && o.judgedResult->resultFingerprint == saved.resultFingerprint;
  const bool sameEvents = eventsJson(*o.replayData) == expected.at("legacyEvents");
  const bool sameChart = observations(chart, *o.replayData) == expected.at("observations");
  std::cout << name << " keys=" << chart.Meta.KeyMode << " notes=" << chart.Meta.TotalNotes
            << " score=" << o.judgedResult->score.score << " combo=" << o.endingCombo
            << " facts-and-fingerprint=" << sameResult << " events=" << sameEvents
            << " chart-ghost-sounds=" << sameChart << std::endl;
  require(sameResult && sameEvents && sameChart, "Archived interpretation differs for " + name);
}

int main(int argc, char **argv) {
  if (argc != 2) return 2;
  const std::filesystem::path root(argv[1]);
  for (const auto &c : cases) {
    const auto evidence = readJson(root / (std::string(c.name) + ".json"));
    const auto saved = resultFromJson(evidence.at("saved"));
    auto chart = parse(root / "charts" / c.chart, c.buffered, c.randomValue);
    require(chart->Meta.SHA256 == saved.score.chartSha256 && chart->Meta.KeyMode == saved.keyMode,
            "Chart identity changed");
    auto expected = document(saved);
    loadInput(expected, evidence.at("input"));
    expected.timeBounds.completionSongTimeMicros = evidence.at("completion");
    auto &setup = expected.playback.setup;
    setup.chartRandomValues = evidence.at("randomValues").get<std::vector<int>>();
    setup.chartRandomSeed = evidence.at("randomSeed").get<unsigned int>();
    setup.chartRandomPrng = evidence.at("randomPrng").get<std::string>();
    const auto decoded = loadBrd(root / (std::string(c.name) + ".brd"), expected);
    const auto actual = ReplayPlaybackMaterializer::materializeForConsumers(decoded, saved, *chart);
    checkOutcome(c.name, actual, saved, *chart, evidence);
  }

  const std::array<std::string, 2> keys{"ordinary", "fractional_stop"};
  const auto stages = readJson(root / "course_stage_evidence.json");
  ReplayCourseDocument expected;
  std::vector<ModernChartResult> results;
  for (const auto &key : keys) {
    const auto stage = readJson(root / (key + ".json"));
    const auto saved = resultFromJson(readJson(root / ("course_" + key + ".json")));
    results.push_back(saved);
    auto d = document(saved);
    loadInput(d, stage.at("input"));
    d.timeBounds.completionSongTimeMicros = stage.at("completion");
    expected.playback.stages.push_back(d.playback);
    expected.timeBounds.push_back(d.timeBounds);
    expected.playback.restMicrosAfterStage.push_back(key == "ordinary" ? 1'000'000 : 0);
  }
  std::ifstream in(root / "course.brd", std::ios::binary);
  const std::vector<char> bytes((std::istreambuf_iterator<char>(in)), {});
  const auto decoded = BeatorajaReplayCodec{}.decode(std::as_bytes(std::span(bytes)),
      {.stageKeyModes = {results[0].keyMode, results[1].keyMode}, .stageTimeBounds = expected.timeBounds});
  require(decoded.course && *decoded.course == expected, "Course inputs, order or rest changed");
  ReplayPlaybackCarryState carry;
  for (size_t i = 0; i < keys.size(); ++i) {
    const auto &saved = results[i];
    auto chart = parse(root / "charts" / saved.score.chartPath, false, 1);
    require(chart->Meta.SHA256 == saved.score.chartSha256 && chart->Meta.KeyMode == saved.keyMode,
            "Course chart identity changed");
    ReplayChartDocument d;
    d.playback = decoded.course->playback.stages[i];
    d.timeBounds = decoded.course->timeBounds[i];
    const auto o = ReplayPlaybackMaterializer::materializeForConsumers(d, saved, *chart, carry);
    checkOutcome("course_" + keys[i], o, saved, *chart, stages.at(i));
    require(o.finalGaugeState.has_value(), "Missing gauge carry");
    carry = {.gauge = o.finalGaugeState, .combo = o.endingCombo, .maximumCombo = o.judgedResult->score.maxCombo};
  }
}
