"""Interrupt an archive scan before and after a v18 chart DB upgrade."""
from review_probe import ROOT, run_probe


MAIN = r"""
void simulateV18(const std::filesystem::path &dbPath) {
  // Use the same upgrade boundary as testRefreshDetectsReplacementAndRevalidatesParserGeneration.
  sqlite3 *db = nullptr;
  assert(sqlite3_open(dbPath.string().c_str(), &db) == SQLITE_OK);
  assert(sqlite3_exec(db,
      "ALTER TABLE chart_meta DROP COLUMN parser_generation;"
      "ALTER TABLE chart_meta DROP COLUMN source_file_size;"
      "ALTER TABLE chart_meta DROP COLUMN source_mtime_ns;"
      "ALTER TABLE chart_meta DROP COLUMN source_change_ns;"
      "ALTER TABLE chart_meta DROP COLUMN explicit_preview;"
      "PRAGMA user_version=18;", nullptr, nullptr, nullptr) == SQLITE_OK);
  assert(sqlite3_close(db) == SQLITE_OK);
}

void missingBeforeUpgrade(bool mixed) {
  TempDirectory tmp;
  const auto db = tmp.path() / "chart.db";
  const auto root = tmp.path() / "library";
  std::vector<std::pair<std::string, std::string>> files{
      {"bom.bms", "\xef\xbb\xbf#BPM 120\n#00011:01\n"}};
  if (mixed) files.emplace_back("known.bms", chartText("Other"));
  writeZip(root / "bom.zip", files);
  ChartLibraryScanner scanner;
  {
    TestChartRepository repo(db);
    auto session = repo.OpenSession();
    assert(session && scanner.ScanWithResult(*session, {root}).completed);
    assert(session->CountAllChartMeta() == 1 + int(mixed));
  }
  // Recreate the recognition-v2 cache that predated support for the BOM header.
  simulateV18(db);
  sqlite3 *old = nullptr;
  assert(sqlite3_open(db.string().c_str(), &old) == SQLITE_OK);
  assert(sqlite3_exec(old, "DELETE FROM chart_meta WHERE path LIKE '%bom.bms';"
                           "UPDATE archive_scan_cache SET chart_count=chart_count-1, recognition_version=2;",
                      nullptr, nullptr, nullptr) == SQLITE_OK);
  assert(sqlite3_close(old) == SQLITE_OK);
  TestChartRepository repo(db);
  auto session = repo.OpenSession();
  assert(session && session->CountAllChartMeta() == int(mixed));
  for (int pass = 0; pass < 2; ++pass) assert(scanner.ScanWithResult(*session, {root}).completed);
  const int seen = session->CountAllChartMeta();
  const bool live = seen != 0 || session->CountSolidArchives() != 0;
  const auto result = live ? scanner.RebuildWithResult(*session, {root})
                           : scanner.ScanWithResult(*session, {root});
  assert(result.completed);
  std::cout << "bom mixed=" << mixed << " afterRefresh=" << seen
            << " afterRebuild=" << session->CountAllChartMeta()
            << " expected=" << 1 + int(mixed) << std::endl;
}

void replaceZip(bool empty) {
  TempDirectory tmp;
  const auto root = tmp.path() / "library";
  const auto path = writeZip(root / "pack.zip",
                             {{empty ? "old.txt" : "old.bms", chartText("Old")}});
  const auto size = std::filesystem::file_size(path);
  const auto stamp = std::filesystem::last_write_time(path);
  TestChartRepository repo(tmp.path() / "chart.db");
  auto session = repo.OpenSession();
  assert(session);
  ChartLibraryScanner scanner;
  auto show = [&](const char *step) {
    const auto info = session->LoadScanSnapshot();
    std::cout << "empty=" << empty << " step=" << step << " count=" << info.charts.size()
              << " cache=" << (info.archiveCache.empty() ? -1 : int(info.archiveCache[0].chartCount));
    for (const auto &meta : info.charts) std::cout << " " << meta.Title;
    std::cout << std::endl;
  };
  assert(scanner.ScanWithResult(*session, {root}).completed);
  show("before");
  const auto replacement = writeZip(tmp.path() / "swap.zip", {{"new.bms", chartText("New")}});
  std::filesystem::rename(replacement, path);
  std::filesystem::last_write_time(path, stamp);
  assert(size == std::filesystem::file_size(path) && stamp == std::filesystem::last_write_time(path));
  // Same choice as ChartLibraryOperations on an explicit rebuild request.
  const bool live = session->CountAllChartMeta() != 0 || session->CountSolidArchives() != 0;
  const auto result = live ? scanner.RebuildWithResult(*session, {root})
                           : scanner.ScanWithResult(*session, {root});
  assert(result.completed);
  show("rebuild");
  assert(scanner.ScanWithResult(*session, {root}).completed);
  show("refresh");
  assert(scanner.RebuildWithResult(*session, {root}).completed);
  show("forced");
}

void lateReadError() {
  TempDirectory tmp;
  const auto root = tmp.path() / "library";
  const auto db = tmp.path() / "chart.db";
  std::vector<std::pair<std::string, std::string>> files;
  for (int i = 0; i < 16; ++i)
    files.emplace_back("first/chart-" + std::to_string(i) + ".bms",
                       chartText("First " + std::to_string(i)) + std::string(65536, ' '));
  const auto a = writeZip(root / "a.zip", files);
  const auto b = writeZip(root / "b.zip", files);
  const auto copy = tmp.path() / "backup";
  const auto timestamp = std::filesystem::last_write_time(a);
  std::filesystem::copy_file(a, copy);
  assert(parallel_worker_count(32) > 1);
  ChartLibraryScanner scanner;
  {
    TestChartRepository repo(db);
    auto session = repo.OpenSession();
    assert(session && scanner.ScanWithResult(*session, {a, b}).completed);
    assert(session->CountAllChartMeta() == 32);
  }
  simulateV18(db);
  TestChartRepository repo(db);
  auto session = repo.OpenSession();
  assert(session && session->CountAllChartMeta() == 32);
  std::atomic<int> progress{0};
  StreamingEntryGate gate(a, "first/chart-12.bms");
  ChartScanResult outcome;
  std::thread scan([&] { outcome = scanner.ScanWithResult(*session, {a, b}, nullptr,
      [&](const ChartScanProgress &step) {
        if (step.stage == ChartScanProgressStage::ParsingCharts) progress.store(step.current);
      }); });
  const bool held = gate.waitUntilHeld();
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (held && progress.load() < 11 && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  const bool written = held && progress.load() >= 11 &&
                       waitForArchiveLog(a, "Inserting streamed DB chart batch:");
  // Interrupt I/O on this generated archive only. No user data or application files.
  if (written) std::filesystem::resize_file(a, 0);
  gate.release();
  scan.join();
  std::cout << "late read held=" << held << " first batch=" << written
            << " progress=" << progress.load() << " completed=" << outcome.completed
            << " committed=" << outcome.committed << " count=" << session->CountAllChartMeta() << std::endl;
  assert(written);
  std::filesystem::copy_file(copy, a, std::filesystem::copy_options::overwrite_existing);
  std::filesystem::last_write_time(a, timestamp);
  assert(scanner.ScanWithResult(*session, {a, b}).completed);
  std::cout << "late read after restore count=" << session->CountAllChartMeta() << std::endl;
}

int main() {
  missingBeforeUpgrade(false);
  missingBeforeUpgrade(true);
  lateReadError();
  replaceZip(false);
  replaceZip(true);
  for (bool upgrade : {false, true}) {
    for (bool interrupt : {false, true}) {
      TempDirectory temporary;
      const auto db = temporary.path() / "chart.db";
      const auto root = temporary.path() / "library";
      std::vector<std::pair<std::string, std::string>> files;
      for (int i = 0; i < 105; ++i)
        files.emplace_back("track-" + std::to_string(i) + ".bms",
                           chartText("Song " + std::to_string(i)));
      const auto archive = writeZip(root / "tracks.zip", files);
      auto show = [&](auto &session, const char *step) {
        const auto info = session->LoadScanSnapshot();
        std::cout << "upgrade=" << upgrade << " stop=" << interrupt
                  << " step=" << step << " count=" << session->CountAllChartMeta()
                  << " sub=" << (info.checkpoint ? int(info.checkpoint->subIndex) : -1)
                  << " cache=" << (info.archiveCache.empty() ? -1 : int(info.archiveCache[0].chartCount))
                  << std::endl;
      };
      ChartLibraryScanner scanner;
      {
        TestChartRepository repo(db);
        auto session = repo.OpenSession();
        assert(session);
        std::stop_source stop;
        const auto token = stop.get_token();
        int current = 0;
        (void)scanner.Scan(*session, {archive}, &token, [&](const ChartScanProgress &progress) {
          if (progress.stage == ChartScanProgressStage::ParsingCharts) current = progress.current;
        }, nullptr, [&]() -> std::uint64_t { return current >= 99 ? 1 : 0; },
        [&](std::uint64_t) { stop.request_stop(); });
        show(session, "first");
        assert(session->CountAllChartMeta() == 100);
        assert(session->LoadScanSnapshot().checkpoint->subIndex == 100);
      }
      if (upgrade) simulateV18(db);
      TestChartRepository repo(db);
      auto session = repo.OpenSession();
      assert(session);
      if (interrupt) {
        std::stop_source stop;
        const auto token = stop.get_token();
        (void)scanner.Scan(*session, {archive}, &token, [&](const ChartScanProgress &progress) {
          if (progress.stage == ChartScanProgressStage::ReadingArchive) stop.request_stop();
        });
        assert(stop.stop_requested());
        show(session, "second");
      }
      for (auto step : {"finish", "refresh"}) {
        const auto result = scanner.ScanWithResult(*session, {archive});
        show(session, step);
        assert(result.completed);
      }
      if (upgrade && interrupt) {
        assert(scanner.RebuildWithResult(*session, {archive}).completed);
        show(session, "rebuild");
      }
    }
  }
}
"""
unit = "tests/chart_library_scanner_tests.cpp"
fixture = (ROOT / unit).read_text().split("int main(int argc, char **argv) {")[0]
run_probe("chart_library_scanner_tests", unit, fixture + MAIN)
