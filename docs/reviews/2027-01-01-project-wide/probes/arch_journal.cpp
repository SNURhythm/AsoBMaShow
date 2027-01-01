#include "storage/StorageOptimizer.h"
#include "storage/StorageArchiveTransaction.h"
#include "StorageTestSupport.h"
#include "ArchiveRAII.h"
#include "sqlite3.h"
#include <archive_entry.h>
#include <iostream>

namespace fs = std::filesystem;
using namespace storage_management;
using storage_test::TempDirectory;
using storage_test::require;

namespace {
bool initializing = false;
int schemaCommits = 0, manifestCommits = 0;
int observe(sqlite3 *db, char **, const sqlite3_api_routines *) {
  const auto *path = sqlite3_db_filename(db, "main");
  if (!path || !std::string_view(path).ends_with("/manifest.sqlite")) return SQLITE_OK;
  sqlite3_trace_v2(db, SQLITE_TRACE_STMT, [](unsigned, void *, void *, void *text) {
    const std::string_view statement(static_cast<const char *>(text));
    if (statement.starts_with("CREATE TABLE control(")) initializing = true;
    if (statement.starts_with("BEGIN IMMEDIATE")) initializing = false;
    return 0;
  }, nullptr);
  sqlite3_commit_hook(db, [](void *) {
    ++manifestCommits;
    if (initializing) ++schemaCommits;
    return 0;
  }, nullptr);
  return SQLITE_OK;
}

void observeUpdate(const std::string &ext) {
  TempDirectory temp;
  const auto path = temp.root / ("library." + ext);
  auto writer = makeArchiveWriteHandle();
  require((ext == "tar" ? archive_write_set_format_ustar(writer.get()) : archive_write_set_format_zip(writer.get())) == ARCHIVE_OK, "format");
  require(archive_write_open_filename(writer.get(), path.string().c_str()) == ARCHIVE_OK, "open");
  for (const auto *name : {"song/chart.bms", "song/video.mpg"}) {
    auto *entry = archive_entry_new();
    archive_entry_set_pathname(entry, name);
    archive_entry_set_filetype(entry, AE_IFREG);
    archive_entry_set_perm(entry, 0644);
    archive_entry_set_size(entry, 9);
    require(archive_write_header(writer.get(), entry) == ARCHIVE_OK &&
        archive_write_data(writer.get(), "#TITLE A\n", 9) == 9, "entry");
    archive_entry_free(entry);
  }
  require(archive_write_close(writer.get()) == ARCHIVE_OK, "close");
  InventoryRequest request{.groups = {{"song", path / "song", false, false, StorageSourceKind::Archive}},
      .policy = {.bga = BgaAction::Delete}, .scanScratchRoot = temp.root / "scratch"};
  const auto review = BuildStoragePreflight(request);
  require(review.eligibleCount == 1, "candidate");
  StorageArchiveMetrics metrics;
  int beforeReady = 0;
  StorageArchiveDependencies deps;
  deps.metrics = &metrics;
  deps.faultPoint = [&](std::string_view point) {
    if (point == "archive-ready") beforeReady = manifestCommits;
  };
  const auto paths = MakeStoragePlatformPaths(temp.root / "private", {temp.root});
  schemaCommits = manifestCommits = 0;
  const auto observer = reinterpret_cast<void (*)()>(observe);
  require(sqlite3_auto_extension(observer) == SQLITE_OK, "register observation");
  const auto report = UpdateStorageArchive(review.archives.front(), request.policy, paths, deps);
  sqlite3_cancel_auto_extension(observer);
  require(report.deleted == 1 && !report.failed, "update");
  std::cout << ext << " init_commits=" << schemaCommits << " through_ready=" << beforeReady
            << " total_commits=" << manifestCommits << " durable_batches=" << metrics.durableBatches << '\n';
}
}
int main() {
  for (const auto *ext : {"zip", "tar"}) observeUpdate(ext);
}
