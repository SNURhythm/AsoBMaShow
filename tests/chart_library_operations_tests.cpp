#include "library/ChartLibraryOperations.h"
#include "library/ChartLibraryPlatform.h"
#include "ArchiveFile.h"
#include "AndroidTreeAccess.h"
#include "ArchiveRAII.h"
#include "Utils.h"
#include "NativeDialogMutex.h"
#include "bms_parser.hpp"
#include "sqlite3.h"

#include <archive_entry.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <iterator>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

std::string desktopPickerResult;
std::atomic_int desktopPickerCalls = 0;
std::mutex desktopPickerBlockMutex;
std::condition_variable desktopPickerBlockCondition;
bool desktopPickerBlocked = false;
bool desktopPickerEntered = false;
bool desktopPickerReleased = false;

int failures = 0;

void expect(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    ++failures;
  }
}

class TempDirectory {
public:
  TempDirectory() {
    static std::atomic<unsigned long long> sequence{0};
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    path_ = std::filesystem::temp_directory_path() /
            ("asobmashow-library-operations-" + std::to_string(nonce) + "-" +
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

std::filesystem::path writeChart(
    const std::filesystem::path &root,
    const std::filesystem::path &filename = "operation.bms") {
  std::filesystem::create_directories(root);
  const auto chartPath = root / filename;
  std::ofstream chart(chartPath);
  chart << "#PLAYER 1\n"
           "#GENRE Test\n"
           "#TITLE Shared Operations\n"
           "#ARTIST AsoBMaShow Test\n"
           "#BPM 120\n"
           "#PLAYLEVEL 1\n"
           "#RANK 2\n"
           "#TOTAL 100\n"
           "#WAV01 sample.wav\n"
           "#00111:01\n";
  chart.close();
  std::ofstream(root / "sample.wav", std::ios::binary).close();
  return chartPath;
}

main_menu_library::FindBmsChartIdentity
readChartIdentity(const std::filesystem::path &chartPath) {
  bms_parser::Parser parser;
  bms_parser::Chart *parsed = nullptr;
  std::atomic_bool cancelled = false;
  parser.Parse(chartPath, &parsed, false, true, cancelled);
  std::unique_ptr<bms_parser::Chart> chart(parsed);
  return chart ? main_menu_library::findBmsChartIdentity(chart->Meta)
               : main_menu_library::FindBmsChartIdentity{};
}

std::filesystem::path writeArchiveCharts(const std::filesystem::path &root,
                                         int count) {
  const auto source = writeChart(root / "source");
  std::ifstream input(source);
  const std::string contents((std::istreambuf_iterator<char>(input)),
                             std::istreambuf_iterator<char>());
  const auto path = root / "library" / "rebuild.zip";
  std::filesystem::create_directories(path.parent_path());
  auto writer = makeArchiveWriteHandle();
  expect(archive_write_set_format_zip(writer.get()) == ARCHIVE_OK,
         "rebuild archive uses ZIP format");
  expect(archive_write_open_filename(writer.get(), path.string().c_str()) ==
             ARCHIVE_OK,
         "rebuild archive fixture opens");
  for (int index = 0; index < count; ++index) {
    const auto name = "chart-" + std::to_string(index) + ".bms";
    const auto chart = contents + "#TITLE Rebuild " + std::to_string(index) +
                       "\n";
    std::unique_ptr<archive_entry, decltype(&archive_entry_free)> entry(
        archive_entry_new(), archive_entry_free);
    archive_entry_set_pathname(entry.get(), name.c_str());
    archive_entry_set_filetype(entry.get(), AE_IFREG);
    archive_entry_set_perm(entry.get(), 0644);
    archive_entry_set_size(entry.get(), static_cast<la_int64_t>(chart.size()));
    expect(archive_write_header(writer.get(), entry.get()) == ARCHIVE_OK,
           "rebuild archive writes chart header");
    expect(archive_write_data(writer.get(), chart.data(), chart.size()) ==
               static_cast<la_ssize_t>(chart.size()),
           "rebuild archive writes chart contents");
    expect(archive_write_finish_entry(writer.get()) == ARCHIVE_OK,
           "rebuild archive finishes chart entry");
  }
  expect(archive_write_close(writer.get()) == ARCHIVE_OK,
         "rebuild archive fixture closes");
  return path;
}

chart_library_tasks::ChartLibraryOperationsDependencies
dependencies(ChartRepository &repository, const std::filesystem::path &root,
             bool &reloadRequested,
             std::function<bool()> pauseProbe = {}) {
  return {
      .repository = repository,
      .tablesDirectory = root / "tables",
      .onlineDifficultyTablesRevision = [] { return 2; },
      .setOnlineDifficultyTablesRevision = [](int) {},
      .saveSettings = [] { return true; },
      .requestReload = [&](bool includeFolders) {
        reloadRequested = includeFolders;
      },
      .pauseRequested = std::move(pauseProbe),
  };
}

void testRefreshStopsAtTheExistingPauseCheckpoint() {
  TempDirectory temporary;
  const auto libraryRoot = temporary.path() / "library";
  writeChart(libraryRoot);
  ChartRepository repository(temporary.path() / "chart.db");
  expect(repository.EnsureReady(), "temporary chart repository is ready");
  bool reloadRequested = false;
  chart_library_tasks::ChartLibraryOperations operations(
      dependencies(repository, temporary.path(), reloadRequested));
  std::stop_source stop;
  int pauseCalls = 0;

  const auto result = operations.run(
      {.kind = chart_library_tasks::TaskKind::RefreshLibrary,
       .title = "Refresh Library",
       .folderToAdd = libraryRoot},
      stop.get_token(), [](const ChartScanProgress &, const i18n::Text &) {},
      [&] {
        ++pauseCalls;
        return false;
      });

  expect(result.disposition ==
             chart_library_tasks::TaskRunDisposition::Paused,
         "false pause checkpoint returns a paused task");
  expect(pauseCalls == 1, "refresh consults the first pause checkpoint once");
  auto session = repository.OpenSession();
  expect(session.has_value() && session->CountAllChartMeta() == 0,
         "paused refresh does not mutate the chart library");
  expect(!reloadRequested, "paused refresh does not publish a reload");
}

void testStartupRefreshRecoversDeletedArchiveBeforeClearingTheJournal() {
  TempDirectory temporary;
  const auto archive = writeArchiveCharts(temporary.path(), 2);
  const auto databasePath = temporary.path() / "chart.db";
  {
    ChartRepository repository(databasePath);
    auto session = repository.OpenSession();
    expect(session && session->EnsureSchema(), "recovery repository opens");
    auto batch = session->BeginScanBatch();
    expect(batch && batch->UpsertSolidArchive({.path = archive}) && batch->Commit(),
           "original archive is indexed");
    const auto revision = repository.GetLibraryRevision();
    const auto extracted = archive_file::unzipArchiveFully(
        archive, archive.parent_path(), nullptr, nullptr, nullptr, nullptr, false,
        [&](const std::filesystem::path &folder, const std::string &key) {
          return session->SaveUnzipRecovery({.archivePath = archive,
              .outputFolder = folder, .archiveKey = key, .deleteOriginal = true});
        });
    expect(extracted.has_value(), "completed extraction has durable recovery work");
    expect(repository.GetLibraryRevision() == revision,
           "journaling does not refresh the chart list");
    expect(std::filesystem::remove(archive), "original was deleted before interruption");
  }
  ChartRepository restarted(databasePath);
  bool reloadRequested = false;
  bool accessRestored = false;
  auto deps = dependencies(restarted, temporary.path(), reloadRequested);
  deps.refreshFolderAccess = [&](const std::vector<ChartEntry> &) { accessRestored = true; };
  deps.importDifficultyTablesFromDirectory =
      [&](ChartRepository::Session &session, const std::filesystem::path &,
          const DifficultyTableImportCheckpoint &) {
        expect(accessRestored, "folder access is restored before recovery");
        expect(session.CountSolidArchives() == 0 && session.CountAllChartMeta() == 2,
               "startup recovery precedes unrelated table imports");
        return 0;
      };
  chart_library_tasks::ChartLibraryOperations operations(std::move(deps));
  const auto result = operations.run(
      {.kind = chart_library_tasks::TaskKind::RefreshLibrary}, {},
      [](const ChartScanProgress &, const i18n::Text &) {}, [] { return true; });
  expect(result.disposition == chart_library_tasks::TaskRunDisposition::Complete,
         "startup recovery completes without a registered scan root");
  auto session = restarted.OpenSession();
  expect(session->CountSolidArchives() == 0, "startup removes stale archive records");
  expect(session->CountAllChartMeta() == 2, "startup indexes completed extracted charts");
  const auto pending = session->LoadUnzipRecovery();
  expect(pending && pending->empty(), "startup acknowledges completed recovery work");
  expect(reloadRequested, "startup recovery publishes the repaired chart list");
}

void testUnavailableRecoveryDoesNotBlockHealthyLibraryRoots() {
  TempDirectory temporary;
  const auto healthy = temporary.path() / "healthy";
  writeChart(healthy);
  ChartRepository repository(temporary.path() / "chart.db");
  auto session = repository.OpenSession();
  expect(session && session->EnsureSchema(), "recovery repository opens");
  expect(session->InsertEntry(healthy), "healthy folder is registered");
  expect(session->SaveUnzipRecovery({
             .archivePath = temporary.path() / "offline/archive.zip",
             .outputFolder = temporary.path() / "offline/archive",
             .archiveKey = "offline-key", .deleteOriginal = true}),
         "unavailable recovery work is durable");
  bool reloadRequested = false;
  chart_library_tasks::ChartLibraryOperations operations(
      dependencies(repository, temporary.path(), reloadRequested));
  const auto result = operations.run(
      {.kind = chart_library_tasks::TaskKind::RefreshLibrary}, {},
      [](const ChartScanProgress &, const i18n::Text &) {}, [] { return true; });
  expect(session->CountAllChartMeta() == 1, "unavailable recovery does not block healthy indexing");
  expect(session->LoadUnzipRecovery()->size() == 1, "offline work remains pending");
  expect(reloadRequested, "healthy chart changes are published");
  expect(result.disposition == chart_library_tasks::TaskRunDisposition::Failed,
         "unfinished recovery is reported after healthy roots finish");
}

void testRefreshAcknowledgesMissingSourceAndIndexesPreservedOutput() {
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  const auto output = root / "extracted";
  const auto chart = writeChart(output);
  ChartRepository repository(temporary.path() / "chart.db");
  auto session = repository.OpenSession();
  expect(session && session->EnsureSchema(), "recovery repository opens");
  expect(session->InsertEntry(root), "library folder is registered");
  const ArchiveUnzipRecoveryRecord record{
      .archivePath = root / "removed.7z", .outputFolder = output,
      .archiveKey = "old-key", .deleteOriginal = true};
  expect(session->SaveUnzipRecovery(record), "missing source has a recovery record");
  std::ofstream(output / ".asobmashow_unzip_incomplete")
      << record.archiveKey << '\n' << fspath_to_utf8(record.archivePath) << '\n';
  std::ofstream(output / ".asobmashow_unzip_complete") << "mismatched-key\n";

  bool reloadRequested = false;
  chart_library_tasks::ChartLibraryOperations operations(
      dependencies(repository, temporary.path(), reloadRequested));
  const auto result = operations.run(
      {.kind = chart_library_tasks::TaskKind::RefreshLibrary}, {},
      [](const ChartScanProgress &, const i18n::Text &) {}, [] { return true; });
  expect(result.disposition == chart_library_tasks::TaskRunDisposition::Complete,
         "missing source no longer leaves refresh pending");
  expect(session->LoadUnzipRecovery()->empty(), "missing source journal is cleared");
  expect(std::filesystem::exists(chart), "extracted chart is preserved");
  expect(session->CountAllChartMeta() == 1, "ordinary scan indexes the preserved chart");
  expect(reloadRequested, "preserved chart is published to the library");
}

void testRefreshScansThroughTheRealRepository() {
  TempDirectory temporary;
  const auto libraryRoot = temporary.path() / "library";
  writeChart(libraryRoot);
  ChartRepository repository(temporary.path() / "chart.db");
  expect(repository.EnsureReady(), "scan repository is ready");
  bool reloadRequested = false;
  chart_library_tasks::ChartLibraryOperations operations(
      dependencies(repository, temporary.path(), reloadRequested));
  std::vector<ChartScanProgress> progress;
  std::vector<i18n::Text> details;
  const auto before = repository.GetLibraryRevision();

  const auto result = operations.run(
      {.kind = chart_library_tasks::TaskKind::RefreshLibrary,
       .title = "Refresh Library",
       .folderToAdd = libraryRoot},
      std::stop_token{},
      [&](const ChartScanProgress &value, const i18n::Text &detail) {
        progress.push_back(value);
        details.push_back(detail);
      },
      [] { return true; });

  expect(result.disposition ==
             chart_library_tasks::TaskRunDisposition::Complete,
         "refresh completes through the shared operation");
  for (auto language : {i18n::Language::English, i18n::Language::Korean,
                        i18n::Language::Japanese}) {
    i18n::setLanguage(language);
    expect(result.detail.resolve() == i18n::tr("library.tasks.complete.label"),
           "operation completion retains its message");
    expect(!details.empty() && details.front().resolve() == i18n::tr("library.tasks.adding_folder"),
           "actual folder registration progress retains its message");
    for (const auto &detail : details) {
      expect(detail.isLocalized(), "standard scan progress is application-owned text");
    }
  }
  i18n::setLanguage(i18n::Language::English);
  auto session = repository.OpenSession();
  expect(session.has_value() && session->CountAllChartMeta() == 1,
         "refresh indexes the real BMS fixture");
  std::vector<ChartMetaRecord> records;
  if (session.has_value()) session->QueryChartMeta({}, records);
  expect(records.size() == 1 && records.front().addDateSeconds > 0,
         "first scan persists Beatoraja SongData adddate seconds");
  expect(repository.GetLibraryRevision() > before,
         "refresh advances the repository library revision");
  expect(!progress.empty(), "refresh publishes scanner progress");
  expect(reloadRequested, "completed refresh requests selector reload");
}

void testRebuildKeepsPreviousCatalogueUntilItCompletes() {
  using namespace chart_library_tasks;
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  const auto second = temporary.path() / "other";
  const auto path = writeChart(root);
  writeChart(second);
  ChartRepository repository(temporary.path() / "chart.db");
  auto session = repository.OpenSession();
  expect(session && session->InsertEntry(root) && session->InsertEntry(second),
         "register both library roots before rebuilding");
  ChartLibraryScanner scanner;
  expect(scanner.Scan(*session, {root, second}) == 2, "both old charts are visible");
  const auto before = session->SelectChartMetaByPaths(std::array{path}).records.at(0);
  const auto originalTime = std::filesystem::last_write_time(path);
  std::ifstream file(path);
  std::string bytes((std::istreambuf_iterator<char>(file)), {});
  bytes.replace(bytes.find("Shared"), 6, "Change");
  std::ofstream(path, std::ios::binary) << bytes;
  std::filesystem::last_write_time(path, originalTime);
  std::filesystem::rename(second, temporary.path() / "offline");
  bool reloaded = false;
  ChartLibraryOperations operations(dependencies(repository, temporary.path(), reloaded));
  const TaskRequest request{.kind = TaskKind::RefreshLibrary, .rebuildLibraryMetadata = true};
  try {
    (void)operations.run(request, {}, [](const auto &, const auto &) {}, [] { return true; });
    expect(false, "rebuilding with a missing root reports failure");
  } catch (const TaskError &) {}
  expect(session->CountAllChartMeta() == 2 && session->SelectAllEntries().size() == 2,
         "missing root does not discard either chart or registration");
  std::filesystem::rename(temporary.path() / "offline", second);
  writeArchiveCharts(temporary.path(), 105);
  std::stop_source cancel;
  const auto paused = operations.run(request, cancel.get_token(),
      [&](const ChartScanProgress &progress, const auto &) {
        if (progress.stage == ChartScanProgressStage::ParsingCharts && progress.current >= 103)
          cancel.request_stop();
      }, [] { return true; });
  expect(paused.disposition == TaskRunDisposition::Paused && !paused.rebuildLibraryMetadataCleared,
         "cancelled replacement retains rebuild intent");
  expect(session->CountAllChartMeta() == 2 &&
             session->SelectChartMetaByPaths(std::array{path}).records.at(0).meta.SHA256 == before.meta.SHA256,
         "archive checkpoint cannot publish a partial replacement");
  const auto done = operations.run(request, {}, [](const auto &, const auto &) {}, [] { return true; });
  expect(done.disposition == TaskRunDisposition::Complete && session->CountAllChartMeta() == 107 &&
             session->SelectChartMetaByPaths(std::array{path}).records.at(0).meta.Title == "Change Operations",
         "successful rebuild verifies unchanged-size and unchanged-time files");
}

void testRebuildTaskRetriesPreserveInitializationAndArchiveProgress(
    bool addFolder = false, bool rebuild = true,
    bool pauseBeforeRegistration = false) {
  using namespace chart_library_tasks;
  TempDirectory temporary;
  const auto archive = writeArchiveCharts(temporary.path(), 105);
  archive_file::setArchiveIndexCacheDirectory(temporary.path() / "index-cache");
  ChartRepository repository(temporary.path() / "chart.db");
  expect(repository.EnsureReady(), "rebuild repository is ready");
  if (!addFolder) {
    auto session = repository.OpenSession();
    expect(session.has_value() && session->InsertEntry(archive.parent_path()),
           "rebuild fixture registers its existing library root once");
  } else {
    const auto existingRoot = temporary.path() / "unrelated-library";
    writeChart(existingRoot);
    auto session = repository.OpenSession();
    expect(session->InsertEntry(existingRoot), "unrelated root is registered");
    auto batch = session->BeginScanBatch();
    expect(batch && batch->CheckpointAndContinue(
                        {.found = true, .phase = "archive", .subIndex = 7}),
           "Add Folder starts with an existing checkpoint to invalidate");
  }
  bool reloadRequested = false;
  std::atomic_bool gameplayPaused{false};
  std::atomic_int attempt{0};
  std::atomic_int parsingCurrent{-1};
  std::atomic_int clearCount{0};
  std::atomic_int registrationCount{0};
  std::atomic_int resumedParsingCurrent{-1};
  std::atomic_bool initialCheckpointInvalidated{false};
  std::atomic_int rowsBeforeResumedScan{-1};
  std::atomic_bool checkpointBeforeResumedScan{false};
  std::mutex mutex;
  std::condition_variable changed;
  std::vector<TaskRunResult> results;
  std::vector<bool> rebuildRequests;
  ChartLibraryTaskService *servicePointer = nullptr;
  const auto pause = [&] {
    gameplayPaused.store(true);
    servicePointer->setGameplayPaused(true);
  };
  auto options = dependencies(repository, temporary.path(), reloadRequested,
                              [&] { return gameplayPaused.load(); });
  options.importDifficultyTablesFromDirectory =
      [&](ChartRepository::Session &session, const std::filesystem::path &,
          const DifficultyTableImportCheckpoint &checkpoint) {
        if (addFolder && attempt.load() == (pauseBeforeRegistration ? 2 : 1)) {
          initialCheckpointInvalidated =
              !session.LoadScanSnapshot().checkpoint.has_value();
        }
        if (attempt.load() == 1 && !pauseBeforeRegistration) pause();
        checkpoint();
        return 0;
      };
  options.pendingScanFlushRequest = [&]() -> std::uint64_t {
    return attempt.load() == 2 && parsingCurrent.load() >= 49 ? 1 : 0;
  };
  options.completeScanFlush = [&](std::uint64_t request) {
    expect(request == 1, "mid-archive pause follows a durable flush");
    pause();
  };
  ChartLibraryOperations operations(std::move(options));
  ChartLibraryTaskService service(
      [&](const TaskRequest &request, const std::stop_token &stop,
          TaskProgressCallback publish, TaskPauseCallback waitForResume) {
        const int currentAttempt = attempt.fetch_add(1) + 1;
        const auto result = operations.run(
            request, stop,
            [&](const ChartScanProgress &progress, const i18n::Text &detail) {
              if (detail.resolve() == "Clearing library caches") ++clearCount;
              if (detail.resolve() == "Adding folder") ++registrationCount;
              if (progress.stage == ChartScanProgressStage::ParsingCharts) {
                parsingCurrent.store(progress.current);
                if (currentAttempt == 4 && resumedParsingCurrent == -1) {
                  resumedParsingCurrent = progress.current;
                }
              }
              if (currentAttempt == 3 &&
                  progress.stage == ChartScanProgressStage::PreparingUpdates) {
                auto session = repository.OpenSession();
                if (session.has_value()) {
                  rowsBeforeResumedScan = session->CountAllChartMeta();
                  checkpointBeforeResumedScan =
                      session->LoadScanSnapshot().checkpoint.has_value();
                }
                pause();
              }
              publish(progress, detail);
            },
            [&] {
              if (currentAttempt == 1 && pauseBeforeRegistration) {
                pause();
                return false;
              }
              return waitForResume();
            });
        {
          std::lock_guard lock(mutex);
          results.push_back(result);
          rebuildRequests.push_back(request.rebuildLibraryMetadata);
        }
        changed.notify_all();
        return result;
      });
  servicePointer = &service;
  service.enqueue({.kind = TaskKind::RefreshLibrary,
                   .title = addFolder ? "Add Folder" : "Rebuild Library",
                   .folderToAdd = addFolder ? archive.parent_path()
                                           : std::filesystem::path{},
                   .iosBookmark = addFolder ? "added-bookmark" : "",
                   .rebuildLibraryMetadata = rebuild});
  const auto waitForAttempt = [&](std::size_t count) {
    std::unique_lock lock(mutex);
    return changed.wait_for(lock, std::chrono::seconds(5),
                             [&] { return results.size() >= count; });
  };
  const auto resume = [&] {
    gameplayPaused.store(false);
    service.setGameplayPaused(false);
  };
  expect(waitForAttempt(1), "rebuild pauses before destructive initialization");
  expect(clearCount == 0, "pre-initialization pause does not clear metadata");
  if (addFolder) {
    auto session = repository.OpenSession();
    const auto entries = session->SelectAllEntries();
    expect(entries.size() == (pauseBeforeRegistration ? 1 : 2),
           "pre-registration pause leaves registration pending");
  }
  resume();
  expect(waitForAttempt(2), "rebuild pauses after a committed archive prefix");
  {
    auto session = repository.OpenSession();
    expect(session.has_value(), "paused rebuild can be read");
    if (session.has_value()) {
      const auto snapshot = session->LoadScanSnapshot();
      expect(snapshot.charts.size() == 50,
             "paused rebuild has fifty durable archive charts");
      expect(snapshot.checkpoint && snapshot.checkpoint->subIndex == 50,
             "paused rebuild has its durable archive checkpoint");
    }
  }
  resume();
  expect(waitForAttempt(3), "rebuild can pause again before resumed parsing");
  expect(rowsBeforeResumedScan == 50 && checkpointBeforeResumedScan,
         "retry retains committed metadata and checkpoint before scanning");
  expect(clearCount == (rebuild ? 1 : 0),
         "rebuild clears metadata once across paused retries");
  resume();
  expect(waitForAttempt(4), "resumed rebuild finishes the remaining archive");
  service.shutdown();
  expect(rebuildRequests == std::vector<bool>({rebuild, rebuild, false, false}),
         "retry keeps rebuild pending until initialization actually succeeds");
  expect(results.size() == 4 &&
             results[0].disposition == TaskRunDisposition::Paused &&
             results[1].disposition == TaskRunDisposition::Paused &&
             results[2].disposition == TaskRunDisposition::Paused &&
             results[3].disposition == TaskRunDisposition::Complete,
         "one task resumes after each gameplay pause and completes once");
  expect(clearCount == (rebuild ? 1 : 0),
         "completed rebuild never repeats cache clearing");
  expect(registrationCount == (addFolder ? 1 : 0),
         "Add Folder registers only once across paused retries");
  expect(!addFolder || initialCheckpointInvalidated,
         "first Add Folder registration still invalidates the old checkpoint");
  expect(resumedParsingCurrent == 50,
         "resumed archive parsing starts at the durable fifty-chart prefix");
  auto session = repository.OpenSession();
  expect(session.has_value() && session->CountAllChartMeta() == 105,
         "resumed rebuild keeps every archive chart");
  if (addFolder && session.has_value()) {
    const auto entries = session->SelectAllEntries();
    expect(entries.size() == 2 &&
               std::ranges::any_of(entries, [](const ChartEntry &entry) {
                 return entry.iosBookmark == "added-bookmark";
               }),
           "resumed Add Folder retains its registered bookmark");
    expect(session->LoadScanSnapshot().charts.size() == 105,
           "Add Folder retries stay scoped to the added root, not unrelated roots");
  }
  archive_file::setArchiveIndexCacheDirectory({});
}

void testFailedFolderRegistrationCanBeRetriedThroughTheService() {
  using namespace chart_library_tasks;
  TempDirectory temporary;
  const auto root = temporary.path() / "library";
  writeChart(root);
  const auto databasePath = temporary.path() / "chart.db";
  ChartRepository repository(databasePath);
  expect(repository.EnsureReady(), "registration failure repository is ready");
  sqlite3 *database = nullptr;
  expect(sqlite3_open(databasePath.string().c_str(), &database) == SQLITE_OK,
         "registration failure fixture opens database");
  expect(sqlite3_exec(database,
                     "CREATE TRIGGER fail_registration BEFORE INSERT ON entries "
                     "BEGIN SELECT RAISE(FAIL, 'registration rejected'); END",
                     nullptr, nullptr, nullptr) == SQLITE_OK,
         "fixture rejects the first real InsertEntry");
  bool reloadRequested = false;
  ChartLibraryOperations operations(
      dependencies(repository, temporary.path(), reloadRequested));
  ChartLibraryTaskService service(
      [&](const TaskRequest &request, const std::stop_token &stop,
          TaskProgressCallback publish, TaskPauseCallback waitForResume) {
        return operations.run(request, stop, publish, waitForResume);
      });
  const TaskRequest request{.title = "Add Folder", .folderToAdd = root,
                            .iosBookmark = "retry-bookmark",
                            .rebuildLibraryMetadata = true};
  const auto id = service.enqueue(request);
  const auto waitForStatus = [&](TaskStatus status) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
      const auto snapshot = service.snapshot();
      if (std::ranges::any_of(snapshot.tasks, [&](const TaskInfo &task) {
            return task.id == id && task.status == status;
          })) return true;
      std::this_thread::yield();
    }
    return false;
  };
  expect(waitForStatus(TaskStatus::Failed),
         "a failed InsertEntry is reported as failure, not completed registration");
  {
    auto session = repository.OpenSession();
    expect(session->SelectAllEntries().empty() &&
               session->CountAllChartMeta() == 0,
           "failed registration does not scan or register the folder");
  }
  expect(sqlite3_exec(database, "DROP TRIGGER fail_registration", nullptr,
                     nullptr, nullptr) == SQLITE_OK,
         "fixture removes the registration failure");
  expect(service.enqueueReserved(id, request), "failed Add Folder can retry");
  expect(waitForStatus(TaskStatus::Complete), "registration retry completes");
  service.shutdown();
  auto session = repository.OpenSession();
  const auto entries = session->SelectAllEntries();
  expect(entries.size() == 1 && entries.front().iosBookmark == "retry-bookmark" &&
             session->CountAllChartMeta() == 1,
         "retry performs the previously failed registration and scans its chart");
  expect(sqlite3_close(database) == SQLITE_OK, "failure fixture closes database");
}

void testConcurrentScannerCheckpointsReturnPausedForEveryScanOperation() {
  using namespace chart_library_tasks;
  if (parallel_worker_count(8) <= 2) return;
  for (const auto kind : {TaskKind::RefreshLibrary, TaskKind::RefreshPath,
                          TaskKind::IndexDownloadedPath}) {
    TempDirectory temporary;
    const auto root = temporary.path() / "library";
    for (int index = 0; index < 8; ++index) {
      writeChart(root, "chart-" + std::to_string(index) + ".bms");
    }
    ChartRepository repository(temporary.path() / "chart.db");
    expect(repository.EnsureReady(), "concurrent pause repository is ready");
    const auto caller = std::this_thread::get_id();
    std::mutex mutex;
    std::condition_variable changed;
    std::set<std::thread::id> workers;
    bool timedOut = false;
    bool reloadRequested = false;
    auto options = dependencies(
        repository, temporary.path(), reloadRequested, [&] {
          const auto thread = std::this_thread::get_id();
          if (thread == caller) return false;
          std::unique_lock lock(mutex);
          workers.insert(thread);
          changed.notify_all();
          if (!changed.wait_for(lock, std::chrono::seconds(2),
                                 [&] { return workers.size() >= 2; })) {
            timedOut = true;
          }
          return true;
        });
    ChartLibraryOperations operations(std::move(options));
    TaskRequest request;
    request.kind = kind;
    request.folderToAdd = root;
    request.refreshPath = root;
    request.downloadedPath = root;
    const auto result = operations.run(
        request, {}, [](const ChartScanProgress &, const i18n::Text &) {},
        [] { return true; });
    expect(!timedOut && workers.size() >= 2,
           "scanner workers meet concurrently inside the operation checkpoint");
    expect(result.disposition == TaskRunDisposition::Paused,
           "concurrent checkpoint interruption remains a pause, not a failure");
    auto session = repository.OpenSession();
    expect(session.has_value() && session->CountAllChartMeta() == 0,
           "concurrently interrupted discovery commits no partial charts");
  }
}

void testBatchRefreshIndexesEveryRequestedRoot() {
  using namespace chart_library_tasks;
  TempDirectory temporary;
  const auto first = temporary.path() / "first";
  const auto second = temporary.path() / "second";
  writeChart(first); writeChart(second);
  std::ofstream(first / "sample.wav") << "initial resource";
  ChartRepository repository(temporary.path() / "chart.db");
  expect(repository.EnsureReady(), "batch refresh repository is ready");
  bool reloadRequested = false;
  ChartLibraryOperations operations(dependencies(repository, temporary.path(), reloadRequested));
  TaskRequest request;
  request.kind = TaskKind::RefreshPath;
  request.refreshPaths = {first, second};
  const auto result = operations.run(request, {}, [](const auto &, const auto &) {}, [] { return true; });
  auto session = repository.OpenSession();
  expect(result.disposition == TaskRunDisposition::Complete && session->CountAllChartMeta() == 2 && reloadRequested,
      "one batch refresh indexes both disjoint roots and publishes completion");
  // No charts means the scanner has no row mutation to publish. Editing an
  // existing resource also preserves directory membership and its timestamp.
  const auto resources = temporary.path() / "resources";
  std::filesystem::create_directories(resources);
  std::ofstream(resources / "sample.wav") << "initial";
  request.refreshPaths = {resources};
  operations.run(request, {}, [](const auto &, const auto &) {}, [] { return true; });
  const auto before = repository.GetLibraryRevision();
  std::ofstream(resources / "sample.wav") << "resource-only change";
  operations.run(request, {}, [](const auto &, const auto &) {}, [] { return true; });
  const auto changes = repository.GetLibraryChangesSince(before);
  expect(changes.revision > before && !changes.unknown &&
      changes.roots == std::vector<std::filesystem::path>{resources},
      "resource-only refresh publishes only its storage scope without changing chart rows");
  request.storageMeasurementsCurrent = true;
  operations.run(request, {}, [](const auto &, const auto &) {}, [] { return true; });
  expect(repository.GetLibraryRevision() == changes.revision,
      "maintenance refresh does not invalidate resource deltas already applied by the storage job");
  std::filesystem::rename(first / "sample.wav", first / "sample.flac");
  std::filesystem::last_write_time(first, std::filesystem::last_write_time(first) + std::chrono::seconds(2));
  // This edit happens after the optimizer's final evidence check. Its report
  // covers the first folder's conversion, not this external resource change.
  std::ofstream(second / "external.wav") << "external resource";
  std::filesystem::last_write_time(second, std::filesystem::last_write_time(second) + std::chrono::seconds(2));
  request.refreshPaths = {first, second};
  operations.run(request, {}, [](const auto &, const auto &) {}, [] { return true; });
  const auto maintenance = repository.GetLibraryChangesSince(changes.revision);
  expect(maintenance.revision > changes.revision && !maintenance.unknown &&
      maintenance.roots == std::vector<std::filesystem::path>{first, second},
      "maintenance scans preserve discovered invalidations, including edits absent from the optimizer report");
  expect(repository.GetLibraryChangesSince(before).roots == std::vector<std::filesystem::path>{first, resources, second},
      "maintenance revision preserves earlier ordinary source invalidations");
  request.storageMeasurementsCurrent = false;
  request.refreshPaths = {first};
  std::filesystem::rename(first / "sample.flac", first / "sample.ogg");
  std::filesystem::last_write_time(first, std::filesystem::last_write_time(first) + std::chrono::seconds(2));
  operations.run(request, {}, [](const auto &, const auto &) {}, [] { return true; });
  expect(repository.GetLibraryChangesSince(maintenance.revision).roots == std::vector<std::filesystem::path>{first},
      "ordinary scanner refresh still invalidates changed resource measurements");
}

void testAddingFolderRefreshesAccessForEveryEffectiveEntry() {
  TempDirectory temporary;
  const auto existingRoot = temporary.path() / "existing";
  const auto addedRoot = temporary.path() / "added";
  std::filesystem::create_directories(existingRoot);
  writeChart(addedRoot);
  ChartRepository repository(temporary.path() / "chart.db");
  expect(repository.EnsureReady(), "folder access repository is ready");
  auto session = repository.OpenSession();
  expect(session.has_value() && session->InsertEntry(existingRoot, "old-bookmark"),
         "existing external folder is registered");
  bool reloadRequested = false;
  std::vector<ChartEntry> refreshedEntries;
  auto deps = dependencies(repository, temporary.path(), reloadRequested);
  deps.refreshFolderAccess = [&](const std::vector<ChartEntry> &entries) {
    refreshedEntries = entries;
  };
  chart_library_tasks::ChartLibraryOperations operations(std::move(deps));

  const auto result = operations.run(
      {.kind = chart_library_tasks::TaskKind::RefreshLibrary,
       .title = "Add Folder",
       .folderToAdd = addedRoot,
       .iosBookmark = "new-bookmark"},
      std::stop_token{}, [](const ChartScanProgress &, const i18n::Text &) {},
      [] { return true; });

  expect(result.disposition ==
             chart_library_tasks::TaskRunDisposition::Complete,
         "adding another folder completes");
  expect(refreshedEntries.size() == 2,
         "security access refresh receives every effective folder");
  expect(std::ranges::any_of(refreshedEntries, [&](const ChartEntry &entry) {
           return std::filesystem::path(entry.path).lexically_normal() ==
                      existingRoot.lexically_normal() &&
                  entry.iosBookmark == "old-bookmark";
         }),
         "security access refresh retains the existing folder bookmark");
  expect(std::ranges::any_of(refreshedEntries, [&](const ChartEntry &entry) {
           return std::filesystem::path(entry.path).lexically_normal() ==
                      addedRoot.lexically_normal() &&
                  entry.iosBookmark == "new-bookmark";
         }),
         "security access refresh includes the newly added folder bookmark");
}

void testPathRefreshReconcilesOnlyTheRequestedSubtree() {
  TempDirectory temporary;
  const auto libraryRoot = temporary.path() / "library";
  const auto targetRoot = libraryRoot / "target";
  const auto untouchedRoot = libraryRoot / "untouched";
  const auto staleTargetChart = writeChart(targetRoot);
  const auto untouchedChart = writeChart(untouchedRoot);
  ChartRepository repository(temporary.path() / "chart.db");
  expect(repository.EnsureReady(), "targeted refresh repository is ready");
  bool reloadRequested = false;
  chart_library_tasks::ChartLibraryOperations operations(
      dependencies(repository, temporary.path(), reloadRequested));

  const auto initial = operations.run(
      {.kind = chart_library_tasks::TaskKind::RefreshLibrary,
       .title = "Refresh Library",
       .folderToAdd = libraryRoot},
      std::stop_token{},
      [](const ChartScanProgress &, const i18n::Text &) {}, [] { return true; });
  expect(initial.disposition ==
             chart_library_tasks::TaskRunDisposition::Complete,
         "initial full refresh completes");

  std::filesystem::remove(staleTargetChart);
  std::filesystem::remove(untouchedChart);
  const auto replacementChart = writeChart(targetRoot, "replacement.bms");
  reloadRequested = false;
  const auto targeted = operations.run(
      {.kind = chart_library_tasks::TaskKind::RefreshPath,
       .title = "Update Folder",
       .refreshPath = targetRoot},
      std::stop_token{},
      [](const ChartScanProgress &, const i18n::Text &) {}, [] { return true; });

  expect(targeted.disposition ==
             chart_library_tasks::TaskRunDisposition::Complete,
         "targeted path refresh completes");
  auto session = repository.OpenSession();
  std::vector<bms_parser::ChartMeta> charts;
  if (session.has_value()) {
    session->SelectAllChartMeta(charts);
  }
  const auto hasPath = [&](const std::filesystem::path &path) {
    return std::ranges::any_of(charts, [&](const auto &chart) {
      return chart.BmsPath.lexically_normal() == path.lexically_normal();
    });
  };
  expect(charts.size() == 2,
         "targeted refresh keeps records outside the requested subtree");
  expect(!hasPath(staleTargetChart),
         "targeted refresh removes a stale chart inside its subtree");
  expect(hasPath(replacementChart),
         "targeted refresh indexes a replacement chart inside its subtree");
  expect(hasPath(untouchedChart),
         "targeted refresh does not reconcile an unvisited sibling subtree");
  const auto entries =
      session.has_value() ? session->SelectAllEntries()
                          : std::vector<ChartEntry>{};
  expect(entries.size() == 1 &&
             std::filesystem::path(entries.front().path).lexically_normal() ==
                 libraryRoot.lexically_normal(),
         "targeted refresh does not register its subtree as a library root");
  expect(reloadRequested, "targeted refresh requests selector reload");
}

void testPathRefreshReparsesSamePathAndFolderPreview() {
  TempDirectory temporary;
  const auto target = temporary.path() / "target";
  const auto sibling = temporary.path() / "sibling";
  const auto chartPath = writeChart(target);
  const auto fallbackPath = writeChart(target, "fallback.bms");
  const auto siblingPath = writeChart(sibling);
  std::ofstream(target / "preview-old.ogg").close();
  ChartRepository repository(temporary.path() / "chart.db");
  expect(repository.EnsureReady(), "same-path repository is ready");
  bool reloadRequested = false;
  chart_library_tasks::ChartLibraryOperations operations(
      dependencies(repository, temporary.path(), reloadRequested));
  for (const auto &root : {target, sibling}) {
    operations.run({.kind = chart_library_tasks::TaskKind::RefreshLibrary,
                    .folderToAdd = root}, {},
                   [](const ChartScanProgress &, const i18n::Text &) {},
                   [] { return true; });
  }
  const auto oldIdentity = readChartIdentity(chartPath);
  std::ofstream(chartPath, std::ios::app)
      << "#TITLE Refreshed Same Path\n#PREVIEW authored-new.ogg\n#00211:0101\n";
  std::ofstream(siblingPath, std::ios::app) << "#TITLE Do Not Refresh\n";
  std::filesystem::remove(target / "preview-old.ogg");
  std::ofstream(target / "preview-new.ogg").close();
  const auto newIdentity = readChartIdentity(chartPath);
  expect(newIdentity.sha256 != oldIdentity.sha256, "fixture content identity changes");
  const auto result = operations.run(
      {.kind = chart_library_tasks::TaskKind::RefreshPath, .refreshPath = target}, {},
      [](const ChartScanProgress &, const i18n::Text &) {}, [] { return true; });
  expect(result.disposition == chart_library_tasks::TaskRunDisposition::Complete,
         "same-path refresh completes");
  auto session = repository.OpenSession();
  const std::array paths{chartPath, fallbackPath, siblingPath};
  const auto records = session->SelectChartMetaByPaths(paths);
  expect(records.records.size() == 3, "refresh preserves all charts");
  if (records.records.size() != 3) return;
  expect(records.records[0].meta.Title == "Refreshed Same Path",
         "scoped refresh updates same-path title");
  expect(main_menu_library::findBmsChartIdentity(records.records[0].meta).sha256 ==
             newIdentity.sha256, "scoped refresh replaces same-path SHA identity");
  expect(records.records[0].meta.Preview == "authored-new.ogg",
         "scoped refresh updates authored preview");
  expect(records.records[0].meta.TotalNotes == 3,
         "scoped refresh updates same-path note metadata");
  expect(records.records[1].meta.Preview == "preview-new.ogg",
         "scoped refresh updates unchanged chart's folder preview");
  expect(records.records[2].meta.Title == "Shared Operations",
         "scoped refresh leaves another root's metadata unchanged");
  expect(session->SelectAllEntries().size() == 2, "scoped refresh preserves registered roots");
}

void testDownloadedPathIndexesAndReturnsTheSelectionHandoff() {
  TempDirectory temporary;
  const auto downloadedRoot = temporary.path() / "downloaded";
  const auto chartPath = writeChart(downloadedRoot);
  const auto identity = readChartIdentity(chartPath);
  expect(identity.valid(), "download fixture has a stable chart identity");
  ChartRepository repository(temporary.path() / "chart.db");
  expect(repository.EnsureReady(), "download repository is ready");
  bool reloadRequested = false;
  chart_library_tasks::ChartLibraryOperations operations(
      dependencies(repository, temporary.path(), reloadRequested));

  chart_library_tasks::TaskRunResult result;
  try {
    result = operations.run(
        {.kind = chart_library_tasks::TaskKind::IndexDownloadedPath,
         .title = "Index downloaded charts",
         .downloadedPath = downloadedRoot,
         .downloadedTargetIdentity = identity,
         .downloadedSelectionGeneration = 9},
        std::stop_token{},
        [](const ChartScanProgress &, const i18n::Text &) {}, [] { return true; });
  } catch (const std::exception &error) {
    expect(false, std::string("download indexing threw: ") + error.what());
    return;
  }

  expect(result.disposition ==
             chart_library_tasks::TaskRunDisposition::Complete,
         "download indexing completes through the shared operation");
  expect(result.downloadedIndex.has_value(),
         "download indexing returns a selection handoff");
  if (result.downloadedIndex.has_value()) {
    expect(result.downloadedIndex->chartPath.lexically_normal() ==
               chartPath.lexically_normal(),
           "selection handoff identifies the indexed chart path");
    expect(result.downloadedIndex->targetIdentity.sha256 == identity.sha256,
           "selection handoff retains the requested identity");
    expect(result.downloadedIndex->selectionGeneration == 9,
           "selection handoff retains the captured selection generation");
  }
  auto session = repository.OpenSession();
  expect(session.has_value() && session->CountAllChartMeta() == 1,
         "download indexing commits the BMS fixture");
  expect(reloadRequested, "download indexing requests selector reload");
}

void testRefreshSeedsTheExactDefaultTablesOnce() {
  TempDirectory temporary;
  ChartRepository repository(temporary.path() / "chart.db");
  expect(repository.EnsureReady(), "table seed repository is ready");
  bool reloadRequested = false;
  int seeded = 0;
  int saveCalls = 0;
  std::vector<std::string> importedUrls;
  auto deps = dependencies(repository, temporary.path(), reloadRequested);
  deps.onlineDifficultyTablesRevision = [&] { return seeded; };
  deps.setOnlineDifficultyTablesRevision = [&](int value) { seeded = value; };
  deps.saveSettings = [&] {
    ++saveCalls;
    return true;
  };
  deps.importDifficultyTableFromUrl =
      [&](ChartRepository::Session &, const std::string &url,
          std::string *, DifficultyTableImportProgressCallback,
          const DifficultyTableImportCheckpoint &,
          const DifficultyTableImportPauseProbe &) {
        importedUrls.push_back(url);
        return true;
      };
  deps.importDifficultyTablesFromDirectory =
      [](ChartRepository::Session &, const std::filesystem::path &,
         const DifficultyTableImportCheckpoint &) {
        return 0;
      };
  chart_library_tasks::ChartLibraryOperations operations(std::move(deps));

  const auto result = operations.run(
      {.kind = chart_library_tasks::TaskKind::RefreshLibrary,
       .title = "Refresh Library"},
      std::stop_token{}, [](const ChartScanProgress &, const i18n::Text &) {},
      [] { return true; });

  const std::vector<std::string> expectedUrls = {
      "https://rattoto10.jounin.jp/table.html",
      "https://rattoto10.jounin.jp/table_insane.html",
      "https://miraiscarlet.github.io/bms/table/genocide_normal/normal_bms.html",
      "https://miraiscarlet.github.io/bms/table/genocide_insane/insane_bms.html",
      "https://stellabms.xyz/sl/table.html",
      "https://stellabms.xyz/st/table.html",
      "https://asumatoki.kr/table/aery/header.json",
      "https://asumatoki.kr/table/aery7/header.json",
  };
  expect(result.disposition ==
             chart_library_tasks::TaskRunDisposition::Complete,
         "refresh completes after default table seeding");
  expect(importedUrls == expectedUrls,
         "refresh imports the exact default table URLs in order");
  expect(seeded == 2, "all successful default imports persist the online revision");
  expect(saveCalls == 2, "successful default imports save each completed revision");
  expect(reloadRequested,
         "successful default table imports request selector reload");
}

void testRefreshUpgradesOnlineDefaultsWithoutReimportingOldSources() {
  TempDirectory temporary;
  ChartRepository repository(temporary.path() / "chart.db");
  expect(repository.EnsureReady(), "online upgrade repository is ready");
  bool reloadRequested = false;
  int revision = 1;
  bool failDownload = true;
  bool failSave = false;
  std::vector<std::string> importedUrls;
  auto deps = dependencies(repository, temporary.path(), reloadRequested);
  deps.onlineDifficultyTablesRevision = [&] { return revision; };
  deps.setOnlineDifficultyTablesRevision = [&](int value) { revision = value; };
  deps.saveSettings = [&] { return !failSave; };
  deps.importDifficultyTableFromUrl =
      [&](ChartRepository::Session &, const std::string &url,
          std::string *, DifficultyTableImportProgressCallback,
          const DifficultyTableImportCheckpoint &,
          const DifficultyTableImportPauseProbe &) {
        importedUrls.push_back(url);
        return !failDownload || !url.contains("aery7");
      };
  deps.importDifficultyTablesFromDirectory =
      [](ChartRepository::Session &, const std::filesystem::path &,
         const DifficultyTableImportCheckpoint &) { return 0; };
  chart_library_tasks::ChartLibraryOperations operations(std::move(deps));
  const auto run = [&] {
    return operations.run(
        {.kind = chart_library_tasks::TaskKind::RefreshLibrary,
         .title = "Refresh Library"},
        std::stop_token{}, [](const ChartScanProgress &, const i18n::Text &) {},
        [] { return true; });
  };
  run();
  expect(importedUrls == std::vector<std::string>{
             "https://asumatoki.kr/table/aery/header.json",
             "https://asumatoki.kr/table/aery7/header.json"},
         "revision-1 installations fetch only the revision-2 sources");
  expect(revision == 1, "partial downloads retain the completed older revision");
  importedUrls.clear();
  failDownload = false;
  failSave = true;
  run();
  expect(revision == 1, "failed persistence keeps the online upgrade pending");
  expect(importedUrls.size() == 2, "retry does not download older sources");
  importedUrls.clear();
  failSave = false;
  run();
  expect(revision == 2 && importedUrls.size() == 2,
         "successful retry records online revision 2");
  importedUrls.clear();
  run();
  expect(importedUrls.empty(), "completed online revisions do not run again");
}

void testRefreshPausesInsideDefaultTableSeeding() {
  TempDirectory temporary;
  ChartRepository repository(temporary.path() / "chart.db");
  expect(repository.EnsureReady(), "pausable table seed repository is ready");
  bool reloadRequested = false;
  int seeded = 0;
  bool gameplayPaused = false;
  int importCalls = 0;
  int saveCalls = 0;
  auto deps = dependencies(repository, temporary.path(), reloadRequested,
                           [&] { return gameplayPaused; });
  deps.onlineDifficultyTablesRevision = [&] { return seeded; };
  deps.setOnlineDifficultyTablesRevision = [&](int value) { seeded = value; };
  deps.saveSettings = [&] {
    ++saveCalls;
    return true;
  };
  deps.importDifficultyTableFromUrl =
      [&](ChartRepository::Session &, const std::string &, std::string *,
          DifficultyTableImportProgressCallback,
          const DifficultyTableImportCheckpoint &checkpoint,
          const DifficultyTableImportPauseProbe &) {
        ++importCalls;
        gameplayPaused = true;
        return checkpoint();
      };
  deps.importDifficultyTablesFromDirectory =
      [](ChartRepository::Session &, const std::filesystem::path &,
         const DifficultyTableImportCheckpoint &) {
        return 0;
      };
  chart_library_tasks::ChartLibraryOperations operations(std::move(deps));

  const auto result = operations.run(
      {.kind = chart_library_tasks::TaskKind::RefreshLibrary,
       .title = "Refresh Library"},
      std::stop_token{}, [](const ChartScanProgress &, const i18n::Text &) {},
      [] { return true; });

  expect(result.disposition ==
             chart_library_tasks::TaskRunDisposition::Paused,
         "gameplay pause interrupts default table seeding");
  expect(importCalls == 1,
         "paused default seeding starts no additional table import");
  expect(!seeded && saveCalls == 0,
         "an interrupted default seed does not persist completion");
  expect(!reloadRequested,
         "an interrupted default seed does not publish a reload");
}

void testRefreshPausesInsideLocalTableImport() {
  TempDirectory temporary;
  ChartRepository repository(temporary.path() / "chart.db");
  expect(repository.EnsureReady(), "local table import repository is ready");
  bool reloadRequested = false;
  bool gameplayPaused = false;
  int importerCheckpoints = 0;
  auto deps = dependencies(repository, temporary.path(), reloadRequested,
                           [&] { return gameplayPaused; });
  deps.importDifficultyTablesFromDirectory =
      [&](ChartRepository::Session &, const std::filesystem::path &,
          const DifficultyTableImportCheckpoint &checkpoint) {
        ++importerCheckpoints;
        gameplayPaused = true;
        checkpoint();
        return 0;
      };
  chart_library_tasks::ChartLibraryOperations operations(std::move(deps));

  const auto result = operations.run(
      {.kind = chart_library_tasks::TaskKind::RefreshLibrary,
       .title = "Refresh Library"},
      std::stop_token{}, [](const ChartScanProgress &, const i18n::Text &) {},
      [&] { return true; });

  expect(result.disposition ==
             chart_library_tasks::TaskRunDisposition::Paused,
         "gameplay pause interrupts local difficulty table imports");
  expect(importerCheckpoints == 1,
         "local difficulty table import receives the shared checkpoint");
  expect(!reloadRequested,
         "an interrupted local table import does not publish a reload");
}

void testDifficultyTableUpdateUsesTheSharedTaskOperation() {
  TempDirectory temporary;
  ChartRepository repository(temporary.path() / "chart.db");
  expect(repository.EnsureReady(), "table update repository is ready");
  bool reloadRequested = false;
  int reloadCalls = 0;
  int updatedTableId = 0;
  auto deps = dependencies(repository, temporary.path(), reloadRequested);
  deps.requestReload = [&](bool includeFolders) {
    ++reloadCalls;
    reloadRequested = includeFolders;
  };
  deps.updateDifficultyTableFromSourceUrl =
      [&](ChartRepository::Session &, int tableId, std::string *,
          const DifficultyTableImportCheckpoint &checkpoint,
          const DifficultyTableImportPauseProbe &) {
        updatedTableId = tableId;
        return checkpoint() && checkpoint();
      };
  chart_library_tasks::ChartLibraryOperations operations(std::move(deps));

  const auto result = operations.run(
      {.kind = chart_library_tasks::TaskKind::UpdateDifficultyTable,
       .title = "Update Difficulty Table",
       .tableId = 47},
      std::stop_token{}, [](const ChartScanProgress &, const i18n::Text &) {},
      [] { return true; });

  expect(result.disposition ==
             chart_library_tasks::TaskRunDisposition::Complete,
         "difficulty table update completes through the shared operation");
  expect(updatedTableId == 47,
         "difficulty table update retains the selected TableBar identity");
  expect(reloadCalls == 1 && !reloadRequested,
         "difficulty table update requests a list-only selector reload");
}

void testBrowserTableImportUsesTheSharedTaskOperation() {
  TempDirectory temporary;
  ChartRepository repository(temporary.path() / "chart.db");
  expect(repository.EnsureReady(), "browser table repository is ready");
  bool reloadRequested = false;
  std::string importedUrl;
  auto deps = dependencies(repository, temporary.path(), reloadRequested);
  deps.importDifficultyTableFromUrl = [&](ChartRepository::Session &, const std::string &url,
      std::string *, DifficultyTableImportProgressCallback progress,
      const DifficultyTableImportCheckpoint &checkpoint, const DifficultyTableImportPauseProbe &) {
    importedUrl = url;
    progress({.current = 1, .total = 1, .tableName = "Selected event"});
    return checkpoint();
  };
  chart_library_tasks::ChartLibraryOperations operations(std::move(deps));
  const auto result = operations.run({.kind = chart_library_tasks::TaskKind::ImportDifficultyTable,
      .tableUrl = "https://gingerrush.com/api/v1/table/meta/header/109.json"}, {},
      [](const ChartScanProgress &, const i18n::Text &) {}, [] { return true; });
  expect(result.disposition == chart_library_tasks::TaskRunDisposition::Complete,
      "browser selection imports through the existing table importer");
  expect(importedUrl == "https://gingerrush.com/api/v1/table/meta/header/109.json",
      "only the user-selected published header is requested");
  expect(reloadRequested, "browser table import refreshes the folder sidebar immediately");
}

void testDifficultyTableUpdateStopsAtAnImporterCheckpoint() {
  TempDirectory temporary;
  ChartRepository repository(temporary.path() / "chart.db");
  expect(repository.EnsureReady(), "pausable table repository is ready");
  bool reloadRequested = false;
  bool paused = false;
  int importerCheckpoints = 0;
  auto deps = dependencies(repository, temporary.path(), reloadRequested,
                           [&] { return paused; });
  deps.updateDifficultyTableFromSourceUrl =
      [&](ChartRepository::Session &, int, std::string *,
          const DifficultyTableImportCheckpoint &checkpoint,
          const DifficultyTableImportPauseProbe &) {
        ++importerCheckpoints;
        if (!checkpoint()) return false;
        ++importerCheckpoints;
        paused = true;
        return checkpoint();
      };
  chart_library_tasks::ChartLibraryOperations operations(std::move(deps));
  const auto result = operations.run(
      {.kind = chart_library_tasks::TaskKind::UpdateDifficultyTable,
       .title = "Update Difficulty Table",
       .tableId = 47},
      std::stop_token{}, [](const ChartScanProgress &, const i18n::Text &) {},
      [] { return true; });

  expect(result.disposition ==
             chart_library_tasks::TaskRunDisposition::Paused,
         "an interrupted in-progress import returns a paused task");
  expect(importerCheckpoints == 2,
         "the running importer receives the shared task pause checkpoint");
  expect(!reloadRequested,
         "a paused difficulty-table update does not publish a reload");
}

void testAndroidTreeReleaseRequiresLastUser() {
  using namespace android_tree_access;
  TempDirectory temporary;
  ChartRepository repository(temporary.path() / "chart.db");
  expect(repository.EnsureReady(), "shared SAF repository is ready");
  auto session = repository.OpenSession();
  const std::string uri = "content://provider/tree/assets";
  const auto first = temporary.path() / "first", second = temporary.path() / "second";
  expect(session->InsertEntry(first, uri) && session->InsertEntry(second, uri),
         "two library entries can own the same grant");
  int count = -1;
  expect(session->DeleteEntryAndChartMetaInDirectory(first, count) &&
             !session->FolderBookmarkUnused(uri),
         "deleting one of two registrations retains the grant");
  expect(session->DeleteEntryAndChartMetaInDirectory(second, count) &&
             session->FolderBookmarkUnused(uri) && !session->FolderBookmarkUnused(""),
         "only a complete lookup of a specific unused bookmark permits release");

  Registry registry;
  const std::filesystem::path root = "@androidtree@/id/old-name";
  registry.remember("id", uri, root);
  auto reader = registry.acquire("id");
  registry.retire("id", uri);
  expect(registry.pending() && registry.candidates().empty(),
         "an ongoing scan protects its registration until after publishing");
  reader.reset();
  const auto candidate = registry.candidates().at(0);
  ProfileUsers users{.profilesDirectory = temporary.path() / "profiles"};
  const auto active = users.profilesDirectory / "active";
  const auto inactive = users.profilesDirectory / "inactive";
  std::filesystem::create_directories(active);
  std::filesystem::create_directories(inactive);
  std::ofstream(active / "settings.json") << "{}";
  struct Settings {
    std::string skinSelectSoundSetPath, skinSelectSoundSetBookmark;
  };
  Settings saved;
  const auto allowed = [&] {
    return profilesAllowRelease(candidate, users, [&](const auto &file) {
      return std::optional(file.parent_path() == inactive ? saved : Settings{});
    });
  };
  expect(!allowed(), "a missing profile settings file postpones grant release");
  std::ofstream(inactive / "settings.json") << "{}";
  saved.skinSelectSoundSetBookmark = uri;
  expect(!allowed(), "an inactive profile keeps its sound set after restarting");
  saved = {.skinSelectSoundSetPath = "@androidtree@/id/new-name"};
  expect(!allowed(), "a different display label cannot bypass path ownership");
  saved = {};
  users.soundSetBookmark = uri;
  expect(!allowed(), "an unsaved active sound-set choice retains its grant");
  users.soundSetBookmark.clear();
  expect(allowed(), "all saved and active references have been removed");
  int releases = 0;
  auto release = [&] { ++releases; return true; };
  reader = registry.acquire("id");
  expect(!registry.release(candidate, release), "a new reader protects its grant");
  reader.reset();
  expect(registry.remember("id", uri, "@androidtree@/id/new-name", true) == root &&
             !registry.release(candidate, release),
         "reconnecting the same tree preserves its key and cancels stale removal");
  registry.retire("id", uri);
  const auto last = registry.candidates().at(0);
  expect(!registry.release(last, [] { return false; }) && registry.pending(),
         "provider release failure leaves a retryable registration");
  expect(registry.release(last, release) && !registry.pending() && releases == 1,
         "the last owner releases the grant exactly once");
  registry.remember("id", uri, root);
  expect(!registry.acquire("id"), "a late scan cannot resurrect a removed tree");
}

void testDesktopLibraryEntryResolutionPreservesTheStoredPath() {
  const ChartEntry entry{.path = fspath_to_path_t("/tmp/library-entry")};
  expect(chart_library_platform::resolveFolderEntryPath(entry) ==
             std::filesystem::path("/tmp/library-entry"),
         "desktop scanning uses the stored library entry path");
}

} // namespace

