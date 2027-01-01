#include "scene/play/SkinGameplayGraphState.h"
// Reuse the immutable fixture readers. Never invoke the capture path.
#define main historical_fixture_main
#include "tests/historical_replay_compatibility.cpp"
#undef main
#include "repositories/ChartRepository.h"
#include "replay/ChartReplayConsumer.h"
#include "ResultRecordSummary.h"
#include "scene/ChartRecordActions.h"
#include "tests/support/TestFlight166Fixture.h"


namespace fs = std::filesystem;

// No decoded BRD, prepared chart or historical event track is available here.
static void observePmsResultOnly(const ModernChartResult &saved, const fs::path &path,
                                 const fs::path &other) {
  std::atomic_bool cancelled{false};
  const auto &score = saved.score;
  auto detail = result_recall::BuildChartResult(saved, cancelled, path);
  require(detail.value && detail.value->result == saved &&
          detail.value->state.getScore() == score.score, "PMS result only: " + detail.diagnostic);
  require(!result_recall::BuildChartResult(saved, cancelled, other).value,
          "PMS details attached to a replacement chart");
  std::cout << " pms-detail-without-brd=" << detail.value->state.getScore()
            << " result-only-changed-file-blocked=1";
}


static void observePms(ReplayRepository &repository, const ModernChartResultRecord &record,
                       const fs::path &path, const fs::path &directory, const Json &historical) {
  std::atomic_bool cancelled{false};
  const auto candidate = makeRuntimeChartReplayConsumer(repository);
  auto watch = candidate.load(record, path, cancelled);
  require(watch.ready() && !watch.replayData->staleResult, "PMS not reproduced: " + watch.diagnostic);
  const auto &saved = record.result;
  // Both archived PMS runs include one more unjudged release at the
  // tail. Check the exact prefix and the extra row rather than discarding it.
  const auto actual = eventsJson(*watch.replayData);
  const auto &prior = historical.at("legacyEvents");
  require(actual.size() == 8 && prior.size() == 9 &&
          std::equal(actual.begin(), actual.end(), prior.begin()), "PMS event prefix changed");
  auto finalRelease = actual.back();
  require(finalRelease[0] == int(ReplayEventAction::Release) && finalRelease[5] == int(PGreat),
          "Unexpected final PMS judgement");
  finalRelease[2] = -1;
  finalRelease[5] = int(None);
  require(prior.back() == finalRelease, "Unexpected archived PMS release");
  require(watch.chart->Meta.KeyMode == saved.keyMode &&
          observations(*watch.chart, *watch.replayData) == historical.at("observations"),
          "PMS events, lanes, ghost or keysounds changed");
  auto recall = result_recall::BuildChartResult(saved, cancelled, path,
      [&](const fs::path &, std::atomic_bool &) { return std::move(watch.chart); });
  require(recall.value && recall.value->state.getScore() == saved.score.score &&
          recall.value->result.resultFingerprint == saved.resultFingerprint,
          "PMS detail did not reproduce the saved result: " + recall.diagnostic);
  // The same filename, notes, lanes and key count do not justify attaching
  // the replay to a file with different bytes.
  const auto other = directory / path.filename();
  fs::copy_file(path, other);
  std::ofstream(other, std::ios::app | std::ios::binary) << '\n';
  auto different = candidate.load(record, other, cancelled);
  require(!different.ready(),
          "Unexpected match for changed PMS bytes");
  std::cout << " pms-keys=" << saved.keyMode << " detail-ex=" << recall.value->state.getScore()
            << " fingerprint=1 same-prefix=8 old-extra-unjudged-release=1"
            << " notes-ghost-sounds=1 changed-file-blocked=1";
}

static testflight166::Rows snapshotRows(const fs::path &path, int version) {
  sqlite3 *db = nullptr;
  const int rc = sqlite3_open_v2(path.string().c_str(), &db, SQLITE_OPEN_READONLY, nullptr);
  SqliteConnectionHandle connection(db);
  require(rc == SQLITE_OK, "Cannot open synthetic profile for inspection");
  require(testflight166::strings(db, "PRAGMA user_version") ==
              std::vector<std::string>{std::to_string(version)}, "Wrong profile schema");
  require(testflight166::strings(db, "PRAGMA integrity_check") ==
              std::vector<std::string>{"ok"} &&
              testflight166::strings(db, "PRAGMA foreign_key_check").empty(),
          "Synthetic profile failed the database integrity checks");
  return testflight166::snapshot(db);
}

