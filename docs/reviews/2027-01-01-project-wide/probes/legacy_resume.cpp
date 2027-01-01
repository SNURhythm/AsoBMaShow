#define main legacy_test_entry
#include "tests/replay_legacy_migration_tests.cpp"
#undef main
#include <spawn.h>
#include <sys/wait.h>
#include <cstdlib>

extern char **environ;

namespace {
bool stopAfterRead = false;
int chartReads = 0, courseReads = 0;
int trace(unsigned event, void *context, void *statement, void *) {
  auto *db = static_cast<sqlite3 *>(context);
  const char *path = sqlite3_db_filename(db, "main");
  if (!path || std::string_view(path).find(".migration-") == std::string_view::npos)
    return 0;
  const auto *sql = sqlite3_sql(static_cast<sqlite3_stmt *>(statement));
  const std::string_view query(sql ? sql : "");
  if (event == SQLITE_TRACE_ROW) {
    if (query.starts_with("SELECT id,chart_path,chart_md5,")) ++chartReads;
    if (query.starts_with("SELECT id,course_id,course_key,")) ++courseReads;
  } else if (query.starts_with("DROP TABLE pending_chart_score_writes")) {
    std::cout << "stop=" << stopAfterRead << " chart=" << chartReads
              << " course=" << courseReads
              << " staged=" << std::filesystem::file_size(path) << std::endl;
    if (stopAfterRead) std::_Exit(77);
  }
  return 0;
}

int observe(sqlite3 *db, char **, const sqlite3_api_routines *) {
  return sqlite3_trace_v2(db, SQLITE_TRACE_STMT | SQLITE_TRACE_ROW, trace, db);
}

int migrate(const std::filesystem::path &path) {
  assert(sqlite3_auto_extension(reinterpret_cast<void (*)(void)>(observe)) == SQLITE_OK);
  ReplayRepository repo(path);
  const bool result = repo.EnsureSchema();
  repo.Shutdown();
  sqlite3_reset_auto_extension();
  return result ? 0 : 1;
}
}

int main(int argc, char **argv) {
  if (argc == 2) {
    stopAfterRead = true;
    return migrate(argv[1]);
  }
  TemporaryDirectory temporary;
  const auto path = temporary.path / "replay.db";
  createVersion2Fixture(path);
  {
    auto db = openDatabase(path);
    exec(db.get(), "DELETE FROM replays WHERE id=12");
    exec(db.get(), "WITH RECURSIVE i(n) AS (VALUES(1) UNION ALL SELECT n+1 FROM i WHERE n<60000) "
                   "INSERT INTO replay_touch_samples(replay_id,sample_index,action,finger_id,song_time_micros,x,y) "
                   "SELECT 11,n,1,1,2+2500*n,0.5,0.5 FROM i");
  }
  const auto sourceSize = std::filesystem::file_size(path);
  std::cout << "original=" << sourceSize << std::endl;
  std::string argument = path.string();
  char *args[] = {argv[0], argument.data(), nullptr};
  pid_t child;
  assert(posix_spawn(&child, argv[0], nullptr, nullptr, args, environ) == 0);
  int status;
  assert(waitpid(child, &status, 0) == child);
  assert(WIFEXITED(status) && WEXITSTATUS(status) == 77);
  {
    auto db = openDatabase(path);
    assert(queryInt(db.get(), "PRAGMA user_version") == 2);
    assert(queryInt(db.get(), "SELECT count(*) FROM replay_touch_samples") == 60001);
  }
  assert(migrate(path) == 0);
  assert(chartReads == 1 && courseReads == 1);
  auto db = openDatabase(path);
  std::cout << "final=" << std::filesystem::file_size(path)
            << " version=" << queryInt(db.get(), "PRAGMA user_version")
            << " chart=" << queryInt(db.get(), "SELECT COUNT(*) FROM legacy_chart_result_summaries WHERE legacy_replay_id=11")
            << " course=" << queryInt(db.get(), "SELECT COUNT(*) FROM legacy_course_result_summaries WHERE legacy_course_replay_id=21") << std::endl;
  for (const auto &entry : std::filesystem::directory_iterator(temporary.path)) {
    const std::string name = entry.path().filename().string();
    if (name.starts_with("replay.db.migration-"))
      std::cout << "remaining " << entry.path().extension() << "=" << entry.file_size() << std::endl;
  }
}
