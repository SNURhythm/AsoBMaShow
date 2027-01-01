#include "support/SqliteInitializationTrace.h"
#include "repositories/ReplayRepository.h"
#include "repositories/ReplayRepositoryLegacyMigration.h"
#include "repositories/ReplayRepositoryMigrationTestAccess.h"
#include "repositories/SqliteRAII.h"
#include "ScoreProvenance.h"
#include "support/AllocationFailure.h"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#if defined(__APPLE__) || defined(__linux__)
#include <spawn.h>
#include <sys/wait.h>
extern char **environ;
#endif

namespace {

class TemporaryDirectory {
public:
  TemporaryDirectory() {
    const auto stamp =
        std::chrono::steady_clock::now().time_since_epoch().count();
    path = std::filesystem::temp_directory_path() /
           ("asobmashow-legacy-cutover-" + std::to_string(stamp));
    assert(std::filesystem::create_directories(path));
  }
  ~TemporaryDirectory() {
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
  }

  std::filesystem::path path;
};

SqliteConnectionHandle openDatabase(const std::filesystem::path &path) {
  sqlite3 *raw = nullptr;
  assert(sqlite3_open(path.string().c_str(), &raw) == SQLITE_OK);
  assert(sqlite3_exec(raw, "PRAGMA foreign_keys=ON", nullptr, nullptr,
                      nullptr) == SQLITE_OK);
  return SqliteConnectionHandle(raw);
}

void exec(sqlite3 *database, std::string_view sql) {
  char *error = nullptr;
  const std::string statement(sql);
  if (sqlite3_exec(database, statement.c_str(), nullptr, nullptr, &error) !=
      SQLITE_OK) {
    std::cerr << (error != nullptr ? error : "SQLite failure") << '\n';
    sqlite3_free(error);
    std::abort();
  }
}

int queryInt(sqlite3 *database, std::string_view sql) {
  SqliteStatementHandle statement;
  assert(prepareSqliteStatement(database, std::string(sql), statement) ==
         SQLITE_OK);
  assert(sqlite3_step(statement.get()) == SQLITE_ROW);
  const int value = sqlite3_column_int(statement.get(), 0);
  assert(sqlite3_step(statement.get()) == SQLITE_DONE);
  return value;
}

std::string queryText(sqlite3 *database, std::string_view sql) {
  SqliteStatementHandle statement;
  assert(prepareSqliteStatement(database, std::string(sql), statement) ==
         SQLITE_OK);
  assert(sqlite3_step(statement.get()) == SQLITE_ROW);
  const std::string value = sqliteColumnString(statement.get(), 0);
  assert(sqlite3_step(statement.get()) == SQLITE_DONE);
  return value;
}

bool tableExists(sqlite3 *database, std::string_view table) {
  SqliteStatementHandle statement;
  assert(prepareSqliteStatement(
             database,
             "SELECT 1 FROM sqlite_master WHERE type='table' AND name=?",
             statement) == SQLITE_OK);
  assert(sqlite3_bind_text(statement.get(), 1, table.data(),
                           static_cast<int>(table.size()),
                           SQLITE_TRANSIENT) == SQLITE_OK);
  return sqlite3_step(statement.get()) == SQLITE_ROW;
}

std::string readFile(const std::filesystem::path &path) {
  std::ifstream input(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(input),
          std::istreambuf_iterator<char>()};
}

void createVersion2Fixture(const std::filesystem::path &path) {
  auto database = openDatabase(path);
  exec(database.get(),
       "CREATE TABLE replays("
       "id INTEGER PRIMARY KEY AUTOINCREMENT,chart_path TEXT,chart_md5 TEXT,"
       "chart_sha256 TEXT,chart_title TEXT,chart_artist TEXT,"
       "ln_mode INTEGER NOT NULL DEFAULT 0,gauge_type INTEGER NOT NULL,"
       "gauge_auto_shift INTEGER NOT NULL,final_score INTEGER NOT NULL,"
       "max_combo INTEGER NOT NULL DEFAULT 0,final_gauge REAL NOT NULL,"
       "clear_type INTEGER NOT NULL,random_seed INTEGER,random_prng TEXT,"
       "random_values TEXT,play_option TEXT,play_option_seed INTEGER,"
       "play_option2 TEXT,play_option2_seed INTEGER,assist_option TEXT,"
       "created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP)");
  exec(database.get(),
       "CREATE TABLE replay_events("
       "id INTEGER PRIMARY KEY AUTOINCREMENT,replay_id INTEGER NOT NULL,"
       "event_index INTEGER NOT NULL,action INTEGER NOT NULL,lane INTEGER NOT "
       "NULL,"
       "note_time_micros INTEGER NOT NULL,song_time_micros INTEGER NOT NULL,"
       "judge_time_micros INTEGER NOT NULL,judgement INTEGER NOT NULL,"
       "diff_micros INTEGER NOT NULL,gauge REAL NOT NULL,gauge_type INTEGER "
       "NOT NULL,"
       "combo INTEGER NOT NULL,score INTEGER NOT NULL,"
       "FOREIGN KEY(replay_id) REFERENCES replays(id) ON DELETE CASCADE)");
  exec(database.get(),
       "CREATE TABLE replay_touch_samples("
       "id INTEGER PRIMARY KEY AUTOINCREMENT,replay_id INTEGER NOT NULL,"
       "sample_index INTEGER NOT NULL,action INTEGER NOT NULL,"
       "finger_id INTEGER NOT NULL,song_time_micros INTEGER NOT NULL,"
       "x REAL NOT NULL,y REAL NOT NULL,"
       "FOREIGN KEY(replay_id) REFERENCES replays(id) ON DELETE CASCADE)");
  exec(database.get(),
       "CREATE TABLE replay_lane_cover_events("
       "id INTEGER PRIMARY KEY AUTOINCREMENT,replay_id INTEGER NOT NULL,"
       "event_index INTEGER NOT NULL,song_time_micros INTEGER NOT NULL,"
       "note_start_position_percent INTEGER NOT NULL,"
       "reset_visible_time_reference INTEGER NOT NULL,"
       "FOREIGN KEY(replay_id) REFERENCES replays(id) ON DELETE CASCADE)");
  exec(database.get(),
       "CREATE TABLE course_replays("
       "id INTEGER PRIMARY KEY AUTOINCREMENT,course_id INTEGER NOT NULL,"
       "course_name TEXT,course_group_name TEXT,constraint_json TEXT,"
       "gauge_type INTEGER NOT NULL,gauge_profile INTEGER NOT NULL DEFAULT 0,"
       "gauge_auto_shift INTEGER NOT NULL,ln_mode INTEGER NOT NULL DEFAULT 0,"
       "requested_play_option TEXT,assist_option TEXT,final_score INTEGER NOT "
       "NULL,"
       "max_combo INTEGER NOT NULL DEFAULT 0,final_gauge REAL NOT NULL,"
       "clear_type INTEGER NOT NULL,completed_charts INTEGER NOT NULL,"
       "total_charts INTEGER NOT NULL,"
       "created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP)");
  exec(database.get(),
       "CREATE TABLE course_replay_stages("
       "id INTEGER PRIMARY KEY AUTOINCREMENT,course_replay_id INTEGER NOT NULL,"
       "stage_index INTEGER NOT NULL,replay_id INTEGER NOT NULL,"
       "rest_micros_after_stage INTEGER NOT NULL DEFAULT 0,"
       "FOREIGN KEY(course_replay_id) REFERENCES course_replays(id) ON DELETE "
       "CASCADE,"
       "FOREIGN KEY(replay_id) REFERENCES replays(id) ON DELETE CASCADE)");

  exec(database.get(),
       "INSERT INTO replays(id,chart_path,chart_md5,chart_sha256,chart_title,"
       "chart_artist,ln_mode,gauge_type,gauge_auto_shift,final_score,max_combo,"
       "final_gauge,clear_type,created_at) VALUES"
       "(11,'BMS/kept.bms','aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa',"
       "'bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb',"
       "'Kept','Artist',1,0,0,1234,456,72.5,300,'2026-07-01 02:03:04'),"
       "(12,'BMS/partial.bms','broken','broken','Partial','Artist',"
       "1,0,0,'malformed',44,20.0,100,'2026-07-02 02:03:04')");
  exec(database.get(),
       "INSERT INTO replay_events(replay_id,event_index,action,lane,"
       "note_time_micros,song_time_micros,judge_time_micros,judgement,"
       "diff_micros,gauge,gauge_type,combo,score)"
       " VALUES(11,0,0,1,1,2,3,0,0,99.0,0,9999,999999)");
  exec(database.get(),
       "INSERT INTO replay_touch_samples(replay_id,sample_index,action,"
       "finger_id,song_time_micros,x,y) VALUES(11,0,0,1,2,0.5,0.5)");
  exec(database.get(),
       "INSERT INTO replay_lane_cover_events(replay_id,event_index,"
       "song_time_micros,note_start_position_percent,"
       "reset_visible_time_reference) VALUES(11,0,2,25,1)");
  exec(database.get(),
       "INSERT INTO course_replays(id,course_id,course_name,course_group_name,"
       "constraint_json,gauge_type,gauge_profile,gauge_auto_shift,ln_mode,"
       "requested_play_option,assist_option,final_score,max_combo,final_gauge,"
       "clear_type,completed_charts,total_charts,created_at) VALUES"
       "(21,7,'Partial Course','Group','{}',0,0,0,1,'NORMAL','OFF',"
       "777,88,55.5,200,1,2,'2026-07-03 02:03:04')");
  exec(database.get(),
       "INSERT INTO course_replay_stages(course_replay_id,stage_index,"
       "replay_id,rest_micros_after_stage) VALUES(21,0,11,123456)");
  exec(database.get(), "PRAGMA user_version=2");
}

void restoreClosedKeyModeChecks(sqlite3 *database) {
  for (const auto *table : {"modern_chart_results", "modern_course_stages"}) {
    if (queryInt(database, "SELECT COUNT(*) FROM pragma_table_info('" +
                              std::string(table) + "') WHERE name='bad_points'") != 0) {
      exec(database, "ALTER TABLE " + std::string(table) +
                         " DROP COLUMN bad_points");
    }
  }
  exec(database, "PRAGMA writable_schema=ON");
  exec(database, "UPDATE sqlite_schema SET sql=replace(sql,'CHECK(key_mode>0)',"
                 "'CHECK(key_mode IN (5,7,9,10,14,24,48))') WHERE name IN "
                 "('modern_chart_results','modern_course_stages')");
  const int schemaVersion = queryInt(database, "PRAGMA schema_version");
  exec(database, "PRAGMA schema_version=" + std::to_string(schemaVersion + 1));
  exec(database, "PRAGMA writable_schema=OFF");
}

void createVersion13Fixture(const std::filesystem::path &path) {
  {
    ReplayRepository repository(path);
    assert(repository.EnsureSchema());
    repository.Shutdown();
  }

  auto database = openDatabase(path);
  exec(database.get(), "PRAGMA foreign_keys=OFF");
  restoreClosedKeyModeChecks(database.get());
  exec(database.get(), "DROP TABLE ir_submission_receipts");
  exec(database.get(), "DROP TABLE legacy_course_result_summaries");
  exec(database.get(), "DROP TABLE legacy_chart_result_summaries");
  exec(database.get(),
       "CREATE TABLE replays("
       "id INTEGER PRIMARY KEY AUTOINCREMENT,chart_path TEXT,chart_md5 TEXT,"
       "chart_sha256 TEXT,chart_title TEXT,chart_artist TEXT,"
       "ln_mode INTEGER NOT NULL DEFAULT 0,gauge_type INTEGER NOT NULL,"
       "gauge_auto_shift INTEGER NOT NULL,final_score INTEGER NOT NULL,"
       "max_combo INTEGER NOT NULL DEFAULT 0,final_gauge REAL NOT NULL,"
       "clear_type INTEGER NOT NULL,random_seed INTEGER,random_prng TEXT,"
       "random_values TEXT,play_option TEXT,play_option_seed INTEGER,"
       "play_option2 TEXT,play_option2_seed INTEGER,assist_option TEXT,"
       "created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,"
       "ruleset_version INTEGER NOT NULL DEFAULT 0,"
       "eligibility INTEGER NOT NULL DEFAULT 2,provenance_json TEXT NOT NULL,"
       "attempt_id TEXT,attempt_fingerprint TEXT)");
  exec(database.get(),
       "CREATE UNIQUE INDEX idx_replays_attempt_id ON replays(attempt_id) "
       "WHERE attempt_id IS NOT NULL");
  exec(database.get(),
       "CREATE TABLE replay_events(id INTEGER PRIMARY KEY,replay_id INTEGER)");
  exec(database.get(),
       "CREATE TABLE replay_touch_samples(id INTEGER PRIMARY KEY,replay_id "
       "INTEGER)");
  exec(database.get(),
       "CREATE TABLE replay_lane_cover_events(id INTEGER PRIMARY KEY,replay_id "
       "INTEGER)");
  exec(
      database.get(),
      "CREATE TABLE course_replays("
      "id INTEGER PRIMARY KEY AUTOINCREMENT,course_id INTEGER NOT NULL,"
      "course_key TEXT NOT NULL DEFAULT '',course_name TEXT,"
      "course_group_name TEXT,constraint_json TEXT,gauge_type INTEGER NOT NULL,"
      "gauge_profile INTEGER NOT NULL DEFAULT 0,gauge_auto_shift INTEGER NOT "
      "NULL,ln_mode INTEGER NOT NULL DEFAULT 0,requested_play_option TEXT,"
      "assist_option TEXT,final_score INTEGER NOT NULL,max_combo INTEGER NOT "
      "NULL DEFAULT 0,final_gauge REAL NOT NULL,clear_type INTEGER NOT NULL,"
      "completed_charts INTEGER NOT NULL,total_charts INTEGER NOT NULL,"
      "created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,"
      "ruleset_version INTEGER NOT NULL DEFAULT 0,"
      "eligibility INTEGER NOT NULL DEFAULT 2,provenance_json TEXT NOT NULL)");
  exec(database.get(),
       "CREATE TABLE course_replay_stages(id INTEGER PRIMARY KEY,"
       "course_replay_id INTEGER,replay_id INTEGER)");
  exec(database.get(),
       "CREATE TABLE pending_chart_score_writes("
       "attempt_id TEXT PRIMARY KEY NOT NULL,replay_id INTEGER NOT NULL UNIQUE,"
       "chart_path TEXT NOT NULL,chart_md5 TEXT NOT NULL,chart_sha256 TEXT NOT "
       "NULL,chart_title TEXT NOT NULL,chart_artist TEXT NOT NULL,"
       "ln_mode INTEGER NOT NULL,score INTEGER NOT NULL,max_score INTEGER NOT "
       "NULL,max_combo INTEGER NOT NULL,combo_break INTEGER NOT NULL,"
       "pgreat INTEGER NOT NULL,great INTEGER NOT NULL,good INTEGER NOT NULL,"
       "bad INTEGER NOT NULL,poor INTEGER NOT NULL,kpoor INTEGER NOT NULL,"
       "fast INTEGER NOT NULL,slow INTEGER NOT NULL,final_gauge REAL NOT NULL,"
       "clear_type INTEGER NOT NULL,ruleset_version INTEGER NOT NULL,"
       "eligibility INTEGER NOT NULL,provenance_json TEXT NOT NULL,"
       "created_at TEXT NOT NULL,recovery_attempts INTEGER NOT NULL DEFAULT 0,"
       "last_recovery_at TEXT,FOREIGN KEY(replay_id) REFERENCES replays(id) ON "
       "DELETE CASCADE)");
  exec(database.get(),
       "CREATE INDEX idx_pending_chart_score_created ON "
       "pending_chart_score_writes(recovery_attempts,last_recovery_at,"
       "created_at,attempt_id)");
  exec(database.get(),
       "CREATE TABLE ir_submission_receipts("
       "id INTEGER PRIMARY KEY AUTOINCREMENT,provider_id TEXT NOT NULL,"
       "server_origin TEXT NOT NULL,replay_id INTEGER,modern_chart_result_id "
       "INTEGER,attempt_id TEXT NOT NULL,chart_md5 TEXT,chart_sha256 TEXT NOT "
       "NULL,remote_user_id INTEGER,remote_chart_id TEXT,remote_score_id TEXT,"
       "confirmation_source INTEGER NOT NULL,observed_in_snapshot INTEGER NOT "
       "NULL DEFAULT 0,confirmed_at_ms INTEGER NOT NULL,"
       "UNIQUE(provider_id,server_origin,replay_id),"
       "UNIQUE(provider_id,server_origin,modern_chart_result_id),"
       "CHECK((replay_id IS NOT NULL)!=(modern_chart_result_id IS NOT NULL)),"
       "CHECK(observed_in_snapshot IN(0,1)),FOREIGN KEY(replay_id) REFERENCES "
       "replays(id) ON DELETE CASCADE,FOREIGN KEY(modern_chart_result_id) "
       "REFERENCES modern_chart_results(id) ON DELETE CASCADE)");
  exec(database.get(),
       "CREATE INDEX idx_ir_submission_receipts_attempt ON "
       "ir_submission_receipts(provider_id,server_origin,attempt_id)");
  exec(database.get(),
       "CREATE INDEX idx_ir_submission_receipts_remote_score ON "
       "ir_submission_receipts(provider_id,server_origin,remote_score_id)");

  constexpr std::string_view provenance =
      "{\"schemaVersion\":1,\"ruleset\":{\"version\":0},\"stages\":[],"
      "\"eligibility\":\"legacy-unverified\"}";
  exec(database.get(),
       "INSERT INTO replays(id,chart_path,chart_md5,chart_sha256,chart_title,"
       "chart_artist,ln_mode,gauge_type,gauge_auto_shift,final_score,max_combo,"
       "final_gauge,clear_type,created_at,ruleset_version,eligibility,"
       "provenance_json,attempt_id,attempt_fingerprint) VALUES"
       "(11,'BMS/inactive.bms','aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa',"
       "'bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb',"
       "'Inactive','Artist',1,0,0,1111,111,71.0,300,'2026-07-04',0,2,'" +
           std::string(provenance) +
           "','legacy-inactive','fingerprint-inactive'),"
           "(12,'BMS/ready.bms','cccccccccccccccccccccccccccccccc',"
           "'dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd',"
           "'Ready','Artist',1,0,0,2222,222,72.0,300,'2026-07-05',0,2,'" +
           std::string(provenance) + "','legacy-ready','fingerprint-ready')");
  exec(database.get(),
       "INSERT INTO course_replays(id,course_id,course_key,course_name,"
       "course_group_name,constraint_json,gauge_type,gauge_profile,"
       "gauge_auto_shift,ln_mode,final_score,max_combo,final_gauge,clear_type,"
       "completed_charts,total_charts,created_at,ruleset_version,eligibility,"
       "provenance_json) VALUES(21,7,'course-key','Course','Group','{}',0,0,0,"
       "1,3333,333,73.0,300,2,2,'2026-07-06',0,2,'" +
           std::string(provenance) + "')");
  exec(database.get(),
       "INSERT INTO ir_outbox(provider_id,attempt_id,chart_md5,chart_sha256,"
       "payload_json,ruleset_id,ruleset_revision,validation_fingerprint,state,"
       "local_result_ready,next_attempt_at_ms,created_at_ms,updated_at_ms) "
       "VALUES('provider','legacy-inactive',NULL,"
       "'bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb',"
       "'{\"inactive\":true}','lr2',1,'validation-inactive',0,0,123,1000,"
       "1000),('provider','legacy-ready',NULL,"
       "'dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd',"
       "'{\"ready\":true}','lr2',1,'validation-ready',1,1,456,2000,2000)");
  exec(database.get(),
       "INSERT INTO ir_submission_receipts(id,provider_id,server_origin,"
       "replay_id,modern_chart_result_id,attempt_id,chart_md5,chart_sha256,"
       "remote_user_id,remote_chart_id,remote_score_id,confirmation_source,"
       "observed_in_snapshot,confirmed_at_ms) VALUES(77,'provider',"
       "'https://example.invalid',11,NULL,'legacy-inactive',NULL,"
       "'bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb',"
       "42,'chart-42','score-77',2,1,7777)");
  exec(database.get(), "PRAGMA user_version=13");
  exec(database.get(), "PRAGMA foreign_keys=ON");
}

void createVersion10ReceiptFixture(const std::filesystem::path &path) {
  createVersion13Fixture(path);
  auto database = openDatabase(path);
  exec(database.get(), "PRAGMA foreign_keys=OFF");
  exec(database.get(), "DROP TABLE ir_submission_receipts");
  exec(database.get(),
       "CREATE TABLE ir_submission_receipts("
       "id INTEGER PRIMARY KEY AUTOINCREMENT,provider_id TEXT NOT NULL,"
       "server_origin TEXT NOT NULL,replay_id INTEGER NOT NULL,"
       "attempt_id TEXT NOT NULL,chart_md5 TEXT,chart_sha256 TEXT NOT NULL,"
       "remote_user_id INTEGER,remote_chart_id TEXT,remote_score_id TEXT,"
       "confirmation_source INTEGER NOT NULL,observed_in_snapshot INTEGER "
       "NOT NULL DEFAULT 0,confirmed_at_ms INTEGER NOT NULL,"
       "UNIQUE(provider_id,server_origin,replay_id),"
       "CHECK(observed_in_snapshot IN(0,1)),FOREIGN KEY(replay_id) "
       "REFERENCES replays(id) ON DELETE CASCADE)");
  exec(database.get(),
       "CREATE INDEX idx_ir_submission_receipts_attempt ON "
       "ir_submission_receipts(provider_id,server_origin,attempt_id)");
  exec(database.get(),
       "CREATE INDEX idx_ir_submission_receipts_remote_score ON "
       "ir_submission_receipts(provider_id,server_origin,remote_score_id)");
  exec(database.get(),
       "INSERT INTO ir_submission_receipts(id,provider_id,server_origin,"
       "replay_id,attempt_id,chart_md5,chart_sha256,remote_user_id,"
       "remote_chart_id,remote_score_id,confirmation_source,"
       "observed_in_snapshot,confirmed_at_ms) VALUES(77,'provider',"
       "'https://example.invalid',11,'legacy-inactive',NULL,"
       "'bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb',"
       "42,'chart-42','score-77',0,1,7777)");
  exec(database.get(), "PRAGMA user_version=10");
  exec(database.get(), "PRAGMA foreign_keys=ON");
}

struct DetailReadGuard {
  int readAttempts = 0;
  int rawHeaderIndexBuilds = 0;
};

int denyDetailReads(void *raw, int action, const char *first, const char *second,
                    const char *, const char *) {
  if (action == SQLITE_CREATE_INDEX && second != nullptr &&
      (std::string_view(second) == "replays" ||
       std::string_view(second) == "course_replays")) {
    ++static_cast<DetailReadGuard *>(raw)->rawHeaderIndexBuilds;
  }
  if (action != SQLITE_READ || first == nullptr) {
    return SQLITE_OK;
  }
  constexpr std::array detailTables{
      std::string_view("replay_events"),
      std::string_view("replay_touch_samples"),
      std::string_view("replay_lane_cover_events"),
      std::string_view("course_replay_stages"),
  };
  if (std::ranges::find(detailTables, std::string_view(first)) ==
      detailTables.end()) {
    return SQLITE_OK;
  }
  ++static_cast<DetailReadGuard *>(raw)->readAttempts;
  return SQLITE_DENY;
}

void testHeaderOnlyCutover() {
  TemporaryDirectory temporary;
  const auto path = temporary.path / "replay.db";
  createVersion2Fixture(path);
  auto database = openDatabase(path);
  DetailReadGuard guard;
  assert(sqlite3_set_authorizer(database.get(), denyDetailReads, &guard) ==
         SQLITE_OK);
  assert(replay_repository_test::RunSchemaMigration(database.get()));
  assert(guard.readAttempts == 0);
  assert(guard.rawHeaderIndexBuilds == 0);
  assert(sqlite3_set_authorizer(database.get(), nullptr, nullptr) == SQLITE_OK);
  assert(tableExists(database.get(), "legacy_raw_replays"));
  assert(queryInt(database.get(), "SELECT score FROM legacy_raw_replay_events "
                                  "WHERE replay_id=11 AND event_index=0") == 999999);
  assert(queryInt(database.get(), "SELECT finger_id FROM legacy_raw_replay_touch_samples "
                                  "WHERE replay_id=11 AND sample_index=0") == 1);
  assert(queryInt(database.get(), "SELECT note_start_position_percent FROM "
                                  "legacy_raw_replay_lane_cover_events WHERE replay_id=11") == 25);
  assert(queryInt(database.get(), "SELECT rest_micros_after_stage FROM "
                                  "legacy_raw_course_replay_stages WHERE "
                                  "course_replay_id=21 AND replay_id=11") == 123456);
  assert(queryText(database.get(), "SELECT final_score FROM legacy_raw_replays "
                                   "WHERE id=12") == "malformed");
  assert(!tableExists(database.get(), "legacy_raw_pending_chart_score_writes"));
  assert(queryInt(database.get(), "SELECT COUNT(*) FROM pragma_foreign_key_check") == 0);
  assert(queryInt(database.get(), "PRAGMA user_version") == ReplayRepository::kCurrentSchemaVersion);

  assert(queryInt(database.get(),
                  "SELECT COUNT(*) FROM legacy_chart_result_summaries") == 2);
  assert(queryInt(database.get(),
                  "SELECT final_score FROM legacy_chart_result_summaries "
                  "WHERE legacy_replay_id=11") == 1234);
  assert(queryInt(database.get(),
                  "SELECT max_combo FROM legacy_chart_result_summaries "
                  "WHERE legacy_replay_id=11") == 456);
  assert(queryText(database.get(),
                   "SELECT typeof(final_score) FROM "
                   "legacy_chart_result_summaries WHERE legacy_replay_id=12") ==
         "null");
  assert(queryInt(database.get(),
                  "SELECT partial FROM legacy_chart_result_summaries "
                  "WHERE legacy_replay_id=12") == 1);
  assert(queryInt(database.get(), "SELECT completed_charts FROM "
                                  "legacy_course_result_summaries WHERE "
                                  "legacy_course_replay_id=21") == 1);
  assert(queryInt(database.get(),
                  "SELECT partial FROM legacy_course_result_summaries "
                  "WHERE legacy_course_replay_id=21") == 1);

  constexpr std::array rawTables{
      std::string_view("replays"),
      std::string_view("replay_events"),
      std::string_view("replay_touch_samples"),
      std::string_view("replay_lane_cover_events"),
      std::string_view("course_replays"),
      std::string_view("course_replay_stages"),
      std::string_view("pending_chart_score_writes"),
  };
  for (const auto table : rawTables) {
    assert(!tableExists(database.get(), table));
  }
}

void testArchivedRowsSurviveWalOnlyUpdateAndSecondOpen() {
  for (const int version : {2, 13}) {
    TemporaryDirectory temporary;
    const auto path = temporary.path / "replay.db";
    const auto expected = temporary.path / "before.db";
    if (version == 2) createVersion2Fixture(path);
    else createVersion13Fixture(path);
    {
      auto source = openDatabase(path);
      assert(queryText(source.get(), "PRAGMA journal_mode=WAL") == "wal");
      exec(source.get(), "PRAGMA wal_autocheckpoint=0");
      assert(sqlite3_db_config(source.get(), SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE,
                               1, nullptr) == SQLITE_OK);
      exec(source.get(), "UPDATE replays SET chart_title='Final WAL title' WHERE id=11");
      assert(sqlite3_changes(source.get()) == 1);
      auto saved = openDatabase(expected);
      auto *backup = sqlite3_backup_init(saved.get(), "main", source.get(), "main");
      assert(backup != nullptr);
      assert(sqlite3_backup_step(backup, -1) == SQLITE_DONE);
      assert(sqlite3_backup_finish(backup) == SQLITE_OK);
    }
    assert(std::filesystem::file_size(path.string() + "-wal") > 0);
    for (int pass = 0; pass < 2; ++pass) {
      ReplayRepository repository(path);
      assert(repository.EnsureSchema());
      repository.Shutdown();

      auto database = openDatabase(path);
      auto *db = database.get();
      {
        SqliteStatementHandle attach;
        assert(prepareSqliteStatement(db, "ATTACH DATABASE ? AS before", attach) == SQLITE_OK);
        assert(sqlite3_bind_text(attach.get(), 1, expected.string().c_str(), -1,
                                 SQLITE_TRANSIENT) == SQLITE_OK);
        assert(sqlite3_step(attach.get()) == SQLITE_DONE);
      }
      assert(queryText(db, "PRAGMA main.integrity_check") == "ok");
      assert(queryInt(db, "SELECT COUNT(*) FROM pragma_foreign_key_check") == 0);
      assert(queryText(db, "SELECT chart_title FROM legacy_chart_result_summaries "
                           "WHERE legacy_replay_id=11") == "Final WAL title");
      // Include the primary key. Preserve noncanonical values and NULLs even
      // when the active summary has to mark the result as partial.
      for (const std::string table : {"replays", "replay_events", "replay_touch_samples",
                                      "replay_lane_cover_events", "course_replays",
                                      "course_replay_stages"}) {
        const auto columns = queryText(db, "SELECT group_concat(printf('\"%w\"',name)) "
                                           "FROM pragma_table_info('" + table + "','before')");
        assert(!columns.empty());
        const auto original = "SELECT " + columns + " FROM before." + table;
        const auto archived = "SELECT " + columns + " FROM main.legacy_raw_" + table;
        for (const auto &delta : {original + " EXCEPT " + archived,
                                  archived + " EXCEPT " + original}) {
          assert(queryInt(db, "SELECT COUNT(*) FROM (" + delta + ")") == 0);
        }
      }
    }
  }
}

void testArchiveNameCollisionPreservesBothSources() {
  TemporaryDirectory temporary;
  const auto path = temporary.path / "collision.db";
  createVersion2Fixture(path);
  auto database = openDatabase(path);
  exec(database.get(), "CREATE TABLE legacy_raw_replays(id INTEGER);"
                       "INSERT INTO legacy_raw_replays VALUES(77)");
  assert(!replay_repository_test::RunSchemaMigration(database.get()));
  assert(queryInt(database.get(), "PRAGMA user_version") == 2);
  assert(queryInt(database.get(), "SELECT id FROM legacy_raw_replays") == 77);
  assert(queryInt(database.get(), "SELECT COUNT(*) FROM replays") == 2);
  assert(queryInt(database.get(), "SELECT score FROM replay_events") == 999999);
  assert(!tableExists(database.get(), "legacy_raw_replay_events"));
  assert(!tableExists(database.get(), "legacy_chart_result_summaries"));
}

void testSchema10LegacySummaryBoundaryIsHeaderOnly() {
  TemporaryDirectory temporary;
  const auto path = temporary.path / "replay.db";
  createVersion10ReceiptFixture(path);
  auto database = openDatabase(path);
  DetailReadGuard guard;
  assert(sqlite3_set_authorizer(database.get(), denyDetailReads, &guard) ==
         SQLITE_OK);
  assert(replay_repository_test::RunSchemaMigration(database.get()));
  assert(guard.readAttempts == 0);
  assert(queryInt(database.get(), "PRAGMA user_version") == ReplayRepository::kCurrentSchemaVersion);
  assert(queryInt(database.get(),
                  "SELECT final_score FROM legacy_chart_result_summaries "
                  "WHERE legacy_replay_id=11") == 1111);
  assert(queryInt(database.get(),
                  "SELECT final_score FROM legacy_course_result_summaries "
                  "WHERE legacy_course_replay_id=21") == 3333);
  for (const std::string_view table :
       {"replay_events", "replay_touch_samples", "replay_lane_cover_events",
        "course_replay_stages"}) {
    assert(!tableExists(database.get(), table));
  }
}

void testVersion10MigrationPreservesLegacyReceiptOwnership() {
  TemporaryDirectory temporary;
  const auto path = temporary.path / "replay.db";
  createVersion10ReceiptFixture(path);
  auto database = openDatabase(path);
  assert(replay_repository_test::RunSchemaMigration(database.get()));
  assert(queryInt(database.get(), "PRAGMA user_version") == ReplayRepository::kCurrentSchemaVersion);
  assert(queryInt(database.get(),
                  "SELECT replay_id FROM ir_submission_receipts WHERE id=77") ==
         11);
  assert(queryInt(database.get(),
                  "SELECT modern_chart_result_id IS NULL FROM "
                  "ir_submission_receipts WHERE id=77") == 1);
  assert(queryText(database.get(),
                   "SELECT \"table\" FROM pragma_foreign_key_list("
                   "'ir_submission_receipts') WHERE \"from\"='replay_id'") ==
         "legacy_chart_result_summaries");
}

void testFreshReplayInitializationSkipsHistoricalRewrites() {
  TemporaryDirectory temporary;
  auto database = openDatabase(temporary.path / "fresh.db");
  sqlite3_commit_hook(database.get(), [](void *) { return 1; }, nullptr);
  assert(!replay_repository_test::RunSchemaMigration(database.get()));
  sqlite3_commit_hook(database.get(), nullptr, nullptr);
  assert(queryInt(database.get(), "PRAGMA user_version") == 0);
  assert(queryInt(database.get(), "SELECT COUNT(*) FROM sqlite_master") == 0);
  SqliteInitializationTrace trace(database.get());
  assert(replay_repository_test::RunSchemaMigration(database.get()));
  assert(queryInt(database.get(), "PRAGMA user_version") == ReplayRepository::kCurrentSchemaVersion);
  assert(!trace.contains("CREATE TABLE IF NOT EXISTS replays ("));
  assert(!trace.contains("ALTER TABLE"));
  assert(!trace.contains("DROP TABLE"));
  assert(queryText(database.get(), "PRAGMA integrity_check") == "ok");
}

void testFreshSchemaHasNoRawReplayTables() {
  TemporaryDirectory temporary;
  const auto path = temporary.path / "replay.db";
  ReplayRepository repository(path);
  assert(repository.EnsureSchema());
  repository.Shutdown();
  auto database = openDatabase(path);
  assert(queryInt(database.get(), "PRAGMA user_version") == ReplayRepository::kCurrentSchemaVersion);
  assert(tableExists(database.get(), "legacy_chart_result_summaries"));
  assert(tableExists(database.get(), "legacy_course_result_summaries"));
  assert(!tableExists(database.get(), "replays"));
  assert(!tableExists(database.get(), "replay_events"));
  assert(!tableExists(database.get(), "course_replays"));
}

void testDurableReceiptsAndOutboxWorkSurvive() {
  TemporaryDirectory temporary;
  const auto path = temporary.path / "replay.db";
  createVersion13Fixture(path);
  auto database = openDatabase(path);
  assert(replay_repository_test::RunSchemaMigration(database.get()));

  assert(queryInt(database.get(), "PRAGMA user_version") == ReplayRepository::kCurrentSchemaVersion);
  assert(queryInt(database.get(),
                  "SELECT COUNT(*) FROM legacy_chart_result_summaries") == 2);
  assert(queryInt(database.get(),
                  "SELECT COUNT(*) FROM legacy_course_result_summaries") == 1);
  assert(tableExists(database.get(), "legacy_raw_pending_chart_score_writes"));
  assert(queryInt(database.get(), "SELECT id FROM ir_submission_receipts") ==
         77);
  assert(queryInt(database.get(),
                  "SELECT replay_id FROM ir_submission_receipts") == 11);
  assert(queryText(database.get(),
                   "SELECT remote_score_id FROM ir_submission_receipts") ==
         "score-77");
  assert(queryText(database.get(),
                   "SELECT \"table\" FROM pragma_foreign_key_list("
                   "'ir_submission_receipts') WHERE \"from\"='replay_id'") ==
         "legacy_chart_result_summaries");

  assert(queryInt(database.get(),
                  "SELECT local_result_ready FROM ir_outbox WHERE "
                  "attempt_id='legacy-ready'") == 1);
  assert(queryInt(database.get(), "SELECT state FROM ir_outbox WHERE "
                                  "attempt_id='legacy-ready'") == 1);
  assert(queryText(database.get(),
                   "SELECT payload_json FROM ir_outbox WHERE "
                   "attempt_id='legacy-ready'") == "{\"ready\":true}");
  assert(queryInt(database.get(),
                  "SELECT local_result_ready FROM ir_outbox WHERE "
                  "attempt_id='legacy-inactive'") == 0);
  assert(queryInt(database.get(), "SELECT state FROM ir_outbox WHERE "
                                  "attempt_id='legacy-inactive'") == 3);
  assert(queryText(database.get(),
                   "SELECT last_error_code FROM ir_outbox WHERE "
                   "attempt_id='legacy-inactive'") == "legacy_result_cutover");
}

void testMalformedProvenanceDoesNotBlockHeaderMigration() {
  TemporaryDirectory temporary;
  const auto path = temporary.path / "replay.db";
  createVersion13Fixture(path);
  auto database = openDatabase(path);
  constexpr std::string_view malformedProvenance =
      "{\"schemaVersion\":1,\"ruleset\":{\"version\":0},"
      "\"stages\":[{}],\"eligibility\":\"legacy-unverified\"}";
  exec(database.get(),
       "UPDATE replays SET provenance_json='" +
           std::string(malformedProvenance) +
           "' WHERE id=12; UPDATE course_replays SET provenance_json='" +
           std::string(malformedProvenance) + "' WHERE id=21");

  assert(replay_repository_test::RunSchemaMigration(database.get()));
  assert(queryInt(database.get(), "PRAGMA user_version") == ReplayRepository::kCurrentSchemaVersion);
  assert(queryText(database.get(),
                   "SELECT chart_title FROM legacy_chart_result_summaries "
                   "WHERE legacy_replay_id=12") == "Ready");
  assert(queryText(database.get(),
                   "SELECT typeof(provenance_json) FROM "
                   "legacy_chart_result_summaries WHERE legacy_replay_id=12") ==
         "null");
  assert(queryInt(database.get(),
                  "SELECT partial FROM legacy_chart_result_summaries WHERE "
                  "legacy_replay_id=12") == 1);
  assert(queryText(database.get(),
                   "SELECT course_name FROM legacy_course_result_summaries "
                   "WHERE legacy_course_replay_id=21") == "Course");
  assert(queryText(database.get(),
                   "SELECT typeof(provenance_json) FROM "
                   "legacy_course_result_summaries WHERE "
                   "legacy_course_replay_id=21") == "null");
  assert(queryInt(database.get(),
                  "SELECT partial FROM legacy_course_result_summaries WHERE "
                  "legacy_course_replay_id=21") == 1);
}

void testOlderCanonicalProvenanceMigratesSemantically() {
  TemporaryDirectory temporary;
  const auto path = temporary.path / "replay.db";
  createVersion13Fixture(path);
  auto database = openDatabase(path);

  const std::string currentCanonical =
      serializeScoreProvenance(ScoreProvenance::Legacy());
  auto older = nlohmann::ordered_json::parse(currentCanonical);
  older["schemaVersion"] = 4;
  older.erase("doublePlayFlip");
  const std::string olderCanonical = older.dump();
  exec(database.get(),
       "UPDATE replays SET provenance_json='" + olderCanonical +
           "' WHERE id=12; UPDATE course_replays SET provenance_json='" +
           olderCanonical + "' WHERE id=21");

  assert(replay_repository_test::RunSchemaMigration(database.get()));
  assert(queryText(database.get(),
                   "SELECT provenance_json FROM "
                   "legacy_chart_result_summaries WHERE legacy_replay_id=12") ==
         currentCanonical);
  assert(queryText(database.get(),
                   "SELECT provenance_json FROM "
                   "legacy_course_result_summaries WHERE "
                   "legacy_course_replay_id=21") == currentCanonical);
  assert(queryInt(database.get(),
                  "SELECT ruleset_version FROM "
                  "legacy_chart_result_summaries WHERE legacy_replay_id=12") ==
         0);
  assert(queryInt(database.get(),
                  "SELECT eligibility FROM "
                  "legacy_course_result_summaries WHERE "
                  "legacy_course_replay_id=21") ==
         static_cast<int>(ScoreEligibility::LegacyUnverified));
  assert(queryInt(database.get(),
                  "SELECT partial FROM legacy_chart_result_summaries WHERE "
                  "legacy_replay_id=12") == 0);
  assert(queryInt(database.get(),
                  "SELECT partial FROM legacy_course_result_summaries WHERE "
                  "legacy_course_replay_id=21") == 0);
}

void testCurrentSchemaRejectsSummaryShapeDrift() {
  TemporaryDirectory temporary;
  const auto path = temporary.path / "replay.db";
  {
    ReplayRepository repository(path);
    assert(repository.EnsureSchema());
    repository.Shutdown();
  }
  {
    auto database = openDatabase(path);
    exec(database.get(),
         "ALTER TABLE legacy_chart_result_summaries ADD COLUMN invented "
         "INTEGER");
  }
  ReplayRepository repository(path);
  assert(!repository.EnsureSchema());
}

int denyPendingCourseScoreTable(void *, int action, const char *first,
                                const char *, const char *, const char *) {
  if (action == SQLITE_CREATE_TABLE && first != nullptr &&
      std::string_view(first) == "modern_pending_course_score_writes") {
    return SQLITE_DENY;
  }
  return SQLITE_OK;
}

struct DatabaseFileState {
  bool exists = false;
  std::string bytes;

