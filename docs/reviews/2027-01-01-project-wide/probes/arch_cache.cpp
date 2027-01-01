#include "ArchiveFile.h"
#include "ArchiveRAII.h"
#include "StorageTestSupport.h"
#include "library/ChartReadme.h"
#include <archive_entry.h>
#include <algorithm>
#include <array>
#include <ctime>
#include <future>
#include <iostream>

namespace fs = std::filesystem;
using namespace archive_file;
using storage_test::TempDirectory;
using storage_test::require;
using namespace std::chrono_literals;

void makeZip(const fs::path &path, int extra) {
  auto writer = makeArchiveWriteHandle();
  require(archive_write_set_format_zip(writer.get()) == ARCHIVE_OK && archive_write_zip_set_compression_store(writer.get()) == ARCHIVE_OK, "format");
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
  add("song/chart.bms", "#TITLE Song\n");
  add("song/notes.txt", "Song notes");
  for (int i = 0; i < extra; ++i) add("library-" + std::to_string(i/100) + "/data-" + std::to_string(i) + ".txt", "music");
  require(archive_write_close(writer.get()) == ARCHIVE_OK, "close");
}

void cancelFirst(const fs::path &archive, bool cancel) {
  makeZip(archive, 10);
  std::promise<void> ownerReady, joined;
  auto ownerAtCheckpoint = ownerReady.get_future();
  auto otherReaderWaiting = joined.get_future();
  std::string ownerError, otherError;
  auto owner = std::async(std::launch::async, [&] {
    bool first = true;
    return indexedEntries(archive, &ownerError, [&] {
      if (first) {
        first = false;
        ownerReady.set_value();
        require(otherReaderWaiting.wait_for(10s) == std::future_status::ready, "second reader joined");
      }
      return !cancel;
    });
  });
  require(ownerAtCheckpoint.wait_for(10s) == std::future_status::ready, "builder began");
  bool first = true;
  const auto other = indexedEntries(archive, &otherError, [&] {
    if (first) { first = false; joined.set_value(); }
    return true;
  });
  const bool ownerSuccess = bool(owner.get());
  const auto retry = indexedEntries(archive);
  std::cout << "owner_cancel=" << cancel << " owner_success=" << ownerSuccess << " waiter_success=" << bool(other)
            << " waiter_failed_to_index=" << otherError.starts_with("Failed to index archive:") << " retry=" << bool(retry) << '\n';
}

int diskLoads() {
  auto logs = debugLogLines();
  return std::count_if(logs.begin(), logs.end(), [](const auto &s) { return s.find("Loaded archive index from disk cache:") != std::string::npos; });
}

void readme(const fs::path &path, int count) {
  makeZip(path, count);
  require(visitIndexEntries(path, [](const auto &) { return true; }), "cache");
  const auto before = diskLoads();
  auto t = std::clock();
  const auto docs = chart_readme::list(path / "song/chart.bms");
  require(docs.paths.size() == 1, "one document");
  const auto discoverTime = 1000.0 * (std::clock() - t) / CLOCKS_PER_SEC;
  const auto mid = diskLoads();
  t = std::clock();
  require(chart_readme::read(docs.paths.front()).text == "Song notes", "document contents");
  const auto readTime = 1000.0 * (std::clock() - t) / CLOCKS_PER_SEC;
  const auto after = diskLoads();
  std::array<double, 7> times;
  for (auto &time : times) {
    t = std::clock();
    require(chart_readme::list(path / "song/chart.bms").paths == docs.paths, "same document");
    time = 1000.0 * (std::clock() - t) / CLOCKS_PER_SEC;
  }
  std::sort(times.begin(), times.end());
  std::cout << "other_files=" << count << " list_cpu_ms=" << discoverTime << " read_cpu_ms=" << readTime
            << " list_restores=" << mid-before << " read_restores=" << after-mid << " warm_list_cpu_ms=" << times[3] << '\n';
}

int main() {
  TempDirectory temp;
  setArchiveIndexCacheDirectory(temp.root / "indexes");
  cancelFirst(temp.root / "control.zip", false);
  cancelFirst(temp.root / "cancelled.zip", true);
  for (int n : {1000, 4000, 16000}) readme(temp.root / (std::to_string(n) + ".zip"), n);
}
