#include "../src/ArchiveRAII.h"
#include "../src/ArchiveFile.h"
#include "../src/archive/ArchiveSourceAccess.h"
#include "../src/ChartLibraryScanner.h"
#include "../src/PlayOptionUtils.h"
#include "../src/Utils.h"
#include "../src/repositories/ChartRepository.h"
#include "../src/repositories/ChartStorageIdentity.h"
#include "../src/sqlite3.h"
#include "../src/targets.h"
#include "fixtures/archive/mixed_encryption_zip.h"
#include "fixtures/parser/pms_scan_baseline.h"

#include <archive_entry.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
#if defined(__APPLE__) && TARGET_OS_OSX
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

class TempDirectory {
public:
  TempDirectory() {
    static std::atomic<unsigned long long> sequence{0};
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    path_ = std::filesystem::temp_directory_path() /
            ("asobmashow-chart-scanner-" + std::to_string(nonce) + "-" +
             std::to_string(sequence.fetch_add(1)));
    std::filesystem::create_directories(path_);
  }

  ~TempDirectory() {
    std::error_code ignored;
    std::filesystem::remove_all(path_, ignored);
  }

  const std::filesystem::path &path() const { return path_; }

private:
  std::filesystem::path path_;
};

class TestChartRepository : public ChartRepository {
public:
  explicit TestChartRepository(std::filesystem::path databasePath)
      : ChartRepository(std::move(databasePath)) {
    static std::atomic<unsigned long long> sequence{0};
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    cacheDirectory_ = std::filesystem::temp_directory_path() /
                      ("asobmashow-chart-index-cache-" +
                       std::to_string(nonce) + "-" +
                       std::to_string(sequence.fetch_add(1)));
    std::error_code ignored;
    std::filesystem::create_directories(cacheDirectory_, ignored);
    archive_file::setArchiveIndexCacheDirectory(cacheDirectory_);
  }

  ~TestChartRepository() {
    std::error_code ignored;
    std::filesystem::remove_all(cacheDirectory_, ignored);
  }

private:
  std::filesystem::path cacheDirectory_;
};

void setMetadataRebuildRequired(const std::filesystem::path &databasePath,
                                bool required) {
  sqlite3 *database = nullptr;
  assert(sqlite3_open(databasePath.string().c_str(), &database) == SQLITE_OK);
  const std::string query =
      "INSERT INTO chart_meta_rebuild_state (id, required, updated_at) "
      "VALUES (1, " +
      std::string(required ? "1" : "0") +
      ", CURRENT_TIMESTAMP) ON CONFLICT(id) DO UPDATE SET required = " +
      std::string(required ? "1" : "0") +
      ", updated_at = CURRENT_TIMESTAMP";
  assert(sqlite3_exec(database, query.c_str(), nullptr, nullptr, nullptr) ==
         SQLITE_OK);
  assert(sqlite3_close(database) == SQLITE_OK);
}

bool metadataRebuildRequired(const std::filesystem::path &databasePath) {
  sqlite3 *database = nullptr;
  assert(sqlite3_open(databasePath.string().c_str(), &database) == SQLITE_OK);
  sqlite3_stmt *statement = nullptr;
  assert(sqlite3_prepare_v2(
             database,
             "SELECT required FROM chart_meta_rebuild_state WHERE id = 1", -1,
             &statement, nullptr) == SQLITE_OK);
  assert(sqlite3_step(statement) == SQLITE_ROW);
  const bool required = sqlite3_column_int(statement, 0) != 0;
  assert(sqlite3_finalize(statement) == SQLITE_OK);
  assert(sqlite3_close(database) == SQLITE_OK);
  return required;
}

struct StoredChartColumns {
  bool exists = false;
  int sourcePriority = 0;
  std::int64_t sourceArchiveSize = 0;
};

StoredChartColumns readStoredChartColumns(
    const std::filesystem::path &databasePath,
    const std::filesystem::path &chartPath) {
  sqlite3 *database = nullptr;
  assert(sqlite3_open(databasePath.string().c_str(), &database) == SQLITE_OK);
  sqlite3_stmt *statement = nullptr;
  assert(sqlite3_prepare_v2(
             database,
             "SELECT path, source_priority, source_archive_size "
             "FROM chart_meta WHERE path = ?",
             -1, &statement, nullptr) == SQLITE_OK);
  const std::string storedPath =
      chart_storage_identity::StoredPathText(chartPath);
  assert(sqlite3_bind_text(statement, 1, storedPath.c_str(),
                           static_cast<int>(storedPath.size()),
                           SQLITE_TRANSIENT) == SQLITE_OK);
  StoredChartColumns result;
  if (sqlite3_step(statement) == SQLITE_ROW) {
    result.exists = true;
    result.sourcePriority = sqlite3_column_int(statement, 1);
    result.sourceArchiveSize = sqlite3_column_int64(statement, 2);
  }
  assert(sqlite3_finalize(statement) == SQLITE_OK);
  assert(sqlite3_close(database) == SQLITE_OK);
  return result;
}

void seedFolderRecord(const std::filesystem::path &databasePath,
                      const std::filesystem::path &folder,
                      std::int64_t dateSeconds,
                      std::int64_t addDateSeconds) {
  sqlite3 *database = nullptr;
  assert(sqlite3_open(databasePath.string().c_str(), &database) == SQLITE_OK);
  sqlite3_stmt *statement = nullptr;
  assert(sqlite3_prepare_v2(
             database,
             "INSERT INTO folder(path, date, adddate) VALUES(?, ?, ?)", -1,
             &statement, nullptr) == SQLITE_OK);
  const std::string path = folder.string();
  assert(sqlite3_bind_text(statement, 1, path.c_str(),
                           static_cast<int>(path.size()), SQLITE_TRANSIENT) ==
         SQLITE_OK);
  assert(sqlite3_bind_int64(statement, 2, dateSeconds) == SQLITE_OK);
  assert(sqlite3_bind_int64(statement, 3, addDateSeconds) == SQLITE_OK);
  assert(sqlite3_step(statement) == SQLITE_DONE);
  assert(sqlite3_finalize(statement) == SQLITE_OK);
  assert(sqlite3_close(database) == SQLITE_OK);
}

void setFolderAddDate(const std::filesystem::path &databasePath,
                      const std::filesystem::path &folder,
                      std::int64_t addDateSeconds) {
  sqlite3 *database = nullptr;
  assert(sqlite3_open(databasePath.string().c_str(), &database) == SQLITE_OK);
  sqlite3_stmt *statement = nullptr;
  assert(sqlite3_prepare_v2(
             database, "UPDATE folder SET adddate = ? WHERE path = ?", -1,
             &statement, nullptr) == SQLITE_OK);
  assert(sqlite3_bind_int64(statement, 1, addDateSeconds) == SQLITE_OK);
  const std::string path = folder.string();
  assert(sqlite3_bind_text(statement, 2, path.c_str(),
                           static_cast<int>(path.size()), SQLITE_TRANSIENT) ==
         SQLITE_OK);
  assert(sqlite3_step(statement) == SQLITE_DONE);
  assert(sqlite3_changes(database) == 1);
  assert(sqlite3_finalize(statement) == SQLITE_OK);
  assert(sqlite3_close(database) == SQLITE_OK);
}

using ArchiveEntryHandle =
    std::unique_ptr<archive_entry, decltype(&archive_entry_free)>;

std::string chartText(const std::string &title) {
  return "#PLAYER 1\n"
         "#GENRE Test\n"
         "#TITLE " +
         title +
         "\n#ARTIST AsoBMaShow Test\n"
         "#BPM 120\n"
         "#PLAYLEVEL 1\n"
         "#RANK 2\n"
         "#TOTAL 100\n"
         "#WAV01 sample.wav\n"
         "#00111:01\n";
}

std::filesystem::path writeChart(const std::filesystem::path &root,
                                 const std::string &name,
                                 const std::string &title) {
  std::filesystem::create_directories(root);
  const auto chartPath = root / (name + ".bms");
  {
    std::ofstream chart(chartPath);
    chart << chartText(title);
  }
  {
    std::ofstream audio(root / "sample.wav", std::ios::binary);
  }
  return chartPath;
}

std::filesystem::path
writeZip(const std::filesystem::path &path,
         const std::vector<std::pair<std::string, std::string>> &files,
         bool encrypted = false) {
  std::filesystem::create_directories(path.parent_path());
  auto writer = makeArchiveWriteHandle();
  assert(writer);
  assert(archive_write_set_format_zip(writer.get()) == ARCHIVE_OK);
  assert(archive_write_set_options(writer.get(), "zip:compression=store") ==
         ARCHIVE_OK);
  if (encrypted) {
    assert(archive_write_set_options(writer.get(), "zip:encryption=zipcrypt") ==
           ARCHIVE_OK);
    assert(archive_write_set_passphrase(writer.get(), "scanner-test") == ARCHIVE_OK);
  }
  assert(archive_write_open_filename(writer.get(), path.string().c_str()) ==
         ARCHIVE_OK);

  for (const auto &[entryPath, contents] : files) {
    ArchiveEntryHandle entry(archive_entry_new(), archive_entry_free);
    assert(entry);
    archive_entry_set_pathname(entry.get(), entryPath.c_str());
    archive_entry_set_filetype(entry.get(), AE_IFREG);
    archive_entry_set_perm(entry.get(), 0644);
    archive_entry_set_size(entry.get(),
                           static_cast<la_int64_t>(contents.size()));
    assert(archive_write_header(writer.get(), entry.get()) == ARCHIVE_OK);
    assert(archive_write_data(writer.get(), contents.data(), contents.size()) ==
           static_cast<la_ssize_t>(contents.size()));
    assert(archive_write_finish_entry(writer.get()) == ARCHIVE_OK);
  }
  assert(archive_write_close(writer.get()) == ARCHIVE_OK);
  return path;
}

bool corruptStoredZipPayload(const std::filesystem::path &path,
                             const std::string &payloadText) {
  const auto originalMtime = std::filesystem::last_write_time(path);
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    return false;
  }
  std::string bytes((std::istreambuf_iterator<char>(input)),
                    std::istreambuf_iterator<char>());
  input.close();
  const std::size_t offset = bytes.find(payloadText);
  if (offset == std::string::npos) {
    return false;
  }
  bytes[offset] = bytes[offset] == 'X' ? 'Y' : 'X';
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  if (!output) {
    return false;
  }
  output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  output.close();
  std::error_code error;
  std::filesystem::last_write_time(path, originalMtime, error);
  return !error;
}

bool hasArchiveLog(const std::vector<std::string> &logLines,
                   const std::filesystem::path &archive,
                   std::string_view event) {
  const std::string archiveName = archive.filename().string();
  return std::any_of(logLines.begin(), logLines.end(), [&](const auto &line) {
    return line.find(event) != std::string::npos &&
           line.find(archiveName) != std::string::npos;
  });
}

bool waitForArchiveLog(const std::filesystem::path &archive,
                       std::string_view event) {
  const auto deadline = std::chrono::steady_clock::now() +
                        std::chrono::seconds(2);
  while (std::chrono::steady_clock::now() < deadline) {
    if (hasArchiveLog(archive_file::debugLogLines(), archive, event)) {
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return hasArchiveLog(archive_file::debugLogLines(), archive, event);
}

class StreamingEntryGate {
public:
  StreamingEntryGate(std::filesystem::path archivePath,
                     std::filesystem::path entryPath)
      : archivePath_(std::move(archivePath)),
        entryPath_(std::move(entryPath)) {
    archive_file::setStreamingEntryObserverForTesting(
        [this](const std::filesystem::path &archivePath,
               const std::filesystem::path &entryPath) {
          if (archivePath != archivePath_ || entryPath != entryPath_) {
            return;
          }
          std::unique_lock<std::mutex> entryLock(mutex_);
          held_ = true;
          cv_.notify_all();
          while (!released_) {
            cv_.wait(entryLock);
          }
        });
  }

  ~StreamingEntryGate() {
    release();
    archive_file::setStreamingEntryObserverForTesting({});
  }

  bool waitUntilHeld() {
    std::unique_lock lock(mutex_);
    return cv_.wait_for(lock, std::chrono::seconds(2),
                        [this] { return held_; });
  }

  void release() {
    {
      std::lock_guard lock(mutex_);
      released_ = true;
    }
    cv_.notify_all();
  }

private:
  std::filesystem::path archivePath_;
  std::filesystem::path entryPath_;
  std::mutex mutex_;
  std::condition_variable cv_;
  bool held_ = false;
  bool released_ = false;
};

void testReferencedArchiveSurvivesUnavailableRefresh() {
  TempDirectory temporary;
  const auto original = temporary.path() / "source.zip";
  auto writer = makeArchiveWriteHandle();
  assert(archive_write_set_format_zip(writer.get()) == ARCHIVE_OK);
  assert(archive_write_open_filename(writer.get(), original.string().c_str()) == ARCHIVE_OK);
  const auto contents = chartText("Referenced chart");
  ArchiveEntryHandle entry(archive_entry_new(), archive_entry_free);
  archive_entry_set_pathname(entry.get(), "song/chart.bms");
  archive_entry_set_filetype(entry.get(), AE_IFREG);
  archive_entry_set_perm(entry.get(), 0644);
  archive_entry_set_size(entry.get(), contents.size());
  assert(archive_write_header(writer.get(), entry.get()) == ARCHIVE_OK);
  assert(archive_write_data(writer.get(), contents.data(), contents.size()) == static_cast<la_ssize_t>(contents.size()));
  assert(archive_write_close(writer.get()) == ARCHIVE_OK);
  const std::filesystem::path reference = "@androidarchive@/scanner/named.zip";
  archive_source::setResolver([&](const auto &) -> archive_source::Access { return {original, {}, {}}; });
  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session);
  assert(session->InsertEntry(reference, "android-archive-uri:content://example/source"));
  ChartLibraryScanner scanner;
  const auto first = scanner.ScanWithResult(*session, {reference});
  assert(first.completed && first.changedCount >= 1 && session->CountAllChartMeta() == 1);
  const auto columns = readStoredChartColumns(temporary.path() / "chart.db", reference / "song/chart.bms");
  assert(columns.exists && columns.sourceArchiveSize == static_cast<std::int64_t>(std::filesystem::file_size(original)));
  archive_source::setResolver({});
  scanner.ScanWithResult(*session, {reference});
  assert(session->CountAllChartMeta() == 1);
  archive_source::setResolver([&](const auto &) -> archive_source::Access { return {original, {}, {}}; });
  assert(scanner.Scan(*session, {reference}) == 0);
  archive_source::setResolver({});
}

void testBasicNoOpAndDeleteScan() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  const auto chartPath = writeChart(root, "sample", "Repository Scanner");

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());

  ChartLibraryScanner scanner;
  std::vector<ChartScanProgress> progress;
  const std::uint64_t beforeRevision = repository.GetLibraryRevision();
  const int changed = scanner.Scan(
      *session, {root}, nullptr,
      [&](const ChartScanProgress &value) { progress.push_back(value); });
  assert(changed == 1);
  assert(session->CountAllChartMeta() == 1);
  assert(repository.GetLibraryRevision() > beforeRevision);
  assert(!progress.empty());
  assert(progress.front().stage == ChartScanProgressStage::Preparing);

  const std::uint64_t stableRevision = repository.GetLibraryRevision();
  assert(scanner.Scan(*session, {root}) == 0);
  assert(repository.GetLibraryRevision() == stableRevision);

  // Absence is actionable when a folder finishes. A later, overlapping
  // file root may find the path again and must parse its new contents.
  std::filesystem::remove(chartPath);
  bool sawDeletion = false;
  const auto rediscovered = scanner.ScanWithResult(
      *session, {root, chartPath}, nullptr, [&](const ChartScanProgress &value) {
        if (value.stage == ChartScanProgressStage::ScanningRoots && value.current == 1) {
          assert(session->CountAllChartMeta() == 0);
          assert(repository.GetLibraryRevision() == stableRevision);
          sawDeletion = true;
          writeChart(root, "sample", "Restored");
        }
      });
  assert(sawDeletion && rediscovered.completed);
  const auto rows = session->SelectChartMetaByPaths(std::array{chartPath});
  assert(rows.records.size() == 1 && rows.records.front().meta.Title == "Restored");

  std::filesystem::remove(chartPath);
  assert(scanner.Scan(*session, {root}) == 1);
  assert(session->CountAllChartMeta() == 0);
  assert(repository.GetLibraryRevision() > stableRevision);
}

void testOrdinaryChartsAreStagedDuringTraversal() {
  TempDirectory temporary;
  const auto existing = temporary.path() / "existing";
  const auto added = temporary.path() / "added";
  const auto changed = writeChart(existing, "song", "Original");

  TestChartRepository repository(temporary.path() / "chart.db");
  auto writer = repository.OpenSession();
  auto reader = repository.OpenSession();
  assert(writer && reader);
  ChartLibraryScanner scanner;
  assert(scanner.Scan(*writer, {existing}) == 1);
  const auto revision = repository.GetLibraryRevision();
  writeChart(existing, "song", "Revised");
  std::ofstream(existing / "preview.ogg") << "preview";
  std::ofstream(existing / "README.TXT") << "documentation";

  // With at most 512 ordinary charts pending, the scanner must stage the
  // revised chart and at least one new chart before reaching the third root.
  constexpr int kAddedCharts = 513;
  std::filesystem::create_directory(added);
  for (int index = 0; index < kAddedCharts; ++index) {
    const auto name = std::to_string(index);
    std::ofstream(added / (name + ".bms")) << chartText(name);
  }
  const std::vector<std::filesystem::path> roots{changed, added, existing / "."};
  const auto song = [&](ChartRepository::Session &session) {
    const auto rows = session.SelectChartMetaByPaths(std::array{changed});
    assert(rows.status == ChartMetaPathBatchReadStatus::Loaded);
    assert(rows.records.size() == 1);
    return rows.records.front();
  };

  std::stop_source stop;
  const auto token = stop.get_token();
  const auto interrupted = scanner.ScanScopedWithResult(
      *writer, roots, &token, [&](const ChartScanProgress &progress) {
        if (progress.stage == ChartScanProgressStage::ScanningRoots &&
            progress.current == 2) {
          // Read in the scanner's transaction. The batch path lookup opens
          // a transaction of its own, so use the ordinary SELECT here.
          std::vector<bms_parser::ChartMeta> staged;
          writer->SelectAllChartMeta(staged);
          assert(staged.size() > 1);
          assert(std::ranges::any_of(staged, [&](const auto &row) {
            return row.BmsPath == changed && row.Title == "Revised";
          }));
          assert(reader->CountAllChartMeta() == 1);
          assert(song(*reader).meta.Title == "Original");
          stop.request_stop();
        }
      });
  assert(stop.stop_requested());
  assert(!interrupted.completed && !interrupted.committed);
  assert(interrupted.changedCount == 0);
  assert(writer->CountAllChartMeta() == 1);
  assert(song(*writer).meta.Title == "Original");
  assert(repository.GetLibraryRevision() == revision);

  const auto retry = scanner.ScanScopedWithResult(*writer, roots);
  assert(retry.completed && retry.committed);
  // The direct-file root also occurs inside the third. Apply the refresh once.
  assert(retry.changedCount == kAddedCharts + 1);
  assert(reader->CountAllChartMeta() == kAddedCharts + 1);
  const auto revised = song(*reader);
  assert(revised.meta.Title == "Revised");
  assert(revised.meta.Preview == "preview.ogg");
  assert(revised.hasDocument);
}