  bool operator==(const DatabaseFileState &) const = default;
};

using DatabaseFamilySnapshot = std::array<DatabaseFileState, 4>;

DatabaseFamilySnapshot
snapshotDatabaseFamily(const std::filesystem::path &databasePath) {
  constexpr std::array suffixes{
      std::string_view(""), std::string_view("-journal"),
      std::string_view("-wal"), std::string_view("-shm")};
  DatabaseFamilySnapshot snapshot;
  for (std::size_t index = 0; index < suffixes.size(); ++index) {
    const auto member = std::filesystem::path(databasePath.string() +
                                              std::string(suffixes[index]));
    std::error_code error;
    snapshot[index].exists = std::filesystem::exists(member, error);
    assert(!error);
    if (snapshot[index].exists) {
      snapshot[index].bytes = readFile(member);
    }
  }
  return snapshot;
}

void downgradeReplayOwnershipSchemaToVersion15(
    const std::filesystem::path &path) {
  auto database = openDatabase(path);
  exec(database.get(), "PRAGMA foreign_keys=OFF");
  exec(database.get(), "BEGIN IMMEDIATE");
  exec(database.get(), "DROP INDEX idx_modern_replay_files_chart_result");
  exec(database.get(), "DROP INDEX idx_modern_replay_files_course_result");
  exec(database.get(),
       "DROP INDEX idx_modern_replay_reservations_stem_index");
  exec(database.get(),
       "ALTER TABLE modern_replay_files RENAME TO modern_replay_files_v16");
  exec(database.get(),
       "ALTER TABLE modern_replay_file_reservations RENAME TO "
       "modern_replay_file_reservations_v16");
  exec(database.get(),
       "CREATE TABLE modern_replay_files("
       "id INTEGER PRIMARY KEY AUTOINCREMENT,"
       "modern_chart_result_id INTEGER UNIQUE,"
       "modern_course_result_id INTEGER UNIQUE,stem TEXT NOT NULL,"
       "history_index INTEGER NOT NULL,relative_path TEXT NOT NULL UNIQUE,"
       "content_sha256 TEXT NOT NULL,compressed_size INTEGER NOT NULL,"
       "codec_version INTEGER NOT NULL,user_deleted INTEGER NOT NULL DEFAULT "
       "0,CHECK(history_index>=0),CHECK(user_deleted IN (0,1)),"
       "CHECK((modern_chart_result_id IS NOT NULL) != "
       "(modern_course_result_id IS NOT NULL)),"
       "CHECK(length(content_sha256)=64 AND "
       "content_sha256=lower(content_sha256) AND "
       "content_sha256 NOT GLOB '*[^0-9a-f]*'),CHECK(compressed_size>0),"
       "CHECK(codec_version=3),UNIQUE(stem,history_index),"
       "FOREIGN KEY(modern_chart_result_id) REFERENCES "
       "modern_chart_results(id) ON DELETE CASCADE,"
       "FOREIGN KEY(modern_course_result_id) REFERENCES "
       "modern_course_results(id) ON DELETE CASCADE)");
  exec(database.get(),
       "INSERT INTO modern_replay_files SELECT * FROM "
       "modern_replay_files_v16");
  exec(database.get(),
       "CREATE TABLE modern_replay_file_reservations("
       "attempt_id TEXT PRIMARY KEY NOT NULL,stem TEXT NOT NULL,"
       "history_index INTEGER NOT NULL,relative_path TEXT NOT NULL UNIQUE,"
       "created_at_unix_ms INTEGER NOT NULL,CHECK(history_index>=0),"
       "CHECK(created_at_unix_ms>0),UNIQUE(stem,history_index))");
  exec(database.get(),
       "INSERT INTO modern_replay_file_reservations("
       "attempt_id,stem,history_index,relative_path,created_at_unix_ms) "
       "SELECT attempt_id,stem,history_index,relative_path,"
       "created_at_unix_ms FROM modern_replay_file_reservations_v16");
  exec(database.get(), "DROP TABLE modern_replay_files_v16");
  exec(database.get(),
       "DROP TABLE modern_replay_file_reservations_v16");
  exec(database.get(),
       "CREATE INDEX idx_modern_replay_files_chart_result ON "
       "modern_replay_files(modern_chart_result_id)");
  exec(database.get(),
       "CREATE INDEX idx_modern_replay_files_course_result ON "
       "modern_replay_files(modern_course_result_id)");
  exec(database.get(),
       "CREATE INDEX idx_modern_replay_reservations_stem_index ON "
       "modern_replay_file_reservations(stem,history_index)");
  const std::string stem(64, 'a');
  exec(database.get(),
       "INSERT INTO modern_replay_file_reservations("
       "attempt_id,stem,history_index,relative_path,created_at_unix_ms) "
       "VALUES('123e4567-e89b-42d3-a456-426614174000','" +
           stem + "',0,'replay/" + stem + ".brd',1700000000000)");
  restoreClosedKeyModeChecks(database.get());
  exec(database.get(), "PRAGMA user_version=15");
  exec(database.get(), "COMMIT");
  exec(database.get(), "PRAGMA foreign_keys=ON");
}

void testVersion15OwnershipMigrationPreservesPathOnlyReservations() {
  TemporaryDirectory temporary;
  const auto path = temporary.path / "replay.db";
  {
    ReplayRepository repository(path);
    assert(repository.EnsureSchema());
    repository.Shutdown();
  }
  downgradeReplayOwnershipSchemaToVersion15(path);

  ReplayRepository repository(path);
  assert(repository.EnsureSchema());
  const auto reservations = repository.ListModernReplayPathReservations();
  assert(reservations.status == ModernReplayFileInventoryStatus::Loaded &&
         reservations.reservations.size() == 1 &&
         !reservations.reservations.front().ownedFile);
  repository.Shutdown();
  auto database = openDatabase(path);
  assert(queryInt(database.get(), "PRAGMA user_version") == ReplayRepository::kCurrentSchemaVersion);
  assert(queryText(database.get(), "PRAGMA integrity_check") == "ok");
}

void insertModernChartResult(sqlite3 *database, std::string_view attemptId,
                             int keyMode, char hashDigit) {
  const std::string hash32(32, hashDigit);
  const std::string hash64(64, hashDigit);
  exec(database,
       "INSERT INTO modern_chart_results("
       "attempt_id,chart_path,chart_md5,chart_sha256,chart_title,"
       "chart_artist,long_note_mode,score,max_score,max_combo,combo_break,"
       "p_great,great,good,bad,poor,k_poor,fast,slow,final_gauge,clear_type,"
       "key_mode,adopted_gauge_type,gauge_history_json,"
       "judgement_timing_json,provenance_json,result_fingerprint,"
       "played_at_unix_ms) VALUES('" +
           std::string(attemptId) + "','/chart.bms','" + hash32 + "','" +
           hash64 + "','Chart','Artist',1,1,2,1,0,1,0,0,0,0,0,0,0,50,1," +
           std::to_string(keyMode) + ",1,'[]',NULL,'{}','" + hash64 +
           "',1700000000000)");
}

void testVersion17KeyModeMigrationPreservesRowsAndOpensPositiveCounts() {
  TemporaryDirectory temporary;
  const auto path = temporary.path / "open-key-modes.db";
  {
    ReplayRepository repository(path);
    assert(repository.EnsureSchema());
    repository.Shutdown();
  }

  auto database = openDatabase(path);
  restoreClosedKeyModeChecks(database.get());
  exec(database.get(), "PRAGMA user_version=17");
  insertModernChartResult(database.get(), "existing-chart", 7, 'a');
  const std::string courseKey = "course:v1:" + std::string(64, 'b');
  exec(database.get(),
       "INSERT INTO modern_course_results("
       "attempt_id,course_key,legacy_course_id,course_name,course_group_name,"
       "constraint_json,completed_charts,total_charts,requested_play_option,"
       "assist_option,initial_gauge_type,gauge_profile,gauge_auto_shift,"
       "gauge_auto_shift_lower_bound,long_note_mode,final_score,max_score,"
       "max_combo,final_gauge,clear_type,provenance_json,result_fingerprint,"
       "played_at_unix_ms) VALUES('existing-course','" +
           courseKey +
           "',0,'Course','Group','[]',1,1,'NORMAL','',1,0,0,0,1,1,2,1,"
           "50,1,'{}','" +
           std::string(64, 'c') + "',1700000000000)");
  exec(database.get(),
       "INSERT INTO modern_course_stages("
       "modern_course_result_id,stage_index,chart_path,chart_md5,"
       "chart_sha256,chart_title,chart_artist,long_note_mode,score,max_score,"
       "max_combo,combo_break,p_great,great,good,bad,poor,k_poor,fast,slow,"
       "final_gauge,clear_type,key_mode,adopted_gauge_type,gauge_history_json,"
       "judgement_timing_json,provenance_json) VALUES(1,0,'/course.bms','" +
           std::string(32, 'd') + "','" + std::string(64, 'd') +
           "','Stage','Artist',1,1,2,1,0,1,0,0,0,0,0,0,0,50,1,7,1,'[]',"
           "NULL,'{}')");

  assert(replay_repository_test::RunSchemaMigration(database.get()));
  assert(queryInt(database.get(), "PRAGMA user_version") == ReplayRepository::kCurrentSchemaVersion);
  assert(queryInt(database.get(),
                  "SELECT COUNT(*) FROM modern_chart_results WHERE "
                  "attempt_id='existing-chart'") == 1);
  assert(queryInt(database.get(),
                  "SELECT COUNT(*) FROM modern_course_stages WHERE "
                  "modern_course_result_id=1") == 1);

  assert(queryInt(database.get(),
                  "SELECT COUNT(*) FROM modern_course_stages WHERE "
                  "modern_course_result_id=1 AND bad_points IS NULL") == 1);
  insertModernChartResult(database.get(), "four-key-chart", 4, 'e');
  exec(database.get(), "UPDATE modern_course_stages SET key_mode=6 WHERE "
                       "modern_course_result_id=1 AND stage_index=0");
  assert(queryInt(database.get(),
                  "SELECT key_mode FROM modern_chart_results WHERE "
                  "attempt_id='four-key-chart'") == 4);
  assert(queryInt(database.get(),
                  "SELECT key_mode FROM modern_course_stages WHERE "
                  "modern_course_result_id=1") == 6);
  assert(queryText(database.get(), "PRAGMA integrity_check") == "ok");
  assert(queryInt(database.get(),
                  "SELECT COUNT(*) FROM pragma_foreign_key_check") == 0);
}

void testVersion17OpenKeyModeRetryImageAdvancesMarker() {
  TemporaryDirectory temporary;
  const auto path = temporary.path / "open-key-mode-retry.db";
  {
    ReplayRepository repository(path);
    assert(repository.EnsureSchema());
    repository.Shutdown();
  }

  auto database = openDatabase(path);
  insertModernChartResult(database.get(), "installed-four-key-chart", 4,
                          'f');
  exec(database.get(), "PRAGMA user_version=17");

  assert(replay_repository_test::RunSchemaMigration(database.get()));
  assert(queryInt(database.get(), "PRAGMA user_version") == ReplayRepository::kCurrentSchemaVersion);
  assert(queryInt(database.get(),
                  "SELECT COUNT(*) FROM modern_chart_results WHERE "
                  "attempt_id='installed-four-key-chart' AND key_mode=4") ==
         1);
  assert(queryText(database.get(), "PRAGMA integrity_check") == "ok");
}

struct SessionMarkerWriteProbe {
  std::filesystem::path path;
  bool attempted = false;
  bool committed = false;
};

void tryWriteMarkerAfterSessionSchemaValidation(void *context) {
  auto &probe = *static_cast<SessionMarkerWriteProbe *>(context);
  probe.attempted = true;
  sqlite3 *raw = nullptr;
  assert(sqlite3_open(probe.path.string().c_str(), &raw) == SQLITE_OK);
  SqliteConnectionHandle concurrent(raw);
  sqlite3_busy_timeout(concurrent.get(), 0);
  probe.committed =
      sqlite3_exec(concurrent.get(), "PRAGMA user_version=17", nullptr,
                   nullptr, nullptr) == SQLITE_OK;
}

void testSessionSchemaValidationDoesNotCacheConcurrentMarker() {
  TemporaryDirectory temporary;
  const auto path = temporary.path / "session-schema-marker-race.db";
  ReplayRepository repository(path);
  assert(repository.EnsureSchema());
  {
    auto database = openDatabase(path);
    exec(database.get(), "PRAGMA user_version=17");
  }

  SessionMarkerWriteProbe probe{.path = path};
  replay_repository_test::SetSessionSchemaValidatedHook(
      &probe, tryWriteMarkerAfterSessionSchemaValidation);
  assert(repository.EnsureSchema());
  replay_repository_test::SetSessionSchemaValidatedHook(nullptr, nullptr);

  assert(probe.attempted);
  assert(!probe.committed);
  auto database = openDatabase(path);
  assert(queryInt(database.get(), "PRAGMA user_version") == ReplayRepository::kCurrentSchemaVersion);
}

enum class KeyModeMigrationPhase : std::uint8_t {
  None,
  ChartSchema,
  CourseStageSchema,
  SchemaVersion,
  Integrity,
};

constexpr std::size_t keyModeMigrationPhaseIndex(KeyModeMigrationPhase phase) {
  assert(phase != KeyModeMigrationPhase::None);
  return static_cast<std::size_t>(phase) - 1;
}

struct KeyModeMigrationProbe {
  int callbacks = 0;
  int interruptAt = 0;
  bool fired = false;
  KeyModeMigrationPhase current = KeyModeMigrationPhase::None;
  KeyModeMigrationPhase interrupted = KeyModeMigrationPhase::None;
  std::array<int, 4> firstCallback{};
};

int traceKeyModeMigrationSql(unsigned mask, void *raw, void *statement,
                             void *) {
  if (mask != SQLITE_TRACE_STMT || statement == nullptr) {
    return 0;
  }
  auto &probe = *static_cast<KeyModeMigrationProbe *>(raw);
  char *expanded = sqlite3_expanded_sql(static_cast<sqlite3_stmt *>(statement));
  const std::string sql = expanded != nullptr ? expanded : "";
  sqlite3_free(expanded);
  probe.current = KeyModeMigrationPhase::None;
  if (sql.starts_with("UPDATE sqlite_schema") &&
      sql.find("'modern_chart_results'") != std::string::npos) {
    probe.current = KeyModeMigrationPhase::ChartSchema;
  } else if (sql.starts_with("UPDATE sqlite_schema") &&
             sql.find("'modern_course_stages'") != std::string::npos) {
    probe.current = KeyModeMigrationPhase::CourseStageSchema;
  } else if (sql.starts_with("PRAGMA schema_version=")) {
    probe.current = KeyModeMigrationPhase::SchemaVersion;
  } else if (sql.starts_with("PRAGMA integrity_check")) {
    probe.current = KeyModeMigrationPhase::Integrity;
  }
  return 0;
}

int probeKeyModeMigrationProgress(void *raw) {
  auto &probe = *static_cast<KeyModeMigrationProbe *>(raw);
  ++probe.callbacks;
  if (probe.current != KeyModeMigrationPhase::None) {
    int &first = probe.firstCallback[keyModeMigrationPhaseIndex(probe.current)];
    if (first == 0) {
      first = probe.callbacks;
    }
  }
  if (!probe.fired && probe.interruptAt > 0 &&
      probe.callbacks >= probe.interruptAt) {
    probe.fired = true;
    probe.interrupted = probe.current;
    return 1;
  }
  return 0;
}

void installKeyModeMigrationProbe(sqlite3 *database,
                                  KeyModeMigrationProbe &probe) {
  assert(sqlite3_trace_v2(database, SQLITE_TRACE_STMT, traceKeyModeMigrationSql,
                          &probe) == SQLITE_OK);
  sqlite3_progress_handler(database, 1, probeKeyModeMigrationProgress, &probe);
}

void removeMigrationProbe(sqlite3 *database);

int denyKeyModeUserVersionWrite(void *raw, int action, const char *argument1,
                                const char *argument2, const char *,
                                const char *) {
  if (action == SQLITE_PRAGMA && argument1 != nullptr &&
      std::string_view(argument1) == "user_version" && argument2 != nullptr) {
    *static_cast<bool *>(raw) = true;
    return SQLITE_DENY;
  }
  return SQLITE_OK;
}

void testVersion17KeyModeMigrationRollbackFaultMatrix() {
  TemporaryDirectory temporary;
  const auto pristinePath = temporary.path / "key-mode-pristine.db";
  {
    ReplayRepository repository(pristinePath);
    assert(repository.EnsureSchema());
    repository.Shutdown();
  }
  {
    auto database = openDatabase(pristinePath);
    restoreClosedKeyModeChecks(database.get());
    exec(database.get(), "PRAGMA user_version=17");
    insertModernChartResult(database.get(), "existing-chart", 7, 'a');
  }
  const DatabaseFamilySnapshot pristine = snapshotDatabaseFamily(pristinePath);

  const auto dryRunPath = temporary.path / "key-mode-dry-run.db";
  assert(std::filesystem::copy_file(pristinePath, dryRunPath));
  KeyModeMigrationProbe dryRun;
  {
    auto database = openDatabase(dryRunPath);
    installKeyModeMigrationProbe(database.get(), dryRun);
    assert(replay_repository_test::RunSchemaMigration(database.get()));
    removeMigrationProbe(database.get());
  }
  for (std::size_t phase = 0; phase < dryRun.firstCallback.size(); ++phase) {
    if (dryRun.firstCallback[phase] == 0) {
      std::cerr << "missing key-mode migration phase " << phase << '\n';
      std::abort();
    }
  }

  std::vector<int> interruptionThresholds(dryRun.firstCallback.begin(),
                                          dryRun.firstCallback.end());
  std::ranges::sort(interruptionThresholds);
  interruptionThresholds.erase(
      std::unique(interruptionThresholds.begin(), interruptionThresholds.end()),
      interruptionThresholds.end());
  std::array<bool, 4> phasesExercised{};
  for (std::size_t trial = 0; trial < interruptionThresholds.size(); ++trial) {
    const auto trialPath =
        temporary.path / ("key-mode-fault-" + std::to_string(trial) + ".db");
    assert(std::filesystem::copy_file(pristinePath, trialPath));
    KeyModeMigrationProbe probe{.interruptAt = interruptionThresholds[trial]};
    {
      auto database = openDatabase(trialPath);
      installKeyModeMigrationProbe(database.get(), probe);
      assert(!replay_repository_test::RunSchemaMigration(database.get()));
      assert(probe.fired);
      removeMigrationProbe(database.get());
      assert(queryInt(database.get(), "PRAGMA writable_schema") == 0);
    }
    assert(probe.interrupted != KeyModeMigrationPhase::None);
    phasesExercised[keyModeMigrationPhaseIndex(probe.interrupted)] = true;
    assert(snapshotDatabaseFamily(trialPath) == pristine);

    auto database = openDatabase(trialPath);
    assert(queryInt(database.get(), "PRAGMA user_version") == 17);
    assert(queryInt(database.get(),
                    "SELECT COUNT(*) FROM modern_chart_results WHERE "
                    "attempt_id='existing-chart'") == 1);
    for (const std::string_view table :
         {std::string_view("modern_chart_results"),
          std::string_view("modern_course_stages")}) {
      const std::string sql = queryText(
          database.get(), "SELECT sql FROM sqlite_schema WHERE name='" +
                              std::string(table) + "'");
      assert(sql.find("CHECK(key_mode IN (5,7,9,10,14,24,48))") !=
             std::string::npos);
    }
  }
  assert(std::ranges::all_of(phasesExercised,
                             [](bool exercised) { return exercised; }));

  const auto versionFaultPath = temporary.path / "key-mode-version-fault.db";
  assert(std::filesystem::copy_file(pristinePath, versionFaultPath));
  bool deniedUserVersionWrite = false;
  {
    auto database = openDatabase(versionFaultPath);
    assert(sqlite3_set_authorizer(database.get(), denyKeyModeUserVersionWrite,
                                  &deniedUserVersionWrite) == SQLITE_OK);
    assert(!replay_repository_test::RunSchemaMigration(database.get()));
    assert(deniedUserVersionWrite);
    assert(sqlite3_set_authorizer(database.get(), nullptr, nullptr) ==
           SQLITE_OK);
    assert(queryInt(database.get(), "PRAGMA writable_schema") == 0);
  }
  assert(snapshotDatabaseFamily(versionFaultPath) == pristine);
  auto database = openDatabase(versionFaultPath);
  assert(queryInt(database.get(), "PRAGMA user_version") == 17);
  assert(queryInt(database.get(),
                  "SELECT COUNT(*) FROM modern_chart_results WHERE "
                  "attempt_id='existing-chart'") == 1);
  assert(queryText(database.get(), "SELECT sql FROM sqlite_schema WHERE "
                                   "name='modern_chart_results'")
             .find("CHECK(key_mode IN (5,7,9,10,14,24,48))") !=
         std::string::npos);
}

void testVersion14CourseScoreOutboxMigrationRollsBackAtomically() {
  TemporaryDirectory temporary;
  const auto path = temporary.path / "replay.db";
  {
    ReplayRepository repository(path);
    assert(repository.EnsureSchema());
    repository.Shutdown();
  }
  {
    auto database = openDatabase(path);
    restoreClosedKeyModeChecks(database.get());
    exec(database.get(), "DROP TABLE modern_pending_course_score_writes");
    exec(database.get(), "PRAGMA user_version=14");
  }
  const auto before = snapshotDatabaseFamily(path);
  {
    auto database = openDatabase(path);
    assert(sqlite3_set_authorizer(database.get(), denyPendingCourseScoreTable,
                                  nullptr) == SQLITE_OK);
    assert(!replay_repository_test::RunSchemaMigration(database.get()));
    assert(sqlite3_set_authorizer(database.get(), nullptr, nullptr) ==
           SQLITE_OK);
  }
  assert(snapshotDatabaseFamily(path) == before);
  {
    auto database = openDatabase(path);
    assert(queryInt(database.get(), "PRAGMA user_version") == 14);
    assert(!tableExists(database.get(),
                        "modern_pending_course_score_writes"));
    assert(replay_repository_test::RunSchemaMigration(database.get()));
    assert(queryInt(database.get(), "PRAGMA user_version") == ReplayRepository::kCurrentSchemaVersion);
    assert(tableExists(database.get(),
                       "modern_pending_course_score_writes"));
  }
}

enum class MigrationPhase : std::uint8_t {
  None,
  Create,
  Copy,
  Receipt,
  Archive,
  Verify,
};

constexpr std::size_t phaseIndex(MigrationPhase phase) {
  assert(phase != MigrationPhase::None);
  return static_cast<std::size_t>(phase) - 1;
}

struct MigrationProbe {
  int callbacks = 0;
  int interruptAt = 0;
  bool fired = false;
  bool sawRawArchive = false;
  MigrationPhase current = MigrationPhase::None;
  MigrationPhase interrupted = MigrationPhase::None;
  std::array<int, 5> firstCallback{};
};

int traceMigrationSql(unsigned mask, void *raw, void *statement, void *) {
  if (mask != SQLITE_TRACE_STMT || statement == nullptr) {
    return 0;
  }
  auto &probe = *static_cast<MigrationProbe *>(raw);
  const char *rawSql = sqlite3_sql(static_cast<sqlite3_stmt *>(statement));
  const std::string_view sql = rawSql != nullptr ? rawSql : "";
  probe.current = MigrationPhase::None;
  if ((sql.starts_with("CREATE TABLE legacy_") ||
       sql.starts_with("CREATE INDEX idx_legacy_"))) {
    probe.current = MigrationPhase::Create;
  } else if (sql.starts_with("INSERT INTO legacy_") ||
             sql.starts_with("SELECT id,chart_path") ||
             sql.starts_with("SELECT id,course_id")) {
    probe.current = MigrationPhase::Copy;
  } else if (sql.find("ir_submission_receipts") != std::string_view::npos) {
    probe.current = MigrationPhase::Receipt;
  } else if (sql.starts_with("ALTER TABLE ") &&
             sql.find(" RENAME TO legacy_raw_") != std::string_view::npos) {
    probe.current = MigrationPhase::Archive;
    probe.sawRawArchive = true;
  } else if (probe.sawRawArchive) {
    probe.current = MigrationPhase::Verify;
  }
  return 0;
}

int probeMigrationProgress(void *raw) {
  auto &probe = *static_cast<MigrationProbe *>(raw);
  ++probe.callbacks;
  if (probe.current != MigrationPhase::None) {
    int &first = probe.firstCallback[phaseIndex(probe.current)];
    if (first == 0) {
      first = probe.callbacks;
    }
  }
  if (!probe.fired && probe.interruptAt > 0 &&
      probe.callbacks >= probe.interruptAt) {
    probe.fired = true;
    probe.interrupted = probe.current;
    return 1;
  }
  return 0;
}

void installMigrationProbe(sqlite3 *database, MigrationProbe &probe) {
  assert(sqlite3_trace_v2(database, SQLITE_TRACE_STMT, traceMigrationSql,
                          &probe) == SQLITE_OK);
  sqlite3_progress_handler(database, 1, probeMigrationProgress, &probe);
}

void removeMigrationProbe(sqlite3 *database) {
  sqlite3_progress_handler(database, 0, nullptr, nullptr);
  assert(sqlite3_trace_v2(database, 0, nullptr, nullptr) == SQLITE_OK);
}

void testPageLimitFailurePreservesLegacyRecordsAndAllowsRetry() {
  for (const int version : {2, 13}) {
    TemporaryDirectory temporary;
    const auto path = temporary.path / "full.db";
    if (version == 2) createVersion2Fixture(path);
    else createVersion13Fixture(path);
    {
      auto database = openDatabase(path);
      exec(database.get(), "PRAGMA journal_mode=DELETE; VACUUM");
    }
    const auto before = snapshotDatabaseFamily(path);
    {
      auto database = openDatabase(path);
      auto *db = database.get();
      // Make SQLite report an actual allocation failure without exhausting
      // the host volume. The limit applies to this connection only.
      const int pages = queryInt(db, "PRAGMA page_count");
      assert(queryInt(db, "PRAGMA freelist_count") == 0);
      assert(queryInt(db, "PRAGMA max_page_count=" + std::to_string(pages)) == pages);
      assert(sqlite3_exec(db, "CREATE TABLE page_probe(n)", nullptr, nullptr,
                          nullptr) == SQLITE_FULL);
      assert(!replay_repository_test::RunSchemaMigration(db));
      assert(sqlite3_get_autocommit(db));
      assert(queryInt(db, "PRAGMA user_version") == version);
      assert(!tableExists(db, "legacy_raw_replays"));
    }
    assert(snapshotDatabaseFamily(path) == before);
    for (int pass = 0; pass < 2; ++pass) {
      ReplayRepository repository(path);
      assert(repository.EnsureSchema());
      repository.Shutdown();
      auto database = openDatabase(path);
      auto *db = database.get();
      assert(queryText(db, "PRAGMA integrity_check") == "ok");
      assert(queryInt(db, "SELECT COUNT(*) FROM pragma_foreign_key_check") == 0);
      assert(queryInt(db, "SELECT COUNT(*) FROM legacy_raw_replays WHERE id=11") == 1);
      assert(queryInt(db, "SELECT COUNT(*) FROM legacy_chart_result_summaries "
                          "WHERE legacy_replay_id=11") == 1);
      if (version == 13) {
        assert(queryInt(db, "SELECT replay_id FROM ir_submission_receipts WHERE id=77") == 11);
        assert(queryText(db, "SELECT payload_json FROM ir_outbox "
                             "WHERE attempt_id='legacy-ready'") == "{\"ready\":true}");
      }
    }
  }
}

void testRollbackFaultMatrixPreservesOriginalDatabase() {
  TemporaryDirectory temporary;
  const auto pristinePath = temporary.path / "pristine.db";
  createVersion13Fixture(pristinePath);
  const DatabaseFamilySnapshot pristine = snapshotDatabaseFamily(pristinePath);

  const auto dryRunPath = temporary.path / "dry-run.db";
  assert(std::filesystem::copy_file(pristinePath, dryRunPath));
  MigrationProbe dryRun;
  {
    auto database = openDatabase(dryRunPath);
    installMigrationProbe(database.get(), dryRun);
    assert(replay_repository_test::RunSchemaMigration(database.get()));
    removeMigrationProbe(database.get());
  }
  assert(std::ranges::all_of(dryRun.firstCallback,
                             [](int callback) { return callback > 0; }));

  std::vector<int> interruptionThresholds(dryRun.firstCallback.begin(),
                                          dryRun.firstCallback.end());
  std::ranges::sort(interruptionThresholds);
  interruptionThresholds.erase(
      std::unique(interruptionThresholds.begin(), interruptionThresholds.end()),
      interruptionThresholds.end());
  std::array<bool, 5> phasesExercised{};
  for (std::size_t trial = 0; trial < interruptionThresholds.size(); ++trial) {
    const auto trialPath =
        temporary.path / ("fault-" + std::to_string(trial) + ".db");
    assert(std::filesystem::copy_file(pristinePath, trialPath));
    MigrationProbe probe{.interruptAt = interruptionThresholds[trial]};
    {
      auto database = openDatabase(trialPath);
      installMigrationProbe(database.get(), probe);
      assert(!replay_repository_test::RunSchemaMigration(database.get()));
      assert(probe.fired);
      removeMigrationProbe(database.get());
    }
    assert(probe.interrupted != MigrationPhase::None);
    phasesExercised[phaseIndex(probe.interrupted)] = true;
    assert(snapshotDatabaseFamily(trialPath) == pristine);

    auto database = openDatabase(trialPath);
    assert(queryInt(database.get(), "PRAGMA user_version") == 13);
    assert(queryInt(database.get(), "SELECT COUNT(*) FROM replays") == 2);
    assert(queryInt(database.get(),
                    "SELECT COUNT(*) FROM ir_submission_receipts") == 1);
    assert(!tableExists(database.get(), "legacy_chart_result_summaries"));
  }
  assert(std::ranges::all_of(phasesExercised,
                             [](bool exercised) { return exercised; }));

  const auto successPath = temporary.path / "success.db";
  assert(std::filesystem::copy_file(pristinePath, successPath));
  MigrationProbe success{.interruptAt = dryRun.callbacks + 1000};
  {
    auto database = openDatabase(successPath);
    installMigrationProbe(database.get(), success);
    assert(replay_repository_test::RunSchemaMigration(database.get()));
    assert(!success.fired);
    removeMigrationProbe(database.get());
  }
  auto database = openDatabase(successPath);
  assert(queryInt(database.get(), "PRAGMA user_version") == ReplayRepository::kCurrentSchemaVersion);
  assert(!tableExists(database.get(), "replays"));
}

std::uintmax_t databaseFamilySize(const std::filesystem::path &path) {
  std::uintmax_t total = 0;
  for (const std::string_view suffix : {std::string_view(""),
                                        std::string_view("-wal"),
                                        std::string_view("-shm")}) {
    const auto member =
        std::filesystem::path(path.string() + std::string(suffix));
    std::error_code error;
    if (std::filesystem::exists(member, error)) {
      assert(!error);
      total += std::filesystem::file_size(member, error);
      assert(!error);
    } else {
      assert(!error);
    }
  }
  return total;
}

void testPathMigrationReclaimsFreePagesAndRetainsReplayDetails() {
  TemporaryDirectory temporary;
  const auto path = temporary.path / "large-legacy.db";
  createVersion13Fixture(path);
  {
    auto database = openDatabase(path);
    exec(database.get(),
         "WITH RECURSIVE rows(value) AS (VALUES(1) UNION ALL SELECT value+1 "
         "FROM rows WHERE value<1536) INSERT INTO replay_events(id,replay_id) "
         "SELECT value+100,zeroblob(4096) FROM rows");
    // Live historical events must survive. Only free pages may be reclaimed.
    exec(database.get(), "DELETE FROM replay_events WHERE id>110");
    assert(queryInt(database.get(), "PRAGMA freelist_count") > 1000);
    exec(database.get(), "PRAGMA wal_checkpoint(TRUNCATE)");
  }
  const auto before = databaseFamilySize(path);
  assert(before > 4U * 1024U * 1024U);

  ReplayRepository repository(path);
  assert(repository.EnsureSchema());
  repository.Shutdown();

  const auto after = databaseFamilySize(path);
  auto database = openDatabase(path);
  assert(queryInt(database.get(), "PRAGMA freelist_count") == 0);
  assert(after < before / 2U);
  assert(queryText(database.get(), "PRAGMA integrity_check") == "ok");
  assert(!tableExists(database.get(), "replay_events"));
  assert(queryInt(database.get(), "SELECT COUNT(*) FROM legacy_raw_replay_events "
                                  "WHERE id>100 AND length(replay_id)=4096") == 10);
}

void testVersion16CompactionMarkerReclaimsAlreadyDroppedPages() {
  TemporaryDirectory temporary;
  const auto path = temporary.path / "released-version-16.db";
  createVersion13Fixture(path);
  {
    auto database = openDatabase(path);
    exec(database.get(),
         "WITH RECURSIVE rows(value) AS (VALUES(1) UNION ALL SELECT value+1 "
         "FROM rows WHERE value<1536) INSERT INTO replay_events(id,replay_id) "
         "SELECT value+100,zeroblob(4096) FROM rows");
    assert(replay_repository_test::RunSchemaMigration(database.get()));
    // A released v16 producer had already discarded its raw event table.
    exec(database.get(), "DROP TABLE IF EXISTS legacy_raw_replay_events");
    restoreClosedKeyModeChecks(database.get());
    exec(database.get(), "PRAGMA user_version=16");
    exec(database.get(), "PRAGMA wal_checkpoint(TRUNCATE)");
    assert(queryInt(database.get(), "PRAGMA freelist_count") > 1000);
  }
  const auto before = databaseFamilySize(path);

  ReplayRepository repository(path);
  assert(repository.EnsureSchema());
  repository.Shutdown();

  const auto after = databaseFamilySize(path);
  auto database = openDatabase(path);
  assert(queryInt(database.get(), "PRAGMA user_version") == ReplayRepository::kCurrentSchemaVersion);
  assert(queryInt(database.get(), "PRAGMA freelist_count") == 0);
  assert(after < before / 2U);
  assert(queryText(database.get(), "PRAGMA integrity_check") == "ok");
}

struct ConcurrentMigrationWriteProbe {
  std::filesystem::path path;
  bool attempted = false;
  bool readStarted = false;
  bool committed = false;
  bool namedSnapshot = false;
};

void tryConcurrentMigrationWrite(void *context) {
  auto &probe = *static_cast<ConcurrentMigrationWriteProbe *>(context);
  probe.attempted = true;
  for (const auto &entry : std::filesystem::directory_iterator(probe.path.parent_path())) {
    if (entry.path().filename().string().starts_with(
            probe.path.filename().string() + ".migration-")) {
      probe.namedSnapshot = true;
    }
  }
  sqlite3 *raw = nullptr;
  assert(sqlite3_open(probe.path.string().c_str(), &raw) == SQLITE_OK);
  SqliteConnectionHandle concurrent(raw);
  sqlite3_busy_timeout(concurrent.get(), 0);
  SqliteStatementHandle read;
  if (prepareSqliteStatement(concurrent.get(),
                             "SELECT chart_title FROM replays",
                             read) == SQLITE_OK) {
    probe.readStarted = sqlite3_step(read.get()) == SQLITE_ROW;
  }
  probe.committed =
      sqlite3_exec(concurrent.get(),
                   "UPDATE replays SET chart_title='Concurrent write' "
                   "WHERE id=11",
                   nullptr, nullptr, nullptr) == SQLITE_OK;
}

void testPathMigrationRetainsWriteOwnershipAcrossInstall() {
  TemporaryDirectory temporary;
  const auto path = temporary.path / "concurrent-writer.db";
  createVersion13Fixture(path);
  ConcurrentMigrationWriteProbe probe{.path = path};
  replay_repository_test::SetPathMigrationAfterSnapshotHook(
      &probe, tryConcurrentMigrationWrite);
  {
    ReplayRepository repository(path);
    assert(repository.EnsureSchema());
    auto released = openDatabase(path);
    assert(queryInt(released.get(), "PRAGMA user_version") == ReplayRepository::kCurrentSchemaVersion);
    repository.Shutdown();
  }
  replay_repository_test::SetPathMigrationAfterSnapshotHook(nullptr, nullptr);

  assert(probe.attempted);
  assert(!probe.namedSnapshot);
  assert(!probe.readStarted);
  assert(!probe.committed);
  auto database = openDatabase(path);
  assert(queryText(database.get(),
                   "SELECT chart_title FROM legacy_chart_result_summaries "
                   "WHERE legacy_replay_id=11") == "Inactive");
  assert(queryInt(database.get(), "PRAGMA user_version") == ReplayRepository::kCurrentSchemaVersion);
}

#if defined(__APPLE__) || defined(__linux__)
void testInterruptedSnapshotsArePrivate(char *executable) {
  TemporaryDirectory temporary;
  const auto path = temporary.path / "interrupted.db";
  createVersion13Fixture(path);
  const auto unrelated = temporary.path / "interrupted.db.migration-user.tmp";
  std::ofstream(unrelated) << "keep";
  for (int attempt = 0; attempt < 2; ++attempt) {
    std::string mode = "--interrupt-snapshot";
    std::string filename = path.string();
    char *args[] = {executable, mode.data(), filename.data(), nullptr};
    pid_t child = 0;
    assert(posix_spawn(&child, executable, nullptr, nullptr, args, environ) == 0);
    int status = 0;
    assert(waitpid(child, &status, 0) == child);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 77);
    auto database = openDatabase(path);
    assert(queryInt(database.get(), "PRAGMA user_version") == 13);
    exec(database.get(), attempt == 0
                             ? "UPDATE replays SET chart_title='First' WHERE id=11"
                             : "UPDATE replays SET chart_title='Latest' WHERE id=11");
  }
  ReplayRepository repository(path);
  assert(repository.EnsureSchema());
  repository.Shutdown();
  auto database = openDatabase(path);
  assert(queryText(database.get(), "SELECT chart_title FROM "
                                   "legacy_chart_result_summaries WHERE "
                                   "legacy_replay_id=11") == "Latest");
  assert(readFile(unrelated) == "keep");
  for (const auto &entry : std::filesystem::directory_iterator(temporary.path)) {
    assert(entry.path() == unrelated ||
           !entry.path().filename().string().starts_with("interrupted.db.migration-"));
  }
}
#endif

