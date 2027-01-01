#include "AppSettingsStore.h"
#include "ApplicationStartup.h"
#include "ApplicationUiStateStore.h"
#include "ProfileExportStaging.h"
#include "ArchiveRAII.h"
#include "FileChecksum.h"
#include "ProfileArchive.h"
#include "ProfileDatabaseTools.h"
#include "ProfileSessionCoordinator.h"
#include "Utils.h"
#include "input/InputProfile.h"
#include "practice/PracticePresetStore.h"
#include "repositories/ReplayRepository.h"
#include "repositories/ScoreRepository.h"
#include "sqlite3.h"
#include "yoga/lib/nlohmann/json.hpp"
#include <archive_entry.h>
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;
using Json = nlohmann::json;
using Clock = std::chrono::steady_clock;

void check(bool ok, const std::string &why) {
  if (!ok) throw std::runtime_error(why);
}

struct Database {
  sqlite3 *db = nullptr;
  explicit Database(const fs::path &path) {
    check(sqlite3_open(path.c_str(), &db) == SQLITE_OK, "open");
  }
  void exec(const char *sql) {
    const int rc = sqlite3_exec(db, sql, nullptr, nullptr, nullptr);
    check(rc == SQLITE_OK, sqlite3_errmsg(db));
  }
  ~Database() { sqlite3_close(db); }
};

std::string readFile(const fs::path &path) {
  std::ifstream file(path, std::ios::binary);
  check(file.good(), "read");
  return {std::istreambuf_iterator<char>(file), {}};
}

void writeFixture(const fs::path &output, const PlayerProfile &profile,
                  const PlayerProfilePaths &paths) {
  Json manifest{{"sourceApplicationVersion", "1.0"}, {"formatVersion", 3},
      {"profileUuid", profile.id}, {"profileDisplayName", profile.displayName},
      {"createdAt", profile.createdAt}, {"profileSchemaVersion", 1},
      {"inputSchemaVersion", InputProfile::kSchemaVersion},
      {"settingsSchemaVersion", AppSettingsStore::kCurrentSchemaVersion},
      {"practiceSchemaVersion", 1}, {"scoreSchemaVersion", 12},
      {"replaySchemaVersion", ReplayRepository::kCurrentSchemaVersion}};
  auto zip = makeArchiveWriteHandle();
  check(zip && archive_write_set_format_zip(zip.get()) == ARCHIVE_OK &&
        archive_write_open_filename(zip.get(), output.c_str()) == ARCHIVE_OK, "zip");
  std::string checks;
  auto append = [&](std::string name, const std::string &bytes) {
    auto *entry = archive_entry_new();
    archive_entry_set_pathname(entry, name.c_str());
    archive_entry_set_filetype(entry, AE_IFREG);
    archive_entry_set_size(entry, bytes.size());
    archive_entry_set_perm(entry, 0600);
    check(archive_write_header(zip.get(), entry) == ARCHIVE_OK, "zip header");
    check(archive_write_data(zip.get(), bytes.data(), bytes.size()) ==
          static_cast<la_ssize_t>(bytes.size()), "zip data");
    archive_entry_free(entry);
    if (name != "checksums.sha256")
      checks += file_checksum::sha256(bytes) + "  " + name + "\n";
  };
  append("manifest.json", manifest.dump(2) + "\n");
  append("settings.json", readFile(paths.settingsJson));
  append("input.json", readFile(paths.inputJson));
  for (const auto &db : {paths.scoresDb, paths.replaysDb}) {
    const auto copy = output.parent_path() / db.filename();
    std::string error;
    check(snapshotSqliteDatabase(db, copy, error), error);
    append(db.filename().string(), readFile(copy));
  }
  append("checksums.sha256", checks);
  check(archive_write_close(zip.get()) == ARCHIVE_OK, "zip close");
}

struct Counts {
  int integrity = 0, scoreCounts = 0, courseCounts = 0, opened = 0, statements = 0, begins = 0;
} counts;
int trace(unsigned, void *, void *statement, void *) {
  auto *stmt = static_cast<sqlite3_stmt *>(statement);
  const char *raw = sqlite3_sql(stmt);
  if (!raw) return 0;
  std::string_view sql(raw);
  ++counts.statements;
  if (sql == "PRAGMA integrity_check") ++counts.integrity;
  if (sql == "SELECT COUNT(*) FROM \"scores\"") ++counts.scoreCounts;
  if (sql == "SELECT COUNT(*) FROM \"course_scores\"") ++counts.courseCounts;
  if (sql.starts_with("BEGIN IMMEDIATE")) ++counts.begins;
  return 0;
}
int observe(sqlite3 *db, char **, const sqlite3_api_routines *) {
  ++counts.opened;
  return sqlite3_trace_v2(db, SQLITE_TRACE_STMT, trace, nullptr);
}