void testUpgradedSolidSevenZipReplacesPlayableCachedChart() {
  TempDirectory temporary;
  const auto archivePath = temporary.path() / "solid.7z";
  const auto databasePath = temporary.path() / "chart.db";
  {
    auto writer = makeArchiveWriteHandle();
    assert(archive_write_set_format_7zip(writer.get()) == ARCHIVE_OK);
    assert(archive_write_open_filename(writer.get(), archivePath.string().c_str()) ==
           ARCHIVE_OK);
    const auto contents = chartText("Solid Chart");
    for (const auto *name : {"song/chart.bms", "song/other.bms"}) {
      ArchiveEntryHandle entry(archive_entry_new(), archive_entry_free);
      archive_entry_set_pathname(entry.get(), name);
      archive_entry_set_filetype(entry.get(), AE_IFREG);
      archive_entry_set_perm(entry.get(), 0644);
      archive_entry_set_size(entry.get(), static_cast<la_int64_t>(contents.size()));
      assert(archive_write_header(writer.get(), entry.get()) == ARCHIVE_OK);
      assert(archive_write_data(writer.get(), contents.data(), contents.size()) ==
             static_cast<la_ssize_t>(contents.size()));
      assert(archive_write_finish_entry(writer.get()) == ARCHIVE_OK);
    }
    assert(archive_write_close(writer.get()) == ARCHIVE_OK);
  }
  {
    TestChartRepository repository(databasePath);
    assert(repository.EnsureReady());
    auto session = repository.OpenSession();
    assert(session);
    auto batch = session->BeginScanBatch();
    assert(batch);
    bms_parser::ChartMeta meta;
    meta.BmsPath = archive_file::makeVirtualPath(archivePath, "song/chart.bms");
    meta.Folder = archive_file::makeVirtualPath(archivePath, "song");
    meta.Title = "Previously misclassified";
    meta.MD5 = "11111111111111111111111111111111";
    meta.SHA256 = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    assert(batch->UpsertChart(meta, std::nullopt, false, {}));
    assert(batch->UpsertArchiveCache({.path = archivePath,
                                      .solid = false,
                                      .fileCount = 2,
                                      .chartCount = 1}));
    assert(batch->Commit());
    assert(session->CountAllChartMeta() == 1 && session->CountSolidArchives() == 0);
  }
  {
    sqlite3 *database = nullptr;
    assert(sqlite3_open(databasePath.string().c_str(), &database) == SQLITE_OK);
    assert(sqlite3_exec(database, "PRAGMA user_version=10", nullptr, nullptr, nullptr) ==
           SQLITE_OK);
    assert(sqlite3_close(database) == SQLITE_OK);
  }
  TestChartRepository repository(databasePath);
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session);
  ChartLibraryScanner scanner;
  for (int scan = 0; scan < 2; ++scan) {
    const auto result = scanner.ScanWithResult(*session, {archivePath});
    assert(result.completed && result.committed);
    assert(session->CountAllChartMeta() == 0);
    assert(session->CountSolidArchives() == 1);
    const auto snapshot = session->LoadScanSnapshot();
    assert(snapshot.archiveCache.size() == 1 && snapshot.archiveCache.front().solid);
  }
}

void testSequenceFeaturesMatchBeatorajaSongData() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  std::filesystem::create_directories(root);
  const auto chartPath = root / "declared-bmp.bms";
  {
    std::ofstream chart(chartPath);
    chart << chartText("Sequence Features")
          << "#STOP01 48\n"
          << "#SCROLL01 0.5\n"
          << "#BMP01 stage.png\n"
          << "#00209:01\n"
          << "#002SC:01\n";
  }
  const auto undeclaredBgaPath = root / "undeclared-bga.bms";
  {
    std::ofstream chart(undeclaredBgaPath);
    chart << chartText("Undeclared BGA")
          << "#00204:01\n";
  }

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;
  assert(scanner.Scan(*session, {root}) == 2);

  const std::array paths{chartPath, undeclaredBgaPath};
  const auto records = session->SelectChartMetaByPaths(paths);
  assert(records.status == ChartMetaPathBatchReadStatus::Loaded);
  assert(records.records.size() == 2);
  assert(records.records.front().hasBpmStop);
  assert(records.records.front().hasScrollChange);
  assert(records.records.front().hasBga);
  assert(!records.records.back().hasBga);
}

void testUnicodeArchiveInnerPathSurvivesScanning() {
  TempDirectory temporary;
  const auto archivePath = temporary.path() / "unicode-chart.zip";
  // A stored ZIP with UTF-8 filename flags and a valid BMS payload. Embedding
  // it avoids the libarchive writer's Windows locale handling in this test.
  static constexpr unsigned char fixture[] = {
      0x50,0x4b,0x03,0x04,0x14,0x00,0x00,0x08,0x00,0x00,0x00,0x00,0x21,0x28,0x30,0xa5,
      0x8a,0xbd,0x73,0x00,0x00,0x00,0x73,0x00,0x00,0x00,0x16,0x00,0x00,0x00,0xe9,0x9f,
      0xb3,0xe6,0xa5,0xbd,0x2f,0xed,0x95,0x9c,0xea,0xb8,0x80,0x2d,0xf0,0x9f,0x8e,0xb5,
      0x2e,0x62,0x6d,0x73,0x23,0x50,0x4c,0x41,0x59,0x45,0x52,0x20,0x31,0x0a,0x23,0x54,
      0x49,0x54,0x4c,0x45,0x20,0x55,0x6e,0x69,0x63,0x6f,0x64,0x65,0x20,0x61,0x72,0x63,
      0x68,0x69,0x76,0x65,0x0a,0x23,0x41,0x52,0x54,0x49,0x53,0x54,0x20,0x54,0x65,0x73,
      0x74,0x0a,0x23,0x42,0x50,0x4d,0x20,0x31,0x32,0x30,0x0a,0x23,0x50,0x4c,0x41,0x59,
      0x4c,0x45,0x56,0x45,0x4c,0x20,0x31,0x0a,0x23,0x52,0x41,0x4e,0x4b,0x20,0x32,0x0a,
      0x23,0x54,0x4f,0x54,0x41,0x4c,0x20,0x31,0x30,0x30,0x0a,0x23,0x57,0x41,0x56,0x30,
      0x31,0x20,0x73,0x61,0x6d,0x70,0x6c,0x65,0x2e,0x77,0x61,0x76,0x0a,0x23,0x30,0x30,
      0x31,0x31,0x31,0x3a,0x30,0x31,0x0a,0x50,0x4b,0x01,0x02,0x14,0x00,0x14,0x00,0x00,
      0x08,0x00,0x00,0x00,0x00,0x21,0x28,0x30,0xa5,0x8a,0xbd,0x73,0x00,0x00,0x00,0x73,
      0x00,0x00,0x00,0x16,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
      0x00,0x00,0x00,0x00,0x00,0xe9,0x9f,0xb3,0xe6,0xa5,0xbd,0x2f,0xed,0x95,0x9c,0xea,
      0xb8,0x80,0x2d,0xf0,0x9f,0x8e,0xb5,0x2e,0x62,0x6d,0x73,0x50,0x4b,0x05,0x06,0x00,
      0x00,0x00,0x00,0x01,0x00,0x01,0x00,0x44,0x00,0x00,0x00,0xa7,0x00,0x00,0x00,0x00,
      0x00,
  };
  {
    std::ofstream output(archivePath, std::ios::binary);
    output.write(reinterpret_cast<const char *>(fixture), sizeof(fixture));
    assert(output);
  }
  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session);
  ChartLibraryScanner scanner;
  const auto scan = scanner.ScanWithResult(*session, {archivePath});
  assert(scan.completed && scan.committed);
  assert(session->CountAllChartMeta() == 1);
  const auto virtualPath = archive_file::makeVirtualPath(
      archivePath, std::filesystem::path(u8"\u97f3\u697d/\ud55c\uae00-\U0001f3b5.bms"));
  const std::array paths{virtualPath};
  const auto records = session->SelectChartMetaByPaths(paths);
  assert(records.status == ChartMetaPathBatchReadStatus::Loaded);
  assert(records.records.size() == 1);
  assert(records.records.front().meta.BmsPath == virtualPath);
  assert(records.records.front().meta.Title == "Unicode archive");
  assert(records.records.front().meta.TotalNotes == 1);
  const auto snapshot = session->LoadScanSnapshot();
  assert(snapshot.archiveCache.size() == 1);
  assert(snapshot.archiveCache.front().chartCount == 1);
}

void testScanMetadataMatchesFullParsingForFilesAndArchives() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  std::filesystem::create_directories(root);
  const std::string events =
      "#BPM 137\n#BPM01 173\n#BMP00 poor.png\n#STOP01 48\n"
      "#STOP02 -24\n#SCROLL01 -0.5\n#SCROLL02 1\n"
      "#00209:01\n#00209:02\n#002SC:01\n#002SC:02\n"
      "#00302:0.75\n#00301:010101010101010101010101\n"
      "#00431:010101010101\n#00408:0001\n#00506:000000ZZ\n";
  const std::string ordinaryText = chartText("Scan ordinary") + events;
  const std::string archiveText = chartText("Scan archive") + events;
  const auto ordinary = root / "ordinary.bms";
  { std::ofstream file(ordinary); file << ordinaryText; }
  const auto archive = writeZip(root / "charts.zip", {{"song/chart.bms", archiveText}});
  const auto archived = archive_file::makeVirtualPath(archive, "song/chart.bms");

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session);
  ChartLibraryScanner scanner;
  const auto scan = scanner.ScanWithResult(*session, {root});
  assert(scan.completed && scan.committed);
  assert(session->CountAllChartMeta() == 2);
  const std::array paths{ordinary, archived};
  const auto records = session->SelectChartMetaByPaths(paths);
  assert(records.status == ChartMetaPathBatchReadStatus::Loaded);
  assert(records.records.size() == 2);
  for (size_t index = 0; index < paths.size(); ++index) {
    const auto &text = index == 0 ? ordinaryText : archiveText;
    bms_parser::Parser parser;
    bms_parser::Chart *raw = nullptr;
    std::atomic_bool cancelled{false};
    parser.Parse(std::vector<unsigned char>(text.begin(), text.end()), &raw,
                 false, false, cancelled);
    const std::unique_ptr<bms_parser::Chart> full(raw);
    const auto &record = records.records[index];
    assert(record.meta.Title == full->Meta.Title);
    assert(record.meta.MD5 == full->Meta.MD5);
    assert(record.meta.SHA256 == full->Meta.SHA256);
    assert(record.meta.TotalNotes == full->Meta.TotalNotes);
    assert(record.meta.PlayLength == full->Meta.PlayLength);
    assert(record.meta.MostPrevalentBpm == full->Meta.MostPrevalentBpm);
    assert(record.meta.Bpm == full->Meta.Bpm);
    assert(record.meta.MinBpm == full->Meta.MinBpm);
    assert(record.meta.MaxBpm == full->Meta.MaxBpm);
    assert(record.meta.BmsPath == paths[index]);
    assert(record.meta.Folder == (index == 0 ? root :
                                 archive_file::makeVirtualPath(archive, "song")));
    assert(record.hasBga);
    // jbms-parser takes the absolute value of STOP02 (-24), so the later
    // row replaces STOP01 with a positive stop rather than clearing it.
    assert(record.hasBpmStop);
    assert(!record.hasScrollChange);
  }
}

void testFolderPreviewFallbackMatchesBeatorajaPerFolderScan() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  const auto chartFolder = root / "songs";
  std::filesystem::create_directories(chartFolder);
  // No #PREVIEW header; the folder has a preview.ogg so beatoraja's fallback
  // should assign it.
  const auto chartPath = writeChart(chartFolder, "nopreview", "No Preview");
  std::filesystem::remove(chartFolder / "sample.wav");
  {
    std::ofstream preview(chartFolder / "preview.ogg", std::ios::binary);
  }
  // A chart that declares #PREVIEW must keep its authored value.
  const auto authoredPath = chartFolder / "authored.bms";
  {
    std::ofstream chart(authoredPath);
    chart << "#PLAYER 1\n"
          << "#TITLE Authored\n"
          << "#BPM 120\n"
          << "#PREVIEW custom.wav\n"
          << "#WAV01 sample.wav\n"
          << "#00111:01\n";
  }

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;
  assert(scanner.Scan(*session, {root}) == 2);

  const std::array<std::filesystem::path, 2> paths{chartPath, authoredPath};
  const auto records = session->SelectChartMetaByPaths(paths);
  assert(records.status == ChartMetaPathBatchReadStatus::Loaded);
  assert(records.records.size() == 2);
  assert(fspath_to_utf8(records.records[0].meta.Preview) == "preview.ogg");
  assert(fspath_to_utf8(records.records[1].meta.Preview) == "custom.wav");
  std::filesystem::remove(chartFolder / "preview.ogg");
  assert(scanner.Scan(*session, {root}) == 1);
  assert(session->SelectChartMetaByPaths(paths).records[0].meta.Preview.empty());
  std::ofstream(chartFolder / "preview-new.ogg") << "preview";
  assert(scanner.Scan(*session, {root}) == 1);
  const auto updated = session->SelectChartMetaByPaths(paths).records;
  assert(updated[0].meta.Preview == "preview-new.ogg");
  assert(updated[1].meta.Preview == "custom.wav");
  assert(scanner.Scan(*session, {root}) == 0);
}

void testRefreshDetectsReplacementAndRevalidatesParserGeneration() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  const auto path = writeChart(root, "known", "Initial");
  const auto archive = writeZip(root / "packed.zip", {{"inside.bms", chartText("Packed")}});
  const std::array paths{path, archive_file::makeVirtualPath(archive, "inside.bms")};
  const auto dbPath = temporary.path() / "chart.db";
  ChartLibraryScanner scanner;
  {
    TestChartRepository repository(dbPath);
    auto session = repository.OpenSession();
    assert(session && session->InsertEntry(root));
    assert(scanner.ScanWithResult(*session, {root}).completed && session->CountAllChartMeta() == 2);
    const auto initial = session->SelectChartMetaByPaths(paths).records[0].meta;
    writeChart(root, "known", "Replacement");
    std::filesystem::last_write_time(path, std::filesystem::file_time_type::clock::now() +
                                          std::chrono::seconds(2));
    assert(scanner.Scan(*session, {root}) == 1);
    const auto replaced = session->SelectChartMetaByPaths(paths).records[0].meta;
    assert(replaced.Title == "Replacement" && replaced.SHA256 != initial.SHA256);
    assert(scanner.Scan(*session, {root}) == 0);
    const auto size = std::filesystem::file_size(path);
    const auto mtime = std::filesystem::last_write_time(path);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    writeChart(root, "known", "Alternative");
    std::filesystem::last_write_time(path, mtime);
    assert(std::filesystem::file_size(path) == size && std::filesystem::last_write_time(path) == mtime);
    std::atomic_bool cancelled{false};
    assert(!play_options::parseChart(replaced, cancelled));
    assert(scanner.Scan(*session, {root}) == 1);
    const auto alternative = session->SelectChartMetaByPaths(paths).records[0].meta;
    assert(alternative.Title == "Alternative" && alternative.SHA256 != replaced.SHA256);
    assert(play_options::parseChart(alternative, cancelled));
    assert(scanner.Scan(*session, {root}) == 0);
  }
  // Simulate an older app which had no file or parser-generation evidence.
  sqlite3 *database = nullptr;
  assert(sqlite3_open(dbPath.string().c_str(), &database) == SQLITE_OK);
  assert(sqlite3_exec(database,
      "UPDATE chart_meta SET bpm=999, add_date=12345;"
      "ALTER TABLE chart_meta DROP COLUMN parser_generation;"
      "ALTER TABLE chart_meta DROP COLUMN source_file_size;"
      "ALTER TABLE chart_meta DROP COLUMN source_mtime_ns;"
      "ALTER TABLE chart_meta DROP COLUMN source_change_ns;"
      "ALTER TABLE chart_meta DROP COLUMN explicit_preview;"
      "PRAGMA user_version=18;", nullptr, nullptr, nullptr) == SQLITE_OK);
  assert(sqlite3_close(database) == SQLITE_OK);
  TestChartRepository upgraded(dbPath);
  auto session = upgraded.OpenSession();
  assert(session && session->CountAllChartMeta() == 2);
  std::filesystem::rename(root, temporary.path() / "offline");
  assert(!scanner.ScanWithResult(*session, {root}).completed);
  assert(session->CountAllChartMeta() == 2);
  std::filesystem::rename(temporary.path() / "offline", root);
  assert(scanner.ScanWithResult(*session, {root}).completed);
  const auto refreshed = session->SelectChartMetaByPaths(paths).records;
  assert(refreshed.size() == 2);
  for (const auto &record : refreshed) {
    assert(record.meta.Bpm != 999 && record.addDateSeconds == 12345);
  }
  assert(scanner.Scan(*session, {root}) == 0);
  const auto logs = archive_file::debugLogLines();
  const auto worker = std::ranges::find_if(logs.rbegin(), logs.rend(), [](const auto &line) {
    return line.find("Chart scan worker stages:") != std::string::npos;
  });
  assert(worker != logs.rend() && worker->find("charts=0 inputReadUs=0") != std::string::npos);
}

void testV19LooseSourceBackfillKeepsMatchingMetadata() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  const auto stable = writeChart(root, "stable", "Stable");
  const auto changed = writeChart(root, "changed", "Before");
  const auto archive = writeZip(root / "packed.zip", {{"inside.bms", chartText("Packed")}});
  const std::array paths{stable, changed, archive_file::makeVirtualPath(archive, "inside.bms")};
  const auto dbPath = temporary.path() / "chart.db";
  ChartLibraryScanner scanner;
  {
    TestChartRepository repository(dbPath);
    auto session = repository.OpenSession();
    assert(session && session->InsertEntry(root));
    assert(scanner.ScanWithResult(*session, {root}).completed && session->CountAllChartMeta() == 3);
  }
  sqlite3 *database = nullptr;
  assert(sqlite3_open(dbPath.string().c_str(), &database) == SQLITE_OK);
  assert(sqlite3_exec(database,
      "UPDATE chart_meta SET bpm=999, add_date=12345;"
      "UPDATE folder SET adddate=45678;"
      "ALTER TABLE chart_meta DROP COLUMN source_change_ns;"
      "PRAGMA user_version=19;", nullptr, nullptr, nullptr) == SQLITE_OK);
  assert(sqlite3_close(database) == SQLITE_OK);
  const auto mtime = std::filesystem::last_write_time(changed);
  writeChart(root, "changed", "Second");
  std::filesystem::last_write_time(changed, mtime);
  TestChartRepository upgraded(dbPath);
  auto session = upgraded.OpenSession();
  assert(session && session->CountAllChartMeta() == 3);
  assert(session->SelectChartMetaByPaths(paths).records[1].meta.Title == "Before");
  assert(scanner.ScanWithResult(*session, {root}).completed);
  const auto rows = session->SelectChartMetaByPaths(paths).records;
  assert(rows.size() == 3 && rows[0].meta.Bpm == 999 && rows[0].addDateSeconds == 12345);
  assert(rows[1].meta.Title == "Second" && rows[1].meta.Bpm != 999);
  assert(rows[2].meta.Bpm == 999 && rows[2].addDateSeconds == 12345);
  const auto folders = session->SelectFolderRecords();
  assert(!folders.empty() && folders.front().addDateSeconds == 45678);
  const auto entries = session->SelectEffectiveEntries();
  assert(std::ranges::any_of(entries, [&](const auto &entry) {
    return entry.path == fspath_to_path_t(root);
  }));
  const auto sources = session->LoadScanReconcileIdentities();
  assert(std::ranges::count_if(sources, [&](const auto &source) {
    return (source.path == stable || source.path == changed) && source.file.changeNs != -1;
  }) == 2);
  assert(scanner.Scan(*session, {root}) == 0);
}

void testScopedRefreshUpdatesSameArchivePathAndPreview() {
  TempDirectory temporary;
  const auto root = temporary.path() / "target";
  const auto sibling = temporary.path() / "sibling";
  std::filesystem::create_directories(root);
  const auto archive = writeZip(root / "charts.zip",
      {{"songs/chart.bms", chartText("Archive Before")},
       {"songs/preview-old.ogg", "old"}});
  const auto siblingPath = writeChart(sibling, "chart", "Sibling Before");
  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  ChartLibraryScanner scanner;
  assert(scanner.ScanWithResult(*session, {root, sibling}).completed);
  const std::array paths{archive_file::makeVirtualPath(archive, "songs/chart.bms"),
                         siblingPath};
  const auto before = session->SelectChartMetaByPaths(paths);
  assert(before.records.size() == 2);
  const auto oldMtime = std::filesystem::last_write_time(archive);
  writeZip(archive, {{"songs/chart.bms", chartText("Archive After Refresh")},
                    {"songs/preview-new.ogg", "new preview"}});
  std::filesystem::last_write_time(archive, oldMtime + std::chrono::seconds(1));
  writeChart(sibling, "chart", "Sibling On Disk Changed");
  const auto refreshed = scanner.ScanScopedWithResult(*session, {root});
  assert(refreshed.completed && refreshed.committed);
  const auto after = session->SelectChartMetaByPaths(paths);
  assert(after.records.size() == 2);
  assert(after.records[0].meta.Title == "Archive After Refresh");
  assert(after.records[0].meta.SHA256 != before.records[0].meta.SHA256);
  assert(after.records[0].meta.Preview == "preview-new.ogg");
  assert(after.records[1].meta.SHA256 == before.records[1].meta.SHA256);
  assert(after.records[1].meta.Title == "Sibling Before");
  assert(scanner.ScanScopedWithResult(*session, {root}).completed);
  assert(session->SelectChartMetaByPaths(paths).records[0].meta.SHA256 ==
         after.records[0].meta.SHA256);
}

void testArchiveFolderPreviewFallbackMatchesBeatorajaPerFolderScan() {
  TempDirectory temporary;
  const auto archive = writeZip(
      temporary.path() / "preview.zip",
      {{"songs/nopreview.bms", chartText("Archive No Preview")},
       {"songs/preview.ogg", "fake-ogg"}});

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;
  (void)scanner.Scan(*session, {archive});

  const auto snapshot = session->LoadScanSnapshot();
  assert(snapshot.charts.size() == 1);
  const std::array<std::filesystem::path, 1> paths{snapshot.charts[0].BmsPath};
  const auto records = session->SelectChartMetaByPaths(paths);
  assert(records.status == ChartMetaPathBatchReadStatus::Loaded);
  assert(records.records.size() == 1);
  assert(fspath_to_utf8(records.records[0].meta.Preview) == "preview.ogg");
}

