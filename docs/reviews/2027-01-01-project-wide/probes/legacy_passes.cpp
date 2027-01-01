#define main legacy_test_entry
#include "tests/replay_legacy_migration_tests.cpp"
#undef main

namespace {
int profiles(unsigned event, void *context, void *statement, void *) {
  auto *db = static_cast<sqlite3 *>(context);
  const char *path = sqlite3_db_filename(db, "main");
  if (!path || std::string_view(path).find(".migration-") == std::string_view::npos)
    return 0;
  auto *stmt = static_cast<sqlite3_stmt *>(statement);
  const char *sql = sqlite3_sql(stmt);
  const std::string_view query(sql ? sql : "");
  if (query.starts_with("CREATE INDEX IF NOT EXISTS idx_course_replays_key_id") ||
      query.starts_with("CREATE UNIQUE INDEX idx_replays_attempt_id") ||
      query.starts_with("SELECT id,chart_path,chart_md5,") ||
      query.starts_with("SELECT id,course_id,course_key,") ||
      query.starts_with("DROP TABLE course_replays") ||
      query.starts_with("DROP TABLE replays")) {
    static int before = 0;
    int misses = 0, high = 0;
    assert(sqlite3_db_status(db, SQLITE_DBSTATUS_CACHE_MISS, &misses, &high, 0) == SQLITE_OK);
    if (event == SQLITE_TRACE_STMT) {
      before = misses;
      return 0;
    }
    std::cout << query.substr(0, 55)
              << " page_misses=" << (misses - before)
              << " scan=" << sqlite3_stmt_status(stmt, SQLITE_STMTSTATUS_FULLSCAN_STEP, 0)
              << " vm=" << sqlite3_stmt_status(stmt, SQLITE_STMTSTATUS_VM_STEP, 0)
              << std::endl;
  }
  return 0;
}
int observe(sqlite3 *db, char **, const sqlite3_api_routines *) {
  return sqlite3_trace_v2(db, SQLITE_TRACE_STMT | SQLITE_TRACE_PROFILE, profiles, db);
}
}

int main() {
  for (const int rows : {1, 10000}) {
    TemporaryDirectory temporary;
    const auto path = temporary.path / "replay.db";
    createVersion2Fixture(path);
    {
      auto db = openDatabase(path);
      exec(db.get(), "DELETE FROM replays WHERE id=12");
      if (rows > 1) {
        const auto ids = "WITH RECURSIVE i(n) AS (VALUES(2) UNION ALL SELECT n+1 FROM i WHERE n<" +
                         std::to_string(rows) + ") ";
        exec(db.get(), ids +
          "INSERT INTO replays(id,chart_path,chart_md5,chart_sha256,chart_title,chart_artist,"
          "ln_mode,gauge_type,gauge_auto_shift,final_score,max_combo,final_gauge,clear_type,created_at) "
          "SELECT n+10,chart_path,chart_md5,chart_sha256,chart_title,chart_artist,"
          "ln_mode,gauge_type,gauge_auto_shift,final_score,max_combo,final_gauge,clear_type,created_at "
          "FROM i JOIN replays ON replays.id=11");
        exec(db.get(), ids +
          "INSERT INTO course_replays(id,course_id,course_name,course_group_name,constraint_json,"
          "gauge_type,gauge_profile,gauge_auto_shift,ln_mode,requested_play_option,assist_option,"
          "final_score,max_combo,final_gauge,clear_type,completed_charts,total_charts,created_at) "
          "SELECT n+20,course_id,course_name,course_group_name,constraint_json,"
          "gauge_type,gauge_profile,gauge_auto_shift,ln_mode,requested_play_option,assist_option,"
          "final_score,max_combo,final_gauge,clear_type,completed_charts,total_charts,created_at "
          "FROM i JOIN course_replays ON course_replays.id=21");
        exec(db.get(), ids +
          "INSERT INTO course_replay_stages(course_replay_id,stage_index,replay_id,rest_micros_after_stage) "
          "SELECT n+20,0,n+10,123456 FROM i");
      }
    }
    std::cout << "rows=" << rows << std::endl;
    assert(sqlite3_auto_extension(reinterpret_cast<void (*)(void)>(observe)) == SQLITE_OK);
    ReplayRepository repo(path);
    assert(repo.EnsureSchema());
    repo.Shutdown();
    sqlite3_reset_auto_extension();
    auto db = openDatabase(path);
    assert(queryInt(db.get(), "SELECT COUNT(*) FROM legacy_chart_result_summaries") == rows);
    assert(queryInt(db.get(), "SELECT COUNT(*) FROM legacy_course_result_summaries") == rows);
    assert(!tableExists(db.get(), "course_replays"));
    assert(!tableExists(db.get(), "replays"));
    std::cout << "verified " << rows << " chart and course summaries each" << std::endl;
  }
}