void testPathMigrationFaultsPreserveOriginalDatabase() {
  TemporaryDirectory temporary;
  const auto pristinePath = temporary.path / "path-pristine.db";
  createVersion13Fixture(pristinePath);
  {
    auto database = openDatabase(pristinePath);
    exec(database.get(), "PRAGMA wal_checkpoint(TRUNCATE)");
  }
  const std::string pristineBytes = readFile(pristinePath);
  const std::array faults{
      replay_repository_test::PathMigrationFault::SnapshotCopy,
      replay_repository_test::PathMigrationFault::SchemaMigration,
      replay_repository_test::PathMigrationFault::Compaction,
      replay_repository_test::PathMigrationFault::Installation,
  };

  for (std::size_t index = 0; index < faults.size(); ++index) {
    const auto path = temporary.path /
                      ("path-fault-" + std::to_string(index) + ".db");
    assert(std::filesystem::copy_file(pristinePath, path));
    replay_repository_test::SetPathMigrationFault(faults[index]);
    {
      ReplayRepository repository(path);
      assert(!repository.EnsureSchema());
    }
    replay_repository_test::SetPathMigrationFault(
        replay_repository_test::PathMigrationFault::None);

    assert(readFile(path) == pristineBytes);
    const auto walPath = std::filesystem::path(path.string() + "-wal");
    std::error_code walError;
    if (std::filesystem::exists(walPath, walError)) {
      assert(!walError);
      assert(std::filesystem::file_size(walPath, walError) == 0);
      assert(!walError);
    } else {
      assert(!walError);
    }
    auto database = openDatabase(path);
    assert(queryInt(database.get(), "PRAGMA user_version") == 13);
    assert(queryInt(database.get(), "SELECT COUNT(*) FROM replays") == 2);
    assert(!tableExists(database.get(), "legacy_chart_result_summaries"));
    assert(queryText(database.get(), "PRAGMA integrity_check") == "ok");
    for (const auto &entry : std::filesystem::directory_iterator(
             temporary.path)) {
      assert(entry.path().filename().string().find(".migration-") ==
             std::string::npos);
    }
  }
}