void testFolderRecordsMatchBeatorajaFolderTraversal() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  const auto directSongFolder = root / "songs";
  const auto hiddenChild = directSongFolder / "hidden";
  const auto nestedFolder = root / "collections" / "deep";
  writeChart(directSongFolder, "direct", "Direct Folder Chart");
  writeChart(hiddenChild, "hidden", "Hidden Child Chart");
  writeChart(nestedFolder, "nested", "Nested Folder Chart");

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  seedFolderRecord(repository.DatabasePath(), directSongFolder, 0, 1);
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;
  assert(scanner.Scan(*session, {root}) == 3);

  const auto records = session->SelectFolderRecords();
  const auto find = [&](const std::filesystem::path &path) {
    return std::find_if(records.begin(), records.end(), [&](const auto &item) {
      return std::filesystem::path(item.path).lexically_normal() ==
             path.lexically_normal();
    });
  };
  const auto rootRecord = find(root);
  const auto directRecord = find(directSongFolder);
  const auto collectionsRecord = find(root / "collections");
  const auto nestedRecord = find(nestedFolder);
  assert(rootRecord != records.end());
  assert(directRecord != records.end());
  assert(collectionsRecord != records.end());
  assert(nestedRecord != records.end());
  assert(find(hiddenChild) == records.end());
  assert(directRecord->addDateSeconds > 1);
  const auto stableDirectAddDate = directRecord->addDateSeconds;
  constexpr std::int64_t stableRootAddDate = 1'234'567;
  setFolderAddDate(repository.DatabasePath(), root, stableRootAddDate);

  assert(scanner.Scan(*session, {root}) == 0);
  const auto stableRecords = session->SelectFolderRecords();
  const auto stableDirect = std::find_if(
      stableRecords.begin(), stableRecords.end(), [&](const auto &item) {
        return std::filesystem::path(item.path).lexically_normal() ==
               directSongFolder.lexically_normal();
      });
  assert(stableDirect != stableRecords.end());
  assert(stableDirect->addDateSeconds == stableDirectAddDate);
  const auto stableRoot = std::find_if(
      stableRecords.begin(), stableRecords.end(), [&](const auto &item) {
        return std::filesystem::path(item.path).lexically_normal() ==
               root.lexically_normal();
      });
  assert(stableRoot != stableRecords.end());
  assert(stableRoot->addDateSeconds == stableRootAddDate);
}

struct FolderDeletionTrace {
  std::atomic_bool enabled{false};
  std::atomic_bool interrupted{false};
  int deletedStatements = 0;
  std::stop_source *stop = nullptr;
};

FolderDeletionTrace *folderDeletionTrace = nullptr;

int traceFolderDeletion(unsigned, void *context, void *statement, void *) {
  auto &trace = *static_cast<FolderDeletionTrace *>(context);
  const char *sql = sqlite3_sql(static_cast<sqlite3_stmt *>(statement));
  if (trace.enabled.load() && sql != nullptr &&
      std::string_view(sql).starts_with("DELETE FROM folder WHERE path =")) {
    ++trace.deletedStatements;
    trace.interrupted.store(true);
    if (trace.stop != nullptr) {
      trace.stop->request_stop();
    }
  }
  return 0;
}

int installFolderDeletionTrace(sqlite3 *database, char **,
                                const sqlite3_api_routines *) {
  return sqlite3_trace_v2(database, SQLITE_TRACE_PROFILE, traceFolderDeletion,
                          folderDeletionTrace);
}

class ScopedFolderDeletionTrace {
public:
  explicit ScopedFolderDeletionTrace(FolderDeletionTrace &trace) {
    folderDeletionTrace = &trace;
    sqlite3_reset_auto_extension();
    assert(sqlite3_auto_extension(reinterpret_cast<void (*)()>(
               installFolderDeletionTrace)) == SQLITE_OK);
  }

  ~ScopedFolderDeletionTrace() {
    sqlite3_reset_auto_extension();
    folderDeletionTrace = nullptr;
  }
};

void testFolderCleanupInterruptionRollsBackBeforeResume() {
  for (const bool useStopToken : {false, true}) {
    TempDirectory temporary;
    const auto root = temporary.path() / "library";
    const auto scope = root / "scope";
    const auto removed = scope / "gone";
    const auto sparseDescendant = removed / "unstored-parent" / "deep";
    const auto otherRemoved = scope / "z-gone";
    const auto sibling = root / "scope-other";
    const auto unvisited = root / "unvisited" / "deep";
    std::filesystem::create_directories(scope);
    FolderDeletionTrace trace;
    std::stop_source stop;
    const auto stopToken = stop.get_token();
    if (useStopToken) trace.stop = &stop;
    ScopedFolderDeletionTrace tracing(trace);
    TestChartRepository repository(temporary.path() / "chart.db");
    assert(repository.EnsureReady());
    for (const auto &path : {scope, removed, sparseDescendant, otherRemoved,
                            sibling, unvisited}) {
      seedFolderRecord(repository.DatabasePath(), path, 0, 7);
    }
    auto session = repository.OpenSession();
    assert(session.has_value());
    const auto folderValues = [&] {
      std::map<path_t, std::pair<std::int64_t, std::int64_t>> values;
      for (const auto &record : session->SelectFolderRecords()) {
        values[record.path] = {record.dateSeconds, record.addDateSeconds};
      }
      return values;
    };
    const auto before = folderValues();
    const auto revision = repository.GetLibraryRevision();
    trace.enabled.store(true);
    ChartLibraryScanner scanner;
    const auto result = scanner.ScanScopedWithResult(
        *session, {scope}, &stopToken, nullptr,
        [&] { return useStopToken || !trace.interrupted.load(); });
    trace.enabled.store(false);
    assert(trace.interrupted.load());
    assert(!result.completed);
    assert(!result.committed);
    assert(trace.deletedStatements == 1);
    assert(folderValues() == before);
    assert(repository.GetLibraryRevision() == revision);

    const auto resumed = scanner.ScanScopedWithResult(*session, {scope});
    assert(resumed.completed);
    const auto after = folderValues();
    assert(after.size() == 3);
    assert(after.contains(fspath_to_path_t(scope)));
    assert(after.at(fspath_to_path_t(sibling)) ==
           before.at(fspath_to_path_t(sibling)));
    assert(after.at(fspath_to_path_t(unvisited)) ==
           before.at(fspath_to_path_t(unvisited)));
  }
}

void testFolderCleanupWorkTracksStoredEdgesNotTheCartesianProduct() {
  for (const int folderCount : {100, 1'000, 10'000}) {
    TempDirectory temporary;
    const auto root = temporary.path() / "library";
    TestChartRepository repository(temporary.path() / "chart.db");
    assert(repository.EnsureReady());
    auto session = repository.OpenSession();
    assert(session.has_value());
    std::vector<ChartFolderScanNode> nodes{
        {.path = fspath_to_path_t(root), .dateSeconds = 42}};
    for (int index = 0; index < folderCount; ++index) {
      nodes.push_back({
          .path = fspath_to_path_t(root / ("folder-" + std::to_string(index))),
          .dateSeconds = 42,
          .containsBms = true});
    }
    const std::vector<std::filesystem::path> roots{root};
    auto seed = session->BeginScanBatch();
    assert(seed.has_value());
    assert(seed->SynchronizeFolders(nodes, roots));
    assert(seed->Commit());
    const auto revision = repository.GetLibraryRevision();

    ChartFolderSyncStats unchangedStats;
    auto unchanged = session->BeginScanBatch();
    assert(unchanged.has_value());
    assert(unchanged->SynchronizeFolders(nodes, roots, {}, &unchangedStats));
    assert(unchanged->Commit());
    std::cerr << "Folder sync work: folders=" << folderCount
              << " childChecks=" << unchangedStats.childChecks
              << " subtreeChecks=" << unchangedStats.subtreeChecks << '\n';
    assert(unchangedStats.storedFolders == nodes.size());
    assert(unchangedStats.visitedFolders == nodes.size());
    assert(unchangedStats.childChecks == static_cast<std::size_t>(folderCount));
    assert(unchangedStats.subtreeChecks == 0);
    assert(repository.GetLibraryRevision() == revision);

    ChartFolderSyncStats leafStats;
    auto leaf = session->BeginScanBatch();
    assert(leaf.has_value());
    const std::vector<std::filesystem::path> leafRoots{nodes.back().path};
    assert(leaf->SynchronizeFolders(std::span(nodes).last(1), leafRoots, {},
                                    &leafStats));
    assert(leaf->Commit());
    assert(leafStats.storedFolders == 1);
    assert(leafStats.visitedFolders == 1);
    assert(repository.GetLibraryRevision() == revision);

    ChartFolderSyncStats overlappingStats;
    auto overlapping = session->BeginScanBatch();
    assert(overlapping.has_value());
    const std::vector<std::filesystem::path> overlappingRoots{
        root, root, std::filesystem::path(nodes.back().path)};
    assert(overlapping->SynchronizeFolders(nodes, overlappingRoots, {},
                                           &overlappingStats));
    assert(overlapping->Commit());
    assert(overlappingStats.visitedFolders == nodes.size());
    assert(overlappingStats.childChecks ==
           static_cast<std::size_t>(folderCount));

    nodes.resize(1);
    ChartFolderSyncStats removedStats;
    auto removed = session->BeginScanBatch();
    assert(removed.has_value());
    assert(removed->SynchronizeFolders(nodes, roots, {}, &removedStats));
    assert(removed->Commit());
    assert(removedStats.childChecks == static_cast<std::size_t>(folderCount));
    assert(removedStats.subtreeChecks <=
           2 * static_cast<std::size_t>(folderCount));
    assert(session->SelectFolderRecords().size() == 1);
  }
}

void testFolderTextDocumentFlagMatchesBeatorajaScanScope() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  const auto documented = root / "documented";
  const auto undocumented = root / "undocumented";
  const auto nested = undocumented / "nested";
  const auto documentedChart =
      writeChart(documented, "documented", "Documented Scanner Chart");
  const auto undocumentedChart =
      writeChart(undocumented, "undocumented", "Undocumented Scanner Chart");
  const auto nestedChart = writeChart(nested, "nested", "Nested Scanner Chart");
  {
    std::ofstream(documented / "README.TXT") << "chart documentation";
    std::ofstream(nested / "notes.txt") << "nested documentation";
  }

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;
  assert(scanner.Scan(*session, {root}) == 3);

  const std::array<std::filesystem::path, 3> paths{
      documentedChart, undocumentedChart, nestedChart};
  const auto records = session->SelectChartMetaByPaths(paths);
  assert(records.status == ChartMetaPathBatchReadStatus::Loaded);
  assert(records.records.size() == paths.size());
  assert(records.records[0].hasDocument);
  assert(!records.records[1].hasDocument);
  assert(records.records[2].hasDocument);
}

void testArchiveFolderTextDocumentFlagMatchesBeatorajaScanScope() {
  TempDirectory temporary;
  const auto archive = writeZip(
      temporary.path() / "documented.zip",
      {{"documented/chart.bms", chartText("Documented Archive Chart")},
       {"documented/README.TXT", "chart documentation"},
       {"undocumented/chart.bms", chartText("Undocumented Archive Chart")}});

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;
  assert(scanner.Scan(*session, {archive}) == 3);

  const auto snapshot = session->LoadScanSnapshot();
  assert(snapshot.charts.size() == 2);
  const std::array<std::filesystem::path, 2> paths{
      snapshot.charts[0].BmsPath, snapshot.charts[1].BmsPath};
  const auto records = session->SelectChartMetaByPaths(paths);
  assert(records.status == ChartMetaPathBatchReadStatus::Loaded);
  assert(records.records.size() == 2);
  const auto documented = std::find_if(
      records.records.begin(), records.records.end(), [](const auto &record) {
        return record.meta.Title == "Documented Archive Chart";
      });
  const auto undocumented = std::find_if(
      records.records.begin(), records.records.end(), [](const auto &record) {
        return record.meta.Title == "Undocumented Archive Chart";
      });
  assert(documented != records.records.end() && documented->hasDocument);
  assert(undocumented != records.records.end() && !undocumented->hasDocument);
}

void testKnownChartRefreshesFolderTextDocumentFlag() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  const auto chart = writeChart(root, "known", "Known Document Chart");

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;
  assert(scanner.Scan(*session, {root}) == 1);

  const auto record = [&] {
    const std::array<std::filesystem::path, 1> paths{chart};
    const auto loaded = session->SelectChartMetaByPaths(paths);
    assert(loaded.status == ChartMetaPathBatchReadStatus::Loaded);
    assert(loaded.records.size() == 1);
    return loaded.records.front();
  };
  assert(!record().hasDocument);

  std::ofstream(root / "README.TXT") << "chart documentation";
  assert(scanner.Scan(*session, {root}) == 1);
  assert(record().hasDocument);

  std::filesystem::remove(root / "README.TXT");
  assert(scanner.Scan(*session, {root}) == 1);
  assert(!record().hasDocument);
}

void testAddedDirectoryScanPreservesUnrelatedMissingChart() {
  TempDirectory temporary;
  const auto existingRoot = temporary.path() / "existing";
  const auto addedRoot = temporary.path() / "downloaded";
  const auto existing = writeChart(existingRoot, "existing", "Existing");
  writeChart(addedRoot, "added", "Added");

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;
  assert(scanner.Scan(*session, {existingRoot}) == 1);
  std::filesystem::remove(existing);

  const ChartScanResult addedResult =
      scanner.ScanAddedWithResult(*session, {addedRoot});
  assert(addedResult.changedCount == 1);
  assert(addedResult.completed);
  assert(addedResult.committed);
  const ChartScanSnapshot snapshot = session->LoadScanSnapshot();
  assert(snapshot.charts.size() == 2);
  assert(std::any_of(snapshot.charts.begin(), snapshot.charts.end(),
                     [](const auto &meta) { return meta.Title == "Existing"; }));
  assert(std::any_of(snapshot.charts.begin(), snapshot.charts.end(),
                     [](const auto &meta) { return meta.Title == "Added"; }));

  const ChartScanResult noWorkResult =
      scanner.ScanAddedWithResult(*session, {temporary.path() / "missing"});
  assert(noWorkResult.changedCount == 0);
  assert(noWorkResult.completed);
  assert(!noWorkResult.committed);
}

void testReusedArchivePathAfterRemovalIsIndexed(bool partial) {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  const auto sibling = temporary.path() / "library-backup";
  const auto contents = chartText("Restored");
  const auto archive = writeZip(root / "pack.zip", {{"song.txt", contents}});
  const auto size = std::filesystem::file_size(archive);
  const auto mtime = std::filesystem::last_write_time(archive);
  TestChartRepository repository(temporary.path() / "chart.db");
  auto session = repository.OpenSession();
  assert(session && session->InsertEntry(root));
  std::vector<std::filesystem::path> roots{root};
  if (partial) {
    writeZip(sibling / "other.zip", {{"other.txt", contents}});
    assert(session->InsertEntry(sibling));
    roots.push_back(sibling);
  }
  ChartLibraryScanner scanner;
  assert(scanner.ScanWithResult(*session, roots).completed);
  const auto original = session->LoadScanSnapshot();
  assert(original.archiveCache.size() == roots.size());
  assert(original.archiveCache.front().chartCount == 0);

  std::filesystem::remove(archive);
  if (partial) std::filesystem::remove(sibling / "other.zip");
  assert(scanner.ScanWithResult(*session, {root}).completed);
  const auto removed = session->LoadScanSnapshot();
  assert(removed.archiveCache.size() == roots.size() - 1);
  if (partial) assert(removed.archiveCache.front().path == sibling / "other.zip");
  // A restored archive can reuse the old name, size and modification time.
  writeZip(archive, {{"song.bms", contents}});
  assert(std::filesystem::file_size(archive) == size);
  std::filesystem::last_write_time(archive, mtime);
  assert(scanner.ScanWithResult(*session, {root}).completed);
  const auto restored = session->LoadScanSnapshot();
  assert(restored.charts.size() == 1 && restored.charts.front().Title == "Restored");
}

void testAddedArchivePathIsIndexed() {
  TempDirectory temporary;
  const auto archive = writeZip(
      temporary.path() / "downloaded.zip",
      {{"inside.bms", chartText("Downloaded Archive")}});

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;

  assert(scanner.ScanAdded(*session, {archive}) == 2);
  const ChartScanSnapshot snapshot = session->LoadScanSnapshot();
  assert(snapshot.charts.size() == 1);
  assert(snapshot.charts.front().Title == "Downloaded Archive");
  assert(snapshot.archiveCache.size() == 1);
  assert(snapshot.archiveCache.front().chartCount == 1);

  writeZip(archive, {{"replacement.bms", chartText("Updated Archive")}});
  assert(scanner.ScanAdded(*session, {archive}) > 0);
  const ChartScanSnapshot updatedSnapshot = session->LoadScanSnapshot();
  assert(updatedSnapshot.charts.size() == 1);
  assert(updatedSnapshot.charts.front().Title == "Updated Archive");
  assert(updatedSnapshot.archiveCache.size() == 1);
  assert(updatedSnapshot.archiveCache.front().chartCount == 1);
}

void testFullScanSkipsOnlyFindBmsPrivateStorageDirectory() {
  TempDirectory temporary;
  const auto libraryRoot = temporary.path() / "library";
  const auto downloadRoot = libraryRoot / "BMSSEARCH";
  writeChart(downloadRoot / "package", "final", "Final Download");
  writeChart(downloadRoot / ".asobmashow-transactions" / "active" / "commit",
             "commit", "Private Transaction");
  writeChart(downloadRoot / ".asobmashow-transactions-user", "legitimate",
             "Legitimate Similar Name");

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;

  assert(scanner.Scan(*session, {libraryRoot}) > 0);
  const ChartScanSnapshot snapshot = session->LoadScanSnapshot();
  assert(snapshot.charts.size() == 2);
  assert(std::any_of(snapshot.charts.begin(), snapshot.charts.end(),
                     [](const auto &meta) {
                       return meta.Title == "Final Download";
                     }));
  assert(std::any_of(snapshot.charts.begin(), snapshot.charts.end(),
                     [](const auto &meta) {
                       return meta.Title == "Legitimate Similar Name";
                     }));
}

void testStopAndPauseBeforeWork() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  writeChart(root, "sample", "Stopped Scanner");

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;

  std::stop_source stopped;
  stopped.request_stop();
  const auto stoppedToken = stopped.get_token();
  assert(scanner.Scan(*session, {root}, &stoppedToken) == 0);
  assert(session->CountAllChartMeta() == 0);

  assert(scanner.Scan(*session, {root}, nullptr, nullptr,
                      []() { return false; }) == 0);
  assert(session->CountAllChartMeta() == 0);
}

void testArchiveCheckpointResumeSurvivesArchiveOrderChanges() {
  constexpr int kChartsPerCompleteArchive = 20;
  constexpr int kChartsInPartialArchive = 105;
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  auto chartTextFor = [&](const std::string &prefix, int index) {
    return chartText(prefix + " " + std::to_string(index));
  };

  auto writeArchiveWith = [&](const std::string &name,
                              const std::string &prefix, int chartCount) {
    std::vector<std::pair<std::string, std::string>> files;
    for (int chartIndex = 0; chartIndex < chartCount; ++chartIndex) {
      files.emplace_back("chart-" + std::to_string(chartIndex) + ".bms",
                         chartTextFor(prefix, chartIndex));
    }
    writeZip(root / name, std::move(files));
  };

  writeArchiveWith("gamma-0.zip", "Archive0", kChartsPerCompleteArchive);
  writeArchiveWith("gamma-1.zip", "Archive1", kChartsPerCompleteArchive);
  writeArchiveWith("gamma-2.zip", "Archive2", kChartsInPartialArchive);

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;

  // Stop during the third archive so the first two are recorded as completed
  // by identity (their charts are durable) and the third records a
  // mid-archive resumed count.
  std::stop_source stop;
  const auto stopToken = stop.get_token();
  int parsingCurrent = 0;
  (void)scanner.Scan(
      *session, {root}, &stopToken,
      [&](const ChartScanProgress &progress) {
        if (progress.stage == ChartScanProgressStage::ParsingCharts) {
          parsingCurrent = progress.current;
        }
      },
      nullptr,
      [&]() -> std::uint64_t {
        return parsingCurrent >= (2 * kChartsPerCompleteArchive + 40) ? 1 : 0;
      },
      [&](std::uint64_t request) {
        assert(request == 1);
        stop.request_stop();
      });
  assert(session->CountAllChartMeta() >= 2 * kChartsPerCompleteArchive);
  const ChartScanSnapshot interrupted = session->LoadScanSnapshot();
  assert(interrupted.checkpoint.has_value());
  assert(interrupted.completedArchives.size() == 2);

  // Add a new archive that sorts before everything and replace an already
  // completed archive so its mtime no longer matches the recorded identity;
  // the identity-based resume must skip the unchanged known archive and pick
  // up the new and changed ones.
  writeArchiveWith("delta--leading.zip", "Leading", 4);
  writeArchiveWith("gamma-0.zip", "Replaced", 3);

  (void)scanner.Scan(*session, {root});
  assert(session->CountAllChartMeta() ==
         4 + 3 + kChartsPerCompleteArchive + kChartsInPartialArchive);
  assert(!session->LoadScanSnapshot().checkpoint.has_value());
}

