// Exercise saved-result recall with a stored FLIP fact and no BRD.
#define main replay_recall_tests_main
#include "tests/modern_result_recall_tests.cpp"
#undef main
#include "scene/ChartRecordActions.h"
#include "repositories/ChartRepository.h"
#include "repositories/ReplayRepository.h"

static int openingLane(const bms_parser::Chart &chart) {
  for (auto *m : chart.Measures)
    for (auto *t : m->TimeLines)
      for (auto *n : t->Notes)
        if (n) return n->Lane;
  return -1;
}

int main(int, char **) {
  const auto root = std::filesystem::current_path() / "recall-fixture";
  if (!std::filesystem::create_directory(root)) return 1;
  const auto path = root / "dp.bms";
  std::ofstream(path) << "#PLAYER 3\n#TITLE Test\n#BPM 120\n#TOTAL 200\n#RANK 2\n"
                         "#WAV01 a.wav\n#00011:01\n#00112:01\n#00213:01\n#00319:01\n#00421:01\n";
  std::atomic_bool cancelled = false;
  auto parsed = play_options::parseChart(path, cancelled, "result");
  if (!parsed || parsed->Meta.KeyMode != 14 || parsed->Meta.TotalNotes != 5) return 2;
  auto saved = chartResult();
  saved.keyMode = parsed->Meta.KeyMode;
  saved.score.chartPath = path.string();
  saved.score.chartMd5 = asobmshow::bms_metadata::normalizedHash(parsed->Meta.MD5);
  saved.score.chartSha256 = asobmshow::bms_metadata::normalizedHash(parsed->Meta.SHA256);
  saved.score.provenance = provenanceFor(saved.score, {});
  auto &stage = saved.score.provenance.stages.front();
  stage.chartRandomSeed = parsed->Meta.RandomSeed;
  stage.chartRandomPrng = parsed->Meta.RandomPrng;
  saved.score.provenance.doublePlayFlip = true;
  saved.resultFingerprint = result_persistence::modernResultFingerprint(saved);
  ReplayRepository repo(root / "replays.db");
  if (!repo.EnsureSchema()) return 3;
  auto stored = repo.StageModernChartResult(saved, {}, {});
  if (stored.status != ModernChartStageStatus::Staged) throw std::runtime_error(stored.diagnostic);
  ChartMetaRecord record;
  record.meta = parsed->Meta;
  auto recall = chart_records::prepareChartResult(repo, record, saved.attemptId, cancelled);
  if (!recall.completion) throw std::runtime_error(recall.diagnostic);
  const auto &view = recall.completion->view;
  std::cout << "retryData=" << bool(recall.completion->retryData)
            << " saved flip=" << view.result.score.provenance.doublePlayFlip
            << " opening lane=" << openingLane(*parsed)
            << " recalled lane=" << openingLane(*view.chart);
  applyDoublePlayFlipToChart(*parsed);
  std::cout << " flipped lane=" << openingLane(*parsed) << '\n';
}
