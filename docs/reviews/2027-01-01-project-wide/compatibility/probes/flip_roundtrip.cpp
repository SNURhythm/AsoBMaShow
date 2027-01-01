// Exercise saved-result recall with a stored FLIP fact and no BRD.
#define main replay_recall_tests_main
#include "tests/modern_result_recall_tests.cpp"
#undef main
#include "scene/ChartRecordActions.h"
#include "repositories/ChartRepository.h"
#include "repositories/ReplayRepository.h"
#include "replay/ChartReplayConsumer.h"
#include "replay/ChartReplayPersistence.h"
#include "replay/ReplaySetupProvenance.h"
#include "scene/play/GamePlayStartOptions.h"
#include "scene/play/GameplaySimulation.h"

static int openingLane(const bms_parser::Chart &chart) {
  for (auto *m : chart.Measures)
    for (auto *t : m->TimeLines)
      for (auto *n : t->Notes)
        if (n) return n->Lane;
  return -1;
}

static void exercise(std::string name, bool flip, int swaps) {
  const auto root = std::filesystem::current_path() / name;
  if (!std::filesystem::create_directory(root)) throw std::runtime_error("fresh directory");
  const auto path = root / "dp.bms";
  std::ofstream(path) << "#PLAYER 3\n#TITLE Test\n#BPM 120\n#TOTAL 200\n#RANK 2\n"
                         "#WAV01 a.wav\n#00111:01\n#00212:01\n#00313:01\n#00419:01\n#00521:01\n";
  std::atomic_bool cancelled = false;
  auto parsed = play_options::parseChart(path, cancelled, "result");
  if (!parsed || parsed->Meta.KeyMode != 14 || parsed->Meta.TotalNotes != 5) throw std::runtime_error("parsed DP chart");
  auto saved = chartResult();
  saved.keyMode = parsed->Meta.KeyMode;
  saved.score.chartPath = path.string();
  saved.score.chartMd5 = asobmshow::bms_metadata::normalizedHash(parsed->Meta.MD5);
  saved.score.chartSha256 = asobmshow::bms_metadata::normalizedHash(parsed->Meta.SHA256);
  saved.score.provenance = provenanceFor(saved.score, {});
  auto &stage = saved.score.provenance.stages.front();
  stage.chartRandomSeed = parsed->Meta.RandomSeed;
  stage.chartRandomPrng = parsed->Meta.RandomPrng;
  saved.score.provenance.doublePlayFlip = flip;
  saved.resultFingerprint = result_persistence::modernResultFingerprint(saved);
  ReplayRepository repo(root / "replays.db");
  if (!repo.EnsureSchema()) throw std::runtime_error("profile");
  auto stored = repo.StageModernChartResult(saved, {}, {});
  if (stored.status != ModernChartStageStatus::Staged) throw std::runtime_error(stored.diagnostic);
  ChartMetaRecord record;
  record.meta = parsed->Meta;
  auto recall = chart_records::prepareChartResult(repo, record, saved.attemptId, cancelled);
  if (!recall.completion) throw std::runtime_error(recall.diagnostic);
  const auto &view = recall.completion->view;
  auto original = repo.LoadModernChartResultByAttempt(saved.attemptId);
  if (!original.record || recall.completion->retryData || openingLane(*view.chart) != 0)
    throw std::runtime_error("expected a display chart and no BRD");

  // Replace the UI gesture with the post-selection state. Feed physical lanes from
  // the chart displayed to the player, retaining the option reported by the UI.
  auto &chart = *view.chart;
  const auto &meta = chart.Meta;
  StartOptions start;
  start.ruleset = GameplayRuleset::LR2;
  start.doublePlayFlip = view.result.score.provenance.doublePlayFlip;
  start.inputDeviceCategories = {InputDeviceCategory::Keyboard};
  start.longNoteMode = 1;
  for (int i = 0; i < swaps; ++i) applyDoublePlayFlipToChart(chart);
  const auto policy = buildGameplayRulesetPolicyAtPlayStart(start, chart,
      AppSettings::NotePriorityMode::Lowest);
  if (!policy.built()) throw std::runtime_error(policy.diagnostic);
  const auto proof = captureScoreProvenanceAtPlayStart(start, meta, *policy.policy);
  const auto definition = gameplay::buildGameplayDefinition(chart, 1);
  gameplay::GameplaySimulation sim(definition, {.judge = policy.policy->judge,
                                               .gaugeRules = policy.policy->gauge});
  std::string diagnostic;
  replay::ReplayChartDocument doc;
  auto setup = replay::captureLocalReplaySetup(
      {.chart = {meta.MD5, meta.SHA256, meta.KeyMode}, .longNoteMode = 1}, proof, diagnostic);
  if (!setup) throw std::runtime_error(diagnostic);
  doc.playback.setup = *setup;
  doc.timeBounds.completionSongTimeMicros = 16'000'000;
  for (const auto *measure : chart.Measures)
    for (const auto *line : measure->TimeLines)
      for (auto *note : line->Notes) {
        if (!note) continue;
        const int lane = note->Lane;
        const auto control = replay::logicalControlForChartLane(meta.KeyMode, lane, false).value();
        if (replay::physicalChartLaneForLogicalControl(meta.KeyMode, control) != lane)
          throw std::runtime_error("control mapping");
        const std::int64_t t = line->Timing;
        sim.applyPressAt(lane, lane, {.songTimeMicros = t});
        sim.applyReleaseAt(lane, {.songTimeMicros = t + 10'000});
        doc.playback.input.push_back({.songTimeMicros = t, .control = control, .pressed = true});
        doc.playback.input.push_back({.songTimeMicros = t + 10'000, .control = control});
      }
  sim.advanceTo(16'000'000, 16'000'000);
  RhythmState state(&chart, false, start.ruleset);
  static_cast<GameplayScoreState &>(state) = sim.scoreState();
  const auto next = result_persistence::captureModernChartResult(
      "123e4567-e89b-42d3-a456-426614174001", meta, state, proof, 1, 1'700'000'100'123LL, diagnostic);
  if (!next || next->score.score != 10 || doc.playback.input.size() != 10)
    throw std::runtime_error("capture: " + diagnostic);
  ScoreRepository scores(root / "score.db");
  if (!scores.EnsureSchema()) throw std::runtime_error("score DB");
  const auto persisted = replay::ChartReplayPersistence(scores, repo).persist(
      {.result = *next, .replay = doc});
  if (!persisted.saved() || !persisted.replayAttached) throw std::runtime_error(persisted.diagnostic);
  auto before = repo.LoadModernChartResultByAttempt(next->attemptId);
  if (!before.record) throw std::runtime_error("read retry");
  const auto loaded = replay::makeRuntimeChartReplayConsumer(repo).load(*before.record, path, cancelled);
  if (!loaded.ready() || !loaded.context.verified) throw std::runtime_error(loaded.diagnostic);
  const auto &roundtrip = loaded.context.verified->document;
  if (roundtrip.playback.input != doc.playback.input ||
      roundtrip.playback.setup.doublePlayOption != setup->doublePlayOption)
    throw std::runtime_error("input changed in BRD");
  const auto judged = replay::ReplayPlaybackMaterializer::materializeForConsumers(
      roundtrip, before.record->result, *loaded.chart);
  if (!judged.judgedResult) throw std::runtime_error(judged.diagnostic);
  const bool preserved = repo.LoadModernChartResultByAttempt(next->attemptId).record == before.record &&
      repo.LoadModernChartResultByAttempt(saved.attemptId).record == original.record;
  std::cout << "DP " << name << " saved-flip=" << flip << " swaps=" << swaps
            << " lane=" << openingLane(chart) << "->" << openingLane(*loaded.chart)
            << " EX=" << next->score.score << "->" << judged.judgedResult->score.score
            << " ready=" << loaded.ready() << " stale=" << loaded.replayData->staleResult
            << " inputs=" << roundtrip.playback.input.size() << " records-preserved=" << preserved << std::endl;
  const bool expectedMatch = flip == (swaps % 2 != 0);
  if (!preserved || expectedMatch != judged.matched() ||
      loaded.replayData->staleResult == expectedMatch ||
      judged.judgedResult->score.score != (expectedMatch ? 10 : 0))
    throw std::runtime_error("unanticipated result");
}

int main() {
  exercise("normal", false, 0);
  exercise("reused", true, 0);
  exercise("once", true, 1);
  exercise("twice", true, 2);
}