enum class OwnershipMigrationPhase : std::uint8_t {
  None,
  DropIndex,
  Rename,
  Create,
  Copy,
  DropOld,
  Reindex,
  Version,
};

constexpr std::size_t ownershipPhaseIndex(OwnershipMigrationPhase phase) {
  assert(phase != OwnershipMigrationPhase::None);
  return static_cast<std::size_t>(phase) - 1;
}

struct OwnershipMigrationProbe {
  int callbacks = 0;
  int interruptAt = 0;
  bool fired = false;
  OwnershipMigrationPhase current = OwnershipMigrationPhase::None;
  OwnershipMigrationPhase interrupted = OwnershipMigrationPhase::None;
  std::array<int, 7> firstCallback{};
};

int traceOwnershipMigrationSql(unsigned mask, void *raw, void *statement,
                               void *) {
  if (mask != SQLITE_TRACE_STMT || statement == nullptr) {
    return 0;
  }
  auto &probe = *static_cast<OwnershipMigrationProbe *>(raw);
  const char *rawSql = sqlite3_sql(static_cast<sqlite3_stmt *>(statement));
  const std::string_view sql = rawSql != nullptr ? rawSql : "";
  probe.current = OwnershipMigrationPhase::None;
  if (sql.starts_with("DROP INDEX idx_modern_replay")) {
    probe.current = OwnershipMigrationPhase::DropIndex;
  } else if (sql.starts_with("ALTER TABLE modern_replay")) {
    probe.current = OwnershipMigrationPhase::Rename;
  } else if (sql.starts_with("CREATE TABLE modern_replay")) {
    probe.current = OwnershipMigrationPhase::Create;
  } else if (sql.starts_with("INSERT INTO modern_replay")) {
    probe.current = OwnershipMigrationPhase::Copy;
  } else if (sql.starts_with("DROP TABLE modern_replay")) {
    probe.current = OwnershipMigrationPhase::DropOld;
  } else if (sql.starts_with("CREATE INDEX idx_modern_replay")) {
    probe.current = OwnershipMigrationPhase::Reindex;
  } else if (sql.starts_with("PRAGMA user_version")) {
    probe.current = OwnershipMigrationPhase::Version;
  }
  return 0;
}

