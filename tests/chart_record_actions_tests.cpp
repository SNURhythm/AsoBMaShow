// Keep the initial contract runnable before the shared implementation exists.
#if __has_include("scene/ChartRecordActions.h")
#include "scene/ChartRecordActions.h"
#include "ArchiveRAII.h"
#include "PlayOptionUtils.h"
#include "scene/play/SkinGameplayGraphState.h"
#include "repositories/ChartRepository.h"
#include "repositories/ReplayRepository.h"
#include "replay/ChartReplayConsumer.h"
#include "replay/ReplayFileStore.h"
#include "replay/ReplaySetupAdapter.h"
#include "replay/ReplaySetupProvenance.h"
#include <archive_entry.h>
#define HAS_CHART_RECORD_ACTIONS 1
#else
#define HAS_CHART_RECORD_ACTIONS 0
#endif

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {
void require(bool condition, std::string_view message) {
  if (!condition) throw std::runtime_error(std::string(message));
}

#if HAS_CHART_RECORD_ACTIONS
enum class HeaderVariant { Ordinary, PriorBom, RevisedBom };

struct Fixture {
  std::filesystem::path directory;
  ChartMetaRecord record;
  result_persistence::ModernChartResult result;

  explicit Fixture(bool mirror = false, HeaderVariant headers = HeaderVariant::Ordinary) {
    directory = std::filesystem::temp_directory_path() /
        ("asobmashow-chart-record-actions-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(directory);
    const auto path = directory / "current-location.bms";
    {
      std::ofstream output(path);
      if (headers != HeaderVariant::Ordinary) output << "\xef\xbb\xbf#00112:01\n";
      output << "#PLAYER 1\n#TITLE Current title\n#ARTIST Current artist\n"
                "#BPM 120\n#PLAYLEVEL 1\n#RANK 2\n#TOTAL 200\n"
                "#WAV01 test.wav\n#00111:01010101\n#00119:01\n";
    }
    std::atomic_bool cancelled{false};
    auto chart = play_options::parseChart(path, {}, {}, {}, cancelled, "chart records test",
                                          nullptr, headers == HeaderVariant::PriorBom);
    const int noteCount = headers == HeaderVariant::RevisedBom ? 6 : 5;
    require(chart && chart->Meta.TotalNotes == noteCount && chart->Meta.KeyMode == 7 &&
                chart->Meta.UsesRevisedBmsHeaders == (headers == HeaderVariant::RevisedBom),
            "seven-key fixture uses the requested header interpretation");
    record.meta = chart->Meta;
    result.attemptId = "123e4567-e89b-42d3-a456-426614174000";
    result.score.chartPath = (directory / "old-location.bms").string();
    result.score.chartMd5 = chart->Meta.MD5;
    result.score.chartSha256 = chart->Meta.SHA256;
    result.score.chartTitle = "Saved title";
    result.score.chartArtist = "Saved artist";
    result.score.longNoteMode = 0;
    result.score.score = 7;
    result.score.maxScore = 2 * noteCount;
    result.score.maxCombo = 4;
    result.score.comboBreak = 1;
    result.score.pGreat = 3;
    result.score.great = 1;
    result.score.good = noteCount - 4;
    result.score.finalGauge = 76.0F;
    result.score.clearType = kClearTypeHardClearRank;
    ScoreProvenanceBuildInput provenance;
    provenance.chartMeta = chart->Meta;
    provenance.longNoteMode = 1;
    provenance.sourceJudgeRank = 2;
    provenance.effectiveJudgeWindows = {
        {PGreat, {-10'000, 10'000}}, {Great, {-30'000, 30'000}},
        {Good, {-75'000, 75'000}}, {Bad, {-200'000, 200'000}},
        {Kpoor, {-1'000'000, 0}},
    };
    provenance.totalNotes = noteCount;
    provenance.authoredGaugeTotal = 200.0;
    provenance.effectiveGaugeTotal = 200.0;
    provenance.gaugeType = GaugeType::Hard;
    provenance.player1.option = mirror ? "MIRROR" : "NORMAL";
    result.score.provenance = makeScoreProvenance(provenance);
    result.keyMode = 7;
    result.adoptedGaugeType = GaugeType::Hard;
    result.adoptedGaugeHistory = {100.0F, 76.0F};
    result.playedAtUnixMillis = 1'700'000'001'234LL;
    result.resultFingerprint = result_persistence::modernResultFingerprint(result);
    std::string diagnostic;
    require(result_persistence::validateModernChartResult(result, diagnostic),
            "fixture creates valid saved chart result: " + diagnostic);
  }
  ~Fixture() {
    std::error_code ignored;
    std::filesystem::remove_all(directory, ignored);
  }
  void stageResult(ReplayRepository &repository,
                   std::optional<ModernReplayFileAttachment> attachment = {}) const {
    require(repository.StageModernChartResult(result, std::nullopt, attachment).status ==
                ModernChartStageStatus::Staged,
            "real repository stages saved chart result");
  }
};

int noteCountInLane(const bms_parser::Chart &chart, int lane) {
  int count = 0;
  for (const auto *measure : chart.Measures) {
    for (const auto *timeline : measure->TimeLines) {
      if (timeline->Notes[lane]) ++count;
    }
  }
  return count;
}

void testResultOnlyFallbackAndLifetime() {
  Fixture fixture;
  ReplayRepository repository(fixture.directory / "replay.db");
  require(repository.EnsureSchema(), "repository schema initializes");
  fixture.stageResult(repository);
  std::atomic_bool cancelled{false};
  auto prepared = chart_records::prepareChartResult(repository, fixture.record,
                                                     fixture.result.attemptId, cancelled);
  require(prepared.completion != nullptr, "saved result prepares: " + prepared.diagnostic);
  auto completion = prepared.completion;
  require(!completion->retryData && completion->view.chart &&
              completion->view.chart->Meta.BmsPath == fixture.record.meta.BmsPath &&
              completion->view.chart->Meta.Title == "Saved title" &&
              completion->view.chart->Meta.Artist == "Saved artist",
          "result-only recall resolves current location and restores saved display facts");
  require(completion->view.state.getScore() == 7 &&
              completion->view.state.maxCombo == 4 &&
              completion->view.state.getClearTypeRank() == kClearTypeHardClearRank &&
              completion->view.state.gaugeHistoryFor(GaugeType::Hard) ==
                  std::vector<float>({100.0F, 76.0F}),
          "saved score, combo, clear type and gauge presentation survive preparation");
  require(completion->view.result.attemptId == fixture.result.attemptId &&
              completion->view.result.playedAtUnixMillis == 1'700'000'001'234LL &&
              completion->view.result.score.provenance == fixture.result.score.provenance,
          "the exact saved attempt retains its provenance and played time");
  std::filesystem::remove(fixture.record.meta.BmsPath);
  prepared = {};
  fixture.record = {};
  completion->view.state.configureGauge(GaugeType::Hard, GaugeAutoShiftMode::None);
  require(completion->view.chart->Meta.TotalNotes == 5 &&
              noteCountInLane(*completion->view.chart, 0) == 4,
          "completion owns the chart referenced by its rhythm state after input and file removal");
}

void testRetryRejectsReplacedSourceAndRecoversAnIndexedMove() {
  Fixture fixture;
  std::atomic_bool cancelled = false;
  ReplayData source;
  source.chartMeta = fixture.record.meta;
  const auto &path = source.chartMeta.BmsPath;
  const auto moved = fixture.directory / "moved.bms";
  std::filesystem::rename(path, moved);
  std::ofstream(path) << "#BPM 130\n#00011:01\n";
  std::string diagnostic;
  require(!play_options::parseChart(source.chartMeta, cancelled, "selected chart", &diagnostic) &&
              !diagnostic.empty(), "fresh launch rejects a replacement at the selected path");
  auto legacy = source.chartMeta;
  legacy.SHA256.clear();
  require(play_options::parseChart(legacy, cancelled) != nullptr,
          "a legacy row without a SHA can still parse its source");
  auto relocated = source.chartMeta;
  relocated.BmsPath = moved;
  require(play_options::parseChart(relocated, cancelled) != nullptr,
          "the original file remains playable at its new path");
  for (const bool same : {true, false}) {
    require(!play_options::parseChartForRetry(source, {}, cancelled, same),
            "a replacement at the original path cannot inherit a retry");
    int queries = 0;
    const auto chart = play_options::parseChartForRetry(
        source, {}, cancelled, same, [&](const auto &sha, const auto &md5) {
          ++queries;
          require(sha == source.chartMeta.SHA256 && md5 == source.chartMeta.MD5,
                  "lookup uses the attempted source digests");
          auto candidate = source.chartMeta;
          candidate.BmsPath = moved;
          return std::vector{source.chartMeta, candidate};
        });
    require(queries == 1 && chart && chart->Meta.BmsPath == moved &&
                chart->Meta.SHA256 == source.chartMeta.SHA256,
            "an indexed move is verified against the bytes at the new path");
  }
  source.chartMeta.BmsPath = moved;
  source.chartMeta.MD5.assign(32, '0');
  require(!play_options::parseChartForRetry(source, {}, cancelled, false),
          "an existing MD5 must also match the retried source");
  std::ofstream(moved) << "#PLAYER 1\n#BPM 120\n#RANDOM 2\n#IF 1\n#00111:01\n"
                          "#ENDIF\n#IF 2\n#00112:01\n#00119:01\n#ENDIF\n#ENDRANDOM\n";
  const auto first = play_options::parseChart(moved, {}, {}, std::vector{1}, cancelled);
  require(first != nullptr, "first RANDOM branch parses");
  source.chartMeta = first->Meta;
  const auto second = play_options::parseVerifiedRetrySource(
      source.chartMeta, moved, cancelled, {}, [&](const auto &candidate) {
        return play_options::parseChart(candidate, {}, {}, std::vector{2}, cancelled);
      });
  require(second && second->Meta.TotalNotes != first->Meta.TotalNotes &&
              second->Meta.KeyMode != first->Meta.KeyMode,
          "another RANDOM branch of the same file may change key mode and note count");
  cancelled = true;
  require(!play_options::parseChartForRetry(source, {}, cancelled, false),
          "a cancelled retry cannot start the recovered chart");
}

void testHistoricalMaximumDoesNotPublishCurrentGraphs() {
  Fixture fixture;
  auto &score = fixture.result.score;
  score.good = 0;
  score.comboBreak = 0;
  score.maxScore = 8;
  score.provenance.ruleset.version = 4;
  score.provenance.stages.front().totalNotes = 4;
  fixture.result.resultFingerprint = result_persistence::modernResultFingerprint(fixture.result);
  ReplayRepository repository(fixture.directory / "replay.db");
  require(repository.EnsureSchema(), "repository schema initializes");
  fixture.stageResult(repository);
  std::atomic_bool cancelled{false};
  auto prepared = chart_records::prepareChartResult(
      repository, fixture.record, fixture.result.attemptId, cancelled);
  require(prepared.completion && !prepared.completion->retryData,
          "old saved result without an attachment remains readable: " + prepared.diagnostic);
  const auto &view = prepared.completion->view;
  const auto meta = result_recall::displayMetaForSavedResult(*view.chart, view.result.score);
  const auto graph = prepared.completion->gameplayGraph();
  require(meta.TotalNotes == 4 && view.chart->Meta.TotalNotes == 5 &&
              !graph.chart && !graph.dynamic && view.state.getScore() == 7 &&
              view.result.resultFingerprint == fixture.result.resultFingerprint,
          "an old 7/8 score remains distinct from the five-note playable chart");
}

void testBmsHeaderRevisionFollowsTheSavedStage() {
  Fixture fixture;
  const auto path = fixture.record.meta.BmsPath;
  {
    std::ofstream output(path, std::ios::binary);
    output << "\xef\xbb\xbf#00012:01\n#BPM 120\n#RANK 2\n#TOTAL 200\n"
              "#WAV01 test.wav\n#00111:01010101\n#00119:01\n";
  }
  std::atomic_bool cancelled{false};
  const auto live = play_options::parseChart(path, cancelled);
  require(live && live->Meta.TotalNotes == 6 && live->Meta.UsesRevisedBmsHeaders,
          "new play includes the first note after a UTF-8 BOM");
  auto &score = fixture.result.score;
  auto &stage = score.provenance.stages.front();
  stage.chartMd5 = score.chartMd5 = live->Meta.MD5;
  stage.chartSha256 = score.chartSha256 = live->Meta.SHA256;
  fixture.result.resultFingerprint = result_persistence::modernResultFingerprint(fixture.result);
  const auto recalled = result_recall::BuildChartResult(fixture.result, cancelled, path);
  require(recalled.value && recalled.value->chart->Meta.TotalNotes == 5 &&
              recalled.value->result.score.maxScore == 10 &&
              recalled.value->result.resultFingerprint == fixture.result.resultFingerprint,
          "unmarked saved result retains the historical denominator and fingerprint");

  ReplayData replay;
  replay.chartMeta = live->Meta;
  replay.provenance = score.provenance;
  const auto old = play_options::parseChartForReplay(path, replay, cancelled);
  const auto same = play_options::parseChartForRetry(replay, {}, cancelled, true);
  const auto fresh = play_options::parseChartForRetry(replay, {}, cancelled, false);
  require(old && same && fresh && old->Meta.TotalNotes == 5 && same->Meta.TotalNotes == 5 &&
              fresh->Meta.TotalNotes == 6 && old->Meta.SHA256 == fresh->Meta.SHA256,
          "watch and same-pattern retry retain saved headers, new patterns use current ones");
  stage.revisedBmsHeaders = true;
  require(result_persistence::modernResultFingerprint(fixture.result) !=
              fixture.result.resultFingerprint,
          "header revision participates in the result fingerprint");
  stage.totalNotes = 6;
  std::string error;
  const auto decoded = deserializeScoreProvenance(serializeScoreProvenance(score.provenance), error);
  require(decoded.has_value(), "revised chart proof round trips");
  replay.provenance = *decoded;
  replay.chartMeta.UsesRevisedBmsHeaders = false;
  const auto revised = play_options::parseChartForReplay(path, replay, cancelled);
  require(revised && revised->Meta.TotalNotes == 6 && revised->Meta.UsesRevisedBmsHeaders,
          "a new saved attempt restores its own headers even with old catalogue metadata");
}

void testHistoricalPmsMappingUsesVerifiedSavedKeyMode() {
  const auto path = std::filesystem::path(__FILE__).parent_path() /
                    "fixtures/historical_replays/charts/mapping.pms";
  std::atomic_bool cancelled{false};
  const auto current = play_options::parseChart(path, cancelled);
  require(current && current->Meta.KeyMode == 9, "the path parser keeps PMS at 9 keys");
  ReplayData saved;
  saved.chartMeta = current->Meta;
  saved.randomSeed = 123456;
  saved.provenance.ruleset = RulesetDescriptor::For(GameplayRuleset::LR2);
  saved.provenance.ruleset.version = 4;
  const auto ordinary = play_options::parseChartForReplay(path, saved, cancelled);
  require(ordinary && ordinary->Meta.KeyMode == 9, "an archived 9-key mapping stays 9-key");
  saved.chartMeta.KeyMode = 10;
  std::string detail;
  const auto buffered = play_options::parseChartForReplay(path, saved, cancelled, &detail);
  require(buffered && buffered->Meta.KeyMode == 10 && buffered->Meta.IsDP &&
              buffered->Meta.BmsPath == path && buffered->Meta.Folder == path.parent_path() &&
              buffered->Meta.SHA256 == saved.chartMeta.SHA256 &&
              buffered->Meta.TotalNotes == 4,
          "the archived filename-free mapping remains a ten-key pattern");
  const auto retry = play_options::parseChartForRetry(saved, {}, cancelled, true);
  require(retry && retry->Meta.KeyMode == 10 && retry->Meta.IsDP,
          "Retry Same keeps the historical lane mapping");
  saved.provenance.ruleset = RulesetDescriptor::Current();
  const auto modern = play_options::parseChartForReplay(path, saved, cancelled);
  require(modern && modern->Meta.KeyMode == 9, "current play does not infer a historic mapping");
  saved.provenance.ruleset.version = 4;
  saved.chartMeta.SHA256.assign(64, 'f');
  require(!play_options::parseChartForReplay(path, saved, cancelled),
          "a replacement file cannot inherit the buffered mapping");
  saved.chartMeta.SHA256 = current->Meta.SHA256;
  cancelled = true;
  require(!play_options::parseChartForReplay(path, saved, cancelled),
          "cancelled buffered parsing returns no chart");
}

std::filesystem::path moveChartIntoArchive(Fixture &fixture, std::string_view extension) {
  const auto archive = fixture.directory / ("pack" + std::string(extension));
  auto writer = makeArchiveWriteHandle();
  require(writer && (extension == ".zip" ? archive_write_set_format_zip(writer.get())
                                         : archive_write_set_format_ustar(writer.get())) == ARCHIVE_OK,
          "create chart container");
#ifdef _WIN32
  const auto opened = archive_write_open_filename_w(writer.get(), archive.c_str());
#else
  const auto opened = archive_write_open_filename(writer.get(), archive.c_str());
#endif
  require(opened == ARCHIVE_OK, "open chart container");
  auto &path = fixture.record.meta.BmsPath;
  std::ifstream source(path, std::ios::binary);
  const std::string chart(std::istreambuf_iterator<char>{source}, {});
  source.close();
  const char *inner = "song/chart.bms";
  UniqueResource<archive_entry, archive_entry_free> entry(archive_entry_new());
  archive_entry_set_pathname(entry.get(), inner);
  archive_entry_set_filetype(entry.get(), AE_IFREG);
  archive_entry_set_perm(entry.get(), 0644);
  archive_entry_set_size(entry.get(), chart.size());
  require(!chart.empty() && archive_write_header(writer.get(), entry.get()) == ARCHIVE_OK &&
              archive_write_data(writer.get(), chart.data(), chart.size()) == static_cast<la_ssize_t>(chart.size()) &&
              archive_write_close(writer.get()) == ARCHIVE_OK, "write original chart bytes");
  std::filesystem::remove(path);
  path = archive_file::makeVirtualPath(archive, inner);
  fixture.result.score.chartPath = fspath_to_utf8(path);
  fixture.result.resultFingerprint = result_persistence::modernResultFingerprint(fixture.result);
  return archive;
}

void testPreparedReplayReuseAndOwnership(bool mismatchingReplay = false,
                                         HeaderVariant headers = HeaderVariant::Ordinary,
                                         std::string_view archiveExtension = {}) {
  Fixture fixture(true, headers);
  const auto archive = archiveExtension.empty() ? std::filesystem::path{}
                                                : moveChartIntoArchive(fixture, archiveExtension);
  const int noteCount = headers == HeaderVariant::RevisedBom ? 6 : 5;
  ReplayRepository repository(fixture.directory / "replay.db");
  require(repository.EnsureSchema(), "repository schema initializes");
  std::string diagnostic;
  auto setup = replay::captureLocalReplaySetup(
      {.chart = {.md5 = fixture.result.score.chartMd5,
                 .sha256 = fixture.result.score.chartSha256,
                 .keyMode = 7},
       .longNoteMode = 1}, fixture.result.score.provenance, diagnostic);
  require(setup.has_value(), "real MIRROR replay setup captures: " + diagnostic);
  replay::ReplayChartDocument document{
      .playback = {.setup = *setup},
      .timeBounds = {.completionSongTimeMicros = 5'000'000},
  };
  auto runtimeSetup = replay::makeReplayDataFromSetup(
      *setup, fixture.result.score.provenance, fixture.record.meta, diagnostic);
  require(runtimeSetup.has_value(), "MIRROR runtime setup projects: " + diagnostic);
  std::atomic_bool cancelled{false};
  auto chart = play_options::prepareReplayChart(
      fixture.record.meta.BmsPath, *runtimeSetup, cancelled, &diagnostic);
  require(chart != nullptr, "MIRROR fixture prepares: " + diagnostic);
  for (const auto *measure : chart->Measures) {
    for (const auto *timeline : measure->TimeLines) {
      for (const auto *note : timeline->Notes) {
        if (!note) continue;
        document.playback.input.push_back({
            .songTimeMicros = timeline->Timing,
            .control = {.kind = replay::LogicalControlKind::Lane,
                        .player = 1, .lane = note->Lane},
            .pressed = true});
        document.playback.input.push_back({
            .songTimeMicros = timeline->Timing + 10'000,
            .control = {.kind = replay::LogicalControlKind::Lane,
                        .player = 1, .lane = note->Lane},
            .pressed = false});
      }
    }
  }
  std::stable_sort(document.playback.input.begin(), document.playback.input.end(),
      [](const auto &left, const auto &right) {
        return left.songTimeMicros < right.songTimeMicros;
      });
  document.timeBounds.completionSongTimeMicros = chart->Meta.TotalLength + 1'000'000;
  const auto judged = replay::ReplayPlaybackMaterializer::materializeForConsumers(
      document, fixture.result, *chart);
  require(judged.judgedResult.has_value(),
          "real gameplay judges the MIRROR replay fixture: " + judged.diagnostic);
  fixture.result = *judged.judgedResult;
  const int expectedScore = fixture.result.score.score;
  require(expectedScore == 2 * noteCount && fixture.result.score.pGreat == noteCount,
          "MIRROR input genuinely judges every chart note");
  require(replay::ReplayPlaybackMaterializer::materializeForConsumers(
              document, fixture.result, *chart).matched(),
          "generated saved facts match the genuine replay before persistence");
  if (mismatchingReplay) document.playback.input.clear();
  replay::BeatorajaReplayCodec codec;
  const auto bytes = codec.encodeChart(document, fixture.result.playedAtUnixMillis,
                                        diagnostic);
  require(bytes.has_value(), "real replay codec encodes: " + diagnostic);
  const auto stem = replay::chartStem(fixture.result.score.chartSha256, 1, false,
                                      diagnostic);
  require(stem.has_value(), "chart replay path derives");
  const auto reserved = repository.ReserveModernReplayPath(
      fixture.result.attemptId, *stem, fixture.result.playedAtUnixMillis);
  require(reserved.reservation.has_value(), "repository reserves replay attachment");
  replay::ReplayFileStore store(repository.GetResolvedProfileRoot());
  const auto fileReservation = store.reserve(reserved.reservation->identity, *bytes,
                                               fixture.result.attemptId);
  require(fileReservation.reservation.has_value(), "file store reserves replay bytes");
  const auto installed = store.install(*fileReservation.reservation, *bytes,
      [&](const replay::ReplayFileOwnershipReceipt &receipt, std::string &) {
        return repository.RecordModernReplayInstallIntent(*reserved.reservation, receipt)
                   .status == ModernReplayOwnershipRecordStatus::Recorded;
      });
  require(installed.file.has_value(), "file store installs verified replay bytes");
  fixture.stageResult(repository, ModernReplayFileAttachment{
      .identity = reserved.reservation->identity,
      .metadata = installed.file->metadata,
  });
  repository.Shutdown();
  require(repository.EnsureSchema(), "reopen the result and its installed replay");
  const auto reopened = repository.LoadModernChartResultByAttempt(fixture.result.attemptId);
  require(reopened.record &&
              reopened.record->result.resultFingerprint == fixture.result.resultFingerprint &&
              reopened.record->result.score.provenance == fixture.result.score.provenance &&
              reopened.record->result.score.provenance.wireSchemaVersion() ==
                  (headers == HeaderVariant::RevisedBom ? 7 : 6),
          "prior and revised header generations retain their saved wire format and facts");
  if (!archive.empty()) {
    auto &path = fixture.record.meta.BmsPath;
    const auto savedPath = path;
    const auto verify = [&] {
      const auto watch = replay::makeRuntimeChartReplayConsumer(repository).load(
          *reopened.record, path, cancelled);
      require(watch.ready() && !watch.replayData->staleResult && watch.chart->Meta.BmsPath == path,
              "archived and moved charts replay the same MIRROR inputs: " + watch.diagnostic);
      const auto retry = play_options::parseChartForRetry(
          *watch.replayData, fixture.record.meta, cancelled, true);
      require(retry && retry->Meta.BmsPath == path && retry->Meta.SHA256 == fixture.result.score.chartSha256,
              "Retry Same verifies the current location");
      const auto attempt = repository.LoadModernChartResultByAttempt(fixture.result.attemptId);
      const auto attachment = store.readVerified(installed.file->metadata);
      require(attempt.record == reopened.record && attempt.record->result.score.chartPath == fspath_to_utf8(savedPath) &&
                  attachment.bytes && std::ranges::equal(*attachment.bytes, *bytes),
              "moving a chart preserves the saved archive path, score, fingerprint, reference and BRD bytes");
    };
    verify();
    const auto output = archive_file::unzipArchiveFully(archive, fixture.directory, &diagnostic);
    require(output.has_value(), "extract replay source: " + diagnostic);
    std::filesystem::remove(archive);
    path = output->outputFolder / "song/chart.bms";
    verify();
    const auto moved = fixture.directory / "moved.bms";
    std::filesystem::rename(path, moved);
    path = moved;
    verify();
  }
  // Simulate upgrading with a catalogue that has already refreshed, or the
  // reverse ordering. Playback must use the stage that owns the score.
  if (headers != HeaderVariant::Ordinary) {
    fixture.record.meta.UsesRevisedBmsHeaders = headers == HeaderVariant::PriorBom;
    fixture.record.meta.TotalNotes = headers == HeaderVariant::PriorBom ? 6 : 5;
  }
  auto prepared = chart_records::prepareChartResult(repository, fixture.record,
                                                     fixture.result.attemptId, cancelled);
  if (mismatchingReplay) {
    const auto saved = repository.LoadModernChartResultByAttempt(fixture.result.attemptId);
    require(saved.record.has_value(), "mismatching replay keeps its saved result");
    const auto rejudged = replay::makeRuntimeChartReplayConsumer(repository).load(
        *saved.record, fixture.record.meta.BmsPath, cancelled);
    require(rejudged.ready() && rejudged.replayData->staleResult &&
                !rejudged.diagnostic.empty(),
            "genuine saved score and empty replay remain playable with a stale result diagnostic");
    require(prepared.completion && prepared.completion->retryData &&
                prepared.completion->retryData->staleResult &&
                prepared.completion->view.state.getScore() == expectedScore &&
                prepared.completion->view.result.resultFingerprint ==
                    fixture.result.resultFingerprint &&
                saved.record->result.resultFingerprint == fixture.result.resultFingerprint,
            "stale replay retains Retry Same while preserving durable saved facts");
    return;
  }
  require(prepared.completion && prepared.completion->retryData,
          "verified replay is retained by the prepared result");
  auto completion = prepared.completion;
  require(noteCountInLane(*completion->view.chart, 0) == 1 &&
              noteCountInLane(*completion->view.chart, 6) == 4 &&
              completion->retryData->playOption == "MIRROR",
          "result recall reuses the prepared MIRROR chart instead of reparsing original lanes");
  const auto replayPath = repository.GetResolvedProfileRoot() /
                         installed.file->metadata.relativePath;
  std::filesystem::remove(replayPath);
  prepared = {};
  require(completion->retryData->provenance == fixture.result.score.provenance &&
              !completion->retryData->staleResult &&
              completion->view.chart->Meta.TotalNotes == noteCount,
          "replay and chart ownership survives worker outcome destruction and replay deletion");
  auto fallback = chart_records::prepareChartResult(repository, fixture.record,
                                                     fixture.result.attemptId, cancelled);
  require(fallback.completion && !fallback.completion->retryData &&
              fallback.completion->view.state.getScore() == expectedScore,
          "a missing optional replay falls back to the durable saved result");
}

void testFailuresAndCancellation() {
  Fixture fixture;
  ReplayRepository repository(fixture.directory / "replay.db");
  require(repository.EnsureSchema(), "repository schema initializes");
  std::atomic_bool cancelled{false};
  auto missing = chart_records::prepareChartResult(repository, fixture.record,
                                                    fixture.result.attemptId, cancelled);
  require(!missing.completion && !missing.diagnostic.empty(),
          "missing exact attempts return diagnostics without publishing a result");
  fixture.stageResult(repository);
  std::filesystem::remove(fixture.record.meta.BmsPath);
  auto deleted = chart_records::prepareChartResult(repository, fixture.record,
                                                    fixture.result.attemptId, cancelled);
  require(!deleted.completion && !deleted.diagnostic.empty(),
          "a missing current chart cannot publish a partially reconstructed result");
  cancelled.store(true);
  auto stopped = chart_records::prepareChartResult(repository, fixture.record,
                                                    fixture.result.attemptId, cancelled);
  require(!stopped.completion && stopped.diagnostic.empty(),
          "cancelled work publishes neither result nor failure notification");
}
#endif
} // namespace

int main() {
  try {
#if HAS_CHART_RECORD_ACTIONS
    testHistoricalMaximumDoesNotPublishCurrentGraphs();
    testBmsHeaderRevisionFollowsTheSavedStage();
    testHistoricalPmsMappingUsesVerifiedSavedKeyMode();
    testRetryRejectsReplacedSourceAndRecoversAnIndexedMove();
    testResultOnlyFallbackAndLifetime();
    testPreparedReplayReuseAndOwnership();
    testPreparedReplayReuseAndOwnership(true);
    testPreparedReplayReuseAndOwnership(false, HeaderVariant::PriorBom);
    testPreparedReplayReuseAndOwnership(false, HeaderVariant::RevisedBom);
    for (const auto extension : {".zip", ".tar"})
      testPreparedReplayReuseAndOwnership(false, HeaderVariant::Ordinary, extension);
    testFailuresAndCancellation();
#else
    require(false, "shared chart record actions are not implemented");
#endif
  } catch (const std::exception &error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
  }
  std::cout << "chart record actions tests passed\n";
}
