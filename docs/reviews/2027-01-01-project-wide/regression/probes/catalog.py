"""Scan a moved root, unlist a different root and run the chart selection expressions."""
from review_probe import ROOT, original, run_probe


unit = "tests/chart_library_scanner_tests.cpp"
fixture = (ROOT / unit).read_text().split("int main(int argc, char **argv) {")[0]
old = original("src/repositories/ChartSqlExpressions.h").removeprefix("#pragma once")
old = old.replace("asobmshow::chart_sql", "old_chart_sql")
driver = fixture + "\n" + old + r"""
#include "repositories/ChartSqlExpressions.h"
namespace current = asobmshow::chart_sql;

std::string scalar(sqlite3 *db, const std::string &query) {
  sqlite3_stmt *stmt = nullptr;
  assert(sqlite3_prepare_v2(db, query.c_str(), -1, &stmt, nullptr) == SQLITE_OK);
  assert(sqlite3_step(stmt) == SQLITE_ROW);
  auto *raw = sqlite3_column_text(stmt, 0);
  std::string result = raw ? reinterpret_cast<const char *>(raw) : "(null)";
  assert(sqlite3_finalize(stmt) == SQLITE_OK);
  return result;
}

int main() {
  TempDirectory tmp;
  const auto db = tmp.path() / "chart.db";
  TestChartRepository repo(db);
  auto session = repo.OpenSession();
  ChartLibraryScanner scanner;
  const auto a = tmp.path() / "A";
  const auto z = tmp.path() / "Z";
  const auto file = writeChart(a, "one", "One");
  assert(session && session->InsertEntry(a));
  assert(scanner.ScanWithResult(*session, {a}).completed && session->CountAllChartMeta() == 1);
  sqlite3 *read = nullptr;
  assert(sqlite3_open_v2(db.string().c_str(), &read, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK);
  for (const std::string md5 : {"''", "md5", "'-'", "'0'", "lower(hex(zeroblob(16)))"}) {
    const auto suffix = " FROM (SELECT sha256, " + md5 + " AS md5 FROM chart_meta) x";
    const auto installed = [&](const std::string &expr) {
      return scalar(read, "SELECT " + expr + suffix) != "(null)";
    };
    std::cout << "pair " << md5 << " old=" << installed(old_chart_sql::matchedChartPathSubquery("x"))
              << " new=" << installed(current::matchedChartPathSubquery("x")) << std::endl;
  }
  // Supply the resolved root directly. No Apple bookmark APIs run in this test.
  std::filesystem::rename(a, z);
  for (int i = 1; i <= 2; ++i) {
    assert(scanner.RebuildWithResult(*session, {z}).completed);
    const auto selected = scalar(read, "SELECT cm.path FROM chart_meta cm WHERE " +
                                      current::preferredChartPredicate("cm"));
    const auto match = scalar(read, "SELECT " + current::matchedChartPathSubquery("x") +
                                    " FROM chart_meta x");
    std::cout << "move pass=" << i << " rows=" << session->CountAllChartMeta()
              << " preferredOld=" << (selected == file.string())
              << " tableOld=" << (match == file.string()) << std::endl;
  }
  const auto removed = tmp.path() / "removed";
  std::filesystem::create_directory(removed);
  assert(session->InsertEntry(removed));
  {
    auto batch = session->BeginScanBatch();
    assert(batch && batch->CommitLibraryRefresh(std::array{removed / "unread.zip"}));
  }
  int count = -1;
  assert(session->DeleteEntryAndChartMetaInDirectory(removed, count));
  const auto pending = [&] { return scalar(read, "SELECT COUNT(*) FROM chart_scan_pending"); };
  std::cout << "removed pending=" << pending() << std::endl;
  {
    auto batch = session->BeginScanBatch();
    assert(batch && batch->CommitLibraryRefresh());
  }
  std::cout << "after full refresh pending=" << pending() << std::endl;
  sqlite3_close(read);
}
"""
run_probe("chart_library_scanner_tests", unit, driver)