int probeOwnershipMigrationProgress(void *raw) {
  auto &probe = *static_cast<OwnershipMigrationProbe *>(raw);
  ++probe.callbacks;
  if (probe.current != OwnershipMigrationPhase::None) {
    int &first = probe.firstCallback[ownershipPhaseIndex(probe.current)];
    if (first == 0) {
      first = probe.callbacks;
    }
  }
  if (!probe.fired && probe.interruptAt > 0 &&
      probe.callbacks >= probe.interruptAt) {
    probe.fired = true;
    probe.interrupted = probe.current;
    return 1;
  }
  return 0;
}

void installOwnershipMigrationProbe(sqlite3 *database,
                                    OwnershipMigrationProbe &probe) {
  assert(sqlite3_trace_v2(database, SQLITE_TRACE_STMT,
                          traceOwnershipMigrationSql, &probe) == SQLITE_OK);
  sqlite3_progress_handler(database, 1, probeOwnershipMigrationProgress,
                           &probe);
}

void testVersion15OwnershipMigrationRollbackFaultMatrix() {
  TemporaryDirectory temporary;
  const auto pristinePath = temporary.path / "ownership-pristine.db";
  {
    ReplayRepository repository(pristinePath);
    assert(repository.EnsureSchema());
    repository.Shutdown();
  }
  downgradeReplayOwnershipSchemaToVersion15(pristinePath);
  const DatabaseFamilySnapshot pristine = snapshotDatabaseFamily(pristinePath);

  const auto dryRunPath = temporary.path / "ownership-dry-run.db";
  assert(std::filesystem::copy_file(pristinePath, dryRunPath));
  OwnershipMigrationProbe dryRun;
  {
    auto database = openDatabase(dryRunPath);
    installOwnershipMigrationProbe(database.get(), dryRun);
    assert(replay_repository_test::RunSchemaMigration(database.get()));
    removeMigrationProbe(database.get());
  }
  assert(std::ranges::all_of(dryRun.firstCallback,
                             [](int callback) { return callback > 0; }));

  std::vector<int> interruptionThresholds(dryRun.firstCallback.begin(),
                                          dryRun.firstCallback.end());
  std::ranges::sort(interruptionThresholds);
  interruptionThresholds.erase(
      std::unique(interruptionThresholds.begin(), interruptionThresholds.end()),
      interruptionThresholds.end());
  std::array<bool, 7> phasesExercised{};
  for (std::size_t trial = 0; trial < interruptionThresholds.size(); ++trial) {
    const auto trialPath = temporary.path /
                           ("ownership-fault-" + std::to_string(trial) +
                            ".db");
    assert(std::filesystem::copy_file(pristinePath, trialPath));
    OwnershipMigrationProbe probe{
        .interruptAt = interruptionThresholds[trial]};
    {
      auto database = openDatabase(trialPath);
      installOwnershipMigrationProbe(database.get(), probe);
      assert(!replay_repository_test::RunSchemaMigration(database.get()));
      assert(probe.fired);
      removeMigrationProbe(database.get());
    }
    assert(probe.interrupted != OwnershipMigrationPhase::None);
    phasesExercised[ownershipPhaseIndex(probe.interrupted)] = true;
    assert(snapshotDatabaseFamily(trialPath) == pristine);

    auto database = openDatabase(trialPath);
    assert(queryInt(database.get(), "PRAGMA user_version") == 15);
    assert(queryInt(database.get(),
                    "SELECT COUNT(*) FROM pragma_table_info("
                    "'modern_replay_file_reservations') WHERE name LIKE "
                    "'owned_%'") == 0);
  }
  assert(std::ranges::all_of(phasesExercised,
                             [](bool exercised) { return exercised; }));
}

