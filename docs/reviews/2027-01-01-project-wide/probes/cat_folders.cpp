#include "ChartLibraryScanner.h"
#include "music_select/MusicSelectRepositoryProjection.h"
#include "repositories/SqliteRAII.h"
#include <filesystem>
#include <iostream>
#include <stdexcept>
namespace fs = std::filesystem;

static sqlite3 *conn;
static long long folders, raw, steps;
static int trace(unsigned event, void *, void *statement, void *) {
  auto *s = static_cast<sqlite3_stmt *>(statement);
  if (!s || !sqlite3_sql(s)) return 0;
  std::string_view sql = sqlite3_sql(s);
  if (event == SQLITE_TRACE_PROFILE) steps += sqlite3_stmt_status(s, SQLITE_STMTSTATUS_VM_STEP, 1);
  if (event == SQLITE_TRACE_ROW) {
    if (sql.starts_with("SELECT path, date, adddate FROM folder")) ++folders;
    if (sql.starts_with("SELECT DISTINCT cm.folder, 0")) ++raw;
  }
  return 0;
}
static int install(sqlite3 *db, char **, const sqlite3_api_routines *) {
  conn = db;
  return sqlite3_trace_v2(db, SQLITE_TRACE_PROFILE | SQLITE_TRACE_ROW, trace, nullptr);
}
static void check(bool ok) {
  if (!ok) throw std::runtime_error("fixture setup");
}
int main() {
  check(sqlite3_auto_extension(reinterpret_cast<void(*)()>(install)) == SQLITE_OK);
  const auto cwd = fs::current_path();
  for (int n : {1000, 10000, 50000}) {
    const auto dir = cwd / ("cat_folders_" + std::to_string(n));
    const auto root = dir / "songs", kept = dir / "keep";
    check(fs::create_directory(dir) && fs::create_directory(root) && fs::create_directory(kept));
    ChartRepository repo(dir / "test.db");
    auto session = repo.OpenSession();
    check(session.has_value() && session->InsertEntry(root) && session->InsertEntry(kept));
    auto exec = [&](const std::string &sql) {
      if (sqlite3_exec(conn, sql.c_str(), nullptr, nullptr, nullptr) != SQLITE_OK)
        throw std::runtime_error(sqlite3_errmsg(conn));
    };
    const auto rows = "WITH RECURSIVE seq(n) AS (VALUES(1) UNION ALL SELECT n+1 FROM seq WHERE n<" +
                      std::to_string(n) + ") ";
    exec(rows + "INSERT INTO chart_meta(path,folder,title,md5,sha256,total_notes) SELECT printf('" +
         root.string() + "/%d/song.bms',n), printf('" + root.string() + "/%d',n),"
         "'Demo',printf('%032x',n),printf('%064x',n),100 FROM seq;"
         "INSERT INTO folder(path) SELECT folder FROM chart_meta;");
    for (int pass : {1, 2}) {
      folders = raw = steps = 0;
      const auto metadata = MusicSelectRepositoryProjection::loadMetadata(*session, 1);
      const auto list = MusicSelectRepositoryProjection{}.projectRoot(metadata, {}, repo.GetLibraryRevision());
      std::cout << "n=" << n << " pass=" << pass << " folderRows=" << folders << " rawRows=" << raw
                << " metadata=" << metadata.folders.size() << " menu=" << list.root.size()
                << " vm=" << steps << std::endl;
    }
    int deleted = -1;
    check(session->DeleteEntryAndChartMetaInDirectory(root, deleted));
    ChartLibraryScanner scanner;
    const auto result = scanner.ScanWithResult(*session, {kept});
    check(result.completed);
    auto after = MusicSelectRepositoryProjection::loadMetadata(*session, 1);
    int stale = 0;
    for (auto &f : after.folders) if (fs::path(f.path).parent_path() == root) ++stale;
    std::cout << "after refresh deleted=" << deleted << " charts=" << session->CountAllChartMeta()
              << " staleFolders=" << stale << " entries=" << after.entries.size() << std::endl;
  }
}