void report(const std::string &name, bool ok, const std::string &detail) {
  std::cout << name << " ok=" << ok << " checks=" << counts.integrity
            << " scores=" << counts.scoreCounts << " courseScores=" << counts.courseCounts
            << " opens=" << counts.opened << " statements=" << counts.statements
            << " immediate=" << counts.begins << " " << detail << std::endl;
}

void deferred(const fs::path &root) {
  PlayerProfileManager manager(root);
  check(manager.Initialize().ok(), "initialize profiles");
  const auto active = manager.activePaths();
  const auto firstId = manager.activeProfile().id;
  auto other = manager.createProfile("Older");
  check(other.ok(), other.message);
  const auto id = other.profile->id;
  auto target = manager.pathsFor(id);
  const auto charts = Utils::GetDocumentsPath("db") / "chart.db";
  fs::create_directories(charts.parent_path());
  Database(charts).exec("CREATE TABLE chart_meta(path TEXT,md5 TEXT,sha256 TEXT,length INTEGER,"
      "source_priority INTEGER,source_archive_size INTEGER);"
      "CREATE TABLE chart_meta_rebuild_state(required INTEGER);"
      "INSERT INTO chart_meta_rebuild_state VALUES(1)");
  Database(target.scoresDb).exec("INSERT INTO scores(chart_path,chart_md5,chart_sha256,ln_mode,"
      "chart_title,score,max_score,max_combo,combo_break,pgreat,great,good,bad,poor,kpoor,fast,"
      "slow,final_gauge,clear_type) VALUES('old.bms',printf('%032x',1),printf('%064x',1),0,"
      "'old',150,200,40,2,70,10,18,1,1,0,1,2,100,300);PRAGMA user_version=12");
  auto archive = fs::current_path() / "older.asobprofile";
  writeFixture(archive, *other.profile, target);
  ProfileArchiveService service(manager);
  ScoreRepository scores(active.scoresDb);
  ReplayRepository replays(active.replaysDb);
  check(scores.EnsureSchema() && replays.EnsureSchema(), "session");
  ProfileSessionDependencies deps;
  deps.saveSettings = [](auto &&...) { return true; };
  deps.saveInput = [](auto &&...) { return true; };
  ProfileSessionCoordinator session(manager, scores, replays, {},
      [](auto &, auto &) { return true; }, [](auto &) {}, {}, std::move(deps));
  AppSettings settings;
  for (int rebuilding : {1, 0}) {
    if (!rebuilding) Database(charts).exec("UPDATE chart_meta_rebuild_state SET required=0");
    std::cout << "rebuilding=" << rebuilding << " before=" << manager.listProfiles().size() << '\n';
    counts = {};
    auto imported = service.Import(archive);
    report("import", imported.ok(), imported.message);
    for (int i = 0; i < (rebuilding ? 2 : 1); ++i) {
      counts = {};
      auto duplicate = manager.duplicateProfile(id, "Copy");
      report("duplicate", duplicate.ok(), duplicate.message);
      std::cout << "visible=" << manager.listProfiles().size() << '\n';
    }
    counts = {};
    auto switched = session.switchTo(id, settings);
    report("switch", switched.ok(), switched.message);
    std::string error;
    std::cout << "targetActive=" << (manager.activeProfile().id == id)
              << " version=" << sqliteDatabaseUserVersion(target.scoresDb, error).value_or(-1) << '\n';
    if (rebuilding) {
      ScoreRepository pending(target.scoresDb);
      check(pending.EnsureSchema(), "deferred schema");
      counts = {};
      for (int i = 0; i < 3; ++i) (void)pending.LoadPlayerScoreHistory();
      report("three pending reads", true, "");
    }
  }
  counts = {};
  for (int i = 0; i < 3; ++i) (void)scores.LoadPlayerScoreHistory();
  report("three migrated reads", true, "");
  result_persistence::PendingChartScoreWrite p;
  p.attemptId = "123e4567-e89b-42d3-a456-426614174040";
  p.replayId = 1;
  p.createdAt = "2026-07-19 12:00:00";
  p.score.chartSha256 = std::string(64, 'a');
  p.score.chartMd5 = std::string(32, 'a');
  p.score.chartPath = "new.bms";
  p.score.score = 150;
  p.score.maxScore = 200;
  p.score.clearType = 300;
  p.score.provenance = ScoreProvenance::Legacy();
  for (bool reconnect : {false, true}) {
    if (reconnect) {
      scores.Shutdown();
      check(scores.EnsureSchema(), "reopen");
    }
    Database writer(charts);
    writer.exec("BEGIN IMMEDIATE");
    auto start = Clock::now();
    const auto result = scores.SaveProjectedScore(p);
    std::cout << "reopen=" << reconnect << " inserted="
              << (result.status == result_persistence::ProjectionStatus::Inserted)
              << " ms=" << std::chrono::duration<double, std::milli>(Clock::now() - start).count()
              << " " << result.diagnostic << std::endl;
    writer.exec("ROLLBACK");
  }
  counts = {};
  auto removed = manager.deleteProfile(firstId);
  report("remove", removed.ok(), removed.message);
}

