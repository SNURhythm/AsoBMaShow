#include "storage/StorageOptimizer.h"
#include "storage/StorageArchiveMeasurement.h"
#include "StorageTestSupport.h"
#include "ArchiveFile.h"
#include "ArchiveRAII.h"
#include <archive_entry.h>
#include <algorithm>
#include <array>
#include <ctime>
#include <iostream>

namespace fs = std::filesystem;
using namespace storage_management;
using storage_test::TempDirectory;
using storage_test::require;

void review(int groups) {
  TempDirectory temp;
  auto source = temp.root / "songs";
  fs::create_directory(source);
  auto zip = source / "library.zip";
  InventoryRequest request{.policy = {.bga = BgaAction::Delete}};
  request.scanAccessRoot = temp.root / "private";
  request.scanScratchRoot = request.scanAccessRoot / "scratch";
  fs::create_directories(request.scanScratchRoot);
  auto writer = makeArchiveWriteHandle();
  require(archive_write_set_format_zip(writer.get()) == ARCHIVE_OK, "type");
  require(archive_write_open_filename(writer.get(), zip.string().c_str()) == ARCHIVE_OK, "open");
  for (int i = 0; i < groups; ++i) {
    const auto song = "song-" + std::to_string(i);
    request.groups.push_back({song, zip / song, false, false, StorageSourceKind::Archive});
    for (const auto name : {song + "/chart.bms", song + "/video.mpg"}) {
      auto *entry = archive_entry_new();
      archive_entry_set_pathname(entry, name.c_str());
      archive_entry_set_filetype(entry, AE_IFREG);
      archive_entry_set_perm(entry, 0644);
      archive_entry_set_size(entry, 9);
      require(archive_write_header(writer.get(), entry) == ARCHIVE_OK &&
          archive_write_data(writer.get(), "#TITLE A\n", 9) == 9, "member");
      archive_entry_free(entry);
    }
  }
  require(archive_write_close(writer.get()) == ARCHIVE_OK, "close");
  require(archive_file::indexedEntries(zip) != nullptr, "warm index");
  for (int roots : {1, 20, 100}) {
    request.pathAccessRoots = {source};
    for (int i = 1; i < roots; ++i) {
      auto extra = temp.root / ("misc-" + std::to_string(i));
      fs::create_directory(extra);
      request.pathAccessRoots.push_back(extra);
    }
    std::array<double, 3> ticks;
    for (auto &ms : ticks) {
      StorageScanMetrics metrics;
      const auto t = std::clock();
      const auto result = BuildStoragePreflight(request, {}, &metrics);
      ms = 1000.0 * (std::clock() - t) / CLOCKS_PER_SEC;
      require(result.complete && result.eligibleCount == groups && result.totalBytes == groups * 18, "coverage");
      require(metrics.archiveIndexVisits == 1 && metrics.archiveEntries == groups * 2, "index visit");
    }
    std::sort(ticks.begin(), ticks.end());
    const auto t = std::clock();
    auto stopped = BuildStoragePreflight(request, [] { return false; });
    require(stopped.cancelled, "cancelled");
    const auto cancelMs = 1000.0 * (std::clock() - t) / CLOCKS_PER_SEC;
    std::cout << "groups=" << groups << " roots=" << roots << " cpu_ms=" << ticks[1] << " cancelled_cpu_ms=" << cancelMs << '\n';
  }
  InventoryRequest missing{.groups = {{"gone", zip / "gone", false, false, StorageSourceKind::Archive}},
      .policy = request.policy, .scanScratchRoot = request.scanScratchRoot};
  const auto measurement = MeasureArchiveGroups(zip, missing.groups, {}, nullptr);
  const auto review = BuildStoragePreflight(missing);
  std::cout << "absent measured=" << measurement.front().totalBytes.has_value() << " reviewed="
            << review.groups.front().totalBytes.has_value() << " reason_none="
            << (review.groups.front().reason.code == StorageReason::None) << '\n';
}

void directory(int count) {
  TempDirectory temp;
  auto source = temp.root / "songs";
  temp.write("songs/chart.bms", "#TITLE A\n");
  for (int i = 0; i < count; ++i) temp.write("songs/video-" + std::to_string(i) + ".mpg", "x");
  OptimizationRequest request;
  request.inventory.groups = {{"song", source}};
  request.inventory.policy.bga = request.policy.bga = BgaAction::Delete;
  request.preflight = BuildStoragePreflight(request.inventory);
  require(request.preflight->eligibleCount == count, "one directory");
  auto deps = DefaultOptimizerDependencies(MakeStoragePlatformPaths(temp.root / "private", {source}));
  StorageEvidenceMetrics metrics;
  deps.evidenceMetrics = &metrics;
  deps.probeCodecs = [] { return StorageCodecCapabilities{}; };
  const auto report = StorageOptimizer(deps).Run(std::move(request));
  require(report.deleted == count, "all deleted");
  std::cout << "deleted=" << count << " enumerations=" << metrics.membershipEnumerations
            << " entries=" << metrics.membershipEntries << " charts=" << metrics.chartChecks << '\n';
}

int main() {
  for (int groups : {50, 200}) review(groups);
  for (int count : {10, 50, 100}) directory(count);
}
