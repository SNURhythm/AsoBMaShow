#include "storage/StorageOptimizer.h"
#include "storage/StorageMeasurement.h"
#include "storage/StorageMeasurementState.h"
#include "storage/StorageArchiveTransaction.h"
#include "StorageTestSupport.h"
#include "ArchiveRAII.h"
#include <archive_entry.h>
#include <iostream>

namespace fs = std::filesystem;
using namespace storage_management;
using storage_test::TempDirectory;
using storage_test::require;

void makeArchive(const fs::path &path, int unrelated) {
  auto writer = makeArchiveWriteHandle();
  require((path.extension() == ".tar" ? archive_write_set_format_ustar(writer.get()) :
      archive_write_set_format_zip(writer.get())) == ARCHIVE_OK, "format");
  require(archive_write_open_filename(writer.get(), path.string().c_str()) == ARCHIVE_OK, "open");
  auto add = [&](const std::string &name, const std::string &payload) {
    auto *entry = archive_entry_new();
    archive_entry_set_pathname(entry, name.c_str());
    archive_entry_set_filetype(entry, AE_IFREG);
    archive_entry_set_perm(entry, 0644);
    archive_entry_set_size(entry, payload.size());
    require(archive_write_header(writer.get(), entry) == ARCHIVE_OK &&
        archive_write_data(writer.get(), payload.data(), payload.size()) == static_cast<la_ssize_t>(payload.size()), "entry");
    archive_entry_free(entry);
  };
  for (int i = 0; i < unrelated; ++i) add("other/info-" + std::to_string(i) + ".txt", "other");
  add("song/chart.bms", "#TITLE B\n");
  add("song/video.mpg", std::string(1024, 'x'));
  require(archive_write_close(writer.get()) == ARCHIVE_OK, "close");
}

void measurements(std::string ext, bool local) {
  TempDirectory temp;
  temp.write("songs/chart.bms", "#TITLE A\n");
  if (local) temp.write("songs/video.mpg", "local");
  const auto folder = temp.root / "songs";
  const auto archive = folder / ("library." + ext);
  makeArchive(archive, 0);
  InventoryRequest request{.groups = {{"parent", folder}, {"child", archive / "song", false, false, StorageSourceKind::Archive}},
      .policy = {.bga = BgaAction::Delete}, .scanScratchRoot = temp.root / "scratch"};
  const auto baseline = MeasureStorageGroups(request);
  StorageMeasurementRows rows;
  for (const auto &row : baseline.groups) rows.emplace(row.groupId, row);
  auto before = fs::file_size(archive);
  auto deps = DefaultOptimizerDependencies(MakeStoragePlatformPaths(temp.root / "private", {folder}));
  deps.probeCodecs = [] { return StorageCodecCapabilities{}; };
  OptimizationRequest optimize{.inventory = request, .policy = request.policy,
      .preflight = BuildStoragePreflight(request), .measurementBaselines = baseline.groups};
  const auto report = StorageOptimizer(deps).Run(std::move(optimize));
  require(report.deleted == (local ? 2 : 1), "all movies deleted");
  const auto refresh = ApplyStorageReportMeasurements(rows, request.groups, report);
  const auto actual = MeasureStorageGroups(request);
  auto size = [](const auto &row) { return row.totalBytes ? std::to_string(*row.totalBytes) : "unknown"; };
  std::cout << ext << " local=" << local << " archive_shrink=" << before - fs::file_size(archive)
            << " parent_before=" << size(baseline.groups[0]) << " cached=" << size(rows.at("parent"))
            << " measured=" << size(actual.groups[0]) << " refresh=" << refresh.contains("parent")
            << " child_cached=" << size(rows.at("child")) << " child_measured=" << size(actual.groups[1]) << '\n';
}

void progress(int count) {
  TempDirectory temp;
  const auto zip = temp.root / "library.zip";
  makeArchive(zip, count);
  InventoryRequest request{.groups = {{"child", zip / "song", false, false, StorageSourceKind::Archive}},
      .policy = {.bga = BgaAction::Delete}, .scanScratchRoot = temp.root / "scratch"};
  const auto review = BuildStoragePreflight(request);
  require(review.eligibleCount == 1, "one video");
  int notifications = 0, other = 0;
  auto paths = MakeStoragePlatformPaths(temp.root / "private", {temp.root});
  const auto report = UpdateStorageArchive(review.archives.front(), request.policy, paths, {}, {},
      [&](const StorageProgress &state) {
        ++notifications;
        if (state.currentPath.parent_path() == zip / "other") ++other;
      });
  require(report.deleted == 1, "single video deleted");
  std::cout << "extra_names=" << count << " candidate=1 archive_callbacks=" << notifications << " unrelated=" << other << '\n';
}

int main() {
  for (auto ext : {"zip", "tar"}) for (bool local : {false, true}) measurements(ext, local);
  for (auto count : {0, 100, 1000}) progress(count);
}