void largePreset(const fs::path &root) {
  PlayerProfileManager manager(root);
  check(manager.Initialize().ok(), "practice profile");
  auto paths = manager.activePaths();
  const auto hash = std::string(64, 'b');
  practice::Configuration config{.chartSha256 = hash, .endMicros = 60'000'000};
  practice::PresetStore store(paths.practiceDirectory);
  std::string error;
  check(store.saveNamed(hash, "Practice", config, error).has_value(), "first preset");
  auto path = paths.practiceDirectory / (hash + ".json");
  auto data = Json::parse(readFile(path));
  auto item = data["named"][0];
  const auto initialSize = data.dump(2).size() + 1;
  data["named"].push_back(item);
  const auto increment = data.dump(2).size() + 1 - initialSize;
  const auto capacity = (ProfileArchiveSizePolicy::kMaximumMetadataBytes - initialSize) / increment + 1;
  data["named"].clear();
  for (size_t i = 0; i < capacity; ++i) {
    char id[33];
    std::snprintf(id, sizeof id, "%032zx", i + 1);
    item["id"] = id;
    data["named"].push_back(item);
  }
  std::ofstream(path) << data.dump(2) << '\n';
  check(manager.validateProfile(manager.activeProfile().id).ok() &&
        practice::validatePresetFile(path, 1).valid(), "valid preset fixture");
  std::cout << "presets=" << capacity << " bytes=" << fs::file_size(path);
  auto added = store.saveNamed(hash, "Practice", config, error);
  auto valid = manager.validateProfile(manager.activeProfile().id);
  const auto before = manager.listProfiles().size();
  PlayerProfileManager restart(root);
  check(restart.Initialize().ok(), "restart");
  std::cout << " saved=" << added.has_value() << " bytes=" << fs::file_size(path)
            << " usable=" << store.load(hash, config.endMicros).usable()
            << " beforeRestart=" << before << " afterRestart=" << manager.listProfiles().size()
            << " samePlayer=" << (manager.activeProfile().id == restart.activeProfile().id)
            << " originalDb=" << fs::exists(paths.scoresDb) << " " << valid.message << std::endl;
}

void sparseDatabase(const fs::path &root) {
  PlayerProfileManager manager(root);
  check(manager.Initialize().ok(), "sparse profile");
  const auto paths = manager.activePaths();
  Database(paths.scoresDb).exec("PRAGMA wal_checkpoint(TRUNCATE)");
  const auto original = fs::file_size(paths.scoresDb);
  for (auto size : {std::uintmax_t(512) * 1024 * 1024, original}) {
    fs::resize_file(paths.scoresDb, size);
    std::string error;
    PlayerProfileManager restarted(root);
    bool ready = restarted.Initialize().ok();
    bool runtime = false, failed = false;
    bool readable = sqliteIntegrityCheck(paths.scoresDb, error);
    ScoreRepository repo(paths.scoresDb);
    int code = application_startup::execute(ready, {
        .initializeDatabases = [&] {
          return app_database_initializer::DatabaseInitializationStatus{
              .chart=true, .score=repo.EnsureSchema(), .replay=true, .music=true};
        },
        .reportFatal = [&](const auto &result) { failed = !result.ok(); },
        .runReadyApplication = [&] { runtime = true; }});
    std::cout << "size=" << size << " profile=" << ready << " integrity=" << readable
              << " exit=" << code << " failed=" << failed << " ready=" << runtime << std::endl;
  }
}

