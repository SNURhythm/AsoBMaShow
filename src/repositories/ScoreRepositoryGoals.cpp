#include "ScoreRepositoryInternal.h"
#include "../goals/ChartGoalStore.h"
#include "../LongNoteModeUtils.h"
#include "SqliteRAII.h"
#include "ChartSqlExpressions.h"
#include "ScoreCacheQueries.h"
#include "../BmsMetadataText.h"
#include <tuple>
#include <SDL3/SDL.h>

namespace {
int goalMode(const bms_parser::ChartMeta &chart, int selected) {
  return scoreLongNoteModeForClearLamp(chart, long_note_mode::normalizeSelectedValue(selected));
}
bms_parser::ChartMeta goalScoreIdentity(const bms_parser::ChartMeta &chart) {
  auto identity = chart;
  // Stored goals contain hashes but not paths; use the same evidence before saving.
  identity.BmsPath.clear();
  return identity;
}
chart_goals::GoalProgress project(sqlite3 *db, chart_goals::Goal goal,
                                  const std::optional<std::string> &excludeAttempt = {}) {
  const auto identity = goalScoreIdentity(goal.chart);
  auto bestScore = score_repository_detail::LoadBestScoreOnConnection(
      db, identity, {}, excludeAttempt, goal.longNoteMode);
  auto bestClear = score_repository_detail::LoadBestClearScoreOnConnection(
      db, identity, {}, excludeAttempt, goal.longNoteMode, {}, true);
  auto progress = chart_goals::evaluate(goal.target, std::move(bestScore), std::move(bestClear));
  return {std::move(goal), std::move(progress)};
}
chart_goals::Index projectIndex(sqlite3 *db) {
  using namespace score_cache_queries::detail;
  using asobmshow::chart_sql::normalizedSqlHash;
  const auto goals = chart_goals::loadAll(db);
  chart_goals::Index result;
  if (goals.empty()) return result;
  const auto sha = normalizedSqlHash("s.chart_sha256");
  const auto md5 = normalizedSqlHash("s.chart_md5");
  const auto exOrder = bestScoreOrderKey("e", "e.lamp", "id");
  // A goal carries no path. Seek the SHA index first and use MD5 only for
  // legacy rows with no SHA. A contradictory secondary hash is never a match.
  // Mode -1 competes with an exact mode, mode 0 is only a fallback for LN.
  const std::string sql =
      "WITH targets AS MATERIALIZED (SELECT DISTINCT sha256, " +
      normalizedSqlHash("json_extract(body,'$.md5')") + " AS md5, ln_mode FROM chart_goals),"
      " matches AS ("
      " SELECT t.*, s.id FROM targets t CROSS JOIN scores s WHERE " + sha +
      "=t.sha256 AND (t.md5='' OR NULLIF(" + md5 + ",'') IS NULL OR " + md5 + "=t.md5)"
      " UNION ALL SELECT t.*, s.id FROM targets t CROSS JOIN scores s WHERE t.md5<>'' AND " +
      md5 + "=t.md5 AND NULLIF(" + sha + ",'') IS NULL),"
      " evidence AS (SELECT m.sha256, m.md5, m.ln_mode, s.id, s.score, s.max_score, s.created_at,"
      " (m.ln_mode=1 AND s.ln_mode=0) AS fallback, " +
      fullComboClearRankExpr("s", {}, true) + " AS lamp, " +
      scoreParticipatesInBestExpr("s") + " AS eligible FROM matches m CROSS JOIN scores s"
      " WHERE s.id=m.id AND (s.ln_mode IN (m.ln_mode,-1) OR (m.ln_mode=1 AND s.ln_mode=0)) AND " +
      scoreParticipatesInBestExpr("s", true) + "),"
      " ranked AS (SELECT e.*, ROW_NUMBER() OVER (PARTITION BY sha256,md5,ln_mode"
      " ORDER BY eligible DESC, fallback," + bestScoreOrderBySql(exOrder) + ") AS best_ex,"
      " ROW_NUMBER() OVER (PARTITION BY sha256,md5,ln_mode ORDER BY fallback," +
      clearLampOrderSql("e.lamp") + " DESC,score DESC,created_at DESC,id DESC) AS best_lamp"
      " FROM evidence e)"
      " SELECT sha256,md5,ln_mode,score,max_score,lamp,best_ex=1 AND eligible,best_lamp=1"
      " FROM ranked WHERE best_ex=1 OR best_lamp=1";
  SqliteStatementHandle query;
  if (prepareSqliteStatement(db, sql, query) != SQLITE_OK)
    throw std::runtime_error(sqliteDatabaseError(db));
  struct Evidence { std::optional<ScoreBestSnapshot> score, lamp; };
  std::map<std::tuple<std::string, std::string, int>, Evidence> records;
  int rc;
  while ((rc = sqlite3_step(query)) == SQLITE_ROW) {
    auto &record = records[{sqliteColumnString(query, 0), sqliteColumnString(query, 1),
                            sqlite3_column_int(query, 2)}];
    if (sqlite3_column_int(query, 6)) {
      auto &best = record.score.emplace();
      best.score = sqlite3_column_int(query, 3);
      best.maxScore = sqlite3_column_int(query, 4);
    }
    if (sqlite3_column_int(query, 7))
      record.lamp.emplace().clearType = normalizeClearLamp(sqlite3_column_int(query, 5));
  }
  if (rc != SQLITE_DONE) throw std::runtime_error(sqliteDatabaseError(db));
  for (const auto &goal : goals) result.modes[goal.chart.SHA256] |= 1u << goal.longNoteMode;
  result.achievedModes = result.modes;
  for (const auto &goal : goals) {
    const auto &record = records[{goal.chart.SHA256, asobmshow::bms_metadata::normalizedHash(goal.chart.MD5),
                                  goal.longNoteMode}];
    if (!chart_goals::evaluate(goal.target, record.score, record.lamp).achieved)
      result.achievedModes[goal.chart.SHA256] &= ~(1u << goal.longNoteMode);
  }
  return result;
}
}
std::vector<chart_goals::Goal> score_repository_detail::RecordChartGoalAchievementsOnConnection(
    sqlite3 *db, std::string_view sha256, std::string_view createdAt,
    std::string_view attemptId, bool requireSuccess) {
  if (sha256.empty()) return {};
  std::string error;
  SqliteTransactionHandle tx(db, "SAVEPOINT goal_achievement", error,
      "RELEASE goal_achievement", "ROLLBACK TO goal_achievement; RELEASE goal_achievement");
  if (!tx.active()) {
    if (requireSuccess) throw std::runtime_error(error);
    SDL_Log("Cannot record goal achievement: %s", error.c_str()); return {};
  }
  try {
    auto goals = chart_goals::loadForChart(db, sha256);
    std::vector<chart_goals::Goal> achieved;
    auto timestamp = chart_goals::nowUnixMillis();
    if (!goals.empty() && !createdAt.empty()) {
      SqliteStatementHandle time;
      if (prepareSqliteStatement(db, "SELECT CAST(strftime('%s', ?1) AS INTEGER)*1000 + CAST(substr(strftime('%f', ?1),4,3) AS INTEGER)", time) != SQLITE_OK ||
          !bindSqliteText(time, 1, std::string(createdAt)) || sqlite3_step(time) != SQLITE_ROW)
        throw std::runtime_error("Cannot read goal achievement time.");
      if (sqlite3_column_type(time, 0) != SQLITE_NULL) timestamp = sqlite3_column_int64(time, 0);
    }
    for (auto &goal : goals) {
      if (goal.achievedAtUnixMillis != 0 || !project(db, goal).progress.achieved) continue;
      // An undated legacy achievement is not a new completion by this play.
      if (!attemptId.empty()) {
        if (project(db, goal, std::string(attemptId)).progress.achieved) continue;
      } else if (goal.setAtUnixMillis == 0) continue;
      goal.achievedAtUnixMillis = std::max(goal.setAtUnixMillis, timestamp);
      chart_goals::save(db, goal);
      achieved.push_back(std::move(goal));
    }
    if (!tx.commit(error)) throw std::runtime_error(error);
    return achieved;
  } catch (const std::exception &failure) {
    if (requireSuccess) throw;
    SDL_Log("Cannot record goal achievement: %s", failure.what());
    return {};
  }
}
std::vector<chart_goals::Goal> ScoreRepository::TakeChartGoalAchievements(std::string_view attemptId) {
  std::lock_guard lock(impl_->sessionMutex);
  if (attemptId.empty() || attemptId != impl_->chartGoalAchievementAttempt) return {};
  impl_->chartGoalAchievementAttempt.clear();
  return std::exchange(impl_->chartGoalAchievements, {});
}
std::optional<chart_goals::Index> ScoreRepository::LoadChartGoalIndex(std::string &error) {
  profile_database_activity::WriteGuard guard;
  std::lock_guard lock(impl_->sessionMutex);
  error.clear();
  if (!EnsureSessionDatabaseLocked()) { error = "Score storage is unavailable."; return {}; }
  SqliteTransactionHandle tx(impl_->sessionDatabase, "BEGIN", error);
  if (!tx.active()) return {};
  try {
    auto result = projectIndex(impl_->sessionDatabase);
    if (!tx.commit(error)) return {};
    return result;
  }
  catch (const std::exception &failure) { error = failure.what(); return {}; }
}
std::optional<chart_goals::GoalProgress> ScoreRepository::PreviewChartGoal(
    const chart_goals::Goal &goal, std::string &error) {
  profile_database_activity::WriteGuard guard;
  std::lock_guard lock(impl_->sessionMutex);
  error.clear();
  if (!EnsureSessionDatabaseLocked()) { error = "Score storage is unavailable."; return {}; }
  SqliteTransactionHandle tx(impl_->sessionDatabase, "BEGIN", error);
  if (!tx.active()) return {};
  try {
    auto normalized = goal;
    normalized.longNoteMode = goalMode(goal.chart, goal.longNoteMode);
    // A new editor has no target yet; its current records are still useful.
    chart_goals::GoalProgress result{.goal=std::move(normalized)};
    const auto identity = goalScoreIdentity(result.goal.chart);
    result.progress.bestScore = score_repository_detail::LoadBestScoreOnConnection(
        impl_->sessionDatabase, identity, {}, {}, result.goal.longNoteMode);
    result.progress.bestClear = score_repository_detail::LoadBestClearScoreOnConnection(
        impl_->sessionDatabase, identity, {}, {}, result.goal.longNoteMode, {}, true);
    if (!tx.commit(error)) return {};
    return result;
  } catch (const std::exception &failure) { error = failure.what(); return {}; }
}
std::optional<chart_goals::ProgressPage> ScoreRepository::LoadChartGoals(int offset, std::string &error) {
  profile_database_activity::WriteGuard guard;
  std::lock_guard lock(impl_->sessionMutex);
  error.clear();
  if (!EnsureSessionDatabaseLocked()) { error = "Score storage is unavailable."; return {}; }
  SqliteTransactionHandle tx(impl_->sessionDatabase, "BEGIN", error);
  if (!tx.active()) return {};
  try {
    auto stored = chart_goals::loadPage(impl_->sessionDatabase, offset);
    chart_goals::ProgressPage result{.hasMore = stored.hasMore};
    for (auto &goal : stored.goals) result.goals.push_back(project(impl_->sessionDatabase, std::move(goal)));
    if (!tx.commit(error)) return {};
    return result;
  } catch (const std::exception &failure) { error = failure.what(); return {}; }
}
std::optional<std::vector<chart_goals::GoalProgress>> ScoreRepository::LoadChartGoalsForChart(
    const bms_parser::ChartMeta &chart, std::string &error) {
  profile_database_activity::WriteGuard guard;
  std::lock_guard lock(impl_->sessionMutex);
  error.clear();
  if (!EnsureSessionDatabaseLocked()) { error = "Score storage is unavailable."; return {}; }
  SqliteTransactionHandle tx(impl_->sessionDatabase, "BEGIN", error);
  if (!tx.active()) return {};
  try {
    std::vector<chart_goals::GoalProgress> result;
    for (auto &goal : chart_goals::loadForChart(impl_->sessionDatabase, chart.SHA256))
      result.push_back(project(impl_->sessionDatabase, std::move(goal)));
    if (!tx.commit(error)) return {};
    return result;
  } catch (const std::exception &failure) { error = failure.what(); return {}; }
}
std::optional<chart_goals::GoalProgress> ScoreRepository::LoadChartGoal(
    const bms_parser::ChartMeta &chart, int selectedMode, std::string &error, std::int64_t goalId) {
  profile_database_activity::WriteGuard guard;
  std::lock_guard lock(impl_->sessionMutex);
  error.clear();
  if (!EnsureSessionDatabaseLocked()) { error = "Score storage is unavailable."; return {}; }
  SqliteTransactionHandle tx(impl_->sessionDatabase, "BEGIN", error);
  if (!tx.active()) return {};
  try {
    auto goal = chart_goals::load(impl_->sessionDatabase, chart.SHA256, goalMode(chart, selectedMode), goalId);
    std::optional<chart_goals::GoalProgress> result;
    if (goal) result = project(impl_->sessionDatabase, std::move(*goal));
    if (!tx.commit(error)) return {};
    return result;
  } catch (const std::exception &failure) { error = failure.what(); return {}; }
}
bool ScoreRepository::SaveChartGoal(chart_goals::Goal &goal, std::string &error) {
  profile_database_activity::WriteGuard guard;
  std::lock_guard lock(impl_->sessionMutex);
  error.clear();
  if (!EnsureSessionDatabaseLocked()) { error = "Score storage is unavailable."; return false; }
  SqliteTransactionHandle tx(impl_->sessionDatabase, "BEGIN IMMEDIATE", error);
  if (!tx.active()) return false;
  try {
    auto normalized = goal;
    normalized.chart.SHA256 = chart_goals::normalizedHash(goal.chart.SHA256);
    normalized.longNoteMode = goalMode(goal.chart, goal.longNoteMode);
    const auto previous = normalized.id > 0 ? chart_goals::load(impl_->sessionDatabase,
        normalized.chart.SHA256, normalized.longNoteMode, normalized.id) : std::nullopt;
    const bool unchanged = previous && previous->target == normalized.target &&
        previous->longNoteMode == normalized.longNoteMode;
    normalized.setAtUnixMillis = unchanged ? previous->setAtUnixMillis : chart_goals::nowUnixMillis();
    normalized.achievedAtUnixMillis = unchanged ? previous->achievedAtUnixMillis : 0;
    if (!unchanged && project(impl_->sessionDatabase, normalized).progress.achieved) {
      error = "goal_already_achieved";
      return false;
    }
    normalized.id = chart_goals::save(impl_->sessionDatabase, normalized);
    if (!tx.commit(error)) return false;
    goal = std::move(normalized);
    score_repository_detail::IncrementRevision();
    return true;
  } catch (const std::exception &failure) { error = failure.what(); return false; }
}
bool ScoreRepository::RemoveChartGoal(const bms_parser::ChartMeta &chart, int selectedMode, std::string &error, std::int64_t goalId) {
  profile_database_activity::WriteGuard guard;
  std::lock_guard lock(impl_->sessionMutex);
  error.clear();
  if (!EnsureSessionDatabaseLocked()) { error = "Score storage is unavailable."; return false; }
  try {
    chart_goals::remove(impl_->sessionDatabase, chart.SHA256, goalMode(chart, selectedMode), goalId);
    score_repository_detail::IncrementRevision();
    return true;
  } catch (const std::exception &failure) { error = failure.what(); return false; }
}
bool ScoreRepository::RemoveAchievedChartGoals(std::span<const chart_goals::Goal> confirmed, std::string &error) {
  profile_database_activity::WriteGuard guard;
  std::lock_guard lock(impl_->sessionMutex);
  error.clear();
  if (!EnsureSessionDatabaseLocked()) { error = "Score storage is unavailable."; return false; }
  SqliteTransactionHandle tx(impl_->sessionDatabase, "BEGIN IMMEDIATE", error);
  if (!tx.active()) return false;
  try {
    bool changed = false;
    for (const auto &expected : confirmed) {
      if (expected.id <= 0) continue;
      const auto current = chart_goals::load(impl_->sessionDatabase, expected.chart.SHA256, expected.longNoteMode, expected.id);
      if (!current || current->target != expected.target || current->longNoteMode != expected.longNoteMode ||
          current->setAtUnixMillis != expected.setAtUnixMillis || !project(impl_->sessionDatabase, *current).progress.achieved) continue;
      chart_goals::remove(impl_->sessionDatabase, current->chart.SHA256, current->longNoteMode, current->id);
      changed = true;
    }
    if (!tx.commit(error)) return false;
    if (changed) score_repository_detail::IncrementRevision();
    return true;
  } catch (const std::exception &failure) { error = failure.what(); return false; }
}