int denySummaryCreation(void *context, int action, const char *name,
                        const char *, const char *, const char *) noexcept {
  if (action == SQLITE_CREATE_TABLE && name &&
      std::strcmp(name, "legacy_chart_result_summaries") == 0) {
    *static_cast<bool *>(context) = true;
    return SQLITE_DENY;
  }
  return SQLITE_OK;
}

void testVersion18BadPointsRemainUnknownAfterMigration() {
  TemporaryDirectory temporary;
  const auto path = temporary.path / "bad-points-v18.db";
  ReplayRepository repository(path);
  assert(repository.EnsureSchema());
  auto database = openDatabase(path);
  assert(queryInt(database.get(),
      "SELECT COUNT(*) FROM pragma_table_info('modern_chart_results') "
      "WHERE name='bad_points' AND [notnull]=0") == 1);
  assert(queryInt(database.get(),
      "SELECT COUNT(*) FROM pragma_table_info('modern_course_stages') "
      "WHERE name='bad_points' AND [notnull]=0") == 1);
  exec(database.get(), "ALTER TABLE modern_chart_results DROP COLUMN bad_points");
  exec(database.get(), "ALTER TABLE modern_course_stages DROP COLUMN bad_points");
  exec(database.get(), "PRAGMA user_version=18");
  insertModernChartResult(database.get(), "historic-bp-unknown", 7, 'e');
  const auto fingerprint = queryText(database.get(),
      "SELECT result_fingerprint FROM modern_chart_results "
      "WHERE attempt_id='historic-bp-unknown'");
  const auto denyCourseAlter = [](void *, int action, const char *,
                                 const char *table, const char *, const char *) {
    return action == SQLITE_ALTER_TABLE && table &&
                   std::string_view(table) == "modern_course_stages"
               ? SQLITE_DENY : SQLITE_OK;
  };
  assert(sqlite3_set_authorizer(database.get(), denyCourseAlter, nullptr) ==
         SQLITE_OK);
  assert(!replay_repository_test::RunSchemaMigration(database.get()));
  assert(sqlite3_set_authorizer(database.get(), nullptr, nullptr) == SQLITE_OK);
  assert(queryInt(database.get(), "PRAGMA user_version") == 18);
  assert(queryInt(database.get(),
      "SELECT COUNT(*) FROM pragma_table_info('modern_chart_results') "
      "WHERE name='bad_points'") == 0);
  assert(replay_repository_test::RunSchemaMigration(database.get()));
  assert(queryInt(database.get(),
      "SELECT COUNT(*) FROM modern_chart_results "
      "WHERE attempt_id='historic-bp-unknown' AND bad_points IS NULL") == 1);
  assert(queryText(database.get(),
      "SELECT result_fingerprint FROM modern_chart_results "
      "WHERE attempt_id='historic-bp-unknown'") == fingerprint);
  assert(queryInt(database.get(), "PRAGMA user_version") == ReplayRepository::kCurrentSchemaVersion);
  assert(queryInt(database.get(),
      "SELECT COUNT(*) FROM pragma_table_info('modern_chart_results') "
      "WHERE name='bad_points' AND dflt_value IS NULL") == 1);
  assert(queryInt(database.get(),
      "SELECT COUNT(*) FROM pragma_table_info('modern_course_stages') "
      "WHERE name='bad_points' AND dflt_value IS NULL") == 1);
  assert(replay_repository_test::RunSchemaMigration(database.get()));
}