void applicationPreferences(const fs::path &root) {
  const auto path = applicationUiStatePath(root);
  ApplicationUiState original;
  original.language = "ko";
  original.reminders.daily = true;
  original.newcomerTutorialCompleted = true;
  original.bundledDifficultyTablesRevision = 2;
  original.onlineDifficultyTablesRevision = 2;
  std::string error;
  check(ApplicationUiStateStore::SaveAtomic(path, original, error), error);
  Json source = Json::parse(readFile(path));
  for (bool missingObject : {true, false}) {
    Json sample = source;
    if (missingObject) sample.erase("musicSelectToolbar");
    else sample["musicSelectToolbar"].erase("x");
    std::ofstream(path) << sample << '\n';
    auto loaded = ApplicationUiStateStore::Load(path);
    check(ApplicationUiStateStore::SaveAtomic(path, loaded.state, error), error);
    auto saved = ApplicationUiStateStore::Load(path);
    std::cout << "missingToolbar=" << missingObject << " status=" << int(loaded.status)
              << " language=" << saved.state.language << " daily=" << saved.state.reminders.daily
              << " tutorial=" << saved.state.newcomerTutorialCompleted << " revision="
              << saved.state.bundledDifficultyTablesRevision << std::endl;
  }
}

void practiceCatalog(const fs::path &root) {
  PlayerProfileManager manager(root);
  check(manager.Initialize().ok(), "catalog");
  auto dir = manager.activePaths().practiceDirectory;
  std::string error;
  std::string original(64, 'a');
  practice::Configuration config{.chartSha256=original, .endMicros=60'000'000};
  check(practice::PresetStore(dir).saveLastUsed(original, config, error), error);
  const auto sample = readFile(dir / (original + ".json"));
  int count = 1;
  for (int n : {1, 100, 500}) {
    for (; count < n; ++count) {
      char hash[65];
      std::snprintf(hash, sizeof hash, "%064x", count);
      auto copy = sample;
      for (auto pos = copy.find(original); pos != std::string::npos; pos = copy.find(original))
        copy.replace(pos, original.size(), hash);
      std::ofstream(dir / (std::string(hash) + ".json")) << copy;
    }
    std::array<double, 3> timings{};
    for (auto &ms : timings) {
      auto start = Clock::now();
      PlayerProfileManager restarted(root);
      check(restarted.Initialize().ok() && restarted.activeProfile().id == manager.activeProfile().id,
            "catalog restart");
      ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    }
    std::ranges::sort(timings);
    std::cout << "practiceEntries=" << n << " initializeMedianMs=" << timings[1] << std::endl;
  }
}

void stagingSweep(const fs::path &root) {
  namespace staging = profile_export_staging;
  fs::create_directories(root);
  staging::Request request{.temporaryRoot=root, .managedApplicationRoot=Utils::GetDocumentsPath()};
  for (int count : {1, 100, 500}) {
    for (int i = 0; i < count; ++i) {
      char name[33];
      std::snprintf(name, sizeof name, "%032x", i + 1);
      const auto dir = staging::RootUnder(root) / name;
      fs::create_directories(dir / "export.work" / "replay");
      fs::permissions(dir, fs::perms::owner_all, fs::perm_options::replace);
      std::ofstream(dir / ".lease").close();
      fs::permissions(dir / ".lease", fs::perms::owner_read | fs::perms::owner_write,
                      fs::perm_options::replace);
      std::ofstream(dir / "export.work" / "replay" / "old.brd") << "synthetic";
      fs::last_write_time(dir, fs::file_time_type::clock::now() - std::chrono::hours(48));
    }
    auto start = Clock::now();
    auto result = staging::Sweep(request);
    check(result.ok(), result.errorMessage);
    std::cout << "stale=" << count << " swept=" << result.staleDirectoriesRemoved
              << " ms=" << std::chrono::duration<double, std::milli>(Clock::now()-start).count()
              << std::endl;
  }
}

int main() {
  const auto dir = fs::current_path() / "synthetic-profiles";
  check(fs::create_directory(dir), "use a clean temporary directory");
  fs::current_path(dir);
  check(setenv("HOME", dir.c_str(), 1) == 0 && setenv("TMPDIR", dir.c_str(), 1) == 0, "environment");
  check(Utils::GetDocumentsPath("db").parent_path().parent_path() == dir, "isolated documents");
  check(sqlite3_auto_extension(reinterpret_cast<void (*)()>(observe)) == SQLITE_OK, "trace");
  deferred(Utils::GetDocumentsPath());
  largePreset(dir / "practice");
  sparseDatabase(dir / "sparse");
  applicationPreferences(dir / "preferences");
  practiceCatalog(dir / "catalog");
  stagingSweep(dir / "staging");
}
