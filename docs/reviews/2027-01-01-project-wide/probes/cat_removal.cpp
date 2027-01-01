#include "repositories/ChartRepository.h"
#include "repositories/SqliteRAII.h"
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace fs = std::filesystem;
static sqlite3 *connection;
static int install(sqlite3 *db, char **, const sqlite3_api_routines *) {
  connection = db;
  return SQLITE_OK;
}
static int deny(void *mode, int action, const char *table, const char *column, const char *, const char *) {
  const int choice = *static_cast<int *>(mode);
  if (choice == 1 && action == SQLITE_READ && table && column &&
      std::string_view(table) == "chart_meta" && std::string_view(column) == "artist") return SQLITE_DENY;
  if (choice == 2 && action == SQLITE_DELETE && table && std::string_view(table) == "folder")
    return SQLITE_DENY;
  if (choice == 3 && action == SQLITE_DELETE && table && std::string_view(table) == "archive_scan_cache")
    return SQLITE_DENY;
  return SQLITE_OK;
}
struct Snapshot {
  ChartRepository &repo;
  ChartRepository::Session &reader;
};
static int beforeCommit(void *data) {
  auto &s = *static_cast<Snapshot *>(data);
  std::cout << "inside commit revision=" << s.repo.GetLibraryRevision()
            << " reader=" << s.reader.CountAllChartMeta() << std::endl;
  return 0;
}
static void check(bool valid) {
  if (!valid) throw std::runtime_error("fixture setup");
}
int main() {
  check(sqlite3_auto_extension(reinterpret_cast<void(*)()>(install)) == SQLITE_OK);
  const auto root = fs::current_path();
  for (int mode : {1, 2, 3, 4, 5}) {
    const auto path = root / ("cat_removal_" + std::to_string(mode) + ".db");
    check(!fs::exists(path));
    ChartRepository charts(path);
    auto reader = charts.OpenSession();
    auto writer = charts.OpenSession();
    check(reader && writer);
    auto *db = connection;
    bms_parser::ChartMeta m;
    m.Folder = root / "test";
    m.BmsPath = m.Folder / "song.bms";
    m.Title = "Song"; m.MD5.assign(32, '1'); m.SHA256.assign(64, 'a'); m.TotalNotes = 1;
    check(writer->InsertEntry(m.Folder) && writer->InsertChartMeta(m));
    if (mode == 3 || mode == 4) {
      const auto sql = "INSERT INTO archive_scan_cache(path,chart_count) VALUES('" +
                       (m.Folder / "empty.zip").string() + "',0)";
      check(sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK);
    }
    std::cout << "mode=" << mode << " before revision=" << charts.GetLibraryRevision()
              << " reader=" << reader->CountAllChartMeta() << std::endl;
    Snapshot snapshot{charts, *reader};
    if (mode == 5) sqlite3_commit_hook(db, beforeCommit, &snapshot);
    check(sqlite3_set_authorizer(db, deny, &mode) == SQLITE_OK);
    int removed = -1;
    bool ok = mode == 2 ? writer->ClearChartMeta()
                        : writer->DeleteEntryAndChartMetaInDirectory(m.Folder, removed);
    check(sqlite3_set_authorizer(db, nullptr, nullptr) == SQLITE_OK);
    sqlite3_commit_hook(db, nullptr, nullptr);
    sqlite3_stmt *stmt = nullptr;
    check(sqlite3_prepare_v2(db, "SELECT count(*) FROM archive_scan_cache", -1, &stmt, nullptr) == SQLITE_OK);
    check(sqlite3_step(stmt) == SQLITE_ROW);
    std::cout << "mode=" << mode << " result=" << ok << " removed=" << removed
              << " entries=" << reader->SelectAllEntries().size()
              << " after revision=" << charts.GetLibraryRevision()
              << " reader=" << reader->CountAllChartMeta()
              << " caches=" << sqlite3_column_int(stmt, 0) << std::endl;
    sqlite3_finalize(stmt);
  }
}
