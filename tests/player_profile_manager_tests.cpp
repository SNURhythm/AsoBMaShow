#include "../src/AppSettingsStore.h"
#include "../src/skin/package/SkinPathPolicy.h"
#include "../src/AtomicFile.h"
#include "../src/PlayerProfileManager.h"
#include "../src/ProfileDatabaseTools.h"
#include "../src/repositories/ReplayRepository.h"
#include "../src/repositories/ScoreRepository.h"
#include "../src/replay/ReplayFileStore.h"
#include "../src/input/InputProfileStore.h"
#include "../src/practice/PracticePresetStore.h"
#include "../src/sqlite3.h"
#include "../yoga/lib/nlohmann/json.hpp"
#include "ReplayLegacyFixture.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {
int failures = 0;

void expect(bool condition, const std::string &message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
  }
}

class TempDirectory {
public:
  explicit TempDirectory(
      std::string_view label = "profile",
      std::optional<std::filesystem::path> firstCandidate = std::nullopt) {
    static std::atomic<unsigned long long> sequence{0};
    constexpr unsigned int kMaxAttempts = 32;
    for (unsigned int attempt = 0; attempt < kMaxAttempts; ++attempt) {
      const auto candidate =
          firstCandidate && attempt == 0
              ? *firstCandidate
              : std::filesystem::temp_directory_path() /
                    ("asobmashow-" + std::string(label) + "-" +
                     std::to_string(std::chrono::steady_clock::now()
                                        .time_since_epoch()
                                        .count()) +
                     "-" + std::to_string(sequence.fetch_add(1)));
      std::error_code error;
      if (std::filesystem::create_directory(candidate, error)) {
        path_ = candidate;
        return;
      }
      if (error && error != std::errc::file_exists) {
        throw std::filesystem::filesystem_error(
            "create temporary directory", candidate, error);
      }
    }
    throw std::filesystem::filesystem_error(
        "create unique temporary directory",
        std::filesystem::temp_directory_path(),
        std::make_error_code(std::errc::file_exists));
  }

  ~TempDirectory() {
    std::error_code ignored;
    std::filesystem::remove_all(path_, ignored);
  }

  [[nodiscard]] const std::filesystem::path &path() const { return path_; }

private:
  std::filesystem::path path_;
};

void testTempDirectoryRetriesOccupiedCandidate() {
  TempDirectory parent("temp-directory-collision-parent");
  const auto occupied =
      parent.path() / "asobmashow-temp-directory-profile-collision-0-0";
  std::error_code error;
  std::filesystem::remove_all(occupied, error);
  std::filesystem::create_directory(occupied, error);
  expect(!error, "temporary directory collision fixture creates");
  if (error) {
    return;
  }

  {
    TempDirectory temp("temp-directory-collision", occupied);
    expect(temp.path() != occupied,
           "temporary directory retries an occupied candidate");
    expect(std::filesystem::is_directory(temp.path()),
           "temporary directory claims a new private root");
  }

  std::filesystem::remove_all(occupied, error);
  expect(!error, "temporary directory collision fixture cleans up");
}

std::filesystem::path fixture(std::string_view name) {
  return std::filesystem::path(__FILE__).parent_path() / "fixtures" /
         "profiles" / name;
}

void writeFile(const std::filesystem::path &path, std::string_view contents) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output.write(contents.data(), static_cast<std::streamsize>(contents.size()));
}

std::string readFile(const std::filesystem::path &path) {
  std::ifstream input(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(input),
          std::istreambuf_iterator<char>()};
}

std::string repeated(char value, std::size_t count) {
  return std::string(count, value);
}

result_persistence::ModernChartResult modernReplayResult(int suffix,
                                                         char hash) {
  result_persistence::ModernChartResult value;
  value.attemptId =
      "123e4567-e89b-42d3-a456-42661417400" + std::to_string(suffix);
  value.score.chartPath = "library/chart.bms";
  value.score.chartMd5 = repeated(hash, 32);
  value.score.chartSha256 = repeated(hash, 64);
  value.score.chartTitle = "Transfer Title";
  value.score.chartArtist = "Transfer Artist";
  value.score.longNoteMode = 1;
  value.score.score = 7;
  value.score.maxScore = 10;
  value.score.maxCombo = 4;
  value.score.comboBreak = 1;
  value.score.pGreat = 3;
  value.score.great = 1;
  value.score.good = 1;
  value.score.finalGauge = 82.5F;
  value.score.clearType = kClearTypeNormalClearRank;
  value.score.provenance = ScoreProvenance::Legacy();
  value.keyMode = 7;
  value.adoptedGaugeType = GaugeType::Normal;
  value.adoptedGaugeHistory = {20.0F, 82.5F};
  value.playedAtUnixMillis = 1'700'000'000'000LL + suffix;
  value.resultFingerprint = result_persistence::modernResultFingerprint(value);
  return value;
}

ModernReplayFileReference installModernReplay(const PlayerProfilePaths &paths,
                                              ReplayRepository &repository,
                                              int suffix, char hash,
                                              bool userDeleted = false) {
  const auto result = modernReplayResult(suffix, hash);
  const auto reserved = repository.ReserveModernReplayPath(
      result.attemptId, result.score.chartSha256, result.playedAtUnixMillis);
  expect(reserved.status == ModernReplayReservationStatus::Reserved &&
             reserved.reservation,
         "profile transfer replay path reserves");
  const std::string payload = "profile replay " + std::to_string(suffix);
  const auto raw = std::as_bytes(std::span(payload.data(), payload.size()));
  const std::vector<std::byte> bytes(raw.begin(), raw.end());
  replay::ReplayFileStore store(paths.root);
  const auto fileReservation =
      store.reserve(reserved.reservation->identity, bytes, result.attemptId);
  const auto installed = store.install(*fileReservation.reservation, bytes);
  expect(installed.file.has_value(), "profile transfer replay installs");
  const ModernReplayFileAttachment attachment{
      .identity = reserved.reservation->identity,
      .metadata = installed.file->metadata};
  expect(repository.StageModernChartResult(result, std::nullopt, attachment, {})
                 .status == ModernChartStageStatus::Staged,
         "profile transfer modern result stages");
  auto loaded = repository.LoadModernChartResultByAttempt(result.attemptId);
  expect(loaded.record && loaded.record->replayFile,
         "profile transfer replay reference reloads");
  ModernReplayFileReference reference = *loaded.record->replayFile;
  if (userDeleted) {
    expect(repository
                   .MarkModernReplayFileUserDeleted(
                       ModernReplayOwnerKind::ChartResult, result.attemptId,
                       reference)
                   .status == ModernReplayFileMutationStatus::Changed,
           "profile transfer deletion state persists");
    reference.userDeleted = true;
  }
  return reference;
}

std::string validPracticePresetJson(std::string_view hash) {
  const nlohmann::json configuration = {
      {"chartSha256", hash},
      {"startMicros", 0},
      {"endMicros", 1'000'000},
      {"loop", false},
      {"countInBeats", 4},
      {"gaugeType", "normal"},
      {"gaugeAutoShift", false},
      {"startingGaugePercent", nullptr},
      {"judge", {{"kind", 0}, {"scalePercent", 100}}},
      {"playback", {{"percent", 100}, {"mode", 0}}},
  };
  return nlohmann::json{{"schemaVersion", 1},
                        {"chartSha256", hash},
                        {"lastUsed", configuration},
                        {"named", nlohmann::json::array()}}
             .dump() +
         "\n";
}

bool execute(sqlite3 *database, const char *sql) {
  char *error = nullptr;
  const int rc = sqlite3_exec(database, sql, nullptr, nullptr, &error);
  if (rc != SQLITE_OK) {
    std::cerr << "SQL failure: " << (error == nullptr ? "unknown" : error)
              << '\n';
    sqlite3_free(error);
    return false;
  }
  return true;
}

struct DatabaseCloser {
  void operator()(sqlite3 *database) const {
    if (database != nullptr) {
      sqlite3_close(database);
    }
  }
};
using Database = std::unique_ptr<sqlite3, DatabaseCloser>;

Database openDatabase(const std::filesystem::path &path) {
  sqlite3 *raw = nullptr;
  if (sqlite3_open(path.string().c_str(), &raw) != SQLITE_OK) {
    if (raw != nullptr) {
      std::cerr << "Unable to open test database: " << sqlite3_errmsg(raw)
                << '\n';
      sqlite3_close(raw);
    }
    return {};
  }
  return Database(raw);
}

void setReplayCodecVersion(const std::filesystem::path &path,
                           std::int64_t referenceId, int codecVersion) {
  auto database = openDatabase(path);
  expect(database != nullptr, "future-codec replay database opens");
  const std::string sql = "UPDATE modern_replay_files SET codec_version=" +
                          std::to_string(codecVersion) +
                          " WHERE id=" + std::to_string(referenceId);
  expect(database && execute(database.get(), sql.c_str()) &&
             sqlite3_changes(database.get()) == 1,
         "future-codec replay metadata updates within the schema contract");
}

PlayerProfileManagerDependencies
dependenciesFor(std::string uuid = "11111111-1111-4111-8111-111111111111",
                std::string timestamp = "2026-07-10T12:34:56Z") {
  PlayerProfileManagerDependencies dependencies;
  dependencies.generateUuid = [uuid = std::move(uuid)] { return uuid; };
  dependencies.utcNow = [timestamp = std::move(timestamp)] {
    return timestamp;
  };
  return dependencies;
}

std::vector<std::filesystem::path>
stagingDirectories(const std::filesystem::path &root) {
  std::vector<std::filesystem::path> result;
  const auto profiles = root / "profiles";
  std::error_code error;
  if (!std::filesystem::exists(profiles, error)) {
    return result;
  }
  for (const auto &entry : std::filesystem::directory_iterator(profiles)) {
    if (entry.path().filename().string().starts_with(".staging-")) {
      result.push_back(entry.path());
    }
  }
  return result;
}

bool removeTree(const std::filesystem::path &path, std::string &errorMessage) {
  std::error_code error;
  std::filesystem::remove_all(path, error);
  if (error) {
    errorMessage = "unable to remove test tree: " + error.message();
    return false;
  }
  return true;
}

struct LegacyData {
  Database scoreConnection;
  Database replayConnection;
};

LegacyData seedLegacyData(const std::filesystem::path &root) {
  std::filesystem::create_directories(root / "db");
  std::filesystem::copy_file(fixture("legacy-settings.cfg"),
                             root / "settings.cfg",
                             std::filesystem::copy_options::overwrite_existing);

  const auto scorePath = root / "db" / "score.db";
  const auto replayPath = root / "db" / "replay.db";
  ScoreRepository scoreHelper(scorePath);
  expect(scoreHelper.EnsureSchema(), "legacy score schema initializes");

  LegacyData result{openDatabase(scorePath), openDatabase(replayPath)};
  expect(result.scoreConnection != nullptr, "legacy score database opens");
  expect(result.replayConnection != nullptr, "legacy replay database opens");
  if (!result.scoreConnection || !result.replayConnection) {
    return result;
  }
  std::string replayFixtureError;
  expect(replay_legacy_fixture::createVersion2Schema(
             result.replayConnection.get(), 2, replayFixtureError),
         "legacy replay schema initializes: " + replayFixtureError);

  expect(execute(result.scoreConnection.get(), "PRAGMA journal_mode=WAL"),
         "score database enters WAL mode");
  expect(execute(result.scoreConnection.get(), "PRAGMA wal_autocheckpoint=0"),
         "score auto-checkpoint is disabled");
  expect(
      execute(
          result.scoreConnection.get(),
          "INSERT INTO scores (chart_path,chart_md5,chart_sha256,ln_mode,"
          "chart_title,chart_artist,score,max_score,max_combo,combo_break,"
          "pgreat,great,good,bad,poor,kpoor,fast,slow,final_gauge,clear_type) "
          "VALUES ('legacy.bms','0123456789abcdef0123456789abcdef',"
          "'aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa',"
          "0,'Legacy Song','Legacy Artist',100,200,3,4,5,6,7,8,9,10,11,12,"
          "0.75,2)"),
      "WAL-backed score row inserts");
  expect(
      execute(result.scoreConnection.get(),
              "INSERT INTO course_scores (course_id,course_key,course_name,"
              "course_group_name,constraint_json,gauge_type,gauge_profile,"
              "gauge_auto_shift,play_option,assist_option,completed_charts,"
              "total_charts,score,max_score,max_combo,combo_break,pgreat,great,"
              "good,bad,poor,kpoor,fast,slow,final_gauge,clear_type) VALUES "
              "(7,'course-key','Legacy Course','Group','[]',0,0,0,'OFF','OFF',"
              "1,1,100,200,3,4,5,6,7,8,9,10,11,12,0.5,2)"),
      "WAL-backed course score row inserts");

  expect(execute(result.replayConnection.get(), "PRAGMA journal_mode=WAL"),
         "replay database enters WAL mode");
  expect(execute(result.replayConnection.get(), "PRAGMA wal_autocheckpoint=0"),
         "replay auto-checkpoint is disabled");
  expect(
      execute(
          result.replayConnection.get(),
          "INSERT INTO replays (chart_path,chart_md5,chart_sha256,"
          "chart_title,chart_artist,ln_mode,gauge_type,gauge_auto_shift,"
          "final_score,max_combo,final_gauge,clear_type,assist_option) VALUES "
          "('legacy.bms','0123456789abcdef0123456789abcdef',"
          "'aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa',"
          "'Legacy Song','Legacy Artist',0,0,0,100,3,0.75,2,'OFF')"),
      "WAL-backed replay row inserts");
  expect(
      execute(result.replayConnection.get(),
              "INSERT INTO replay_events (replay_id,event_index,action,lane,"
              "note_time_micros,song_time_micros,judge_time_micros,judgement,"
              "diff_micros,gauge,gauge_type,combo,score) VALUES "
              "(1,0,1,2,1000,1000,1000,0,0,0.75,0,1,2)"),
      "WAL-backed replay event row inserts");
  expect(
      execute(result.replayConnection.get(),
              "INSERT INTO course_replays(id,course_id,course_name,"
              "course_group_name,constraint_json,gauge_type,gauge_profile,"
              "gauge_auto_shift,ln_mode,requested_play_option,assist_option,"
              "final_score,max_combo,final_gauge,clear_type,completed_charts,"
              "total_charts) VALUES(7,7,'Legacy Course','Group','[]',0,0,0,0,"
              "'OFF','OFF',100,3,0.5,2,1,2);"
              "INSERT INTO course_replay_stages(course_replay_id,stage_index,"
              "replay_id,rest_micros_after_stage) VALUES(7,0,1,123456)"),
      "WAL-backed course replay header and stage insert");
  return result;
}

std::int64_t rowCount(const std::filesystem::path &database,
                      std::string_view table) {
  std::string error;
  const auto count = sqliteTableRowCount(database, table, error);
  expect(count.has_value(),
         "row count for " + std::string(table) + " succeeds: " + error);
  return count.value_or(-1);
}

std::int64_t matchingRowCount(const std::filesystem::path &database,
                              std::string_view query) {
  Database connection = openDatabase(database);
  expect(connection != nullptr, "matching row count database opens");
  if (!connection) {
    return -1;
  }
  sqlite3_stmt *raw = nullptr;
  const std::string sql(query);
  if (sqlite3_prepare_v2(connection.get(), sql.c_str(), -1, &raw, nullptr) !=
      SQLITE_OK) {
    expect(false, "matching row count query prepares");
    return -1;
  }
  std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(
      raw, sqlite3_finalize);
  if (sqlite3_step(statement.get()) != SQLITE_ROW) {
    expect(false, "matching row count query returns a row");
    return -1;
  }
  return sqlite3_column_int64(statement.get(), 0);
}

void seedIrOperationalState(const std::filesystem::path &path,
                            std::string_view label) {
  ReplayRepository repository(path);
  expect(repository.EnsureSchema(),
         std::string(label) + " IR outbox schema initializes");
  const auto modern = modernReplayResult(9, 'd');
  const auto staged =
      repository.StageModernChartResult(modern, std::nullopt, std::nullopt, {});
  expect(staged.status == ModernChartStageStatus::Staged && staged.receipt,
         std::string(label) + " modern IR receipt owner stages");
  const int modernResultId =
      staged.receipt.has_value() ? staged.receipt->resultId : 0;
  repository.Shutdown();
  Database database = openDatabase(path);
  expect(database != nullptr, std::string(label) + " IR outbox database opens");
  if (!database) {
    return;
  }
  expect(
      execute(
          database.get(),
          "INSERT INTO ir_outbox(provider_id,attempt_id,chart_md5,"
          "chart_sha256,payload_json,ruleset_id,ruleset_revision,"
          "validation_fingerprint,state,local_result_ready,"
          "next_attempt_at_ms,remote_job_id,remote_origin,created_at_ms,"
          "updated_at_ms,completed_at_ms) VALUES"
          "('tachi','10000000-0000-4000-8000-000000000001',NULL,"
          "'aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa',"
          "'{\"score\":1}','test-rules',1,lower(hex(zeroblob(32))),"
          "0,1,NULL,NULL,NULL,1000,1000,NULL),"
          "('archive_readonly','10000000-0000-4000-8000-000000000002',NULL,"
          "'bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb',"
          "'{\"score\":2}','test-rules',1,lower(hex(zeroblob(32))),"
          "2,1,3000,'job-2','https://example.invalid',"
          "2000,2000,NULL),"
          "('tachi_backup','10000000-0000-4000-8000-000000000003',NULL,"
          "'cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc',"
          "'{\"score\":3}','test-rules',1,lower(hex(zeroblob(32))),"
          "5,1,NULL,NULL,NULL,3000,3000,3000)"),
      std::string(label) + " pending, deferred, and succeeded IR rows seed");
  const std::string receiptAndRemoteSql =
      "INSERT INTO ir_submission_receipts(provider_id,server_origin,"
      "modern_chart_result_id,attempt_id,chart_md5,chart_sha256,"
      "confirmation_source,confirmed_at_ms) VALUES('tachi',"
      "'https://boku.tachi.ac'," +
      std::to_string(modernResultId) + ", '" + modern.attemptId + "','" +
      modern.score.chartMd5 + "','" + modern.score.chartSha256 +
      "',"
      "1,4000);"
      "INSERT INTO ir_remote_scores(provider_id,server_origin,"
      "remote_score_id,remote_user_id,game,remote_chart_id,chart_md5,"
      "chart_sha256,title,artist,note_count,score,lamp_rank,service,"
      "time_added_ms,sync_generation) VALUES('tachi',"
      "'https://boku.tachi.ac','remote-score',42,'bms-7k','remote-chart',"
      "'dddddddddddddddddddddddddddddddd',"
      "'dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd',"
      "'Remote Song','Remote Artist',1,1,0,'Bokutachi',4000,1)";
  expect(execute(database.get(), receiptAndRemoteSql.c_str()),
         std::string(label) + " account-scoped IR evidence and mirror seed");
}