extern "C" char *tinyfd_selectFolderDialog(const char *, const char *) {
  ++desktopPickerCalls;
  std::unique_lock lock(desktopPickerBlockMutex);
  if (desktopPickerBlocked) {
    desktopPickerEntered = true;
    desktopPickerBlockCondition.notify_all();
    desktopPickerBlockCondition.wait(lock, [] { return desktopPickerReleased; });
  }
  return desktopPickerResult.empty() ? nullptr : desktopPickerResult.data();
}

void testDesktopFolderPickerShutdownAbandonsAnOpenDialog() {
  TempDirectory temp;
  ChartRepository repository(temp.path() / "chart.db");
  expect(repository.EnsureReady(), "shutdown picker repository is ready");
  chart_library_tasks::ChartLibraryTaskService tasks(
      [](const auto &, const auto &, auto, auto) {
        return chart_library_tasks::TaskRunResult{};
      });
  desktopPickerResult = (temp.path() / "late selection").string();
  {
    std::lock_guard lock(desktopPickerBlockMutex);
    desktopPickerBlocked = true;
    desktopPickerEntered = false;
    desktopPickerReleased = false;
  }
  auto picker = std::make_unique<chart_library_platform::FolderActionService>(repository, tasks);
  picker->requestAddFolder();
  {
    std::unique_lock lock(desktopPickerBlockMutex);
    expect(desktopPickerBlockCondition.wait_for(lock, std::chrono::seconds(3),
        [] { return desktopPickerEntered; }), "native picker opens before shutdown");
  }
  std::mutex destructionMutex;
  std::condition_variable destructionCondition;
  bool destroyed = false;
  std::thread shutdown([picker = std::move(picker), &destructionMutex,
                        &destructionCondition, &destroyed]() mutable {
    picker.reset();
    std::lock_guard lock(destructionMutex);
    destroyed = true;
    destructionCondition.notify_all();
  });
  {
    std::unique_lock lock(destructionMutex);
    expect(destructionCondition.wait_for(lock, std::chrono::milliseconds(500),
        [&] { return destroyed; }), "shutdown does not wait for an open desktop folder dialog");
  }
  {
    std::lock_guard lock(desktopPickerBlockMutex);
    desktopPickerReleased = true;
    desktopPickerBlockCondition.notify_all();
  }
  shutdown.join();
  // Wait for the native call and its borrowed result buffer to be released.
  std::lock_guard dialogLock(platform_native_dialog::operationMutex());
  {
    std::lock_guard lock(desktopPickerBlockMutex);
    desktopPickerBlocked = false;
  }
  auto session = repository.OpenSession();
  expect(session->SelectEffectiveEntries().empty(),
         "a dialog completed after shutdown cannot register its selected folder");
  expect(tasks.snapshot().tasks.empty(), "a late selection cannot queue a scan after shutdown");
}