void testResumeWithArchiveCheckpointStillProcessesIndividualDiffs() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  std::filesystem::create_directories(root);
  const auto archivePath =
      writeZip(root / "resume-archive.zip",
               {{"inside.bms", chartText("Resume Archive Inside")}});
  const auto existingLoose = writeChart(root, "existing-loose",
                                        "Existing Loose Chart");

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;

  // Stop during the scan so an archive-phase checkpoint is saved while the
  // scan is incomplete. The loose regular-file diff is committed by the
  // checkpoint's transaction commit; the archive charts are not yet present.
  std::stop_source stop;
  const auto stopToken = stop.get_token();
  (void)scanner.Scan(
      *session, {root}, &stopToken, nullptr, nullptr,
      []() -> std::uint64_t { return 1; },
      [&](std::uint64_t request) {
        assert(request == 1);
        stop.request_stop();
      });
  const ChartScanSnapshot interrupted = session->LoadScanSnapshot();
  assert(interrupted.checkpoint.has_value());
  assert(interrupted.checkpoint->phase == "archive");
  assert(session->CountAllChartMeta() == 1);

  // Add a new loose chart and remove the old loose chart after the
  // interruption. A resume with an archive-phase checkpoint must still apply
  // these individual diffs instead of skipping the whole individual phase.
  const auto newLoose = writeChart(root, "new-loose", "New Loose Chart");
  std::error_code removeError;
  std::filesystem::remove(existingLoose, removeError);
  assert(!removeError);

  const ChartScanResult result = scanner.ScanWithResult(*session, {root});
  assert(result.completed);
  assert(result.committed);
  std::vector<bms_parser::ChartMeta> charts;
  session->SelectAllChartMeta(charts);
  std::set<std::string> titles;
  for (const auto &meta : charts) {
    titles.insert(meta.Title);
  }
  assert(titles.count("New Loose Chart") == 1);
  assert(titles.count("Existing Loose Chart") == 0);
  assert(titles.count("Resume Archive Inside") == 1);
  assert(!session->LoadScanSnapshot().checkpoint.has_value());
}

std::atomic_bool denyChartInsert{false};

int denyChartInsertAuthorizer(void *, int action, const char *first,
                              const char *, const char *, const char *) {
  if (denyChartInsert.load(std::memory_order_relaxed) &&
      action == SQLITE_INSERT && first != nullptr &&
      std::string_view(first) == "chart_meta") {
    return SQLITE_DENY;
  }
  return SQLITE_OK;
}

int installDenyChartInsert(sqlite3 *database, char **,
                           const sqlite3_api_routines *) {
  return sqlite3_set_authorizer(database, denyChartInsertAuthorizer, nullptr);
}

class ScopedInsertDenial {
public:
  ScopedInsertDenial() {
    sqlite3_reset_auto_extension();
    assert(sqlite3_auto_extension(reinterpret_cast<void (*)()>(
               installDenyChartInsert)) == SQLITE_OK);
  }

  ~ScopedInsertDenial() {
    denyChartInsert.store(false, std::memory_order_relaxed);
    sqlite3_reset_auto_extension();
  }
};

std::atomic_bool denyMetadataRebuildStateWrite{false};

int denyMetadataRebuildStateWriteAuthorizer(void *, int action,
                                             const char *first, const char *,
                                             const char *, const char *) {
  if (denyMetadataRebuildStateWrite.load(std::memory_order_relaxed) &&
      (action == SQLITE_INSERT || action == SQLITE_UPDATE) && first != nullptr &&
      std::string_view(first) == "chart_meta_rebuild_state") {
    return SQLITE_DENY;
  }
  return SQLITE_OK;
}

int installDenyMetadataRebuildStateWrite(sqlite3 *database, char **,
                                         const sqlite3_api_routines *) {
  return sqlite3_set_authorizer(
      database, denyMetadataRebuildStateWriteAuthorizer, nullptr);
}

class ScopedMetadataRebuildStateWriteDenial {
public:
  ScopedMetadataRebuildStateWriteDenial() {
    sqlite3_reset_auto_extension();
    assert(sqlite3_auto_extension(reinterpret_cast<void (*)()>(
               installDenyMetadataRebuildStateWrite)) == SQLITE_OK);
  }

  ~ScopedMetadataRebuildStateWriteDenial() {
    denyMetadataRebuildStateWrite.store(false, std::memory_order_relaxed);
    sqlite3_reset_auto_extension();
  }
};

std::atomic_bool denyChartRead{false};

int denyChartReadAuthorizer(void *, int action, const char *first,
                            const char *, const char *, const char *) {
  if (denyChartRead.load(std::memory_order_relaxed) && action == SQLITE_READ &&
      first != nullptr && std::string_view(first) == "chart_meta") {
    return SQLITE_DENY;
  }
  return SQLITE_OK;
}

int installDenyChartRead(sqlite3 *database, char **,
                         const sqlite3_api_routines *) {
  return sqlite3_set_authorizer(database, denyChartReadAuthorizer, nullptr);
}

class ScopedChartReadDenial {
public:
  ScopedChartReadDenial() {
    sqlite3_reset_auto_extension();
    assert(sqlite3_auto_extension(
               reinterpret_cast<void (*)()>(installDenyChartRead)) ==
           SQLITE_OK);
  }

  ~ScopedChartReadDenial() {
    denyChartRead.store(false, std::memory_order_relaxed);
    sqlite3_reset_auto_extension();
  }
};

std::atomic_bool countPostInsertChartPathReads{false};
std::atomic_bool observedChartInsert{false};
std::atomic_bool observedPostInsertSelect{false};
std::atomic_int postInsertChartPathReads{0};

int countPostInsertChartPathReadAuthorizer(void *, int action,
                                           const char *first,
                                           const char *second, const char *,
                                           const char *) {
  if (!countPostInsertChartPathReads.load(std::memory_order_relaxed)) {
    return SQLITE_OK;
  }
  if (action == SQLITE_INSERT && first != nullptr &&
      std::string_view(first) == "chart_meta") {
    observedChartInsert.store(true, std::memory_order_relaxed);
  } else if (action == SQLITE_SELECT &&
             observedChartInsert.load(std::memory_order_relaxed)) {
    observedPostInsertSelect.store(true, std::memory_order_relaxed);
  } else if (action == SQLITE_READ && first != nullptr && second != nullptr &&
             std::string_view(first) == "chart_meta" &&
             std::string_view(second) == "path" &&
             observedPostInsertSelect.load(std::memory_order_relaxed)) {
    postInsertChartPathReads.fetch_add(1, std::memory_order_relaxed);
  }
  return SQLITE_OK;
}

int installPostInsertChartPathReadCounter(sqlite3 *database, char **,
                                          const sqlite3_api_routines *) {
  return sqlite3_set_authorizer(database, countPostInsertChartPathReadAuthorizer,
                                nullptr);
}

class ScopedPostInsertChartPathReadCounter {
public:
  ScopedPostInsertChartPathReadCounter() {
    sqlite3_reset_auto_extension();
    assert(sqlite3_auto_extension(reinterpret_cast<void (*)()>(
               installPostInsertChartPathReadCounter)) == SQLITE_OK);
  }

  ~ScopedPostInsertChartPathReadCounter() {
    countPostInsertChartPathReads.store(false, std::memory_order_relaxed);
    observedChartInsert.store(false, std::memory_order_relaxed);
    observedPostInsertSelect.store(false, std::memory_order_relaxed);
    postInsertChartPathReads.store(0, std::memory_order_relaxed);
    sqlite3_reset_auto_extension();
  }

  void start() {
    observedChartInsert.store(false, std::memory_order_relaxed);
    observedPostInsertSelect.store(false, std::memory_order_relaxed);
    postInsertChartPathReads.store(0, std::memory_order_relaxed);
    countPostInsertChartPathReads.store(true, std::memory_order_relaxed);
  }

  int stop() {
    countPostInsertChartPathReads.store(false, std::memory_order_relaxed);
    assert(observedChartInsert.load(std::memory_order_relaxed));
    return postInsertChartPathReads.load(std::memory_order_relaxed);
  }
};

void testStorageFailureLeavesNoChart() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  const auto databasePath = temporary.path() / "chart.db";
  writeChart(root, "sample", "Denied Scanner");
  ScopedInsertDenial denial;

  TestChartRepository repository(databasePath);
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  setMetadataRebuildRequired(databasePath, true);
  denyChartInsert.store(true, std::memory_order_relaxed);

  // A pending flush request must NOT be acknowledged when the scan fails to
  // commit: the caller's completion signal would otherwise claim durable
  // state that was never written.
  std::uint64_t flushCompleted = 0;
  ChartLibraryScanner scanner;
  const ChartScanResult result = scanner.ScanWithResult(
      *session, {root}, nullptr, nullptr, nullptr,
      []() -> std::uint64_t { return 7; },
      [&](std::uint64_t request) {
        if (request > flushCompleted) {
          flushCompleted = request;
        }
      });
  assert(result.changedCount == 0);
  assert(!result.completed);
  assert(!result.committed);
  assert(flushCompleted == 0);
  assert(session->CountAllChartMeta() == 0);
  denyChartInsert.store(false, std::memory_order_relaxed);
  assert(metadataRebuildRequired(databasePath));
}

void testScopedSamePathRefreshStorageFailureRollsBack() {
  TempDirectory temporary;
  const auto root = temporary.path() / "target";
  const auto chartPath = writeChart(root, "chart", "Before Failure");
  const auto missing = writeChart(root, "missing", "Removed Before Refresh");
  ScopedInsertDenial denial;
  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  ChartLibraryScanner scanner;
  assert(scanner.Scan(*session, {root}) == 2);
  assert(std::filesystem::remove(missing));
  const auto revision = repository.GetLibraryRevision();
  const std::array paths{chartPath};
  const auto before = session->SelectChartMetaByPaths(paths);
  writeChart(root, "chart", "After Failure");
  denyChartInsert.store(true);
  std::uint64_t acknowledged = 0;
  const auto failed = scanner.ScanScopedWithResult(*session, {root}, nullptr,
      nullptr, nullptr, [] { return 7; },
      [&](std::uint64_t request) { acknowledged = request; });
  denyChartInsert.store(false);
  assert(!failed.completed && !failed.committed);
  assert(acknowledged == 0);
  // The failed replacement must roll back the deletion staged alongside it.
  assert(session->CountAllChartMeta() == 2);
  assert(repository.GetLibraryRevision() == revision);
  const auto unchanged = session->SelectChartMetaByPaths(paths);
  assert(unchanged.records[0].meta.SHA256 == before.records[0].meta.SHA256);
  assert(unchanged.records[0].meta.Title == "Before Failure");
  assert(scanner.ScanScopedWithResult(*session, {root}).completed);
  assert(session->CountAllChartMeta() == 1);
  assert(session->SelectChartMetaByPaths(paths).records[0].meta.Title == "After Failure");
}

void testRebuildFlagClearFailureDoesNotReportCompletedScan() {
  TempDirectory temporary;
  const auto root = temporary.path() / "empty-library";
  const auto databasePath = temporary.path() / "chart.db";
  std::filesystem::create_directories(root);
  ScopedMetadataRebuildStateWriteDenial denial;

  TestChartRepository repository(databasePath);
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  setMetadataRebuildRequired(databasePath, true);
  denyMetadataRebuildStateWrite.store(true, std::memory_order_relaxed);

  ChartLibraryScanner scanner;
  const ChartScanResult result = scanner.ScanWithResult(*session, {root});
  assert(result.changedCount == 0);
  assert(!result.completed);
  assert(!result.committed);
  denyMetadataRebuildStateWrite.store(false, std::memory_order_relaxed);
  assert(metadataRebuildRequired(databasePath));
}

void testImportRefreshPreservesOfflineRootAndArchiveResume() {
  TempDirectory temporary;
  const auto root = temporary.path() / "existing";
  const auto added = temporary.path() / "added";
  writeChart(root, "retained", "Retained");
  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session && session->InsertEntry(root));
  ChartLibraryScanner scanner;
  assert(scanner.Scan(*session, {root}) == 1);
  const auto resume = root / "unfinished.zip";
  {
    auto batch = session->BeginScanBatch();
    assert(batch && batch->RecordCompletedArchive(root / "done.zip", 50, 10));
    assert(batch->CheckpointAndContinue(
        {.found = true, .phase = "archive", .subIndex = 17, .archivePath = resume}));
  }
  std::filesystem::rename(root, temporary.path() / "disconnected");
  writeChart(added, "imported", "Imported");
  writeZip(added / "imported.zip", {{"chart.bms", chartText("Inside")}});
  assert(session->InsertEntry(added));
  const auto imported = scanner.ScanWithResult(*session, {added});
  assert(imported.completed && imported.committed);
  const auto snapshot = session->LoadScanSnapshot();
  assert(snapshot.charts.size() == 3 && session->SelectAllEntries().size() == 2);
  assert(snapshot.checkpoint && snapshot.checkpoint->archivePath == resume &&
         snapshot.checkpoint->subIndex == 17);
  assert(std::ranges::any_of(snapshot.completedArchives, [&](const auto &done) {
    return done.path == root / "done.zip" && done.size == 50;
  }));
}

void testMissingFullScanRootPreservesMetadataRebuildState() {
  TempDirectory temporary;
  const auto root = temporary.path() / "disconnected-library";
  const auto databasePath = temporary.path() / "chart.db";

  TestChartRepository repository(databasePath);
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;
  const auto checkUnavailable = [&](const std::vector<std::filesystem::path> &roots) {
    setMetadataRebuildRequired(databasePath, true);
    const auto revision = repository.GetLibraryRevision();
    std::uint64_t flushCompleted = 0;
    const auto result = scanner.ScanWithResult(
        *session, roots, nullptr, nullptr, nullptr,
        []() -> std::uint64_t { return 5; },
        [&](std::uint64_t request) { flushCompleted = request; });
    assert(!result.completed && !result.committed);
    assert(result.changedCount == 0);
    assert(flushCompleted == 0);
    assert(repository.GetLibraryRevision() == revision);
    assert(metadataRebuildRequired(databasePath));
  };
  checkUnavailable({root});
  assert(hasArchiveLog(archive_file::debugLogLines(), root,
                       "Configured chart folder is unavailable"));

  // An archive makes a pending flush eligible for a checkpoint. It must
  // never make deletions from a disconnected library durable.
  const auto retained = writeChart(root, "known", "Disconnected");
  assert(scanner.Scan(*session, {root}) == 1);
  std::filesystem::rename(root, temporary.path() / "offline");
  const auto archive = writeZip(temporary.path() / "online.zip",
                                {{"new.bms", chartText("Online")}});
  checkUnavailable({archive, root});
  const auto snapshot = session->LoadScanSnapshot();
  assert(snapshot.charts.size() == 1);
  assert(snapshot.charts.front().BmsPath == retained);
  assert(!snapshot.checkpoint.has_value());
  assert(snapshot.archiveCache.empty() && snapshot.completedArchives.empty());
}

void assertPmsMapping(const bms_parser::Chart &chart, bool pms) {
  assert(chart.Meta.KeyMode == (pms ? 9 : 10));
  assert(chart.Meta.IsDP == !pms);
  assert(chart.Meta.TotalNotes == 4);
  assert(chart.Meta.TotalLongNotes == 1);
  assert(chart.Meta.TotalScratchNotes == 0);
  assert(chart.Meta.TotalBackSpinNotes == 0);
  std::vector<int> lanes;
  int heads = 0;
  int tails = 0;
  for (const auto *measure : chart.Measures) {
    for (const auto *timeline : measure->TimeLines) {
      for (auto *note : timeline->Notes) {
        if (!note) continue;
        lanes.push_back(note->Lane);
        if (!note->IsLongNote()) continue;
        const auto *ln = static_cast<const bms_parser::LongNote *>(note);
        if (ln->IsTail()) {
          ++tails;
          assert(ln->Head && ln->Head->Tail == ln);
          assert(ln->Head->Timeline->Timing == 2000000);
        } else {
          ++heads;
          assert(ln->Tail && ln->Tail->Head == ln);
          assert(ln->Tail->Timeline->Timing == 3000000);
        }
        assert(ln->Lane == 1);
      }
    }
  }
  assert(lanes == (pms ? std::vector<int>{0, 5, 8, 1, 1}
                      : std::vector<int>{0, 9, 12, 1, 1}));
  assert(heads == 1 && tails == 1);
}

void testBmsonLibraryAndArchiveLoading() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  std::filesystem::create_directories(root);
  const std::string modern = R"({"version":"1.0.0","info":{"title":"Modern bmson","init_bpm":120,"mode_hint":"popn-5k"},"sound_channels":[{"name":"stem.wav","notes":[{"x":5,"y":240}]}]})";
  const std::string legacy = R"({"info":{"title":"Legacy bmson","initBPM":120},"soundChannel":[{"name":"stem.wav","notes":[{"x":8,"y":240}]}]})";
  const auto regular = root / "chart.BMSON";
  std::ofstream(regular) << modern;
  const auto archive = writeZip(root / "charts.zip", {{"nested/chart.bmson", legacy}});
  const auto archived = archive_file::makeVirtualPath(archive, "nested/chart.bmson");
  std::atomic_bool cancelled{false};
  for (const auto &path : {regular, archived}) {
    bms_parser::Parser parser;
    bms_parser::Chart *raw = nullptr;
    archive_file::parseChart(parser, path, &raw, false, false, cancelled);
    const std::unique_ptr<bms_parser::Chart> chart(raw);
    assert(chart && chart->Meta.TotalNotes == 1 && !chart->WavSlices.empty());
    assert(chart->Meta.BmsPath == path && chart->Meta.Folder == path.parent_path());
    assert(chart->Meta.GetTotalLaneCount() == (path == regular ? 5 : 8));
  }
  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session && session->InsertEntry(root));
  ChartLibraryScanner scanner;
  assert(scanner.ScanWithResult(*session, {root}).completed);
  const std::vector<std::filesystem::path> paths{regular, archived};
  session.reset();
  session = repository.OpenSession();
  assert(session);
  const auto records = session->SelectChartMetaByPaths(paths);
  assert(records.records.size() == 2);
  for (const auto &record : records.records) {
    const bool isPopn = record.meta.BmsPath == regular;
    assert(record.meta.KeyMode == (isPopn ? 9 : 7) && record.meta.TotalNotes == 1);
    assert(record.meta.GetTotalLaneCount() == (isPopn ? 5 : 8));
    assert(record.meta.PlayLength == 500000);
    assert(record.meta.Total == 100);
    assert(record.meta.TotalIsRelative == (record.meta.BmsPath == regular));
  }
}