void seedImportedIrScore(const std::filesystem::path &path,
                         std::string_view label) {
  Database database = openDatabase(path);
  expect(database != nullptr,
         std::string(label) + " imported IR score database opens");
  if (!database) {
    return;
  }
  expect(
      execute(
          database.get(),
          "INSERT INTO scores(chart_sha256,score,max_score,max_combo,"
          "combo_break,pgreat,great,good,bad,poor,kpoor,fast,slow,"
          "final_gauge,clear_type,score_source,source_provider_id,"
          "source_server_origin,source_remote_score_id,"
          "source_sync_generation) VALUES("
          "'eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee',"
          "1,2,1,0,0,1,0,0,0,0,0,0,0.0,0,1,'tachi',"
          "'https://boku.tachi.ac','remote-score',1)"),
      std::string(label) + " imported IR score projection seeds");
}

void seedLegacySummaryHistory(const std::filesystem::path &path,
                              std::string_view label) {
  Database database = openDatabase(path);
  expect(database != nullptr,
         std::string(label) + " legacy summary database opens");
  if (!database) {
    return;
  }
  expect(
      execute(
          database.get(),
          "INSERT INTO legacy_chart_result_summaries(legacy_replay_id,"
          "chart_path,chart_md5,chart_sha256,chart_title,chart_artist,"
          "long_note_mode,final_score,max_combo,final_gauge,clear_type,"
          "created_at,partial) VALUES(91,'summary-chart.bms',"
          "'0123456789abcdef0123456789abcdef',"
          "'ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff',"
          "'Summary Chart','Artist',0,123,45,70.0,200,'2026-07-01',0);"
          "INSERT INTO legacy_course_result_summaries(legacy_course_replay_id,"
          "legacy_course_id,course_key,course_name,course_group_name,"
          "constraint_json,final_score,max_combo,final_gauge,clear_type,"
          "completed_charts,total_charts,created_at,partial) VALUES"
          "(92,7,NULL,'Partial Summary Course','Group','[]',NULL,45,70.0,200,"
          "1,2,'2026-07-02',1)"),
      std::string(label) + " chart and partial course summaries seed");
}

bool directoryContains(const std::filesystem::path &root,
                       std::string_view needle) {
  std::error_code error;
  for (std::filesystem::recursive_directory_iterator iterator(root, error), end;
       !error && iterator != end; iterator.increment(error)) {
    if (iterator->is_regular_file(error) && !error &&
        readFile(iterator->path()).find(needle) != std::string::npos) {
      return true;
    }
  }
  return false;
}

void setDatabaseVersion(const std::filesystem::path &path, int version,
                        std::string_view label) {
  Database database = openDatabase(path);
  expect(database != nullptr, std::string(label) + " database opens");
  if (!database) {
    return;
  }
  expect(execute(database.get(),
                 ("PRAGMA user_version=" + std::to_string(version)).c_str()),
         std::string(label) + " database version updates");
}

void seedSupportedOlderProfile(const PlayerProfilePaths &paths,
                               std::string_view label) {
  Database scores = openDatabase(paths.scoresDb);
  expect(scores != nullptr,
         std::string(label) + " score marker database opens");
  if (!scores) {
    return;
  }
  expect(execute(scores.get(),
                 "CREATE TABLE validation_policy_marker(value TEXT);"
                 "INSERT INTO validation_policy_marker VALUES('score')"),
         std::string(label) + " score marker is written");
  scores.reset();
  setDatabaseVersion(paths.scoresDb, 5, std::string(label) + " score");
  std::string replayError;
  expect(
      replay_legacy_fixture::replaceWithVersion2Database(
          paths.replaysDb, 3,
          "CREATE TABLE validation_policy_marker(value TEXT);"
          "INSERT INTO validation_policy_marker VALUES('replay');"
          "INSERT INTO replays(id,chart_path,chart_md5,chart_sha256,"
          "chart_title,chart_artist,ln_mode,gauge_type,gauge_auto_shift,"
          "final_score,max_combo,final_gauge,clear_type) VALUES(11,"
          "'legacy.bms','0123456789abcdef0123456789abcdef',"
          "'aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa',"
          "'Legacy','Artist',0,0,0,123,7,50.0,200);"
          "INSERT INTO course_replays(id,course_id,course_name,"
          "course_group_name,constraint_json,gauge_type,gauge_profile,"
          "gauge_auto_shift,ln_mode,final_score,max_combo,final_gauge,"
          "clear_type,completed_charts,total_charts) VALUES(21,7,'Course',"
          "'Group','[]',0,0,0,0,456,8,60.0,200,1,2)",
          replayError),
      std::string(label) + " replay v3 fixture is written: " + replayError);
}

void expectSupportedOlderPayload(const PlayerProfilePaths &paths,
                                 std::string_view label) {
  std::string error;
  expect(sqliteDatabaseUserVersion(paths.scoresDb, error) == 5,
         std::string(label) + " keeps score schema version 5: " + error);
  error.clear();
  expect(sqliteDatabaseUserVersion(paths.replaysDb, error) == 3,
         std::string(label) + " keeps replay schema version 3: " + error);
  expect(rowCount(paths.scoresDb, "validation_policy_marker") == 1,
         std::string(label) + " keeps the score marker row");
  expect(rowCount(paths.replaysDb, "validation_policy_marker") == 1,
         std::string(label) + " keeps the replay marker row");
}

std::vector<std::filesystem::path>
profileTransactionArtifacts(const std::filesystem::path &root) {
  std::vector<std::filesystem::path> result;
  const auto profiles = root / "profiles";
  std::error_code error;
  if (!std::filesystem::exists(profiles, error)) {
    expect(!error, "profile transaction artifact root inspection succeeds");
    return result;
  }
  std::filesystem::directory_iterator iterator(profiles, error);
  expect(!error, "profile transaction artifact enumeration begins");
  if (error) {
    return result;
  }
  for (const auto &entry : iterator) {
    const std::string filename = entry.path().filename().string();
    if (filename.starts_with(".staging-") ||
        filename.starts_with(".deleting-") ||
        filename.starts_with(".backup-")) {
      result.push_back(entry.path());
    }
  }
  std::ranges::sort(result);
  return result;
}

void testSqliteSnapshotIncludesWalAndValidatesIdentifiers() {
  TempDirectory temp("sqlite-snapshot");
  const auto source = temp.path() / "source.db";
  const auto destination = temp.path() / "destination.db";
  Database database = openDatabase(source);
  expect(database != nullptr, "snapshot source opens");
  if (!database) {
    return;
  }
  expect(execute(database.get(), "PRAGMA journal_mode=WAL"),
         "snapshot source enables WAL");
  expect(execute(database.get(), "PRAGMA wal_autocheckpoint=0"),
         "snapshot source disables auto-checkpoint");
  expect(
      execute(database.get(),
              "CREATE TABLE rows_from_wal(id INTEGER PRIMARY KEY, value TEXT)"),
      "snapshot test table creates");
  expect(execute(database.get(),
                 "INSERT INTO rows_from_wal(value) VALUES ('uncheckpointed')"),
         "snapshot WAL row inserts");

  std::string error;
  expect(snapshotSqliteDatabase(source, destination, error),
         "SQLite backup snapshot succeeds: " + error);
  expect(rowCount(destination, "rows_from_wal") == 1,
         "SQLite backup includes uncheckpointed WAL rows");
  expect(sqliteIntegrityCheck(destination, error),
         "snapshot passes integrity check: " + error);
  expect(!sqliteTableRowCount(destination, "rows_from_wal; DROP TABLE x", error)
              .has_value(),
         "unsafe table identifiers are rejected");
}

void testFirstRunCreatesMissingApplicationDataRoot() {
  TempDirectory temp("profile-missing-root");
  const auto applicationRoot = temp.path() / "AsoBMaShow";
  expect(!std::filesystem::exists(applicationRoot),
         "missing-root fixture starts without the application directory");

  PlayerProfileManager manager(applicationRoot, dependenciesFor());
  const ProfileResult initialized = manager.Initialize();

  expect(initialized.ok(),
         "first-run initialization creates a missing application root: " +
             initialized.message);
  expect(std::filesystem::is_directory(applicationRoot),
         "first-run initialization creates the application directory");
  expect(std::filesystem::is_directory(applicationRoot / "profiles"),
         "first-run initialization creates the profiles directory");
}

void testFirstRunMigrationIsLosslessAndIdempotent() {
  TempDirectory temp("profile-migration");
  LegacyData legacy = seedLegacyData(temp.path());
  std::filesystem::create_directories(temp.path() / "profiles" /
                                      ".staging-abandoned");
  writeFile(temp.path() / "profiles" / ".staging-abandoned" / "partial",
            "partial");
  std::filesystem::create_directories(temp.path() / "profiles" / ".keep-me");

  PlayerProfileManager manager(temp.path(), dependenciesFor());
  const ProfileResult initialized = manager.Initialize();
  expect(initialized.ok(),
         "first-run profile migration succeeds: " + initialized.message);
  if (!initialized.ok()) {
    return;
  }

  const auto expectedId = "11111111-1111-4111-8111-111111111111";
  expect(manager.activeProfile().id == expectedId,
         "generated UUID becomes active profile ID");
  const auto paths = manager.activePaths();
  expect(paths.root == temp.path() / "profiles" / expectedId,
         "profile root follows fixed layout");
  expect(paths.profileJson == paths.root / "profile.json" &&
             paths.settingsJson == paths.root / "settings.json" &&
             paths.inputJson == paths.root / "input.json" &&
             paths.irCredentialsJson == paths.root / "ir-credentials.json" &&
             paths.bokutachiCacheJson == paths.root / "bokutachi-cache.json" &&
             paths.scoresDb == paths.root / "scores.db" &&
             paths.replaysDb == paths.root / "replays.db",
         "all profile paths follow fixed layout");
  expect(!std::filesystem::exists(paths.irCredentialsJson),
         "migration starts without device-local IR credentials");
  expect(!std::filesystem::exists(paths.bokutachiCacheJson),
         "migration starts without a Bokutachi lookup cache");

  const auto settings = AppSettingsStore::Load(paths.settingsJson);
  expect(settings.status == AppSettingsLoadStatus::Loaded,
         "migrated settings JSON loads");
  expect(settings.settings.audioOffsetMs == -23 &&
             settings.settings.visibleTimeDurationMilliseconds == 1295 &&
             settings.settings.selectedPlayOption == "R-RANDOM" &&
             settings.settings.selectedPacemakerTarget == "AAA",
         "legacy settings convert exactly into versioned settings");
  const auto input = InputProfileStore::load(paths.inputJson);
  expect(input.status == InputProfileLoadStatus::Loaded,
         "default input profile is persisted");
  expect(!input.profile.bindings.empty(),
         "persisted input profile contains keyboard defaults");

  expect(rowCount(paths.scoresDb, "scores") == 1,
         "score rows survive migration");
  expect(rowCount(paths.scoresDb, "course_scores") == 1,
         "course score rows survive migration");
  expect(rowCount(paths.replaysDb, "legacy_chart_result_summaries") == 1,
         "legacy chart header survives as summary history");
  expect(rowCount(paths.replaysDb, "legacy_course_result_summaries") == 1,
         "legacy course header survives as summary history");
  expect(matchingRowCount(
             paths.replaysDb,
             "SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name "
             "IN('replays','replay_events','replay_touch_samples',"
             "'replay_lane_cover_events','course_replays',"
             "'course_replay_stages')") == 0,
         "legacy replay playback tables are absent after profile migration");

  std::string integrityError;
  expect(sqliteIntegrityCheck(paths.scoresDb, integrityError),
         "migrated score database is integral: " + integrityError);
  expect(sqliteIntegrityCheck(paths.replaysDb, integrityError),
         "migrated replay database is integral: " + integrityError);
  expect(std::filesystem::exists(temp.path() / "settings.cfg") &&
             std::filesystem::exists(temp.path() / "db" / "score.db") &&
             std::filesystem::exists(temp.path() / "db" / "replay.db"),
         "legacy source files are retained");
  expect(stagingDirectories(temp.path()).empty(),
         "abandoned and completed staging directories are removed");
  expect(std::filesystem::exists(temp.path() / "profiles" / ".keep-me"),
         "cleanup does not remove unrelated hidden directories");

  const std::string bootstrapBefore =
      readFile(temp.path() / "active-profile.json");
  PlayerProfileManager second(
      temp.path(), dependenciesFor("22222222-2222-4222-8222-222222222222",
                                   "2026-07-11T00:00:00Z"));
  const auto secondResult = second.Initialize();
  expect(secondResult.ok(), "second initialization succeeds");
  expect(second.activeProfile().id == expectedId,
         "second initialization reuses the active profile");
  expect(second.listProfiles().size() == 1,
         "second initialization does not duplicate profiles");
  expect(readFile(temp.path() / "active-profile.json") == bootstrapBefore,
         "idempotent initialization does not rewrite bootstrap");
}

void testEveryPreFinalizeFailureCleansStaging() {
  const std::array phases = {
      ProfileMigrationPhase::PrepareStaging,
      ProfileMigrationPhase::WriteSettings,
      ProfileMigrationPhase::WriteInput,
      ProfileMigrationPhase::SnapshotScores,
      ProfileMigrationPhase::SnapshotReplays,
      ProfileMigrationPhase::EnsureScoreSchema,
      ProfileMigrationPhase::EnsureReplaySchema,
      ProfileMigrationPhase::ValidateIntegrity,
      ProfileMigrationPhase::CompareRows,
      ProfileMigrationPhase::WriteMetadata,
      ProfileMigrationPhase::FinalizeProfile,
  };

  for (const ProfileMigrationPhase phase : phases) {
    TempDirectory temp("profile-failure");
    writeFile(temp.path() / "settings.cfg", "audio_offset_ms=-17\n");
    const std::string sourceBefore = readFile(temp.path() / "settings.cfg");
    auto dependencies = dependenciesFor();
    dependencies.beforeMigrationPhase = [phase](ProfileMigrationPhase current,
                                                std::string &error) {
      if (current == phase) {
        error = "injected migration phase failure";
        return false;
      }
      return true;
    };
    PlayerProfileManager manager(temp.path(), std::move(dependencies));
    const auto result = manager.Initialize();
    expect(result.error == ProfileError::MigrationFailure,
           "injected phase returns MigrationFailure");
    expect(stagingDirectories(temp.path()).empty(),
           "injected phase cleans staging directory");
    expect(!std::filesystem::exists(temp.path() / "active-profile.json"),
           "injected phase leaves bootstrap untouched");
    expect(readFile(temp.path() / "settings.cfg") == sourceBefore,
           "injected phase leaves legacy source untouched");
  }
}

void testFinalizedOrphanRecoversAfterBootstrapFailure() {
  TempDirectory temp("profile-orphan");
  auto failingDependencies = dependenciesFor();
  failingDependencies.beforeMigrationPhase = [](ProfileMigrationPhase phase,
                                                std::string &error) {
    if (phase == ProfileMigrationPhase::WriteBootstrap) {
      error = "injected bootstrap failure";
      return false;
    }
    return true;
  };
  PlayerProfileManager first(temp.path(), std::move(failingDependencies));
  const auto failed = first.Initialize();
  expect(failed.error == ProfileError::MigrationFailure,
         "bootstrap failure reports migration failure");
  expect(!std::filesystem::exists(temp.path() / "active-profile.json"),
         "failed bootstrap is absent");
  expect(std::filesystem::exists(temp.path() / "profiles" /
                                 "11111111-1111-4111-8111-111111111111" /
                                 "profile.json"),
         "finalized profile remains available for recovery");

  PlayerProfileManager recovered(
      temp.path(), dependenciesFor("22222222-2222-4222-8222-222222222222"));
  const auto recovery = recovered.Initialize();
  expect(recovery.ok(), "orphan finalized profile is recovered");
  expect(recovered.activeProfile().id == "11111111-1111-4111-8111-111111111111",
         "orphan recovery does not create a replacement UUID");
  expect(recovered.listProfiles().size() == 1,
         "orphan recovery keeps one finalized profile");
  expect(std::filesystem::exists(temp.path() / "active-profile.json"),
         "orphan recovery recreates bootstrap");
}

void testDurableFinalizePrecedesBootstrapAndRecoversAfterSyncFailure() {
  TempDirectory temp("profile-durability");
  std::vector<std::string> operations;
  auto dependencies = dependenciesFor();
  dependencies.filesystem.syncFile = [&](const std::filesystem::path &path,
                                         std::string &error) {
    operations.push_back("file:" + path.filename().string());
    return atomic_file::syncFile(path, error);
  };
  dependencies.filesystem.syncDirectory = [&](const std::filesystem::path &path,
                                              std::string &error) {
    if (path.filename().string().starts_with(".staging-")) {
      operations.emplace_back("staging-directory");
      return atomic_file::syncDirectory(path, error);
    }
    if (path == temp.path() / "profiles") {
      operations.emplace_back("profiles-directory");
      error = "injected profiles directory sync failure";
      return false;
    }
    return atomic_file::syncDirectory(path, error);
  };
  dependencies.filesystem.durableRename = [&](const std::filesystem::path &from,
                                              const std::filesystem::path &to,
                                              std::string &error) {
    operations.emplace_back("rename-profile");
    return atomic_file::renameDurably(from, to, error);
  };
  dependencies.beforeMigrationPhase = [&](ProfileMigrationPhase phase,
                                          std::string &) {
    if (phase == ProfileMigrationPhase::WriteBootstrap) {
      operations.emplace_back("bootstrap");
    }
    return true;
  };

  PlayerProfileManager manager(temp.path(), std::move(dependencies));
  const ProfileResult failed = manager.Initialize();
  expect(failed.error == ProfileError::MigrationFailure,
         "parent sync failure reports migration failure");
  expect(!std::filesystem::exists(temp.path() / "active-profile.json"),
         "bootstrap is not written after parent sync failure");
  expect(std::ranges::find(operations, "bootstrap") == operations.end(),
         "bootstrap phase is never entered before durable finalize succeeds");

  const auto stagingSync = std::ranges::find(operations, "staging-directory");
  const auto rename = std::ranges::find(operations, "rename-profile");
  const auto parentSync = std::ranges::find(operations, "profiles-directory");
  expect(
      stagingSync != operations.end() && rename != operations.end() &&
          parentSync != operations.end() && stagingSync < rename &&
          rename < parentSync,
      "staging directory sync, rename, and profiles parent sync are ordered");
  for (const std::string_view filename :
       {"settings.json", "input.json", "scores.db", "replays.db",
        "profile.json"}) {
    const auto synced =
        std::ranges::find(operations, "file:" + std::string(filename));
    expect(synced != operations.end() && synced < stagingSync,
           std::string(filename) + " is synced before the staging directory");
  }

  const auto finalized =
      temp.path() / "profiles" / "11111111-1111-4111-8111-111111111111";
  expect(std::filesystem::exists(finalized / "profile.json"),
         "parent sync failure leaves a finalized orphan for recovery");
  PlayerProfileManager recovered(
      temp.path(), dependenciesFor("22222222-2222-4222-8222-222222222222"));
  expect(recovered.Initialize().ok(),
         "next initialization safely recovers finalized sync-failure orphan");
  expect(recovered.activeProfile().id == "11111111-1111-4111-8111-111111111111",
         "sync-failure recovery preserves the finalized profile ID");
}

