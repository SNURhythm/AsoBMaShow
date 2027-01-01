// Reuse the immutable fixture readers. Never invoke the capture path.
#define main historical_fixture_main
#include "tests/historical_replay_compatibility.cpp"
#undef main
#include "PlayOptionUtils.h"
#include "replay/ReplaySetupAdapter.h"
#include "repositories/ChartRepository.h"
#include "replay/ChartReplayConsumer.h"
#include "ResultRecordSummary.h"
#include "scene/ChartRecordActions.h"

#include <cstdlib>

namespace fs = std::filesystem;

// Test just the two mappings of the archived mapping.pms. Use a single
// snapshot for both parser calls and restore its real path after parsing.
static std::unique_ptr<bms_parser::Chart>
parsePms(const fs::path &path, int keys, const RulesetDescriptor &ruleset,
         const score_provenance::SavedChartRandomParseSetup &random,
         std::atomic_bool &cancelled) {
  if (ruleset.id != "lr2" || ruleset.version != 4 || path.extension() != ".pms" ||
      (keys != 9 && keys != 10) || cancelled) return {};
  std::ifstream in(path, std::ios::binary);
  if (!in) return {};
  std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(in)), {});
  auto chart = play_options::parseChartBytes(
      path, bytes, random.randomSeed, random.randomPrng, random.randomValues, cancelled);
  if (!chart || cancelled || keys != 10 || chart->Meta.KeyMode != 9) return chart;
  // The historical buffered parser received no source filename.
  bms_parser::Parser parser;
  if (!play_options::configureParserRandom(
          parser, random.randomSeed, random.randomPrng, random.randomValues, "pms test")) return {};
  bms_parser::Chart *raw = nullptr;
  parser.Parse(bytes, &raw, false, false, cancelled);
  chart.reset(raw);
  if (!chart || cancelled) return {};
  play_options::assignParsedChartPathMetadata(*chart, path);
  return chart;
}

// No decoded BRD, prepared chart or historical event track is available here.
static void observePmsResultOnly(const ModernChartResult &saved, const fs::path &path,
                                 const fs::path &other) {
  std::atomic_bool cancelled{false};
  const auto &score = saved.score;
  bms_parser::ChartMeta meta;
  meta.SHA256 = score.chartSha256;
  meta.MD5 = score.chartMd5;
  std::string error;
  auto random = score_provenance::savedChartRandomParseSetup(score.provenance, meta, error);
  require(random.has_value(), "Missing PMS result setup: " + error);
  const auto loader = [&](const fs::path &file, std::atomic_bool &stop) {
    return parsePms(file, saved.keyMode, score.provenance.ruleset, *random, stop);
  };
  auto detail = result_recall::BuildChartResult(saved, cancelled, path, loader);
  require(detail.value && detail.value->result == saved &&
          detail.value->state.getScore() == score.score, "PMS result only: " + detail.diagnostic);
  require(!result_recall::BuildChartResult(saved, cancelled, other, loader).value,
          "PMS details attached to a replacement chart");
  std::cout << " pms-detail-without-brd=" << detail.value->state.getScore()
            << " result-only-changed-file-blocked=1";
}


static ChartReplayConsumer pmsConsumer(ReplayRepository &repository) {
  auto context = std::make_shared<ChartReplayContext>(repository);
  return ChartReplayConsumer({
      .loadContext = [context](std::string_view id) { return context->load(id); },
      .prepareChart = [](const fs::path &path, const ReplaySetup &setup,
                         const ScoreProvenance &provenance, std::atomic_bool &cancelled,
                         std::string &error) -> std::unique_ptr<bms_parser::Chart> {
        bms_parser::ChartMeta meta;
        meta.BmsPath = path;
        meta.MD5 = setup.chart.md5;
        meta.SHA256 = setup.chart.sha256;
        meta.KeyMode = setup.chart.keyMode;
        meta.LnMode = setup.longNoteMode;
        auto runtime = makeReplayDataFromSetup(setup, provenance, meta, error);
        if (!runtime) return {};
        auto chart = parsePms(path, meta.KeyMode, setup.ruleset,
                              {runtime->randomSeed, runtime->randomPrng,
                               play_options::randomValuesOrNull(runtime->randomValues)}, cancelled);
        if (!chart || cancelled || !play_options::applyReplayPlayOptions(*chart, *runtime)) return {};
        applyEffectiveLongNoteModeToChart(*chart, runtime->chartMeta.LnMode);
        return chart;
      },
      .materialize = [](const ReplayChartDocument &doc, const ModernChartResult &result,
                        const bms_parser::Chart &chart) {
        auto judged = ReplayPlaybackMaterializer::materializeForConsumers(doc, result, chart);
        require(judged.matched() && judged.judgedResult &&
                judged.judgedResult->resultFingerprint == result.resultFingerprint,
                "PMS result facts or fingerprint changed");
        return judged;
      },
  });
}

static void observePms(ReplayRepository &repository, const ModernChartResultRecord &record,
                       const fs::path &path, const fs::path &directory, const Json &historical) {
  std::atomic_bool cancelled{false};
  const auto candidate = pmsConsumer(repository);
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
  require(different.state == ChartReplayConsumerState::PreparedChartMismatch && !different.ready(),
          "Unexpected match for changed PMS bytes");
  std::cout << " pms-candidate=" << saved.keyMode << " detail-ex=" << recall.value->state.getScore()
            << " fingerprint=1 same-prefix=8 old-extra-unjudged-release=1"
            << " notes-ghost-sounds=1 changed-file-blocked=1";
}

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
  if (path.extension() == ".pms")
    observePms(repository, *before.record, path, directory, historical);
  // Only move our installed copy. Never touch the checked-in evidence.
  const auto installedPath = repository.GetResolvedProfileRoot() / metadata.relativePath;
  const auto held = directory / "held.brd";
  fs::rename(installedPath, held);
  auto absent = consumer.load(*before.record, path, cancelled);
  auto withoutFile = chart_records::prepareChartResult(repository, selected, saved.attemptId, cancelled);
  require(!absent.ready() && absent.replayState() == ReplayState::Missing, "Missing file became playable");
  if (path.extension() == ".pms") {
    const auto missing = pmsConsumer(repository).load(*before.record, path, cancelled);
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