void testCachedArchiveDiscoversBmsonWithoutReplacingExistingCharts(
    bool interruptAfterCheckpoint) {
  TempDirectory temporary;
  const auto archivePath = writeZip(temporary.path() / "mixed.zip",
      {{"existing.bms", chartText("Existing BMS")},
       {"new.BMSON", R"({"version":"1.0.0","info":{"title":"New bmson","init_bpm":120,"mode_hint":"keyboard-24k-double"},"sound_channels":[{"name":"stem.wav","notes":[{"x":52,"y":240}]}]})"}});
  const auto existingPath = archive_file::makeVirtualPath(archivePath, "existing.bms");
  const auto newPath = archive_file::makeVirtualPath(archivePath, "new.BMSON");
  const std::array existingPaths{existingPath};
  const std::array newPaths{newPath};
  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session && session->InsertEntry(archivePath));
  ChartLibraryScanner scanner;
  assert(scanner.ScanWithResult(*session, {archivePath}).completed);
  const auto original = session->SelectChartMetaByPaths(existingPaths);
  assert(original.records.size() == 1);

  // Cover both the pre-bmson cache and the first bmson decoder, which rejected
  // keyboard modes. Preserve an old completed-archive marker as well.
  const int cachedVersion = interruptAfterCheckpoint ? 0 : 1;
  // The archive/index identity stays unchanged; only the newly recognized
  // entry is absent from the database.
  sqlite3 *database = nullptr;
  assert(sqlite3_open(repository.DatabasePath().string().c_str(), &database) == SQLITE_OK);
  const std::string cachedState =
      "DELETE FROM chart_meta WHERE title='New bmson';"
      "UPDATE chart_meta SET title='Preserved metadata', add_date=123456;"
      "UPDATE archive_scan_cache SET chart_count=1, recognition_version=" + std::to_string(cachedVersion) + ";"
      "INSERT INTO chart_scan_completed_archive(archive_path,archive_size,mtime_ns) "
      "SELECT path,archive_size,mtime_ns FROM archive_scan_cache;"
      "CREATE TRIGGER preserve_existing_chart_delete BEFORE DELETE ON chart_meta "
      "WHEN OLD.title='Preserved metadata' BEGIN SELECT RAISE(ABORT,'existing chart deleted'); END;"
      "CREATE TRIGGER preserve_existing_chart_metadata BEFORE UPDATE OF title ON chart_meta "
      "WHEN OLD.title='Preserved metadata' BEGIN SELECT RAISE(ABORT,'existing chart reparsed'); END;";
  assert(sqlite3_exec(database, cachedState.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK);
  assert(sqlite3_close(database) == SQLITE_OK);

  int parseTotal = 0;
  std::stop_source stop;
  const auto stopToken = stop.get_token();
  const auto refreshed = scanner.ScanWithResult(*session, {archivePath}, &stopToken,
      [&](const ChartScanProgress &progress) {
        if (progress.stage == ChartScanProgressStage::ParsingCharts) {
          parseTotal = progress.total;
        }
      }, nullptr,
      [&]() -> std::uint64_t {
        return interruptAfterCheckpoint && parseTotal > 0 ? 1 : 0;
      },
      [&](std::uint64_t request) {
        if (interruptAfterCheckpoint && request == 1) stop.request_stop();
      });
  assert(refreshed.completed == !interruptAfterCheckpoint);
  assert(refreshed.committed);
  assert(parseTotal == 1);
  const auto preserved = session->SelectChartMetaByPaths(existingPaths);
  assert(preserved.records.size() == 1);
  assert(preserved.records.front().meta.Title == "Preserved metadata");
  assert(preserved.records.front().meta.SHA256 == original.records.front().meta.SHA256);
  assert(preserved.records.front().addDateSeconds == 123456);
  const auto discovered = session->SelectChartMetaByPaths(newPaths);
  assert(discovered.records.size() == 1);
  assert(discovered.records.front().meta.Title == "New bmson");
  assert(discovered.records.front().meta.TotalIsRelative);
  assert(discovered.records.front().meta.KeyMode == 48);
  assert(discovered.records.front().meta.IsDP);
  assert(discovered.records.front().meta.TotalScratchNotes == 1);
  if (interruptAfterCheckpoint) {
    const auto interrupted = session->LoadScanSnapshot();
    assert(interrupted.checkpoint.has_value());
    assert(interrupted.archiveCache.front().recognitionVersion == cachedVersion);
    // All newly found charts are already durable, but the recognition-version
    // write was interrupted. Resume must finalize the cache without reparsing.
    int resumedParses = 0;
    const auto resumed = scanner.ScanWithResult(*session, {archivePath}, nullptr,
        [&](const ChartScanProgress &progress) {
          if (progress.stage == ChartScanProgressStage::ParsingCharts) ++resumedParses;
        });
    assert(resumed.completed && resumed.committed && resumedParses == 0);
    assert(!session->LoadScanSnapshot().checkpoint.has_value());
  }
  auto snapshot = session->LoadScanSnapshot();
  assert(snapshot.archiveCache.size() == 1);
  assert(snapshot.archiveCache.front().chartCount == 2);
  assert(snapshot.archiveCache.front().recognitionVersion > cachedVersion);

  const auto indexScanCount = [&] {
    const auto lines = archive_file::debugLogLines();
    return std::count_if(lines.begin(), lines.end(), [&](const auto &line) {
      return line.find("Scanning archive for BMS charts: " + archivePath.string()) != std::string::npos;
    });
  };
  const auto scansBefore = indexScanCount();
  // Reopen the session so the cheap path depends on the persisted version.
  session.reset();
  session = repository.OpenSession();
  assert(session);
  int parsedAgain = 0;
  const auto next = scanner.ScanWithResult(*session, {archivePath}, nullptr,
      [&](const ChartScanProgress &progress) {
        if (progress.stage == ChartScanProgressStage::ParsingCharts) ++parsedAgain;
      });
  assert(next.completed);
  assert(parsedAgain == 0 && indexScanCount() == scansBefore);
  assert(session->CountAllChartMeta() == 2);
}

void testPmsFormatSurvivesBufferedChartLoading() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  std::filesystem::create_directories(root);
  const std::string text = pms_scan_baseline::chart;
  const std::vector<unsigned char> bytes(text.begin(), text.end());
  const std::vector<std::string> names{"lower.pms", "upper.PMS", "ordinary.bms"};
  std::vector<std::filesystem::path> paths;
  std::vector<std::pair<std::string, std::string>> entries;
  for (const auto &name : names) {
    const auto path = root / name;
    std::ofstream(path, std::ios::binary) << text;
    paths.push_back(path);
    entries.emplace_back("nested/" + name, text);
  }
  // A .pms directory in the outer path must not turn inner BMS into PMS;
  // the .zip suffix must not turn inner PMS into BMS.
  const auto archive = writeZip(root / "outer.pms" / "charts.zip", entries);
  for (const auto &name : names) {
    paths.push_back(archive_file::makeVirtualPath(archive, "nested/" + name));
  }
  std::atomic_bool cancelled{false};
  for (const auto &path : paths) {
    const bool pms = path.extension() != ".bms";
    bms_parser::Parser parser;
    parser.SetRandomSeed(1);
    bms_parser::Chart *raw = nullptr;
    archive_file::parseChart(parser, path, &raw, false, false, cancelled);
    const std::unique_ptr<bms_parser::Chart> chart(raw);
    assert(chart);
    assertPmsMapping(*chart, pms);
    assert(chart->Meta.BmsPath == path);
    assert(chart->Meta.Folder == path.parent_path());
    const auto buffered = play_options::parseChartBytes(
        path, bytes, 1U, std::nullopt, std::nullopt, cancelled);
    assert(buffered);
    assertPmsMapping(*buffered, pms);
    assert(buffered->Meta.BmsPath == path);
  }
  // SAF chart bytes carry a logical display filename, never a content URI.
  for (const auto &name : names) {
    const auto logical = std::filesystem::path("@androidtree@") /
                         "0123456789abcdef" / "Library" / name;
    const auto buffered = play_options::parseChartBytes(
        logical, bytes, 1U, std::nullopt, std::nullopt, cancelled);
    assert(buffered);
    assertPmsMapping(*buffered, logical.extension() != ".bms");
    assert(buffered->Meta.BmsPath == logical);
    assert(buffered->Meta.Folder == logical.parent_path());
  }
  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session && session->InsertEntry(root));
  ChartLibraryScanner scanner;
  assert(scanner.ScanWithResult(*session, {root}).completed);
  const auto records = session->SelectChartMetaByPaths(paths);
  assert(records.records.size() == paths.size());
  for (const auto &record : records.records) {
    const auto &meta = record.meta;
    const bool pms = meta.BmsPath.extension() != ".bms";
    assert(meta.KeyMode == (pms ? 9 : 10));
    assert(meta.TotalNotes == 4 && meta.TotalLongNotes == 1);
    assert(meta.TotalScratchNotes == 0 && meta.TotalBackSpinNotes == 0);
    assert(meta.PlayLength == 3000000);
  }
}

void testHistoricalPmsMetadataRebuildsUnchangedSources() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  std::filesystem::create_directories(root);
  const auto ordinary = root / "mapping.pms";
  std::ofstream(ordinary, std::ios::binary) << pms_scan_baseline::chart;
  const auto archive = writeZip(root / "same.zip",
      {{"mapping.PMS", pms_scan_baseline::chart}});
  const auto archived = archive_file::makeVirtualPath(archive, "mapping.PMS");
  const std::array paths{ordinary, archived};
  const auto archiveSize = std::filesystem::file_size(archive);
  const auto archiveTime = std::filesystem::last_write_time(archive);
  const auto ordinaryTime = std::filesystem::last_write_time(ordinary);
  const auto databasePath = temporary.path() / "chart.db";
  ChartLibraryScanner scanner;
  {
    TestChartRepository repository(databasePath);
    assert(repository.EnsureReady());
    auto session = repository.OpenSession();
    assert(session && session->InsertEntry(root));
    assert(scanner.ScanWithResult(*session, {root}).completed);
    assert(session->CountAllChartMeta() == 2);
    sqlite3 *database = nullptr;
    assert(sqlite3_open(databasePath.string().c_str(), &database) == SQLITE_OK);
    sqlite3_stmt *statement = nullptr;
    assert(sqlite3_prepare_v2(database,
        "UPDATE chart_meta SET keys=?,total_notes=?,total_long_notes=?,"
        "length=?,add_date=123456 WHERE path=?", -1, &statement, nullptr) == SQLITE_OK);
    for (std::size_t i = 0; i < paths.size(); ++i) {
      const std::string path = chart_storage_identity::StoredPathText(paths[i]);
      sqlite3_bind_int(statement, 1, i == 0 ? pms_scan_baseline::ordinaryKeys
                                           : pms_scan_baseline::archivedKeys);
      sqlite3_bind_int(statement, 2, pms_scan_baseline::notes);
      sqlite3_bind_int(statement, 3, pms_scan_baseline::longNotes);
      sqlite3_bind_int64(statement, 4, pms_scan_baseline::playLength);
      sqlite3_bind_text(statement, 5, path.c_str(), -1, SQLITE_TRANSIENT);
      assert(sqlite3_step(statement) == SQLITE_DONE);
      assert(sqlite3_changes(database) == 1);
      assert(sqlite3_reset(statement) == SQLITE_OK);
    }
    assert(sqlite3_finalize(statement) == SQLITE_OK);
    assert(sqlite3_exec(database, "PRAGMA user_version=12", nullptr, nullptr,
                        nullptr) == SQLITE_OK);
    assert(sqlite3_close(database) == SQLITE_OK);
    const auto oldRecords = session->SelectChartMetaByPaths(paths);
    assert(oldRecords.records.size() == 2);
    for (const auto &record : oldRecords.records) {
      assert(record.meta.KeyMode == (record.meta.BmsPath == ordinary ? 9 : 10));
      assert(record.meta.SHA256 == pms_scan_baseline::sha256);
    }
  }
  {
    TestChartRepository repository(databasePath);
    assert(repository.EnsureReady());
    auto session = repository.OpenSession();
    assert(session && session->CountAllChartMeta() == 0);
    assert(metadataRebuildRequired(databasePath));
    assert(scanner.ScanWithResult(*session, {root}).completed);
    assert(!metadataRebuildRequired(databasePath));
    const auto records = session->SelectChartMetaByPaths(paths);
    assert(records.records.size() == 2);
    for (const auto &record : records.records) {
      assert(record.meta.KeyMode == 9);
      assert(record.meta.SHA256 == pms_scan_baseline::sha256);
      assert(record.meta.TotalNotes == pms_scan_baseline::notes);
      assert(record.meta.TotalLongNotes == pms_scan_baseline::longNotes);
      assert(record.meta.PlayLength == pms_scan_baseline::playLength);
      assert(record.addDateSeconds == 123456);
    }
  }
  {
    TestChartRepository repository(databasePath);
    assert(repository.EnsureReady());
    auto session = repository.OpenSession();
    assert(session && session->CountAllChartMeta() == 2);
    assert(scanner.Scan(*session, {root}) == 0);
    assert(!metadataRebuildRequired(databasePath));
  }
  assert(std::filesystem::file_size(archive) == archiveSize);
  assert(std::filesystem::last_write_time(archive) == archiveTime);
  assert(std::filesystem::last_write_time(ordinary) == ordinaryTime);
}

void testParserUpgradeRebuildsUnchangedSources() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  const auto looseRoot = root / "loose";
  const auto ordinary = writeChart(looseRoot, "chart", "Parser migration loose");
  const auto archive = writeZip(root / "same.zip",
      {{"chart.bms", chartText("Parser migration archive")}});
  const auto archived = archive_file::makeVirtualPath(archive, "chart.bms");
  const std::array paths{ordinary, archived};
  const auto archiveSize = std::filesystem::file_size(archive);
  const auto archiveTime = std::filesystem::last_write_time(archive);
  const auto ordinaryTime = std::filesystem::last_write_time(ordinary);
  const auto databasePath = temporary.path() / "chart.db";
  ChartLibraryScanner scanner;
  {
    TestChartRepository repository(databasePath);
    assert(repository.EnsureReady());
    auto session = repository.OpenSession();
    assert(session && session->InsertEntry(root));
    assert(scanner.ScanWithResult(*session, {root}).completed);
    assert(session->CountAllChartMeta() == 2);
  }
  {
    sqlite3 *database = nullptr;
    assert(sqlite3_open(databasePath.string().c_str(), &database) == SQLITE_OK);
    // Simulate stale semantic metadata without touching either source or the
    // archive's cache identity. Exact historical parser comparisons are separate.
    assert(sqlite3_exec(database,
        "UPDATE chart_meta SET total_notes=777,keys=14,add_date=123456;"
        "PRAGMA user_version=12", nullptr, nullptr, nullptr) == SQLITE_OK);
    assert(sqlite3_close(database) == SQLITE_OK);
  }
  {
    TestChartRepository repository(databasePath);
    assert(repository.EnsureReady());
    auto session = repository.OpenSession();
    assert(session && session->CountAllChartMeta() == 0);
    assert(metadataRebuildRequired(databasePath));
    std::stop_source stop;
    stop.request_stop();
    const auto token = stop.get_token();
    assert(!scanner.ScanWithResult(*session, {root}, &token).completed);
    assert(metadataRebuildRequired(databasePath));
    const auto disconnected = temporary.path() / "offline";
    std::filesystem::rename(root, disconnected);
    assert(!scanner.ScanWithResult(*session, {root}).completed);
    assert(metadataRebuildRequired(databasePath));
    std::filesystem::rename(disconnected, root);
    assert(scanner.ScanScopedWithResult(*session, {looseRoot}).completed);
    assert(session->CountAllChartMeta() == 1);
    assert(metadataRebuildRequired(databasePath));
  }
  {
    TestChartRepository repository(databasePath);
    assert(repository.EnsureReady());
    auto session = repository.OpenSession();
    assert(session && session->CountAllChartMeta() == 1);
    assert(scanner.ScanWithResult(*session, {root}).completed);
    assert(!metadataRebuildRequired(databasePath));
    const auto records = session->SelectChartMetaByPaths(paths);
    assert(records.records.size() == 2);
    for (const auto &record : records.records) {
      std::atomic_bool cancelled{false};
      bms_parser::Parser parser;
      bms_parser::Chart *raw = nullptr;
      archive_file::parseChart(parser, record.meta.BmsPath, &raw, false, false,
                               cancelled);
      const std::unique_ptr<bms_parser::Chart> parsed(raw);
      assert(parsed);
      assert(record.meta.KeyMode == parsed->Meta.KeyMode);
      assert(record.meta.TotalNotes == parsed->Meta.TotalNotes);
      assert(record.meta.TotalNotes != 777);
      assert(record.addDateSeconds == 123456);
    }
  }
  {
    TestChartRepository repository(databasePath);
    assert(repository.EnsureReady());
    auto session = repository.OpenSession();
    assert(session && session->CountAllChartMeta() == 2);
    assert(scanner.Scan(*session, {root}) == 0);
    assert(!metadataRebuildRequired(databasePath));
  }
  assert(std::filesystem::file_size(archive) == archiveSize);
  assert(std::filesystem::last_write_time(archive) == archiveTime);
  assert(std::filesystem::last_write_time(ordinary) == ordinaryTime);
}

void testPartialLibraryFullScanPreservesMetadataRebuildState() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  const auto first = root / "first";
  const auto second = root / "second";
  writeChart(first, "chart", "First");
  writeChart(second, "chart", "Second");
  const auto databasePath = temporary.path() / "chart.db";
  TestChartRepository repository(databasePath);
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session && session->InsertEntry(root));
  setMetadataRebuildRequired(databasePath, true);

  ChartLibraryScanner scanner;
  assert(scanner.ScanWithResult(*session, {first}).completed);
  assert(session->CountAllChartMeta() == 1);
  assert(metadataRebuildRequired(databasePath));
  // An unchanged subfolder refresh still cannot finish a library migration.
  assert(scanner.ScanWithResult(*session, {first}).completed);
  assert(metadataRebuildRequired(databasePath));
  assert(scanner.ScanWithResult(*session, {root}).completed);
  assert(session->CountAllChartMeta() == 2);
  assert(!metadataRebuildRequired(databasePath));
}

void testAddedScanStorageFailureDoesNotQualifyExistingChart() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  writeChart(root, "sample", "Existing Scanner");

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  ChartLibraryScanner scanner;
  {
    auto session = repository.OpenSession();
    assert(session.has_value());
    assert(scanner.ScanAdded(*session, {root}) == 1);
    assert(session->CountAllChartMeta() == 1);
  }

  ScopedInsertDenial denial;
  auto deniedSession = repository.OpenSession();
  assert(deniedSession.has_value());
  denyChartInsert.store(true, std::memory_order_relaxed);

  const ChartScanResult result =
      scanner.ScanAddedWithResult(*deniedSession, {root});
  assert(!result.completed);
  assert(!result.committed);
  assert(deniedSession->CountAllChartMeta() == 1);
}

void testAddedScanParseFailureDoesNotQualifyExistingChart() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  const auto chartPath = writeChart(root, "sample", "Existing Parser");

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;
  const ChartScanResult initial = scanner.ScanAddedWithResult(*session, {root});
  assert(initial.completed);
  assert(initial.committed);
  assert(initial.upsertedChartPaths.size() == 1);

  {
    std::ofstream invalidChart(chartPath);
    invalidChart << "#TITLE Invalid replacement\n";
  }
  const ChartScanResult failedParse =
      scanner.ScanAddedWithResult(*session, {root});
  assert(failedParse.completed);
  assert(failedParse.committed);
  assert(failedParse.upsertedChartPaths.empty());
  assert(session->CountAllChartMeta() == 1);

  // A scoped pass can retire a confirmed non-chart, but only after the
  // requested traversal completes. An empty random branch is inconclusive.
  std::stop_source stop;
  const auto token = stop.get_token();
  const auto cancelled = scanner.ScanScopedWithResult(*session, {root}, &token,
      [&](const auto &progress) {
        if (progress.stage == ChartScanProgressStage::ParsingCharts) stop.request_stop();
      });
  assert(!cancelled.completed && session->CountAllChartMeta() == 1);
  std::ofstream(chartPath) << "#TITLE Random branch\n#RANDOM 1\n#IF 2\n#00111:01\n#ENDIF\n#ENDRANDOM\n";
  assert(scanner.ScanScopedWithResult(*session, {root}).completed);
  assert(session->CountAllChartMeta() == 1);
  std::ofstream(chartPath) << "#TITLE Mine-only replacement\n#BPM 120\n#001D1:01\n";
  assert(scanner.ScanScopedWithResult(*session, {root}).completed);
  const auto mine = session->SelectChartMetaByPaths(std::array{chartPath}).records.at(0);
  assert(mine.meta.TotalLandmineNotes == 1 && mine.meta.TotalNotes == 0);
  std::ofstream(chartPath) << "#TITLE No more notes\n";
  const auto removed = scanner.ScanScopedWithResult(*session, {root});
  assert(removed.completed && removed.committed && removed.changedCount == 1);
  assert(session->CountAllChartMeta() == 0);
  writeChart(root, "sample", "Existing Parser");
  assert(scanner.Scan(*session, {root}) == 1);
  std::ofstream(chartPath) << "#TITLE No notes on ordinary refresh\n";
  assert(scanner.Scan(*session, {root}) == 1 && session->CountAllChartMeta() == 0);
}

void testArchiveChartCountReportsStorageReadFailure() {
  TempDirectory temporary;
  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  ScopedChartReadDenial denial;
  auto session = repository.OpenSession();
  assert(session.has_value());
  auto batch = session->BeginScanBatch();
  assert(batch.has_value());
  denyChartRead.store(true, std::memory_order_relaxed);

  assert(!batch->CountChartsInArchive(temporary.path() / "archive.zip")
              .has_value());
}

