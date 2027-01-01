#include "ArchiveFile.h"
#include "ArchiveRAII.h"
#include "StorageTestSupport.h"
#include <archive_entry.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <iostream>
#include <thread>

namespace fs = std::filesystem;
using namespace archive_file;
using storage_test::TempDirectory;
using storage_test::require;
using Clock = std::chrono::steady_clock;

void makeZip(const fs::path &path, int count) {
  auto writer = makeArchiveWriteHandle();
  require(archive_write_set_format_zip(writer.get()) == ARCHIVE_OK && archive_write_zip_set_compression_store(writer.get()) == ARCHIVE_OK, "format");
  require(archive_write_open_filename(writer.get(), path.string().c_str()) == ARCHIVE_OK, "open");
  for (int i = 0; i < count; ++i) {
    const auto name = i == 0 ? std::string("song-0/cover.wav") :
        "song-" + std::to_string(i / 100) + "/sample-" + std::to_string(i) + ".wav";
    auto *entry = archive_entry_new();
    archive_entry_set_pathname(entry, name.c_str());
    archive_entry_set_filetype(entry, AE_IFREG);
    archive_entry_set_perm(entry, 0644);
    archive_entry_set_size(entry, 4);
    require(archive_write_header(writer.get(), entry) == ARCHIVE_OK && archive_write_data(writer.get(), "RIFF", 4) == 4, "entry");
    archive_entry_free(entry);
  }
  require(archive_write_close(writer.get()) == ARCHIVE_OK, "close");
}

double elapsed(Clock::time_point start) {
  return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

double medianMs(auto op) {
  std::array<double, 9> times;
  for (auto &time : times) {
    const auto t = Clock::now();
    op();
    time = elapsed(t);
  }
  std::sort(times.begin(), times.end());
  return times[times.size() / 2];
}

int diskLoads() {
  auto logs = debugLogLines();
  return std::count_if(logs.begin(), logs.end(), [](const auto &s) { return s.find("Loaded archive index from disk cache:") != std::string::npos; });
}

void prepareOnDisk(const fs::path &path, int count) {
  makeZip(path, count);
  int visited = 0;
  require(visitIndexEntries(path, [&](const Entry &entry) { ++visited; return true; }) && visited == count, "persist index");
}

void concurrent(const fs::path &path) {
  constexpr int n = 4;
  std::array<std::shared_ptr<const std::vector<Entry>>, n> values;
  std::atomic<int> ready = 0;
  std::array<std::thread, n> threads;
  const auto before = diskLoads();
  for (int i = 0; i < n; ++i) threads[i] = std::thread([&, i] {
    ++ready;
    while (ready.load() < n) std::this_thread::yield();
    values[i] = indexedEntries(path);
  });
  for (auto &thread : threads) thread.join();
  require(values.front() && std::all_of(values.begin(), values.end(), [&](const auto &v) { return v == values.front(); }), "shared result");
  std::cout << "readers=" << n << " disk_loads=" << diskLoads() - before << " shared=1\n";
}

void lookup(const fs::path &path, int count) {
  prepareOnDisk(path, count);
  int paused = 0;
  const auto before = diskLoads();
  const auto t = Clock::now();
  auto entries = indexedEntries(path, nullptr, [&] { ++paused; return false; });
  std::cout << "entries=" << count << " restore_ms=" << elapsed(t) << " returned=" << bool(entries)
            << " pause_calls=" << paused << " disk_loads=" << diskLoads() - before << '\n';
  std::vector<std::optional<fs::path>> resolved;
  auto resolve = [&] {
    require(resolveArchiveEntriesWithExtensions(path, {"stage.png"}, {}, resolved) && !resolved.at(0), "resolve missing");
  };
  resolve();
  std::vector<unsigned char> bytes;
  std::string error;
  auto miss = [&](const char *name, std::string *message) {
    require(!readFileBounded(path / name, bytes, 1024, message), "missing");
  };
  std::cout << "resolve_ms=" << medianMs(resolve)
            << " root_ms=" << medianMs([&] { miss("stage.png", &error); }) << " root_bytes=" << error.size()
            << " null_ms=" << medianMs([&] { miss("stage.png", nullptr); })
            << " song_ms=" << medianMs([&] { miss("song-0/stage.png", &error); }) << " song_bytes=" << error.size() << '\n';
  bool found = readFileBounded(path / "song-0/cover.png", bytes, 1024, &error);
  std::cout << "cover.png read=" << found << " bytes=" << std::string(bytes.begin(), bytes.end()) << '\n';
}

int main() {
  TempDirectory temp;
  setArchiveIndexCacheDirectory(temp.root / "indexes");
  for (auto n : {1000, 4000, 16000}) lookup(temp.root / (std::to_string(n) + ".zip"), n);
  auto path = temp.root / "concurrent.zip";
  prepareOnDisk(path, 16000);
  concurrent(path);
  concurrent(path);
  auto fresh = temp.root / "fresh.zip";
  makeZip(fresh, 1000);
  int paused = 0;
  auto entries = indexedEntries(fresh, nullptr, [&] { ++paused; return false; });
  std::cout << "fresh returned=" << bool(entries) << " pause_calls=" << paused << '\n';
}
