"""Test replay DB upgrades of a v2 fixture with and without one orphaned event."""
from review_probe import ROOT, run_probe


MAIN = r"""
int main() {
  for (bool missing : {false, true}) {
    TemporaryDirectory tmp;
    const auto path = tmp.path / "replay.db";
    createVersion2Fixture(path);
    {
      auto db = openDatabase(path);
      if (missing) {
        exec(db.get(), "PRAGMA foreign_keys=OFF");
        exec(db.get(), "INSERT INTO replay_events(replay_id,event_index,action,lane,"
                       "note_time_micros,song_time_micros,judge_time_micros,judgement,"
                       "diff_micros,gauge,gauge_type,combo,score)"
                       " VALUES(22,0,0,1,1,2,3,0,0,65.0,0,1,2)");
      }
      assert(queryText(db.get(), "PRAGMA integrity_check") == "ok");
      assert(queryInt(db.get(), "SELECT COUNT(*) FROM pragma_foreign_key_check") == int(missing));
    }
    for (int pass = 1; pass <= 2; ++pass) {
      bool ok = false;
      {
        ReplayRepository repo(path);
        ok = repo.EnsureSchema();
      }
      auto db = openDatabase(path);
      const auto version = queryInt(db.get(), "PRAGMA user_version");
      const auto score = queryInt(db.get(), ok
        ? "SELECT final_score FROM legacy_chart_result_summaries WHERE legacy_replay_id=11"
        : "SELECT final_score FROM replays WHERE id=11");
      std::cout << "orphan=" << missing << " pass=" << pass << " ok=" << ok
                << " version=" << version << " score=" << score << std::endl;
      assert(score == 1234);
      if (!ok) assert(queryInt(db.get(), "SELECT COUNT(*) FROM replay_events") == 2);
    }
  }
}
"""
unit = "tests/replay_legacy_migration_tests.cpp"
fixture = (ROOT / unit).read_text().split("void restoreClosedKeyModeChecks")[0] + "\n}\n"
migration = ("src/repositories/ReplayRepositoryLegacyMigration.h",
             "src/repositories/ReplayRepositoryLegacyMigration.cpp",
             "src/repositories/ReplayRepositorySchema.cpp")
for old in (True, False):
    print("base migration" if old else "head migration", flush=True)
    run_probe("replay_legacy_migration_tests", unit, fixture + MAIN, migration if old else ())
