#include "repositories/ChartRepository.h"
#include "repositories/ScoreRepository.h"
#include "sqlite3.h"
#include <filesystem>
#include <iostream>
#include <stdexcept>

static long long steps = 0, candidates = 0;
static int trace(unsigned, void *, void *p, void *) {
  auto *stmt = static_cast<sqlite3_stmt *>(p);
  const auto count = sqlite3_stmt_status(stmt, SQLITE_STMTSTATUS_VM_STEP, 1);
  steps += count;
  if (auto *sql = sqlite3_sql(stmt); sql && std::string_view(sql).find("WITH ranked AS MATERIALIZED") != std::string_view::npos)
    candidates += count;
  return 0;
}
static int install(sqlite3 *db, char **, const sqlite3_api_routines *) {
  return sqlite3_trace_v2(db, SQLITE_TRACE_PROFILE, trace, nullptr);
}
int main() {
  namespace fs = std::filesystem;
  if (sqlite3_auto_extension(reinterpret_cast<void(*)()>(install)) != SQLITE_OK) return 1;
  for (int n : {1000, 10000, 50000}) {
    auto root = fs::current_path() / ("recommend-" + std::to_string(n));
    if (!fs::create_directory(root)) return 2;
    ScoreRepository scores(root / "score.db");
    if (!scores.EnsureSchema()) return 3;
    ChartRepository repo(root / "chart.db");
    auto session = repo.OpenSession(&scores);
    if (!session) return 4;
    const auto sha = std::string(63, '0') + '1';
    bms_parser::ChartMeta chart;
    chart.Title = "One";
    chart.BmsPath = root / "one.bms";
    chart.Folder = root;
    chart.SHA256 = sha;
    chart.MD5 = sha.substr(32);
    chart.TotalNotes = 100;
    if (!session->InsertEntry(root) || !session->InsertChartMeta(chart)) return 5;
    sqlite3 *db = nullptr;
    if (sqlite3_open((root / "score.db").c_str(), &db) != SQLITE_OK) return 6;
    auto sql = "WITH RECURSIVE t(i) AS (VALUES(1) UNION ALL SELECT i+1 FROM t WHERE i<" + std::to_string(n) +
        ") INSERT INTO scores(chart_path,chart_md5,chart_sha256,ln_mode,chart_title,score,max_score,max_combo,combo_break,pgreat,great,good,bad,poor,kpoor,fast,slow,final_gauge,clear_type,created_at)"
        " SELECT printf('file/%d.bms',i),printf('%032x',i),printf('%064x',i),0,'One',177,200,100,0,77,23,0,0,0,0,0,0,100,300,'2025-01-01 01:02:03' FROM t";
    if (sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr) != SQLITE_OK)
      throw std::runtime_error(sqlite3_errmsg(db));
    sqlite3_close(db);
    auto measure = [&](const char *label, auto query) {
      steps = candidates = 0;
      const auto count = query();
      std::cout << n << " " << label << " rows=" << count << " steps=" << steps
                << " ranked=" << candidates << std::endl;
    };
    (void)session->GoalRecommendationCounts();
    measure("overview", [&] { return session->GoalRecommendationCounts(0, {}, 1)[24]; });
    measure("one-count", [&] { return session->GoalRecommendationCounts(0, sha, 1)[24]; });
    measure("one-page", [&] { return session->GoalRecommendations(24, 0, 0, false, sha, 1).size(); });
    measure("one-missing", [&] { return session->GoalRecommendationCounts(0, std::string(64,'f'), 1).size(); });
  }
}