static void observeCase(const fs::path &root, const Case &c, bool upgrade) {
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
  // The archived harness reuses one synthetic attempt ID across cases.
  const auto directory = fs::current_path() /
                         (std::string(c.name) + (upgrade ? "-release166" : "-current"));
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
  // The archived fixture has no local SQLite row ID. Once assigned, compare
  // that ID and every field for the rest of the experiment.
  auto stored = saved;
  stored.resultId = before.record->result.resultId;
  require(saved.resultId == 0 && stored.resultId > 0 &&
          before.record->result == stored, "Staging changed saved result fields");
  if (upgrade) {
    // Move only the synthetic rows into the pinned release DDL. Keep the
    // original historical BRD, then exercise the actual upgrade and reader.
    repository.Shutdown();
    const auto database = directory / "replay.db";
    testflight166::install(database, "replays.sql");
    const auto previous = snapshotRows(database, 19);
    require(repository.EnsureSchema(), "Cannot migrate the release schema");
    repository.Shutdown();
    const auto migrated = snapshotRows(database, ReplayRepository::kCurrentSchemaVersion);
    testflight166::preserved(previous, migrated);
    require(repository.EnsureSchema(), "Cannot reopen the migrated profile");
    const auto restored = repository.LoadModernChartResultByAttempt(saved.attemptId);
    require(before.record == restored.record, "Migration changed the saved record or reference");
    before = restored;
    require(snapshotRows(database, ReplayRepository::kCurrentSchemaVersion) == migrated,
            "Reopening a migrated profile changed stored facts");
  }
  std::atomic_bool cancelled{false};
  const auto consumer = makeRuntimeChartReplayConsumer(repository);
  auto watch = consumer.load(*before.record, path, cancelled);
  require(watch.ready() && watch.chart && watch.replayData, "Watch readiness " + watch.diagnostic);
  require(watch.chart->Meta.KeyMode == saved.keyMode &&
          watch.chart->Meta.SHA256 == saved.score.chartSha256, "Wrong chart or key mode");
  const auto judged = ReplayPlaybackMaterializer::materializeForConsumers(doc, saved, *watch.chart);
  require(judged.playable() && judged.consumerIdentityCompatible &&
          watch.replayData->staleResult == !judged.matched(), "Inconsistent Watch comparison");
  const std::string_view name(c.name);
  const bool expectedDrift = name == "orphan" || name == "detached_head" ||
                             name == "detached_tail";
  require(watch.replayData->staleResult == expectedDrift, "Unexpected judgement difference");
  std::cout << (upgrade ? "release166 " : "current ") << c.name
            << " key=" << watch.chart->Meta.KeyMode;
  auto summary = makeModernChartResultRecord(*before.record, watch.replayState(),
                                               ir::IrRecordState::Hidden);
  require(summary.score == saved.score.score && summary.maxScore == saved.score.maxScore,
          "Stored-score projection changed");
  ChartMetaRecord selected;
  selected.meta = chart->Meta;
  auto recall = chart_records::prepareChartResult(repository, selected, saved.attemptId, cancelled);
  require(recall.completion != nullptr, "result recall: " + recall.diagnostic);
  const auto &view = recall.completion->view;
  const auto meta = result_recall::displayMetaForSavedResult(*view.chart, view.result.score);
  require(meta.TotalNotes * 2 == saved.score.maxScore && view.state.getScore() == saved.score.score &&
          view.state.gaugeRules().totalNotes == meta.TotalNotes, "incorrect historical denominator");
  if (view.chart->Meta.TotalNotes != meta.TotalNotes) {
    require(!recall.completion->retryData, "rejudged data presented as historical");
    const auto graph = recall.completion->gameplayGraph();
    require(!graph.chart && !graph.dynamic, "changed graph displayed against historical note count");
  }
  require(view.result == stored, "Recall changed the saved result or its local row ID");
  if (path.extension() == ".pms")
    observePms(repository, *before.record, path, directory, historical);
  // Only move our installed copy. Never touch the checked-in evidence.
  const auto installedPath = repository.GetResolvedProfileRoot() / metadata.relativePath;
  const auto held = directory / "held.brd";
  fs::rename(installedPath, held);
  auto absent = consumer.load(*before.record, path, cancelled);
  auto withoutFile = chart_records::prepareChartResult(repository, selected, saved.attemptId, cancelled);
  require(withoutFile.completion && withoutFile.completion->view.state.getScore() == saved.score.score,
          "result not available without BRD: " + withoutFile.diagnostic);
  require(withoutFile.completion->view.result == stored &&
          withoutFile.completion->view.state.gaugeRules().totalNotes == meta.TotalNotes,
          "Missing attachment changed the denominator or result");
  require(!absent.ready() && absent.replayState() == ReplayState::Missing, "Missing file became playable");
  if (path.extension() == ".pms") {
    const auto missing = makeRuntimeChartReplayConsumer(repository).load(*before.record, path, cancelled);
    require(!missing.ready() && missing.replayState() == ReplayState::Missing, "Missing PMS input");
    std::cout << " missing-blocked=1";
    auto fresh = repository.LoadModernChartResultByAttempt(saved.attemptId);
    require(fresh.record.has_value(), "Missing PMS result");
    observePmsResultOnly(fresh.record->result, path, directory / path.filename());
  }
  // Reopen just the DB and point recall at a chart path that does not exist.
  // Check what the existing record can show without building a gameplay scene.
  repository.Shutdown();
  require(repository.EnsureSchema(), "Cannot reopen the result database");
  auto persisted = repository.LoadModernChartResultByAttempt(saved.attemptId);
  require(persisted.record.has_value(), "Cannot reopen saved result: " + persisted.diagnostic);
  selected.meta.BmsPath = directory / "unavailable" / path.filename();
  require(!fs::exists(selected.meta.BmsPath) && !fs::exists(installedPath), "Expected absent files");
  auto noFiles = chart_records::prepareChartResult(repository, selected, saved.attemptId, cancelled);
  require(!noFiles.completion && (!withoutFile.completion || !withoutFile.completion->retryData),
          "Missing chart or BRD was used for playback");
  auto only = makeModernChartResultRecord(*persisted.record, absent.replayState(),
                                          ir::IrRecordState::Hidden);
  const auto &caps = only.capabilities;
  require(only.modern && only.modernAttemptId() == saved.attemptId &&
          only.score == saved.score.score && only.maxScore == saved.score.maxScore &&
          only.maxCombo == saved.score.maxCombo && only.finalGauge == saved.score.finalGauge &&
          !caps.watch && !caps.retrySame && !caps.gBattle && !caps.practiceGhost && !caps.videoExport,
          "Missing input changed stored values or enabled a replay action");
  const auto snapshot = resultJson(only.modern->result);
  const auto &expected = historical.at("saved");
  for (auto field : {"facts", "timing", "gauge", "gaugeType", "gaugeHistory", "fingerprint",
                     "attempt", "playedAt", "md5", "sha256", "keyMode", "lnMode", "title", "artist"})
    require(snapshot.at(field) == expected.at(field), std::string("DB-only mismatch: ") + field);
  std::cout << " db-only-facts=1 gauge-samples=" << snapshot.at("gaugeHistory").size()
            << " no-chart-recall=0 no-brd-actions=0";
  // A same-length damaged copy must disable Watch without erasing the
  // saved result, unlinking the file or replacing the historical judgement.
  require(!original.empty(), "Empty historical attachment");
  fs::copy_file(held, installedPath);
  {
    std::fstream altered(installedPath, std::ios::binary | std::ios::in | std::ios::out);
    altered.put(static_cast<char>(original.front() ^ 1));
    altered.close();
    require(altered.good(), "Cannot write the temporary damaged BRD");
  }
  auto damaged = consumer.load(*persisted.record, path, cancelled);
  require(!damaged.ready() && damaged.replayState() == ReplayState::Corrupt,
          "Damaged attachment was presented as playable");
  selected.meta.BmsPath = path;
  auto damagedView = chart_records::prepareChartResult(repository, selected, saved.attemptId, cancelled);
  require(damagedView.completion != nullptr, "Damaged attachment blocked result recall");
  require(damagedView.completion->view.result == stored, "Damaged attachment changed saved facts");
  require(!damagedView.completion->retryData, "Damaged attachment enabled input replay");
  require(fs::remove(installedPath), "Damaged test file was removed by recall");
  fs::rename(held, installedPath);
  auto after = repository.LoadModernChartResultByAttempt(saved.attemptId);
  auto check = store.readVerified(metadata);
  require(before.record == after.record && check.bytes &&
          std::ranges::equal(*check.bytes, bytes), "The read path changed the record or BRD");
  const auto recovered = consumer.load(*after.record, path, cancelled);
  require(recovered.ready() && recovered.replayData->staleResult == expectedDrift,
          "Restoring the original attachment did not restore Watch");
  std::cout << " corrupt-blocked=1 recovered=1 total=" << meta.TotalNotes << "->" << watch.chart->Meta.TotalNotes
            << " stored=" << summary.score << "/" << summary.maxScore
            << " linked=" << watch.context.replayAvailable() << " ready=" << watch.ready()
            << " stale=" << watch.replayData->staleResult << " recall="
            << view.state.getScore()
            << " recall-without-file=" << withoutFile.completion->view.state.getScore()
            << " preserved=1";
  if (!watch.diagnostic.empty()) std::cout << " watch=[" << watch.diagnostic << "]";
  std::cout << std::endl;
}

int main(int argc, char **argv) {
  if (argc != 2) return 2;
  const auto root = fs::path(argv[1]) / "tests/fixtures/historical_replays";
  const auto manifest = readJson(root / "manifest.json");
  for (auto it = manifest["files"].begin(); it != manifest["files"].end(); ++it) {
    std::string error;
    auto digest = file_checksum::sha256File(root / it.key(), error);
    require(digest && *digest == it.value().get<std::string>(), "Fixture differs from manifest");
  }
  for (const bool upgrade : {false, true})
    for (const auto &c : cases) observeCase(root, c, upgrade);
  return 0;
}