void testFailedCreateCommitSyncLeavesNoVisibleProfile() {
  TempDirectory temp("profile-create-parent-sync");
  const std::string activeId = "11111111-1111-4111-8111-111111111111";
  const std::string createdId = "22222222-2222-4222-8222-222222222222";
  std::vector<std::string> uuids{activeId, createdId};
  std::size_t uuidIndex = 0;
  bool inject = false;
  bool finalRenameCompleted = false;
  bool commitSyncFailed = false;
  const auto profiles = temp.path() / "profiles";
  const auto staging = profiles / (".staging-" + createdId);
  const auto destination = profiles / createdId;

  auto dependencies = dependenciesFor();
  dependencies.generateUuid = [&] { return uuids.at(uuidIndex++); };
  dependencies.filesystem.durableRename = [&](const std::filesystem::path &from,
                                              const std::filesystem::path &to,
                                              std::string &error) {
    const bool renamed = atomic_file::renameDurably(from, to, error);
    if (inject && renamed && from == staging && to == destination) {
      finalRenameCompleted = true;
    }
    return renamed;
  };
  dependencies.filesystem.syncDirectory = [&](const std::filesystem::path &path,
                                              std::string &error) {
    if (inject && finalRenameCompleted && !commitSyncFailed &&
        path == profiles) {
      commitSyncFailed = true;
      error = "injected create commit sync failure";
      return false;
    }
    return atomic_file::syncDirectory(path, error);
  };

  PlayerProfileManager manager(temp.path(), std::move(dependencies));
  expect(manager.Initialize().ok(), "create parent-sync fixture initializes");
  const std::size_t countBefore = manager.listProfiles().size();

  inject = true;
  const ProfileResult result = manager.createProfile("Create Sync Failure");
  inject = false;
  expect(result.error == ProfileError::IoFailure,
         "failed commit sync reports create failure");
  expect(!std::filesystem::exists(manager.pathsFor(createdId).root),
         "failed create commit leaves no visible destination");
  expect(stagingDirectories(temp.path()).empty(),
         "successful create rollback cleans hidden staging");
  expect(manager.listProfiles().size() == countBefore,
         "reported create failure does not change the visible catalog");

  PlayerProfileManager recovered(
      temp.path(), dependenciesFor("33333333-3333-4333-8333-333333333333"));
  expect(recovered.Initialize().ok(),
         "create parent-sync failure reinitializes cleanly");
  expect(!std::filesystem::exists(recovered.pathsFor(createdId).root) &&
             recovered.listProfiles().size() == countBefore,
         "reinitialization preserves failed create outcome");
}

void testFailedDuplicateCommitSyncLeavesNoVisibleProfile() {
  TempDirectory temp("profile-duplicate-parent-sync");
  const std::string activeId = "11111111-1111-4111-8111-111111111111";
  const std::string duplicateId = "22222222-2222-4222-8222-222222222222";
  std::vector<std::string> uuids{activeId, duplicateId};
  std::size_t uuidIndex = 0;
  bool inject = false;
  bool finalRenameCompleted = false;
  bool commitSyncFailed = false;
  const auto profiles = temp.path() / "profiles";
  const auto staging = profiles / (".staging-" + duplicateId);
  const auto destination = profiles / duplicateId;

  auto dependencies = dependenciesFor();
  dependencies.generateUuid = [&] { return uuids.at(uuidIndex++); };
  dependencies.filesystem.durableRename = [&](const std::filesystem::path &from,
                                              const std::filesystem::path &to,
                                              std::string &error) {
    const bool renamed = atomic_file::renameDurably(from, to, error);
    if (inject && renamed && from == staging && to == destination) {
      finalRenameCompleted = true;
    }
    return renamed;
  };
  dependencies.filesystem.syncDirectory = [&](const std::filesystem::path &path,
                                              std::string &error) {
    if (inject && finalRenameCompleted && !commitSyncFailed &&
        path == profiles) {
      commitSyncFailed = true;
      error = "injected duplicate commit sync failure";
      return false;
    }
    return atomic_file::syncDirectory(path, error);
  };

  PlayerProfileManager manager(temp.path(), std::move(dependencies));
  expect(manager.Initialize().ok(),
         "duplicate parent-sync fixture initializes");
  const std::string sourceId = manager.activeProfile().id;
  const std::size_t countBefore = manager.listProfiles().size();

  inject = true;
  const ProfileResult result =
      manager.duplicateProfile(sourceId, "Duplicate Sync Failure");
  inject = false;
  expect(result.error == ProfileError::IoFailure,
         "failed commit sync reports duplicate failure");
  expect(!std::filesystem::exists(manager.pathsFor(duplicateId).root),
         "failed duplicate commit leaves no visible destination");
  expect(stagingDirectories(temp.path()).empty(),
         "successful duplicate rollback cleans hidden staging");
  expect(manager.listProfiles().size() == countBefore,
         "reported duplicate failure does not change the visible catalog");

  PlayerProfileManager recovered(
      temp.path(), dependenciesFor("33333333-3333-4333-8333-333333333333"));
  expect(recovered.Initialize().ok(),
         "duplicate parent-sync failure reinitializes cleanly");
  expect(!std::filesystem::exists(recovered.pathsFor(duplicateId).root) &&
             recovered.listProfiles().size() == countBefore,
         "reinitialization preserves failed duplicate outcome");
}

enum class NewProfileOperation { Create, Duplicate };

enum class NewProfileFault {
  FinalRenameFails,
  FinalRenameMovesThenFails,
  CommitSyncRollbackSucceeds,
  CommitSyncRollbackUnavailable,
  RollbackMovesThenFails,
  RollbackCleanupFails,
  RollbackParentSyncFails,
  RollbackUnavailableRetrySyncFails,
  AmbiguousFinalLeavesBoth,
  AmbiguousFinalRetrySyncFails,
  AmbiguousFinalLeavesInvalidDestination,
  AmbiguousFinalLeavesNeither,
  RollbackCleanupSyncFails,
  UnsafeDestinationInspection,
};

struct NewProfileFaultCase {
  NewProfileFault fault;
  std::string_view name;
  bool expectedSuccess;
  bool expectedWarning = false;
  bool expectedStagingEvidence = false;
  bool safelyInspected = true;
};

constexpr std::array kNewProfileFaultCases{
    NewProfileFaultCase{NewProfileFault::FinalRenameFails,
                        "point 0 final rename fails", false},
    NewProfileFaultCase{NewProfileFault::FinalRenameMovesThenFails,
                        "point 1 final rename moves then fails", true},
    NewProfileFaultCase{NewProfileFault::CommitSyncRollbackSucceeds,
                        "point 2 commit sync rollback succeeds", false},
    NewProfileFaultCase{NewProfileFault::CommitSyncRollbackUnavailable,
                        "point 3 commit sync rollback unavailable", true},
    NewProfileFaultCase{NewProfileFault::RollbackMovesThenFails,
                        "point 4 rollback moves then fails", false},
    NewProfileFaultCase{NewProfileFault::RollbackCleanupFails,
                        "point 5 rollback staging cleanup fails", false, false,
                        true},
    NewProfileFaultCase{NewProfileFault::RollbackParentSyncFails,
                        "point 6 rollback parent sync fails", false, false,
                        true},
    NewProfileFaultCase{NewProfileFault::RollbackUnavailableRetrySyncFails,
                        "point 7 rollback unavailable retry sync fails", true,
                        true},
    NewProfileFaultCase{NewProfileFault::AmbiguousFinalLeavesBoth,
                        "ambiguous final rename leaves destination and staging",
                        true},
    NewProfileFaultCase{NewProfileFault::AmbiguousFinalRetrySyncFails,
                        "ambiguous final rename retry sync fails", true, true},
    NewProfileFaultCase{NewProfileFault::AmbiguousFinalLeavesInvalidDestination,
                        "ambiguous final rename leaves invalid destination",
                        false, false, true},
    NewProfileFaultCase{NewProfileFault::AmbiguousFinalLeavesNeither,
                        "ambiguous final rename leaves neither path", false},
    NewProfileFaultCase{NewProfileFault::RollbackCleanupSyncFails,
                        "rollback staging cleanup sync fails", false},
    NewProfileFaultCase{NewProfileFault::UnsafeDestinationInspection,
                        "unsafe destination inspection", false, false, true,
                        false},
};

std::string faultCaseLabel(NewProfileOperation operation,
                           std::string_view name) {
  return std::string(operation == NewProfileOperation::Create ? "create "
                                                              : "duplicate ") +
         std::string(name);
}

bool hasProfile(const PlayerProfileManager &manager, std::string_view id) {
  const auto catalog = manager.listProfiles();
  return std::ranges::find(catalog, id, &PlayerProfile::id) != catalog.end();
}

void seedDuplicateFaultPayload(const PlayerProfilePaths &source) {
  auto loaded = AppSettingsStore::Load(source.settingsJson);
  expect(loaded.status == AppSettingsLoadStatus::Loaded,
         "duplicate fault source settings load");
  if (loaded.status == AppSettingsLoadStatus::Loaded) {
    loaded.settings.audioOffsetMs = 137;
    loaded.settings.selectedPlayOption = "R-RANDOM";
    std::string error;
    expect(AppSettingsStore::Save(source.settingsJson, loaded.settings, error),
           "duplicate fault source settings save: " + error);
  }

  Database scores = openDatabase(source.scoresDb);
  expect(scores != nullptr, "duplicate fault source database opens");
  if (scores) {
    expect(execute(scores.get(),
                   "CREATE TABLE profile_fault_marker(value TEXT);"
                   "INSERT INTO profile_fault_marker VALUES('source-data')"),
           "duplicate fault source database marker seeds");
  }
}

bool isCommitSyncFault(NewProfileFault fault) {
  switch (fault) {
  case NewProfileFault::CommitSyncRollbackSucceeds:
  case NewProfileFault::CommitSyncRollbackUnavailable:
  case NewProfileFault::RollbackMovesThenFails:
  case NewProfileFault::RollbackCleanupFails:
  case NewProfileFault::RollbackParentSyncFails:
  case NewProfileFault::RollbackUnavailableRetrySyncFails:
  case NewProfileFault::RollbackCleanupSyncFails:
    return true;
  default:
    return false;
  }
}

bool expectsRollbackAttempt(NewProfileFault fault) {
  return isCommitSyncFault(fault);
}

bool copyTreeForFault(const std::filesystem::path &source,
                      const std::filesystem::path &destination,
                      std::string &errorMessage) {
  std::error_code error;
  std::filesystem::copy(source, destination,
                        std::filesystem::copy_options::recursive, error);
  if (error) {
    errorMessage = "unable to copy fault tree: " + error.message();
    return false;
  }
  return true;
}

bool copyDirectoryContents(const std::filesystem::path &source,
                           const std::filesystem::path &destination,
                           std::string &errorMessage) {
  std::error_code error;
  std::filesystem::directory_iterator iterator(source, error);
  if (error) {
    errorMessage = "unable to inspect fixture tree: " + error.message();
    return false;
  }
  const std::filesystem::directory_iterator end;
  while (iterator != end) {
    const std::filesystem::directory_entry entry = *iterator;
    std::filesystem::copy(entry.path(), destination / entry.path().filename(),
                          std::filesystem::copy_options::recursive, error);
    if (error) {
      errorMessage = "unable to copy fixture tree: " + error.message();
      return false;
    }
    iterator.increment(error);
    if (error) {
      errorMessage = "unable to iterate fixture tree: " + error.message();
      return false;
    }
  }
  return true;
}

std::size_t &newProfileFaultFixtureSeedBuildCount() {
  static std::size_t count = 0;
  return count;
}

struct NewProfileFaultFixtureSeed {
  TempDirectory temp{"profile-new-fault-seed"};

  NewProfileFaultFixtureSeed() {
    ++newProfileFaultFixtureSeedBuildCount();
    PlayerProfileManager manager(
        temp.path(),
        dependenciesFor("11111111-1111-4111-8111-111111111111"));
    const ProfileResult initialized = manager.Initialize();
    expect(initialized.ok(),
           "new-profile fault fixture seed initializes: " +
               initialized.message);
    if (initialized.ok()) {
      seedDuplicateFaultPayload(manager.activePaths());
    }
  }
};

const NewProfileFaultFixtureSeed &newProfileFaultFixtureSeed() {
  static const NewProfileFaultFixtureSeed seed;
  return seed;
}

bool cloneNewProfileFaultFixture(const std::filesystem::path &destination,
                                 std::string &errorMessage) {
  return copyDirectoryContents(newProfileFaultFixtureSeed().temp.path(),
                               destination, errorMessage);
}

std::size_t newProfileFaultFixtureSeedBuildCountForTesting() {
  return newProfileFaultFixtureSeedBuildCount();
}

std::size_t &profileDeletionFaultFixtureSeedBuildCount() {
  static std::size_t count = 0;
  return count;
}

struct ProfileDeletionFaultFixtureSeed {
  TempDirectory temp{"profile-delete-fault-seed"};

  ProfileDeletionFaultFixtureSeed() {
    ++profileDeletionFaultFixtureSeedBuildCount();
    const std::array ids{
        std::string("11111111-1111-4111-8111-111111111111"),
        std::string("22222222-2222-4222-8222-222222222222")};
    std::size_t uuidIndex = 0;
    auto dependencies = dependenciesFor();
    dependencies.generateUuid = [&] { return ids.at(uuidIndex++); };
    PlayerProfileManager manager(temp.path(), std::move(dependencies));
    const ProfileResult initialized = manager.Initialize();
    expect(initialized.ok(),
           "deletion fault fixture seed initializes: " + initialized.message);
    if (!initialized.ok()) {
      return;
    }
    const ProfileResult created = manager.createProfile("Delete Fault Target");
    expect(created.ok() && created.profile &&
               created.profile->id == "22222222-2222-4222-8222-222222222222",
           "deletion fault fixture seed creates inactive profile");
    expect(uuidIndex == ids.size(),
           "deletion fault fixture seed consumes its deterministic UUIDs");
  }
};

const ProfileDeletionFaultFixtureSeed &profileDeletionFaultFixtureSeed() {
  static const ProfileDeletionFaultFixtureSeed seed;
  return seed;
}

bool cloneProfileDeletionFaultFixture(const std::filesystem::path &destination,
                                      std::string &errorMessage) {
  return copyDirectoryContents(profileDeletionFaultFixtureSeed().temp.path(),
                               destination, errorMessage);
}

std::size_t profileDeletionFaultFixtureSeedBuildCountForTesting() {
  return profileDeletionFaultFixtureSeedBuildCount();
}

void testNewProfileFaultFixturesReuseOneSeedAndRemainIsolated() {
  TempDirectory first("profile-new-fault-cache-test");
  TempDirectory second("profile-new-fault-cache-test");
  std::string firstCopyError;
  std::string secondCopyError;
  expect(cloneNewProfileFaultFixture(first.path(), firstCopyError),
         "new-profile fault fixture first clone succeeds: " + firstCopyError);
  expect(cloneNewProfileFaultFixture(second.path(), secondCopyError),
         "new-profile fault fixture second clone succeeds: " +
             secondCopyError);
  expect(newProfileFaultFixtureSeedBuildCountForTesting() == 1,
         "new-profile fault fixture schema is built once");

  const auto firstSettings = first.path() / "profiles" /
                             "11111111-1111-4111-8111-111111111111" /
                             "settings.json";
  const auto secondSettings = second.path() / "profiles" /
                              "11111111-1111-4111-8111-111111111111" /
                              "settings.json";
  writeFile(firstSettings, "{\"cacheCloneMutation\":true}\n");
  expect(readFile(secondSettings).find("cacheCloneMutation") ==
             std::string::npos,
         "new-profile fault fixture clones remain isolated");
}

void testProfileDeletionFaultFixturesReuseOneSeedAndRemainIsolated() {
  TempDirectory first("profile-delete-fault-cache-test");
  TempDirectory second("profile-delete-fault-cache-test");
  std::string firstCopyError;
  std::string secondCopyError;
  expect(cloneProfileDeletionFaultFixture(first.path(), firstCopyError),
         "deletion fault fixture first clone succeeds: " + firstCopyError);
  expect(cloneProfileDeletionFaultFixture(second.path(), secondCopyError),
         "deletion fault fixture second clone succeeds: " + secondCopyError);
  expect(profileDeletionFaultFixtureSeedBuildCountForTesting() == 1,
         "deletion fault fixture schemas are built once");

  const auto firstSettings = first.path() / "profiles" /
                             "22222222-2222-4222-8222-222222222222" /
                             "settings.json";
  const auto secondSettings = second.path() / "profiles" /
                              "22222222-2222-4222-8222-222222222222" /
                              "settings.json";
  writeFile(firstSettings, "{\"cacheCloneMutation\":true}\n");
  expect(readFile(secondSettings).find("cacheCloneMutation") ==
             std::string::npos,
         "deletion fault fixture clones remain isolated");
}

