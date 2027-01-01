// Synthetic DBs only. Reuse the supported v2 and v13 repository fixtures.
#ifdef NDEBUG
#error Debug assertions are required by the repository test fixtures.
#endif
#define main legacy_fixture_main
#include "tests/replay_legacy_migration_tests.cpp"
#undef main
#include "replay/ReplayCapabilities.h"
#include <stdexcept>

namespace fs = std::filesystem;

static void ensure(bool ok, const char *message) {
  if (!ok) throw std::runtime_error(message);
}

static SqliteConnectionHandle readOnly(const fs::path &path) {
  sqlite3 *db = nullptr;
  const int code = sqlite3_open_v2(path.string().c_str(), &db, SQLITE_OPEN_READONLY, nullptr);
  SqliteConnectionHandle handle(db);
  ensure(code == SQLITE_OK && sqlite3_db_readonly(db, "main") == 1, "read-only open");
  return handle;
}

static void copyDb(const fs::path &from, const fs::path &to) {
  ensure(!fs::exists(to), "destination already exists");
  auto src = readOnly(from);
  auto dst = openDatabase(to);
  auto *backup = sqlite3_backup_init(dst.get(), "main", src.get(), "main");
  ensure(backup != nullptr, "start SQLite backup");
  int rc = SQLITE_OK;
  while (rc == SQLITE_OK) rc = sqlite3_backup_step(backup, 64);
  const int finish = sqlite3_backup_finish(backup);
  ensure(rc == SQLITE_DONE && finish == SQLITE_OK, "finish SQLite backup");
  ensure(queryText(dst.get(), "PRAGMA integrity_check") == "ok", "backup integrity");
}

static int rawTables(sqlite3 *db) {
  return queryInt(db, "SELECT count(*) FROM sqlite_master WHERE type='table' AND name IN "
                      "('replays','replay_events','replay_touch_samples','replay_lane_cover_events',"
                      "'course_replays','course_replay_stages')");
}

static int rowCount(sqlite3 *db, const char *table) {
  return queryInt(db, std::string("SELECT count(*) FROM ") + table);
}

static void experiment(int version) {
  TemporaryDirectory dir;
  const auto src = dir.path / "old.db";
  const auto saved = dir.path / "preserved.db";
  const auto next = dir.path / "candidate.db";
  if (version == 2) createVersion2Fixture(src);
  else createVersion13Fixture(src);
  auto active = openDatabase(src);
  // Retain committed changes in the WAL during copying.
  ensure(queryText(active.get(), "PRAGMA journal_mode=WAL") == "wal", "enable WAL");
  exec(active.get(), "PRAGMA wal_autocheckpoint=0");
  exec(active.get(), "UPDATE replays SET chart_title='Committed title' WHERE id=11");
  ensure(sqlite3_changes(active.get()) == 1 && fs::file_size(src.string() + "-wal") > 0, "WAL fixture");
  copyDb(src, saved);
  copyDb(saved, next);
  auto backup = readOnly(saved);
  const int charts = rowCount(backup.get(), "replays");
  const int courses = rowCount(backup.get(), "course_replays");
  const int score = queryInt(backup.get(), "SELECT final_score FROM replays WHERE id=11");
  const auto title = queryText(backup.get(), "SELECT chart_title FROM replays WHERE id=11");
  ensure(title == "Committed title", "WAL not reflected");
  std::cout << "v" << version << " archive raw-tables=" << rawTables(backup.get())
            << " charts=" << charts << " courses=" << courses
            << " events=" << rowCount(backup.get(), "replay_events")
            << " touches=" << rowCount(backup.get(), "replay_touch_samples")
            << " covers=" << rowCount(backup.get(), "replay_lane_cover_events")
            << " stage-links=" << rowCount(backup.get(), "course_replay_stages")
            << " WAL-included=1" << std::endl;

  for (int run = 1; run <= 2; ++run) {
    ReplayRepository repo(next);
    ensure(repo.EnsureSchema(), "candidate migration failed");
    repo.Shutdown();
    auto db = readOnly(next);
    const auto v = queryInt(db.get(), "PRAGMA user_version");
    ensure(v == ReplayRepository::kCurrentSchemaVersion, "version mismatch");
    ensure(queryText(db.get(), "PRAGMA integrity_check") == "ok", "candidate integrity");
    ensure(queryInt(db.get(), "SELECT count(*) FROM pragma_foreign_key_check") == 0, "foreign keys");
    const int chartRows = rowCount(db.get(), "legacy_chart_result_summaries");
    const int courseRows = rowCount(db.get(), "legacy_course_result_summaries");
    const int after = queryInt(db.get(),
        "SELECT final_score FROM legacy_chart_result_summaries WHERE legacy_replay_id=11");
    ensure(chartRows == charts && courseRows == courses && score == after, "summary drift");
    ensure(queryText(db.get(),
        "SELECT chart_title FROM legacy_chart_result_summaries WHERE legacy_replay_id=11") == title,
        "committed title missing");
    std::cout << "v" << version << " open=" << run << " version=" << v
              << " raw-tables=" << rawTables(db.get()) << " charts=" << chartRows
              << " courses=" << courseRows << " score11=" << after
              << " partial=" << queryInt(db.get(), "SELECT count(*) FROM legacy_chart_result_summaries WHERE partial")
              << " original-version=" << queryInt(active.get(), "PRAGMA user_version")
              << " archive-version=" << queryInt(backup.get(), "PRAGMA user_version")
              << " archive-raw-tables=" << rawTables(backup.get()) << std::endl;
  }
  ensure(rawTables(backup.get()) == 6 && rawTables(active.get()) == 6, "legacy details changed");
  ensure(queryInt(backup.get(), "PRAGMA user_version") == version, "backup version changed");
}

int main() {
  for (int version : {2, 13}) experiment(version);
  const auto caps = replay::capabilitiesFor({.origin = replay::RecordOrigin::LegacyChartSummary,
                                              .replayState = replay::ReplayState::Verified});
  std::cout << "legacy list=" << caps.recordsList << " recall=" << caps.viewResult
            << " watch=" << caps.watch << " IR=" << caps.irUpload << std::endl;
}