void testDeleteChartsInArchiveRemovesOnlyArchiveCharts() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  std::filesystem::create_directories(root);
  // Archive chart lives in a nested inner folder; a sibling directory with a
  // name that shares the archive's prefix must not be affected.
  const auto archivePath = writeZip(
      root / "prefix%_.zip",
      {{"pack/inside.bms", chartText("Archive Inside")}});
  writeChart(root / "prefix%_other", "loose", "Loose Chart");

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  auto batch = session->BeginScanBatch();
  assert(batch.has_value());

  assert(batch->UpsertArchiveCache({.path = archivePath,
                                    .solid = false,
                                    .uncompressedSize = 0,
                                    .fileCount = 1,
                                    .chartCount = 1}));
  bms_parser::ChartMeta archiveChart;
  archiveChart.BmsPath = archive_file::makeVirtualPath(
      archivePath, std::filesystem::path("pack/inside.bms"));
  archiveChart.MD5 = "aabbccddeeff00112233445566778899";
  archiveChart.SHA256 = "00112233445566778899aabbccddeeff"
                        "00112233445566778899aabbccddeeff";
  archiveChart.Title = "Archive Inside";
  assert(batch->UpsertChart(archiveChart, std::nullopt, false, {}));

  bms_parser::ChartMeta looseChart;
  looseChart.BmsPath = (root / "prefix%_other" / "loose.bms").lexically_normal();
  looseChart.MD5 = "ffeeddccbbaa99887766554433221100";
  looseChart.SHA256 = "ffeeddccbbaa99887766554433221100"
                      "ffeeddccbbaa99887766554433221100";
  looseChart.Title = "Loose Chart";
  assert(batch->UpsertChart(looseChart, std::nullopt, false, {}));
  assert(batch->Commit());

  assert(session->CountAllChartMeta() == 2);
  auto deleteBatch = session->BeginScanBatch();
  assert(deleteBatch.has_value());
  assert(deleteBatch->DeleteChartsInArchive(archivePath));
  assert(deleteBatch->Commit());
  assert(session->CountAllChartMeta() == 1);
  std::vector<bms_parser::ChartMeta> remaining;
  session->SelectAllChartMeta(remaining);
  assert(remaining.size() == 1);
  assert(remaining.front().Title == "Loose Chart");
}

void testDeleteChartsInArchiveMultibyteArchivePath() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  std::filesystem::create_directories(root);
  // Non-ASCII archive paths exercise the SQL range bound with actual UTF-8
  // bytes; the delete must still remove only the archive's charts.
  const auto archivePath =
      writeZip(root / "音楽-パック.zip",
               {{"子フォルダ/inside.bms", chartText("Archive Inside")}});
  writeChart(root / "音楽-パック_other", "loose", "Loose Chart");

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  auto batch = session->BeginScanBatch();
  assert(batch.has_value());

  bms_parser::ChartMeta archiveChart;
  archiveChart.BmsPath = archive_file::makeVirtualPath(
      archivePath, std::filesystem::path("子フォルダ/inside.bms"));
  archiveChart.MD5 = "aabbccddeeff00112233445566778899";
  archiveChart.SHA256 = "00112233445566778899aabbccddeeff"
                        "00112233445566778899aabbccddeeff";
  archiveChart.Title = "Archive Inside";
  assert(batch->UpsertChart(archiveChart, std::nullopt, false, {}));

  bms_parser::ChartMeta looseChart;
  looseChart.BmsPath =
      (root / "音楽-パック_other" / "loose.bms").lexically_normal();
  looseChart.MD5 = "ffeeddccbbaa99887766554433221100";
  looseChart.SHA256 = "ffeeddccbbaa99887766554433221100"
                      "ffeeddccbbaa99887766554433221100";
  looseChart.Title = "Loose Chart";
  assert(batch->UpsertChart(looseChart, std::nullopt, false, {}));
  assert(batch->Commit());

  assert(session->CountAllChartMeta() == 2);
  auto deleteBatch = session->BeginScanBatch();
  assert(deleteBatch.has_value());
  assert(deleteBatch->DeleteChartsInArchive(archivePath));
  assert(deleteBatch->Commit());
  assert(session->CountAllChartMeta() == 1);
  std::vector<bms_parser::ChartMeta> remaining;
  session->SelectAllChartMeta(remaining);
  assert(remaining.size() == 1);
  assert(remaining.front().Title == "Loose Chart");
}

void testUpdateSourcePreferenceInArchiveTargetsOnlyArchiveCharts() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  std::filesystem::create_directories(root);
  // Two charts live inside the archive's virtual path under a nested inner
  // folder; a sibling directory sharing the archive's textual prefix must not
  // have its preference touched. The archive name carries special characters
  // (% # and a space) so the bounded range scan is exercised on a raw prefix.
  const auto archivePath = writeZip(
      root / "special-%# prefix.zip",
      {{"pack/one.bms", chartText("Archive One")},
       {"pack/two.bms", chartText("Archive Two")}});
  writeChart(root / "special-%# prefix-other", "loose", "Loose Chart");

  const auto databasePath = temporary.path() / "chart.db";
  TestChartRepository repository(databasePath);
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  auto batch = session->BeginScanBatch();
  assert(batch.has_value());

  assert(batch->UpsertArchiveCache({.path = archivePath,
                                    .solid = false,
                                    .uncompressedSize = 0,
                                    .fileCount = 2,
                                    .chartCount = 2}));
  const std::filesystem::path archiveChartOne = archive_file::makeVirtualPath(
      archivePath, std::filesystem::path("pack/one.bms"));
  const std::filesystem::path archiveChartTwo = archive_file::makeVirtualPath(
      archivePath, std::filesystem::path("pack/two.bms"));
  const std::filesystem::path looseChartPath =
      (root / "special-%# prefix-other" / "loose.bms").lexically_normal();
  const auto addChart = [&](const std::filesystem::path &chartPath,
                            const std::string &title,
                            const std::string &hash) {
    bms_parser::ChartMeta chart;
    chart.BmsPath = chartPath;
    chart.MD5 = hash;
    chart.SHA256 = hash + hash;
    chart.Title = title;
    assert(batch->UpsertChart(chart, std::nullopt, false, {}));
  };
  addChart(archiveChartOne, "Archive One", "aabbccddeeff00112233445566778899");
  addChart(archiveChartTwo, "Archive Two", "bbccddeeff00112233445566778899aa");
  addChart(looseChartPath, "Loose Chart", "ffeeddccbbaa99887766554433221100");
  assert(batch->Commit());

  assert(session->CountAllChartMeta() == 3);
  auto updateBatch = session->BeginScanBatch();
  assert(updateBatch.has_value());
  assert(updateBatch->UpdateSourcePreferenceInArchive(archivePath, 1, 4096));
  assert(updateBatch->Commit());

  const StoredChartColumns one =
      readStoredChartColumns(databasePath, archiveChartOne);
  const StoredChartColumns two =
      readStoredChartColumns(databasePath, archiveChartTwo);
  const StoredChartColumns loose =
      readStoredChartColumns(databasePath, looseChartPath);
  assert(one.exists);
  assert(one.sourcePriority == 1);
  assert(one.sourceArchiveSize == 4096);
  assert(two.exists);
  assert(two.sourcePriority == 1);
  assert(two.sourceArchiveSize == 4096);
  // The sibling directory sharing the archive path's textual prefix is not
  // part of the archive scope; its preference keeps the default inserted value.
  assert(loose.exists);
  assert(loose.sourcePriority == 0);
  assert(loose.sourceArchiveSize == 0);
}

void testArchiveStorageFailureDoesNotWriteCache() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  const auto archivePath = writeZip(
      root / "denied.zip", {{"inside.bms", chartText("Denied Archive")}});
  ScopedInsertDenial denial;

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  denyChartInsert.store(true, std::memory_order_relaxed);

  ChartLibraryScanner scanner;
  assert(scanner.Scan(*session, {archivePath}) >= 0);
  const ChartScanSnapshot snapshot = session->LoadScanSnapshot();
  assert(snapshot.charts.empty());
  assert(snapshot.archiveCache.empty());
}

void testMixedOrdinaryAndArchiveEntitiesIndexExactlyOnce() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  const auto archiveA = writeZip(root / "00-archive.zip",
                                 {{"inside-a.bms", chartText("Archive A")}});
  const auto ordinaryA = writeChart(root, "10-ordinary-a", "Ordinary A");
  const auto ordinaryB = writeChart(root, "20-ordinary-b", "Ordinary B");
  const auto archiveB = writeZip(root / "30-archive.zip",
                                 {{"inside-b.bms", chartText("Archive B")}});

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;

  const std::vector<std::filesystem::path> roots{archiveA, ordinaryA, ordinaryB,
                                                 archiveB};
  assert(scanner.Scan(*session, roots) == 6);
  assert(session->CountAllChartMeta() == 4);
  const ChartScanSnapshot snapshot = session->LoadScanSnapshot();
  assert(snapshot.archiveCache.size() == 2);
  assert(scanner.Scan(*session, roots) == 0);
  assert(session->CountAllChartMeta() == 4);
}

void testArchiveIndexProgressFollowsFolderTraversal() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  writeZip(root / "progress.zip",
           {{"inside.bms", chartText("Progress Archive")}});

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;

  std::vector<ChartScanProgressStage> stages;
  assert(scanner.Scan(*session, {root}, nullptr,
                      [&](const ChartScanProgress &progress) {
                        if (stages.empty() || stages.back() != progress.stage) {
                          stages.push_back(progress.stage);
                        }
                      }) == 2);

  const auto scanning =
      std::find(stages.begin(), stages.end(),
                ChartScanProgressStage::ScanningRoots);
  const auto indexing =
      std::find(stages.begin(), stages.end(),
                ChartScanProgressStage::IndexingArchives);
  const auto preparing =
      std::find(stages.begin(), stages.end(),
                ChartScanProgressStage::PreparingUpdates);
  assert(scanning != stages.end());
  assert(indexing != stages.end());
  assert(preparing != stages.end());
  assert(scanning < indexing);
  assert(indexing < preparing);
}

void testManySmallArchivesPreserveDiscoveryOrderAndCache() {
  constexpr int kArchiveCount = 6;
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  std::vector<std::filesystem::path> roots;
  std::map<std::string, std::string> expectedArchiveByTitle;
  for (int index = 0; index < kArchiveCount; ++index) {
    const std::string stem = "archive-" + std::to_string(index);
    const std::string title = "Archive Chart " + std::to_string(index);
    const auto archivePath = writeZip(
        root / (stem + ".zip"),
        {{"inside-" + std::to_string(index) + ".bms", chartText(title)}});
    roots.push_back(archivePath);
    expectedArchiveByTitle.emplace(title, archivePath.filename().string());
  }

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;

  assert(scanner.Scan(*session, roots) == kArchiveCount * 2);
  assert(session->CountAllChartMeta() == kArchiveCount);
  const ChartScanSnapshot snapshot = session->LoadScanSnapshot();
  assert(snapshot.archiveCache.size() == kArchiveCount);
  assert(snapshot.charts.size() == kArchiveCount);
  for (const auto &chart : snapshot.charts) {
    const auto expected = expectedArchiveByTitle.find(chart.Title);
    assert(expected != expectedArchiveByTitle.end());
    assert(chart.BmsPath.generic_string().find(expected->second) !=
           std::string::npos);
  }
  const auto logLines = archive_file::debugLogLines();
  for (const auto &archive : roots) {
    assert(hasArchiveLog(logLines, archive,
                         "Prefetching indexed archive chart batch:"));
    assert(!hasArchiveLog(logLines, archive,
                          "Queued bounded DB archive chart batch parse:"));
  }
  assert(scanner.Scan(*session, roots) == 0);
}

void testNormalArchiveScanDoesNotRecountStoredRows() {
  constexpr int kArchiveCount = 6;
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  std::vector<std::filesystem::path> roots;
  for (int index = 0; index < kArchiveCount; ++index) {
    roots.push_back(writeZip(
        root / ("count-reuse-" + std::to_string(index) + ".zip"),
        {{"chart.bms", chartText("Count Reuse " + std::to_string(index))}}));
  }

  ScopedPostInsertChartPathReadCounter readCounter;
  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;

  readCounter.start();
  assert(scanner.Scan(*session, roots) == kArchiveCount * 2);
  assert(readCounter.stop() == 0);

  const ChartScanSnapshot snapshot = session->LoadScanSnapshot();
  assert(snapshot.charts.size() == kArchiveCount);
  assert(snapshot.archiveCache.size() == kArchiveCount);
  for (const auto &cache : snapshot.archiveCache) {
    assert(cache.chartCount == 1);
  }
}

void testMultiEntryArchivePreservesPreparedResultOrderAndCache() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  const auto archivePath =
      writeZip(root / "multi-chart.zip",
               {{"alpha/first.bms", chartText("First Archive Entry")},
                {"beta/second.bms", chartText("Second Archive Entry")},
                {"gamma/third.bms", chartText("Third Archive Entry")},
                {"readme.txt", "not a chart"}});

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;

  assert(scanner.Scan(*session, {archivePath}) == 4);
  const ChartScanSnapshot snapshot = session->LoadScanSnapshot();
  assert(snapshot.charts.size() == 3);
  assert(snapshot.archiveCache.size() == 1);
  assert(snapshot.archiveCache.front().chartCount == 3);

  const std::set<std::string> expectedInnerPaths{
      "alpha/first.bms",
      "beta/second.bms",
      "gamma/third.bms",
  };
  std::set<std::string> storedInnerPaths;
  for (const auto &chart : snapshot.charts) {
    const std::string storedPath = chart.BmsPath.generic_string();
    for (const auto &expected : expectedInnerPaths) {
      if (storedPath.find(expected) != std::string::npos) {
        storedInnerPaths.insert(expected);
      }
    }
  }
  assert(storedInnerPaths == expectedInnerPaths);
  assert(scanner.Scan(*session, {archivePath}) == 0);
}

void testArchiveCheckpointResumeUsesOrderedFallbackPipeline() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  const auto archivePath =
      writeZip(root / "resume-archive.zip",
               {{"first.bms", chartText("Resume Archive First")},
                {"second.bms", chartText("Resume Archive Second")},
                {"third.bms", chartText("Resume Archive Third")}});

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;

  std::stop_source stop;
  const auto stopToken = stop.get_token();
  (void)scanner.Scan(
      *session, {archivePath}, &stopToken, nullptr, nullptr,
      []() -> std::uint64_t { return 1; },
      [&](std::uint64_t request) {
        assert(request == 1);
        stop.request_stop();
      });
  assert(session->CountAllChartMeta() == 0);
  assert(session->LoadScanSnapshot().checkpoint.has_value());

  assert(scanner.Scan(*session, {archivePath}) == 4);
  assert(session->CountAllChartMeta() == 3);
  const ChartScanSnapshot snapshot = session->LoadScanSnapshot();
  assert(snapshot.archiveCache.size() == 1);
  assert(snapshot.archiveCache.front().chartCount == 3);
  assert(!snapshot.checkpoint.has_value());
}

void testInterruptedScanDoesNotAcknowledgeFlush() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  writeChart(root, "sample", "Stopped Flush Scanner");

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;

  // A scan stopped before any work produces no durable progress, so a pending
  // flush request must not be acknowledged (no completion signal without a
  // commit).
  std::stop_source stopped;
  stopped.request_stop();
  const auto stoppedToken = stopped.get_token();
  std::uint64_t flushCompleted = 0;
  (void)scanner.Scan(
      *session, {root}, &stoppedToken, nullptr, nullptr,
      []() -> std::uint64_t { return 1; },
      [&](std::uint64_t request) {
        if (request > flushCompleted) {
          flushCompleted = request;
        }
      });
  assert(flushCompleted == 0);
  assert(session->CountAllChartMeta() == 0);
}

void testMidArchiveCheckpointResumePreservesValidCacheCount() {
  constexpr int kCandidateCount = 105;
  constexpr int kValidCount = 104;
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  std::vector<std::pair<std::string, std::string>> files;
  files.reserve(kCandidateCount);
  files.emplace_back("chart-0.bms",
                     "#PLAYER 1\n#TITLE Invalid Candidate\n#BPM 120\n");
  for (int index = 1; index < kCandidateCount; ++index) {
    files.emplace_back("chart-" + std::to_string(index) + ".bms",
                       chartText("Resume Valid " + std::to_string(index)));
  }
  const auto archivePath =
      writeZip(root / "mid-archive-resume.zip", files);

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;

  std::stop_source stop;
  const auto stopToken = stop.get_token();
  int parsingCurrent = 0;
  (void)scanner.Scan(
      *session, {archivePath}, &stopToken,
      [&](const ChartScanProgress &progress) {
        if (progress.stage == ChartScanProgressStage::ParsingCharts) {
          parsingCurrent = progress.current;
        }
      },
      nullptr,
      [&]() -> std::uint64_t { return parsingCurrent >= 99 ? 1 : 0; },
      [&](std::uint64_t request) {
        assert(request == 1);
        stop.request_stop();
      });
  assert(session->CountAllChartMeta() == 99);
  const ChartScanSnapshot interrupted = session->LoadScanSnapshot();
  assert(interrupted.checkpoint.has_value());
  assert(interrupted.checkpoint->subIndex == 100);

  bms_parser::ChartMeta postCheckpointRow = interrupted.charts.front();
  postCheckpointRow.BmsPath = archive_file::makeVirtualPath(
      archivePath, std::filesystem::path("chart-100.bms"));
  auto postCheckpointBatch = session->BeginScanBatch();
  assert(postCheckpointBatch.has_value());
  assert(postCheckpointBatch->UpsertChart(postCheckpointRow, std::nullopt));
  assert(postCheckpointBatch->Commit());
  assert(session->CountAllChartMeta() == 100);

  (void)scanner.Scan(*session, {archivePath});
  assert(session->CountAllChartMeta() == kValidCount);
  const ChartScanSnapshot resumed = session->LoadScanSnapshot();
  assert(resumed.archiveCache.size() == 1);
  assert(resumed.archiveCache.front().chartCount == kValidCount);
  assert(!resumed.checkpoint.has_value());
}

int pendingScanRootCount(const std::filesystem::path &databasePath) {
  sqlite3 *db = nullptr;
  assert(sqlite3_open(databasePath.string().c_str(), &db) == SQLITE_OK);
  sqlite3_stmt *query = nullptr;
  assert(sqlite3_prepare_v2(db, "SELECT count(*) FROM chart_scan_pending",
                            -1, &query, nullptr) == SQLITE_OK);
  assert(sqlite3_step(query) == SQLITE_ROW);
  const int count = sqlite3_column_int(query, 0);
  assert(sqlite3_finalize(query) == SQLITE_OK && sqlite3_close(db) == SQLITE_OK);
  return count;
}

void testCheckpointPausePreservesMidArchiveResumeWithoutStopRequest() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  const auto firstArchive = writeZip(
      root / "00-complete.zip", {{"complete.bms", chartText("Complete")}});
  std::vector<std::pair<std::string, std::string>> files;
  for (int index = 0; index < 105; ++index) {
    files.emplace_back("chart-" + std::to_string(index) + ".bms",
                       chartText("Paused Archive " + std::to_string(index)));
  }
  const auto secondArchive = writeZip(root / "01-paused.zip", files);
  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  setMetadataRebuildRequired(repository.DatabasePath(), true);
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;
  std::stop_source stop;
  const auto stopToken = stop.get_token();
  std::atomic_bool paused{false};
  int parsingCurrent = 0;
  const auto interruptedResult = scanner.ScanWithResult(
      *session, {firstArchive, secondArchive}, &stopToken,
      [&](const ChartScanProgress &progress) {
        if (progress.stage == ChartScanProgressStage::ParsingCharts) {
          parsingCurrent = progress.current;
        }
      },
      [&] { return !paused.load(); },
      [&]() -> std::uint64_t { return parsingCurrent >= 50 ? 1 : 0; },
      [&](std::uint64_t request) {
        assert(request == 1);
        paused.store(true);
      });
  assert(paused.load());
  assert(!stop.stop_requested());
  assert(!interruptedResult.completed);
  assert(interruptedResult.committed);
  const auto interrupted = session->LoadScanSnapshot();
  assert(interrupted.checkpoint.has_value());
  assert(interrupted.checkpoint->archivePath == secondArchive);
  assert(interrupted.checkpoint->subIndex == 50);
  assert(interrupted.completedArchives.size() == 1);
  assert(interrupted.completedArchives.front().path == firstArchive);
  assert(interrupted.charts.size() == 51);
  assert(metadataRebuildRequired(repository.DatabasePath()));
  assert(pendingScanRootCount(repository.DatabasePath()) == 2);

  paused.store(false);
  int resumedParsingStart = -1;
  const auto resumedResult = scanner.ScanWithResult(
      *session, {firstArchive, secondArchive}, &stopToken,
      [&](const ChartScanProgress &progress) {
        if (progress.stage == ChartScanProgressStage::ParsingCharts &&
            resumedParsingStart < 0) {
          resumedParsingStart = progress.current;
        }
      },
      [&] { return !paused.load(); });
  assert(resumedResult.completed);
  assert(resumedParsingStart == 50);
  const auto resumed = session->LoadScanSnapshot();
  assert(resumed.charts.size() == 106);
  assert(resumed.archiveCache.size() == 2);
  assert(pendingScanRootCount(repository.DatabasePath()) == 0);
  assert(!resumed.checkpoint.has_value());
  assert(resumed.completedArchives.empty());
  assert(!metadataRebuildRequired(repository.DatabasePath()));
}