void testMigrationErrorMessageOwnership() {
  TemporaryDirectory temporary;
  const auto path = temporary.path / "error-ownership.db";
  createVersion13Fixture(path);
  const auto original = snapshotDatabaseFamily(path);
  const auto attempt = [&](std::optional<std::size_t> failAt) {
    auto database = openDatabase(path);
    bool denied = false;
    assert(sqlite3_set_authorizer(database.get(), denySummaryCreation, &denied) == SQLITE_OK);
    bool threw = false;
    {
      std::optional<test_support::FailAllocationAfter> failure;
      if (failAt) failure.emplace(*failAt);
      try {
        assert(!replay_repository_legacy::migrateToSummarySchema(database.get(), 13, true));
        assert(denied);
      } catch (const std::bad_alloc &) {
        threw = true;
      }
    }
    return threw;
  };
  assert(!attempt(std::nullopt));
  const auto baseline = sqlite3_memory_used();
  std::size_t failures = 0;
  for (; failures < 512; ++failures) {
    const bool threw = attempt(failures);
    const auto retained = sqlite3_memory_used() - baseline;
    if (retained != 0) {
      std::cerr << "Migration diagnostic allocation " << failures
                << " retained " << retained << " SQLite bytes\n";
      std::abort();
    }
    if (!threw) break;
  }
  assert(failures > 0 && failures < 512);
  assert(snapshotDatabaseFamily(path) == original);
  auto database = openDatabase(path);
  assert(replay_repository_test::RunSchemaMigration(database.get()));
  assert(queryInt(database.get(), "PRAGMA user_version") == ReplayRepository::kCurrentSchemaVersion);
  assert(tableExists(database.get(), "legacy_chart_result_summaries"));
  std::cout << "Migration diagnostic cleanup passed " << failures
            << " allocation failures\n";
}

} // namespace

