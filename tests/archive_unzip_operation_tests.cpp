#include "../src/scene/ArchiveUnzipOperation.h"
#include "../src/ArchiveRAII.h"
#include "../src/ArchiveSourceIdentity.h"
#include "../src/ChartLibraryScanner.h"
#include "../src/library/ArchiveUnzipRecovery.h"
#include "../src/sqlite3.h"
#include "fixtures/archive/mixed_encryption_sevenzip.h"

#include <archive_entry.h>
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <future>
#include <iostream>
#include <limits>
#include <map>
#include <set>
#include <thread>

#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

void assertRetainedTranslation(const i18n::Text &message) {
  const auto english = message.resolve();
  for (auto language : {i18n::Language::Korean, i18n::Language::Japanese}) {
    i18n::setLanguage(language);
    assert(message.resolve() != english);
  }
  i18n::setLanguage(i18n::Language::English);
  assert(message.resolve() == english);
}


std::filesystem::path testExecutable;

class Fixture {
public:
  Fixture()
      : root(std::filesystem::temp_directory_path() /
             ("archive-unzip-operation-" + std::to_string(
                 std::chrono::steady_clock::now().time_since_epoch().count()))),
        repository(root / "library.db") {
    std::filesystem::create_directories(root);
    archive_file::setArchiveIndexCacheDirectory(root / "cache");
    auto session = repository.OpenSession();
    assert(session && session->EnsureSchema());
  }

  ~Fixture() {
    std::error_code error;
    std::filesystem::remove_all(root, error);
  }

  ChartMetaRecord archive(int chartCount = 1, const std::string &name = "song.zip",
                          bool includeMedia = false) {
    const auto archivePath = root / name;
    auto writer = makeArchiveWriteHandle();
    assert((archivePath.extension() == ".7z" ? archive_write_set_format_7zip(writer.get()) :
                                              archive_write_set_format_zip(writer.get())) == ARCHIVE_OK);
    assert(archive_write_open_filename(writer.get(), archivePath.string().c_str()) == ARCHIVE_OK);
    for (int chartIndex = 0; chartIndex < chartCount; ++chartIndex) {
      auto entry = std::unique_ptr<archive_entry, decltype(&archive_entry_free)>(
          archive_entry_new(), archive_entry_free);
      const std::string contents = "#TITLE Extracted " + name + std::to_string(chartIndex) +
          "\n#BPM 120\n#WAV01 sound.wav\n#00111:01\n" +
          (includeMedia ? "#BMP01 movie.mpg\n#00104:01\n" : "");
      const std::string path = "song/chart" + std::to_string(chartIndex) + ".bms";
      archive_entry_set_pathname(entry.get(), path.c_str());
      archive_entry_set_size(entry.get(), contents.size());
      archive_entry_set_filetype(entry.get(), AE_IFREG);
      archive_entry_set_perm(entry.get(), 0644);
      assert(archive_write_header(writer.get(), entry.get()) == ARCHIVE_OK);
      assert(archive_write_data(writer.get(), contents.data(), contents.size()) ==
             static_cast<la_ssize_t>(contents.size()));
      assert(archive_write_finish_entry(writer.get()) == ARCHIVE_OK);
    }
    if (includeMedia) {
      for (const auto &path : {"song/sound.wav", "song/movie.mpg"}) {
        auto entry = std::unique_ptr<archive_entry, decltype(&archive_entry_free)>(
            archive_entry_new(), archive_entry_free);
        const std::string contents = "original media payload";
        archive_entry_set_pathname(entry.get(), path);
        archive_entry_set_size(entry.get(), contents.size());
        archive_entry_set_filetype(entry.get(), AE_IFREG);
        archive_entry_set_perm(entry.get(), 0644);
        assert(archive_write_header(writer.get(), entry.get()) == ARCHIVE_OK);
        assert(archive_write_data(writer.get(), contents.data(), contents.size()) ==
               static_cast<la_ssize_t>(contents.size()));
        assert(archive_write_finish_entry(writer.get()) == ARCHIVE_OK);
      }
    }
    assert(archive_write_close(writer.get()) == ARCHIVE_OK);
    ChartMetaRecord record;
    record.solidArchive = true;
    record.meta.BmsPath = archivePath;
    return record;
  }

  ChartMetaRecord indexedArchive(const std::string &name, int chartCount = 1,
                                 bool includeMedia = false) {
    const auto record = archive(chartCount, name, includeMedia);
    auto session = repository.OpenSession();
    auto batch = session->BeginScanBatch();
    assert(batch && batch->UpsertSolidArchive({.path = record.meta.BmsPath}));
    assert(batch->Commit());
    return record;
  }

  void failChartWrites() {
    sqlite3 *database = nullptr;
    assert(sqlite3_open((root / "library.db").string().c_str(), &database) == SQLITE_OK);
    assert(sqlite3_exec(database,
        "CREATE TRIGGER reject_chart BEFORE INSERT ON chart_meta BEGIN SELECT RAISE(FAIL, 'test write failure'); END",
        nullptr, nullptr, nullptr) == SQLITE_OK);
    assert(sqlite3_close(database) == SQLITE_OK);
  }

  std::filesystem::path root;
  ChartRepository repository;
};

