// Run in a fresh temporary working directory with at least 512 MiB free.
#include "AtomicFile.h"
#include "PlayerProfileManager.h"
#include "ProfileArchive.h"
#include "RAII.h"
#include "Utils.h"
#include "practice/PracticePresetStore.h"
#include "repositories/ScoreRepository.h"
#include "repositories/SqliteRAII.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;

void require(bool ok, const std::string &what) {
  if (!ok) throw std::runtime_error(what);
}

void measurePreflight(const fs::path &path, bool allocate) {
  sqlite3 *db = nullptr;
  require(sqlite3_open(path.c_str(), &db) == SQLITE_OK, "score fixture");
  require(sqlite3_exec(db, "PRAGMA wal_checkpoint(TRUNCATE); PRAGMA journal_mode=DELETE;",
                       nullptr, nullptr, nullptr) == SQLITE_OK, "checkpoint");
  if (allocate) {
    require(sqlite3_exec(db, "BEGIN; CREATE TABLE audit_pages(bytes BLOB);"
        "INSERT INTO audit_pages VALUES(zeroblob(16777216));"
        "DROP TABLE audit_pages; COMMIT;", nullptr, nullptr, nullptr) == SQLITE_OK,
        "allocate free pages");
  }
  require(sqlite3_close(db) == SQLITE_OK && !fs::exists(path.string() + "-wal"), "close");
  std::array<double, 5> durations{};
  for (auto &ms : durations) {
    std::string error;
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    const auto version = preflightSqliteUserVersion(
        path, ScoreRepository::kCurrentSchemaVersion, error);
    ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    require(version == ScoreRepository::kCurrentSchemaVersion, error);
  }
  std::ranges::sort(durations);
  std::cout << "scoreBytes=" << fs::file_size(path)
            << " preflightMedianMs=" << durations[2] << std::endl;
}

void measureExport(PlayerProfileManager &manager, const fs::path &out, int practiceCount) {
  std::uintmax_t payload = 0;
  ProfileArchiveDependencies deps;
  deps.validation.declaredSizeAllowed = [&](auto name, auto member, auto total, auto bytes) {
    payload = total + bytes;
    return ProfileArchiveSizePolicy::additionAllowed(name, member, total, bytes);
  };
  deps.filesystem.durableRename = [&](const fs::path &from, const fs::path &to,
                                      std::string &error) {
    std::uintmax_t staged = 0, verified = 0, backup = 0, checksums = 0;
    for (const auto &entry : fs::recursive_directory_iterator(out.parent_path())) {
      if (!entry.is_regular_file() || entry.path() == from || entry.path() == out) continue;
      const auto size = entry.file_size();
      const auto relative = entry.path().lexically_relative(out.parent_path());
      if (relative.parent_path().empty()) backup += size;
      else if (relative.string().find("/verification/") != std::string::npos) verified += size;
      else {
        staged += size;
        if (entry.path().filename() == "checksums.sha256") checksums = size;
      }
    }
    const auto archive = fs::file_size(from);
    std::cout << "practiceCount=" << practiceCount << " staged=" << staged
              << " verification=" << verified << " archive=" << archive << " backup=" << backup
              << " extra=" << staged + verified + archive + backup << " payload=" << payload
              << " overhead=" << archive - payload << " checksums=" << checksums << std::endl;
    return atomic_file::renameDurably(from, to, error);
  };
  auto result = ProfileArchiveService(manager, deps).Export(manager.activeProfile().id, out);
  std::cout << "practiceCount=" << practiceCount << " exported=" << result.ok()
            << " " << result.message << std::endl;
}

int main() {
  const auto work = fs::current_path();
  const auto dir = work / "synthetic-export";
  require(fs::space(work).available >= (512ULL << 20), "512 MiB free space required");
  require(fs::create_directory(dir), "a new temporary directory is required");
  auto cleanup = makeScopeExit([&] {
    std::error_code error;
    fs::current_path(work, error);
    fs::remove_all(dir, error);
    if (error) std::cerr << error.message() << '\n';
  });
  fs::current_path(dir);
  require(setenv("HOME", dir.c_str(), 1) == 0 && setenv("TMPDIR", dir.c_str(), 1) == 0,
          "temporary home");
  const auto root = Utils::GetDocumentsPath("db").parent_path();
  require(root.parent_path() == dir, "temporary documents");
  PlayerProfileManager manager(root);
  require(manager.Initialize().ok(), "new profile");
  measurePreflight(manager.activePaths().scoresDb, false);
  measurePreflight(manager.activePaths().scoresDb, true);
  const auto out = dir / "export" / "player.zip";
  require(fs::create_directory(out.parent_path()), "export directory");
  measureExport(manager, out, 0);
  measureExport(manager, out, 0);

  const auto practiceDir = manager.activePaths().practiceDirectory;
  std::string error;
  const std::string original(64, 'a');
  practice::Configuration config{.chartSha256=original, .endMicros=60'000'000};
  require(practice::PresetStore(practiceDir).saveLastUsed(original, config, error), error);
  std::ifstream sampleFile(practiceDir / (original + ".json"));
  const std::string sample{std::istreambuf_iterator<char>(sampleFile), {}};
  require(!sample.empty(), "read sample");
  for (int index = 1; index <= 7228; ++index) {
    char hash[65];
    std::snprintf(hash, sizeof hash, "%064x", index);
    auto copy = sample;
    for (auto pos = copy.find(original); pos != std::string::npos; pos = copy.find(original))
      copy.replace(pos, original.size(), hash);
    std::ofstream file(practiceDir / (std::string(hash) + ".json"));
    file << copy;
    file.close();
    require(file.good(), "write practice file");
    if (index >= 7227) measureExport(manager, out, index + 1);
  }
}
