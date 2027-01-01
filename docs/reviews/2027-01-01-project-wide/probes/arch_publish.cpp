#include "storage/StorageInventoryTask.h"
#include "StorageTestSupport.h"
#include "ArchiveRAII.h"
#include <archive_entry.h>
#include <atomic>
#include <future>
#include <iostream>

namespace fs = std::filesystem;
using namespace storage_management;
using storage_test::TempDirectory;
using storage_test::require;

int main() {
  TempDirectory temp;
  auto zip = temp.root / "library.zip";
  InventoryRequest request;
  request.scanScratchRoot = temp.root / "scratch";
  auto writer = makeArchiveWriteHandle();
  require(archive_write_set_format_zip(writer.get()) == ARCHIVE_OK, "type");
  require(archive_write_open_filename(writer.get(), zip.string().c_str()) == ARCHIVE_OK, "open");
  for (int i = 0; i < 200; ++i) {
    const auto song = "song-" + std::to_string(i);
    request.groups.push_back({song, zip / song, false, false, StorageSourceKind::Archive});
    auto *entry = archive_entry_new();
    archive_entry_set_pathname(entry, (song + "/chart.bms").c_str());
    archive_entry_set_filetype(entry, AE_IFREG);
    archive_entry_set_perm(entry, 0644);
    archive_entry_set_size(entry, 9);
    require(archive_write_header(writer.get(), entry) == ARCHIVE_OK &&
        archive_write_data(writer.get(), "#TITLE A\n", 9) == 9, "member");
    archive_entry_free(entry);
  }
  require(archive_write_close(writer.get()) == ARCHIVE_OK, "close");
  // Pause the notification only so the consumer can drain the first set of rows.
  std::promise<void> announced, consumed;
  auto ready = announced.get_future();
  auto drained = consumed.get_future();
  std::atomic_int wakes = 0;
  StorageInventoryTask task({.wake = [&] {
    if (++wakes == 1) {
      announced.set_value();
      drained.wait_for(std::chrono::seconds(5));
    }
  }});
  task.StartMeasurements(request);
  const auto timeout = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  require(ready.wait_until(timeout) == std::future_status::ready, "measurement callback");
  const auto first = task.TakeMeasurements();
  consumed.set_value();
  std::optional<StorageInventoryTaskResult> done;
  while (!(done = task.TakeResult()) && std::chrono::steady_clock::now() < timeout) std::this_thread::yield();
  require(done && done->complete, "measurement finished");
  const auto second = task.TakeMeasurements();
  size_t same = 0;
  for (size_t i = 0; i < std::min(first.size(), second.size()); ++i)
    if (first[i].groupId == second[i].groupId && first[i].totalBytes == second[i].totalBytes &&
        first[i].generation == second[i].generation && first[i].sourceIdentity == second[i].sourceIdentity) ++same;
  std::cout << "published=" << first.size() << " completion=" << second.size() << " duplicates=" << same << '\n';
}