ArchiveUnzipResult waitForResult(ArchiveUnzipOperation &operation) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
  while (std::chrono::steady_clock::now() < deadline) {
    if (auto result = operation.takeResult()) {
      return *result;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  assert(false && "archive operation did not finish");
  return {};
}

ArchiveDeleteResult waitForDeleteResult(ArchiveUnzipOperation &operation) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
  while (std::chrono::steady_clock::now() < deadline) {
    if (auto result = operation.takeDeleteResult()) {
      return *result;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  assert(false && "archive deletion did not finish");
  return {};
}

bool deleteArchiveAndWait(ArchiveUnzipOperation &operation, std::string &message) {
  if (!operation.startDeleteArchive()) return false;
  const auto result = waitForDeleteResult(operation);
  message = result.message.resolve();
  return result.deleted;
}

ArchiveUnzipResult runAll(ChartRepository &repository, bool deleteAfterUnzip,
                         std::stop_token stopToken = {},
                         archive_file::UnzipProgressCallback progress = nullptr) {
  return ArchiveUnzipOperation::RunAll(repository, deleteAfterUnzip, stopToken, progress,
                                     {.maximumConcurrentArchives = 1, .maximumWorkers = 1});
}

void executeSql(const std::filesystem::path &path, const char *sql) {
  sqlite3 *database = nullptr;
  assert(sqlite3_open(path.string().c_str(), &database) == SQLITE_OK);
  assert(sqlite3_exec(database, sql, nullptr, nullptr, nullptr) == SQLITE_OK);
  assert(sqlite3_close(database) == SQLITE_OK);
}

void runCrashingChild(const std::filesystem::path &root, const std::string &phase,
                      const std::string &mode = "--crash-unzip") {
  const auto command = "\"" + testExecutable.string() + "\" " + mode + " \"" +
                       root.string() + "\" " + phase;
  const auto status = std::system(command.c_str());
#ifdef _WIN32
  assert(status == 73);
#else
  assert(WIFEXITED(status) && WEXITSTATUS(status) == 73);
#endif
}

void crashUnzip(const std::filesystem::path &root, const std::string &phase) {
  ChartRepository repository(root / "library.db");
  archive_file::setArchiveIndexCacheDirectory(root / "cache");
  bool sawFirstWrite = false;
  runAll(repository, true, {}, [&](const archive_file::UnzipProgress &progress) {
    if (phase == "partial" &&
        (progress.message.find("Unzipping archive") != std::string::npos ||
         progress.message.find("Writing unzipped files") != std::string::npos)) {
      if (sawFirstWrite) std::_Exit(73);
      sawFirstWrite = true;
    }
    if (phase == "after-delete" && progress.message.find("b.zip") != std::string::npos) {
      std::_Exit(73);
    }
    if (phase == "complete" && progress.message.find("Unzip complete") != std::string::npos) {
      std::_Exit(73);
    }
    if (phase == "before-index" && progress.message == "Indexing extracted folders") {
      std::_Exit(73);
    }
    if (phase == "during-index" && progress.indexing && progress.current > 0) {
      std::_Exit(73);
    }
  });
  std::_Exit(74);
}

void crashRecovery(const std::filesystem::path &root) {
  ChartRepository repository(root / "library.db");
  auto session = repository.OpenSession();
  assert(session && session->EnsureSchema());
  archive_unzip_recovery::recover(*session, {}, [](const ChartScanProgress &progress) {
    if (progress.stage == ChartScanProgressStage::ParsingCharts && progress.current > 0) {
      std::_Exit(73);
    }
  });
  std::_Exit(74);
}

void unexpectedExitPreservesRecoveryWork() {
  Fixture fixture;
  const auto first = fixture.indexedArchive("a.zip");
  const auto second = fixture.indexedArchive("b.zip");
  runCrashingChild(fixture.root, "after-delete");
  assert(!std::filesystem::exists(first.meta.BmsPath));
  assert(std::filesystem::exists(second.meta.BmsPath));
  sqlite3 *database = nullptr;
  assert(sqlite3_open((fixture.root / "library.db").string().c_str(), &database) == SQLITE_OK);
  sqlite3_stmt *statement = nullptr;
  assert(sqlite3_prepare_v2(database, "SELECT COUNT(*) FROM archive_unzip_recovery",
                          -1, &statement, nullptr) == SQLITE_OK);
  assert(sqlite3_step(statement) == SQLITE_ROW);
  assert(sqlite3_column_int(statement, 0) == 1);
  sqlite3_finalize(statement);
  assert(sqlite3_close(database) == SQLITE_OK);
}

void partialExtractionIsNotIndexedByOrdinaryStartupScan() {
  Fixture fixture;
  fixture.indexedArchive("a.zip", 4);
  runCrashingChild(fixture.root, "partial");
  auto session = fixture.repository.OpenSession();
  const auto pending = session->LoadUnzipRecovery();
  assert(pending && pending->size() == 1);
  const auto folder = pending->front().outputFolder;
  assert(std::filesystem::exists(folder / ".asobmashow_unzip_incomplete"));
  assert(std::filesystem::exists(folder / "song/chart0.bms"));
  ChartLibraryScanner scanner;
  const auto scanned = scanner.ScanAddedWithResult(*session, {folder.parent_path()});
  assert(scanned.completed && scanned.committed);
  ChartMetaQuery query;
  query.recursiveFolder = folder;
  query.rawSongData = true;
  assert(session->CountChartMeta(query) == 0);
  for (const auto &root : {folder, folder / "song", folder / "song/chart0.bms"}) {
    const auto added = scanner.ScanAddedWithResult(*session, {root});
    assert(added.completed && added.changedCount == 0);
    assert(session->CountChartMeta(query) == 0);
  }
  assert(archive_unzip_recovery::recover(*session).completed);
  assert(session->LoadUnzipRecovery()->empty());
  assert(!std::filesystem::exists(folder));
}

void unreadableOwnedMarkerDoesNotPublishPartialCharts() {
#ifndef _WIN32
  if (geteuid() == 0) return;
  Fixture fixture;
  const auto root = fixture.root / "library";
  const auto folder = root / "partial";
  std::filesystem::create_directories(folder);
  std::ofstream(folder / "chart.bms") << "#TITLE Partial\n#BPM 120\n#00111:01\n";
  const ArchiveUnzipRecoveryRecord record{
      .archivePath = fixture.root / "source.zip", .outputFolder = folder, .archiveKey = "key"};
  const auto marker = folder / ".asobmashow_unzip_incomplete";
  std::ofstream(marker) << record.archiveKey << '\n' << fspath_to_utf8(record.archivePath) << '\n';
  auto session = fixture.repository.OpenSession();
  assert(session->SaveUnzipRecovery(record));
  const auto permissions = std::filesystem::status(marker).permissions();
  std::filesystem::permissions(marker, std::filesystem::perms::none);
  ChartLibraryScanner scanner;
  const auto scan = scanner.ScanAddedWithResult(
      *session, {root}, nullptr, nullptr, nullptr, nullptr, nullptr, true);
  std::filesystem::permissions(marker, permissions);
  assert(!scan.completed && !scan.committed);
  assert(session->CountAllChartMeta() == 0);
  assert(session->LoadUnzipRecovery()->size() == 1);
  const auto retry = scanner.ScanAddedWithResult(*session, {root});
  assert(retry.completed);
  assert(session->CountAllChartMeta() == 0);
#endif
}

void nestedMarkerFilenameDoesNotHideExtractedChartsAfterDeletion() {
  Fixture fixture;
  const auto archivePath = fixture.root / "nested.zip";
  auto writer = makeArchiveWriteHandle();
  assert(archive_write_set_format_zip(writer.get()) == ARCHIVE_OK);
  assert(archive_write_open_filename(writer.get(), archivePath.string().c_str()) == ARCHIVE_OK);
  for (const auto &[name, contents] : std::vector<std::pair<std::string, std::string>>{
           {"songs/.asobmashow_unzip_incomplete", "ordinary archive metadata\n"},
           {"songs/chart.bms", "#TITLE Nested Marker\n#BPM 120\n#00111:01\n"}}) {
    auto entry = std::unique_ptr<archive_entry, decltype(&archive_entry_free)>(
        archive_entry_new(), archive_entry_free);
    archive_entry_set_pathname(entry.get(), name.c_str());
    archive_entry_set_size(entry.get(), contents.size());
    archive_entry_set_filetype(entry.get(), AE_IFREG);
    archive_entry_set_perm(entry.get(), 0644);
    assert(archive_write_header(writer.get(), entry.get()) == ARCHIVE_OK);
    assert(archive_write_data(writer.get(), contents.data(), contents.size()) ==
           static_cast<la_ssize_t>(contents.size()));
  }
  assert(archive_write_close(writer.get()) == ARCHIVE_OK);
  auto session = fixture.repository.OpenSession();
  auto batch = session->BeginScanBatch();
  assert(batch && batch->UpsertSolidArchive({.path = archivePath}));
  assert(batch->Commit());
  batch.reset();
  const auto result = runAll(fixture.repository, true);
  assert(result.success && result.scanCommitted && result.deletedCount == 1);
  assert(!std::filesystem::exists(archivePath));
  assert(session->CountAllChartMeta() == 1);
  assert(session->CountSolidArchives() == 0);
  assert(session->LoadUnzipRecovery()->empty());
  assert(std::filesystem::exists(fixture.root / "nested/songs/.asobmashow_unzip_incomplete"));
  ChartLibraryScanner scanner;
  assert(scanner.ScanWithResult(*session, {fixture.root}).completed);
  assert(session->CountAllChartMeta() == 1);
}

void mixedEncryptionDeleteModePreservesOriginal(bool warmCache) {
  Fixture fixture;
  const auto path = fixture.root / "mixed.7z";
  std::ofstream archive(path, std::ios::binary);
  archive.write(reinterpret_cast<const char *>(archive_sevenzip_fixtures::mixedEncryption),
                sizeof(archive_sevenzip_fixtures::mixedEncryption));
  archive.close();
  auto session = fixture.repository.OpenSession();
  auto batch = session->BeginScanBatch();
  assert(batch && batch->UpsertSolidArchive({.path = path}));
  assert(batch->Commit());
  batch.reset();
  if (warmCache) {
    std::vector<archive_file::Entry> entries;
    assert(archive_file::listEntries(path, entries));
    assert(entries.size() == 1 && entries.front().path == "chart.bms");
  }
  const auto result = runAll(fixture.repository, true);
  assert(!result.success && !result.cancelled && result.deletedCount == 0);
  assert(std::filesystem::exists(path));
  assert(!std::filesystem::exists(fixture.root / "mixed/.asobmashow_unzip_complete"));
  assert(session->LoadUnzipRecovery()->empty());
  assert(session->CountAllChartMeta() == 0 && session->CountSolidArchives() == 1);
}

void forgedEncryptionDeleteChild(const std::filesystem::path &root) {
  ChartRepository repository(root / "library.db");
  const auto path = root / "mixed.7z";
  const auto identity = archive_source_identity::KeyForPath(path);
  archive_file::setArchiveIndexCacheDirectory(root / "cache");
  std::vector<archive_file::Entry> entries;
  assert(archive_file::listEntries(path, entries));
  assert(entries.size() == 1 && entries.front().path == "chart.bms");
  const auto result = runAll(repository, true);
  assert(std::filesystem::exists(path));
  assert(!result.success && !result.cancelled && result.deletedCount == 0);
  assert(result.message.resolve().find("encrypted") != std::string::npos);
  assert(archive_source_identity::KeyForPath(path) == identity);
  assert(!std::filesystem::exists(root / "mixed/.asobmashow_unzip_complete"));
}

void forgedEncryptionDeletePreservesOriginal() {
  Fixture fixture;
  const auto path = fixture.root / "mixed.7z";
  std::ofstream archive(path, std::ios::binary);
  archive.write(reinterpret_cast<const char *>(archive_sevenzip_fixtures::mixedEncryption),
                sizeof(archive_sevenzip_fixtures::mixedEncryption));
  archive.close();
  auto session = fixture.repository.OpenSession();
  auto batch = session->BeginScanBatch();
  assert(batch && batch->UpsertSolidArchive({.path = path}));
  assert(batch->Commit());
  batch.reset();
  session.reset();
  std::vector<archive_file::Entry> entries;
  assert(archive_file::listEntries(path, entries));
  const auto cacheFile = std::filesystem::directory_iterator(fixture.root / "cache")->path();
  {
    std::fstream cache(cacheFile, std::ios::binary | std::ios::in | std::ios::out);
    cache.seekg(-1, std::ios::end);
    assert(cache.get() == 1);
    cache.seekp(-1, std::ios::end);
    cache.put(0);
    assert(cache.good());
  }
  const auto command = "\"" + testExecutable.string() + "\" --forged-encryption-delete-child \"" +
                       fixture.root.string() + "\"";
  assert(std::system(command.c_str()) == 0);
  assert(std::filesystem::exists(path));
}

void cancellationAfterJournalLeavesRecoverableOwnership(bool cancelInPause) {
  Fixture fixture;
  const auto original = fixture.indexedArchive("a.zip");
  auto session = fixture.repository.OpenSession();
  std::stop_source stop;
  const auto token = stop.get_token();
  std::filesystem::path folder;
  std::string key, error;
  bool sawCreatedFolder = false;
  const auto result = archive_file::unzipArchiveFully(original.meta.BmsPath, fixture.root, &error,
      &token, nullptr, [&] {
        if (cancelInPause && !folder.empty() && std::filesystem::exists(folder)) {
          sawCreatedFolder = true;
          stop.request_stop();
          return false;
        }
        return true;
      }, false, [&](const auto &destination, const auto &identity) {
        folder = destination;
        key = identity;
        const bool saved = session->SaveUnzipRecovery({
            .archivePath = original.meta.BmsPath, .outputFolder = folder,
            .archiveKey = key, .deleteOriginal = true});
        if (!cancelInPause) stop.request_stop();
        return saved;
      });
  assert(!result && stop.stop_requested() && error == "Unzip cancelled");
  assert(!cancelInPause || sawCreatedFolder);
  assert(std::filesystem::is_directory(folder));
  assert(archive_file::unzipFolderHasMatchingIncompleteMarker(folder, original.meta.BmsPath, key));
  assert(!std::filesystem::exists(folder / ".asobmashow_unzip_complete"));
  assert(session->LoadUnzipRecovery()->size() == 1);
  assert(archive_unzip_recovery::recover(*session).completed);
  assert(session->LoadUnzipRecovery()->empty());
  assert(!std::filesystem::exists(folder));
  assert(std::filesystem::exists(original.meta.BmsPath));
  const auto retried = runAll(fixture.repository, false);
  assert(retried.success && !retried.cancelled && retried.deletedCount == 0);
  assert(std::filesystem::exists(folder / ".asobmashow_unzip_complete"));
  assert(session->LoadUnzipRecovery()->empty());
}

void cancelledPartialExtractionRecoveryRemovesOwnedOutput() {
  Fixture fixture;
  const auto original = fixture.indexedArchive("a.zip", 4);
  std::stop_source stop;
  bool wroteFile = false;
  const auto result = runAll(fixture.repository, true, stop.get_token(),
      [&](const archive_file::UnzipProgress &progress) {
        if ((progress.message.find("Unzipping archive") != std::string::npos ||
             progress.message.find("Writing unzipped files") != std::string::npos) &&
            std::filesystem::exists(fixture.root / "a/song/chart0.bms")) {
          wroteFile = true;
          stop.request_stop();
        }
      });
  assert(wroteFile && result.cancelled && result.deletedCount == 0);
  auto session = fixture.repository.OpenSession();
  const auto pending = session->LoadUnzipRecovery();
  assert(pending && pending->size() == 1);
  const auto folder = pending->front().outputFolder;
  assert(archive_unzip_recovery::recover(*session).completed);
  assert(session->LoadUnzipRecovery()->empty());
  assert(!std::filesystem::exists(folder));
  assert(std::filesystem::exists(original.meta.BmsPath));
}

void singlePartialExtractionRecoveryCleansOutputAndAllowsRetry(bool cancel) {
  Fixture fixture;
  const auto original = fixture.archive(64);
  const auto folder = fixture.root / "song";
  std::stop_source stop;
  bool wroteFile = false;
  const auto result = ArchiveUnzipOperation::Run(
      original, fixture.repository, stop.get_token(),
      [&](const archive_file::UnzipProgress &progress) {
        if (progress.current > 0 && progress.current < progress.total &&
            progress.fraction < 0.98 &&
            progress.message.find("Unzipping archive") != std::string::npos) {
          for (const auto &entry : std::filesystem::directory_iterator(folder / "song")) {
            if (entry.is_regular_file() && entry.file_size() > 0) wroteFile = true;
          }
          if (wroteFile) {
            if (cancel) stop.request_stop();
            else throw std::runtime_error("test extraction failure");
          }
        }
      });
  assert(wroteFile && !result.success && result.cancelled == cancel);
  assert(!result.scanCommitted && !result.libraryChanged);
  assert(std::filesystem::exists(folder / ".asobmashow_unzip_incomplete"));
  assert(!std::filesystem::exists(folder / ".asobmashow_unzip_complete"));
  auto session = fixture.repository.OpenSession();
  const auto pending = session->LoadUnzipRecovery();
  assert(pending && pending->size() == 1);
  assert(pending->front().archivePath == original.meta.BmsPath);
  assert(pending->front().outputFolder == folder);
  assert(!pending->front().archiveKey.empty() && !pending->front().deleteOriginal);
  assert(session->CountAllChartMeta() == 0);
  assert(archive_unzip_recovery::recover(*session).completed);
  assert(session->LoadUnzipRecovery()->empty());
  assert(!std::filesystem::exists(folder));
  assert(std::filesystem::exists(original.meta.BmsPath));
  const auto retried = ArchiveUnzipOperation::Run(original, fixture.repository, {});
  assert(retried.success && retried.scanCommitted && retried.outputFolder == folder);
  assert(session->CountAllChartMeta() == 64);
  assert(session->LoadUnzipRecovery()->empty());
  assert(std::filesystem::exists(original.meta.BmsPath));
}

void cancelledRetryKeepsItsCompletedFolder() {
  namespace fs = std::filesystem;
  Fixture fixture;
  const auto record = fixture.archive(16, "retry.zip");
  std::stop_source stop;
  const auto cancelled = ArchiveUnzipOperation::Run(record, fixture.repository, stop.get_token(),
      [&](const archive_file::UnzipProgress &progress) {
        if (progress.message == "Unzipping archive" && progress.current && progress.current < progress.total)
          stop.request_stop();
      });
  assert(cancelled.cancelled && !cancelled.success);
  auto session = fixture.repository.OpenSession();
  const auto partial = session->LoadUnzipRecovery()->front().outputFolder;
  const auto retry = ArchiveUnzipOperation::Run(record, fixture.repository, {});
  assert(retry.success && retry.outputFolder != partial && session->CountAllChartMeta() == 16);
  const auto marker = partial / ".asobmashow_unzip_incomplete";
  // Empty reservations are valid after an interrupted extraction.
  for (int i = 0; i < 16; ++i)
    std::ofstream(partial / "song" / ("chart" + std::to_string(i) + ".bms"), std::ios::app);
  const auto count = [&] {
    return std::distance(fs::recursive_directory_iterator(partial), fs::recursive_directory_iterator{});
  };
  for (int pass = 0; pass < 2; ++pass) {
    const auto before = count();
    const auto paused = archive_unzip_recovery::recover(*session, {}, {}, [&] { return count() == before; });
    assert(!paused.completed && fs::exists(marker) && count() < before);
    assert(session->LoadUnzipRecovery()->size() == 1 && fs::exists(retry.chartPath));
  }
  assert(archive_unzip_recovery::recover(*session).completed && !fs::exists(partial));
  double fraction = 0;
  const auto final = ArchiveUnzipOperation::Run(record, fixture.repository, {}, [&](const auto &progress) {
    assert(progress.fraction >= fraction);
    fraction = progress.fraction;
    if (progress.message == "Using existing unzipped folder") assert(fraction < 1);
  });
  assert(final.success && final.reusedCompletedFolder && final.outputFolder == retry.outputFolder && fraction == 1);
  assert(session->CountAllChartMeta() == 16 && fs::exists(record.meta.BmsPath));
}

void foreignFilesPreserveIncompleteOutput() {
  namespace fs = std::filesystem;
  Fixture fixture;
  const auto original = fixture.indexedArchive("a.zip", 4);
  runCrashingChild(fixture.root, "partial");
  auto session = fixture.repository.OpenSession();
  const auto record = session->LoadUnzipRecovery()->front();
  const auto chart = record.outputFolder / "song/chart0.bms";
  const auto external = record.outputFolder / "song/user-added.txt";
  std::ofstream(external) << "retain me";
  const auto chartBytes = fs::file_size(chart);
  assert(!archive_unzip_recovery::recover(*session).completed);
  assert(fs::file_size(external) == 9 && fs::file_size(chart) == chartBytes);
  fs::remove(external);
  std::ofstream(chart, std::ios::app) << std::string(4096, 'x');
  assert(!archive_unzip_recovery::recover(*session).completed);
  assert(fs::file_size(chart) == chartBytes + 4096 && session->LoadUnzipRecovery()->size() == 1);
  assert(fs::exists(original.meta.BmsPath));
}

void replacementArchivePreservesIncompleteOutput() {
  Fixture fixture;
  const auto original = fixture.indexedArchive("a.zip", 4);
  runCrashingChild(fixture.root, "partial");
  auto session = fixture.repository.OpenSession();
  const auto record = session->LoadUnzipRecovery()->front();
  std::filesystem::rename(original.meta.BmsPath, fixture.root / "moved.zip");
  fixture.archive(4, "a.zip");
  assert(!archive_unzip_recovery::recover(*session).completed);
  assert(session->LoadUnzipRecovery()->size() == 1);
  assert(std::filesystem::exists(record.outputFolder / ".asobmashow_unzip_incomplete"));
  assert(std::filesystem::exists(record.outputFolder / "song/chart0.bms"));
}

std::atomic_int recoveryQueries{0}, recoveryRows{0}, chartWrites{0};

int traceUnzipScan(unsigned type, void *, void *statement, void *) {
  const auto *text = sqlite3_sql(static_cast<sqlite3_stmt *>(statement));
  if (!text) return 0;
  const std::string_view sql(text);
  if (type == SQLITE_TRACE_STMT && sql.starts_with("INSERT INTO chart_meta (")) ++chartWrites;
  if (sql.starts_with("SELECT archive_path, output_folder, archive_key, delete_original FROM archive_unzip_recovery")) {
    if (type == SQLITE_TRACE_STMT) ++recoveryQueries;
    if (type == SQLITE_TRACE_ROW) ++recoveryRows;
  }
  return 0;
}
int installUnzipScanTrace(sqlite3 *db, char **, const sqlite3_api_routines *) {
  return sqlite3_trace_v2(db, SQLITE_TRACE_STMT | SQLITE_TRACE_ROW, traceUnzipScan, nullptr);
}

void reusingOutputsReconcilesOnlyChangedCharts() {
  namespace fs = std::filesystem;
  auto trace = reinterpret_cast<void (*)()>(installUnzipScanTrace);
  assert(sqlite3_auto_extension(trace) == SQLITE_OK);
  {
    Fixture fixture;
    for (int i = 0; i < 16; ++i) fixture.indexedArchive("pack" + std::to_string(i) + ".zip");
    recoveryQueries = 0;
    recoveryRows = 0;
    const auto all = runAll(fixture.repository, false);
    assert(all.success && all.scanCommitted && all.completedCount == 16);
    assert(recoveryQueries == 1 && recoveryRows == 16);
  }
  {
    Fixture fixture;
    const auto record = fixture.archive(2);
    auto run = [&] { return ArchiveUnzipOperation::Run(record, fixture.repository, {}); };
    const auto initial = run();
    assert(initial.success && !initial.reusedCompletedFolder && initial.libraryChanged);
    auto session = fixture.repository.OpenSession();
    const auto revision = fixture.repository.GetLibraryRevision();
    chartWrites = 0;
    const auto same = run();
    assert(same.success && same.reusedCompletedFolder && !same.libraryChanged && fs::exists(same.chartPath));
    assert(fixture.repository.GetLibraryRevision() == revision && chartWrites == 0);
    const auto changedPath = initial.outputFolder / "song/chart1.bms";
    std::ofstream(changedPath, std::ios::trunc) << "#TITLE Changed\n#BPM 120\n#00111:01\n";
    const auto changed = run();
    assert(changed.success && changed.libraryChanged && chartWrites == 1);
    assert(fixture.repository.GetLibraryRevision() > revision);
    const auto other = initial.outputFolder / "song/chart0.bms";
    fs::rename(other, fixture.root / "moved.bms");
    const auto partial = run();
    assert(partial.success && partial.libraryChanged && partial.chartPath == changedPath);
    assert(session->CountAllChartMeta() == 1 && chartWrites == 1);
    fs::rename(changedPath, fixture.root / "second.bms");
    const auto empty = run();
    assert(empty.success && empty.libraryChanged && empty.chartPath.empty());
    assert(session->CountAllChartMeta() == 0 && fs::exists(record.meta.BmsPath));
  }
  assert(sqlite3_cancel_auto_extension(trace));
}

void singleSuccessfulIndexAcknowledgesRecovery(bool failAcknowledgement) {
  Fixture fixture;
  const auto record = fixture.archive();
  auto session = fixture.repository.OpenSession();
  if (failAcknowledgement) {
    executeSql(fixture.root / "library.db",
        "CREATE TRIGGER reject_ack BEFORE DELETE ON archive_unzip_recovery "
        "BEGIN SELECT RAISE(FAIL, 'test acknowledgement failure'); END");
  }
  bool sawPendingRecovery = false;
  double fraction = 0;
  const auto result = ArchiveUnzipOperation::Run(record, fixture.repository, {},
      [&](const archive_file::UnzipProgress &progress) {
        assert(progress.fraction >= fraction);
        fraction = progress.fraction;
        if (progress.message == "Unzip complete") {
          assert(fraction <= 0.98);
          const auto pending = session->LoadUnzipRecovery();
          assert(pending && pending->size() == 1);
          assert(!pending->front().deleteOriginal);
          assert(session->CountAllChartMeta() == 0);
          sawPendingRecovery = true;
        }
      });
  assert(sawPendingRecovery && result.scanCommitted && !result.cancelled);
  assert(failAcknowledgement ? fraction < 1 : fraction == 1);
  assert(session->CountAllChartMeta() == 1);
  assert(std::filesystem::exists(record.meta.BmsPath));
  assert(session->LoadUnzipRecovery()->size() == (failAcknowledgement ? 1 : 0));
  if (failAcknowledgement) {
    assert(result.message.resolve().find("recovery") != std::string::npos);
    executeSql(fixture.root / "library.db", "DROP TRIGGER reject_ack");
    assert(archive_unzip_recovery::recover(*session).completed);
    assert(session->LoadUnzipRecovery()->empty());
    assert(std::filesystem::exists(record.meta.BmsPath));
  } else {
    assert(result.success);
  }
}

void singleJournalFailurePreventsOutputCreation() {
  Fixture fixture;
  const auto record = fixture.archive();
  executeSql(fixture.root / "library.db",
      "CREATE TRIGGER reject_journal BEFORE INSERT ON archive_unzip_recovery "
      "BEGIN SELECT RAISE(FAIL, 'test journal failure'); END");
  const auto result = ArchiveUnzipOperation::Run(record, fixture.repository, {});
  assert(!std::filesystem::exists(fixture.root / "song"));
  assert(!result.success && !result.cancelled && !result.scanCommitted);
  assert(!result.libraryChanged && result.outputFolder.empty());
  assert(result.message.resolve().find("recovery") != std::string::npos);
  assert(std::filesystem::exists(record.meta.BmsPath));
  auto session = fixture.repository.OpenSession();
  assert(session->LoadUnzipRecovery()->empty());
  assert(session->CountAllChartMeta() == 0);
}

void singleDisconnectedOutputRetainsRecoveryUntilRestored() {
  Fixture fixture;
  const auto record = fixture.archive();
  const auto folder = fixture.root / "song";
  const auto moved = fixture.root / "song-offline";
  bool disconnected = false;
  const auto result = ArchiveUnzipOperation::Run(record, fixture.repository, {},
      [&](const archive_file::UnzipProgress &progress) {
        if (progress.message == "Refreshing library" && !disconnected) {
          std::filesystem::rename(folder, moved);
          disconnected = true;
        }
      });
  assert(disconnected);
  std::filesystem::rename(moved, folder);
  auto session = fixture.repository.OpenSession();
  const auto pending = session->LoadUnzipRecovery();
  assert(pending && pending->size() == 1);
  assert(pending->front().outputFolder == folder && !pending->front().deleteOriginal);
  assert(!result.success && !result.cancelled && !result.scanCommitted);
  assert(result.chartPath.empty() && session->CountAllChartMeta() == 0);
  assert(archive_unzip_recovery::recover(*session).completed);
  assert(session->LoadUnzipRecovery()->empty());
  assert(session->CountAllChartMeta() == 1);
  assert(std::filesystem::exists(record.meta.BmsPath));
}

void singleUnreadableOutputRetainsRecoveryUntilReadable(bool denyFile) {
#ifndef _WIN32
  if (geteuid() == 0) return;
  Fixture fixture;
  const auto record = fixture.archive();
  const auto folder = fixture.root / "song";
  const auto denied = denyFile ? folder / "song/chart0.bms" : folder;
  auto permissions = std::filesystem::perms::unknown;
  bool inaccessible = false;
  const auto result = ArchiveUnzipOperation::Run(record, fixture.repository, {},
      [&](const archive_file::UnzipProgress &progress) {
        if (progress.message == "Refreshing library" && !inaccessible) {
          permissions = std::filesystem::status(denied).permissions();
          std::filesystem::permissions(denied, std::filesystem::perms::none);
          inaccessible = true;
        }
      });
  assert(inaccessible);
  std::filesystem::permissions(denied, permissions);
  auto session = fixture.repository.OpenSession();
  const auto pending = session->LoadUnzipRecovery();
  assert(pending && pending->size() == 1);
  assert(pending->front().outputFolder == folder && !pending->front().deleteOriginal);
  assert(!result.success && !result.cancelled);
  assert(result.chartPath.empty() && session->CountAllChartMeta() == 0);
  assert(archive_unzip_recovery::recover(*session).completed);
  assert(session->LoadUnzipRecovery()->empty());
  assert(session->CountAllChartMeta() == 1);
  assert(std::filesystem::exists(record.meta.BmsPath));
#endif
}

void unverifiedPartialOutputRetainsRecovery(const std::string &kind) {
  Fixture fixture;
  const auto original = fixture.indexedArchive("a.zip", 4);
  runCrashingChild(fixture.root, "partial");
  auto session = fixture.repository.OpenSession();
  const auto record = session->LoadUnzipRecovery()->front();
  const auto marker = record.outputFolder / ".asobmashow_unzip_incomplete";
  if (kind == "legacy") {
    std::ofstream(marker, std::ios::trunc) << "1\n";
  } else if (kind == "torn") {
    std::ofstream(marker, std::ios::trunc) << record.archiveKey << '\n';
  } else if (kind == "collision") {
    std::ofstream(marker, std::ios::trunc)
        << record.archiveKey << '\n' << fspath_to_utf8(fixture.root / "other.zip") << '\n';
  } else if (kind == "symlink-marker") {
    const auto moved = fixture.root / "unrelated-marker";
    std::filesystem::rename(marker, moved);
    std::filesystem::create_symlink(moved, marker);
  } else if (kind == "symlink-folder") {
    const auto moved = fixture.root / "unrelated-folder";
    std::filesystem::rename(record.outputFolder, moved);
    std::filesystem::create_directory_symlink(moved, record.outputFolder);
  } else {
    assert(std::filesystem::remove(marker));
  }
  std::ofstream(record.outputFolder / "unrelated.txt") << "Keep user data";
  assert(!archive_unzip_recovery::recover(*session).completed);
  assert(session->LoadUnzipRecovery()->size() == 1);
  assert(std::filesystem::exists(record.outputFolder / "song/chart0.bms"));
  assert(std::filesystem::exists(record.outputFolder / "unrelated.txt"));
  assert(std::filesystem::exists(original.meta.BmsPath));
  assert(session->CountAllChartMeta() == 0);
}

void missingOutputRecoveryAcknowledgesOnlyAccessibleStorage(
    bool sourcePresent, bool deleteOriginal, bool storageAvailable) {
  Fixture fixture;
  const auto storage = fixture.root / "storage";
  const auto offlineStorage = fixture.root / "offline";
  const auto output = storage / "unzipped";
  std::filesystem::create_directories(output);
  const auto original = fixture.archive(1, "storage/song.zip");
  auto session = fixture.repository.OpenSession();
  assert(session->SaveUnzipRecovery({
      .archivePath = original.meta.BmsPath, .outputFolder = output,
      .archiveKey = archive_source_identity::KeyForPath(original.meta.BmsPath),
      .deleteOriginal = deleteOriginal}));
  std::ofstream(output / "partial.bms") << "partial output";
  std::filesystem::remove_all(output);
  if (!sourcePresent) assert(std::filesystem::remove(original.meta.BmsPath));
  if (!storageAvailable) std::filesystem::rename(storage, offlineStorage);

  const auto recovered = archive_unzip_recovery::recover(*session);
  assert(recovered.completed == storageAvailable);
  assert(!recovered.libraryChanged);
  assert(session->LoadUnzipRecovery()->size() == (storageAvailable ? 0 : 1));
  if (!storageAvailable) {
    std::filesystem::rename(offlineStorage, storage);
    assert(archive_unzip_recovery::recover(*session).completed);
    assert(session->LoadUnzipRecovery()->empty());
  }
  assert(std::filesystem::exists(original.meta.BmsPath) == sourcePresent);
  assert(!std::filesystem::exists(output));
  assert(archive_unzip_recovery::recover(*session).completed);
  assert(session->LoadUnzipRecovery()->empty());
}

void failedPartialCleanupRetainsRecovery() {
#ifndef _WIN32
  if (geteuid() == 0) return;
  Fixture fixture;
  const auto original = fixture.indexedArchive("a.zip", 4);
  runCrashingChild(fixture.root, "partial");
  auto session = fixture.repository.OpenSession();
  const auto record = session->LoadUnzipRecovery()->front();
  const auto denied = record.outputFolder / "song";
  const auto permissions = std::filesystem::status(denied).permissions();
  std::filesystem::permissions(denied, std::filesystem::perms::owner_read |
                                        std::filesystem::perms::owner_exec);
  const auto recovery = archive_unzip_recovery::recover(*session);
  std::filesystem::permissions(denied, permissions);
  assert(!recovery.completed);
  assert(session->LoadUnzipRecovery()->size() == 1);
  assert(std::filesystem::exists(original.meta.BmsPath));
  assert(std::filesystem::exists(record.outputFolder / ".asobmashow_unzip_incomplete"));
  assert(archive_unzip_recovery::recover(*session).completed);
  assert(session->LoadUnzipRecovery()->empty());
  assert(!std::filesystem::exists(record.outputFolder));
#endif
}

void absentSourceClearsUnverifiedRecoveryAndPreservesOutput(const std::string &kind) {
  Fixture fixture;
  const auto original = fixture.indexedArchive("a.zip", 4);
  runCrashingChild(fixture.root, "partial");
  auto session = fixture.repository.OpenSession();
  const auto record = session->LoadUnzipRecovery()->front();
  const auto moved = fixture.root / "original.offline";
  std::filesystem::rename(original.meta.BmsPath, moved);
  if (kind == "mismatched-marker") {
    std::ofstream(record.outputFolder / ".asobmashow_unzip_complete")
        << "other-key\n" << fspath_to_utf8(record.archivePath) << '\n';
  } else if (kind == "symlink-output") {
    const auto output = fixture.root / "preserved-output";
    std::filesystem::rename(record.outputFolder, output);
    std::filesystem::create_directory_symlink(output, record.outputFolder);
  }
  const auto recovered = archive_unzip_recovery::recover(*session);
  assert(recovered.completed && !recovered.libraryChanged);
  assert(session->LoadUnzipRecovery()->empty());
  assert(std::filesystem::exists(record.outputFolder / "song/chart0.bms"));
  assert(std::filesystem::exists(record.outputFolder / ".asobmashow_unzip_incomplete"));
  std::filesystem::rename(moved, original.meta.BmsPath);
  assert(archive_unzip_recovery::recover(*session).completed);
  assert(session->LoadUnzipRecovery()->empty());
  assert(std::filesystem::exists(record.outputFolder / "song/chart0.bms"));
}

void inaccessibleSourcePreservesPartialOutputAndRecovery() {
#ifndef _WIN32
  if (geteuid() == 0) return;
  Fixture fixture;
  fixture.indexedArchive("a.zip", 4);
  runCrashingChild(fixture.root, "partial");
  auto session = fixture.repository.OpenSession();
  const auto record = session->LoadUnzipRecovery()->front();
  const auto permissions = std::filesystem::status(fixture.root).permissions();
  std::filesystem::permissions(fixture.root, std::filesystem::perms::none);
  const auto recovered = archive_unzip_recovery::recover(*session);
  std::filesystem::permissions(fixture.root, permissions);
  assert(!recovered.completed);
  assert(session->LoadUnzipRecovery()->size() == 1);
  assert(std::filesystem::exists(record.outputFolder / "song/chart0.bms"));
  assert(archive_unzip_recovery::recover(*session).completed);
  assert(session->LoadUnzipRecovery()->empty());
  assert(!std::filesystem::exists(record.outputFolder));
#endif
}

void delayedDeletionRejectsReplacement(bool symlink, bool reuseCompletedFolder = false) {
  Fixture fixture;
  const auto record = fixture.indexedArchive("a.zip");
  std::filesystem::path reusedFolder;
  if (reuseCompletedFolder) {
    const auto extracted = ArchiveUnzipOperation::Run(record, fixture.repository, {});
    assert(extracted.success);
    reusedFolder = extracted.outputFolder;
  }
  ArchiveUnzipOperation operation(fixture.repository);
  assert(operation.start(record));
  const auto result = waitForResult(operation);
  assert(result.success && operation.canDeleteArchive() == !reuseCompletedFolder);
  if (reuseCompletedFolder) assert(result.outputFolder == reusedFolder);
  const auto originalKey = archive_file::cacheKeyForPath(record.meta.BmsPath);
  const auto replacement = fixture.archive(3, "replacement.zip").meta.BmsPath;
  if (symlink) {
    assert(std::filesystem::remove(replacement));
    std::filesystem::rename(record.meta.BmsPath, replacement);
    std::filesystem::create_symlink(replacement, record.meta.BmsPath);
    assert(archive_file::cacheKeyForPath(record.meta.BmsPath) == originalKey);
  } else {
    assert(std::filesystem::remove(record.meta.BmsPath));
    std::filesystem::copy_file(replacement, record.meta.BmsPath);
  }
  std::string message;
  assert(!deleteArchiveAndWait(operation, message));
  assert(!operation.canDeleteArchive());
  assert(std::filesystem::exists(record.meta.BmsPath));
  assert(std::filesystem::exists(replacement));
  assert(std::filesystem::exists(result.chartPath));
  assert(fixture.repository.OpenSession()->CountSolidArchives() == 1);
}

void batchDeletionRejectsReplacement(bool symlink) {
  Fixture fixture;
  const auto record = fixture.indexedArchive("a.zip");
  const auto replacement = fixture.archive(3, "replacement.zip").meta.BmsPath;
  const auto originalKey = archive_file::cacheKeyForPath(record.meta.BmsPath);
  bool replaced = false;
  const auto result = runAll(fixture.repository, true, {},
      [&](const archive_file::UnzipProgress &progress) {
        if (replaced || progress.message.find("Unzip complete") == std::string::npos) return;
        if (symlink) {
          assert(std::filesystem::remove(replacement));
          std::filesystem::rename(record.meta.BmsPath, replacement);
          std::filesystem::create_symlink(replacement, record.meta.BmsPath);
          assert(archive_file::cacheKeyForPath(record.meta.BmsPath) == originalKey);
        } else {
          assert(std::filesystem::remove(record.meta.BmsPath));
          std::filesystem::copy_file(replacement, record.meta.BmsPath);
        }
        replaced = true;
      });
  assert(replaced && !result.success && result.scanCommitted);
  assert(result.succeededCount == 1 && result.deletedCount == 0);
  assert(result.deletionFailedCount == 1);
  assert(std::filesystem::exists(record.meta.BmsPath));
  assert(std::filesystem::exists(replacement));
  assert(fixture.repository.OpenSession()->CountSolidArchives() == 1);
}

void reusedCompletedOutputNeverAuthorizesDeletion(const std::string &mediaState) {
  Fixture fixture;
  const auto record = fixture.indexedArchive("a.zip", 1, true);
  const auto extracted = ArchiveUnzipOperation::Run(record, fixture.repository, {}, nullptr, false);
  assert(extracted.success && !extracted.reusedCompletedFolder &&
         std::filesystem::exists(extracted.chartPath));
  for (const auto &name : {"sound.wav", "movie.mpg"}) {
    const auto path = extracted.chartPath.parent_path() / name;
    assert(std::filesystem::is_regular_file(path));
    if (mediaState == "missing") {
      assert(std::filesystem::remove(path));
    } else if (mediaState == "corrupted") {
      const auto size = std::filesystem::file_size(path);
      std::ofstream(path, std::ios::binary | std::ios::trunc) << std::string(size, 'x');
      assert(std::filesystem::file_size(path) == size);
    }
  }
  assert(archive_file::unzipFolderHasMatchingCompleteMarker(
      extracted.outputFolder, record.meta.BmsPath, extracted.archiveKey));
  ArchiveUnzipOperation operation(fixture.repository);
  assert(operation.start(record));
  const auto reused = waitForResult(operation);
  assert(reused.success && reused.scanCommitted && reused.outputFolder == extracted.outputFolder);
  assert(reused.reusedCompletedFolder);
  assert(!operation.canDeleteArchive());
  assert(!operation.startDeleteArchive());
  assert(!operation.inProgress() && !operation.takeDeleteResult());
  assert(reused.message.resolve().find("Original archive kept") != std::string::npos);
  assert(reused.message.resolve().find("not verified") != std::string::npos);
  assertRetainedTranslation(reused.message);
  assert(std::filesystem::exists(record.meta.BmsPath));
  assert(std::filesystem::exists(reused.chartPath));
  assert(fixture.repository.OpenSession()->CountSolidArchives() == 1);
  assert(fixture.repository.OpenSession()->CountAllChartMeta() == 1);
  for (const auto &name : {"sound.wav", "movie.mpg"}) {
    const auto path = reused.chartPath.parent_path() / name;
    assert(std::filesystem::exists(path) == (mediaState != "missing"));
    if (mediaState != "missing") {
      std::ifstream input(path, std::ios::binary);
      const std::string contents((std::istreambuf_iterator<char>(input)), {});
      assert(contents == (mediaState == "corrupted"
                              ? std::string(22, 'x') : "original media payload"));
    }
  }
  const auto kept = runAll(fixture.repository, false);
  assert(kept.success && kept.scanCommitted && kept.reusedCompletedFolder);
  assert(kept.deletedCount == 0 && std::filesystem::exists(record.meta.BmsPath));
  assert(kept.message.resolve().find("not verified") != std::string::npos);
  const auto fresh = runAll(fixture.repository, true);
  assert(fresh.success && !fresh.reusedCompletedFolder &&
         fresh.deletedCount == 1 && fresh.deletionFailedCount == 0);
  assert(!std::filesystem::exists(record.meta.BmsPath));
  auto freshOutput = extracted.outputFolder;
  freshOutput += " 2";
  for (const auto &name : {"sound.wav", "movie.mpg"}) {
    std::ifstream input(freshOutput / "song" / name, std::ios::binary);
    assert(std::string((std::istreambuf_iterator<char>(input)), {}) == "original media payload");
  }
}

void changeArchivePreservingSizeAndModificationTime(
    const std::filesystem::path &archivePath, bool replaceFile) {
  const auto originalKey = archive_file::cacheKeyForPath(archivePath);
  const auto modified = std::filesystem::last_write_time(archivePath);
  const auto size = std::filesystem::file_size(archivePath);
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  if (replaceFile) {
    const auto replacement = archivePath.parent_path() / "replacement.tmp";
    std::filesystem::copy_file(archivePath, replacement);
    std::filesystem::remove(archivePath);
    std::filesystem::rename(replacement, archivePath);
  } else {
    std::fstream archive(archivePath, std::ios::binary | std::ios::in | std::ios::out);
    char firstByte = 0;
    assert(archive.get(firstByte));
    archive.seekp(0);
    archive.put(firstByte ^ 1);
    archive.close();
    assert(archive);
  }
  std::filesystem::last_write_time(archivePath, modified);
  assert(std::filesystem::file_size(archivePath) == size);
  assert(archive_file::cacheKeyForPath(archivePath) == originalKey);
}

void deletionRejectsChangesWithPreservedMetadata(bool batch, bool replaceFile) {
  Fixture fixture;
  const auto record = fixture.indexedArchive("a.zip");
  if (batch) {
    bool changed = false;
    const auto result = runAll(fixture.repository, true, {},
        [&](const archive_file::UnzipProgress &progress) {
          if (changed || progress.message.find("Unzip complete") == std::string::npos) return;
          changeArchivePreservingSizeAndModificationTime(record.meta.BmsPath, replaceFile);
          changed = true;
        });
    assert(changed && result.scanCommitted);
    assert(result.deletedCount == 0 && result.deletionFailedCount == 1);
    assert(!result.success);
  } else {
    ArchiveUnzipOperation operation(fixture.repository);
    assert(operation.start(record));
    assert(waitForResult(operation).success && operation.canDeleteArchive());
    changeArchivePreservingSizeAndModificationTime(record.meta.BmsPath, replaceFile);
    std::string message;
    assert(!deleteArchiveAndWait(operation, message));
    assert(!operation.canDeleteArchive());
  }
  assert(std::filesystem::exists(record.meta.BmsPath));
  auto session = fixture.repository.OpenSession();
  assert(session->CountSolidArchives() == 1);
  assert(session->CountAllChartMeta() == 1);
}

void sourceIdentityRejectsMissingPathsDirectoriesAndSymlinks() {
  Fixture fixture;
  const auto record = fixture.archive();
  const auto key = archive_source_identity::KeyForPath(record.meta.BmsPath);
  assert(!key.empty());
  assert(archive_source_identity::KeyForPath(record.meta.BmsPath) == key);
  assert(archive_source_identity::KeyForPath(fixture.root).empty());
  assert(archive_source_identity::KeyForPath(fixture.root / "missing.zip").empty());
  const auto link = fixture.root / "linked.zip";
  std::filesystem::create_symlink(record.meta.BmsPath, link);
  assert(archive_source_identity::KeyForPath(link).empty());
}

void sourceIdentityDetectsChangesWithPreservedMetadata(bool replaceFile) {
  Fixture fixture;
  const auto record = fixture.archive();
  const auto original = archive_source_identity::KeyForPath(record.meta.BmsPath);
  assert(!original.empty());
  changeArchivePreservingSizeAndModificationTime(record.meta.BmsPath, replaceFile);
  const auto changed = archive_source_identity::KeyForPath(record.meta.BmsPath);
  assert(!changed.empty() && changed != original);
  assert(archive_source_identity::KeyForPath(record.meta.BmsPath) == changed);
}

void restartRecoversEveryCompletedCrashBoundary(const std::string &phase) {
  Fixture fixture;
  const auto first = fixture.indexedArchive("a.zip", 4);
  const auto second = fixture.indexedArchive("b.zip", 2);
  runCrashingChild(fixture.root, phase);
  ChartRepository restarted(fixture.root / "library.db");
  auto session = restarted.OpenSession();
  assert(session && session->EnsureSchema());
  const auto pending = session->LoadUnzipRecovery();
  assert(pending && !pending->empty());
  const bool firstSurvived = std::filesystem::exists(first.meta.BmsPath);
  const bool secondSurvived = std::filesystem::exists(second.meta.BmsPath);
  const int expectedCharts = phase == "complete" || phase == "after-delete" ? 4 : 6;
  if (phase == "during-index") {
    session.reset();
    runCrashingChild(fixture.root, "index", "--crash-recovery");
    session = restarted.OpenSession();
    assert(session);
    assert(!session->LoadUnzipRecovery()->empty());
  }
  const auto recovered = archive_unzip_recovery::recover(*session);
  assert(recovered.completed && recovered.libraryChanged);
  assert(session->CountAllChartMeta() == expectedCharts);
  assert(session->CountSolidArchives() == int(firstSurvived) + int(secondSurvived));
  assert(session->LoadUnzipRecovery()->empty());
  assert(std::filesystem::exists(first.meta.BmsPath) == firstSurvived);
  assert(std::filesystem::exists(second.meta.BmsPath) == secondSurvived);
  const auto revision = restarted.GetLibraryRevision();
  const auto repeated = archive_unzip_recovery::recover(*session);
  assert(repeated.completed && !repeated.libraryChanged);
  assert(restarted.GetLibraryRevision() == revision);
  assert(session->CountAllChartMeta() == expectedCharts);
}

void recoveryRetriesFailedCleanupIndexAndAcknowledgement() {
  for (const auto &failure : {"cleanup", "index", "acknowledgement"}) {
    Fixture fixture;
    fixture.indexedArchive("a.zip", 4);
    fixture.indexedArchive("b.zip", 2);
    runCrashingChild(fixture.root, "before-index");
    const std::string table = std::string(failure) == "cleanup" ? "solid_archives" :
                             std::string(failure) == "index" ? "chart_meta" : "archive_unzip_recovery";
    const std::string action = std::string(failure) == "index" ? "INSERT" : "DELETE";
    const auto sql = "CREATE TRIGGER reject_recovery BEFORE " + action + " ON " + table +
                     " BEGIN SELECT RAISE(FAIL, 'test recovery failure'); END";
    executeSql(fixture.root / "library.db", sql.c_str());
    ChartRepository restarted(fixture.root / "library.db");
    auto session = restarted.OpenSession();
    assert(!archive_unzip_recovery::recover(*session).completed);
    assert(session->LoadUnzipRecovery()->size() == 2);
    if (std::string(failure) == "cleanup") assert(session->CountSolidArchives() == 2);
    executeSql(fixture.root / "library.db", "DROP TRIGGER reject_recovery");
    assert(archive_unzip_recovery::recover(*session).completed);
    assert(session->LoadUnzipRecovery()->empty());
    assert(session->CountSolidArchives() == 0);
    assert(session->CountAllChartMeta() == 6);
  }
}

void journalFailurePreventsExtractionAndDeletion() {
  Fixture fixture;
  const auto record = fixture.indexedArchive("a.zip");
  executeSql(fixture.root / "library.db",
      "CREATE TRIGGER reject_journal BEFORE INSERT ON archive_unzip_recovery "
      "BEGIN SELECT RAISE(FAIL, 'test journal failure'); END");
  const auto result = runAll(fixture.repository, true);
  assert(!result.success && result.succeededCount == 0 && result.deletedCount == 0);
  assert(std::filesystem::exists(record.meta.BmsPath));
  assert(!std::filesystem::exists(fixture.root / "a"));
}

void tornCompleteMarkerCleansVerifiedPartialOutput() {
  Fixture fixture;
  const auto original = fixture.indexedArchive("a.zip", 4);
  runCrashingChild(fixture.root, "partial");
  auto session = fixture.repository.OpenSession();
  const auto record = session->LoadUnzipRecovery()->front();
  std::ofstream(record.outputFolder / ".asobmashow_unzip_complete") << record.archiveKey;
  assert(archive_unzip_recovery::recover(*session).completed);
  assert(session->LoadUnzipRecovery()->empty());
  assert(session->CountAllChartMeta() == 0 && session->CountSolidArchives() == 1);
  assert(std::filesystem::exists(original.meta.BmsPath));
  assert(!std::filesystem::exists(record.outputFolder));
}

void journalNormalizesPathAliasesForRecoveryAndAcknowledgement() {
  Fixture fixture;
  fixture.indexedArchive("a.zip");
  fixture.indexedArchive("b.zip");
  runCrashingChild(fixture.root, "after-delete");
  auto session = fixture.repository.OpenSession();
  auto record = session->LoadUnzipRecovery()->front();
  record.archivePath = fixture.root / "." / record.archivePath.filename();
  record.outputFolder = fixture.root / "." / record.outputFolder.filename();
  assert(session->SaveUnzipRecovery(record));
  const auto pending = session->LoadUnzipRecovery();
  assert(pending && pending->size() == 1);
  assert(pending->front().archivePath == record.archivePath.lexically_normal());
  assert(pending->front().outputFolder == record.outputFolder.lexically_normal());
  assert(archive_unzip_recovery::recover(*session).completed);
  assert(session->LoadUnzipRecovery()->empty());
}

void cancellingAnUnzipWaitingForRecoveryDoesNotBlockShutdown() {
  Fixture fixture;
  fixture.indexedArchive("a.zip");
  ArchiveUnzipOperation operation(fixture.repository);
  std::unique_lock recoveryLock(archive_unzip_recovery::operationMutex());
  assert(operation.startAll(true));
  auto shutdown = std::async(std::launch::async, [&] { operation.cancelAndWait(); });
  const bool cancelledWithoutRecoveryFinishing =
      shutdown.wait_for(std::chrono::seconds(1)) == std::future_status::ready;
  recoveryLock.unlock();
  shutdown.get();
  assert(cancelledWithoutRecoveryFinishing);
}

void singleUnzipWaitsForRecoveryAndCancelsWhileWaiting() {
  Fixture fixture;
  const auto record = fixture.archive();
  std::stop_source stop;
  std::promise<void> started;
  auto ready = started.get_future();
  std::unique_lock recoveryLock(archive_unzip_recovery::operationMutex());
  auto worker = std::async(std::launch::async, [&] {
    started.set_value();
    return ArchiveUnzipOperation::Run(record, fixture.repository, stop.get_token());
  });
  ready.wait();
  const bool waited = worker.wait_for(std::chrono::milliseconds(100)) == std::future_status::timeout;
  stop.request_stop();
  const bool cancelledWithoutRecoveryFinishing =
      worker.wait_for(std::chrono::seconds(1)) == std::future_status::ready;
  recoveryLock.unlock();
  const auto result = worker.get();
  assert(waited && cancelledWithoutRecoveryFinishing);
  assert(result.cancelled && !result.success && result.outputFolder.empty());
  assert(!std::filesystem::exists(fixture.root / "song"));
  auto session = fixture.repository.OpenSession();
  assert(session->LoadUnzipRecovery()->empty());
}

void inaccessibleChartSubfolderRetainsRecoveryUntilItCanBeIndexed(bool denyFile = false) {
#ifndef _WIN32
  if (geteuid() == 0) return;
  Fixture fixture;
  fixture.indexedArchive("a.zip", 4);
  fixture.indexedArchive("b.zip");
  runCrashingChild(fixture.root, "after-delete");
  auto session = fixture.repository.OpenSession();
  const auto record = session->LoadUnzipRecovery()->front();
  const auto denied = denyFile ? record.outputFolder / "song/chart0.bms"
                              : record.outputFolder / "song";
  const auto permissions = std::filesystem::status(denied).permissions();
  std::filesystem::permissions(denied, std::filesystem::perms::none);
  const auto recovery = archive_unzip_recovery::recover(*session);
  std::filesystem::permissions(denied, permissions);
  assert(!recovery.completed);
  assert(session->LoadUnzipRecovery()->size() == 1);
  assert(archive_unzip_recovery::recover(*session).completed);
  assert(session->LoadUnzipRecovery()->empty());
  assert(session->CountAllChartMeta() == 4);
#endif
}

void disconnectedOutputDuringFinalIndexRemainsQueuedAlongsideHealthyOutputs() {
  Fixture fixture;
  fixture.indexedArchive("a.zip", 4);
  fixture.indexedArchive("b.zip", 2);
  std::filesystem::path disconnected, moved;
  const auto result = runAll(fixture.repository, true, {},
      [&](const archive_file::UnzipProgress &progress) {
        if (progress.message != "Indexing extracted folders") return;
        auto session = fixture.repository.OpenSession();
        disconnected = session->LoadUnzipRecovery()->front().outputFolder;
        moved = disconnected.string() + "-offline";
        std::filesystem::rename(disconnected, moved);
      });
  assert(!disconnected.empty());
  std::filesystem::rename(moved, disconnected);
  assert(!result.success && !result.scanCommitted);
  auto session = fixture.repository.OpenSession();
  assert(session->LoadUnzipRecovery()->size() == 2);
  assert(archive_unzip_recovery::recover(*session).completed);
  assert(session->LoadUnzipRecovery()->empty());
  assert(session->CountAllChartMeta() == 6);
}

void invalidCompletedOutputWithMissingSourceIsAcknowledged() {
  Fixture fixture;
  fixture.indexedArchive("a.zip");
  fixture.indexedArchive("b.zip");
  runCrashingChild(fixture.root, "after-delete");
  auto session = fixture.repository.OpenSession();
  const auto record = session->LoadUnzipRecovery()->front();
  const auto marker = record.outputFolder / ".asobmashow_unzip_complete";
  std::ofstream(marker, std::ios::trunc) << "wrong key\n";
  assert(archive_unzip_recovery::recover(*session).completed);
  assert(session->LoadUnzipRecovery()->empty());
  assert(session->CountSolidArchives() == 2);
  ChartLibraryScanner scanner;
  const auto scan = scanner.ScanAddedWithResult(*session, {record.outputFolder});
  assert(scan.completed && scan.committed);
  assert(session->LoadUnzipRecovery()->empty());
  assert(session->CountAllChartMeta() == 1);
  assert(std::filesystem::exists(marker));
}

void batchDeletesEachOriginalBeforeStartingNextArchiveAndIndexesOnce() {
  Fixture fixture;
  const auto first = fixture.indexedArchive("a.zip");
  const auto second = fixture.indexedArchive("b.zip");
  const auto revision = fixture.repository.GetLibraryRevision();
  bool sawSecond = false;
  int indexStarts = 0;
  const auto result = runAll(fixture.repository, true, {},
      [&](const archive_file::UnzipProgress &progress) {
        assert(progress.fraction >= 0.0 && progress.fraction <= 1.0);
        if (progress.message.find("b.zip") != std::string::npos) {
          sawSecond = true;
          assert(!std::filesystem::exists(first.meta.BmsPath));
          auto session = fixture.repository.OpenSession();
          assert(session->CountSolidArchives() == 2);
          assert(fixture.repository.GetLibraryRevision() == revision);
          std::vector<bms_parser::ChartMeta> charts;
          session->SelectAllChartMeta(charts);
          assert(charts.empty());
        }
        if (progress.message == "Indexing extracted folders") {
          ++indexStarts;
          assert(fixture.repository.GetLibraryRevision() == revision);
          assert(!std::filesystem::exists(first.meta.BmsPath));
          assert(!std::filesystem::exists(second.meta.BmsPath));
        }
      });
  assert(result.success);
  assert(result.batch && result.archiveCount == 2);
  assert(result.completedCount == 2 && result.succeededCount == 2);
  assert(result.failedCount == 0 && result.deletionFailedCount == 0);
  assert(result.deletedCount == 2);
  assert(sawSecond);
  assert(indexStarts == 1);
  assert(result.chartPath.empty());
  assert(result.libraryChanged);
  assert(fixture.repository.GetLibraryRevision() == revision + 2);
  assert(!std::filesystem::exists(second.meta.BmsPath));
  auto session = fixture.repository.OpenSession();
  assert(session->CountSolidArchives() == 0);
  std::vector<bms_parser::ChartMeta> charts;
  session->SelectAllChartMeta(charts);
  assert(charts.size() == 2);
  for (const auto &chart : charts) {
    assert(std::filesystem::exists(chart.BmsPath));
  }
}

void batchKeepModeRetainsOriginalsAndIgnoresUnindexedArchives() {
  Fixture fixture;
  const auto first = fixture.indexedArchive("a.zip");
  const auto second = fixture.indexedArchive("b.zip");
  const auto unindexed = fixture.archive(1, "unindexed.zip");
  const auto revision = fixture.repository.GetLibraryRevision();
  const auto result = runAll(fixture.repository, false);
  assert(result.success && result.chartPath.empty());
  assert(result.succeededCount == 2 && result.deletedCount == 0);
  assert(std::filesystem::exists(first.meta.BmsPath));
  assert(std::filesystem::exists(second.meta.BmsPath));
  assert(std::filesystem::exists(unindexed.meta.BmsPath));
  auto session = fixture.repository.OpenSession();
  assert(session->CountSolidArchives() == 2);
  std::vector<bms_parser::ChartMeta> charts;
  session->SelectAllChartMeta(charts);
  assert(charts.size() == 2);
  assert(fixture.repository.GetLibraryRevision() == revision + 1);
}

void batchUsesTwoWorkerThreadsAndIndexesOnce(
    const std::string &extension, std::size_t requestedWorkers = 2,
    std::size_t expectedWorkers = 2) {
  Fixture fixture;
  for (const auto *name : {"a", "b", "c", "d"}) {
    fixture.indexedArchive(name + extension, 64);
  }
  std::set<std::size_t> active;
  std::set<std::thread::id> extractionThreads;
  std::size_t maximumActive = 0;
  double previousFraction = 0;
  int indexingPasses = 0;
  const auto result = ArchiveUnzipOperation::RunAll(fixture.repository, true, {},
      [&](const archive_file::UnzipProgress &progress) {
        assert(progress.fraction >= previousFraction);
        previousFraction = progress.fraction;
        if (progress.message == "Indexing extracted folders") {
          assert(active.empty());
          ++indexingPasses;
        }
        if (progress.indexing) return;
        if (progress.message.find("Preparing unzip") != std::string::npos) {
          extractionThreads.insert(std::this_thread::get_id());
          active.insert(progress.archiveIndex);
          maximumActive = std::max(maximumActive, active.size());
        }
        if (progress.message.find("Unzip complete") != std::string::npos) {
          active.erase(progress.archiveIndex);
        }
      }, {.maximumConcurrentArchives = requestedWorkers, .maximumWorkers = requestedWorkers,
          .maximumMemoryBytes = 1024ull * 1024 * 1024});
  assert(result.success && result.succeededCount == 4 && result.deletedCount == 4);
  assert(maximumActive >= 1 && maximumActive <= expectedWorkers &&
         extractionThreads.size() == expectedWorkers);
  assert(indexingPasses == 1 && result.scanCommitted);
}

void batchProgressCountsFinishedArchivesRatherThanTheReportingWorker() {
  Fixture fixture;
  fixture.indexedArchive("a.zip", 64);
  fixture.indexedArchive("b.zip", 64);
  std::uint64_t previousCount = 0;
  std::map<std::uint64_t, std::string> active;
  bool first = true;
  const auto result = ArchiveUnzipOperation::RunAll(fixture.repository, false, {},
      [&](const archive_file::UnzipProgress &progress) {
        if (progress.indexing) return;
        if (first) {
          assert(progress.current == 0);
          first = false;
        }
        assert(progress.current >= previousCount && progress.current <= progress.total);
        previousCount = progress.current;
        if (progress.message.find("Archive finished") != std::string::npos) {
          active.erase(progress.archiveIndex);
        } else {
          active[progress.archiveIndex] = progress.message;
        }
        assert(active.size() <= 2 && progress.activeArchives.size() == active.size());
        auto expected = active.begin();
        for (const auto &message : progress.activeArchives) {
          assert(message == expected->second);
          ++expected;
        }
      });
  assert(result.success && !first && previousCount == 2 && active.empty());
}

void singleZipExtractsOnMultipleWorkers() {
  Fixture fixture;
  const auto record = fixture.archive(64);
  archive_file::UnzipBudget budget{.limits = {.maximumWorkers = 4,
      .maximumMemoryBytes = 512ull * 1024 * 1024}};
  std::set<std::thread::id> threads;
  std::uint64_t previousCount = 0;
  std::string error;
  const auto result = archive_file::unzipArchiveFully(
      record.meta.BmsPath, fixture.root, &error, nullptr,
      [&](const archive_file::UnzipProgress &progress) {
        if (progress.current > 0 && progress.fraction < 0.98) {
          threads.insert(std::this_thread::get_id());
          assert(progress.current >= previousCount);
          previousCount = progress.current;
        }
      }, nullptr, false, nullptr, &budget);
  assert(result && threads.size() == 4 && previousCount == 64);
  for (int chart = 0; chart < 64; ++chart) {
    std::ifstream input(result->outputFolder / "song" / ("chart" + std::to_string(chart) + ".bms"));
    std::string title;
    std::getline(input, title);
    assert(title == "#TITLE Extracted song.zip" + std::to_string(chart));
  }
}

void batchAndEntryWorkersShareOneBudget() {
  Fixture fixture;
  fixture.indexedArchive("a.zip", 64);
  fixture.indexedArchive("b.zip", 64);
  std::map<std::uint64_t, std::set<std::thread::id>> archiveThreads;
  const auto result = ArchiveUnzipOperation::RunAll(fixture.repository, false, {},
      [&](const archive_file::UnzipProgress &progress) {
        if (!progress.indexing) {
          archiveThreads[progress.archiveIndex].insert(std::this_thread::get_id());
        }
      }, {.maximumConcurrentArchives = 2, .maximumWorkers = 4,
          .maximumMemoryBytes = 512ull * 1024 * 1024});
  assert(result.success && result.succeededCount == 2 && archiveThreads.size() == 2);
  // Each archive gets its outer worker plus one ZIP entry worker. Inner
  // workers from different archives need not overlap and may reuse an ID.
  for (const auto &[archive, threads] : archiveThreads) {
    if (threads.size() != 2) {
      std::cerr << "Archive " << archive << " used " << threads.size()
                << " extraction threads; expected its two-worker budget\n";
    }
    assert(threads.size() == 2);
  }
}

void unzipPlanDividesCpuAndMemoryRatherThanMultiplyingThem() {
  const archive_file::UnzipLimits limits{
      .maximumConcurrentArchives = 4, .maximumWorkers = 8,
      .maximumMemoryBytes = 512ull * 1024 * 1024};
  const auto single = archive_file::unzipExecutionPlan(limits);
  assert(single.archiveWorkers == 1 && single.workersPerArchive == 8);
  assert(single.memoryPerArchive == 512ull * 1024 * 1024);
  const auto batch = archive_file::unzipExecutionPlan(limits, 4);
  assert(batch.archiveWorkers == 4 && batch.workersPerArchive == 2);
  assert(batch.memoryPerArchive == 128ull * 1024 * 1024);
  const auto automatic = archive_file::unzipExecutionPlan(
      {.maximumWorkers = 8, .maximumMemoryBytes = 512ull * 1024 * 1024}, 4);
  assert(automatic.archiveWorkers == 2 && automatic.workersPerArchive == 4);
  assert(automatic.memoryPerArchive == 256ull * 1024 * 1024);
  const auto largerDevice = archive_file::unzipExecutionPlan(
      {.maximumWorkers = 16, .maximumMemoryBytes = 1024ull * 1024 * 1024}, 8);
  assert(largerDevice.archiveWorkers == 4 && largerDevice.workersPerArchive == 4);
  const auto lowMemory = archive_file::unzipExecutionPlan(
      {.maximumWorkers = 8, .maximumMemoryBytes = 128ull * 1024 * 1024}, 4);
  assert(lowMemory.archiveWorkers == 2 && lowMemory.workersPerArchive == 1);
  assert(lowMemory.memoryPerArchive == 64ull * 1024 * 1024);
}

void parallelBatchCancellationKeepsActiveAndQueuedOriginals(const std::string &extension) {
  Fixture fixture;
  for (const auto *name : {"a", "b", "c", "d"}) {
    fixture.indexedArchive(name + extension, 64);
  }
  std::stop_source stop;
  std::set<std::size_t> started;
  const auto result = ArchiveUnzipOperation::RunAll(
      fixture.repository, true, stop.get_token(),
      [&](const archive_file::UnzipProgress &progress) {
        if (progress.message.find("Preparing unzip") != std::string::npos) {
          started.insert(progress.archiveIndex);
        }
        if (progress.message.find("Writing unzipped files") != std::string::npos ||
            progress.message.find("Unzipping archive") != std::string::npos) {
          stop.request_stop();
        }
      }, {.maximumConcurrentArchives = 2, .maximumWorkers = 2});
  assert(result.cancelled && !result.success && result.deletedCount == 0);
  assert(!started.empty() && started.size() <= 2);
  for (const auto *name : {"a", "b", "c", "d"}) {
    assert(std::filesystem::exists(fixture.root / (name + extension)));
  }
}

void parallelBatchJoinsWorkersAfterProgressCallbackFailure() {
  Fixture fixture;
  fixture.indexedArchive("a.zip", 64);
  fixture.indexedArchive("b.zip", 64);
  const auto result = ArchiveUnzipOperation::RunAll(
      fixture.repository, true, {}, [](const archive_file::UnzipProgress &) {
        throw std::runtime_error("progress callback failed");
      });
  assert(!result.success && !result.cancelled && result.deletedCount == 0);
  assert(result.message.resolve().find("progress callback failed") != std::string::npos);
  assert(std::filesystem::exists(fixture.root / "a.zip"));
  assert(std::filesystem::exists(fixture.root / "b.zip"));
}

void oversizedFallbackEntryStreamsWithinLibraryBudget() {
  Fixture fixture;
  const auto path = fixture.root / "large-bzip.zip";
  auto writer = makeArchiveWriteHandle();
  assert(archive_write_set_format_zip(writer.get()) == ARCHIVE_OK);
  assert(archive_write_set_format_option(writer.get(), "zip", "compression", "bzip2") == ARCHIVE_OK);
  assert(archive_write_open_filename(writer.get(), path.string().c_str()) == ARCHIVE_OK);
  auto entry = std::unique_ptr<archive_entry, decltype(&archive_entry_free)>(
      archive_entry_new(), archive_entry_free);
  constexpr std::uint64_t size = 65ull * 1024 * 1024;
  const std::string chunk(64 * 1024, 'x');
  archive_entry_set_pathname(entry.get(), "song/large.wav");
  archive_entry_set_size(entry.get(), size);
  archive_entry_set_filetype(entry.get(), AE_IFREG);
  archive_entry_set_perm(entry.get(), 0644);
  assert(archive_write_header(writer.get(), entry.get()) == ARCHIVE_OK);
  for (std::uint64_t offset = 0; offset < size; offset += chunk.size()) {
    assert(archive_write_data(writer.get(), chunk.data(), chunk.size()) ==
           static_cast<la_ssize_t>(chunk.size()));
  }
  assert(archive_write_finish_entry(writer.get()) == ARCHIVE_OK);
  assert(archive_write_close(writer.get()) == ARCHIVE_OK);
  writer.reset();
  archive_file::UnzipBudget budget{.limits = {
      .maximumWorkers = 1, .maximumMemoryBytes = 32ull * 1024 * 1024}};
  std::string error;
  const auto output = archive_file::unzipArchiveFully(
      path, fixture.root / "output", &error, nullptr, {}, {}, false, {}, &budget);
  if (!output) std::cerr << error << '\n';
  assert(output && "large fallback member streams without a per-entry memory rejection");
  const auto file = output->outputFolder / "song/large.wav";
  assert(std::filesystem::file_size(file) == size && budget.writtenBytes == size);
  std::ifstream input(file, std::ios::binary);
  std::string actual(chunk.size(), '\0');
  for (std::uint64_t offset = 0; offset < size; offset += chunk.size()) {
    input.read(actual.data(), actual.size());
    assert(input && actual == chunk);
  }
}

void parallelBatchCannotOverspendItsSharedByteBudget() {
  Fixture fixture;
  for (const auto *name : {"a.zip", "b.zip", "c.zip", "d.zip"}) {
    fixture.indexedArchive(name);
  }
  const auto result = ArchiveUnzipOperation::RunAll(
      fixture.repository, false, {}, nullptr, {.maximumTotalBytes = 100});
  assert(!result.success && !result.cancelled);
  assert(result.succeededCount <= 1 && result.failedCount > 0);
  assert(result.message.resolve().find("expanded-byte limit") != std::string::npos);
  std::uint64_t written = 0;
  for (const auto *name : {"a", "b", "c", "d"}) {
    const auto path = fixture.root / name / "song" / "chart0.bms";
    if (std::filesystem::exists(path)) written += std::filesystem::file_size(path);
  }
  assert(written <= 100);
  assert(result.deletedCount == 0);
}

void parallelBatchReservesDistinctOutputFoldersForMatchingStems() {
  Fixture fixture;
  fixture.indexedArchive("same.zip", 64);
  fixture.indexedArchive("same.7z", 64);
  const auto result = ArchiveUnzipOperation::RunAll(fixture.repository, true, {});
  assert(result.success && result.succeededCount == 2 && result.deletedCount == 2);
  for (const auto *folder : {"same", "same 2"}) {
    assert(std::filesystem::exists(fixture.root / folder / ".asobmashow_unzip_complete"));
    assert(std::filesystem::exists(fixture.root / folder / "song" / "chart63.bms"));
  }
  auto session = fixture.repository.OpenSession();
  assert(session->CountAllChartMeta() == 128);
}

void batchBudgetStopsBeforeNextArchiveAndIndexesCompletedWork(bool deleteOriginals) {
  Fixture fixture;
  const auto first = fixture.indexedArchive("a.zip");
  const auto second = fixture.indexedArchive("b.zip");
  const auto third = fixture.indexedArchive("c.zip");
  const auto result = ArchiveUnzipOperation::RunAll(
      fixture.repository, deleteOriginals, {}, nullptr,
      {.maximumArchiveBytes = 100, .maximumTotalBytes = 100, .maximumConcurrentArchives = 1, .maximumWorkers = 1});
  assert(!result.success && !result.cancelled);
  assert(result.succeededCount == 1 && result.failedCount == 1);
  assert(result.completedCount == 2 && result.archiveCount == 3);
  assert(result.scanCommitted && result.libraryChanged);
  assert(result.message.resolve().find("expanded-byte limit") != std::string::npos);
  assert(std::filesystem::exists(first.meta.BmsPath) == !deleteOriginals);
  assert(std::filesystem::exists(second.meta.BmsPath));
  assert(std::filesystem::exists(third.meta.BmsPath));
  auto session = fixture.repository.OpenSession();
  std::vector<ChartMetaRecord> charts;
  session->QueryChartMeta({}, charts);
  assert(std::count_if(charts.begin(), charts.end(), [](const auto &chart) {
    return !chart.solidArchive;
  }) == 1);
}

void batchReservedSpaceRejectsExtractionWithoutDeletingOriginals() {
  Fixture fixture;
  const auto record = fixture.indexedArchive("space.zip");
  const auto result = ArchiveUnzipOperation::RunAll(
      fixture.repository, true, {}, nullptr,
      {.reservedFreeBytes = std::numeric_limits<std::uint64_t>::max()});
  assert(!result.success && result.failedCount == 1);
  assert(result.succeededCount == 0 && result.deletedCount == 0);
  assert(result.message.resolve().find("free-space") != std::string::npos);
  assert(std::filesystem::exists(record.meta.BmsPath));
  auto session = fixture.repository.OpenSession();
  const auto recovery = session->LoadUnzipRecovery();
  assert(recovery && recovery->empty());
}

void batchBudgetFailureRemainsVisibleWhenFinalIndexAlsoFails() {
  Fixture fixture;
  fixture.indexedArchive("a.zip");
  const auto second = fixture.indexedArchive("b.zip");
  fixture.failChartWrites();
  const auto result = ArchiveUnzipOperation::RunAll(
      fixture.repository, true, {}, nullptr,
      {.maximumArchiveBytes = 100, .maximumTotalBytes = 100, .maximumConcurrentArchives = 1, .maximumWorkers = 1});
  assert(!result.success && !result.scanCommitted);
  assert(result.succeededCount == 1 && result.failedCount == 1);
  assert(result.message.resolve().find("expanded-byte limit") != std::string::npos);
  assert(result.message.resolve().find("Failed to index extracted folders") != std::string::npos);
  assert(std::filesystem::exists(second.meta.BmsPath));
}

void batchChargesPartialFailedWritesAgainstLaterArchives() {
  Fixture fixture;
  const auto first = fixture.indexedArchive("a.zip", 2);
  const auto second = fixture.indexedArchive("b.zip");
  const auto third = fixture.indexedArchive("c.zip");
  bool blockedSecondFile = false;
  const auto result = ArchiveUnzipOperation::RunAll(
      fixture.repository, true, {},
      [&](const archive_file::UnzipProgress &progress) {
        if (!blockedSecondFile && progress.archiveIndex == 1 &&
            (progress.message.find("Writing unzipped files") != std::string::npos ||
             progress.message.find("Unzipping archive") != std::string::npos) &&
            std::filesystem::exists(fixture.root / "a/song/chart0.bms") &&
            std::filesystem::file_size(fixture.root / "a/song/chart0.bms") > 0) {
          const auto blocked = fixture.root / "a" / "song" / "chart1.bms";
          assert(std::filesystem::is_regular_file(blocked) && std::filesystem::file_size(blocked) == 0);
          assert(std::filesystem::remove(blocked));
          std::filesystem::create_directory(blocked);
          blockedSecondFile = true;
        }
      }, {.maximumTotalBytes = 150, .maximumConcurrentArchives = 1, .maximumWorkers = 1});
  assert(blockedSecondFile && !result.success && !result.cancelled);
  assert(result.succeededCount == 1 && result.failedCount == 2);
  assert(result.deletedCount == 1 && result.scanCommitted);
  assert(result.message.resolve().find("expanded-byte limit") != std::string::npos);
  assert(std::filesystem::exists(first.meta.BmsPath));
  assert(!std::filesystem::exists(second.meta.BmsPath));
  assert(std::filesystem::exists(third.meta.BmsPath));
  assert(std::filesystem::exists(fixture.root / "a" / ".asobmashow_unzip_incomplete"));
}

void batchFailurePreservesOriginalAndContinues() {
  Fixture fixture;
  const auto first = fixture.indexedArchive("a.zip");
  const auto second = fixture.indexedArchive("b.zip");
  std::ofstream(first.meta.BmsPath, std::ios::trunc) << "not an archive";
  const auto result = runAll(fixture.repository, true);
  assert(!result.success && !result.cancelled);
  assert(result.completedCount == 2 && result.succeededCount == 1);
  assert(result.failedCount == 1 && result.deletedCount == 1);
  assert(std::filesystem::exists(first.meta.BmsPath));
  assert(!std::filesystem::exists(second.meta.BmsPath));
  auto session = fixture.repository.OpenSession();
  assert(session->CountSolidArchives() == 1);
  assert(session->CountAllChartMeta() == 1);
}

void batchDeleteReextractsInsteadOfTrustingCompletedFolder(bool removeFile) {
  Fixture fixture;
  const auto record = fixture.indexedArchive("song.zip");
  const auto original = ArchiveUnzipOperation::Run(record, fixture.repository, {});
  assert(original.success && !original.chartPath.empty());
  std::ifstream input(original.chartPath, std::ios::binary);
  const std::string contents((std::istreambuf_iterator<char>(input)), {});
  input.close();
  assert(!contents.empty());
  if (removeFile) {
    assert(std::filesystem::remove(original.chartPath));
  } else {
    std::ofstream(original.chartPath, std::ios::binary | std::ios::trunc)
        << std::string(contents.size(), 'x');
  }
  assert(std::filesystem::exists(original.outputFolder / ".asobmashow_unzip_complete"));
  const auto result = runAll(fixture.repository, true);
  assert(result.success && result.deletedCount == 1);
  assert(!std::filesystem::exists(record.meta.BmsPath));
  auto freshOutput = original.outputFolder;
  freshOutput += " 2";
  const auto freshChart = freshOutput / original.chartPath.lexically_relative(original.outputFolder);
  assert(std::filesystem::is_regular_file(freshChart));
  std::ifstream restored(freshChart, std::ios::binary);
  assert(std::string((std::istreambuf_iterator<char>(restored)), {}) == contents);
  assert(std::filesystem::exists(original.chartPath) == !removeFile);
}

void batchFailedFinalScanReportsFailureAndPreservesExtractedFiles() {
  Fixture fixture;
  const auto first = fixture.indexedArchive("a.zip");
  const auto second = fixture.indexedArchive("b.zip");
  fixture.failChartWrites();
  const auto result = runAll(fixture.repository, true);
  assert(!result.success && !result.cancelled);
  assert(result.completedCount == 2 && result.failedCount == 0);
  assert(result.succeededCount == 2 && result.deletedCount == 2);
  assert(!result.scanCommitted);
  assert(result.message.resolve().find("Failed to index extracted folders") != std::string::npos);
  assert(!std::filesystem::exists(first.meta.BmsPath));
  assert(!std::filesystem::exists(second.meta.BmsPath));
  assert(std::filesystem::exists(fixture.root / "a" / "song" / "chart0.bms"));
  assert(std::filesystem::exists(fixture.root / "b" / "song" / "chart0.bms"));
  auto session = fixture.repository.OpenSession();
  assert(session->CountSolidArchives() == 0);
  assert(session->CountAllChartMeta() == 0);
}

void batchCancellationPreservesCurrentAndRemainderAfterPriorDeletion() {
  Fixture fixture;
  const auto first = fixture.indexedArchive("a.zip");
  const auto second = fixture.indexedArchive("b.zip", 4);
  const auto third = fixture.indexedArchive("c.zip");
  bool sawThird = false;
  int indexStarts = 0;
  std::stop_source stop;
  const auto result = runAll(fixture.repository, true, stop.get_token(),
      [&](const archive_file::UnzipProgress &progress) {
        sawThird = sawThird || progress.message.find("c.zip") != std::string::npos;
        if (progress.message.find("b.zip") != std::string::npos &&
            progress.message.find("Preparing unzip") != std::string::npos) {
          stop.request_stop();
        }
        if (progress.message == "Indexing extracted folders") {
          ++indexStarts;
          assert(stop.stop_requested());
        }
      });
  assert(result.cancelled && !result.success);
  assert(result.archiveCount == 3 && result.completedCount == 1);
  assert(result.succeededCount == 1 && result.deletedCount == 1);
  assert(!sawThird);
  assert(indexStarts == 1 && result.scanCommitted);
  assert(result.libraryChanged && result.chartPath.empty());
  assert(!std::filesystem::exists(first.meta.BmsPath));
  assert(std::filesystem::exists(second.meta.BmsPath));
  assert(std::filesystem::exists(third.meta.BmsPath));
  auto session = fixture.repository.OpenSession();
  assert(session->CountSolidArchives() == 2);
  std::vector<bms_parser::ChartMeta> charts;
  session->SelectAllChartMeta(charts);
  assert(charts.size() == 1);
  for (const auto &chart : charts) {
    assert(chart.Title.find("c.zip") == std::string::npos);
  }
}

void cancellationDuringFinalIndexDoesNotInterruptTheScan() {
  Fixture fixture;
  fixture.indexedArchive("a.zip", 4);
  fixture.indexedArchive("b.zip", 4);
  std::stop_source stop;
  int indexStarts = 0;
  const auto result = runAll(fixture.repository, false, stop.get_token(),
      [&](const archive_file::UnzipProgress &progress) {
        if (progress.message == "Indexing extracted folders") {
          ++indexStarts;
          stop.request_stop();
        }
      });
  assert(indexStarts == 1);
  assert(result.cancelled && result.scanCommitted && result.libraryChanged);
  auto session = fixture.repository.OpenSession();
  assert(session->CountAllChartMeta() == 8);
  assert(session->CountSolidArchives() == 2);
}

void batchCancelledBeforeQueryDoesNotExtractOrDelete() {
  Fixture fixture;
  const auto record = fixture.indexedArchive("a.zip");
  std::stop_source stop;
  stop.request_stop();
  const auto result = runAll(fixture.repository, true, stop.get_token());
  assert(result.cancelled && !result.success && !result.libraryChanged);
  assert(std::filesystem::exists(record.meta.BmsPath));
  auto session = fixture.repository.OpenSession();
  assert(session->CountAllChartMeta() == 0);
  assert(session->CountSolidArchives() == 1);
}

void batchCleanupFailureRollsBackArchiveRecordsAndStillIndexesOutputs() {
  Fixture fixture;
  const auto first = fixture.indexedArchive("a.zip");
  const auto second = fixture.indexedArchive("b.zip");
  sqlite3 *database = nullptr;
  assert(sqlite3_open((fixture.root / "library.db").string().c_str(), &database) == SQLITE_OK);
  assert(sqlite3_exec(database,
      "CREATE TRIGGER reject_archive_delete BEFORE DELETE ON solid_archives "
      "WHEN OLD.path LIKE '%b.zip' BEGIN SELECT RAISE(FAIL, 'test cleanup failure'); END",
      nullptr, nullptr, nullptr) == SQLITE_OK);
  assert(sqlite3_close(database) == SQLITE_OK);
  const auto result = runAll(fixture.repository, true);
  assert(!result.success && result.scanCommitted && result.libraryChanged);
  assert(result.succeededCount == 2 && result.failedCount == 0);
  assert(result.deletedCount == 2 && result.deletionFailedCount == 2);
  assert(!std::filesystem::exists(first.meta.BmsPath));
  assert(!std::filesystem::exists(second.meta.BmsPath));
  assert(result.message.resolve().find("Failed to remove deleted archive records") != std::string::npos);
  auto session = fixture.repository.OpenSession();
  assert(session->CountSolidArchives() == 2);
  assert(session->CountAllChartMeta() == 2);
}

void batchWorkerGuardsDuplicateStartsAndKeepsShutdownNotifications() {
  Fixture fixture;
  const auto first = fixture.indexedArchive("a.zip", 4);
  const auto second = fixture.indexedArchive("b.zip");
  ArchiveUnzipOperation operation(fixture.repository);
  const auto revision = fixture.repository.GetLibraryRevision();
  assert(operation.startAll(false));
  assert(!operation.startAll(true));
  assert(!operation.start(first));
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
  while (fixture.repository.GetLibraryRevision() == revision &&
         std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  assert(fixture.repository.GetLibraryRevision() > revision);
  operation.cancelAndWait();
  operation.cancelAndWait();
  assert(!operation.inProgress());
  assert(!operation.takeProgress() && !operation.takeResult());
  assert(operation.takeLibraryChanged());
  assert(!operation.takeLibraryChanged());
  assert(!operation.canDeleteArchive());
  assert(std::filesystem::exists(first.meta.BmsPath));
  assert(std::filesystem::exists(second.meta.BmsPath));
  assert(operation.startAll(true));
  const auto result = waitForResult(operation);
  assert(result.batch && result.success && result.deletedCount == 2);
  assert(result.chartPath.empty() && !operation.canDeleteArchive());
  assert(operation.takeLibraryChanged());
  assert(!operation.takeLibraryChanged());
}

void emptyBatchCompletesWithoutLibraryChanges() {
  Fixture fixture;
  ArchiveUnzipOperation operation(fixture.repository);
  assert(operation.startAll(true));
  const auto result = waitForResult(operation);
  assert(result.batch && result.success && !result.cancelled);
  assert(result.archiveCount == 0 && result.completedCount == 0);
  assert(result.chartPath.empty() && !result.libraryChanged);
  assert(!operation.takeLibraryChanged() && !operation.canDeleteArchive());
}

void successPreservesUnrelatedLibraryAndRequiresExplicitDeletion() {
  Fixture fixture;
  const auto unrelated = fixture.root / "unrelated";
  std::filesystem::create_directories(unrelated);
  std::ofstream(unrelated / "other.bms") << "#TITLE Other\n#BPM 150\n#00111:01\n";
  auto session = fixture.repository.OpenSession();
  ChartLibraryScanner scanner;
  const auto initial = scanner.ScanAddedWithResult(*session, {unrelated});
  assert(initial.completed && initial.committed);
  std::filesystem::remove_all(unrelated);
  const auto record = fixture.archive();
  ArchiveUnzipOperation operation(fixture.repository);
  std::string message;
  assert(!deleteArchiveAndWait(operation, message));
  assert(operation.start(record));
  assert(!operation.start(record));
  const auto result = waitForResult(operation);
  assert(result.success && !result.cancelled);
  assert(!operation.inProgress());
  assert(!result.outputFolder.empty());
  assert(std::filesystem::exists(result.chartPath));
  assert(result.chartPath.lexically_relative(result.outputFolder).begin()->string() != "..");
  assert(result.archivePath == record.meta.BmsPath);
  assert(!result.reusedCompletedFolder);
  assert(std::filesystem::exists(record.meta.BmsPath));
  std::vector<bms_parser::ChartMeta> charts;
  session->SelectAllChartMeta(charts);
  assert(charts.size() == 2);
  assert(operation.canDeleteArchive());
  assert(deleteArchiveAndWait(operation, message));
  assert(!std::filesystem::exists(record.meta.BmsPath));
  assert(std::filesystem::exists(result.chartPath));
  assert(!operation.canDeleteArchive());
  assert(!deleteArchiveAndWait(operation, message));
}

void singleDeleteCancellationAllowsRetryAndGuardsDuplicateStarts() {
  Fixture fixture;
  const auto record = fixture.indexedArchive("a.zip");
  ArchiveUnzipOperation operation(fixture.repository);
  assert(operation.start(record));
  const auto extracted = waitForResult(operation);
  assert(extracted.success && operation.takeLibraryChanged());
  auto operationLock = archive_unzip_recovery::acquireOperationLock({});
  assert(operation.startDeleteArchive());
  assert(operation.inProgress());
  assert(!operation.startDeleteArchive());
  assert(!operation.start(record) && !operation.startAll(true));
  assert(!operation.canDeleteArchive());
  assert(!operation.takeResult() && !operation.takeDeleteResult());
  operation.requestCancel();
  const auto cancelled = waitForDeleteResult(operation);
  assert(!cancelled.deleted && cancelled.canRetry);
  assert(!operation.inProgress() && operation.canDeleteArchive());
  assert(!operation.takeLibraryChanged());
  assert(std::filesystem::exists(record.meta.BmsPath));
  assert(fixture.repository.OpenSession()->CountSolidArchives() == 1);
  operationLock.unlock();
  assert(operation.startDeleteArchive());
  const auto deleted = waitForDeleteResult(operation);
  assert(deleted.deleted && !deleted.canRetry);
  assert(!operation.inProgress() && !operation.canDeleteArchive());
  assert(!operation.takeResult() && !operation.takeDeleteResult());
  assert(operation.takeLibraryChanged() && !operation.takeLibraryChanged());
  assert(!std::filesystem::exists(record.meta.BmsPath));
  assert(std::filesystem::exists(extracted.chartPath));
  assert(fixture.repository.OpenSession()->CountSolidArchives() == 0);
}

void singleDeleteKeepsMutationNotification(bool failCleanup, bool shutdown) {
  Fixture fixture;
  const auto record = fixture.indexedArchive("a.zip");
  ArchiveUnzipOperation operation(fixture.repository);
  assert(operation.start(record));
  const auto extracted = waitForResult(operation);
  assert(extracted.success && operation.takeLibraryChanged());
  if (failCleanup) {
    executeSql(fixture.root / "library.db",
        "CREATE TRIGGER reject_archive_delete BEFORE DELETE ON solid_archives "
        "BEGIN SELECT RAISE(FAIL, 'test cleanup failure'); END");
  }
  assert(operation.startDeleteArchive());
  if (shutdown) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (std::filesystem::exists(record.meta.BmsPath) &&
           std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    assert(!std::filesystem::exists(record.meta.BmsPath));
    operation.cancelAndWait();
    operation.cancelAndWait();
  } else {
    const auto deleted = waitForDeleteResult(operation);
    assert(deleted.deleted && !deleted.canRetry);
    assertRetainedTranslation(deleted.message);
    assert((deleted.message.resolve().find("Failed to refresh library") != std::string::npos) == failCleanup);
  }
  assert(!operation.inProgress() && !operation.canDeleteArchive());
  assert(!operation.takeResult() && !operation.takeDeleteResult());
  assert(operation.takeLibraryChanged() && !operation.takeLibraryChanged());
  assert(!std::filesystem::exists(record.meta.BmsPath));
  assert(std::filesystem::exists(extracted.chartPath));
  auto session = fixture.repository.OpenSession();
  assert(session->CountAllChartMeta() == 1);
  assert(session->CountSolidArchives() == (failCleanup ? 1 : 0));
}

void keepAndDestructionNeverDeleteArchive() {
  Fixture fixture;
  const auto record = fixture.archive();
  {
    ArchiveUnzipOperation operation(fixture.repository);
    assert(operation.start(record));
    assert(waitForResult(operation).success);
    operation.keepArchive();
    std::string message;
    assert(!operation.canDeleteArchive());
    assert(!deleteArchiveAndWait(operation, message));
  }
  assert(std::filesystem::exists(record.meta.BmsPath));
}

void failuresNeverOfferDeletion() {
  Fixture fixture;
  auto record = fixture.archive();
  std::ofstream(record.meta.BmsPath, std::ios::trunc) << "not an archive";
  ArchiveUnzipOperation operation(fixture.repository);
  assert(operation.start(record));
  const auto result = waitForResult(operation);
  assert(!result.success && !result.cancelled);
  assert(!result.message.empty());
  assert(!operation.canDeleteArchive());
  assert(std::filesystem::exists(record.meta.BmsPath));
  record.solidArchive = false;
  assert(!operation.start(record));
}

void cancellationBeforeExtractionAndDuringRefreshIsNotSuccess() {
  Fixture fixture;
  const auto record = fixture.archive();
  std::stop_source cancelled;
  cancelled.request_stop();
  const auto before = ArchiveUnzipOperation::Run(record, fixture.repository, cancelled.get_token());
  assert(before.cancelled && !before.success);
  assert(before.outputFolder.empty());
  std::stop_source during;
  const auto after = ArchiveUnzipOperation::Run(record, fixture.repository, during.get_token(),
      [&](const archive_file::UnzipProgress &progress) {
        if (progress.message == "Refreshing library") {
          during.request_stop();
        }
      });
  assert(after.cancelled && !after.success);
  assert(!after.outputFolder.empty());
  assert(std::filesystem::exists(record.meta.BmsPath));
  auto session = fixture.repository.OpenSession();
  assert(session->LoadUnzipRecovery()->size() == 1);
  assert(archive_unzip_recovery::recover(*session).completed);
  assert(session->LoadUnzipRecovery()->empty());
  assert(session->CountAllChartMeta() == 1);
  assert(std::filesystem::exists(record.meta.BmsPath));
}

void failedScanIsNotSuccess() {
  Fixture fixture;
  const auto record = fixture.archive();
  fixture.failChartWrites();
  ArchiveUnzipOperation operation(fixture.repository);
  assert(operation.start(record));
  const auto result = waitForResult(operation);
  assert(!result.success && !result.cancelled);
  assert(!result.outputFolder.empty());
  assert(!operation.canDeleteArchive());
  assert(std::filesystem::exists(record.meta.BmsPath));
  auto session = fixture.repository.OpenSession();
  const auto pending = session->LoadUnzipRecovery();
  assert(pending && pending->size() == 1);
  assert(pending->front().outputFolder == result.outputFolder);
  assert(!pending->front().deleteOriginal);
  executeSql(fixture.root / "library.db", "DROP TRIGGER reject_chart");
  assert(archive_unzip_recovery::recover(*session).completed);
  assert(session->LoadUnzipRecovery()->empty());
  assert(session->CountAllChartMeta() == 1);
  assert(std::filesystem::exists(record.meta.BmsPath));
}

void shutdownDiscardsPendingPublicationsAndAllowsRestart() {
  Fixture fixture;
  const auto record = fixture.archive();
  ArchiveUnzipOperation operation(fixture.repository);
  assert(operation.start(record));
  operation.cancelAndWait();
  assert(!operation.inProgress());
  assert(!operation.takeResult());
  assert(!operation.takeProgress());
  assert(!operation.canDeleteArchive());
  assert(std::filesystem::exists(record.meta.BmsPath));
  assert(operation.start(record));
  assert(waitForResult(operation).success);
}

void cancelledScanExposesCommittedChangesWithoutSuccess() {
  Fixture fixture;
  const auto record = fixture.archive(4);
  const auto revision = fixture.repository.GetLibraryRevision();
  std::stop_source stop;
  const auto result = ArchiveUnzipOperation::Run(
      record, fixture.repository, stop.get_token(),
      [&](const archive_file::UnzipProgress &progress) {
        if (progress.message == "Indexing extracted charts" && progress.current > 0) {
          stop.request_stop();
        }
      });
  assert(result.cancelled && !result.success);
  auto session = fixture.repository.OpenSession();
  std::vector<bms_parser::ChartMeta> charts;
  session->SelectAllChartMeta(charts);
  assert(!charts.empty() && charts.size() < 4);
  assert(fixture.repository.GetLibraryRevision() > revision);
  assert(result.libraryChanged);
  assert(result.scanCommitted);
  assert(std::filesystem::exists(record.meta.BmsPath));
  assert(session->LoadUnzipRecovery()->size() == 1);
  assert(archive_unzip_recovery::recover(*session).completed);
  assert(session->LoadUnzipRecovery()->empty());
  assert(session->CountAllChartMeta() == 4);
}

void unavailableAndMissingArchivesNeverChangeLibraryOrAllowDeletion() {
  Fixture fixture;
  auto record = fixture.archive();
  ArchiveUnzipOperation operation(fixture.repository);
  record.unavailable = true;
  assert(!operation.start(record));
  assert(!operation.inProgress());
  assert(!operation.takeResult());
  assert(!operation.takeLibraryChanged());
  assert(std::filesystem::exists(record.meta.BmsPath));
  record.unavailable = false;
  std::filesystem::remove(record.meta.BmsPath);
  assert(operation.start(record));
  const auto result = waitForResult(operation);
  assert(!result.success && !result.cancelled);
  assert(!result.libraryChanged && !result.scanCommitted);
  assert(!operation.takeLibraryChanged());
  assert(!operation.canDeleteArchive());
  assert(result.outputFolder.empty());
}

void cancelAndWaitPreservesCommittedChangeNotificationExactlyOnce() {
  Fixture fixture;
  const auto record = fixture.archive(4);
  ArchiveUnzipOperation operation(fixture.repository);
  const auto revision = fixture.repository.GetLibraryRevision();
  assert(!operation.takeLibraryChanged());
  assert(operation.start(record));
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
  while (fixture.repository.GetLibraryRevision() == revision &&
         std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  assert(fixture.repository.GetLibraryRevision() > revision);
  operation.cancelAndWait();
  operation.cancelAndWait();
  assert(!operation.takeResult());
  assert(!operation.takeProgress());
  assert(operation.takeLibraryChanged());
  assert(!operation.takeLibraryChanged());
  assert(!operation.canDeleteArchive());
  assert(std::filesystem::exists(record.meta.BmsPath));
}

}

int main(int argc, char **argv) {
  if (argc == 3 && std::string(argv[1]) == "--forged-encryption-delete-child") {
    forgedEncryptionDeleteChild(argv[2]);
    return 0;
  }
  if (argc == 4 && std::string(argv[1]) == "--crash-unzip") {
    crashUnzip(argv[2], argv[3]);
  }
  if (argc == 4 && std::string(argv[1]) == "--crash-recovery") {
    crashRecovery(argv[2]);
  }
  testExecutable = std::filesystem::absolute(argv[0]);
  if (argc == 2) {
    const std::string test = argv[1];
    if (test == "--oversized-fallback") oversizedFallbackEntryStreamsWithinLibraryBudget();
    else if (test == "--partial-recovery") partialExtractionIsNotIndexedByOrdinaryStartupScan();
    else if (test == "--single-cancel-recovery") singlePartialExtractionRecoveryCleansOutputAndAllowsRetry(true);
    else if (test == "--single-failure-recovery") singlePartialExtractionRecoveryCleansOutputAndAllowsRetry(false);
    else if (test == "--single-ack") singleSuccessfulIndexAcknowledgesRecovery(false);
    else if (test == "--single-ack-failure") singleSuccessfulIndexAcknowledgesRecovery(true);
    else if (test == "--single-journal-failure") singleJournalFailurePreventsOutputCreation();
    else if (test == "--single-scan-failure") failedScanIsNotSuccess();
    else if (test == "--single-lock") singleUnzipWaitsForRecoveryAndCancelsWhileWaiting();
    else if (test == "--single-disconnected") singleDisconnectedOutputRetainsRecoveryUntilRestored();
    else if (test == "--single-unreadable-folder") singleUnreadableOutputRetainsRecoveryUntilReadable(false);
    else if (test == "--single-unreadable-file") singleUnreadableOutputRetainsRecoveryUntilReadable(true);
    else if (test == "--cancel-recovery") cancelledPartialExtractionRecoveryRemovesOwnedOutput();
    else if (test == "--cancel-after-journal") cancellationAfterJournalLeavesRecoverableOwnership(false);
    else if (test == "--cancel-after-directory") cancellationAfterJournalLeavesRecoverableOwnership(true);
    else if (test == "--mixed-encryption-cold") mixedEncryptionDeleteModePreservesOriginal(false);
    else if (test == "--mixed-encryption-warm") mixedEncryptionDeleteModePreservesOriginal(true);
    else if (test == "--forged-encryption-delete") forgedEncryptionDeletePreservesOriginal();
    else if (test == "--cleanup-failure") failedPartialCleanupRetainsRecovery();
    else if (test == "--unverified-recovery") unverifiedPartialOutputRetainsRecovery("legacy");
    else if (test == "--missing-source-recovery") {
      for (const auto &kind : {"partial", "mismatched-marker", "symlink-output"}) {
        absentSourceClearsUnverifiedRecoveryAndPreservesOutput(kind);
      }
    }
    else if (test == "--delayed-replacement") delayedDeletionRejectsReplacement(false);
    else if (test == "--delayed-symlink") delayedDeletionRejectsReplacement(true);
    else if (test == "--batch-replacement") batchDeletionRejectsReplacement(false);
    else if (test == "--batch-symlink") batchDeletionRejectsReplacement(true);
    else if (test == "--delayed-preserved-replacement") deletionRejectsChangesWithPreservedMetadata(false, true);
    else if (test == "--delayed-preserved-write") deletionRejectsChangesWithPreservedMetadata(false, false);
    else if (test == "--batch-preserved-replacement") deletionRejectsChangesWithPreservedMetadata(true, true);
    else if (test == "--batch-preserved-write") deletionRejectsChangesWithPreservedMetadata(true, false);
    else if (test == "--source-identity") {
      sourceIdentityRejectsMissingPathsDirectoriesAndSymlinks();
      sourceIdentityDetectsChangesWithPreservedMetadata(false);
      sourceIdentityDetectsChangesWithPreservedMetadata(true);
    }
    else assert(false && "unknown regression");
    return 0;
  }
  for (const bool sourcePresent : {false, true}) {
    for (const bool deleteOriginal : {false, true}) {
      for (const bool storageAvailable : {true, false}) {
        missingOutputRecoveryAcknowledgesOnlyAccessibleStorage(
            sourcePresent, deleteOriginal, storageAvailable);
      }
    }
  }
  singlePartialExtractionRecoveryCleansOutputAndAllowsRetry(true);
  singlePartialExtractionRecoveryCleansOutputAndAllowsRetry(false);
  reusingOutputsReconcilesOnlyChangedCharts();
  cancelledRetryKeepsItsCompletedFolder();
  replacementArchivePreservesIncompleteOutput();
  foreignFilesPreserveIncompleteOutput();
  singleSuccessfulIndexAcknowledgesRecovery(false);
  singleSuccessfulIndexAcknowledgesRecovery(true);
  singleJournalFailurePreventsOutputCreation();
  singleUnzipWaitsForRecoveryAndCancelsWhileWaiting();
  singleDisconnectedOutputRetainsRecoveryUntilRestored();
  singleUnreadableOutputRetainsRecoveryUntilReadable(false);
  singleUnreadableOutputRetainsRecoveryUntilReadable(true);
  cancelledPartialExtractionRecoveryRemovesOwnedOutput();
  cancellationAfterJournalLeavesRecoverableOwnership(false);
  cancellationAfterJournalLeavesRecoverableOwnership(true);
  mixedEncryptionDeleteModePreservesOriginal(false);
  mixedEncryptionDeleteModePreservesOriginal(true);
  forgedEncryptionDeletePreservesOriginal();
  sourceIdentityRejectsMissingPathsDirectoriesAndSymlinks();
  sourceIdentityDetectsChangesWithPreservedMetadata(false);
  sourceIdentityDetectsChangesWithPreservedMetadata(true);
  for (const bool batch : {false, true}) {
    for (const bool replaceFile : {false, true}) {
      deletionRejectsChangesWithPreservedMetadata(batch, replaceFile);
    }
  }
  failedPartialCleanupRetainsRecovery();
  for (const auto &kind : {"partial", "mismatched-marker", "symlink-output"}) {
    absentSourceClearsUnverifiedRecoveryAndPreservesOutput(kind);
  }
  inaccessibleSourcePreservesPartialOutputAndRecovery();
  for (const auto &kind : {"legacy", "torn", "collision", "missing", "symlink-marker", "symlink-folder"}) {
    unverifiedPartialOutputRetainsRecovery(kind);
  }
  delayedDeletionRejectsReplacement(false);
  delayedDeletionRejectsReplacement(true);
  for (const auto &mediaState : {"missing", "corrupted", "unchanged"}) {
    reusedCompletedOutputNeverAuthorizesDeletion(mediaState);
  }
  delayedDeletionRejectsReplacement(false, true);
  delayedDeletionRejectsReplacement(true, true);
  batchDeletionRejectsReplacement(false);
  batchDeletionRejectsReplacement(true);
  singleZipExtractsOnMultipleWorkers();
  batchAndEntryWorkersShareOneBudget();
  unzipPlanDividesCpuAndMemoryRatherThanMultiplyingThem();
  batchProgressCountsFinishedArchivesRatherThanTheReportingWorker();
  batchUsesTwoWorkerThreadsAndIndexesOnce(".zip");
  batchUsesTwoWorkerThreadsAndIndexesOnce(".7z");
  batchUsesTwoWorkerThreadsAndIndexesOnce(".zip", 4, 4);
  parallelBatchCancellationKeepsActiveAndQueuedOriginals(".zip");
  parallelBatchCancellationKeepsActiveAndQueuedOriginals(".7z");
  parallelBatchJoinsWorkersAfterProgressCallbackFailure();
  oversizedFallbackEntryStreamsWithinLibraryBudget();
  parallelBatchCannotOverspendItsSharedByteBudget();
  parallelBatchReservesDistinctOutputFoldersForMatchingStems();
  batchBudgetStopsBeforeNextArchiveAndIndexesCompletedWork(false);
  batchBudgetStopsBeforeNextArchiveAndIndexesCompletedWork(true);
  batchReservedSpaceRejectsExtractionWithoutDeletingOriginals();
  batchBudgetFailureRemainsVisibleWhenFinalIndexAlsoFails();
  batchChargesPartialFailedWritesAgainstLaterArchives();
  disconnectedOutputDuringFinalIndexRemainsQueuedAlongsideHealthyOutputs();
  cancellingAnUnzipWaitingForRecoveryDoesNotBlockShutdown();
  inaccessibleChartSubfolderRetainsRecoveryUntilItCanBeIndexed();
  inaccessibleChartSubfolderRetainsRecoveryUntilItCanBeIndexed(true);
  tornCompleteMarkerCleansVerifiedPartialOutput();
  journalNormalizesPathAliasesForRecoveryAndAcknowledgement();
  unexpectedExitPreservesRecoveryWork();
  partialExtractionIsNotIndexedByOrdinaryStartupScan();
  unreadableOwnedMarkerDoesNotPublishPartialCharts();
  nestedMarkerFilenameDoesNotHideExtractedChartsAfterDeletion();
  for (const auto &phase : {"complete", "after-delete", "before-index", "during-index"}) {
    restartRecoversEveryCompletedCrashBoundary(phase);
  }
  recoveryRetriesFailedCleanupIndexAndAcknowledgement();
  journalFailurePreventsExtractionAndDeletion();
  invalidCompletedOutputWithMissingSourceIsAcknowledged();
  batchDeletesEachOriginalBeforeStartingNextArchiveAndIndexesOnce();
  batchKeepModeRetainsOriginalsAndIgnoresUnindexedArchives();
  batchFailurePreservesOriginalAndContinues();
  batchDeleteReextractsInsteadOfTrustingCompletedFolder(true);
  batchDeleteReextractsInsteadOfTrustingCompletedFolder(false);
  batchFailedFinalScanReportsFailureAndPreservesExtractedFiles();
  batchCancellationPreservesCurrentAndRemainderAfterPriorDeletion();
  cancellationDuringFinalIndexDoesNotInterruptTheScan();
  batchCancelledBeforeQueryDoesNotExtractOrDelete();
  batchCleanupFailureRollsBackArchiveRecordsAndStillIndexesOutputs();
  batchWorkerGuardsDuplicateStartsAndKeepsShutdownNotifications();
  emptyBatchCompletesWithoutLibraryChanges();
  successPreservesUnrelatedLibraryAndRequiresExplicitDeletion();
  singleDeleteCancellationAllowsRetryAndGuardsDuplicateStarts();
  for (bool failCleanup : {false, true}) {
    for (bool shutdown : {false, true}) {
      singleDeleteKeepsMutationNotification(failCleanup, shutdown);
    }
  }
  keepAndDestructionNeverDeleteArchive();
  failuresNeverOfferDeletion();
  cancellationBeforeExtractionAndDuringRefreshIsNotSuccess();
  failedScanIsNotSuccess();
  shutdownDiscardsPendingPublicationsAndAllowsRestart();
  cancelledScanExposesCommittedChangesWithoutSuccess();
  unavailableAndMissingArchivesNeverChangeLibraryOrAllowDeletion();
  cancelAndWaitPreservesCommittedChangeNotificationExactlyOnce();
  std::cout << "archive_unzip_operation_tests passed\n";
}
