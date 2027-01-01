// Optional full-size test. Use a new temporary working directory with 1 GiB free.
#include "ApplicationStartup.h"
#include "PlayerProfileManager.h"
#include "ProfileDatabaseTools.h"
#include "RAII.h"
#include "Utils.h"
#include "sqlite3.h"
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;
void require(bool value, const std::string &message) {
  if (!value) throw std::runtime_error(message);
}

struct Database {
  sqlite3 *db = nullptr;
  explicit Database(const fs::path &path) {
    require(sqlite3_open(path.c_str(), &db) == SQLITE_OK, "open score DB");
  }
  ~Database() { sqlite3_close(db); }
  void exec(const char *sql) {
    const int rc = sqlite3_exec(db, sql, nullptr, nullptr, nullptr);
    require(rc == SQLITE_OK, sqlite3_errmsg(db));
  }
  std::int64_t value(const char *sql) {
    sqlite3_stmt *stmt = nullptr;
    require(sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) == SQLITE_OK, "query");
    auto cleanup = makeScopeExit([&] { sqlite3_finalize(stmt); });
    require(sqlite3_step(stmt) == SQLITE_ROW, "query row");
    return sqlite3_column_int64(stmt, 0);
  }
};

int main() {
  const auto work = fs::current_path();
  const auto dir = work / "synthetic-large-profile";
  require(fs::space(work).available >= (1ULL << 30), "1 GiB free space required");
  require(fs::create_directory(dir), "a new temporary directory is required");
  auto cleanup = makeScopeExit([&] {
    std::error_code error;
    fs::current_path(work, error);
    fs::remove_all(dir, error);
    if (error) std::cerr << error.message() << '\n';
  });
  fs::current_path(dir);
  require(setenv("HOME", dir.c_str(), 1) == 0 && setenv("TMPDIR", dir.c_str(), 1) == 0,
          "temporary home");
  const auto root = Utils::GetDocumentsPath("db").parent_path();
  require(root.parent_path() == dir, "temporary documents");
  PlayerProfileManager manager(root);
  require(manager.Initialize().ok(), "profile fixture");
  const auto path = manager.activePaths().scoresDb;
  {
    Database db(path);
    db.exec("PRAGMA wal_checkpoint(TRUNCATE); PRAGMA journal_mode=DELETE;"
            "INSERT INTO scores(chart_path,chart_md5,chart_sha256,ln_mode,"
            "chart_title,score,max_score,max_combo,combo_break,pgreat,great,good,bad,poor,kpoor,"
            "fast,slow,final_gauge,clear_type) VALUES('one.bms',printf('%032x',1),printf('%064x',1),"
            "0,'one',150,200,40,2,70,10,18,1,1,0,1,2,100,300)");
    // Allocate and release pages in one transaction. The normal SQLite free
    // list survives, while the user tables and the single score are unchanged.
    db.exec("BEGIN;CREATE TABLE audit_pages(bytes BLOB);"
            "WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i+1 FROM n WHERE i<512)"
            " INSERT INTO audit_pages SELECT zeroblob(1048576) FROM n;"
            "DROP TABLE audit_pages;COMMIT");
    const auto bytes = db.value("PRAGMA page_count") * db.value("PRAGMA page_size");
    require(bytes >= (512LL << 20) && std::uintmax_t(bytes) == fs::file_size(path),
            "full-size SQLite database");
  }
  for (bool compact : {false, true}) {
    {
      Database db(path);
      if (compact) db.exec("VACUUM");
      std::cout << "compact=" << compact << " bytes=" << fs::file_size(path)
                << " pages=" << db.value("PRAGMA page_count")
                << " freePages=" << db.value("PRAGMA freelist_count")
                << " storedScore=" << db.value("SELECT score FROM scores") << std::endl;
    }
    std::string error;
    PlayerProfileManager startup(root);
    const bool profile = startup.Initialize().ok() && startup.activePaths().scoresDb == path;
    const bool integrity = sqliteIntegrityCheck(path, error);
    require(profile && integrity, "profile or integrity failure");
    const auto chartsPath = root / "db" / "chart.db";
    ChartRepository charts(chartsPath);
    ScoreRepository scores(path);
    ReplayRepository replays(startup.activePaths().replaysDb);
    MusicPlaylistRepository music(root / "db" / "music.db", chartsPath);
    bool fatal = false, runtime = false;
    const auto code = application_startup::execute(profile, {
      .initializeDatabases = [&] {
        auto status = app_database_initializer::initializeApplicationDatabases(
            charts, scores, replays, music);
        std::cout << "chart=" << status.chart << " score=" << status.score
                  << " replay=" << status.replay << " music=" << status.music << std::endl;
        return status;
      },
      .reportFatal = [&](const auto &result) {
        fatal = !result.ok();
        std::cout << result.userMessage << std::endl;
      },
      .runReadyApplication = [&] { runtime = true; }});
    std::cout << "profile=" << profile << " integrity=" << integrity
              << " exit=" << code << " fatal=" << fatal << " ready=" << runtime << std::endl;
  }
}