void runNewProfileFaultCase(NewProfileOperation operation,
                            const NewProfileFaultCase &testCase) {
  const std::string label = faultCaseLabel(operation, testCase.name);
  TempDirectory temp(operation == NewProfileOperation::Create
                         ? "profile-create-fault"
                         : "profile-duplicate-fault");
  TempDirectory external("profile-new-fault-external");
  const std::string activeId = "11111111-1111-4111-8111-111111111111";
  const std::string generatedId = "22222222-2222-4222-8222-222222222222";
  std::vector<std::string> uuids{activeId, generatedId};
  std::size_t uuidIndex = 1;
  bool inject = false;
  int finalRenameCalls = 0;
  int rollbackRenameCalls = 0;
  int profilesSyncCalls = 0;
  bool rollbackCleanupFailureInjected = false;
  bool rollbackCleanupSyncAttempted = false;
  bool destinationRemovalAttempted = false;
  const auto profiles = temp.path() / "profiles";
  const auto staging = profiles / (".staging-" + generatedId);
  const auto destination = profiles / generatedId;
  const auto externalSentinel = external.path() / "sentinel.txt";
  writeFile(externalSentinel, "external-data");

  auto dependencies = dependenciesFor();
  dependencies.generateUuid = [&] { return uuids.at(uuidIndex++); };
  dependencies.filesystem.durableRename = [&](const std::filesystem::path &from,
                                              const std::filesystem::path &to,
                                              std::string &error) {
    if (!inject) {
      return atomic_file::renameDurably(from, to, error);
    }
    if (from == staging && to == destination) {
      ++finalRenameCalls;
      switch (testCase.fault) {
      case NewProfileFault::FinalRenameFails:
        error = "injected final rename failure";
        return false;
      case NewProfileFault::FinalRenameMovesThenFails:
      case NewProfileFault::AmbiguousFinalRetrySyncFails:
        if (!atomic_file::renameDurably(from, to, error)) {
          return false;
        }
        error = "injected ambiguous final rename";
        return false;
      case NewProfileFault::AmbiguousFinalLeavesBoth:
        if (!copyTreeForFault(from, to, error)) {
          return false;
        }
        error = "injected ambiguous final rename with both paths";
        return false;
      case NewProfileFault::AmbiguousFinalLeavesInvalidDestination:
        if (!copyTreeForFault(from, to, error)) {
          return false;
        }
        {
          std::error_code removeError;
          std::filesystem::remove(destination / "settings.json", removeError);
          if (removeError) {
            error =
                "unable to invalidate destination: " + removeError.message();
            return false;
          }
        }
        error = "injected ambiguous invalid destination";
        return false;
      case NewProfileFault::AmbiguousFinalLeavesNeither: {
        std::error_code removeError;
        std::filesystem::remove_all(staging, removeError);
        if (removeError) {
          error =
              "unable to remove ambiguous staging: " + removeError.message();
          return false;
        }
      }
        error = "injected ambiguous rename with neither path";
        return false;
      case NewProfileFault::UnsafeDestinationInspection: {
        std::error_code linkError;
        std::filesystem::create_directory_symlink(external.path(), destination,
                                                  linkError);
        if (linkError) {
          error = "unable to create unsafe destination: " + linkError.message();
          return false;
        }
      }
        error = "injected unsafe destination";
        return false;
      default:
        return atomic_file::renameDurably(from, to, error);
      }
    }
    if (from == destination && to == staging) {
      ++rollbackRenameCalls;
      switch (testCase.fault) {
      case NewProfileFault::CommitSyncRollbackUnavailable:
      case NewProfileFault::RollbackUnavailableRetrySyncFails:
        error = "injected rollback rename failure";
        return false;
      case NewProfileFault::RollbackMovesThenFails:
        if (!atomic_file::renameDurably(from, to, error)) {
          return false;
        }
        error = "injected ambiguous rollback rename";
        return false;
      default:
        return atomic_file::renameDurably(from, to, error);
      }
    }
    return atomic_file::renameDurably(from, to, error);
  };
  dependencies.filesystem.syncDirectory = [&](const std::filesystem::path &path,
                                              std::string &error) {
    if (!inject || path != profiles) {
      return atomic_file::syncDirectory(path, error);
    }
    ++profilesSyncCalls;
    if (isCommitSyncFault(testCase.fault) && profilesSyncCalls == 1) {
      error = "injected commit sync failure";
      return false;
    }
    if (testCase.fault == NewProfileFault::RollbackParentSyncFails &&
        profilesSyncCalls == 2) {
      error = "injected rollback parent sync failure";
      return false;
    }
    if ((testCase.fault == NewProfileFault::RollbackUnavailableRetrySyncFails &&
         profilesSyncCalls == 2) ||
        (testCase.fault == NewProfileFault::AmbiguousFinalRetrySyncFails &&
         profilesSyncCalls == 1)) {
      error = "injected reconciliation retry sync failure";
      return false;
    }
    if (testCase.fault == NewProfileFault::RollbackCleanupSyncFails &&
        profilesSyncCalls == 3) {
      rollbackCleanupSyncAttempted = true;
      error = "injected rollback cleanup sync failure";
      return false;
    }
    return atomic_file::syncDirectory(path, error);
  };
  dependencies.filesystem.removeTree = [&](const std::filesystem::path &path,
                                           std::string &error) {
    if (inject && path == destination) {
      destinationRemovalAttempted = true;
    }
    if (inject && testCase.fault == NewProfileFault::RollbackCleanupFails &&
        path == staging && rollbackRenameCalls > 0) {
      rollbackCleanupFailureInjected = true;
      error = "injected rollback staging cleanup failure";
      return false;
    }
    return removeTree(path, error);
  };

  PlayerProfileManager manager(temp.path(), std::move(dependencies));
  std::string fixtureCopyError;
  expect(cloneNewProfileFaultFixture(temp.path(), fixtureCopyError),
         label + " fixture cache clones: " + fixtureCopyError);
  const ProfileResult initialized = manager.Initialize();
  expect(initialized.ok(),
         label + " fixture initializes: " + initialized.message);
  if (!initialized.ok()) {
    return;
  }
  expect(uuidIndex == 1,
         label + " fixture preserves the bootstrap UUID cursor");
  const PlayerProfilePaths source = manager.pathsFor(activeId);
  const std::string sourceSettingsBefore = readFile(source.settingsJson);
  const std::int64_t sourceMarkerRowsBefore =
      rowCount(source.scoresDb, "profile_fault_marker");
  const std::size_t countBefore = manager.listProfiles().size();

  inject = true;
  const ProfileResult result =
      operation == NewProfileOperation::Create
          ? manager.createProfile("Fault Target")
          : manager.duplicateProfile(activeId, "Fault Target");
  inject = false;

  expect(uuidIndex == 2,
         label + " operation consumes exactly the generated profile UUID");

  expect(finalRenameCalls == 1, label + " reaches final rename exactly once");
  if (expectsRollbackAttempt(testCase.fault)) {
    expect(rollbackRenameCalls == 1,
           label + " reaches rollback reconciliation");
  }
  if (testCase.fault == NewProfileFault::RollbackCleanupFails) {
    expect(rollbackCleanupFailureInjected,
           label + " reaches rollback staging cleanup");
  }
  if (testCase.fault == NewProfileFault::RollbackCleanupSyncFails) {
    expect(rollbackCleanupSyncAttempted,
           label + " reaches rollback staging cleanup sync");
  }
  expect(result.ok() == testCase.expectedSuccess,
         label + " reports the canonical outcome: " + result.message);
  if (!testCase.expectedSuccess) {
    const ProfileError expectedError =
        testCase.fault ==
                NewProfileFault::AmbiguousFinalLeavesInvalidDestination
            ? ProfileError::IntegrityFailure
            : ProfileError::IoFailure;
    expect(result.error == expectedError,
           label + " reports the classified failure kind");
  }
  if (testCase.expectedWarning) {
    expect(!result.message.empty(), label + " reports a warning");
  }

  if (testCase.safelyInspected) {
    expect(result.ok() == manager.validateProfile(generatedId).ok(),
           label + " result matches canonical profile validity");
    expect(result.ok() == hasProfile(manager, generatedId),
           label + " result matches canonical profile catalog membership");
  } else {
    expect(result.error == ProfileError::IoFailure,
           label + " fails closed on unsafe inspection");
    expect(!hasProfile(manager, generatedId),
           label + " unsafe destination is not cataloged");
  }
  expect(manager.listProfiles().size() ==
             countBefore + (testCase.expectedSuccess ? 1U : 0U),
         label + " catalog count matches the reported outcome");
  expect(stagingDirectories(temp.path()).empty() ==
             !testCase.expectedStagingEvidence,
         label + " preserves only required hidden staging evidence");

  if (testCase.fault ==
          NewProfileFault::AmbiguousFinalLeavesInvalidDestination ||
      testCase.fault == NewProfileFault::UnsafeDestinationInspection) {
    expect(!destinationRemovalAttempted,
           label + " never removes an unsafe or invalid destination");
    expect(std::filesystem::symlink_status(destination).type() !=
               std::filesystem::file_type::not_found,
           label + " preserves destination evidence");
  }
  if (testCase.fault == NewProfileFault::UnsafeDestinationInspection) {
    expect(readFile(externalSentinel) == "external-data",
           label + " leaves the external target untouched");
  }

  expect(readFile(source.settingsJson) == sourceSettingsBefore &&
             rowCount(source.scoresDb, "profile_fault_marker") ==
                 sourceMarkerRowsBefore,
         label + " does not mutate source settings or database data");
  if (operation == NewProfileOperation::Duplicate && result.ok()) {
    const PlayerProfilePaths duplicate = manager.pathsFor(generatedId);
    expect(readFile(duplicate.settingsJson) == sourceSettingsBefore &&
               rowCount(duplicate.scoresDb, "profile_fault_marker") ==
                   sourceMarkerRowsBefore,
           label + " preserves duplicate settings and database data");
  }

  PlayerProfileManager recovered(
      temp.path(), dependenciesFor("33333333-3333-4333-8333-333333333333"));
  const ProfileResult reinitialized = recovered.Initialize();
  expect(reinitialized.ok(),
         label + " clean reinitialization succeeds: " + reinitialized.message);
  expect(recovered.validateProfile(generatedId).ok() ==
             testCase.expectedSuccess,
         label + " clean reinitialization preserves canonical validity");
  expect(hasProfile(recovered, generatedId) == testCase.expectedSuccess,
         label + " clean reinitialization preserves catalog outcome");
  expect(stagingDirectories(temp.path()).empty(),
         label + " clean reinitialization recovers hidden staging");
  expect(readFile(externalSentinel) == "external-data",
         label + " recovery leaves external data untouched");
}

void testCreateAndDuplicateFaultMatrixHasFilesystemDerivedOutcomes() {
  for (const NewProfileOperation operation :
       {NewProfileOperation::Create, NewProfileOperation::Duplicate}) {
    for (const NewProfileFaultCase &testCase : kNewProfileFaultCases) {
      runNewProfileFaultCase(operation, testCase);
    }
  }
}

enum class ProfileDeletionFault {
  SourceRenameFails,
  SourceRenameMovesThenFails,
  CommitSyncRollbackSucceeds,
  RollbackUnavailableRetrySyncSucceeds,
  RollbackMovesThenFails,
  PostCommitCleanupFails,
  PostCommitCleanupPartiallyMutates,
  FinalCleanupSyncFails,
  RollbackUnavailableRetrySyncFails,
  RollbackUnavailableLeavesInvalidTombstone,
  StaleTombstoneRemovalFails,
  StaleTombstoneCleanupSyncFails,
  RollbackParentSyncFails,
  AmbiguousRenameLeavesBoth,
  SourceAbsentWithInvalidTombstone,
  PresentInvalidSource,
  BothPathsAbsent,
  UnsafeSourceInspection,
};

struct ProfileDeletionFaultCase {
  ProfileDeletionFault fault;
  std::string_view name;
  bool expectedSuccess;
  bool expectedWarning = false;
  bool expectedTombstoneEvidence = false;
  bool safelyClassified = true;
};

constexpr std::array kProfileDeletionFaultCases{
    ProfileDeletionFaultCase{ProfileDeletionFault::SourceRenameFails,
                             "point 0 source rename fails", false},
    ProfileDeletionFaultCase{ProfileDeletionFault::SourceRenameMovesThenFails,
                             "point 1 source rename moves then fails", true},
    ProfileDeletionFaultCase{ProfileDeletionFault::CommitSyncRollbackSucceeds,
                             "point 2 commit sync rollback succeeds", false},
    ProfileDeletionFaultCase{
        ProfileDeletionFault::RollbackUnavailableRetrySyncSucceeds,
        "point 3 rollback unavailable retry sync succeeds", true},
    ProfileDeletionFaultCase{ProfileDeletionFault::RollbackMovesThenFails,
                             "point 4 rollback moves then fails", false},
    ProfileDeletionFaultCase{ProfileDeletionFault::PostCommitCleanupFails,
                             "point 5 post-commit cleanup fails", true, true,
                             true},
    ProfileDeletionFaultCase{
        ProfileDeletionFault::PostCommitCleanupPartiallyMutates,
        "point 6 post-commit cleanup partially mutates", true, true, true},
    ProfileDeletionFaultCase{ProfileDeletionFault::FinalCleanupSyncFails,
                             "point 7 final cleanup sync fails", true, true},
    ProfileDeletionFaultCase{
        ProfileDeletionFault::RollbackUnavailableRetrySyncFails,
        "point 8 rollback unavailable retry sync fails", true, true, true},
    ProfileDeletionFaultCase{
        ProfileDeletionFault::RollbackUnavailableLeavesInvalidTombstone,
        "rollback unavailable leaves invalid tombstone", true, true, true},
    ProfileDeletionFaultCase{ProfileDeletionFault::StaleTombstoneRemovalFails,
                             "stale tombstone removal fails before mutation",
                             false, false, true},
    ProfileDeletionFaultCase{
        ProfileDeletionFault::StaleTombstoneCleanupSyncFails,
        "stale tombstone cleanup sync fails before mutation", false},
    ProfileDeletionFaultCase{ProfileDeletionFault::RollbackParentSyncFails,
                             "rollback parent sync fails", false},
    ProfileDeletionFaultCase{ProfileDeletionFault::AmbiguousRenameLeavesBoth,
                             "ambiguous rename leaves source and tombstone",
                             false, false, true},
    ProfileDeletionFaultCase{
        ProfileDeletionFault::SourceAbsentWithInvalidTombstone,
        "source absent with invalid tombstone", true, true, true},
    ProfileDeletionFaultCase{ProfileDeletionFault::PresentInvalidSource,
                             "present source cannot be deeply validated", false,
                             false, false, false},
    ProfileDeletionFaultCase{ProfileDeletionFault::BothPathsAbsent,
                             "source and tombstone are both absent", true,
                             true},
    ProfileDeletionFaultCase{ProfileDeletionFault::UnsafeSourceInspection,
                             "unsafe source inspection", false, false, true,
                             false},
};

bool isDeletionCommitSyncFault(ProfileDeletionFault fault) {
  switch (fault) {
  case ProfileDeletionFault::CommitSyncRollbackSucceeds:
  case ProfileDeletionFault::RollbackUnavailableRetrySyncSucceeds:
  case ProfileDeletionFault::RollbackMovesThenFails:
  case ProfileDeletionFault::RollbackUnavailableRetrySyncFails:
  case ProfileDeletionFault::RollbackUnavailableLeavesInvalidTombstone:
  case ProfileDeletionFault::RollbackParentSyncFails:
    return true;
  default:
    return false;
  }
}

bool expectsDeletionRollback(ProfileDeletionFault fault) {
  return isDeletionCommitSyncFault(fault);
}

bool expectsRollbackParentSync(ProfileDeletionFault fault) {
  switch (fault) {
  case ProfileDeletionFault::CommitSyncRollbackSucceeds:
  case ProfileDeletionFault::RollbackMovesThenFails:
  case ProfileDeletionFault::RollbackParentSyncFails:
    return true;
  default:
    return false;
  }
}

bool expectsRetryCommitSync(ProfileDeletionFault fault) {
  switch (fault) {
  case ProfileDeletionFault::RollbackUnavailableRetrySyncSucceeds:
  case ProfileDeletionFault::RollbackUnavailableRetrySyncFails:
  case ProfileDeletionFault::RollbackUnavailableLeavesInvalidTombstone:
    return true;
  default:
    return false;
  }
}

bool expectsDurabilityRecheckWarning(ProfileDeletionFault fault) {
  switch (fault) {
  case ProfileDeletionFault::SourceAbsentWithInvalidTombstone:
  case ProfileDeletionFault::RollbackUnavailableLeavesInvalidTombstone:
  case ProfileDeletionFault::BothPathsAbsent:
    return true;
  default:
    return false;
  }
}

bool hasPhysicalPath(const std::filesystem::path &path) {
  std::error_code error;
  const bool exists = std::filesystem::exists(path, error);
  expect(!error, "physical path inspection succeeds: " + error.message());
  return !error && exists;
}