void testArchiveStreamFailurePreservesCheckpointPrefix() {
  constexpr int kChartCount = 105;
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  const auto databasePath = temporary.path() / "chart.db";
  std::vector<std::pair<std::string, std::string>> files;
  files.reserve(kChartCount);
  for (int index = 0; index < kChartCount; ++index) {
    files.emplace_back("chart-" + std::to_string(index) + ".bms",
                       chartText("Failure Resume " + std::to_string(index)));
  }
  const auto archivePath =
      writeZip(root / "failed-resume.zip", files);

  TestChartRepository repository(databasePath);
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;

  std::stop_source stop;
  const auto stopToken = stop.get_token();
  int parsingCurrent = 0;
  (void)scanner.Scan(
      *session, {archivePath}, &stopToken,
      [&](const ChartScanProgress &progress) {
        if (progress.stage == ChartScanProgressStage::ParsingCharts) {
          parsingCurrent = progress.current;
        }
      },
      nullptr,
      [&]() -> std::uint64_t { return parsingCurrent >= 99 ? 1 : 0; },
      [&](std::uint64_t request) {
        assert(request == 1);
        stop.request_stop();
      });
  assert(session->CountAllChartMeta() == 100);
  const ChartScanSnapshot interrupted = session->LoadScanSnapshot();
  assert(interrupted.checkpoint.has_value());
  assert(interrupted.checkpoint->subIndex == 100);
  setMetadataRebuildRequired(databasePath, true);

  bool corrupted = false;
  bool failureTriggered = false;
  std::uint64_t flushCompleted = 0;
  const std::uint64_t requestedFlush = 1;
  const ChartScanResult result = scanner.ScanWithResult(
      *session, {archivePath}, nullptr,
      [&](const ChartScanProgress &progress) {
        if (!corrupted &&
            progress.stage == ChartScanProgressStage::ReadingArchive) {
          corrupted = corruptStoredZipPayload(archivePath, "Failure Resume 102");
          failureTriggered = true;
        }
      },
      nullptr,
      [&]() -> std::uint64_t {
        return failureTriggered ? requestedFlush : 0;
      },
      [&](std::uint64_t request) {
        if (request > flushCompleted) {
          flushCompleted = request;
        }
      });
  assert(corrupted);
  // An archive that cannot be read is skipped instead of aborting the whole
  // refresh: the scan completes, the durable charts from the interrupted run
  // are preserved, and the checkpoint is cleared on success.
  assert(result.completed);
  assert(result.committed);
  // The failed-archive reset is written in the open transaction, so its flush
  // acknowledgement must be deferred to a durable boundary (the final commit)
  // rather than fired immediately. The ack still eventually fires so callers
  // waiting on the flush do not stall.
  assert(flushCompleted >= requestedFlush);
  assert(session->CountAllChartMeta() == 100);
  const ChartScanSnapshot failed = session->LoadScanSnapshot();
  assert(failed.archiveCache.empty());
  assert(!failed.checkpoint.has_value());
  assert(!metadataRebuildRequired(databasePath));
  // A failed stream is still missing the tail of the archive. Dropping its
  // stale cursor alone cannot certify folder goal membership.
  assert(pendingScanRootCount(databasePath) == 1);
  assert(session->ClearScanCheckpoint());
  assert(pendingScanRootCount(databasePath) == 1);
  writeZip(archivePath, files);
  assert(scanner.ScanScopedWithResult(*session, {archivePath}).completed);
  assert(pendingScanRootCount(databasePath) == 0);
}

void testUnmodifiedRescanAcknowledgesPendingFlushRequest() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  std::filesystem::create_directories(root);
  // An archive whose scan cache is already valid produces no diffs on a
  // rescan (no new or removed charts), so the scan commits without real work;
  // a pending flush request from the UI still has to be acknowledged so the
  // caller's completion signal arrives.
  const auto archivePath = writeZip(root / "empty.zip", {});

  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;
  assert(scanner.Scan(*session, {archivePath}) >= 0);
  const ChartScanSnapshot first = session->LoadScanSnapshot();
  assert(first.archiveCache.size() == 1);

  std::uint64_t flushCompleted = 0;
  const ChartScanResult result = scanner.ScanWithResult(
      *session, {archivePath}, nullptr, nullptr, nullptr,
      []() -> std::uint64_t { return 7; },
      [&](std::uint64_t request) {
        if (request > flushCompleted) {
          flushCompleted = request;
        }
      });
  assert(result.completed);
  assert(result.committed);
  assert(flushCompleted >= 7);
}

void testEncryptedZipDoesNotBlockLibraryRefresh() {
  // A ZIP's readable central directory must not admit locked charts into the
  // parse queue or leave the archive pending for every subsequent refresh.
  for (const auto *extension : {".zip", ".tar"}) {
    TempDirectory temporary;
    const auto root = temporary.path() / "library";
    writeChart(root, "ordinary", "Readable ordinary");
    // A .tar suffix exercises libarchive's format detection fallback.
    const auto locked = writeZip(root / (std::string("locked") + extension),
                                {{"a.bms", chartText("Locked A")},
                                 {"b.bms", chartText("Locked B")},
                                 {"c.bms", chartText("Locked C")}}, true);
    const auto mixed = root / (std::string("mixed") + extension);
    {
      std::ofstream file(mixed, std::ios::binary);
      file.write(reinterpret_cast<const char *>(archive_zip_fixtures::mixedEncryption),
                 sizeof(archive_zip_fixtures::mixedEncryption));
    }
    TestChartRepository repository(temporary.path() / "chart.db");
    assert(repository.EnsureReady());
    auto session = repository.OpenSession();
    assert(session);
    const auto cacheDirectory = temporary.path() / "index";
    archive_file::setArchiveIndexCacheDirectory(cacheDirectory);
    ChartLibraryScanner scanner;
    for (int pass = 0; pass < 3; ++pass) {
      if (pass == 2) {
        archive_file::clearArchiveIndexCacheForTesting();
        archive_file::setArchiveIndexCacheDirectory(cacheDirectory);
      }
      // Force rediscovery against the cold, in-memory, then persisted index.
      if (pass > 0) assert(session->ClearChartMeta());
      const auto result = scanner.ScanWithResult(*session, {root});
      assert(result.completed && result.committed);
      if (pass == 2) {
        assert(hasArchiveLog(archive_file::debugLogLines(), locked,
                             "Loaded archive index from disk cache"));
        assert(hasArchiveLog(archive_file::debugLogLines(), mixed,
                             "Loaded archive index from disk cache"));
      }
      assert(session->CountAllChartMeta() == 2);
      const auto snapshot = session->LoadScanSnapshot();
      assert(!snapshot.checkpoint.has_value());
      assert(snapshot.archiveCache.size() == 2);
      for (const auto &cache : snapshot.archiveCache) {
        assert(cache.chartCount == (cache.path == locked ? 0 : 1));
      }
      const std::array paths{archive_file::makeVirtualPath(mixed, "readable.bms")};
      const auto records = session->SelectChartMetaByPaths(paths);
      assert(records.records.size() == 1);
      assert(records.records.front().meta.Title == "Readable mixed ZIP");
      for (const auto &archive : {locked, mixed}) {
        std::string error;
        assert(!archive_file::unzipArchiveFully(
            archive, temporary.path() / "output", &error));
        assert(error.find("encrypted") != std::string::npos);
        assert(std::filesystem::exists(archive));
        assert(!std::filesystem::exists(temporary.path() / "output"));
      }
    }
  }
}

void testUnreadableArchivePreservesMetadataRebuildState() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  const auto databasePath = temporary.path() / "chart.db";
  std::filesystem::create_directories(root);
  const auto archivePath = root / "unreadable.zip";
  std::ofstream(archivePath, std::ios::binary) << "not an archive";

  TestChartRepository repository(databasePath);
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  setMetadataRebuildRequired(databasePath, true);

  ChartLibraryScanner scanner;
  const ChartScanResult result = scanner.ScanWithResult(*session, {root});
  assert(!result.completed);
  assert(!result.committed);
  assert(session->CountAllChartMeta() == 0);
  assert(metadataRebuildRequired(databasePath));
}

void testStopAtPreparingUpdatesCancelsArchivePrefetch() {
  constexpr int kChartCount = 32;
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  const std::string padding = "#COMMENT " + std::string(64 * 1024, 'x') + "\n";
  auto makeFiles = [&](std::string_view prefix) {
    std::vector<std::pair<std::string, std::string>> files;
    files.reserve(kChartCount);
    for (int index = 0; index < kChartCount; ++index) {
      files.emplace_back(std::string(prefix) + "/chart-" +
                             std::to_string(index) + ".bms",
                         chartText(std::string(prefix) + " " +
                                   std::to_string(index)) +
                             padding);
    }
    return files;
  };
  const auto firstArchive =
      writeZip(root / "cancel-first.zip", makeFiles("first"));
  const auto secondArchive =
      writeZip(root / "cancel-second.zip", makeFiles("second"));

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;
  std::stop_source stop;
  const auto stopToken = stop.get_token();
  bool reachedPreparingUpdates = false;

  assert(scanner.Scan(
             *session, {firstArchive, secondArchive}, &stopToken,
             [&](const ChartScanProgress &progress) {
               if (progress.stage ==
                   ChartScanProgressStage::PreparingUpdates) {
                 reachedPreparingUpdates = true;
                 stop.request_stop();
               }
             }) == 0);
  assert(reachedPreparingUpdates);
  assert(session->CountAllChartMeta() == 0);
}

void testLargeSingleArchivePreservesAllChartResults() {
  constexpr int kChartCount = 24;
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  std::vector<std::pair<std::string, std::string>> files;
  files.reserve(kChartCount);
  for (int index = 0; index < kChartCount; ++index) {
    files.emplace_back("charts/chart-" + std::to_string(index) + ".bms",
                       chartText("Large Archive " + std::to_string(index)));
  }
  // A valid chart may exceed the concurrency scheduling budget. It must not
  // discard the concurrent batch and force every chart to be parsed again.
  files.front().second.append(17 * 1024 * 1024, ' ');
  files.front().second += '\n';
  const auto archivePath = writeZip(root / "large-single-archive.zip", files);

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;

  assert(scanner.Scan(*session, {archivePath}) == kChartCount + 1);
  const ChartScanSnapshot snapshot = session->LoadScanSnapshot();
  assert(snapshot.charts.size() == kChartCount);
  assert(snapshot.archiveCache.size() == 1);
  assert(snapshot.archiveCache.front().chartCount == kChartCount);
  const auto logLines = archive_file::debugLogLines();
  assert(hasArchiveLog(logLines, archivePath,
                       "Finished single archive concurrent chart parse:"));
  assert(!hasArchiveLog(logLines, archivePath,
                        "Prefetching indexed archive chart batch:"));
  assert(scanner.Scan(*session, {archivePath}) == 0);
}

void testMultipleLargeArchivesPrefetchDuringPreparation() {
  constexpr int kChartCount = 24;
  TempDirectory temporary;
  const auto root = temporary.path() / "library";

  const auto makeFiles = [](std::string_view directory,
                            std::string_view titlePrefix) {
    std::vector<std::pair<std::string, std::string>> files;
    files.reserve(kChartCount);
    for (int index = 0; index < kChartCount; ++index) {
      files.emplace_back(
          std::string(directory) + "/chart-" + std::to_string(index) + ".bms",
          chartText(std::string(titlePrefix) + " " + std::to_string(index)));
    }
    return files;
  };

  const auto firstArchive =
      writeZip(root / "continuous-first.zip", makeFiles("first", "First"));
  const auto secondArchive =
      writeZip(root / "continuous-second.zip", makeFiles("second", "Second"));

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;

  assert(scanner.Scan(*session, {firstArchive, secondArchive}) ==
         kChartCount * 2 + 2);
  assert(session->CountAllChartMeta() == kChartCount * 2);
  const ChartScanSnapshot snapshot = session->LoadScanSnapshot();
  assert(snapshot.archiveCache.size() == 2);
  assert(std::all_of(
      snapshot.archiveCache.begin(), snapshot.archiveCache.end(),
      [](const auto &cache) { return cache.chartCount == kChartCount; }));

  const auto logLines = archive_file::debugLogLines();
  for (const auto &archive : {firstArchive, secondArchive}) {
    assert(hasArchiveLog(logLines, archive,
                         "Prefetching indexed archive chart batch:"));
    assert(!hasArchiveLog(logLines, archive,
                          "Queued bounded DB archive chart batch parse:"));
  }
}

void testArchiveResultApplicationOverlapsLaterArchiveStreaming() {
  constexpr int kFirstChartCount = 16;
  constexpr int kSecondChartCount = 16;
  TempDirectory temporary;
  const auto root = temporary.path() / "library";

  std::vector<std::pair<std::string, std::string>> firstFiles;
  firstFiles.reserve(kFirstChartCount);
  for (int index = 0; index < kFirstChartCount; ++index) {
    firstFiles.emplace_back("first/chart-" + std::to_string(index) + ".bms",
                            chartText("First Archive " +
                                      std::to_string(index)));
  }
  const auto firstArchive =
      writeZip(root / "ordered-drain-first.zip", firstFiles);

  std::vector<std::pair<std::string, std::string>> secondFiles;
  secondFiles.reserve(kSecondChartCount);
  for (int index = 0; index < kSecondChartCount; ++index) {
    secondFiles.emplace_back(
        "second/chart-" + std::to_string(index) + ".bms",
        chartText("Second Archive " + std::to_string(index)));
  }
  const auto secondArchive =
      writeZip(root / "ordered-drain-second.zip", secondFiles);

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;

  StreamingEntryGate gate(secondArchive, "second/chart-0.bms");
  std::atomic_int changed{-1};
  std::thread scanThread([&] {
    changed.store(scanner.Scan(*session, {firstArchive, secondArchive}),
                  std::memory_order_release);
  });
  const bool secondReaderHeld = gate.waitUntilHeld();
  const bool firstBatchApplied =
      secondReaderHeld && waitForArchiveLog(
                              firstArchive,
                              "Inserting streamed DB chart batch:");
  gate.release();
  scanThread.join();

  assert(secondReaderHeld);
  assert(firstBatchApplied);
  assert(changed.load(std::memory_order_acquire) ==
         kFirstChartCount + kSecondChartCount + 2);
  assert(session->CountAllChartMeta() ==
         kFirstChartCount + kSecondChartCount);

  const auto logLines = archive_file::debugLogLines();
  const auto findLogIndex = [&](const std::string &event,
                                const std::filesystem::path &archive) {
    const std::string archiveName = archive.filename().string();
    const auto found = std::find_if(
        logLines.begin(), logLines.end(), [&](const std::string &line) {
          return line.find(event) != std::string::npos &&
                 line.find(archiveName) != std::string::npos;
        });
    assert(found != logLines.end());
    return static_cast<std::size_t>(
        std::distance(logLines.begin(), found));
  };
  const std::size_t firstInsert = findLogIndex(
      "Inserting streamed DB chart batch:", firstArchive);
  const std::size_t secondStream =
      findLogIndex("Streamed archive batch via miniz ZIP:", secondArchive);
  assert(firstInsert < secondStream);
}

void testArchiveResultApplicationOverlapsItsOwnStreaming() {
  constexpr int kFirstChartCount = 16;
  constexpr int kSecondChartCount = 16;
  if (parallel_worker_count(kFirstChartCount + kSecondChartCount) <= 1) {
    return;
  }
  TempDirectory temporary;
  const auto root = temporary.path() / "library";

  std::vector<std::pair<std::string, std::string>> firstFiles;
  firstFiles.reserve(kFirstChartCount);
  for (int index = 0; index < kFirstChartCount; ++index) {
    firstFiles.emplace_back(
        "first/chart-" + std::to_string(index) + ".bms",
        chartText("Same Archive Overlap " + std::to_string(index)));
  }
  const auto firstArchive =
      writeZip(root / "same-archive-overlap-first.zip", firstFiles);

  std::vector<std::pair<std::string, std::string>> secondFiles;
  secondFiles.reserve(kSecondChartCount);
  for (int index = 0; index < kSecondChartCount; ++index) {
    secondFiles.emplace_back(
        "second/chart-" + std::to_string(index) + ".bms",
        chartText("Second Deferred Archive " + std::to_string(index)));
  }
  const auto secondArchive =
      writeZip(root / "same-archive-overlap-second.zip", secondFiles);

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;

  StreamingEntryGate gate(firstArchive, "first/chart-12.bms");
  std::atomic_int changed{-1};
  std::thread scanThread([&] {
    changed.store(scanner.Scan(*session, {firstArchive, secondArchive}),
                  std::memory_order_release);
  });
  const bool firstReaderHeld = gate.waitUntilHeld();
  const bool firstBatchApplied =
      firstReaderHeld && waitForArchiveLog(firstArchive,
                                            "Inserting streamed DB chart batch:");
  gate.release();
  scanThread.join();

  assert(firstReaderHeld);
  assert(firstBatchApplied);
  assert(changed.load(std::memory_order_acquire) ==
         kFirstChartCount + kSecondChartCount + 2);
  assert(session->CountAllChartMeta() == kFirstChartCount + kSecondChartCount);
  const ChartScanSnapshot snapshot = session->LoadScanSnapshot();
  assert(snapshot.archiveCache.size() == 2);
  std::multiset<int> cachedChartCounts;
  for (const auto &cache : snapshot.archiveCache) {
    cachedChartCounts.insert(cache.chartCount);
  }
  assert((cachedChartCounts ==
          std::multiset<int>{kFirstChartCount, kSecondChartCount}));

  const auto logLines = archive_file::debugLogLines();
  const auto findLogIndex = [&](const std::string &event) {
    const std::string archiveName = firstArchive.filename().string();
    const auto found = std::find_if(
        logLines.begin(), logLines.end(), [&](const std::string &line) {
          return line.find(event) != std::string::npos &&
                 line.find(archiveName) != std::string::npos;
        });
    assert(found != logLines.end());
    return static_cast<std::size_t>(std::distance(logLines.begin(), found));
  };
  const std::size_t firstInsert =
      findLogIndex("Inserting streamed DB chart batch:");
  const std::size_t streamFinished =
      findLogIndex("Streamed archive batch via miniz ZIP:");
  assert(firstInsert < streamFinished);
}

void testArchiveInspectionUsesMultipleEntityWorkers() {
  constexpr int kFixtureCount = 6;
  if (parallel_worker_count(kFixtureCount) <= 2) {
    return;
  }

  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  std::vector<std::filesystem::path> roots;
  for (int index = 0; index < kFixtureCount; ++index) {
    roots.push_back(writeZip(root / ("empty-" + std::to_string(index) + ".zip"),
                             {{"readme.txt", "not a chart"}}));
  }

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;

  const std::thread::id callerThread = std::this_thread::get_id();
  std::mutex rendezvousMutex;
  std::condition_variable rendezvousCv;
  std::set<std::thread::id> workerThreads;
  bool timedOut = false;
  const auto pauseCallback = [&]() {
    const std::thread::id currentThread = std::this_thread::get_id();
    if (currentThread == callerThread) {
      return true;
    }
    std::unique_lock lock(rendezvousMutex);
    workerThreads.insert(currentThread);
    rendezvousCv.notify_all();
    if (!rendezvousCv.wait_for(lock, std::chrono::seconds(2),
                               [&] { return workerThreads.size() >= 2; })) {
      timedOut = true;
      rendezvousCv.notify_all();
    }
    return true;
  };

  (void)scanner.Scan(*session, roots, nullptr, nullptr, pauseCallback);
  assert(session->CountAllChartMeta() == 0);
  assert(workerThreads.size() >= 2);
  assert(!timedOut);
  assert(session->LoadScanSnapshot().archiveCache.size() == kFixtureCount);
}

void testConcurrentPauseInterruptionStopsScanCleanly() {
  constexpr int kFixtureCount = 8;
  if (parallel_worker_count(kFixtureCount) <= 2) {
    return;
  }

  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  for (int index = 0; index < kFixtureCount; ++index) {
    writeChart(root, "chart-" + std::to_string(index),
               "Interrupted " + std::to_string(index));
  }

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;

  const std::thread::id callerThread = std::this_thread::get_id();
  std::mutex rendezvousMutex;
  std::condition_variable rendezvousCv;
  std::set<std::thread::id> workerThreads;
  bool indexing = false;
  bool timedOut = false;
  // Hold the workers until the scanner has synchronized the folder and
  // is waiting for its first chart. Earlier cancellation skips that race.
  const auto onProgress = [&](const ChartScanProgress &progress) {
    if (progress.stage != ChartScanProgressStage::ParsingCharts) return;
    std::lock_guard lock(rendezvousMutex);
    indexing = true;
    rendezvousCv.notify_all();
  };
  const auto pauseCallback = [&]() {
    const std::thread::id currentThread = std::this_thread::get_id();
    if (currentThread == callerThread) {
      return true;
    }
    std::unique_lock lock(rendezvousMutex);
    workerThreads.insert(currentThread);
    rendezvousCv.notify_all();
    if (!rendezvousCv.wait_for(lock, std::chrono::seconds(5),
                               [&] { return indexing && workerThreads.size() >= 2; })) {
      timedOut = true;
      rendezvousCv.notify_all();
    }
    return false;
  };

  const auto revision = repository.GetLibraryRevision();
  const ChartScanResult result =
      scanner.ScanWithResult(*session, {root}, nullptr, onProgress, pauseCallback);
  assert(!result.completed);
  assert(!result.committed);
  assert(session->CountAllChartMeta() == 0);
  assert(session->SelectFolderRecords().empty());
  assert(repository.GetLibraryRevision() == revision);
  assert(indexing);
  assert(workerThreads.size() >= 2);
  assert(!timedOut);
}