void testDesktopFolderPickerWaitsForOtherNativeDialogs() {
  TempDirectory temp;
  ChartRepository repository(temp.path() / "chart.db");
  expect(repository.EnsureReady(), "serialized picker repository is ready");
  chart_library_tasks::ChartLibraryTaskService tasks(
      [](const auto &, const auto &, auto, auto) {
        return chart_library_tasks::TaskRunResult{};
      });
  desktopPickerResult.clear();
  desktopPickerCalls = 0;
  std::unique_lock otherDialog(platform_native_dialog::operationMutex());
  {
    chart_library_platform::FolderActionService picker(repository, tasks);
    picker.requestAddFolder();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    expect(picker.active() && desktopPickerCalls == 0,
           "library picker waits while another native dialog owns its result buffer");
    otherDialog.unlock();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (picker.active() && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    expect(!picker.active() && desktopPickerCalls == 1,
           "library picker opens once after the other dialog finishes");
    expect(tasks.snapshot().tasks.empty(), "cancelled dialog queues no library scan");
  }
  otherDialog.lock();
  {
    chart_library_platform::FolderActionService picker(repository, tasks);
    picker.requestAddFolder();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  expect(desktopPickerCalls == 1,
         "destroying a queued library picker cancels without opening another dialog");
}

void testDesktopFolderPickingRegistersAndQueuesScan(bool failFirst) {
  using namespace chart_library_tasks;
  TempDirectory temp;
  ChartRepository repository(temp.path() / "chart.db");
  expect(repository.EnsureReady(), "desktop picker repository is ready");
  sqlite3 *database = nullptr;
  if (failFirst) {
    expect(sqlite3_open(fspath_to_utf8(temp.path() / "chart.db").c_str(), &database) == SQLITE_OK &&
               sqlite3_exec(database,
                   "CREATE TRIGGER fail_registration BEFORE INSERT ON entries "
                   "BEGIN SELECT RAISE(FAIL, 'registration rejected'); END",
                   nullptr, nullptr, nullptr) == SQLITE_OK,
           "reject the immediate picker registration");
  }
  const auto before = repository.GetLibraryRevision();
  std::promise<TaskRequest> queued;
  auto pending = queued.get_future();
  ChartLibraryTaskService tasks(
      [&](const TaskRequest &request, const auto &, auto, auto) {
        queued.set_value(request);
        return TaskRunResult{};
      });
  const auto folder = temp.path() / std::filesystem::path(u8"한글 日本語");
  std::filesystem::create_directory(folder);
  desktopPickerResult.clear();
  expect(!chart_library_platform::selectInitialDesktopFolder(),
         "cancelling the initial folder dialog returns without a console prompt");
  desktopPickerResult = fspath_to_utf8(folder);
  expect(chart_library_platform::selectInitialDesktopFolder() == folder,
         "the startup dialog preserves the original Unicode path");
  {
    chart_library_platform::FolderActionService picker(repository, tasks);
    picker.requestAddFolder();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (picker.active() && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    expect(!picker.active(), "desktop picker finishes");
    picker.poll();
    if (failFirst) {
      expect(sqlite3_exec(database, "DROP TRIGGER fail_registration", nullptr,
                          nullptr, nullptr) == SQLITE_OK,
             "restore registration before the queued attempt");
      sqlite3_close(database);
    }
    if (pending.wait_for(std::chrono::seconds(3)) != std::future_status::ready) {
      expect(false, "the picker queued a scan");
      return;
    }
    auto request = pending.get();
    expect(request.folderRegistrationCompleted == !failFirst,
           "only a successful picker write sets the registration flag");
    bool reloadRequested = false;
    ChartLibraryOperations operations(dependencies(repository, temp.path(), reloadRequested));
    for (int attempt = 0; attempt < 2; ++attempt) {
      int checkpoints = 0;
      const auto result = operations.run(request, {}, [](const auto &, const auto &) {},
                                         [&] { return ++checkpoints == 1; });
      expect(result.disposition == TaskRunDisposition::Paused && result.folderRegistrationCompleted,
             "a pause after registration retains the completed write");
      request.folderRegistrationCompleted = result.folderRegistrationCompleted;
    }
    expect(reloadRequested && repository.GetLibraryRevision() == before + 1,
           "selection and resume publish the folder and commit one registration");
    auto session = repository.OpenSession();
    const auto entries = session->SelectEffectiveEntries();
    expect(std::ranges::any_of(entries, [&](const ChartEntry &entry) {
      return std::filesystem::path(entry.path) == folder;
    }), "the menu dialog registers the same Unicode path as the startup dialog");
    expect(tasks.snapshot().tasks.size() == 1, "folder selection queues a scan");
    desktopPickerResult.clear();
    picker.requestAddFolder();
    while (picker.active() && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    expect(tasks.snapshot().tasks.size() == 1, "cancelling the picker adds no scan");
  }
}

void testDesktopFolderRepickPreservesTheUnpolledSelection() {
  TempDirectory temp;
  ChartRepository repository(temp.path() / "chart.db");
  expect(repository.EnsureReady(), "repick repository is ready");
  chart_library_tasks::ChartLibraryTaskService tasks(
      [](const auto &, const auto &, auto, auto) {
        return chart_library_tasks::TaskRunResult{};
      });
  chart_library_platform::FolderActionService picker(repository, tasks);
  for (const auto *name : {"first folder", "second folder"}) {
    desktopPickerResult = (temp.path() / name).string();
    picker.requestAddFolder();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (picker.active() && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    expect(!picker.active(), "repeated native folder selection completes");
  }
  picker.poll();
  picker.poll();
  const auto entries = repository.OpenSession()->SelectEffectiveEntries();
  for (const auto *name : {"first folder", "second folder"}) {
    expect(std::ranges::any_of(entries, [&](const ChartEntry &entry) {
      return std::filesystem::path(entry.path) == temp.path() / name;
    }), "starting another picker preserves the preceding unpolled selection");
  }
  expect(tasks.snapshot().tasks.size() == 2,
         "each selected folder queues exactly one scan across repeated polls");
}

void testDesktopFolderSelectionWaitsForMaintenanceHandoff() {
  TempDirectory temp;
  ChartRepository repository(temp.path() / "chart.db");
  expect(repository.EnsureReady(), "maintenance picker repository is ready");
  chart_library_tasks::ChartLibraryTaskService tasks(
      [](const auto &, const auto &, auto, auto) {
        return chart_library_tasks::TaskRunResult{};
      });
  chart_library_platform::FolderActionService picker(repository, tasks);
  desktopPickerResult = (temp.path() / "pending folder").string();
  picker.requestAddFolder();
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (picker.active() && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::yield();
  }
  expect(!picker.active(), "native picker publishes its result before maintenance");
  expect(picker.hasPendingSelection(), "completed unpolled selection still blocks storage admission");
  const auto reservation = tasks.tryReserveMaintenance();
  expect(reservation.has_value(), "idle task service reserves maintenance before picker handoff");
  if (!reservation) return;
  picker.poll();
  picker.poll();
  expect(repository.OpenSession()->SelectEffectiveEntries().empty(),
         "maintenance defers registration of a completed desktop selection");
  expect(tasks.snapshot().tasks.empty(), "maintenance defers the selected folder scan");
  expect(picker.hasPendingSelection(), "maintenance leaves the completed selection pending");
  tasks.releaseMaintenance(*reservation);
  picker.poll();
  picker.poll();
  const auto entries = repository.OpenSession()->SelectEffectiveEntries();
  expect(entries.size() == 1 && std::filesystem::path(entries.front().path) ==
             std::filesystem::path(desktopPickerResult),
         "released maintenance registers the retained desktop selection");
  expect(tasks.snapshot().tasks.size() == 1,
         "released maintenance queues the retained selection exactly once");
  expect(!picker.hasPendingSelection(), "registration and scan handoff consume the completed selection");
}

int main() {
  testDesktopFolderPickerShutdownAbandonsAnOpenDialog();
  testDesktopFolderPickerWaitsForOtherNativeDialogs();
  testDesktopFolderPickingRegistersAndQueuesScan(false);
  testDesktopFolderPickingRegistersAndQueuesScan(true);
  testDesktopFolderRepickPreservesTheUnpolledSelection();
  testDesktopFolderSelectionWaitsForMaintenanceHandoff();
  testRefreshAcknowledgesMissingSourceAndIndexesPreservedOutput();
  testUnavailableRecoveryDoesNotBlockHealthyLibraryRoots();
  testStartupRefreshRecoversDeletedArchiveBeforeClearingTheJournal();
  testRefreshStopsAtTheExistingPauseCheckpoint();
  testRefreshScansThroughTheRealRepository();
  testRebuildKeepsPreviousCatalogueUntilItCompletes();
  testRebuildTaskRetriesPreserveInitializationAndArchiveProgress();
  testRebuildTaskRetriesPreserveInitializationAndArchiveProgress(true, false);
  testRebuildTaskRetriesPreserveInitializationAndArchiveProgress(true, true);
  testRebuildTaskRetriesPreserveInitializationAndArchiveProgress(true, true, true);
  testFailedFolderRegistrationCanBeRetriedThroughTheService();
  testConcurrentScannerCheckpointsReturnPausedForEveryScanOperation();
  testBatchRefreshIndexesEveryRequestedRoot();
  testAddingFolderRefreshesAccessForEveryEffectiveEntry();
  testPathRefreshReconcilesOnlyTheRequestedSubtree();
  testPathRefreshReparsesSamePathAndFolderPreview();
  testDownloadedPathIndexesAndReturnsTheSelectionHandoff();
  testRefreshSeedsTheExactDefaultTablesOnce();
  testRefreshUpgradesOnlineDefaultsWithoutReimportingOldSources();
  testRefreshPausesInsideDefaultTableSeeding();
  testRefreshPausesInsideLocalTableImport();
  testDifficultyTableUpdateUsesTheSharedTaskOperation();
  testBrowserTableImportUsesTheSharedTaskOperation();
  testDifficultyTableUpdateStopsAtAnImporterCheckpoint();
  testDesktopLibraryEntryResolutionPreservesTheStoredPath();
  testAndroidTreeReleaseRequiresLastUser();
  if (failures != 0) {
    std::cerr << failures << " chart library operation test(s) failed\n";
    return EXIT_FAILURE;
  }
  std::cout << "chart library operation tests passed\n";
  return EXIT_SUCCESS;
}