void runProfileDeletionFaultCase(const ProfileDeletionFaultCase &testCase) {
  const std::string label = "delete " + std::string(testCase.name);
  TempDirectory temp("profile-delete-fault");
  TempDirectory external("profile-delete-fault-external");
  const std::string activeId = "11111111-1111-4111-8111-111111111111";
  const std::string deletedId = "22222222-2222-4222-8222-222222222222";
  std::vector<std::string> uuids{activeId, deletedId};
  std::size_t uuidIndex = 2;
  bool inject = false;
  int sourceRenameCalls = 0;
  int rollbackRenameCalls = 0;
  int tombstoneRemovalCalls = 0;
  bool initialCommitSyncAttempted = false;
  bool rollbackParentSyncAttempted = false;
  bool retryCommitSyncAttempted = false;
  bool cleanupSyncAttempted = false;
  bool staleCleanupSyncAttempted = false;
  bool staleTombstoneRemoved = false;
  bool partialCleanupInjected = false;
  bool sourceRemovalAttempted = false;
  const auto profiles = temp.path() / "profiles";
  const auto source = profiles / deletedId;
  const auto tombstone = profiles / (".deleting-" + deletedId);
  const auto externalSentinel = external.path() / "sentinel.txt";
  writeFile(externalSentinel, "external-data");

  auto dependencies = dependenciesFor();
  dependencies.generateUuid = [&] { return uuids.at(uuidIndex++); };
  dependencies.filesystem.durableRename = [&](const std::filesystem::path &from,
                                              const std::filesystem::path &to,
                                              std::string &error) {
    if (!inject) {
      return atomic_file::renameDurably(from, to, error);
    }
    if (from == source && to == tombstone) {
      ++sourceRenameCalls;
      switch (testCase.fault) {
      case ProfileDeletionFault::SourceRenameFails:
        error = "injected source rename failure";
        return false;
      case ProfileDeletionFault::SourceRenameMovesThenFails:
        if (!atomic_file::renameDurably(from, to, error)) {
          return false;
        }
        error = "injected ambiguous source rename";
        return false;
      case ProfileDeletionFault::AmbiguousRenameLeavesBoth:
        if (!copyTreeForFault(from, to, error)) {
          return false;
        }
        error = "injected ambiguous source rename with both paths";
        return false;
      case ProfileDeletionFault::SourceAbsentWithInvalidTombstone: {
        if (!atomic_file::renameDurably(from, to, error)) {
          return false;
        }
        std::error_code removeError;
        std::filesystem::remove(tombstone / "profile.json", removeError);
        if (removeError) {
          error = "unable to invalidate tombstone: " + removeError.message();
          return false;
        }
        error = "injected ambiguous rename with invalid tombstone";
        return false;
      }
      case ProfileDeletionFault::PresentInvalidSource: {
        std::error_code removeError;
        std::filesystem::remove(source / "settings.json", removeError);
        if (removeError) {
          error = "unable to invalidate source: " + removeError.message();
          return false;
        }
        error = "injected invalid canonical source";
        return false;
      }
      case ProfileDeletionFault::BothPathsAbsent: {
        std::error_code removeError;
        std::filesystem::remove_all(source, removeError);
        if (removeError) {
          error = "unable to remove source: " + removeError.message();
          return false;
        }
        error = "injected ambiguous rename with neither path";
        return false;
      }
      case ProfileDeletionFault::UnsafeSourceInspection: {
        if (!atomic_file::renameDurably(from, to, error)) {
          return false;
        }
        std::error_code linkError;
        std::filesystem::create_directory_symlink(external.path(), source,
                                                  linkError);
        if (linkError) {
          error = "unable to create unsafe source: " + linkError.message();
          return false;
        }
        error = "injected unsafe canonical source";
        return false;
      }
      default:
        return atomic_file::renameDurably(from, to, error);
      }
    }
    if (from == tombstone && to == source) {
      ++rollbackRenameCalls;
      switch (testCase.fault) {
      case ProfileDeletionFault::RollbackUnavailableRetrySyncSucceeds:
      case ProfileDeletionFault::RollbackUnavailableRetrySyncFails:
        error = "injected rollback rename failure";
        return false;
      case ProfileDeletionFault::RollbackUnavailableLeavesInvalidTombstone: {
        std::error_code removeError;
        std::filesystem::remove(tombstone / "profile.json", removeError);
        if (removeError) {
          error = "unable to invalidate rollback tombstone: " +
                  removeError.message();
          return false;
        }
        error = "injected rollback failure with invalid tombstone";
        return false;
      }
      case ProfileDeletionFault::RollbackMovesThenFails:
        if (!atomic_file::renameDurably(from, to, error)) {
          return false;
        }
        error = "injected ambiguous rollback rename";
        return false;
      default:
        return atomic_file::renameDurably(from, to, error);
      }
    }
    return atomic_file::renameDurably(from, to, error);
  };
  dependencies.filesystem.syncDirectory = [&](const std::filesystem::path &path,
                                              std::string &error) {
    if (!inject || path != profiles) {
      return atomic_file::syncDirectory(path, error);
    }
    if (sourceRenameCalls == 0) {
      staleCleanupSyncAttempted = true;
      if (testCase.fault ==
          ProfileDeletionFault::StaleTombstoneCleanupSyncFails) {
        error = "injected stale tombstone cleanup sync failure";
        return false;
      }
      return atomic_file::syncDirectory(path, error);
    }
    if (tombstoneRemovalCalls > 0) {
      cleanupSyncAttempted = true;
      if (testCase.fault == ProfileDeletionFault::FinalCleanupSyncFails) {
        error = "injected final cleanup sync failure";
        return false;
      }
      return atomic_file::syncDirectory(path, error);
    }
    if (rollbackRenameCalls == 0) {
      initialCommitSyncAttempted = true;
      if (isDeletionCommitSyncFault(testCase.fault)) {
        error = "injected delete commit sync failure";
        return false;
      }
      return atomic_file::syncDirectory(path, error);
    }

    std::error_code sourceError;
    const bool sourceExists = std::filesystem::exists(source, sourceError);
    expect(!sourceError, label + " sync-state source inspection succeeds: " +
                             sourceError.message());
    if (sourceExists) {
      rollbackParentSyncAttempted = true;
      if (testCase.fault == ProfileDeletionFault::RollbackParentSyncFails) {
        error = "injected rollback parent sync failure";
        return false;
      }
      return atomic_file::syncDirectory(path, error);
    }
    retryCommitSyncAttempted = true;
    if (testCase.fault ==
        ProfileDeletionFault::RollbackUnavailableRetrySyncFails) {
      error = "injected retry commit sync failure";
      return false;
    }
    return atomic_file::syncDirectory(path, error);
  };
  dependencies.filesystem.removeTree = [&](const std::filesystem::path &path,
                                           std::string &error) {
    if (inject && path == source) {
      sourceRemovalAttempted = true;
    }
    if (!inject || path != tombstone) {
      return removeTree(path, error);
    }
    ++tombstoneRemovalCalls;
    if (testCase.fault == ProfileDeletionFault::StaleTombstoneRemovalFails &&
        sourceRenameCalls == 0) {
      error = "injected stale tombstone removal failure";
      return false;
    }
    if (testCase.fault ==
            ProfileDeletionFault::StaleTombstoneCleanupSyncFails &&
        sourceRenameCalls == 0) {
      const bool removed = removeTree(path, error);
      staleTombstoneRemoved = removed;
      return removed;
    }
    if (testCase.fault == ProfileDeletionFault::PostCommitCleanupFails) {
      error = "injected post-commit tombstone cleanup failure";
      return false;
    }
    if (testCase.fault ==
        ProfileDeletionFault::PostCommitCleanupPartiallyMutates) {
      std::error_code removeError;
      std::filesystem::remove(path / "profile.json", removeError);
      if (removeError) {
        error = "unable to partially clean tombstone: " + removeError.message();
        return false;
      }
      partialCleanupInjected = true;
      error = "injected partial tombstone cleanup failure";
      return false;
    }
    return removeTree(path, error);
  };

  std::string fixtureCopyError;
  expect(cloneProfileDeletionFaultFixture(temp.path(), fixtureCopyError),
         label + " fixture cache clones: " + fixtureCopyError);
  PlayerProfileManager manager(temp.path(), std::move(dependencies));
  const ProfileResult initialized = manager.Initialize();
  expect(initialized.ok(),
         label + " fixture initializes: " + initialized.message);
  if (!initialized.ok()) {
    return;
  }
  expect(uuidIndex == 2,
         label + " fixture preserves the bootstrap UUID cursor");
  expect(manager.validateProfile(deletedId).ok() &&
             hasProfile(manager, deletedId),
         label + " fixture provides a valid inactive profile");
  const std::size_t countBefore = manager.listProfiles().size();

  if (testCase.fault == ProfileDeletionFault::StaleTombstoneRemovalFails ||
      testCase.fault == ProfileDeletionFault::StaleTombstoneCleanupSyncFails) {
    std::string copyError;
    expect(copyTreeForFault(source, tombstone, copyError),
           label + " creates a stale tombstone: " + copyError);
  }

  inject = true;
  const ProfileResult result = manager.deleteProfile(deletedId);
  inject = false;

  const bool stalePrecommitFault =
      testCase.fault == ProfileDeletionFault::StaleTombstoneRemovalFails ||
      testCase.fault == ProfileDeletionFault::StaleTombstoneCleanupSyncFails;
  expect(sourceRenameCalls == (stalePrecommitFault ? 0 : 1),
         label + " reaches only the expected source rename");
  if (expectsDeletionRollback(testCase.fault)) {
    expect(rollbackRenameCalls == 1,
           label + " reaches rollback reconciliation");
    expect(initialCommitSyncAttempted,
           label + " reaches the initial deletion commit sync");
  }
  if (expectsRollbackParentSync(testCase.fault)) {
    expect(rollbackParentSyncAttempted,
           label + " attempts the restored-source parent sync");
    expect(!retryCommitSyncAttempted,
           label + " does not use the absent-source retry sync");
  }
  if (expectsRetryCommitSync(testCase.fault)) {
    expect(retryCommitSyncAttempted,
           label + " attempts the absent-source retry commit sync");
    expect(!rollbackParentSyncAttempted,
           label + " does not use the restored-source parent sync");
  }
  if (testCase.fault == ProfileDeletionFault::StaleTombstoneCleanupSyncFails) {
    expect(staleTombstoneRemoved,
           label + " removes stale tombstone before failed cleanup sync");
    expect(staleCleanupSyncAttempted,
           label + " attempts the stale-tombstone cleanup sync");
  }
  if (testCase.fault == ProfileDeletionFault::FinalCleanupSyncFails) {
    expect(cleanupSyncAttempted,
           label + " attempts the post-commit cleanup sync");
  }
  if (testCase.fault ==
      ProfileDeletionFault::PostCommitCleanupPartiallyMutates) {
    expect(partialCleanupInjected,
           label + " reaches partial post-commit cleanup");
  }
  expect(result.ok() == testCase.expectedSuccess,
         label + " reports the canonical outcome: " + result.message);
  if (testCase.expectedWarning) {
    expect(!result.message.empty(), label + " reports a warning");
  }
  if (expectsDurabilityRecheckWarning(testCase.fault)) {
    expect(result.message.find("durability should be rechecked") !=
               std::string::npos,
           label +
               " explicitly warns that directory durability is unconfirmed");
  }

  std::error_code sourceError;
  const bool sourceExists = std::filesystem::exists(source, sourceError);
  expect(!sourceError, label + " canonical source inspection succeeds");
  if (testCase.safelyClassified) {
    expect(!sourceError && result.ok() == !sourceExists,
           label + " result matches physical canonical source presence");
    expect(result.ok() == !hasProfile(manager, deletedId),
           label + " result matches catalog membership");
    expect(manager.listProfiles().size() ==
               countBefore - (testCase.expectedSuccess ? 1U : 0U),
           label + " catalog count matches the reported outcome");
  } else {
    expect(!result.ok() && sourceExists,
           label + " fails closed while preserving the canonical path");
    expect(!manager.validateProfile(deletedId).ok(),
           label + " canonical path remains unverifiable");
    expect(!sourceRemovalAttempted,
           label + " validation failure never authorizes source cleanup");
  }
  if (testCase.expectedTombstoneEvidence) {
    expect(hasPhysicalPath(tombstone),
           label + " preserves required tombstone evidence");
  }
  if (testCase.fault ==
          ProfileDeletionFault::SourceAbsentWithInvalidTombstone ||
      testCase.fault ==
          ProfileDeletionFault::RollbackUnavailableLeavesInvalidTombstone) {
    expect(!manager.validateProfile(deletedId).ok() &&
               tombstoneRemovalCalls == 0,
           label + " preserves invalid tombstone evidence without cleanup");
  }
  if (testCase.fault == ProfileDeletionFault::UnsafeSourceInspection) {
    expect(result.error == ProfileError::IoFailure &&
               tombstoneRemovalCalls == 0,
           label + " rejects unsafe inspection without cleanup");
  }
  expect(readFile(externalSentinel) == "external-data",
         label + " leaves external data untouched");

  PlayerProfileManager recovered(
      temp.path(), dependenciesFor("33333333-3333-4333-8333-333333333333"));
  const ProfileResult reinitialized = recovered.Initialize();
  expect(reinitialized.ok(),
         label + " clean reinitialization succeeds: " + reinitialized.message);
  expect(!hasPhysicalPath(tombstone),
         label + " clean reinitialization removes recoverable tombstones");
  if (testCase.safelyClassified) {
    expect(recovered.validateProfile(deletedId).ok() ==
               !testCase.expectedSuccess,
           label + " clean reinitialization preserves source validity");
    expect(hasProfile(recovered, deletedId) == !testCase.expectedSuccess,
           label + " clean reinitialization preserves catalog outcome");
  } else {
    expect(hasPhysicalPath(source) &&
               !recovered.validateProfile(deletedId).ok(),
           label + " clean reinitialization preserves unsafe source evidence");
  }
  expect(readFile(externalSentinel) == "external-data",
         label + " recovery leaves external data untouched");
}

void testProfileDeletionFaultMatrixHasFilesystemDerivedOutcomes() {
  for (const ProfileDeletionFaultCase &testCase : kProfileDeletionFaultCases) {
    runProfileDeletionFaultCase(testCase);
  }
}

void testProfilesRootSymlinkNeverEscapesApplicationRoot() {
  TempDirectory temp("profile-confinement");
  TempDirectory external("profile-external");
  const auto sentinel = external.path() / "sentinel.txt";
  writeFile(sentinel, "external-data");
  std::filesystem::create_directories(external.path() / ".staging-malicious");
  writeFile(external.path() / ".staging-malicious" / "keep.txt", "keep");

  TempDirectory applicationParent("profile-root-ancestor");
  const auto linkedApplicationRoot = applicationParent.path() / "linked-root";
  std::error_code error;
  std::filesystem::create_directory_symlink(external.path(),
                                            linkedApplicationRoot, error);
  expect(!error, "application-root symlink fixture creates");
  if (!error) {
    PlayerProfileManager linkedRoot(linkedApplicationRoot, dependenciesFor());
    expect(linkedRoot.Initialize().error == ProfileError::IoFailure,
           "Initialize rejects a symlinked application data root");
    expect(readFile(sentinel) == "external-data",
           "application-root rejection leaves external data untouched");
  }

  error.clear();
  std::filesystem::create_directory_symlink(external.path(),
                                            temp.path() / "profiles", error);
  expect(!error, "profiles-root symlink fixture creates");
  if (error) {
    return;
  }

  PlayerProfileManager blocked(temp.path(), dependenciesFor());
  expect(blocked.Initialize().error == ProfileError::IoFailure,
         "Initialize rejects a symlinked profiles root");
  expect(blocked.listProfiles().empty(),
         "listProfiles does not traverse a symlinked profiles root");
  expect(!blocked.validateProfile("11111111-1111-4111-8111-111111111111").ok(),
         "validateProfile rejects a symlinked profiles root");
  expect(readFile(sentinel) == "external-data" &&
             readFile(external.path() / ".staging-malicious" / "keep.txt") ==
                 "keep",
         "Initialize and staging cleanup leave external data untouched");

  std::filesystem::remove(temp.path() / "profiles", error);
  PlayerProfileManager live(temp.path(), dependenciesFor());
  expect(live.Initialize().ok(), "confinement CRUD fixture initializes");

  const auto hostileStaging =
      temp.path() / "profiles" / ".staging-external-target";
  std::filesystem::create_directory_symlink(external.path(), hostileStaging,
                                            error);
  expect(!error, "staging symlink fixture creates");
  PlayerProfileManager cleanupBlocked(temp.path(), dependenciesFor());
  expect(cleanupBlocked.Initialize().error == ProfileError::IoFailure,
         "initialization refuses a symlinked staging transaction");
  expect(readFile(sentinel) == "external-data",
         "staging cleanup never traverses an external symlink target");
  std::filesystem::remove(hostileStaging, error);

  const auto originalProfiles = temp.path() / "profiles-real";
  std::filesystem::rename(temp.path() / "profiles", originalProfiles, error);
  expect(!error, "real profiles directory moves aside");
  std::filesystem::create_directory_symlink(external.path(),
                                            temp.path() / "profiles", error);
  expect(!error, "CRUD profiles-root symlink fixture creates");
  if (error) {
    return;
  }

  expect(live.createProfile("Escaped").error == ProfileError::IoFailure,
         "createProfile rejects a symlinked profiles root");
  expect(live.listProfiles().empty(),
         "listProfiles remains fail-closed after profiles-root replacement");
  expect(!live.validateProfile(live.activeProfile().id).ok(),
         "validateProfile rejects profiles-root replacement");
  expect(live.deleteProfile(live.activeProfile().id).error ==
             ProfileError::IoFailure,
         "deleteProfile rejects profiles-root replacement before traversal");
  expect(readFile(sentinel) == "external-data" &&
             readFile(external.path() / ".staging-malicious" / "keep.txt") ==
                 "keep",
         "CRUD operations never mutate external symlink targets");
}

void testPartialTombstoneCleanupNeverRestoresOrExposesProfile() {
  TempDirectory temp("profile-delete-tombstone");
  std::vector<std::string> uuids = {
      "11111111-1111-4111-8111-111111111111",
      "22222222-2222-4222-8222-222222222222",
  };
  std::size_t uuidIndex = 0;
  auto dependencies = dependenciesFor();
  dependencies.generateUuid = [&] { return uuids.at(uuidIndex++); };
  bool failDeletionCleanup = true;
  dependencies.filesystem.removeTree = [&](const std::filesystem::path &path,
                                           std::string &error) {
    if (failDeletionCleanup &&
        path.filename().string().starts_with(".deleting-")) {
      failDeletionCleanup = false;
      std::error_code removeError;
      std::filesystem::remove(path / "profile.json", removeError);
      error = "injected partial tombstone cleanup failure";
      return false;
    }
    return removeTree(path, error);
  };

  PlayerProfileManager manager(temp.path(), std::move(dependencies));
  expect(manager.Initialize().ok(), "tombstone fixture initializes");
  const auto created = manager.createProfile("Delete Me");
  expect(created.ok() && created.profile,
         "tombstone fixture creates an inactive profile");
  if (!created.profile) {
    return;
  }
  const std::string deletedId = created.profile->id;
  const auto source = manager.pathsFor(deletedId).root;
  const auto tombstone = temp.path() / "profiles" / (".deleting-" + deletedId);
  const auto deleted = manager.deleteProfile(deletedId);
  expect(deleted.ok() && !deleted.message.empty(),
         "post-commit tombstone cleanup failure reports success warning");
  expect(!std::filesystem::exists(source) && std::filesystem::exists(tombstone),
         "logical deletion is never rolled back after partial cleanup");
  expect(manager.listProfiles().size() == 1,
         "partially deleted tombstone is not exposed as a profile");

  auto blockedDependencies = dependenciesFor();
  blockedDependencies.filesystem.removeTree =
      [](const std::filesystem::path &path, std::string &error) {
        if (path.filename().string().starts_with(".deleting-")) {
          error = "injected restart tombstone cleanup failure";
          return false;
        }
        return removeTree(path, error);
      };
  PlayerProfileManager blockedRestart(temp.path(),
                                      std::move(blockedDependencies));
  expect(blockedRestart.Initialize().error == ProfileError::IoFailure,
         "restart fails safely when tombstone cleanup still cannot finish");
  expect(!std::filesystem::exists(source) && std::filesystem::exists(tombstone),
         "failed restart cleanup does not restore a partial profile");

  PlayerProfileManager recovered(temp.path(), dependenciesFor());
  expect(recovered.Initialize().ok(),
         "later restart retries and completes tombstone cleanup");
  expect(!std::filesystem::exists(tombstone) &&
             recovered.listProfiles().size() == 1,
         "successful restart removes tombstone without exposing deleted data");
}