void testBlockedArchiveDoesNotDelayLaterOrdinaryEntities() {
  constexpr int kEntityCount = 4;
  if (parallel_worker_count(kEntityCount) <= 1) {
    return;
  }

  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  const auto archive =
      writeZip(root / "00-archive.zip", {{"readme.txt", "not a chart"}});
  const auto ordinaryA = writeChart(root, "10-ordinary-a", "Ordinary A");
  const auto ordinaryB = writeChart(root, "20-ordinary-b", "Ordinary B");
  const auto ordinaryC = writeChart(root, "30-ordinary-c", "Ordinary C");

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;

  const std::thread::id callerThread = std::this_thread::get_id();
  std::atomic_bool scanningRoots{false};
  std::mutex rendezvousMutex;
  std::condition_variable rendezvousCv;
  std::set<std::thread::id> entityWorkers;
  bool timedOut = false;
  const auto progressCallback = [&](const ChartScanProgress &progress) {
    if (progress.stage == ChartScanProgressStage::ScanningRoots) {
      scanningRoots.store(true, std::memory_order_release);
    } else if (progress.stage == ChartScanProgressStage::PreparingUpdates) {
      scanningRoots.store(false, std::memory_order_release);
    }
  };
  const auto pauseCallback = [&]() {
    const std::thread::id currentThread = std::this_thread::get_id();
    if (currentThread == callerThread ||
        !scanningRoots.load(std::memory_order_acquire)) {
      return true;
    }
    std::unique_lock lock(rendezvousMutex);
    entityWorkers.insert(currentThread);
    rendezvousCv.notify_all();
    if (!rendezvousCv.wait_for(lock, std::chrono::seconds(2),
                               [&] { return entityWorkers.size() >= 2; })) {
      timedOut = true;
      rendezvousCv.notify_all();
    }
    return true;
  };

  const std::vector<std::filesystem::path> roots{archive, ordinaryA, ordinaryB,
                                                 ordinaryC};
  (void)scanner.Scan(*session, roots, nullptr, progressCallback, pauseCallback);
  assert(entityWorkers.size() >= 2);
  assert(!timedOut);
  assert(session->CountAllChartMeta() == 3);
  assert(session->LoadScanSnapshot().archiveCache.size() == 1);
}

void testClearChartMetaThenRescanRepopulatesLibrary() {
  constexpr int kChartsPerArchive = 25;
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  const auto writeArchiveWith = [&](const std::string &name,
                                    const std::string &prefix,
                                    int chartCount) {
    std::vector<std::pair<std::string, std::string>> files;
    for (int chartIndex = 0; chartIndex < chartCount; ++chartIndex) {
      files.emplace_back("chart-" + std::to_string(chartIndex) + ".bms",
                         chartText(prefix + " " + std::to_string(chartIndex)));
    }
    return writeZip(root / name, std::move(files));
  };

  writeArchiveWith("alpha-0.zip", "Alpha 0", kChartsPerArchive);
  writeArchiveWith("alpha-1.zip", "Alpha 1", kChartsPerArchive);
  writeArchiveWith("alpha-2.zip", "Alpha 2", kChartsPerArchive);

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;

  // Interrupt during the third archive so the first two are recorded as
  // completed by identity in chart_scan_completed_archive.
  std::stop_source stop;
  const auto stopToken = stop.get_token();
  int parsingCurrent = 0;
  (void)scanner.Scan(
      *session, {root}, &stopToken,
      [&](const ChartScanProgress &progress) {
        if (progress.stage == ChartScanProgressStage::ParsingCharts) {
          parsingCurrent = progress.current;
        }
      },
      nullptr,
      [&]() -> std::uint64_t {
        return parsingCurrent >= (2 * kChartsPerArchive + 10) ? 1 : 0;
      },
      [&](std::uint64_t request) {
        assert(request == 1);
        stop.request_stop();
      });
  const ChartScanSnapshot interrupted = session->LoadScanSnapshot();
  assert(interrupted.completedArchives.size() == 2);
  assert(session->CountAllChartMeta() > 0);

  // Manual library rebuild: clearing chart metadata must also clear the
  // completed-archive markers, or the next scan skips every unchanged
  // archive (path/size/mtime match) and the library appears empty.
  assert(session->ClearChartMeta());
  assert(session->CountAllChartMeta() == 0);

  (void)scanner.Scan(*session, {root});
  assert(session->CountAllChartMeta() == 3 * kChartsPerArchive);
}

void testUntrustedIncompleteMarkersDoNotHideCharts() {
  for (int ownership = 0; ownership < 4; ++ownership) {
    for (int rootKind = 0; rootKind < 3; ++rootKind) {
      TempDirectory temporary;
      const auto root = temporary.path() / "library";
      const auto folder = root / "songs";
      const auto chart = writeChart(folder, "chart", "Visible Despite Marker Filename");
      const auto archive = temporary.path() / "source.zip";
      std::ofstream(folder / ".asobmashow_unzip_incomplete") << "key\n" << fspath_to_utf8(archive) << '\n';
      TestChartRepository repository(temporary.path() / "chart.db");
      assert(repository.EnsureReady());
      auto session = repository.OpenSession();
      assert(session);
      if (ownership != 0) {
        assert(session->SaveUnzipRecovery({
            .archivePath = ownership == 3 ? temporary.path() / "other.zip" : archive,
            .outputFolder = ownership == 1 ? root / "other" : folder,
            .archiveKey = ownership == 2 ? "other-key" : "key",
        }));
      }
      ChartLibraryScanner scanner;
      const auto scan = scanner.ScanAddedWithResult(
          *session, {rootKind == 0 ? root : rootKind == 1 ? folder : chart});
      assert(scan.completed && scan.committed);
      assert(session->CountAllChartMeta() == 1);
      assert(std::filesystem::exists(folder / ".asobmashow_unzip_incomplete"));
      assert(session->LoadUnzipRecovery()->size() == (ownership == 0 ? 0 : 1));
    }
  }
}

void testOwnedIncompleteMarkersRemainExcluded(bool requireReadable, bool registerDuringScan) {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  const auto folder = root / "partial";
  writeChart(folder / "song", "chart", "Incomplete Chart");
  const ArchiveUnzipRecoveryRecord record{
      .archivePath = temporary.path() / "source.zip", .outputFolder = folder, .archiveKey = "key"};
  std::ofstream(folder / ".asobmashow_unzip_incomplete") << record.archiveKey << '\n'
      << fspath_to_utf8(record.archivePath) << '\n';
  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session);
  bool registered = !registerDuringScan;
  if (registered) assert(session->SaveUnzipRecovery(record));
  ChartLibraryScanner scanner;
  const auto scan = scanner.ScanAddedWithResult(*session, {root}, nullptr,
      [&](const ChartScanProgress &progress) {
        if (!registered && progress.stage == ChartScanProgressStage::ScanningRoots) {
          assert(session->SaveUnzipRecovery(record));
          registered = true;
        }
      }, nullptr, nullptr, nullptr, requireReadable);
  assert(registered && scan.completed == !requireReadable);
  if (requireReadable) assert(!scan.committed);
  assert(session->CountAllChartMeta() == 0);
  assert(session->LoadUnzipRecovery()->size() == 1);
  assert(std::filesystem::remove(folder / ".asobmashow_unzip_incomplete"));
  const auto completed = scanner.ScanAddedWithResult(*session, {root});
  assert(completed.completed && completed.committed);
  assert(session->CountAllChartMeta() == 1);
  assert(session->LoadUnzipRecovery()->size() == 1);
}

void testOwnedIncompleteMarkerThroughAlias() {
  TempDirectory temporary;
  const auto library = temporary.path() / "library";
  const auto output = library / "partial";
  writeChart(output / "song", "chart", "Incomplete Alias Chart");
  const auto alias = temporary.path() / "alias";
  std::filesystem::create_directory_symlink(library, alias);
  const ArchiveUnzipRecoveryRecord record{
      .archivePath = temporary.path() / "source.zip", .outputFolder = output, .archiveKey = "key"};
  std::ofstream(output / ".asobmashow_unzip_incomplete") << record.archiveKey << '\n'
      << fspath_to_utf8(record.archivePath) << '\n';
  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session && session->SaveUnzipRecovery(record));
  ChartLibraryScanner scanner;
  const auto skipped = scanner.ScanAddedWithResult(*session, {alias / "partial/song"});
  assert(skipped.completed && session->CountAllChartMeta() == 0);
  std::ofstream(output / ".asobmashow_unzip_incomplete") << "unowned-key\n"
      << fspath_to_utf8(record.archivePath) << '\n';
  const auto visible = scanner.ScanAddedWithResult(*session, {alias / "partial/song"});
  assert(visible.completed && visible.committed && session->CountAllChartMeta() == 1);
  assert(std::filesystem::remove(output / ".asobmashow_unzip_incomplete"));
  const auto completed = scanner.ScanScopedWithResult(*session, {alias / "partial/song"});
  assert(completed.completed && completed.committed && session->CountAllChartMeta() == 1);
}

#if defined(__APPLE__) && TARGET_OS_OSX
void testSandboxedScanChild(const std::filesystem::path &root) {
  std::error_code error;
  (void)std::filesystem::symlink_status(root.parent_path(), error);
  assert(error == std::errc::operation_not_permitted || error == std::errc::permission_denied);
  TestChartRepository repository(root.parent_path().parent_path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session);
  ChartLibraryScanner scanner;
  const auto scanned = scanner.ScanAddedWithResult(*session, {root});
  assert(scanned.completed && scanned.committed && session->CountAllChartMeta() == 1);
  // Unrelated pending work must not reintroduce probes above this grant.
  assert(session->SaveUnzipRecovery({.archivePath = root / "absent.zip",
      .outputFolder = root.parent_path().parent_path() / "other", .archiveKey = "unrelated"}));
  const auto refreshed = scanner.ScanScopedWithResult(*session, {root / "song"});
  assert(refreshed.completed && refreshed.committed && session->CountAllChartMeta() == 1);
}
void testSandboxedScan(const char *executable) {
  TempDirectory temporary;
  const auto base = std::filesystem::canonical(temporary.path());
  const auto root = base / "system/library";
  writeChart(root / "song", "chart", "Sandbox Chart");
  const auto profile = "(version 1) (allow default) (deny file-read-metadata (literal \"" +
      (base / "system").string() + "\") (literal \"" +
      (base / "system/.asobmashow_unzip_incomplete").string() + "\"))";
  const auto child = fork();
  assert(child >= 0);
  if (!child) {
    execl("/usr/bin/sandbox-exec", "sandbox-exec", "-p", profile.c_str(), executable,
        "--sandbox-scan", root.c_str(), nullptr);
    _exit(127);
  }
  int status = 0;
  assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
}
#endif

void testUnavailableMarkerJournalDoesNotDeleteExistingCharts() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  const auto folder = root / "songs";
  const auto chart = writeChart(folder, "chart", "Retained Chart");
  const auto databasePath = temporary.path() / "chart.db";
  TestChartRepository repository(databasePath);
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session);
  ChartLibraryScanner scanner;
  assert(scanner.ScanWithResult(*session, {root}).committed);
  assert(session->CountAllChartMeta() == 1);
  std::ofstream(folder / ".asobmashow_unzip_incomplete") << "key\nsource.zip\n";
  assert(std::filesystem::remove(chart));
  sqlite3 *database = nullptr;
  assert(sqlite3_open(databasePath.string().c_str(), &database) == SQLITE_OK);
  assert(sqlite3_exec(database, "DROP TABLE archive_unzip_recovery", nullptr, nullptr, nullptr) == SQLITE_OK);
  assert(sqlite3_close(database) == SQLITE_OK);
  const auto scan = scanner.ScanWithResult(*session, {root});
  assert(!scan.completed && !scan.committed);
  assert(session->CountAllChartMeta() == 1);
}

void testScopedRefreshPreservesLibraryCompletedMarkersAndIndexFiles() {
  constexpr int kChartsPerArchive = 25;
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  const auto folderA = root / "a";
  const auto folderB = root / "b";
  const auto folderC = root / "c";
  std::filesystem::create_directories(folderA);
  std::filesystem::create_directories(folderB);
  std::filesystem::create_directories(folderC);
  const auto writeArchiveIn = [&](const std::filesystem::path &directory,
                                  const std::string &name,
                                  const std::string &prefix,
                                  int chartCount) {
    std::vector<std::pair<std::string, std::string>> files;
    for (int chartIndex = 0; chartIndex < chartCount; ++chartIndex) {
      files.emplace_back("chart-" + std::to_string(chartIndex) + ".bms",
                         chartText(prefix + " " + std::to_string(chartIndex)));
    }
    return writeZip(directory / name, std::move(files));
  };
  writeArchiveIn(folderA, "alpha-0.zip", "Alpha 0", kChartsPerArchive);
  writeArchiveIn(folderB, "alpha-1.zip", "Alpha 1", kChartsPerArchive);
  writeArchiveIn(folderC, "alpha-2.zip", "Alpha 2", kChartsPerArchive);

  TestChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  ChartLibraryScanner scanner;

  const auto cacheDir = temporary.path() / "idx";
  std::filesystem::create_directories(cacheDir);
  archive_file::setArchiveIndexCacheDirectory(cacheDir);
  const auto cachedIndexCount = [&]() {
    std::size_t count = 0;
    for (const auto &entry : std::filesystem::directory_iterator(cacheDir)) {
      std::error_code error;
      if (entry.is_regular_file(error) && !error &&
          entry.path().extension() == ".idx") {
        ++count;
      }
    }
    return count;
  };

  // Interrupt during the third archive so the first two are recorded as
  // completed for the whole library.
  std::stop_source stop;
  const auto stopToken = stop.get_token();
  int parsingCurrent = 0;
  (void)scanner.Scan(
      *session, {root}, &stopToken,
      [&](const ChartScanProgress &progress) {
        if (progress.stage == ChartScanProgressStage::ParsingCharts) {
          parsingCurrent = progress.current;
        }
      },
      nullptr,
      [&]() -> std::uint64_t {
        return parsingCurrent >= (2 * kChartsPerArchive + 10) ? 1 : 0;
      },
      [&](std::uint64_t request) {
        assert(request == 1);
        stop.request_stop();
      });
  const ChartScanSnapshot interrupted = session->LoadScanSnapshot();
  assert(interrupted.completedArchives.size() == 2);
  const std::size_t indexCountBefore = cachedIndexCount();
  assert(indexCountBefore >= 1);

  // A scoped refresh of a single folder must not wipe the full library's
  // completed-archive markers nor drop the still-present sibling archives'
  // persisted index files.
  const ChartScanResult scoped =
      scanner.ScanScopedWithResult(*session, {folderC});
  assert(scoped.completed);
  const ChartScanSnapshot scopedSnapshot = session->LoadScanSnapshot();
  assert(scopedSnapshot.completedArchives.size() == 3);
  assert(cachedIndexCount() == indexCountBefore);

  // The scoped archive is fully parsed and out-of-scope archives keep their
  // charts.
  assert(session->CountAllChartMeta() == 3 * kChartsPerArchive);
}

} // namespace

int main(int argc, char **argv) {
#if defined(__APPLE__) && TARGET_OS_OSX
  if (argc == 3 && std::string_view(argv[1]) == "--sandbox-scan") {
    testSandboxedScanChild(argv[2]); return 0;
  }
  testSandboxedScan(argv[0]);
#endif
  if (argc == 2 && std::string_view(argv[1]) == "--unicode-archive-test") {
    testUnicodeArchiveInnerPathSurvivesScanning();
    return 0;
  }
  if (argc == 2 && std::string(argv[1]) == "--archive-reference") { testReferencedArchiveSurvivesUnavailableRefresh(); return 0; }
  testBmsonLibraryAndArchiveLoading();
  testCachedArchiveDiscoversBmsonWithoutReplacingExistingCharts(false);
  testCachedArchiveDiscoversBmsonWithoutReplacingExistingCharts(true);
  testPmsFormatSurvivesBufferedChartLoading();
  testHistoricalPmsMetadataRebuildsUnchangedSources();
  testUntrustedIncompleteMarkersDoNotHideCharts();
  testOwnedIncompleteMarkerThroughAlias();
  for (bool requireReadable : {false, true}) {
    for (bool registerDuringScan : {false, true}) {
      testOwnedIncompleteMarkersRemainExcluded(requireReadable, registerDuringScan);
    }
  }
  testUnavailableMarkerJournalDoesNotDeleteExistingCharts();
  testReferencedArchiveSurvivesUnavailableRefresh();
  testBasicNoOpAndDeleteScan();
  testOrdinaryChartsAreStagedDuringTraversal();
  testUpgradedSolidSevenZipReplacesPlayableCachedChart();
  testSequenceFeaturesMatchBeatorajaSongData();
  testScanMetadataMatchesFullParsingForFilesAndArchives();
  testUnicodeArchiveInnerPathSurvivesScanning();
  testFolderPreviewFallbackMatchesBeatorajaPerFolderScan();
  testRefreshDetectsReplacementAndRevalidatesParserGeneration();
  testV19LooseSourceBackfillKeepsMatchingMetadata();
  testArchiveFolderPreviewFallbackMatchesBeatorajaPerFolderScan();
  testScopedRefreshUpdatesSameArchivePathAndPreview();
  testFolderRecordsMatchBeatorajaFolderTraversal();
  testFolderCleanupWorkTracksStoredEdgesNotTheCartesianProduct();
  testFolderCleanupInterruptionRollsBackBeforeResume();
  testFolderTextDocumentFlagMatchesBeatorajaScanScope();
  testArchiveFolderTextDocumentFlagMatchesBeatorajaScanScope();
  testKnownChartRefreshesFolderTextDocumentFlag();
  testAddedDirectoryScanPreservesUnrelatedMissingChart();
  testReusedArchivePathAfterRemovalIsIndexed(false);
  testReusedArchivePathAfterRemovalIsIndexed(true);
  testAddedArchivePathIsIndexed();
  testFullScanSkipsOnlyFindBmsPrivateStorageDirectory();
  testStopAndPauseBeforeWork();
  testArchiveCheckpointResumeSurvivesArchiveOrderChanges();
  testResumeWithArchiveCheckpointStillProcessesIndividualDiffs();
  testStorageFailureLeavesNoChart();
  testScopedSamePathRefreshStorageFailureRollsBack();
  testRebuildFlagClearFailureDoesNotReportCompletedScan();
  testMissingFullScanRootPreservesMetadataRebuildState();
  testImportRefreshPreservesOfflineRootAndArchiveResume();
  testPartialLibraryFullScanPreservesMetadataRebuildState();
  testParserUpgradeRebuildsUnchangedSources();
  testAddedScanStorageFailureDoesNotQualifyExistingChart();
  testAddedScanParseFailureDoesNotQualifyExistingChart();
  testArchiveChartCountReportsStorageReadFailure();
  testDeleteChartsInArchiveRemovesOnlyArchiveCharts();
  testDeleteChartsInArchiveMultibyteArchivePath();
  testUpdateSourcePreferenceInArchiveTargetsOnlyArchiveCharts();
  testArchiveStorageFailureDoesNotWriteCache();
  testMixedOrdinaryAndArchiveEntitiesIndexExactlyOnce();
  testArchiveIndexProgressFollowsFolderTraversal();
  testManySmallArchivesPreserveDiscoveryOrderAndCache();
  testNormalArchiveScanDoesNotRecountStoredRows();
  testMultiEntryArchivePreservesPreparedResultOrderAndCache();
  testArchiveCheckpointResumeUsesOrderedFallbackPipeline();
  testMidArchiveCheckpointResumePreservesValidCacheCount();
  testCheckpointPausePreservesMidArchiveResumeWithoutStopRequest();
  testArchiveStreamFailurePreservesCheckpointPrefix();
  testUnmodifiedRescanAcknowledgesPendingFlushRequest();
  testInterruptedScanDoesNotAcknowledgeFlush();
  testEncryptedZipDoesNotBlockLibraryRefresh();
  testUnreadableArchivePreservesMetadataRebuildState();
  testStopAtPreparingUpdatesCancelsArchivePrefetch();
  testLargeSingleArchivePreservesAllChartResults();
  testMultipleLargeArchivesPrefetchDuringPreparation();
  testArchiveResultApplicationOverlapsLaterArchiveStreaming();
  testArchiveResultApplicationOverlapsItsOwnStreaming();
  testArchiveInspectionUsesMultipleEntityWorkers();
  testConcurrentPauseInterruptionStopsScanCleanly();
  testBlockedArchiveDoesNotDelayLaterOrdinaryEntities();
  testClearChartMetaThenRescanRepopulatesLibrary();
  testScopedRefreshPreservesLibraryCompletedMarkersAndIndexFiles();
  return 0;
}
