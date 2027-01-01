#include "repositories/ChartRepository.h"
#include "repositories/SqliteRAII.h"
#include "music_select/MusicSelectRepositoryProjection.h"
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;
static long long steps, richRows, folderRows, lookups, queries;
static int trace(unsigned event, void *, void *statement, void *) {
  auto *s = static_cast<sqlite3_stmt *>(statement);
  if (!s || !sqlite3_sql(s)) return 0;
  std::string_view sql = sqlite3_sql(s);
  if (event == SQLITE_TRACE_PROFILE) {
    ++queries;
    steps += sqlite3_stmt_status(s, SQLITE_STMTSTATUS_VM_STEP, 1);
    if (sql.find("SELECT MIN(selector_score") != std::string_view::npos) ++lookups;
  } else if (event == SQLITE_TRACE_ROW) {
    if (sqlite3_column_count(s) >= 40) ++richRows;
    if (sql.starts_with("SELECT path, date, adddate FROM folder")) ++folderRows;
  }
  return 0;
}
static int install(sqlite3 *db, char **, const sqlite3_api_routines *) {
  return sqlite3_trace_v2(db, SQLITE_TRACE_PROFILE | SQLITE_TRACE_ROW, trace, nullptr);
}
static void measure(const char *label, auto run) {
  steps = richRows = folderRows = lookups = queries = 0;
  auto start = std::chrono::steady_clock::now();
  auto count = run();
  auto millis = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start);
  std::cout << label << " result=" << count << " vm=" << steps << " statements=" << queries
            << " rich=" << richRows << " folder=" << folderRows << " minmax=" << lookups
            << " ms=" << millis.count() << std::endl;
}
int main() {
  if (sqlite3_auto_extension(reinterpret_cast<void(*)()>(install)) != SQLITE_OK) return 1;
  const auto root = fs::current_path();
  for (int n : {1000, 10000, 50000}) {
    std::cout << "n=" << n << std::endl;
    const auto dbPath = root / ("cat_costs_" + std::to_string(n) + ".db");
    if (fs::exists(dbPath)) throw std::runtime_error("use an empty working directory");
    ChartRepository charts(dbPath);
    auto session = charts.OpenSession();
    if (!session) return 2;
    sqlite3 *db = nullptr;
    if (sqlite3_open(dbPath.c_str(), &db) != SQLITE_OK) return 3;
    auto exec = [&](const std::string &sql) {
      if (sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr) != SQLITE_OK)
        throw std::runtime_error(sqlite3_errmsg(db));
    };
    exec("WITH RECURSIVE seq(n) AS (VALUES(1) UNION ALL SELECT n+1 FROM seq WHERE n<" +
         std::to_string(n) + ") INSERT INTO chart_meta(path, folder, title, subtitle, artist, "
         "sub_artist, genre, md5, sha256, keys, total_notes) SELECT "
         "printf('/virtual/other/%d/song.bms',n), printf('/virtual/other/%d',n), printf('Title %d',n), "
         "'','','','', printf('%032x',n),printf('%064x',n),7,100 FROM seq;"
         "INSERT INTO folder(path) SELECT folder FROM chart_meta;");
    auto one = root / "remove";
    bms_parser::ChartMeta m;
    m.BmsPath = one / "song.bms"; m.Folder = one;
    m.MD5.assign(32,'f'); m.SHA256.assign(64,'a'); m.Title = "Target"; m.TotalNotes = 100;
    if (!session->InsertEntry(one) || !session->InsertChartMeta(m) || !session->SetFavorite(m, true))
      throw std::runtime_error("setup");
    measure("count-favorite", [&] { return session->CountFavoriteCharts(); });
    measure("rank-favorite", [&] { return session->LoadFavoriteClearRanks({}).ranks[1]; });
    std::vector<ChartFolderScanNode> folders{{.path = one}};
    std::vector<fs::path> roots{one};
    auto batch = session->BeginScanBatch();
    measure("sync-one", [&] { return batch->SynchronizeFolders(folders, roots); });
    if (!batch->Commit()) return 4;
    batch.reset();
    ChartSelectorQuery q{.recursiveFolder = "/virtual/other", .sortId = "DURATION",
                         .best = std::make_shared<const ScoreBestCache>()};
    measure("duration-resolve", [&] { return session->ResolveChartSelectorQuery(q); });
    measure("duration-page-1", [&] { return session->SelectChartSelectorPage(q, 0, 128).size(); });
    measure("duration-page-2", [&] { return session->SelectChartSelectorPage(q, 128, 128).size(); });
    q.sortId = "SCORE";
    measure("score-page", [&] { return session->SelectChartSelectorPage(q, 0, 128).size(); });
    measure("remove-one", [&] {
      int removed = 0;
      if (!session->DeleteEntryAndChartMetaInDirectory(one, removed)) throw std::runtime_error("delete");
      return removed;
    });
    std::cout << "folders remaining=" << session->SelectFolderRecords().size() << '\n';
    sqlite3_close(db);
  }
}