void testFailedDeleteCommitSyncRestoresProfile() {
  TempDirectory temp("profile-delete-parent-sync");
  const std::string activeId = "11111111-1111-4111-8111-111111111111";
  const std::string deletedId = "22222222-2222-4222-8222-222222222222";
  std::vector<std::string> uuids{activeId, deletedId};
  std::size_t uuidIndex = 0;
  bool inject = false;
  bool deletionRenameCompleted = false;
  bool commitSyncFailed = false;
  const auto profiles = temp.path() / "profiles";
  const auto source = profiles / deletedId;
  const auto tombstone = profiles / (".deleting-" + deletedId);

  auto dependencies = dependenciesFor();
  dependencies.generateUuid = [&] { return uuids.at(uuidIndex++); };
  dependencies.filesystem.durableRename = [&](const std::filesystem::path &from,
                                              const std::filesystem::path &to,
                                              std::string &error) {
    const bool renamed = atomic_file::renameDurably(from, to, error);
    if (inject && renamed && from == source && to == tombstone) {
      deletionRenameCompleted = true;
    }
    return renamed;
  };
  dependencies.filesystem.syncDirectory = [&](const std::filesystem::path &path,
                                              std::string &error) {
    if (inject && deletionRenameCompleted && !commitSyncFailed &&
        path == profiles) {
      commitSyncFailed = true;
      error = "injected delete commit sync failure";
      return false;
    }
    return atomic_file::syncDirectory(path, error);
  };

  PlayerProfileManager manager(temp.path(), std::move(dependencies));
  expect(manager.Initialize().ok(), "delete parent-sync fixture initializes");
  const auto created = manager.createProfile("Delete Sync Failure");
  expect(created.ok() && created.profile,
         "delete parent-sync fixture creates an inactive profile");
  if (!created.profile) {
    return;
  }
  const std::size_t countBefore = manager.listProfiles().size();

  inject = true;
  const ProfileResult result = manager.deleteProfile(deletedId);
  inject = false;
  expect(result.error == ProfileError::IoFailure,
         "failed delete commit sync reports failure");
  expect(manager.validateProfile(deletedId).ok(),
         "failed delete commit sync restores the valid canonical source");
  expect(hasProfile(manager, deletedId) &&
             manager.listProfiles().size() == countBefore,
         "failed delete commit sync leaves the visible catalog unchanged");

  PlayerProfileManager recovered(
      temp.path(), dependenciesFor("33333333-3333-4333-8333-333333333333"));
  expect(recovered.Initialize().ok(),
         "delete parent-sync failure reinitializes cleanly");
  expect(recovered.validateProfile(deletedId).ok() &&
             hasProfile(recovered, deletedId) &&
             recovered.listProfiles().size() == countBefore,
         "reinitialization preserves the restored delete outcome");
}

void testFutureLegacyDatabaseVersionFailsClosedBeforeMigration() {
  for (const bool scoreDatabase : {true, false}) {
    TempDirectory temp(scoreDatabase ? "profile-future-score"
                                     : "profile-future-replay");
    std::filesystem::create_directories(temp.path() / "db");
    const auto source =
        temp.path() / "db" / (scoreDatabase ? "score.db" : "replay.db");
    Database database = openDatabase(source);
    expect(database != nullptr, "future legacy database fixture opens");
    if (!database) {
      continue;
    }
    expect(execute(database.get(), "PRAGMA user_version=999"),
           "future legacy user_version is written");
    database.reset();
    const std::string sourceBefore = readFile(source);

    PlayerProfileManager manager(temp.path(), dependenciesFor());
    expect(manager.Initialize().error == ProfileError::FutureVersion,
           "future legacy database version returns FutureVersion");
    expect(readFile(source) == sourceBefore,
           "future legacy database remains byte-for-byte untouched");
    expect(stagingDirectories(temp.path()).empty() &&
               !std::filesystem::exists(temp.path() / "active-profile.json"),
           "future legacy preflight creates no staged or bootstrap state");
  }
}

void testSupportedOlderInactiveProfileUsesManagePolicy() {
  TempDirectory temp("profile-supported-older-manage");
  const std::string activeId = "11111111-1111-4111-8111-111111111111";
  const std::string olderId = "22222222-2222-4222-8222-222222222222";
  const std::string duplicateId = "33333333-3333-4333-8333-333333333333";
  std::vector<std::string> uuids{activeId, olderId, duplicateId};
  std::size_t uuidIndex = 0;
  auto dependencies = dependenciesFor();
  dependencies.generateUuid = [&] { return uuids.at(uuidIndex++); };
  PlayerProfileManager manager(temp.path(), std::move(dependencies));
  expect(manager.Initialize().ok(),
         "supported-older management fixture initializes");
  const ProfileResult created = manager.createProfile("Older Inactive");
  expect(created.ok() && created.profile,
         "supported-older management target is created");
  if (!created.profile) {
    return;
  }

  const PlayerProfilePaths olderPaths = manager.pathsFor(olderId);
  seedSupportedOlderProfile(olderPaths, "supported-older management target");
  const std::string settingsBefore = readFile(olderPaths.settingsJson);
  const std::string inputBefore = readFile(olderPaths.inputJson);
  const std::string metadataBeforeCommit = readFile(olderPaths.profileJson);
  const auto bootstrap = temp.path() / "active-profile.json";
  const std::string bootstrapBefore = readFile(bootstrap);

  expect(hasProfile(manager, olderId),
         "supported-older inactive profile remains cataloged");
  expect(manager.validateProfileForActivation(olderId).ok(),
         "activation preflight admits the supported-older profile");
  expect(manager.validateProfile(olderId).error ==
             ProfileError::IntegrityFailure,
         "strict public validation rejects the supported-older profile");
  expect(manager.commitActiveProfile(olderId).error ==
             ProfileError::IntegrityFailure,
         "runtime commit rejects the supported-older profile before binding");
  expect(manager.activeProfile().id == activeId &&
             readFile(bootstrap) == bootstrapBefore &&
             readFile(olderPaths.profileJson) == metadataBeforeCommit,
         "rejected runtime commit leaves bootstrap and metadata unchanged");

  const ProfileResult renamed = manager.renameProfile(olderId, "Older Renamed");
  expect(renamed.ok() && renamed.profile &&
             renamed.profile->displayName == "Older Renamed",
         "supported-older inactive profile can be renamed");
  expect(hasProfile(manager, olderId),
         "renamed supported-older profile remains cataloged");
  expect(readFile(olderPaths.settingsJson) == settingsBefore &&
             readFile(olderPaths.inputJson) == inputBefore,
         "supported-older rename changes metadata only");
  expectSupportedOlderPayload(olderPaths,
                              "supported-older profile after rename");

  const ProfileResult duplicated =
      manager.duplicateProfile(olderId, "Older Copy");
  expect(duplicated.ok() && duplicated.profile &&
             duplicated.profile->id == duplicateId,
         "supported-older inactive profile can be duplicated");
  expectSupportedOlderPayload(olderPaths,
                              "supported-older source after duplication");
  if (duplicated.profile) {
    const PlayerProfilePaths copyPaths = manager.pathsFor(duplicateId);
    std::string versionError;
    expect(sqliteDatabaseUserVersion(copyPaths.scoresDb, versionError) ==
                   ScoreRepository::kCurrentSchemaVersion &&
               sqliteDatabaseUserVersion(copyPaths.replaysDb, versionError) ==
                   ReplayRepository::kCurrentSchemaVersion,
           "normal duplicate database owners migrate the copy to current");
    expect(rowCount(copyPaths.scoresDb, "validation_policy_marker") == 1 &&
               rowCount(copyPaths.replaysDb, "validation_policy_marker") == 1,
           "supported-older duplicate preserves both marker rows");
    expect(manager.validateProfile(duplicateId).ok(),
           "migrated supported-older duplicate is runtime ready");
    expect(manager.deleteProfile(duplicateId).ok(),
           "current duplicate can be deleted before the older source");
  }

  expect(manager.listProfiles().size() == 2 && hasProfile(manager, activeId) &&
             hasProfile(manager, olderId),
         "mixed current and supported-older profiles remain manageable");
  const ProfileResult deleted = manager.deleteProfile(olderId);
  expect(deleted.ok() && deleted.message.empty(),
         "supported-older inactive profile deletes without a warning");
  expect(!std::filesystem::exists(olderPaths.root) &&
             !std::filesystem::exists(temp.path() / "profiles" /
                                      (".deleting-" + olderId)),
         "supported-older deletion removes canonical and tombstone paths");
  expect(manager.listProfiles().size() == 1 && hasProfile(manager, activeId) &&
             profileTransactionArtifacts(temp.path()).empty(),
         "supported-older deletion leaves only the active catalog profile");
}

void testSupportedOlderDeleteRollbackRestoresManageableSource() {
  TempDirectory temp("profile-supported-older-delete-rollback");
  const std::string activeId = "11111111-1111-4111-8111-111111111111";
  const std::string olderId = "22222222-2222-4222-8222-222222222222";
  std::vector<std::string> uuids{activeId, olderId};
  std::size_t uuidIndex = 0;
  bool inject = false;
  bool sourceRenameReached = false;
  bool commitSyncFailed = false;
  bool rollbackRenameReached = false;
  bool rollbackSyncReached = false;
  const auto profiles = temp.path() / "profiles";
  const auto source = profiles / olderId;
  const auto tombstone = profiles / (".deleting-" + olderId);

  auto dependencies = dependenciesFor();
  dependencies.generateUuid = [&] { return uuids.at(uuidIndex++); };
  dependencies.filesystem.durableRename = [&](const std::filesystem::path &from,
                                              const std::filesystem::path &to,
                                              std::string &error) {
    if (inject && from == source && to == tombstone) {
      sourceRenameReached = true;
    } else if (inject && from == tombstone && to == source) {
      rollbackRenameReached = true;
    }
    return atomic_file::renameDurably(from, to, error);
  };
  dependencies.filesystem.syncDirectory = [&](const std::filesystem::path &path,
                                              std::string &error) {
    if (inject && path == profiles && sourceRenameReached &&
        !rollbackRenameReached && !commitSyncFailed) {
      commitSyncFailed = true;
      error = "injected supported-older deletion commit sync failure";
      return false;
    }
    if (inject && path == profiles && rollbackRenameReached) {
      rollbackSyncReached = true;
    }
    return atomic_file::syncDirectory(path, error);
  };

  PlayerProfileManager manager(temp.path(), std::move(dependencies));
  expect(manager.Initialize().ok(),
         "supported-older rollback fixture initializes");
  const ProfileResult created = manager.createProfile("Older Rollback");
  expect(created.ok() && created.profile,
         "supported-older rollback target is created");
  if (!created.profile) {
    return;
  }
  const PlayerProfilePaths olderPaths = manager.pathsFor(olderId);
  seedSupportedOlderProfile(olderPaths, "supported-older rollback target");
  const std::string settingsBefore = readFile(olderPaths.settingsJson);
  const std::string inputBefore = readFile(olderPaths.inputJson);

  inject = true;
  const ProfileResult deleted = manager.deleteProfile(olderId);
  inject = false;
  expect(deleted.error == ProfileError::IoFailure,
         "supported-older commit-sync failure reports deletion failure");
  expect(
      sourceRenameReached && commitSyncFailed && rollbackRenameReached &&
          rollbackSyncReached,
      "supported-older deletion reaches commit failure and durable rollback");
  expect(std::filesystem::exists(source) && !std::filesystem::exists(tombstone),
         "supported-older deletion rollback restores only the source path");
  expect(manager.validateProfileForActivation(olderId).ok() &&
             hasProfile(manager, olderId) && manager.listProfiles().size() == 2,
         "restored supported-older source is manageable and cataloged");
  expect(
      !manager.validateProfile(olderId).ok(),
      "restored supported-older source remains intentionally runtime strict");
  expect(readFile(olderPaths.settingsJson) == settingsBefore &&
             readFile(olderPaths.inputJson) == inputBefore,
         "supported-older rollback preserves non-database profile data");
  expectSupportedOlderPayload(olderPaths,
                              "supported-older source after rollback");

  PlayerProfileManager recovered(
      temp.path(), dependenciesFor("33333333-3333-4333-8333-333333333333"));
  const ProfileResult initialized = recovered.Initialize();
  expect(initialized.ok(), "supported-older rollback state reinitializes: " +
                               initialized.message);
  expect(recovered.activeProfile().id == activeId &&
             recovered.validateProfileForActivation(olderId).ok() &&
             hasProfile(recovered, olderId) &&
             recovered.listProfiles().size() == 2 &&
             profileTransactionArtifacts(temp.path()).empty(),
         "clean reinitialization preserves the restored manageable source");
  expectSupportedOlderPayload(recovered.pathsFor(olderId),
                              "reinitialized supported-older source");
}

void testFutureDatabaseProfileIsNeverManageable() {
  for (const bool futureScoreDatabase : {true, false}) {
    TempDirectory temp(futureScoreDatabase ? "profile-future-managed-score"
                                           : "profile-future-managed-replay");
    const std::string activeId = "11111111-1111-4111-8111-111111111111";
    const std::string futureId = "22222222-2222-4222-8222-222222222222";
    const std::string duplicateId = "33333333-3333-4333-8333-333333333333";
    std::vector<std::string> uuids{activeId, futureId, duplicateId};
    std::size_t uuidIndex = 0;
    auto dependencies = dependenciesFor();
    dependencies.generateUuid = [&] { return uuids.at(uuidIndex++); };
    PlayerProfileManager manager(temp.path(), std::move(dependencies));
    expect(manager.Initialize().ok(), "future managed fixture initializes");
    const ProfileResult created = manager.createProfile("Future Inactive");
    expect(created.ok() && created.profile, "future managed target is created");
    if (!created.profile) {
      continue;
    }

    const PlayerProfilePaths paths = manager.pathsFor(futureId);
    const auto futureDatabase =
        futureScoreDatabase ? paths.scoresDb : paths.replaysDb;
    const int futureVersion = futureScoreDatabase
                                  ? ScoreRepository::kCurrentSchemaVersion + 1
                                  : ReplayRepository::kCurrentSchemaVersion + 1;
    setDatabaseVersion(futureDatabase, futureVersion,
                       futureScoreDatabase ? "future score" : "future replay");
    const std::string metadataBefore = readFile(paths.profileJson);
    const auto bootstrap = temp.path() / "active-profile.json";
    const std::string bootstrapBefore = readFile(bootstrap);
    const auto artifactsBefore = profileTransactionArtifacts(temp.path());

    expect(!hasProfile(manager, futureId),
           "future database profile is omitted from the catalog");
    expect(manager.renameProfile(futureId, "Rejected Future").error ==
               ProfileError::FutureVersion,
           "rename rejects a future database profile");
    expect(manager.duplicateProfile(futureId, "Rejected Future Copy").error ==
               ProfileError::FutureVersion,
           "duplicate rejects a future database profile");
    expect(manager.deleteProfile(futureId).error == ProfileError::FutureVersion,
           "delete rejects a future database profile");
    expect(manager.validateProfileForActivation(futureId).error ==
               ProfileError::FutureVersion,
           "activation preflight rejects a future database profile");
    expect(manager.validateProfile(futureId).error ==
               ProfileError::FutureVersion,
           "runtime validation rejects a future database profile");
    expect(manager.commitActiveProfile(futureId).error ==
               ProfileError::FutureVersion,
           "runtime commit rejects a future database profile");

    std::string versionError;
    expect(std::filesystem::exists(paths.root) &&
               sqliteDatabaseUserVersion(futureDatabase, versionError) ==
                   futureVersion,
           "future database path and version remain unchanged: " +
               versionError);
    expect(readFile(paths.profileJson) == metadataBefore &&
               readFile(bootstrap) == bootstrapBefore,
           "future database rejection preserves metadata and bootstrap");
    expect(profileTransactionArtifacts(temp.path()) == artifactsBefore,
           "future database rejection creates no transaction artifacts");
  }
}

void testSupportedOlderActiveProfileWaitsForSchemaOwners() {
  TempDirectory temp("profile-supported-older-active");
  PlayerProfileManager creator(temp.path(), dependenciesFor());
  expect(creator.Initialize().ok(), "supported-older fixture initializes");
  const PlayerProfilePaths paths = creator.activePaths();
  const std::string profileId = creator.activeProfile().id;

  {
    Database scores = openDatabase(paths.scoresDb);
    expect(scores != nullptr, "supported-older score marker database opens");
    if (!scores) {
      return;
    }
    expect(execute(scores.get(), "CREATE TABLE migration_marker(value TEXT);"
                                 "INSERT INTO migration_marker VALUES('score');"
                                 "PRAGMA user_version=5"),
           "score v5 fixture and marker are written");
  }
  std::string replayFixtureError;
  expect(
      replay_legacy_fixture::replaceWithVersion2Database(
          paths.replaysDb, 3,
          "CREATE TABLE migration_marker(value TEXT);"
          "INSERT INTO migration_marker VALUES('replay');"
          "INSERT INTO replays(id,chart_path,chart_sha256,chart_title,"
          "chart_artist,ln_mode,gauge_type,gauge_auto_shift,final_score,"
          "max_combo,final_gauge,clear_type) VALUES(1,'legacy.bms',"
          "'aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa',"
          "'Legacy','Artist',0,0,0,10,3,50.0,200)",
          replayFixtureError),
      "replay v3 fixture and marker are written: " + replayFixtureError);

  std::string versionError;
  expect(!creator.validateProfile(profileId).ok(),
         "strict public validation rejects a profile awaiting migration");
  expect(sqliteDatabaseUserVersion(paths.scoresDb, versionError) == 5 &&
             sqliteDatabaseUserVersion(paths.replaysDb, versionError) == 3,
         "strict validation does not mutate supported older databases");

  PlayerProfileManager reopened(
      temp.path(), dependenciesFor("22222222-2222-4222-8222-222222222222"));
  const ProfileResult initialized = reopened.Initialize();
  expect(initialized.ok() && reopened.activeProfile().id == profileId,
         "startup admits the active v5/v3 profile for its schema owners: " +
             initialized.message);
  expect(reopened.listProfiles().size() == 1,
         "profile discovery keeps a supported older profile selectable");
  expect(sqliteDatabaseUserVersion(paths.scoresDb, versionError) == 5 &&
             sqliteDatabaseUserVersion(paths.replaysDb, versionError) == 3,
         "profile startup preflight remains read-only");

  ScoreRepository score(paths.scoresDb);
  ReplayRepository replay(paths.replaysDb);
  expect(score.EnsureSchema() && replay.EnsureSchema(),
         "normal database owners migrate the admitted profile");
  score.Shutdown();
  replay.Shutdown();
  expect(sqliteDatabaseUserVersion(paths.scoresDb, versionError) ==
                 ScoreRepository::kCurrentSchemaVersion &&
             sqliteDatabaseUserVersion(paths.replaysDb, versionError) ==
                 ReplayRepository::kCurrentSchemaVersion,
         "database owners advance v5/v3 to the current schemas");
  expect(rowCount(paths.scoresDb, "migration_marker") == 1 &&
             rowCount(paths.replaysDb, "migration_marker") == 1,
         "database migrations preserve profile rows");
  expect(rowCount(paths.replaysDb, "legacy_chart_result_summaries") == 1 &&
             matchingRowCount(
                 paths.replaysDb,
                 "SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND "
                 "name IN('replays','replay_events','replay_touch_samples',"
                 "'replay_lane_cover_events','course_replays',"
                 "'course_replay_stages')") == 0,
         "owned migration preserves only legacy summary history");
  expect(reopened.validateProfile(profileId).ok(),
         "strict validation succeeds after owned migration");
}