int main(int argc, char **argv) {
  assert(sqlite3_config(SQLITE_CONFIG_MEMSTATUS, 1) == SQLITE_OK);
#if defined(__APPLE__) || defined(__linux__)
  if (argc == 3 && std::strcmp(argv[1], "--interrupt-snapshot") == 0) {
    replay_repository_test::SetPathMigrationAfterSnapshotHook(
        nullptr, [](void *) { std::_Exit(77); });
    ReplayRepository repository(argv[2]);
    return repository.EnsureSchema() ? 1 : 2;
  }
#endif
  testVersion18BadPointsRemainUnknownAfterMigration();
  testMigrationErrorMessageOwnership();
  if (argc > 1 && std::strcmp(argv[1], "--error-ownership") == 0) return 0;
  static_assert(ReplayRepository::kCurrentSchemaVersion == 21);
  testHeaderOnlyCutover();
  testArchivedRowsSurviveWalOnlyUpdateAndSecondOpen();
  testArchiveNameCollisionPreservesBothSources();
  testSchema10LegacySummaryBoundaryIsHeaderOnly();
  testVersion10MigrationPreservesLegacyReceiptOwnership();
  testFreshReplayInitializationSkipsHistoricalRewrites();
  testFreshSchemaHasNoRawReplayTables();
  testDurableReceiptsAndOutboxWorkSurvive();
  testMalformedProvenanceDoesNotBlockHeaderMigration();
  testOlderCanonicalProvenanceMigratesSemantically();
  testCurrentSchemaRejectsSummaryShapeDrift();
  testVersion14CourseScoreOutboxMigrationRollsBackAtomically();
  testVersion15OwnershipMigrationPreservesPathOnlyReservations();
  testVersion17KeyModeMigrationPreservesRowsAndOpensPositiveCounts();
  testVersion17OpenKeyModeRetryImageAdvancesMarker();
  testSessionSchemaValidationDoesNotCacheConcurrentMarker();
  testVersion17KeyModeMigrationRollbackFaultMatrix();
  testPageLimitFailurePreservesLegacyRecordsAndAllowsRetry();
  testRollbackFaultMatrixPreservesOriginalDatabase();
  testPathMigrationReclaimsFreePagesAndRetainsReplayDetails();
  testVersion16CompactionMarkerReclaimsAlreadyDroppedPages();
  testPathMigrationRetainsWriteOwnershipAcrossInstall();
#if defined(__APPLE__) || defined(__linux__)
  testInterruptedSnapshotsArePrivate(argv[0]);
#endif
  testPathMigrationFaultsPreserveOriginalDatabase();
  testVersion15OwnershipMigrationRollbackFaultMatrix();
  std::cout << "legacy replay migration tests passed\n";
  return 0;
}
