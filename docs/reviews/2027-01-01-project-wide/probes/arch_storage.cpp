#include "storage/StorageOptimizer.h"
#include "storage/StorageArchiveMeasurement.h"
#include "storage/StorageArchiveTransaction.h"
#include "StorageTestSupport.h"
#include "ArchiveFile.h"
#include "ArchiveRAII.h"
#include <archive_entry.h>
#include <iostream>
#include <atomic>

namespace fs = std::filesystem;
using namespace storage_management;
using storage_test::TempDirectory;
using storage_test::require;

void localDelete(size_t mib, std::string edit) {
  TempDirectory temp;
  const auto root = temp.root / "songs", media = root / "movie.mp4", chart = root / "chart.bms";
  temp.write("songs/chart.bms", "#TITLE A\n");
  temp.write("songs/movie.mp4", "a");
  fs::resize_file(media, mib * 1024 * 1024);
  OptimizationRequest request;
  request.inventory.groups = {{"song", root}};
  request.inventory.policy.bga = request.policy.bga = BgaAction::Delete;
  request.preflight = BuildStoragePreflight(request.inventory);
  require(request.preflight->eligibleCount == 1, "one movie");
  if (edit != "none") {
    const auto target = edit == "chart" ? chart : media;
    std::string error;
    const auto before = ReadFileIdentity(target, error);
    const auto stamp = ReadStorageChartChangeStamp(target, error);
    std::fstream(target, std::ios::binary | std::ios::in | std::ios::out).put('x');
    if (edit != "mtime") fs::last_write_time(target, before->modified);
    std::cout << "same_identity=" << (before == ReadFileIdentity(target, error))
              << " ctime_changed=" << (stamp != ReadStorageChartChangeStamp(target, error)) << ' ';
  }
  auto deps = DefaultOptimizerDependencies(MakeStoragePlatformPaths(temp.root / "private", {root}));
  deps.probeCodecs = [] { return StorageCodecCapabilities{}; };
  std::atomic<size_t> checks = 0;
  const auto t0 = std::chrono::steady_clock::now();
  const auto report = StorageOptimizer(deps).Run(std::move(request), [&] { ++checks; return true; });
  const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  std::cout << "edit=" << edit << " MiB=" << mib << " deleted=" << report.deleted << " skipped=" << report.skipped
            << " failed=" << report.failed << " exists=" << fs::exists(media) << " checkpoints=" << checks << " ms=" << ms << '\n';
}

void writeArchive(const fs::path &path, const std::vector<std::pair<std::string, std::string>> &files) {
  auto writer = makeArchiveWriteHandle();
  require((path.extension() == ".tar" ? archive_write_set_format_ustar(writer.get()) : archive_write_set_format_zip(writer.get())) == ARCHIVE_OK,
          "archive type");
  require(archive_write_open_filename(writer.get(), path.string().c_str()) == ARCHIVE_OK, "archive open");
  for (const auto &[name, contents] : files) {
    auto *entry = archive_entry_new();
    archive_entry_set_pathname(entry, name.c_str());
    archive_entry_set_filetype(entry, AE_IFREG);
    archive_entry_set_perm(entry, 0644);
    archive_entry_set_size(entry, contents.size());
    require(archive_write_header(writer.get(), entry) == ARCHIVE_OK &&
            archive_write_data(writer.get(), contents.data(), contents.size()) == static_cast<la_ssize_t>(contents.size()), "entry");
    archive_entry_free(entry);
  }
  require(archive_write_close(writer.get()) == ARCHIVE_OK, "archive close");
}

void sameName(const std::string &extension, bool includeFolder) {
  TempDirectory temp;
  const auto path = temp.root / ("library." + extension);
  const auto paths = MakeStoragePlatformPaths(temp.root / "private", {temp.root});
  std::vector<std::pair<std::string, std::string>> files{{"song.mp4", "outside video"}, {"other/chart.bms", "#TITLE B\n"}};
  if (includeFolder) files.emplace_back("song.mp4/chart.bms", "#TITLE A\n");
  writeArchive(path, files);
  InventoryRequest req{.groups = {{"song", path / "song.mp4", false, false, StorageSourceKind::Archive}},
      .policy = {.bga = BgaAction::Delete}, .scanScratchRoot = paths.scanRoot};
  auto measured = MeasureArchiveGroups(path, req.groups, {}, nullptr);
  const auto review = BuildStoragePreflight(req);
  std::cout << extension << " folder=" << includeFolder << " measured=" << (measured.front().totalBytes ? std::to_string(*measured.front().totalBytes) : "absent")
            << " reviewed=" << review.totalBytes.value_or(0) << " eligible=" << review.eligibleCount << " ";
  if (review.archives.empty()) { std::cout << "unsupported " << review.groups.front().reason.detail << '\n'; return; }
  const auto report = UpdateStorageArchive(review.archives.front(), req.policy, paths, {});
  std::cout << "deleted=" << report.deleted << " failed=" << report.failed << " retained=";
  std::vector<archive_file::Entry> entries;
  require(archive_file::listEntries(path, entries), "read result");
  for (const auto &entry : entries) std::cout << entry.path << ' ';
  std::cout << '\n';
}

void archiveRoot(const std::string &extension) {
  TempDirectory temp;
  const auto path = temp.root / ("library." + extension);
  writeArchive(path, {{"chart.bms", "#TITLE A\n"}, {"movie.mpg", "video"}});
  for (auto source : {StorageSourceKind::Local, StorageSourceKind::Archive}) {
    InventoryRequest request{.groups = {{"song", path, source == StorageSourceKind::Local, false, source}},
        .policy = {.bga = BgaAction::Delete}, .scanScratchRoot = temp.root / "scratch"};
    auto result = BuildStoragePreflight(request);
    std::cout << extension << " folderVirtual=" << archive_file::isVirtualPath(path)
              << " chartVirtual=" << archive_file::isVirtualPath(path / "chart.bms")
              << " local=" << (source == StorageSourceKind::Local)
              << " eligible=" << result.eligibleCount << " reason=" << result.groups.front().reason.detail << '\n';
  }
}

int main() {
  for (auto format : {"zip", "tar"}) archiveRoot(format);
  for (auto mib : {1, 16, 64}) localDelete(mib, "none");
  for (auto edit : {"chart", "media", "mtime"}) localDelete(1, edit);
  for (auto format : {"zip", "tar"}) for (auto present : {true, false}) sameName(format, present);
}
