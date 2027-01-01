#include "DifficultyTableImporter.h"
#include "repositories/SqliteRAII.h"
#include "music_select/MusicSelectRepositoryProjection.h"
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;
static int inserts, selects;
static sqlite3 *current;
static int authorize(void *, int action, const char *table, const char *, const char *, const char *) {
  if (action == SQLITE_INSERT && table && std::string_view(table) == "difficulty_table_entries")
    ++inserts;
  return SQLITE_OK;
}
static int trace(unsigned, void *, void *statement, void *) {
  auto *s = static_cast<sqlite3_stmt *>(statement);
  if (s && sqlite3_sql(s) && sqlite3_stmt_readonly(s)) ++selects;
  return 0;
}
static int install(sqlite3 *db, char **, const sqlite3_api_routines *) {
  current = db;
  sqlite3_set_authorizer(db, authorize, nullptr);
  return sqlite3_trace_v2(db, SQLITE_TRACE_PROFILE, trace, nullptr);
}
static void check(bool ok) {
  if (!ok) throw std::runtime_error("fixture setup");
}
static void makeTable(const fs::path &file, int count) {
  std::ofstream out(file);
  out << R"({"header":{"name":"Demo","symbol":"*","course":[)";
  for (int i = 1; i <= count; ++i) {
    if (i > 1) out << ",";
    out << R"({"name":"Group *)" << i << R"(","md5":[")"
        << std::setw(32) << std::setfill('0') << i << R"("]})";
  }
  out << R"(]},"data":[)";
  for (int i = 1; i <= 1000; ++i) {
    if (i > 1) out << ",";
    out << R"({"title":"Song","level":"1","md5":")"
        << std::setw(32) << std::setfill('0') << i << R"("})";
  }
  out << "]}";
  check(out.good());
}
int main() {
  check(sqlite3_auto_extension(reinterpret_cast<void(*)()>(install)) == SQLITE_OK);
  const auto root = fs::current_path();
  for (int n : {1, 10, 100}) {
    const auto path = root / ("cat_table_costs_" + std::to_string(n) + ".db");
    const auto folder = root / ("demo_tables_" + std::to_string(n));
    check(!fs::exists(path) && fs::create_directory(folder));
    makeTable(folder / "demo.json", n);
    ChartRepository repo(path);
    auto session = repo.OpenSession();
    check(session.has_value());
    DifficultyTableImporter importer([](const std::string &, std::string *) -> std::optional<std::string> {
      throw std::runtime_error("unexpected fetch");
    });
    for (int pass : {1, 2}) {
      inserts = 0;
      const auto revision = repo.GetLibraryRevision();
      const auto before = sqlite3_total_changes64(current);
      int imported = importer.ImportFromDirectory(*session, folder);
      std::cout << "courses=" << n << " pass=" << pass << " imported=" << imported
                << " changed=" << sqlite3_total_changes64(current) - before
                << " revisionDelta=" << repo.GetLibraryRevision() - revision
                << " prepareInserts=" << inserts << std::endl;
      check(imported == 1);
    }
    auto tableId = session->SelectDifficultyTables().at(0).id;
    selects = 0;
    const auto data = MusicSelectRepositoryProjection::loadTableMetadata(*session, tableId, 1);
    check(data.has_value());
    std::cout << "loaded=" << data->courses.size() << " readQueries=" << selects << std::endl;
  }
}
