"""Compare the old/new folder projectors with the same one-goal Kombo routine."""
from review_probe import ROOT, original, run_probe

fixture = (ROOT / "tests/kombo_model_tests.cpp").read_text().split("int main() {")[0]
main = r"""
#include "repositories/SqliteRAII.h"
int main() {
  using namespace folder_goals;
  for (const bool pending : {false, true}) {
    sqlite3 *db = nullptr;
    CHECK(sqlite3_open(":memory:", &db) == SQLITE_OK);
    CHECK(sqlite3_exec(db, R"(
      CREATE TABLE chart_meta(sha256, md5, path, ln_mode, total_long_notes, total_backspin_notes,
                              total_notes, source_priority, source_archive_size);
      INSERT INTO chart_meta VALUES(printf('%064d',1),printf('%032d',2),'/A/chart.bms',0,0,0,2,0,0);
      CREATE TABLE difficulty_tables(id,source_url);
      INSERT INTO difficulty_tables VALUES(1,'table');
      CREATE TABLE difficulty_table_entries(table_id,level,sha256,md5);
      INSERT INTO difficulty_table_entries SELECT 1,'1',sha256,md5 FROM chart_meta;
      CREATE TABLE chart_scan_pending(path);
    )", nullptr, nullptr, nullptr) == SQLITE_OK);
    if (pending)
      CHECK(sqlite3_exec(db, "INSERT INTO chart_scan_pending VALUES('/B/bad.zip')",
                         nullptr, nullptr, nullptr) == SQLITE_OK);
    for (const auto type : {SourceKind::Table, SourceKind::Level, SourceKind::Directory}) {
      Goal goal{.source = {.kind = type, .identity = type == SourceKind::Directory ? "/A" : "table",
                           .level = type == SourceKind::Level ? "1" : ""}};
      Projector projector(db);
      Evidence evidence;
      const auto before = projector.project(goal, evidence);
      const auto hash = std::string(63, '0') + '1';
      evidence[hash][0].lamp = 300;
      const auto after = projector.project(goal, evidence);
      CHECK(after.available == 1 && after.missing == 0 && after.qualifying == 1 && after.required == 1);
      kombo::Config routine;
      prepareRoutine(routine);
      routine.assignments[0].chartCount = 1;
      routine.dailyGoal = 10;
      kombo::State state;
      configure(state, routine, 21001);
      auto attempt = play(21001, hash);
      attempt.levels.clear();
      if (!before.achieved && after.achieved) attempt.achievedGoals = {"award"};
      std::cout << "pending=" << pending << " source="
                << (type == SourceKind::Table ? "table" : type == SourceKind::Level ? "level" : "folder")
                << " before=" << before.achieved << " after=" << after.achieved
                << " award=" << record(state, attempt, 0) << std::endl;
    }
    sqlite3_close(db);
  }
  kombo::State state;
  configure(state, config(), 21001);
  const int checkedDay_ = 21000;
  auto &state_ = state;
  const bool first = state_.days.empty();
  const bool welcome = !state_.days.contains(checkedDay_);
  const auto applies = configure(state, config(), checkedDay_);
  std::cout << "oldWelcome=" << first << " newWelcome=" << welcome
            << " applies=" << applies << " newWelcomeAfterSave=" << !state_.days.contains(checkedDay_)
            << " days=" << state.days.size() << " configs=" << state.configurations.size() << std::endl;
}
"""
assert "if (state_.days.empty())" in original("src/scene/KomboScene.cpp")
assert "if (!state_.days.contains(checkedDay_))" in (ROOT / "src/scene/KomboScene.cpp").read_text()
for old in (True, False):
    files = ("src/goals/FolderGoalStore.h", "src/goals/FolderGoalStore.cpp",
             "src/repositories/ChartSqlExpressions.h")
    store = original(files[0]).removeprefix("#pragma once").replace('"FolderGoal.h"', '"goals/FolderGoal.h"')
    print("prior projector" if old else "current projector", flush=True)
    header = store if old else '#include "goals/FolderGoalStore.h"'
    run_probe("folder_goal_tests", "tests/folder_goal_tests.cpp", fixture + "\n" + header + "\n" + main,
              baseline=files if old else (), extra=("src/kombo/KomboModel.cpp",))