void testProfileCrudConstraintsAndDataIsolation() {
  TempDirectory temp("profile-crud");
  std::vector<std::string> uuids = {
      "11111111-1111-4111-8111-111111111111",
      "22222222-2222-4222-8222-222222222222",
      "33333333-3333-4333-8333-333333333333",
  };
  std::size_t uuidIndex = 0;
  auto dependencies = dependenciesFor();
  dependencies.generateUuid = [&] { return uuids.at(uuidIndex++); };
  PlayerProfileManager manager(temp.path(), std::move(dependencies));
  expect(manager.Initialize().ok(), "CRUD manager initializes");
  const std::string firstId = manager.activeProfile().id;

  expect(manager.createProfile("   ").error == ProfileError::InvalidName,
         "blank profile names are rejected");
  expect(manager.createProfile(std::string("bad\0name", 8)).error ==
             ProfileError::InvalidName,
         "control characters in profile names are rejected");
  expect(manager.createProfile(std::string("bad\xC2\x85name", 9)).error ==
             ProfileError::InvalidName,
         "Unicode C1 controls in profile names are rejected");

  const auto created = manager.createProfile("Second Player");
  expect(created.ok() && created.profile.has_value(),
         "profile creation succeeds");
  const std::string secondId = created.profile ? created.profile->id : "";
  expect(std::filesystem::exists(manager.pathsFor(secondId).settingsJson) &&
             std::filesystem::exists(manager.pathsFor(secondId).inputJson) &&
             std::filesystem::exists(manager.pathsFor(secondId).scoresDb) &&
             std::filesystem::exists(manager.pathsFor(secondId).replaysDb),
         "created profile owns all isolated data files");
  expect(!std::filesystem::exists(manager.pathsFor(secondId).irCredentialsJson),
         "created profile does not create a credential file");

  auto sourceSettings =
      AppSettingsStore::Load(manager.pathsFor(firstId).settingsJson).settings;
  sourceSettings.selectedGameplayRuleset = "beatoraja";
  const auto skinPackage = skin::normalizePackageId("DuplicateSkin").package;
  const auto skinEntry =
      skinPackage
          ? skin::normalizeEntryPath(*skinPackage, "play/main.luaskin").entry
          : std::nullopt;
  if (skinEntry) {
    auto &entrySettings = sourceSettings.presentation().skin.entries[*skinEntry];
    entrySettings.options["Judge"] = 3;
    entrySettings.filePaths["Note"] = "notes/red.png";
    sourceSettings.presentation().skin.selected7KeyEntry = *skinEntry;
    sourceSettings.presentation().skin.gameplayCompatibilityEnabled = true;
  }
  std::string settingsError;
  expect(AppSettingsStore::Save(manager.pathsFor(firstId).settingsJson,
                                sourceSettings, settingsError),
         "duplicate source ruleset saves: " + settingsError);
  const auto persistedSourceSettings =
      AppSettingsStore::Load(manager.pathsFor(firstId).settingsJson);

  writeFile(
      manager.pathsFor(firstId).irCredentialsJson,
      R"({"schemaVersion":1,"providers":{"tachi":{"apiKey":"sentinel-api-key"}}})");
  seedIrOperationalState(manager.pathsFor(firstId).replaysDb,
                         "duplicate source");
  seedLegacySummaryHistory(manager.pathsFor(firstId).replaysDb,
                           "duplicate source");
  seedImportedIrScore(manager.pathsFor(firstId).scoresDb, "duplicate source");
  expect(rowCount(manager.pathsFor(firstId).replaysDb, "ir_outbox") == 3,
         "duplicate source starts with three IR operational rows");
  expect(rowCount(manager.pathsFor(firstId).replaysDb,
                  "ir_submission_receipts") == 1 &&
             rowCount(manager.pathsFor(firstId).replaysDb,
                      "ir_remote_scores") == 1 &&
             matchingRowCount(manager.pathsFor(firstId).scoresDb,
                              "SELECT COUNT(*) FROM scores WHERE "
                              "score_source=1") == 1,
         "duplicate source starts with account-scoped IR data");

  const auto duplicate = manager.duplicateProfile(firstId, "First Copy");
  expect(duplicate.ok() && duplicate.profile.has_value(),
         "profile duplication succeeds");
  const std::string copyId = duplicate.profile ? duplicate.profile->id : "";
  expect(readFile(manager.pathsFor(copyId).settingsJson) ==
             readFile(manager.pathsFor(firstId).settingsJson),
         "duplicate preserves settings bytes");
  expect(AppSettingsStore::Load(manager.pathsFor(copyId).settingsJson)
                 .settings.selectedGameplayRuleset == "beatoraja",
         "duplicate preserves the per-profile ruleset selection");
  const auto copiedSettings =
      AppSettingsStore::Load(manager.pathsFor(copyId).settingsJson);
  expect(persistedSourceSettings.status == AppSettingsLoadStatus::Loaded &&
             copiedSettings.status == AppSettingsLoadStatus::Loaded &&
             copiedSettings.settings.presentation().skin == persistedSourceSettings.settings.presentation().skin,
         "duplicate preserves selected skin configuration and viewport");
  expect(matchingRowCount(manager.pathsFor(copyId).scoresDb,
                          "SELECT COUNT(*) FROM scores WHERE score_source=0") ==
             matchingRowCount(manager.pathsFor(firstId).scoresDb,
                              "SELECT COUNT(*) FROM scores WHERE "
                              "score_source=0"),
         "duplicate snapshots local score data");
  expect(!std::filesystem::exists(manager.pathsFor(copyId).irCredentialsJson),
         "duplicate does not copy device-local IR credentials");
  expect(rowCount(manager.pathsFor(firstId).replaysDb, "ir_outbox") == 3,
         "duplication leaves source IR operational rows unchanged");
  expect(rowCount(manager.pathsFor(firstId).replaysDb,
                  "ir_submission_receipts") == 1 &&
             rowCount(manager.pathsFor(firstId).replaysDb,
                      "ir_remote_scores") == 1 &&
             matchingRowCount(manager.pathsFor(firstId).scoresDb,
                              "SELECT COUNT(*) FROM scores WHERE "
                              "score_source=1") == 1,
         "duplication leaves source account-scoped IR data unchanged");
  expect(rowCount(manager.pathsFor(copyId).replaysDb, "ir_outbox") == 0,
         "duplicate starts with no device-local IR operational rows");
  expect(rowCount(manager.pathsFor(copyId).replaysDb,
                  "ir_submission_receipts") == 0 &&
             rowCount(manager.pathsFor(copyId).replaysDb, "ir_remote_scores") ==
                 0 &&
             matchingRowCount(manager.pathsFor(copyId).scoresDb,
                              "SELECT COUNT(*) FROM scores WHERE "
                              "score_source=1") == 0,
         "duplicate starts with no account-scoped IR data");
  expect(rowCount(manager.pathsFor(firstId).replaysDb,
                  "legacy_chart_result_summaries") == 1 &&
             rowCount(manager.pathsFor(firstId).replaysDb,
                      "legacy_course_result_summaries") == 1 &&
             rowCount(manager.pathsFor(copyId).replaysDb,
                      "legacy_chart_result_summaries") == 1 &&
             rowCount(manager.pathsFor(copyId).replaysDb,
                      "legacy_course_result_summaries") == 1 &&
             matchingRowCount(
                 manager.pathsFor(copyId).replaysDb,
                 "SELECT COUNT(*) FROM legacy_chart_result_summaries WHERE "
                 "legacy_replay_id=91 AND partial=0") == 1 &&
             matchingRowCount(
                 manager.pathsFor(copyId).replaysDb,
                 "SELECT COUNT(*) FROM legacy_course_result_summaries WHERE "
                 "legacy_course_replay_id=92 AND partial=1 AND final_score IS "
                 "NULL") == 1,
         "duplication preserves complete and partial summary-only history");
  expect(matchingRowCount(
             manager.pathsFor(copyId).replaysDb,
             "SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name "
             "IN('replays','replay_events','replay_touch_samples',"
             "'replay_lane_cover_events','course_replays',"
             "'course_replay_stages')") == 0,
         "duplicated summary history has no legacy playback tables");
  expect(!directoryContains(manager.pathsFor(copyId).root, "sentinel-api-key"),
         "duplicate contains no credential bytes in any profile file");

  const auto renamed = manager.renameProfile(copyId, "Renamed Copy");
  expect(renamed.ok() && renamed.profile &&
             renamed.profile->displayName == "Renamed Copy",
         "profile rename persists new display name");
  expect(manager.deleteProfile(firstId).error ==
             ProfileError::ActiveProfileDeletion,
         "active profile cannot be deleted while another profile exists");

  expect(manager.commitActiveProfile(secondId).ok(),
         "active profile commit succeeds");
  expect(manager.activeProfile().id == secondId,
         "active profile changes only after commit");
  expect(manager.deleteProfile(copyId).ok(), "inactive copy can be deleted");
  expect(manager.deleteProfile(firstId).ok(),
         "former active profile can be deleted after switching");
  expect(manager.deleteProfile(secondId).error ==
             ProfileError::LastProfileDeletion,
         "the last profile cannot be deleted");
}

void testProfileRejectsLinkedOperationalFilesAndDatabases() {
  TempDirectory temp("profile-operational-file-safety");
  TempDirectory external("profile-operational-file-external");
  PlayerProfileManager manager(temp.path(), dependenciesFor());
  expect(manager.Initialize().ok(),
         "operational-file safety fixture initializes");
  const std::string profileId = manager.activeProfile().id;
  const PlayerProfilePaths paths = manager.activePaths();

  const std::array<std::pair<std::filesystem::path, std::string_view>, 2>
      operationalFiles = {{{paths.irCredentialsJson, "IR credentials"},
                           {paths.bokutachiCacheJson, "Bokutachi cache"}}};
  for (const auto &[profilePath, label] : operationalFiles) {
    const auto externalTarget = external.path() / profilePath.filename();
    const std::string sentinel = std::string(label) + " external data";
    writeFile(externalTarget, sentinel);

    std::error_code linkError;
    std::filesystem::create_symlink(externalTarget, profilePath, linkError);
    expect(!linkError, std::string(label) + " symlink fixture creates");
    if (!linkError) {
      expect(manager.validateProfile(profileId).error ==
                 ProfileError::IntegrityFailure,
             std::string(label) + " validation rejects a linked file");
      expect(readFile(externalTarget) == sentinel,
             std::string(label) +
                 " rejection leaves its external target untouched");
      std::filesystem::remove(profilePath, linkError);
      expect(!linkError, std::string(label) + " symlink fixture removes");
    }
    std::filesystem::create_hard_link(externalTarget, profilePath, linkError);
    expect(!linkError, std::string(label) + " hard-link fixture creates");
    if (!linkError) {
      expect(manager.validateProfile(profileId).error == ProfileError::IntegrityFailure,
             std::string(label) + " validation rejects a shared file");
      std::filesystem::remove(profilePath, linkError);
      expect(!linkError && readFile(externalTarget) == sentinel,
             std::string(label) + " external data survives rejection");
    }
  }

  for (const auto &database : {paths.scoresDb, paths.replaysDb}) {
    const auto alias = external.path() / database.filename();
    std::error_code error;
    std::filesystem::create_hard_link(database, alias, error);
    expect(!error, "database hard-link fixture creates");
    if (error) continue;
    expect(manager.validateProfileForActivation(profileId).error ==
               ProfileError::IntegrityFailure && manager.listProfiles().empty(),
           "a database shared with another path blocks activation and listing");
    std::filesystem::remove(alias, error);
    expect(!error && manager.validateProfile(profileId).ok(),
           "removing the alias restores profile usability");
  }
}

void testPracticeDirectoryLifecycleAndValidation() {
  constexpr std::string_view hash = "0123456789abcdef0123456789abcdef"
                                    "0123456789abcdef0123456789abcdef";
  TempDirectory temp("profile-practice");
  std::vector<std::string> uuids = {
      "11111111-1111-4111-8111-111111111111",
      "22222222-2222-4222-8222-222222222222",
  };
  std::size_t uuidIndex = 0;
  auto dependencies = dependenciesFor();
  dependencies.generateUuid = [&] { return uuids.at(uuidIndex++); };
  PlayerProfileManager manager(temp.path(), std::move(dependencies));
  expect(manager.Initialize().ok(), "practice-directory fixture initializes");
  const std::string sourceId = manager.activeProfile().id;
  const PlayerProfilePaths source = manager.activePaths();
  expect(source.practiceDirectory == source.root / "practice" &&
             std::filesystem::is_directory(source.practiceDirectory),
         "profile creation owns an empty practice directory");

  const auto presetPath =
      source.practiceDirectory / (std::string(hash) + ".json");
  writeFile(presetPath, validPracticePresetJson(hash));
  expect(manager.validateProfile(sourceId).ok(),
         "routine validation admits semantic hash-matched practice JSON");
  writeFile(presetPath, "{not-json");
  expect(manager.validateProfile(sourceId).ok() &&
             manager.validateProfileForActivation(sourceId).ok(),
         "malformed optional practice JSON remains structurally valid and "
         "activatable");
  const auto malformedVisibleProfiles = manager.listProfiles();
  expect(std::ranges::find(malformedVisibleProfiles, sourceId,
                           &PlayerProfile::id) !=
             malformedVisibleProfiles.end(),
         "malformed optional practice JSON does not hide its profile");
  writeFile(presetPath, validPracticePresetJson(hash));
  const std::array<std::string_view, 4> sidecarSuffixes = {
      ".tmp", ".bak", ".bak.pending", ".bak.previous"};
  for (const std::string_view suffix : sidecarSuffixes) {
    writeFile(std::filesystem::path(presetPath.string() + std::string(suffix)),
              "bounded transient bytes\n");
  }
  expect(manager.validateProfile(sourceId).ok(),
         "routine validation admits every exact bounded atomic sidecar");
  const auto visibleProfiles = manager.listProfiles();
  expect(std::ranges::find(visibleProfiles, sourceId, &PlayerProfile::id) !=
             visibleProfiles.end(),
         "a profile remains visible while atomic crash sidecars exist");
  const auto unknownSidecar =
      std::filesystem::path(presetPath.string() + ".bak.tmp");
  writeFile(unknownSidecar, "{}\n");
  expect(!manager.validateProfile(sourceId).ok(),
         "practice validation rejects unknown compound sidecar names");
  std::filesystem::remove(unknownSidecar);
  const auto backupPath = std::filesystem::path(presetPath.string() + ".bak");
  const auto checkPreserved = [&](const auto &file, std::size_t bytes) {
    auto preset = validPracticePresetJson(hash);
    preset.resize(bytes, ' ');
    writeFile(file, preset);
    PlayerProfileManager reopened(temp.path());
    expect(reopened.Initialize().ok() &&
               reopened.activeProfile().id == sourceId &&
               reopened.activePaths().scoresDb == source.scoresDb &&
               reopened.validateProfileForActivation(sourceId).ok() &&
               hasProfile(reopened, sourceId) && readFile(file) == preset,
           "practice size cannot hide a player or rewrite a legacy file");
  };
  checkPreserved(backupPath, practice::kMaximumPracticeFileBytes + 1);
  writeFile(backupPath, "bounded transient bytes\n");

  const auto duplicate = manager.duplicateProfile(sourceId, "Practice Copy");
  expect(duplicate.ok() && duplicate.profile,
         "profile with practice data duplicates");
  if (duplicate.profile) {
    const auto duplicatePractice =
        manager.pathsFor(duplicate.profile->id).practiceDirectory;
    const auto copied = duplicatePractice / presetPath.filename();
    expect(readFile(copied) == readFile(presetPath),
           "duplication copies validated practice JSON bytes");
    std::vector<std::string> duplicateEntries;
    for (const auto &entry :
         std::filesystem::directory_iterator(duplicatePractice)) {
      duplicateEntries.push_back(entry.path().filename().string());
    }
    expect(duplicateEntries ==
               std::vector<std::string>{presetPath.filename().string()},
           "duplication includes only primary practice JSON, not sidecars");
  }

  std::filesystem::remove(presetPath);
  for (const std::string_view suffix : sidecarSuffixes) {
    std::filesystem::remove(
        std::filesystem::path(presetPath.string() + std::string(suffix)));
  }
  std::filesystem::remove(source.practiceDirectory);
  expect(manager.validateProfile(sourceId).ok(),
         "legacy profile without a practice directory remains valid");

  std::filesystem::create_directory(source.practiceDirectory);
  writeFile(source.practiceDirectory / "not-a-hash.json", "{}\n");
  expect(!manager.validateProfile(sourceId).ok(),
         "practice validation rejects non-hash filenames");
  std::filesystem::remove_all(source.practiceDirectory);

  std::filesystem::create_directory(source.practiceDirectory);
  std::filesystem::create_directory(
      std::filesystem::path(presetPath.string() + ".bak.pending"));
  expect(!manager.validateProfile(sourceId).ok(),
         "practice validation rejects an exact sidecar that is not regular");
  std::filesystem::remove_all(source.practiceDirectory);

  std::filesystem::create_directory(source.practiceDirectory);
  std::filesystem::create_directory(source.practiceDirectory /
                                    (std::string(hash) + ".json"));
  expect(!manager.validateProfile(sourceId).ok(),
         "practice validation rejects non-regular entries");
  std::filesystem::remove_all(source.practiceDirectory);

  std::filesystem::create_directory(source.practiceDirectory);
  checkPreserved(presetPath, practice::kMaximumPracticeFileBytes);
  checkPreserved(presetPath, practice::kMaximumPracticeFileBytes + 1);
  for (int i = 0; i < 500; ++i) {
    auto name = std::to_string(i);
    name.insert(0, 64 - name.size(), 'a');
    writeFile(source.practiceDirectory / (name + ".json"), validPracticePresetJson(name));
  }
  expect(hasProfile(manager, sourceId), "large practice collections remain visible");
  const auto linked = temp.path() / "linked.json";
  std::filesystem::create_hard_link(presetPath, linked);
  expect(!manager.validateProfile(sourceId).ok(),
         "a linked practice file is rejected even in a large collection");
  std::filesystem::remove(linked);
  std::filesystem::remove_all(source.practiceDirectory);

  TempDirectory external("profile-practice-external");
  std::error_code linkError;
  std::filesystem::create_directory_symlink(
      external.path(), source.practiceDirectory, linkError);
  expect(!linkError, "practice-directory symlink fixture creates");
  if (!linkError) {
    expect(!manager.validateProfile(sourceId).ok(),
           "practice validation rejects a linked directory");
  }
}

