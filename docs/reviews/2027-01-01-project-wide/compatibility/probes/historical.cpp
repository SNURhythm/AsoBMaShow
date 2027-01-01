// Reuse the immutable fixture readers. Never invoke the capture path.
#define main historical_fixture_main
#include "tests/historical_replay_compatibility.cpp"
#undef main
#include "repositories/ChartRepository.h"
#include "replay/ChartReplayConsumer.h"
#include "ResultRecordSummary.h"
#include "scene/ChartRecordActions.h"

#include <cstdlib>

namespace fs = std::filesystem;

static void observeCase(const fs::path &root, const Case &c) {
  const auto historical = readJson(root / (std::string(c.name) + ".json"));
  const auto saved = resultFromJson(historical["saved"]);
  const auto path = root / "charts" / c.chart;
  auto chart = parse(path, c.buffered, c.randomValue);
  require(chart->Meta.SHA256 == saved.score.chartSha256, "Fixture chart changed");
  const auto file = root / (std::string(c.name) + ".brd");
  std::ifstream in(file, std::ios::binary);
  std::vector<char> original((std::istreambuf_iterator<char>(in)), {});
  const auto bytes = std::as_bytes(std::span(original));
  auto decoded = BeatorajaReplayCodec{}.decode(bytes, {.stageKeyModes = {saved.keyMode}});
  require(decoded.chart.has_value(), decoded.diagnostic);
  const auto &doc = *decoded.chart;
  auto judged = ReplayPlaybackMaterializer::materializeForConsumers(doc, saved, *chart);
  std::cout << c.name << " rules=" << doc.playback.setup.ruleset.id << "/"
            << doc.playback.setup.ruleset.version << " key=" << saved.keyMode << "->"
            << chart->Meta.KeyMode << " score=" << saved.score.score << "->"
            << (judged.judgedResult ? judged.judgedResult->score.score : -1)
            << " exact=" << judged.matched() << " track=" << judged.playable()
            << " representable=" << judged.consumerIdentityCompatible;

  // The archived harness reuses one synthetic attempt ID across cases.
  const auto directory = fs::current_path() / c.name;
  require(fs::create_directory(directory), "Non-empty case directory");
  ReplayRepository repository(directory / "replay.db");
  require(repository.EnsureSchema(), "Cannot initialize temporary DB");
  std::string error;
  auto stem = chartStem(saved.score.chartSha256, doc.playback.setup.longNoteMode,
                        doc.playback.setup.hasUndefinedLongNotes, error);
  require(stem.has_value(), error);
  auto reserved = repository.ReserveModernReplayPath(saved.attemptId, *stem, saved.playedAtUnixMillis);
  require(reserved.reservation.has_value(), "Cannot reserve synthetic file");
  ReplayFileStore store(repository.GetResolvedProfileRoot());
  auto slot = store.reserve(reserved.reservation->identity, bytes, saved.attemptId);
  require(slot.reservation.has_value(), "Cannot reserve original bytes");
  const auto installed = store.install(*slot.reservation, bytes,
      [&](const ReplayFileOwnershipReceipt &receipt, std::string &) {
        return repository.RecordModernReplayInstallIntent(*reserved.reservation, receipt).status ==
               ModernReplayOwnershipRecordStatus::Recorded;
      });
  require(installed.file.has_value(), "Cannot stage original bytes");
  const auto &metadata = installed.file->metadata;
  auto staged = repository.StageModernChartResult(saved, std::nullopt,
      ModernReplayFileAttachment{.identity = reserved.reservation->identity, .metadata = metadata});
  require(staged.status == ModernChartStageStatus::Staged, staged.diagnostic);
  auto before = repository.LoadModernChartResultByAttempt(saved.attemptId);
  require(before.record.has_value(), "Cannot read staged facts");
  require(before.record->result.resultFingerprint == saved.resultFingerprint, "Saved facts changed");
  std::atomic_bool cancelled{false};
  const auto consumer = makeRuntimeChartReplayConsumer(repository);
  auto watch = consumer.load(*before.record, path, cancelled);
  auto summary = makeModernChartResultRecord(*before.record, watch.replayState(),
                                               ir::IrRecordState::Hidden);
  require(summary.score == saved.score.score && summary.maxScore == saved.score.maxScore,
          "Stored-score projection changed");
  ChartMetaRecord selected;
  selected.meta = chart->Meta;
  auto recall = chart_records::prepareChartResult(repository, selected, saved.attemptId, cancelled);
  if (recall.completion)
    require(recall.completion->view.result.resultFingerprint == saved.resultFingerprint,
            "Recall substituted a newly judged fingerprint");
  // Only move our installed copy. Never touch the checked-in evidence.
  const auto installedPath = repository.GetResolvedProfileRoot() / metadata.relativePath;
  const auto held = directory / "held.brd";
  fs::rename(installedPath, held);
  auto absent = consumer.load(*before.record, path, cancelled);
  auto withoutFile = chart_records::prepareChartResult(repository, selected, saved.attemptId, cancelled);
  require(!absent.ready() && absent.replayState() == ReplayState::Missing, "Missing file became playable");
  auto historicalOnly = makeModernChartResultRecord(*before.record, absent.replayState(),
                                                     ir::IrRecordState::Hidden);
  require(historicalOnly.score == saved.score.score && historicalOnly.maxScore == saved.score.maxScore &&
          (!withoutFile.completion || !withoutFile.completion->retryData), "Missing file changed record");
  fs::rename(held, installedPath);
  auto after = repository.LoadModernChartResultByAttempt(saved.attemptId);
  auto check = store.readVerified(metadata);
  require(before.record == after.record && check.bytes &&
          std::ranges::equal(*check.bytes, bytes), "The read path changed the record or BRD");
  std::cout << " total=" << historical["observations"]["totalNotes"] << "->" << chart->Meta.TotalNotes
            << " stored=" << summary.score << "/" << summary.maxScore
            << " linked=" << watch.context.replayAvailable() << " ready=" << watch.ready()
            << " stale=" << (watch.ready() && watch.replayData->staleResult) << " recall="
            << (recall.completion ? recall.completion->view.state.getScore() : -1)
            << " recall-without-file=" << (withoutFile.completion ? withoutFile.completion->view.state.getScore() : -1)
            << " preserved=1";
  if (!watch.diagnostic.empty()) std::cout << " watch=[" << watch.diagnostic << "]";
  if (!recall.diagnostic.empty()) std::cout << " recall-error=[" << recall.diagnostic << "]";
  std::cout << std::endl;
}

int main() {
  const char *source = std::getenv("GFX_ROOT");
  if (!source) return 2;
  const auto root = fs::path(source) / "tests/fixtures/historical_replays";
  const auto manifest = readJson(root / "manifest.json");
  for (auto it = manifest["files"].begin(); it != manifest["files"].end(); ++it) {
    std::string error;
    auto digest = file_checksum::sha256File(root / it.key(), error);
    require(digest && *digest == it.value().get<std::string>(), "Fixture differs from manifest");
  }
  for (const auto &c : cases) observeCase(root, c);
}
