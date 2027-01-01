"""Open an old replay and exercise a fresh G-Battle save with its restored chart."""
import json
from review_probe import ROOT, run_probe

historical = (ROOT / "docs/reviews/2027-01-01-project-wide/implementation/historical_results.cpp").read_text()
headers = historical.split("// No decoded BRD")[0] + '#include "scene/MusicSelectGhostBattle.h"\n'
install = historical[historical.index("  std::string error;\n  auto stem ="):
                     historical.index("  // The archived fixture has no local SQLite row ID.")]
driver = headers + r"""
ModernChartResultRecord storeAttempt(ReplayRepository &repository, const ModernChartResult &saved,
                                    const ReplayChartDocument &doc, std::span<const std::byte> bytes) {
""" + install + r"""
  return *before.record;
}

int main() {
  std::atomic_bool cancelled{false};
  const fs::path fixtures = FIXTURES;
  for (const std::string name : {"pms_path", "pms_buffered"}) {
    const auto path = fixtures / "charts/mapping.pms";
    const auto old = resultFromJson(readJson(fixtures / (name + ".json")).at("saved"));
    std::ifstream in(fixtures / (name + ".brd"), std::ios::binary);
    std::vector<char> brd((std::istreambuf_iterator<char>(in)), {});
    const auto bytes = std::as_bytes(std::span(brd));
    auto decoded = BeatorajaReplayCodec{}.decode(bytes, {.stageKeyModes = {old.keyMode}});
    require(decoded.chart.has_value(), decoded.diagnostic);
    const auto dir = fs::current_path() / name;
    fs::create_directory(dir);
    ReplayRepository repo(dir / "replay.db");
    require(repo.EnsureSchema(), "Cannot initialize temporary replay DB");
    auto prior = storeAttempt(repo, old, *decoded.chart, bytes);
    auto consumer = makeRuntimeChartReplayConsumer(repo);
    auto watch = consumer.load(prior, path, cancelled);
    require(watch.ready() && watch.chart && watch.replayData, "Old replay unavailable " + watch.diagnostic);

    StartOptions retry;
    retry.ruleset = GameplayRuleset::LR2;
    retry.requiredRulesetDescriptor = old.score.provenance.ruleset;
    const auto retryPolicy = buildGameplayRulesetPolicyAtPlayStart(
        retry, watch.chart->Meta, AppSettings::NotePriorityMode::Lowest);
    std::cout << name << " original=" << watch.chart->Meta.KeyMode
              << " retryPolicy=" << retryPolicy.built() << " " << retryPolicy.diagnostic << std::endl;

    main_menu_profile::Selections selections;
    selections.ruleset = GameplayRuleset::LR2;
    auto options = musicSelectGhostBattleOptions(watch.replayData, old.score, selections, false, {}, nullptr);
    options.inputDeviceCategories = {InputDeviceCategory::Keyboard};
    auto &chart = *watch.chart;
    const auto policy = buildGameplayRulesetPolicyAtPlayStart(
        options, chart, AppSettings::NotePriorityMode::Lowest);
    require(policy.built(), policy.diagnostic);
    auto result = initialResult(chart);
    result.attemptId = "987e4567-e89b-42d3-a456-426614174000";
    result.playedAtUnixMillis = old.playedAtUnixMillis + 60000;
    result.score.provenance = captureScoreProvenanceAtPlayStart(options, chart.Meta, *policy.policy);
    auto doc = document(result);
    fillInput(doc, chart);
    doc.playback.setup.chartRandomValues = chart.Meta.RandomValues;
    doc.playback.setup.chartRandomSeed = chart.Meta.RandomSeed;
    doc.playback.setup.chartRandomPrng = chart.Meta.RandomPrng;
    auto outcome = ReplayPlaybackMaterializer::materializeForConsumers(doc, result, chart);
    require(outcome.judgedResult.has_value(), "Cannot judge fresh run " + outcome.diagnostic);
    result = *outcome.judgedResult;
    std::string error;
    auto encoded = BeatorajaReplayCodec{}.encodeChart(doc, result.playedAtUnixMillis, error);
    require(encoded.has_value(), "Cannot encode fresh BRD " + error);
    storeAttempt(repo, result, doc, *encoded);
    repo.Shutdown();
    require(repo.EnsureSchema(), "Cannot reopen replay DB");
    auto restored = repo.LoadModernChartResultByAttempt(result.attemptId);
    require(restored.record.has_value(), "Fresh facts missing");
    auto follow = consumer.load(*restored.record, path, cancelled);
    auto detail = result_recall::BuildChartResult(restored.record->result, cancelled, path);
    auto parsed = play_options::parseChartForSavedPlay(path, result.score.provenance, chart.Meta,
        chart.Meta.RandomSeed, chart.Meta.RandomPrng, std::nullopt, cancelled, "review");
    std::cout << name << " ruleset=" << result.score.provenance.ruleset.version
              << " stored=" << restored.record->result.keyMode << " parsed=" << (parsed ? parsed->Meta.KeyMode : 0)
              << " watch=" << follow.ready() << " detail=" << detail.value.has_value()
              << " prior=" << consumer.load(prior, path, cancelled).ready() << " "
              << follow.diagnostic << " " << detail.diagnostic << std::endl;
  }
}
"""
root = ROOT / "tests/fixtures/historical_replays"
run_probe("chart_record_actions_tests", "tests/chart_record_actions_tests.cpp",
          driver.replace("FIXTURES", json.dumps(str(root))), extra=("src/scene/play/ReplayKeysoundSchedule.cpp",))