void testReplayDirectoryDuplicationUsesOwnedVerifiedInventory() {
  TempDirectory temp("profile-replay-transfer");
  std::vector<std::string> uuids = {
      "11111111-1111-4111-8111-111111111111",
      "22222222-2222-4222-8222-222222222222",
      "33333333-3333-4333-8333-333333333333",
  };
  std::size_t uuidIndex = 0;
  auto dependencies = dependenciesFor();
  dependencies.generateUuid = [&] { return uuids.at(uuidIndex++); };
  PlayerProfileManager manager(temp.path(), std::move(dependencies));
  expect(manager.Initialize().ok(), "replay transfer fixture initializes");
  const auto source = manager.activePaths();
  expect(source.replayDirectory == source.root / "replay" &&
             std::filesystem::is_directory(source.replayDirectory),
         "new profile owns an empty replay directory");
  ReplayRepository repository(source.replaysDb);
  expect(repository.EnsureSchema(), "replay transfer repository opens");
  const auto active = installModernReplay(source, repository, 1, 'a');
  const auto missing = installModernReplay(source, repository, 2, 'b');
  std::filesystem::remove(source.root / missing.metadata.relativePath);
  const auto deleted = installModernReplay(source, repository, 3, 'c', true);
  auto future = installModernReplay(source, repository, 4, 'd');
  repository.Shutdown();
  future.metadata.codecVersion =
      replay::BeatorajaReplayCodec::kCodecVersion + 1;
  setReplayCodecVersion(source.replaysDb, future.id,
                        future.metadata.codecVersion);
  writeFile(source.replayDirectory / "unreferenced.brd", "unreferenced");

  const auto duplicate = manager.duplicateProfile(manager.activeProfile().id,
                                                  "Replay Transfer Copy");
  expect(duplicate.ok() && duplicate.profile,
         "profile with replay inventory duplicates: " + duplicate.message);
  if (duplicate.profile) {
    const auto copied = manager.pathsFor(duplicate.profile->id);
    replay::ReplayFileStore copiedStore(copied.root);
    expect(copiedStore.inspect(active.metadata).state ==
                   replay::ReplayFileState::Available &&
               !std::filesystem::exists(copied.root /
                                        missing.metadata.relativePath) &&
               !std::filesystem::exists(copied.root /
                                        deleted.metadata.relativePath) &&
               !std::filesystem::exists(copied.root /
                                        future.metadata.relativePath) &&
               !std::filesystem::exists(copied.replayDirectory /
                                        "unreferenced.brd"),
           "duplicate contains only current-codec verified replay bytes");
    ReplayRepository copiedRepository(copied.replaysDb);
    expect(copiedRepository.EnsureSchema(),
           "duplicated replay repository opens");
    const auto inventory = copiedRepository.ListModernReplayFileReferences();
    expect(inventory.status == ModernReplayFileInventoryStatus::Loaded &&
               inventory.entries.size() == 4,
           "duplicate preserves result references when optional or "
           "unsupported bytes are omitted");
  }
  expect(std::filesystem::exists(source.replayDirectory / "unreferenced.brd"),
         "duplication never mutates unreferenced source bytes");

  writeFile(source.root / active.metadata.relativePath, "corrupt");
  const auto failed = manager.duplicateProfile(manager.activeProfile().id,
                                               "Corrupt Replay Copy");
  expect(failed.error == ProfileError::IntegrityFailure &&
             !std::filesystem::exists(manager.pathsFor(uuids.back()).root),
         "corrupt owned replay aborts duplicate without visible target");
}

void testTransientDatabaseFailureKeepsActivePlayer() {
  TempDirectory temp("profile-startup-busy");
  PlayerProfileManager manager(temp.path());
  expect(manager.Initialize().ok(), "busy profile fixture initializes");
  const auto bootstrap = temp.path() / "active-profile.json";
  for (int count : {1, 2}) {
    if (count == 2) {
      const auto other = manager.createProfile("Second");
      expect(other.profile && manager.commitActiveProfile(other.profile->id).ok(),
             "busy profile fixture switches to second player");
    }
    const auto id = manager.activeProfile().id;
    const auto saved = readFile(bootstrap);
    {
      auto db = openDatabase(manager.activePaths().scoresDb);
      expect(db && execute(db.get(), "PRAGMA journal_mode=DELETE; BEGIN EXCLUSIVE"),
             "lock the selected player's database");
      PlayerProfileManager blocked(temp.path());
      expect(blocked.Initialize().error == ProfileError::IoFailure &&
                 readFile(bootstrap) == saved,
             "a locked score database never changes the selected player");
    }
    PlayerProfileManager retry(temp.path());
    expect(retry.Initialize().ok() && retry.activeProfile().id == id &&
               retry.listProfiles().size() == count,
           "retry after unlock sees the same player and profile count");
  }
}

void testRecoveryKeepsSelectedPlayerAndGoodBackup() {
  TempDirectory temp("profile-recover-selection");
  PlayerProfileManager manager(temp.path());
  expect(manager.Initialize().ok(), "backup fixture initializes");
  const auto first = manager.activeProfile().id;
  const auto other = manager.createProfile("Second");
  expect(other.profile && manager.commitActiveProfile(other.profile->id).ok(),
         "backup fixture switches to second player");
  const auto paths = manager.activePaths();
  const auto backup = paths.root / "settings.json.bak";
  const auto saved = readFile(paths.settingsJson);
  writeFile(backup, saved);
  writeFile(paths.settingsJson, "{broken");
  expect(hasProfile(manager, other.profile->id) &&
             readFile(paths.settingsJson) == "{broken",
         "catalog includes a recoverable player without repairing files");
  PlayerProfileManager reopened(temp.path());
  expect(reopened.Initialize().ok() &&
             reopened.activeProfile().id == other.profile->id &&
             reopened.activePaths().scoresDb == paths.scoresDb &&
             readFile(paths.settingsJson) == saved && readFile(backup) == saved,
         "validated settings backup restores the selected player and scores");
  bool preserved = false;
  for (const auto &entry : std::filesystem::directory_iterator(paths.root)) {
    if (entry.path().filename().string().starts_with("settings.json.damaged-")) {
      preserved = readFile(entry.path()) == "{broken";
    }
  }
  expect(preserved, "settings repair preserves the damaged original separately");
  const std::string future = "{\"schemaVersion\":99}";
  writeFile(paths.settingsJson, future);
  expect(reopened.Initialize().error == ProfileError::FutureVersion &&
             readFile(paths.settingsJson) == future && readFile(backup) == saved,
         "an older backup never replaces future settings");
  writeFile(paths.settingsJson, "{broken");
  std::filesystem::remove(backup);
  std::filesystem::create_hard_link(manager.pathsFor(first).settingsJson, backup);
  expect(!reopened.Initialize().ok() && readFile(paths.settingsJson) == "{broken",
         "recovery rejects a settings backup linked to another player");
  std::filesystem::remove(backup);
  writeFile(paths.settingsJson, saved);

  const auto bootstrap = temp.path() / "active-profile.json";
  const auto selection = temp.path() / "active-profile.json.bak";
  const auto selected = readFile(selection);
  for (const auto *suffix : {".bak", ".bak", ".bak.previous", ".bak.pending"}) {
    const auto candidate = temp.path() / (std::string("active-profile.json") + suffix);
    std::filesystem::remove(selection);
    writeFile(candidate, selected);
    writeFile(bootstrap, "{broken");
    expect(reopened.Initialize().ok() && reopened.activeProfile().id == first &&
               readFile(bootstrap) == selected && readFile(candidate) == selected,
           "recovery preserves the valid selection across repeated interruptions");
    std::filesystem::remove(candidate);
  }
}

void testFutureVersionsFailClosed() {
  TempDirectory temp("profile-future");
  PlayerProfileManager manager(temp.path(), dependenciesFor());
  expect(manager.Initialize().ok(), "future-version test initializes");
  const auto bootstrap = temp.path() / "active-profile.json";
  const std::string bootstrapBefore = readFile(bootstrap);
  writeFile(manager.activePaths().profileJson,
            "{\"schemaVersion\":99,\"id\":\"" + manager.activeProfile().id +
                "\",\"displayName\":\"Future\",\"createdAt\":\"x\","
                "\"lastUsedAt\":\"x\"}\n");

  PlayerProfileManager reopened(temp.path(), dependenciesFor());
  const auto result = reopened.Initialize();
  expect(result.error == ProfileError::FutureVersion,
         "future profile version fails closed");
  expect(readFile(bootstrap) == bootstrapBefore,
         "future profile version leaves bootstrap untouched");

  writeFile(bootstrap, "{\"schemaVersion\":99,\"activeProfileId\":\"" +
                           manager.activeProfile().id + "\"}\n");
  const std::string futureBootstrap = readFile(bootstrap);
  PlayerProfileManager futureBootstrapManager(temp.path(), dependenciesFor());
  expect(futureBootstrapManager.Initialize().error ==
             ProfileError::FutureVersion,
         "future bootstrap version fails closed");
  expect(readFile(bootstrap) == futureBootstrap,
         "future bootstrap remains byte-for-byte unchanged");

  TempDirectory orphanTemp("profile-future-orphan");
  PlayerProfileManager orphanCreator(orphanTemp.path(), dependenciesFor());
  expect(orphanCreator.Initialize().ok(), "future orphan fixture initializes");
  const auto orphanProfile = orphanCreator.activePaths().profileJson;
  const std::string orphanId = orphanCreator.activeProfile().id;
  std::error_code removeError;
  std::filesystem::remove(orphanTemp.path() / "active-profile.json",
                          removeError);
  expect(!removeError, "future orphan bootstrap is removed for test setup");
  writeFile(orphanProfile,
            "{\"schemaVersion\":99,\"id\":\"" + orphanId +
                "\",\"displayName\":\"Future\",\"createdAt\":\"x\","
                "\"lastUsedAt\":\"x\"}\n");
  PlayerProfileManager orphanReopen(
      orphanTemp.path(),
      dependenciesFor("22222222-2222-4222-8222-222222222222"));
  expect(orphanReopen.Initialize().error == ProfileError::FutureVersion,
         "future orphan profile blocks replacement migration");
  expect(!std::filesystem::exists(orphanTemp.path() / "active-profile.json"),
         "future orphan profile does not create a replacement bootstrap");
}
void testSnapshotComparisonStaysWithTheCopiedGeneration() {
  TempDirectory temp("snapshot-generation");
  auto legacy = seedLegacyData(temp.path());
  expect(execute(legacy.scoreConnection.get(),
                 "CREATE TABLE later_score(value); INSERT INTO later_score VALUES(150)"),
         "snapshot generation fixture is seeded");
  auto dependencies = dependenciesFor();
  dependencies.beforeMigrationPhase = [&](ProfileMigrationPhase phase, std::string &) {
    return phase != ProfileMigrationPhase::CompareRows ||
           execute(legacy.scoreConnection.get(), "INSERT INTO later_score VALUES(175)");
  };
  PlayerProfileManager manager(temp.path(), dependencies);
  const auto result = manager.Initialize();
  expect(result.ok(), "a new row after the backup does not reject the validated snapshot");
  if (result.ok()) {
    expect(rowCount(manager.activePaths().scoresDb, "later_score") == 1 &&
               rowCount(temp.path() / "db" / "score.db", "later_score") == 2,
           "the copy retains its own generation and the source retains new rows");
  }
}

void testDuplicateRetryUsesOnlyAnInterruptedDestination() {
  for (int interruption : {0, 1, 2}) {
    TempDirectory temp("duplicate-resume");
    PlayerProfileManager initial(temp.path());
    expect(initial.Initialize().ok(), "interrupted duplicate fixture initializes");
    const auto sourceId = initial.activeProfile().id;
    const auto existing = initial.createProfile("Copy");
    expect(existing.ok(), "preexisting same-name player is created");
    if (!existing.profile) return;
    const auto root = temp.path() / "profiles";
    std::string interruptedId;
    struct Interrupted {};
    PlayerProfileManagerDependencies dependencies;
    dependencies.filesystem.durableRename =
        [&](const auto &from, const auto &to, std::string &error) {
          if (!from.filename().string().starts_with(".staging-")) {
            return atomic_file::renameDurably(from, to, error);
          }
          interruptedId = to.filename().string();
          if (interruption == 0) throw Interrupted{};
          const bool moved = atomic_file::renameDurably(from, to, error);
          if (moved && interruption == 1) throw Interrupted{};
          return moved;
        };
    dependencies.filesystem.syncDirectory = [&](const auto &path, std::string &error) {
      const bool synced = atomic_file::syncDirectory(path, error);
      if (synced && !interruptedId.empty() && path == root && interruption == 2) {
        throw Interrupted{};
      }
      return synced;
    };
    PlayerProfileManager running(temp.path(), dependencies);
    expect(running.Initialize().ok(), "interruptible manager initializes");
    try {
      (void)running.duplicateProfile(sourceId, "Copy");
      expect(false, "duplicate interruption point is reached");
    } catch (const Interrupted &) {
    }
    PlayerProfileManager recovered(temp.path());
    expect(recovered.Initialize().ok(), "interrupted duplicate restart initializes");
    const auto retried = recovered.duplicateProfile(sourceId, "Copy");
    expect(retried.ok() && retried.profile &&
               retried.profile->id != existing.profile->id &&
               (interruption == 0 || retried.profile->id == interruptedId) &&
               recovered.listProfiles().size() == 3 &&
               hasProfile(recovered, existing.profile->id),
           "a retry publishes one copy without merging same-name players");
    const auto distinct = recovered.duplicateProfile(sourceId, "Copy");
    expect(distinct.ok() && recovered.listProfiles().size() == 4,
           "a new completed request may use the same display name");
  }
}

void testPendingDurationRequiresCompletedMigrations() {
  TempDirectory temp("pending-score-structure");
  PlayerProfileManager manager(temp.path());
  expect(manager.Initialize().ok(), "pending score fixture initializes");
  const auto id = manager.activeProfile().id;
  const auto scores = manager.activePaths().scoresDb;
  setDatabaseVersion(scores, 12, "deferred duration");
  expect(manager.validateProfile(id).error == ProfileError::IntegrityFailure,
         "version 12 requires the deferred completion marker");
  auto db = openDatabase(scores);
  expect(execute(db.get(),
                 "CREATE TABLE score_v14_migration_state("
                 "completed INTEGER NOT NULL PRIMARY KEY CHECK(completed=1)) WITHOUT ROWID;"
                 "INSERT INTO score_v14_migration_state VALUES(1)"),
         "deferred structural migration fixture records completion");
  db.reset();
  const auto pending = manager.validateProfile(id);
  expect(pending.ok(),
         "an otherwise migrated score database can wait for chart metadata: " +
             pending.message);
  db = openDatabase(scores);
  expect(execute(db.get(), "DELETE FROM score_v15_migration_state"),
         "incomplete migration fixture removes its completion marker");
  db.reset();
  expect(manager.validateProfile(id).error == ProfileError::IntegrityFailure,
         "a bare version 12 does not imply completed migrations");
}

void testLastUsableProfileSurvivesCorruptSiblings() {
  TempDirectory temp("last-manageable");
  PlayerProfileManager manager(temp.path());
  expect(manager.Initialize().ok(), "last manageable fixture initializes");
  const auto target = manager.createProfile("Keep");
  const auto damaged = manager.createProfile("Damaged");
  if (!target.profile || !damaged.profile) {
    expect(false, "last manageable fixture creates its players");
    return;
  }
  writeFile(manager.activePaths().scoresDb, "damaged");
  writeFile(manager.pathsFor(damaged.profile->id).replaysDb, "damaged");
  expect(!manager.validateProfileForActivation(manager.activeProfile().id).ok() &&
             !manager.validateProfileForActivation(damaged.profile->id).ok(),
         "both damaged databases are excluded from the valid player count");
  const auto deleted = manager.deleteProfile(target.profile->id);
  expect(deleted.error == ProfileError::LastProfileDeletion,
         "corrupt siblings cannot authorize deletion of the last valid player: " +
             deleted.message);
  const auto overwritten = manager.installProfile(*target.profile, target.profile->id,
                                                 [](auto &, auto &) { return false; });
  expect(overwritten.error == ProfileError::LastProfileDeletion &&
             manager.validateProfile(target.profile->id).ok(),
         "corrupt siblings cannot authorize overwrite of the last valid player: " +
             overwritten.message);
}

void runBootstrapShard() {
  testTempDirectoryRetriesOccupiedCandidate();
  testSqliteSnapshotIncludesWalAndValidatesIdentifiers();
  testFirstRunCreatesMissingApplicationDataRoot();
  testFirstRunMigrationIsLosslessAndIdempotent();
  testEveryPreFinalizeFailureCleansStaging();
  testFinalizedOrphanRecoversAfterBootstrapFailure();
  testDurableFinalizePrecedesBootstrapAndRecoversAfterSyncFailure();
  testFailedCreateCommitSyncLeavesNoVisibleProfile();
  testFailedDuplicateCommitSyncLeavesNoVisibleProfile();
  testNewProfileFaultFixturesReuseOneSeedAndRemainIsolated();
  testCreateAndDuplicateFaultMatrixHasFilesystemDerivedOutcomes();
  testSnapshotComparisonStaysWithTheCopiedGeneration();
  testDuplicateRetryUsesOnlyAnInterruptedDestination();
}

void runDeletionShard() {
  testProfileDeletionFaultFixturesReuseOneSeedAndRemainIsolated();
  testProfileDeletionFaultMatrixHasFilesystemDerivedOutcomes();
  testProfilesRootSymlinkNeverEscapesApplicationRoot();
  testPartialTombstoneCleanupNeverRestoresOrExposesProfile();
  testFailedDeleteCommitSyncRestoresProfile();
  testFutureLegacyDatabaseVersionFailsClosedBeforeMigration();
  testSupportedOlderInactiveProfileUsesManagePolicy();
  testSupportedOlderDeleteRollbackRestoresManageableSource();
  testFutureDatabaseProfileIsNeverManageable();
  testSupportedOlderActiveProfileWaitsForSchemaOwners();
  testPendingDurationRequiresCompletedMigrations();
  testLastUsableProfileSurvivesCorruptSiblings();
}

void runIntegrityShard() {
  testProfileCrudConstraintsAndDataIsolation();
  testProfileRejectsLinkedOperationalFilesAndDatabases();
  testPracticeDirectoryLifecycleAndValidation();
  testReplayDirectoryDuplicationUsesOwnedVerifiedInventory();
  testTransientDatabaseFailureKeepsActivePlayer();
  testRecoveryKeepsSelectedPlayerAndGoodBackup();
  testFutureVersionsFailClosed();
}

bool runShard(std::string_view shard) {
  if (shard == "bootstrap") {
    runBootstrapShard();
    return true;
  }
  if (shard == "deletion") {
    runDeletionShard();
    return true;
  }
  if (shard == "integrity") {
    runIntegrityShard();
    return true;
  }
  return false;
}

void printShardUsage(const char *program) {
  std::cerr << "Usage: " << program
            << " [--shard bootstrap|deletion|integrity]\n";
}
} // namespace

int main(int argc, char *argv[]) {
  if (argc == 1) {
    runBootstrapShard();
    runDeletionShard();
    runIntegrityShard();
  } else if (argc == 3 && std::string_view(argv[1]) == "--shard" &&
             runShard(argv[2])) {
  } else {
    std::cerr << "Unsupported shard selector.\n";
    printShardUsage(argv[0]);
    return 2;
  }

  if (failures != 0) {
    std::cerr << failures << " player profile test(s) failed.\n";
    return 1;
  }
  std::cout << "Player profile manager tests passed.\n";
  return 0;
}
