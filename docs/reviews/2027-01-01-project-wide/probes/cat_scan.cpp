#include "ChartLibraryScanner.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
namespace fs = std::filesystem;

int main() {
  const auto root = fs::current_path() / "cat_scan";
  if (!fs::create_directory(root)) throw std::runtime_error("use a clean working directory");
  const auto older = root / "older";
  const auto added = root / "added";
  fs::create_directories(older);
  fs::create_directories(added);
  const auto song = older / "song.bms";
  auto write = [](const fs::path &path, std::string_view title) {
    std::ofstream(path) << "#PLAYER 1\n#TITLE " << title
        << "\n#ARTIST Test\n#BPM 120\n#WAV01 sample.wav\n#00111:01\n";
  };
  ChartRepository repository(root / "library.db");
  auto session = repository.OpenSession();
  if (!session || !session->InsertEntry(older)) throw std::runtime_error("DB setup failed");
  ChartLibraryScanner scanner;
  auto report = [&](const char *event, const ChartScanResult &scan) {
    const auto rows = session->SelectChartMetaByPaths(std::array{song});
    std::cout << event << " completed=" << scan.completed << " committed=" << scan.committed
              << " changes=" << scan.changedCount << " count=" << session->CountAllChartMeta();
    for (const auto &r : rows.records) {
      std::cout << " title=" << r.meta.Title << " hash=" << r.meta.SHA256.substr(0, 8)
                << " preview=" << r.meta.Preview << " readme=" << r.hasDocument;
    }
    std::cout << '\n';
  };
  write(song, "Initial");
  report("initial", scanner.ScanWithResult(*session, {older}));
  write(song, "Replacement with more characters");
  std::ofstream(older / "preview.ogg") << "test";
  std::ofstream(older / "notes.txt") << "test";
  report("refresh", scanner.ScanWithResult(*session, {older}));
  report("scoped", scanner.ScanScopedWithResult(*session, {older}));
  std::ofstream(song) << "#TITLE Has no notes\n";
  report("scoped invalid", scanner.ScanScopedWithResult(*session, {older}));
  fs::rename(older, root / "unmounted");
  if (!session->InsertEntry(added)) throw std::runtime_error("failed to add entry");
  write(added / "new.bms", "New");
  report("new folder", scanner.ScanWithResult(*session, {added}));
  fs::rename(root / "unmounted", older);
  write(song, "Valid again");
  report("both", scanner.ScanWithResult(*session, {older, added}));
  fs::rename(older, root / "unmounted");
  if (!session->ClearChartMeta()) throw std::runtime_error("clear failed");
  report("rebuild", scanner.ScanWithResult(*session, {added, older}));
}
