#include "../src/archive/ChartImageBatch.h"
#include "archive/MediaLookup.h"
#include "audio/ChartVisualAssetResolver.h"
#include "../src/ArchiveFile.h"
#include "../src/ArchiveRAII.h"
#include "../src/ArchiveSourceIdentity.h"
#include "../src/archive/ArchiveSourceAccess.h"
#include "../src/scene/play/GameplayBmsResourceAvailability.h"
#include "fixtures/archive/rar_fixtures.h"
#include "fixtures/archive/sevenzip_block_fixtures.h"
#include "fixtures/archive/mixed_encryption_sevenzip.h"
#include "fixtures/archive/zip64_metadata_fixture.h"

#include <archive_entry.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <clocale>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <iterator>
#include <memory>
#include <mutex>
#include <new>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace bounded_allocation_probe {
thread_local bool enabled = false;
thread_local bool observeStartup = false;
thread_local std::size_t startupAllocations = 0, failedStartupAllocation = static_cast<std::size_t>(-1);
thread_local std::size_t largest = 0;
thread_local std::stop_source *cancelOnChunk = nullptr;
std::atomic_size_t observedEntrySize{0};
thread_local unsigned char *observedEntry = nullptr;
thread_local bool rejectEntryAllocation = false;
std::atomic_size_t rejectedEntrySize{0};
std::atomic_size_t rejectedAllocations{0};
std::atomic_int allocationFailureKind{0};
const std::length_error injectedLengthError("injected archive length failure");
}

void *operator new(std::size_t size) {
  if (bounded_allocation_probe::observeStartup &&
      bounded_allocation_probe::startupAllocations++ == bounded_allocation_probe::failedStartupAllocation) {
    bounded_allocation_probe::observeStartup = false; throw std::bad_alloc();
  }
  if (bounded_allocation_probe::rejectEntryAllocation &&
      size == bounded_allocation_probe::rejectedEntrySize.load()) {
    ++bounded_allocation_probe::rejectedAllocations;
    if (bounded_allocation_probe::allocationFailureKind == 2)
      throw bounded_allocation_probe::injectedLengthError;
    throw std::bad_alloc();
  }
  if (bounded_allocation_probe::enabled) {
    bounded_allocation_probe::largest =
        std::max(bounded_allocation_probe::largest, size);
  }
  if (bounded_allocation_probe::cancelOnChunk != nullptr && size >= 64 * 1024) {
    bounded_allocation_probe::cancelOnChunk->request_stop();
  }
  if (void *memory = std::malloc(size == 0 ? 1 : size)) {
    if (size == bounded_allocation_probe::observedEntrySize.load()) {
      bounded_allocation_probe::observedEntry =
          static_cast<unsigned char *>(memory);
    }
    return memory;
  }
  throw std::bad_alloc();
}

void operator delete(void *memory) noexcept { std::free(memory); }
void operator delete(void *memory, std::size_t) noexcept { std::free(memory); }

namespace {

using namespace std::chrono_literals;
using ArchiveEntryHandle =
    std::unique_ptr<archive_entry, decltype(&archive_entry_free)>;

// Generated with 7zz using `-m0=Delta:4 -m1=LZMA2 -mb0:1`. Embedding the
// tiny fixture keeps the regression independent of a system 7zz executable.
constexpr std::array<unsigned char, 226> kDeltaLzma2SevenZip = {
    0x37, 0x7a, 0xbc, 0xaf, 0x27, 0x1c, 0x00, 0x04, 0x72, 0xa2, 0x57, 0xbc,
    0x58, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x6a, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x73, 0xcb, 0x4c, 0xd4, 0xe0, 0x00, 0xa8, 0x00,
    0x50, 0x5d, 0x00, 0x29, 0x12, 0x44, 0xeb, 0x89, 0x95, 0xd3, 0x41, 0x39,
    0x7f, 0x7e, 0xf0, 0x0a, 0x59, 0xf7, 0x56, 0x24, 0xc9, 0x9d, 0x5a, 0x1c,
    0x85, 0xb0, 0x38, 0x2f, 0xba, 0xd9, 0xcf, 0xf2, 0x74, 0xe8, 0x51, 0x65,
    0xe6, 0x62, 0x17, 0x4b, 0x8c, 0x7c, 0xc8, 0xd5, 0x6e, 0x77, 0x32, 0x73,
    0x65, 0x28, 0x64, 0x53, 0xd8, 0x39, 0x2d, 0x84, 0x45, 0xd4, 0x06, 0x7b,
    0xbd, 0x17, 0x30, 0x95, 0xdf, 0x9b, 0xc5, 0x50, 0xf7, 0x30, 0xb4, 0xf2,
    0x53, 0xf5, 0xc7, 0xed, 0x0e, 0x91, 0xad, 0xa6, 0xf4, 0xc0, 0x00, 0x00,
    0x01, 0x04, 0x06, 0x00, 0x01, 0x09, 0x58, 0x00, 0x07, 0x0b, 0x01, 0x00,
    0x02, 0x21, 0x21, 0x01, 0x00, 0x21, 0x03, 0x01, 0x03, 0x01, 0x00, 0x0c,
    0x80, 0xa9, 0x80, 0xa9, 0x00, 0x08, 0x0a, 0x01, 0x5c, 0xea, 0xe2, 0xe7,
    0x00, 0x00, 0x05, 0x01, 0x19, 0x03, 0x00, 0x00, 0x00, 0x11, 0x21, 0x00,
    0x64, 0x00, 0x65, 0x00, 0x6c, 0x00, 0x74, 0x00, 0x61, 0x00, 0x2d, 0x00,
    0x73, 0x00, 0x6f, 0x00, 0x75, 0x00, 0x6e, 0x00, 0x64, 0x00, 0x2e, 0x00,
    0x77, 0x00, 0x61, 0x00, 0x76, 0x00, 0x00, 0x00, 0x19, 0x02, 0x00, 0x00,
    0x14, 0x0a, 0x01, 0x00, 0x85, 0xb9, 0x6b, 0x50, 0xc7, 0x20, 0xdd, 0x01,
    0x15, 0x06, 0x01, 0x00, 0x20, 0x80, 0xa4, 0x81, 0x00, 0x00,
};

constexpr std::string_view kDeltaSoundPayload =
    "RIFF delta-filter regression payload\n"
    "0123456789abcdef0123456789abcdef\n"
    "fedcba9876543210fedcba9876543210\n"
    "0123456789abcdef0123456789abcdef\n"
    "fedcba9876543210fedcba9876543210\n";
static_assert(kDeltaSoundPayload.size() == 169);

class TempDirectory {
public:
  TempDirectory() {
    static std::atomic<unsigned long long> sequence{0};
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    path_ = std::filesystem::temp_directory_path() /
            ("asobmashow-archive-concurrency-" + std::to_string(nonce) + "-" +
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

// Avoid per-byte stream iterator overhead while still checking every byte of
// the multi-megabyte extraction fixtures.
std::string readTestFile(const std::filesystem::path &path) {
  std::ifstream input(path, std::ios::binary | std::ios::ate);
  assert(input);
  const auto size = input.tellg();
  assert(size >= 0);
  std::string bytes(static_cast<std::size_t>(size), '\0');
  input.seekg(0);
  input.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  assert(input);
  assert(input.peek() == std::char_traits<char>::eof());
  assert(input.eof());
  return bytes;
}

void writeSevenZip(const std::filesystem::path &path,
                   const std::string &contents, bool multipleEntries = false) {
  auto writer = makeArchiveWriteHandle();
  assert(writer);
  assert(archive_write_set_format_7zip(writer.get()) == ARCHIVE_OK);
  assert(archive_write_set_options(writer.get(), "7zip:compression-level=1") == ARCHIVE_OK);
  assert(archive_write_open_filename(writer.get(), path.string().c_str()) ==
         ARCHIVE_OK);

  ArchiveEntryHandle entry(archive_entry_new(), archive_entry_free);
  assert(entry);
  archive_entry_set_pathname(entry.get(), "readme.txt");
  archive_entry_set_filetype(entry.get(), AE_IFREG);
  archive_entry_set_perm(entry.get(), 0644);
  archive_entry_set_size(entry.get(),
                         static_cast<la_int64_t>(contents.size()));
  assert(archive_write_header(writer.get(), entry.get()) == ARCHIVE_OK);
  assert(archive_write_data(writer.get(), contents.data(), contents.size()) ==
         static_cast<la_ssize_t>(contents.size()));
  assert(archive_write_finish_entry(writer.get()) == ARCHIVE_OK);
  if (multipleEntries) {
    archive_entry_set_pathname(entry.get(), "song/chart.bms");
    assert(archive_write_header(writer.get(), entry.get()) == ARCHIVE_OK);
    assert(archive_write_data(writer.get(), contents.data(), contents.size()) ==
           static_cast<la_ssize_t>(contents.size()));
    assert(archive_write_finish_entry(writer.get()) == ARCHIVE_OK);
  }
  assert(archive_write_close(writer.get()) == ARCHIVE_OK);
}

void testSevenZipArchiveLevelSolidDetection() {
  TempDirectory temporary;
  const auto solidPath = temporary.path() / "solid.7z";
  const auto plainPath = temporary.path() / "plain.7z";
  const std::string contents = "#TITLE Solid archive\n#BPM 120\n";
  writeSevenZip(solidPath, contents, true);
  writeSevenZip(plainPath, contents);
  std::vector<archive_file::Entry> entries;
  std::string error;
  assert(archive_file::listEntries(solidPath, entries, &error));
  assert(entries.size() == 2);
  assert(std::all_of(entries.begin(), entries.end(),
                     [](const auto &entry) { return entry.solid; }));
  const auto chartPath = archive_file::makeVirtualPath(solidPath, "song/chart.bms");
  assert(archive_file::isInSolidArchiveFolder(chartPath));
  assert(archive_file::sourcePreferenceForPath(chartPath).priority == 2);
  const std::vector<std::filesystem::path> paths{"readme.txt", "song/chart.bms"};
  std::vector<archive_file::FileData> files;
  assert(archive_file::readArchiveEntries(solidPath, paths, files, &error));
  assert(files.size() == 2);
  std::size_t streamed = 0;
  assert(archive_file::readArchiveEntriesStreaming(
      solidPath, paths, [&](archive_file::FileData &&file) {
        assert(std::string(file.bytes.begin(), file.bytes.end()) == contents);
        ++streamed;
        return true;
      }, &error));
  assert(streamed == 2);
  assert(archive_file::listEntriesBounded(solidPath, entries, 10, &error));
  assert(std::all_of(entries.begin(), entries.end(),
                     [](const auto &entry) { return entry.solid; }));
  assert(archive_file::listEntries(plainPath, entries, &error));
  assert(entries.size() == 1 && !entries.front().solid);
}

void testLegacySolidIndexIsRebuilt() {
  TempDirectory temporary;
  const auto archivePath = temporary.path() / "legacy.7z";
  writeSevenZip(archivePath, "#TITLE Legacy\n", true);
  const auto cacheDir = temporary.path() / "idx";
  archive_file::setArchiveIndexCacheDirectory(cacheDir);
  std::vector<archive_file::Entry> entries;
  std::string error;
  assert(archive_file::listEntries(archivePath, entries, &error));
  const auto cacheFile = std::filesystem::directory_iterator(cacheDir)->path();
  {
    std::fstream cache(cacheFile, std::ios::binary | std::ios::in | std::ios::out);
    auto readSize = [&] {
      std::uint64_t value = 0;
      cache.read(reinterpret_cast<char *>(&value), sizeof(value));
      assert(cache.good());
      return value;
    };
    cache.put(2);
    cache.seekg(1);
    const auto keySize = readSize();
    cache.seekg(static_cast<std::streamoff>(keySize) + 8 + 8 + 1 + 1,
                 std::ios::cur);
    const auto count = readSize();
    for (std::uint64_t index = 0; index < count; ++index) {
      const auto pathSize = readSize();
      cache.seekg(static_cast<std::streamoff>(pathSize) + 1 + 8 + 8 + 8,
                   std::ios::cur);
      const auto solidOffset = cache.tellg();
      cache.seekp(solidOffset);
      cache.put(0);
      cache.seekg(solidOffset + std::streamoff(1));
    }
    assert(cache.good());
  }
  for (int restart = 0; restart < 2; ++restart) {
    archive_file::clearArchiveIndexCacheForTesting();
    archive_file::setArchiveIndexCacheDirectory(cacheDir);
    assert(archive_file::listEntries(archivePath, entries, &error));
    assert(entries.size() == 2);
    assert(std::all_of(entries.begin(), entries.end(),
                       [](const auto &entry) { return entry.solid; }));
  }
  archive_file::setArchiveIndexCacheDirectory({});
  archive_file::clearArchiveIndexCacheForTesting();
}

void writeStoredZip(const std::filesystem::path &path,
                    const std::vector<std::string> &entryPaths) {
  auto writer = makeArchiveWriteHandle();
  assert(writer);
  assert(archive_write_set_format_zip(writer.get()) == ARCHIVE_OK);
  assert(archive_write_set_options(writer.get(), "zip:compression=store") ==
         ARCHIVE_OK);
  assert(archive_write_open_filename(writer.get(), path.string().c_str()) ==
         ARCHIVE_OK);

  constexpr std::string_view contents = "entry";
  for (const auto &entryPath : entryPaths) {
    ArchiveEntryHandle entry(archive_entry_new(), archive_entry_free);
    assert(entry);
    archive_entry_set_pathname(entry.get(), entryPath.c_str());
    archive_entry_set_filetype(entry.get(), AE_IFREG);
    archive_entry_set_perm(entry.get(), 0644);
    archive_entry_set_size(entry.get(),
                           static_cast<la_int64_t>(contents.size()));
    assert(archive_write_header(writer.get(), entry.get()) == ARCHIVE_OK);
    assert(archive_write_data(writer.get(), contents.data(), contents.size()) ==
           static_cast<la_ssize_t>(contents.size()));
    assert(archive_write_finish_entry(writer.get()) == ARCHIVE_OK);
  }
  assert(archive_write_close(writer.get()) == ARCHIVE_OK);
}

void testReferencedArchivesUseOriginalSource() {
  TempDirectory temporary;
  for (const std::string extension : {".zip", ".7z", ".rar"}) {
    const auto original = temporary.path() / ("original" + extension);
    if (extension == ".zip") writeStoredZip(original, {"readme.txt"});
    else if (extension == ".7z") writeSevenZip(original, "reference payload");
    else {
      std::ofstream out(original, std::ios::binary);
      out.write(reinterpret_cast<const char *>(archive_rar_fixtures::nonSolid),
                sizeof(archive_rar_fixtures::nonSolid));
    }
    const auto logical = std::filesystem::path("@androidarchive@/source-test") / ("named" + extension);
    archive_source::setResolver([&](const auto &path) -> archive_source::Access {
      return path == logical ? archive_source::Access{original, {}, {}}
                             : archive_source::Access{{}, {}, "missing source"};
    });
    std::vector<archive_file::Entry> expected, actual;
    std::string error;
    assert(archive_file::listEntries(original, expected, &error));
    assert(archive_file::listEntries(logical, actual, &error));
    assert(actual.size() == expected.size());
    for (const auto &entry : expected) {
      if (entry.directory) continue;
      std::vector<unsigned char> a, b;
      assert(archive_file::readFile(archive_file::makeVirtualPath(original, entry.path), a, &error));
      const bool read = archive_file::readFile(archive_file::makeVirtualPath(logical, entry.path), b, &error);
      if (!read) std::cerr << extension << " " << entry.path << ": " << error << '\n';
      assert(read);
      assert(a == b);
    }
    assert(!archive_source_identity::KeyForPath(logical).empty());
    const auto output = temporary.path() / ("out" + extension);
    const auto unzipped = archive_file::unzipArchiveFully(logical, output, &error);
    if (!unzipped) std::cerr << error << '\n';
    assert(unzipped);
    assert(std::filesystem::exists(original));
    archive_source::setResolver({});
    assert(!archive_file::exists(logical));
  }
}

void testZipIndexAmortizesPausePolling() {
  constexpr int kEntryCount = 513;
  TempDirectory temporary;
  const auto archivePath = temporary.path() / "many-entries.zip";
  std::vector<std::string> entryPaths;
  entryPaths.reserve(kEntryCount);
  for (int index = 0; index < kEntryCount; ++index) {
    entryPaths.push_back("folder/entry-" + std::to_string(index) + ".txt");
  }
  writeStoredZip(archivePath, entryPaths);

  int pauseCalls = 0;
  std::vector<archive_file::Entry> entries;
  std::string error;
  assert(archive_file::listEntries(
      archivePath, entries, &error, [&] {
        ++pauseCalls;
        return true;
      }));
  assert(entries.size() == kEntryCount);
  assert(pauseCalls < 16);
}

void testZipIndexPreservesFilenameBeyondEmbeddedStatBuffer() {
  TempDirectory temporary;
  const auto archivePath = temporary.path() / "long-filename.zip";
  const std::string entryPath =
      "folder/" + std::string(600, 'x') + ".bms";
  writeStoredZip(archivePath, {entryPath});

  std::vector<archive_file::Entry> entries;
  std::string error;
  assert(archive_file::listEntries(archivePath, entries, &error));
  assert(entries.size() == 1);
  assert(entries.front().path.generic_string() == entryPath);
}

bool waitForBmsResourceProbe(
    const gameplay::BmsResourceImageAvailabilityProbe &probe) {
  const auto deadline = std::chrono::steady_clock::now() + 2s;
  while (!probe.complete() && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::yield();
  }
  return probe.complete();
}

void testGameplayBmsResourceAvailabilityPublishesLoaderResult() {
  TempDirectory temporary;
  const auto chartPath = temporary.path() / "chart.bms";
  const auto stageFilePath = temporary.path() / "stage.webp";
  std::ofstream(chartPath) << "#TITLE probe\n";
  std::ofstream(stageFilePath) << "not an encoded image";
  bms_parser::ChartMeta meta;
  meta.BmsPath = chartPath;

  const auto exists = [](const std::filesystem::path &path, std::stop_token) {
    return archive_file::exists(path);
  };
  gameplay::BmsResourceImageAvailabilityProbe existing;
  existing.start(meta, "stage.webp", exists);
  gameplay::BmsResourceImageAvailabilityProbe missing;
  missing.start(meta, "missing.webp", exists);
  std::atomic_bool emptyLoaderCalled{false};
  gameplay::BmsResourceImageAvailabilityProbe empty;
  empty.start(meta, {}, [&](const std::filesystem::path &, std::stop_token) {
    emptyLoaderCalled.store(true, std::memory_order_release);
    return true;
  });

  assert(waitForBmsResourceProbe(existing) && existing.available());
  assert(waitForBmsResourceProbe(missing) && !missing.available());
  assert(empty.complete() && !empty.available() &&
         !emptyLoaderCalled.load(std::memory_order_acquire));
}

void testGameplayBmsResourceAvailabilityResolvesVirtualChartNeighbors() {
  TempDirectory temporary;
  const auto archivePath = temporary.path() / "charts.zip";
  writeStoredZip(
      archivePath,
      {"folder/chart.bms", "folder/stage.webp", "folder/back.bmp"});
  bms_parser::ChartMeta meta;
  meta.BmsPath =
      archive_file::makeVirtualPath(archivePath, "folder/chart.bms");

  const auto exists = [](const std::filesystem::path &path, std::stop_token) {
    return archive_file::exists(path);
  };
  gameplay::BmsResourceImageAvailabilityProbe stage;
  stage.start(meta, "stage.webp", exists);
  gameplay::BmsResourceImageAvailabilityProbe back;
  back.start(meta, "back.bmp", exists);
  gameplay::BmsResourceImageAvailabilityProbe missing;
  missing.start(meta, "missing.png", exists);

  assert(waitForBmsResourceProbe(stage) && stage.available());
  assert(waitForBmsResourceProbe(back) && back.available());
  assert(waitForBmsResourceProbe(missing) && !missing.available());
}

void testZipIndexRejectsEmbeddedNulInShortFilename() {
  TempDirectory temporary;
  const auto archivePath = temporary.path() / "nul-filename.zip";
  const std::string entryPath = "safe-name.bms";
  writeStoredZip(archivePath, {entryPath});

  std::ifstream input(archivePath, std::ios::binary);
  assert(input);
  std::string bytes((std::istreambuf_iterator<char>(input)),
                    std::istreambuf_iterator<char>());
  input.close();
  std::size_t patchedNames = 0;
  for (std::size_t offset = bytes.find(entryPath); offset != std::string::npos;
       offset = bytes.find(entryPath, offset + entryPath.size())) {
    bytes[offset + 4] = '\0';
    ++patchedNames;
  }
  assert(patchedNames == 2);
  std::ofstream output(archivePath, std::ios::binary | std::ios::trunc);
  assert(output);
  output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  output.close();

  std::vector<archive_file::Entry> entries;
  std::string error;
  assert(archive_file::listEntries(archivePath, entries, &error));
  assert(entries.empty());
}

void testZipIndexPausePollingStillCancelsDuringLargeDirectory() {
  constexpr int kEntryCount = 513;
  TempDirectory temporary;
  const auto archivePath = temporary.path() / "cancel-index.zip";
  std::vector<std::string> entryPaths;
  entryPaths.reserve(kEntryCount);
  for (int index = 0; index < kEntryCount; ++index) {
    entryPaths.push_back("entry-" + std::to_string(index) + ".txt");
  }
  writeStoredZip(archivePath, entryPaths);

  int pauseCalls = 0;
  std::vector<archive_file::Entry> entries;
  std::string error;
  assert(!archive_file::listEntries(
      archivePath, entries, &error, [&] { return ++pauseCalls < 4; }));
  assert(entries.empty());
  assert(error == "Operation cancelled");
  assert(pauseCalls >= 4);
  assert(pauseCalls < 8);
}

void testZipIndexUsesCommonSystemEntryFilter() {
  TempDirectory temporary;
  const auto archivePath = temporary.path() / "system-entries.zip";
  writeStoredZip(archivePath,
                 {"__MACOSX/._chart.bms", "music/chart.bms"});

  std::vector<archive_file::Entry> entries;
  std::string error;
  assert(archive_file::listEntries(archivePath, entries, &error));
  assert(entries.size() == 1);
  assert(entries.front().path.generic_string() == "music/chart.bms");
}

void testBoundedReadRejectsOversizedIndexedEntryBeforeExtraction() {
  TempDirectory temporary;
  const auto archivePath = temporary.path() / "bounded-entry.zip";
  writeStoredZip(archivePath, {"artwork.png"});

  std::vector<unsigned char> bytes;
  std::string error;
  assert(!archive_file::readFileBounded(
      archive_file::makeVirtualPath(archivePath, "artwork.png"), bytes, 4,
      &error));
  assert(bytes.empty());
  assert(error.find("exceeds bounded read limit") != std::string::npos);
}

void testBoundedReadStreamsOrdinaryPlatformPathExactlyOnce() {
  TempDirectory temporary;
  const auto path = temporary.path() / "platform-resource.bin";
  constexpr std::string_view payload = "0123456789";
  std::ofstream(path, std::ios::binary)
      .write(payload.data(), static_cast<std::streamsize>(payload.size()));

  std::vector<unsigned char> bytes;
  std::string error;
  assert(archive_file::readFileBounded(path, bytes, payload.size(), &error));
  assert(std::string_view(reinterpret_cast<const char *>(bytes.data()),
                          bytes.size()) == payload);

  bytes.assign(1, 0xff);
  error.clear();
  assert(!archive_file::readFileBounded(path, bytes, payload.size() - 1U,
                                        &error));
  assert(bytes.empty());
  assert(error.find("exceeds bounded read limit") != std::string::npos);

  std::stop_source stopped;
  stopped.request_stop();
  bytes.assign(1, 0xff);
  assert(!archive_file::readFileBounded(path, bytes, payload.size(), nullptr,
                                        stopped.get_token()));
  assert(bytes.empty());
}

void writeStoredZipContents(const std::filesystem::path &path,
                            const std::string &entryPath,
                            const std::string &contents,
                            bool deflated = false) {
  auto writer = makeArchiveWriteHandle();
  assert(writer);
  assert(archive_write_set_format_zip(writer.get()) == ARCHIVE_OK);
  assert(archive_write_set_options(writer.get(), deflated
                                                   ? "zip:compression=deflate"
                                                   : "zip:compression=store") ==
         ARCHIVE_OK);
  assert(archive_write_open_filename(writer.get(), path.string().c_str()) ==
         ARCHIVE_OK);

  ArchiveEntryHandle entry(archive_entry_new(), archive_entry_free);
  assert(entry);
  archive_entry_set_pathname(entry.get(), entryPath.c_str());
  archive_entry_set_filetype(entry.get(), AE_IFREG);
  archive_entry_set_perm(entry.get(), 0644);
  archive_entry_set_size(entry.get(),
                         static_cast<la_int64_t>(contents.size()));
  assert(archive_write_header(writer.get(), entry.get()) == ARCHIVE_OK);
  assert(archive_write_data(writer.get(), contents.data(), contents.size()) ==
         static_cast<la_ssize_t>(contents.size()));
  assert(archive_write_finish_entry(writer.get()) == ARCHIVE_OK);
  assert(archive_write_close(writer.get()) == ARCHIVE_OK);
}

void testUnicodeZipArtworkPaths(const std::string &operation) {
  TempDirectory temporary;
  const auto archivePath = temporary.path() / "unicode-artwork.zip";
  const auto entryPath = std::filesystem::path(u8"\u97f3\u697d/\ud55c\uae00-\U0001f3b5.png");
  const auto missingPath = std::filesystem::path(u8"\u97f3\u697d/\ubbf8\ub4f1\ub85d-\U0001f3b5.png");
  const std::string payload = "unicode artwork bytes";
  // Two stored entries with UTF-8 filename flags and CRC-checked payloads.
  // Embed the fixture to avoid the libarchive writer's Windows locale handling.
  static constexpr unsigned char fixture[] = {
      0x50,0x4b,0x03,0x04,0x14,0x00,0x00,0x08,0x00,0x00,0x00,0x00,0x00,0x00,0xeb,0x65,
      0x2d,0x5b,0x15,0x00,0x00,0x00,0x15,0x00,0x00,0x00,0x16,0x00,0x00,0x00,0xe9,0x9f,
      0xb3,0xe6,0xa5,0xbd,0x2f,0xed,0x95,0x9c,0xea,0xb8,0x80,0x2d,0xf0,0x9f,0x8e,0xb5,
      0x2e,0x70,0x6e,0x67,0x75,0x6e,0x69,0x63,0x6f,0x64,0x65,0x20,0x61,0x72,0x74,0x77,
      0x6f,0x72,0x6b,0x20,0x62,0x79,0x74,0x65,0x73,0x50,0x4b,0x03,0x04,0x14,0x00,0x00,
      0x08,0x00,0x00,0x00,0x00,0x00,0x00,0xeb,0x65,0x2d,0x5b,0x15,0x00,0x00,0x00,0x15,
      0x00,0x00,0x00,0x10,0x00,0x00,0x00,0xe9,0x9f,0xb3,0xe6,0xa5,0xbd,0x2f,0x63,0x68,
      0x61,0x72,0x74,0x2e,0x62,0x6d,0x73,0x75,0x6e,0x69,0x63,0x6f,0x64,0x65,0x20,0x61,
      0x72,0x74,0x77,0x6f,0x72,0x6b,0x20,0x62,0x79,0x74,0x65,0x73,0x50,0x4b,0x01,0x02,
      0x14,0x00,0x14,0x00,0x00,0x08,0x00,0x00,0x00,0x00,0x00,0x00,0xeb,0x65,0x2d,0x5b,
      0x15,0x00,0x00,0x00,0x15,0x00,0x00,0x00,0x16,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
      0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xe9,0x9f,0xb3,0xe6,0xa5,0xbd,
      0x2f,0xed,0x95,0x9c,0xea,0xb8,0x80,0x2d,0xf0,0x9f,0x8e,0xb5,0x2e,0x70,0x6e,0x67,
      0x50,0x4b,0x01,0x02,0x14,0x00,0x14,0x00,0x00,0x08,0x00,0x00,0x00,0x00,0x00,0x00,
      0xeb,0x65,0x2d,0x5b,0x15,0x00,0x00,0x00,0x15,0x00,0x00,0x00,0x10,0x00,0x00,0x00,
      0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x49,0x00,0x00,0x00,0xe9,0x9f,
      0xb3,0xe6,0xa5,0xbd,0x2f,0x63,0x68,0x61,0x72,0x74,0x2e,0x62,0x6d,0x73,0x50,0x4b,
      0x05,0x06,0x00,0x00,0x00,0x00,0x02,0x00,0x02,0x00,0x82,0x00,0x00,0x00,0x8c,0x00,
      0x00,0x00,0x00,0x00,
  };
  {
    std::ofstream output(archivePath, std::ios::binary);
    output.write(reinterpret_cast<const char *>(fixture), sizeof(fixture));
    output.close();
    assert(output);
  }
  std::string error;
  if (operation == "read" || operation == "missing") {
    std::vector<unsigned char> bytes{'s', 't', 'a', 'l', 'e'};
    const auto virtualPath = archive_file::makeVirtualPath(
        archivePath, operation == "read" ? entryPath : missingPath);
    const bool read = archive_file::readFileBounded(virtualPath, bytes, payload.size(), &error);
    if (operation == "read") {
      assert(read && std::string(bytes.begin(), bytes.end()) == payload);
      assert(!archive_file::readFileBounded(virtualPath, bytes, payload.size() - 1, &error));
      assert(bytes.empty() && !error.empty());
    } else {
      assert(!read && bytes.empty());
      const auto missingName = missingPath.generic_u8string();
      assert(error.find(reinterpret_cast<const char *>(missingName.c_str())) != std::string::npos);
    }
  } else {
    const auto cacheDirectory = temporary.path() / "index";
    archive_file::setArchiveIndexCacheDirectory(cacheDirectory);
    for (int restart = 0; restart < 2; ++restart) {
      std::vector<archive_file::Entry> entries;
      assert(archive_file::listEntries(archivePath, entries, &error));
      assert(entries.size() == 2);
      assert(std::any_of(entries.begin(), entries.end(), [&](const auto &entry) {
        return entry.path == entryPath;
      }));
      if (restart == 1) {
        assert(archive_file::debugLogText().find("Loaded archive index from disk cache: " +
            fspath_to_utf8(archivePath)) != std::string::npos);
      }
      archive_file::clearArchiveIndexCacheForTesting();
      archive_file::setArchiveIndexCacheDirectory(cacheDirectory);
    }
    for (std::size_t workers : {1, 4}) {
      archive_file::UnzipBudget budget{.limits = {.maximumWorkers = workers}};
      const auto result = archive_file::unzipArchiveFully(
          archivePath, temporary.path() / std::to_string(workers), &error, nullptr,
          nullptr, nullptr, false, nullptr, &budget);
      assert(result && result->fileCount == 2);
      assert(readTestFile(result->outputFolder / entryPath) == payload);
    }
    const auto fallbackRoot = temporary.path() / "folder-collisions";
    const auto baseName = entryPath.parent_path();
    for (int attempt = 0; attempt < 100; ++attempt) {
      auto folderName = baseName;
      if (attempt > 0) folderName += " " + std::to_string(attempt + 1);
      std::filesystem::create_directories(fallbackRoot / folderName);
    }
    const auto chartPath = archive_file::makeVirtualPath(archivePath, baseName / "chart.bms");
    const auto extractedChart = archive_file::unzipVirtualFolderForChart(chartPath, fallbackRoot, &error);
    assert(extractedChart);
    auto expectedPrefix = baseName;
    expectedPrefix += " ";
    assert(extractedChart->parent_path().filename().native().starts_with(expectedPrefix.native()));
    assert(readTestFile(extractedChart->parent_path() / entryPath.filename()) == payload);
    archive_file::setArchiveIndexCacheDirectory({});
    archive_file::clearArchiveIndexCacheForTesting();
  }
}

void testLargeZipCancellation(bool deflated, bool concurrent,
                              bool afterOutputProduced) {
  TempDirectory temporary;
  const auto archivePath = temporary.path() / "large-cancellable.zip";
  constexpr std::size_t readChunkBytes = 64 * 1024;
  // Seventeen chunks retain mid-read cancellation and at least four CRC
  // checkpoints after the output is complete, including a partial final chunk.
  const std::string payload(16 * readChunkBytes + 1, 'x');
  writeStoredZipContents(archivePath, "large.bin", payload, deflated);
  std::vector<archive_file::Entry> entries;
  std::string error;
  assert(archive_file::listEntries(archivePath, entries, &error));

  std::atomic_int checkpoints{0};
  std::atomic_int emitted{0};
  bounded_allocation_probe::observedEntry = nullptr;
  // Mid-read cancellation observes the initial output buffer. Waiting for
  // the final allocation misses most checkpoints when output grows in chunks.
  bounded_allocation_probe::observedEntrySize =
      afterOutputProduced || (concurrent && !deflated) ? payload.size() : 256 * 1024;
  auto checkpoint = [&] {
    const auto *entry = bounded_allocation_probe::observedEntry;
    if (entry == nullptr || entry[0] != 'x' ||
        (afterOutputProduced && entry[payload.size() - 1] != 'x')) {
      return true;
    }
    return ++checkpoints < 4;
  };
  auto consume = [&](archive_file::FileData &&) {
    ++emitted;
    return true;
  };
  const bool read = concurrent
      ? archive_file::readArchiveEntriesConcurrently(
            archivePath, {"large.bin"}, consume, 2, payload.size() * 2 + 65536,
            &error, checkpoint)
      : archive_file::readArchiveEntriesStreaming(
            archivePath, {"large.bin"}, consume, &error, checkpoint);
  bounded_allocation_probe::observedEntrySize = 0;
  bounded_allocation_probe::observedEntry = nullptr;
  assert(!read);
  assert(checkpoints >= 4);
  assert(emitted == 0);
  assert(error == "Operation cancelled");

  error.clear();
  auto verify = [&](archive_file::FileData &&file) {
    assert(file.path == "large.bin");
    assert(std::string_view(reinterpret_cast<const char *>(file.bytes.data()),
                            file.bytes.size()) == payload);
    ++emitted;
    return true;
  };
  assert(archive_file::readArchiveEntriesConcurrently(
      archivePath, {"large.bin"}, verify, 2, payload.size() * 2 + 65536, &error));
  assert(emitted == 1);
}

void testBatchCancellationDoesNotRestartFallback(bool sevenZip, bool ranged) {
  TempDirectory temporary;
  const auto archivePath = temporary.path() /
      (sevenZip ? "terminal-cancellation.7z" : "terminal-cancellation.zip");
  if (sevenZip) {
    writeSevenZip(archivePath, "entry");
  } else {
    writeStoredZip(archivePath, {"readme.txt"});
  }
  std::vector<archive_file::Entry> entries;
  std::string error;
  assert(archive_file::listEntries(archivePath, entries, &error));
  for (bool reportError : {false, true}) {
    int checkpoints = 0;
    std::vector<archive_file::FileData> files;
    error.clear();
    auto checkpoint = [&] { return ++checkpoints != 1; };
    const bool read = ranged
        ? archive_file::readArchiveEntriesInRange(
              archivePath, {"readme.txt"}, {0, 0}, files,
              reportError ? &error : nullptr, checkpoint)
        : archive_file::readArchiveEntries(
              archivePath, {"readme.txt"}, files,
              reportError ? &error : nullptr, checkpoint);
    assert(!read);
    assert(files.empty());
    assert(checkpoints == 1);
    if (reportError) {
      assert(error == "Operation cancelled");
    }
  }
}

void testIndependentSevenZipHandleConsumers(int operation) {
  TempDirectory temporary;
  const auto archivePath = temporary.path() / "held-handle.7z";
  writeSevenZip(archivePath, "entry");
  std::vector<archive_file::Entry> entries;
  std::string error;
  assert(archive_file::listEntries(archivePath, entries, &error));

  std::promise<void> holderEntered;
  auto holderEnteredFuture = holderEntered.get_future();
  std::promise<void> releaseHolder;
  auto releaseHolderFuture = releaseHolder.get_future().share();
  auto holder = std::async(std::launch::async, [&] {
    std::string holderError;
    return archive_file::readArchiveEntriesStreaming(
        archivePath, {"readme.txt"}, [&](archive_file::FileData &&file) {
          assert(file.bytes.size() == 5);
          holderEntered.set_value();
          assert(releaseHolderFuture.wait_for(30s) ==
                 std::future_status::ready);
          assert(file.bytes.front() == 'e');
          return true;
        }, &holderError);
  });
  assert(holderEnteredFuture.wait_for(10s) == std::future_status::ready);
  if (operation == 4) {
    archive_file::clearArchiveIndexCacheForTesting();
  }
  std::atomic_int checkpoints{0};
  std::vector<archive_file::FileData> files;
  std::vector<unsigned char> bytes;
  auto waiter = std::async(std::launch::async, [&] {
    auto checkpoint = [&] { ++checkpoints; return true; };
    switch (operation) {
    case 0:
      return archive_file::readArchiveEntries(
          archivePath, {"readme.txt"}, files, &error, checkpoint);
    case 1:
      return archive_file::readArchiveEntriesStreaming(
          archivePath, {"readme.txt"}, [&](archive_file::FileData &&file) {
            files.push_back(std::move(file));
            return true;
          }, &error, checkpoint);
    case 2:
      return archive_file::readArchiveEntriesInRange(
          archivePath, {"readme.txt"}, {0, 0}, files, &error, checkpoint);
    case 3:
      return archive_file::readFileBoundedWithCheckpoint(
          archive_file::makeVirtualPath(archivePath, "readme.txt"), bytes,
          1024, &error, {}, checkpoint);
    case 4:
      return archive_file::listEntries(archivePath, entries, &error, checkpoint);
    default:
      return archive_file::unzipArchiveFully(
          archivePath, temporary.path() / "output", &error, nullptr,
          nullptr, checkpoint).has_value();
    }
  });
  const bool completedWhileHeld =
      waiter.wait_for(10s) == std::future_status::ready;
  assert(holder.wait_for(0s) == std::future_status::timeout);
  releaseHolder.set_value();
  assert(holder.wait_for(10s) == std::future_status::ready);
  assert(holder.get());
  assert(waiter.wait_for(10s) == std::future_status::ready);
  const bool read = waiter.get();
  assert(completedWhileHeld);
  assert(read);
  assert(checkpoints > 0);
  if (operation <= 2) assert(files.size() == 1);
  if (operation == 3) assert(std::string(bytes.begin(), bytes.end()) == "entry");
  assert(error.empty());

  error.clear();
  assert(archive_file::readArchiveEntries(
      archivePath, {"readme.txt"}, files, &error));
  assert(files.size() == 1);
  assert(std::string(files.front().bytes.begin(), files.front().bytes.end()) ==
         "entry");
}

std::uint32_t readLeU32(const unsigned char *bytes) {
  return static_cast<std::uint32_t>(bytes[0]) |
         (static_cast<std::uint32_t>(bytes[1]) << 8u) |
         (static_cast<std::uint32_t>(bytes[2]) << 16u) |
         (static_cast<std::uint32_t>(bytes[3]) << 24u);
}

void writeLeU32(unsigned char *bytes, std::uint32_t value) {
  bytes[0] = static_cast<unsigned char>(value & 0xffu);
  bytes[1] = static_cast<unsigned char>((value >> 8u) & 0xffu);
  bytes[2] = static_cast<unsigned char>((value >> 16u) & 0xffu);
  bytes[3] = static_cast<unsigned char>((value >> 24u) & 0xffu);
}

bool readZipFixture(const std::filesystem::path &archivePath, int operation,
                    std::vector<archive_file::FileData> &files,
                    std::string &error,
                    archive_file::PauseCallback checkpoint) {
  auto consume = [&](archive_file::FileData &&file) {
    files.push_back(std::move(file));
    return true;
  };
  switch (operation) {
  case 0:
    return archive_file::readArchiveEntriesConcurrently(
        archivePath, {"payload.bin", "missing.bin", "payload.bin"},
        consume, 2, 4 * 1024 * 1024, &error, checkpoint);
  case 1:
    return archive_file::readArchiveEntriesStreaming(
        archivePath, {"payload.bin"}, consume, &error, checkpoint);
  case 2:
    return archive_file::readArchiveEntries(
        archivePath, {"payload.bin"}, files, &error, checkpoint);
  default:
    return archive_file::readArchiveEntriesInRange(
        archivePath, {"payload.bin"}, {0, 0}, files, &error, checkpoint);
  }
}

void writeZipWithEmptyDeflateBlocks(const std::filesystem::path &archivePath,
                                    const std::string &payload,
                                    bool emptyPrefix,
                                    std::size_t emptyBlockCount = 1024 * 1024) {
  constexpr std::string_view name = "payload.bin";
  const std::string emptyBlock("\0\0\0\xff\xff", 5);
  std::string emptyBlocks = emptyBlock;
  emptyBlocks.reserve(emptyBlock.size() * emptyBlockCount);
  for (std::size_t blocks = 1; blocks < emptyBlockCount; blocks *= 2) {
    emptyBlocks += emptyBlocks;
  }
  emptyBlocks.resize(emptyBlock.size() * emptyBlockCount);
  std::string compressed;
  compressed.reserve(emptyBlocks.size() + payload.size() +
                     5 * ((payload.size() + 65534) / 65535 + 1));
  if (emptyPrefix) {
    compressed += emptyBlocks;
  }
  for (std::size_t offset = 0; offset < payload.size();) {
    const auto count = std::min<std::size_t>(65535, payload.size() - offset);
    compressed.push_back('\0');
    compressed.push_back(static_cast<char>(count & 0xffu));
    compressed.push_back(static_cast<char>(count >> 8u));
    compressed.push_back(static_cast<char>(~count & 0xffu));
    compressed.push_back(static_cast<char>((~count >> 8u) & 0xffu));
    compressed.append(payload, offset, count);
    offset += count;
  }
  if (!emptyPrefix) {
    compressed += emptyBlocks;
  }
  compressed.append("\1\0\0\xff\xff", 5);

  std::uint32_t crc = 0xffffffffu;
  for (unsigned char byte : payload) {
    crc ^= byte;
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc >> 1u) ^ ((crc & 1u) ? 0xedb88320u : 0u);
    }
  }
  crc ^= 0xffffffffu;

  std::string localHeader(30, '\0');
  auto *local = reinterpret_cast<unsigned char *>(localHeader.data());
  writeLeU32(local, 0x04034b50u);
  local[4] = 20;
  local[8] = 8;
  writeLeU32(local + 14, crc);
  writeLeU32(local + 18, static_cast<std::uint32_t>(compressed.size()));
  writeLeU32(local + 22, static_cast<std::uint32_t>(payload.size()));
  local[26] = static_cast<unsigned char>(name.size());

  std::string centralHeader(46, '\0');
  auto *central = reinterpret_cast<unsigned char *>(centralHeader.data());
  writeLeU32(central, 0x02014b50u);
  central[4] = 20;
  central[6] = 20;
  central[10] = 8;
  writeLeU32(central + 16, crc);
  writeLeU32(central + 20, static_cast<std::uint32_t>(compressed.size()));
  writeLeU32(central + 24, static_cast<std::uint32_t>(payload.size()));
  central[28] = static_cast<unsigned char>(name.size());

  std::string endRecord(22, '\0');
  auto *end = reinterpret_cast<unsigned char *>(endRecord.data());
  writeLeU32(end, 0x06054b50u);
  end[8] = 1;
  end[10] = 1;
  writeLeU32(end + 12,
              static_cast<std::uint32_t>(centralHeader.size() + name.size()));
  writeLeU32(end + 16, static_cast<std::uint32_t>(
                           localHeader.size() + name.size() + compressed.size()));
  std::ofstream output(archivePath, std::ios::binary);
  assert(output);
  output << localHeader << name << compressed << centralHeader << name
         << endRecord;
  output.close();
  assert(output);
}

void testZipProbeInputBudget() {
  TempDirectory temporary;
  const auto path = temporary.path() / "probe-input-budget.zip";
  // Valid deflate with no output until just beyond the 128 KiB input budget.
  // Its final partial input chunk must not corrupt cursor state on rejection.
  writeZipWithEmptyDeflateBlocks(path, "x", true, 26215);
  bool visited = false;
  std::string error;
  assert(archive_file::probeZipEntries(path, {"payload.bin"},
      [&](const auto &, auto size, const auto &readAt) {
        assert(size == 1);
        std::array<unsigned char, 1> byte{};
        for (unsigned retry = 0; retry < 3; ++retry) assert(!readAt(0, byte));
        visited = true;
      }, &error));
  assert(visited);
  std::vector<archive_file::FileData> files;
  assert(archive_file::readArchiveEntries(path, {"payload.bin"}, files, &error));
  assert(files.size() == 1 && files[0].bytes == std::vector<unsigned char>{'x'});
}

void testZipCancellationDuringEmptyDeflateBlocks(bool emptyPrefix,
                                                int operation) {
  TempDirectory temporary;
  const auto archivePath = temporary.path() / "empty-blocks.zip";
  const std::string payload(65537, 'x');
  writeZipWithEmptyDeflateBlocks(archivePath, payload, emptyPrefix);
  std::vector<archive_file::FileData> files;
  std::string error;
  assert(readZipFixture(archivePath, operation, files, error,
                         [] { return true; }));
  assert(files.size() == 1);
  assert(std::string(files.front().bytes.begin(), files.front().bytes.end()) ==
         payload);
  files.clear();

  int checkpoints = 0;
  bounded_allocation_probe::observedEntry = nullptr;
  bounded_allocation_probe::observedEntrySize = payload.size();
  const bool read = readZipFixture(archivePath, operation, files, error, [&] {
    const auto *entry = bounded_allocation_probe::observedEntry;
    if (entry == nullptr) {
      return true;
    }
    if (++checkpoints != 16) {
      return true;
    }
    assert(entry[0] == (emptyPrefix ? '\0' : 'x'));
    return false;
  });
  bounded_allocation_probe::observedEntrySize = 0;
  bounded_allocation_probe::observedEntry = nullptr;
  assert(!read);
  assert(files.empty());
  assert(checkpoints == 16);
  assert(error == "Operation cancelled");

  error.clear();
  assert(readZipFixture(archivePath, operation, files, error,
                         [] { return true; }));
  assert(files.size() == 1);
  assert(std::string(files.front().bytes.begin(), files.front().bytes.end()) ==
         payload);
}

void testZipInputCallbackRestoresAcrossEntries() {
  TempDirectory temporary;
  const auto archivePath = temporary.path() / "restore-read-callback.zip";
  writeStoredZip(archivePath, {"first.bin", "second.bin"});
  std::vector<archive_file::FileData> files;
  std::string error;
  assert(archive_file::readArchiveEntriesStreaming(
      archivePath, {"first.bin", "second.bin"}, [&](archive_file::FileData &&file) {
        files.push_back(std::move(file));
        return true;
      }, &error, [] { return true; }));
  assert(files.size() == 2);
  assert(files[0].path == "first.bin");
  assert(files[1].path == "second.bin");
  for (const auto &file : files) {
    assert(std::string(file.bytes.begin(), file.bytes.end()) == "entry");
  }
}

void testZipChunkedReadBoundaryIntegrity(bool deflated) {
  TempDirectory temporary;
  for (std::size_t size : {0U, 1U, 65535U, 65536U, 65537U, 1048576U}) {
    std::string payload(size, '\0');
    std::uint32_t randomState = 0x12345678u;
    for (char &byte : payload) {
      randomState ^= randomState << 13;
      randomState ^= randomState >> 17;
      randomState ^= randomState << 5;
      byte = static_cast<char>(randomState & 0xffu);
    }
    const auto archivePath =
        temporary.path() / (std::to_string(size) + ".zip");
    writeStoredZipContents(archivePath, "payload.bin", payload, deflated);

    for (int operation = 0; operation < 4; ++operation) {
      std::string error;
      std::vector<archive_file::FileData> files;
      assert(readZipFixture(archivePath, operation, files, error,
                             [] { return true; }));
      assert(error.empty());
      assert(files.size() == 1);
      assert(files.front().path == "payload.bin");
      assert(std::string(files.front().bytes.begin(),
                         files.front().bytes.end()) == payload);
    }

    std::string archiveBytes = readTestFile(archivePath);
    const auto centralOffset = archiveBytes.rfind(std::string("PK\1\2", 4));
    assert(centralOffset != std::string::npos);
    assert(centralOffset + 46 <= archiveBytes.size());
    archiveBytes[centralOffset + 16] ^= 1;
    archiveBytes[14] ^= 1;
    const auto *header =
        reinterpret_cast<const unsigned char *>(archiveBytes.data());
    const auto dataOffset = 30 + (readLeU32(header + 26) & 0xffffu) +
                            (readLeU32(header + 28) & 0xffffu);
    const auto descriptorOffset =
        dataOffset + readLeU32(header + centralOffset + 20);
    if ((header[6] & 8u) != 0) {
      assert(readLeU32(header + descriptorOffset) == 0x08074b50u);
      archiveBytes[descriptorOffset + 4] ^= 1;
    }
    const auto corruptPath =
        temporary.path() / (std::to_string(size) + "-corrupt.zip");
    std::ofstream output(corruptPath, std::ios::binary);
    assert(output);
    output.write(archiveBytes.data(),
                 static_cast<std::streamsize>(archiveBytes.size()));
    output.close();
    assert(output);

    for (bool checkpointEnabled : {false, true}) {
      archive_file::PauseCallback checkpoint;
      if (checkpointEnabled) {
        checkpoint = [] { return true; };
      }
      for (int operation = 0; operation < 4; ++operation) {
        std::vector<archive_file::FileData> files;
        std::string error;
        assert(!readZipFixture(corruptPath, operation, files, error, checkpoint));
        assert(files.empty());
        assert(error.find("CRC") != std::string::npos);
      }
    }
  }
}

// Rewrites the declared uncompressed size in the central directory of a stored
// ZIP entry to a value smaller than the actual content, simulating a lying
// central directory that under-reports an entry's real uncompressed output.
// Both the archive index and the bounded extraction stat are built from the
// central directory, so this is the field that must lie to trip the
// streaming-bound enforcement rather than the pre-gate size check.
bool understateZipUncompressedSizes(const std::filesystem::path &path,
                                    const std::string &entryPath,
                                    std::uint32_t newUncompressedSize) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    return false;
  }
  std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(input)),
                                   std::istreambuf_iterator<char>());
  input.close();
  const std::vector<unsigned char> name(entryPath.begin(), entryPath.end());

  constexpr std::uint32_t kCentralDirectorySignature = 0x02014b50u;
  std::size_t patchedEntries = 0;
  for (std::size_t offset = 0;
       (offset = static_cast<std::size_t>(std::search(
                     bytes.begin() + offset, bytes.end(), name.begin(),
                     name.end()) -
                 bytes.begin())) < bytes.size();
       ++offset) {
    if (offset < 46 ||
        readLeU32(&bytes[offset - 46]) != kCentralDirectorySignature ||
        offset - 46 + 28 > bytes.size()) {
      // The local header and other name occurrences are skipped; only the
      // central directory entry carries the declared uncompressed size.
      if (offset + 1 >= bytes.size()) {
        break;
      }
      continue;
    }
    writeLeU32(&bytes[offset - 46 + 24], newUncompressedSize);
    ++patchedEntries;
  }
  if (patchedEntries != 1) {
    return false;
  }
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  if (!output) {
    return false;
  }
  output.write(reinterpret_cast<const char *>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
  output.close();
  return true;
}

void testZipBoundedReadStreamsFullInBoundsEntry() {
  TempDirectory temporary;
  const auto archivePath = temporary.path() / "streamed-full.zip";
  const std::string payload = "0123456789abcdef-golden-bounded-payload";
  writeStoredZipContents(archivePath, "content.bin", payload);

  std::vector<unsigned char> bytes;
  std::string error;
  assert(archive_file::readFileBounded(
      archive_file::makeVirtualPath(archivePath, "content.bin"), bytes,
      payload.size(), &error));
  assert(std::string_view(reinterpret_cast<const char *>(bytes.data()),
                          bytes.size()) == payload);

  bytes.clear();
  error.clear();
  assert(archive_file::readFileBounded(
      archive_file::makeVirtualPath(archivePath, "content.bin"), bytes, 4096,
      &error));
  assert(std::string_view(reinterpret_cast<const char *>(bytes.data()),
                          bytes.size()) == payload);
}

void testZipBoundedReadRejectsCorruptStoredPayloadWithUnchangedCrc() {
  TempDirectory temporary;
  const auto validPath = temporary.path() / "valid-pcm.zip";
  const auto corruptPath = temporary.path() / "corrupt-pcm.zip";
  std::string payload(44 + 128 * 1024, '\0');
  payload.replace(0, 4, "RIFF");
  payload.replace(8, 8, "WAVEfmt ");
  payload.replace(36, 4, "data");
  auto *header = reinterpret_cast<unsigned char *>(payload.data());
  writeLeU32(header + 4, static_cast<std::uint32_t>(payload.size() - 8));
  writeLeU32(header + 16, 16);
  payload[20] = 1;
  payload[22] = 1;
  writeLeU32(header + 24, 44100);
  writeLeU32(header + 28, 88200);
  payload[32] = 2;
  payload[34] = 16;
  writeLeU32(header + 40, static_cast<std::uint32_t>(payload.size() - 44));
  writeStoredZipContents(validPath, "preview.wav", payload);

  std::ifstream input(validPath, std::ios::binary);
  assert(input);
  std::string archiveBytes((std::istreambuf_iterator<char>(input)),
                           std::istreambuf_iterator<char>());
  const auto payloadOffset = archiveBytes.find(payload);
  assert(payloadOffset != std::string::npos);
  archiveBytes[payloadOffset + 44 + 65536] ^= 1;
  std::ofstream output(corruptPath, std::ios::binary);
  assert(output);
  output.write(archiveBytes.data(),
               static_cast<std::streamsize>(archiveBytes.size()));
  output.close();
  assert(std::filesystem::file_size(validPath) ==
         std::filesystem::file_size(corruptPath));

  std::vector<unsigned char> bytes;
  std::string error;
  const auto validVirtualPath =
      archive_file::makeVirtualPath(validPath, "preview.wav");
  assert(archive_file::readFileBounded(validVirtualPath, bytes,
                                      payload.size(), &error));
  assert(std::string(bytes.begin(), bytes.end()) == payload);
  std::vector<archive_file::Entry> entries;
  assert(archive_file::listEntries(corruptPath, entries, &error));
  assert(entries.size() == 1 && entries.front().size == payload.size());
  assert(!archive_file::readFileBounded(
      archive_file::makeVirtualPath(corruptPath, "preview.wav"), bytes,
      payload.size(), &error));
  assert(bytes.empty());
  assert(error.find("CRC") != std::string::npos);

  error.clear();
  assert(!archive_file::readFileBounded(validVirtualPath, bytes,
                                       payload.size() - 1, &error));
  assert(bytes.empty());
  assert(error.find("exceeds bounded read limit") != std::string::npos);
  std::stop_source stopped;
  stopped.request_stop();
  bytes.assign(1, 0xff);
  error.clear();
  assert(!archive_file::readFileBounded(validVirtualPath, bytes,
                                       payload.size(), &error,
                                       stopped.get_token()));
  assert(bytes.empty());
  assert(error.empty());
  assert(archive_file::readFileBounded(validVirtualPath, bytes,
                                      payload.size(), &error));
  assert(std::string(bytes.begin(), bytes.end()) == payload);
}

void testZipBoundedReadAcceptsEmptyStoredEntry() {
  TempDirectory temporary;
  const auto archivePath = temporary.path() / "empty-entry.zip";
  writeStoredZipContents(archivePath, "empty.bin", "");
  std::vector<unsigned char> bytes{0xff};
  std::string error;
  assert(archive_file::readFileBounded(
      archive_file::makeVirtualPath(archivePath, "empty.bin"), bytes, 0,
      &error));
  assert(bytes.empty());
  assert(error.empty());
}

void testChartImageBatch() {
  TempDirectory temporary;
  const auto zip = temporary.path() / "chart-images.zip";
  writeStoredZip(zip, {"STAGE.bmp", "banner.png"});
  const std::map<int, std::filesystem::path> paths = {
      {100, zip / "stage.bmp"}, {101, zip / "STAGE.bmp"}, {102, zip / "banner.png"}, {103, zip / "missing.png"}};
  struct Image { int reference; std::vector<unsigned char> bytes; };
  std::vector<Image> images;
  const auto opens = archive_file::zipStreamingOpenCountForTesting();
  assert(archive_file::readChartImageBatch(paths, images, 5, {}));
  assert(archive_file::zipStreamingOpenCountForTesting() == opens + 1);
  assert(images.size() == 3);
  std::set<int> references;
  for (const auto &image : images) {
    assert(std::string(image.bytes.begin(), image.bytes.end()) == "entry");
    references.insert(image.reference);
  }
  assert(references == std::set<int>({100, 101, 102}));
  images.clear();
  assert(archive_file::readChartImageBatch(paths, images, 4, {}) && images.empty());
  std::stop_source cancelled;
  cancelled.request_stop();
  assert(!archive_file::readChartImageBatch(paths, images, 5, cancelled.get_token()) && images.empty());
}

void testSharedVisualLookup() {
  TempDirectory temporary;
  const auto zip = temporary.path() / "visuals.zip";
  writeStoredZip(zip, {"one/bga.MP4", "one/bga.png", "one/BGA.mp4", "two/bga.TGA", "two/BGA.jpg"});
  const auto before = archive_file::indexLookupBuildCountForTesting();
  for (const auto *song : {"one", "two"}) {
    const auto lookup = archive_file::openEntryLookup(zip);
    assert(lookup);
    const auto visual = asobmshow::chart_assets::ResolveVisualAsset(std::filesystem::path(song) / "BGA.png", lookup);
    assert(visual && visual->path == std::filesystem::path(song) /
        (std::string_view(song) == "one" ? "BGA.mp4" : "BGA.jpg"));
    assert(visual->video == (std::string_view(song) == "one"));
    assert(!lookup("absent.jpg"));
    assert(archive_file::indexLookupBuildCountForTesting() == before + 1);
  }
  std::atomic_bool cancelled = true;
  assert(!archive_file::openEntryLookup(zip, nullptr, &cancelled));
}

void testBoundedReadFallsBackToAlternativeAudioExtension() {
  TempDirectory temporary;
  const auto archivePath = temporary.path() / "preview-extension.zip";
  const std::string payload = "ogg-lives-here";
  // The archive stores the audio as .ogg, but the chart references it as .wav
  // (BMS #PREVIEW quirk: the extension in the chart need not match the file).
  writeStoredZipContents(archivePath, "folder/music.ogg", payload);

  std::vector<unsigned char> bytes;
  std::string error;
  for (const auto *path : {"folder/music.png", "folder/music.txt", "folder/music.wav"}) {
    assert(!archive_file::readFileBounded(archive_file::makeVirtualPath(archivePath, path), bytes,
        payload.size(), &error));
    assert(bytes.empty() && error.find(path) != std::string::npos &&
           error.find("music.ogg") == std::string::npos && error.size() < 128);
    assert(!archive_file::readFile(archive_file::makeVirtualPath(archivePath, path), bytes));
  }
  const auto resolved = archive_file::findFileWithExtensions(
      archive_file::makeVirtualPath(archivePath, "folder/music.wav"), {"flac", "wav", "ogg", "mp3"});
  assert(resolved && archive_file::readFileBounded(*resolved, bytes, payload.size(), &error));
  assert(std::string_view(reinterpret_cast<const char *>(bytes.data()),
                          bytes.size()) == payload);
  assert(bytes == std::vector<unsigned char>(payload.begin(), payload.end()));
}

void testFileExtensionResolutionSharesPriorityAcrossStorage(bool archived) {
  TempDirectory temporary;
  const std::vector<std::string> files{
      "exact.wav", "exact.flac", "preferred.mp3", "preferred.ogg",
      "preferred.wav", "preferred.flac", "compressed.mp3", "compressed.ogg",
      "last.mp3", "extensionless.ogg", "folder/deep.song.ogg", "image.png"};
  const auto archivePath = temporary.path() / "extensions.zip";
  if (archived) {
    writeStoredZip(archivePath, files);
  } else {
    for (const auto &file : files) {
      const auto path = temporary.path() / file;
      std::filesystem::create_directories(path.parent_path());
      std::ofstream(path) << "entry";
    }
  }
  const auto storagePath = [&](const std::string &file) {
    return archived ? archive_file::makeVirtualPath(archivePath, file)
                    : temporary.path() / file;
  };
  const std::vector<std::string_view> extensions{"flac", "wav", "ogg", "mp3"};
  for (const auto &[requested, expected] : std::vector<std::pair<std::string, std::string>>{
           {"exact.wav", "exact.wav"}, {"preferred.aif", "preferred.flac"},
           {"compressed.wav", "compressed.ogg"}, {"last.wav", "last.mp3"},
           {"extensionless", "extensionless.ogg"},
           {"folder/deep.song.wav", "folder/deep.song.ogg"}}) {
    const auto resolved = archive_file::findFileWithExtensions(storagePath(requested), extensions);
    assert(resolved == storagePath(expected));
  }
  assert(!archive_file::findFileWithExtensions(storagePath("missing.wav"), extensions));
  assert(!archive_file::findFileWithExtensions(storagePath("compressed.wav"), {}));
  assert(archive_file::findFileWithExtensions(storagePath("image.bmp"), {"png"}) ==
         storagePath("image.png"));
  if (archived) {
    std::vector<std::optional<std::filesystem::path>> resolved;
    std::string error;
    assert(archive_file::resolveArchiveEntriesWithExtensions(archivePath,
        {"exact.wav", "PREFERRED.AIF", "folder/deep.song.wav", "missing.wav", "folder"},
        extensions, resolved, &error));
    assert((resolved == std::vector<std::optional<std::filesystem::path>>{
        "exact.wav", "preferred.flac", "folder/deep.song.ogg", std::nullopt, std::nullopt}));
    assert(!archive_file::resolveArchiveEntriesWithExtensions(archivePath,
        {"exact.wav"}, extensions, resolved, &error, [] { return false; }));
    assert(resolved.empty());
  }

}

void testLooseResourceCaseFallback() {
  TempDirectory temporary;
  const auto root = temporary.path();
  const auto folder = root / "Sounds";
  std::filesystem::create_directory(folder);
  std::ofstream(folder / "Kick.OGG") << "kick";
  std::ofstream(folder / std::filesystem::path(u8"音A.PNG")) << "image";
  const auto find = [&](const std::filesystem::path &path) {
    return archive_file::findFileWithExtensions(root / path, {"wav", "ogg", "png"});
  };
  const auto resolved = find("sounds/kick.wav");
  assert(resolved && std::filesystem::equivalent(*resolved, folder / "Kick.OGG"));
  const auto image = find(std::filesystem::path(u8"sounds/音a.bmp"));
  assert(image && std::filesystem::equivalent(*image, folder / std::filesystem::path(u8"音A.PNG")));
  assert(!find("sounds/missing.wav"));
  const auto oldTime = std::filesystem::last_write_time(folder);
  std::ofstream(folder / "Missing.WAV") << "new";
  std::filesystem::last_write_time(folder, oldTime); // ctime must invalidate too.
  assert(find("sounds/missing.wav"));

  // This branch runs on case-sensitive volumes (including Linux/Android).
  if (!std::filesystem::exists(folder / "kick.ogg")) {
    std::ofstream(folder / "KICK.OGG") << "other";
    assert(find("Sounds/Kick.OGG") == folder / "Kick.OGG");
    assert(find("Sounds/KICK.OGG") == folder / "KICK.OGG");
    assert(!find("sounds/kick.ogg"));
    std::filesystem::remove(folder / "KICK.OGG");
    assert(find("sounds/kick.ogg") == folder / "Kick.OGG");
  }
#ifndef _WIN32
  std::filesystem::create_directory(root / "Elsewhere");
  std::filesystem::create_directory(root / "Elsewhere" / "Child");
  std::ofstream(root / "Elsewhere" / "Tone.WAV") << "linked parent";
  std::filesystem::create_directory_symlink(root / "Elsewhere" / "Child", root / "Link");
  const auto linked = find("link/../tone.wav");
  assert(linked && std::filesystem::equivalent(*linked, root / "Elsewhere" / "Tone.WAV"));
#endif
  std::vector<std::future<void>> requests;
  for (int i = 0; i < 8; ++i) {
    requests.push_back(std::async(std::launch::async, [&] {
      for (int j = 0; j < 50; ++j) assert(find("sounds/kick.wav"));
    }));
  }
  for (auto &request : requests) request.get();
}

void testZipBoundedReadRejectsCentralDirectoryUnderstatedSize() {
  TempDirectory temporary;
  const auto archivePath = temporary.path() / "lied-central-dir.zip";
  const std::string content = "abcdefghijklmnopqrstuvwxyz012345";
  writeStoredZipContents(archivePath, "lied.bin", content);
  assert(content.size() > 7);
  assert(understateZipUncompressedSizes(archivePath, "lied.bin", 7));

  std::vector<unsigned char> bytes;
  std::string error;
  // The indexed size (7) is within the limit, so the pre-gate passes and the
  // bound must be enforced during bounded extraction; a truncated or oversized
  // buffer must not be handed back as a successful read.
  assert(!archive_file::readFileBounded(
      archive_file::makeVirtualPath(archivePath, "lied.bin"), bytes, 7,
      &error));
  assert(bytes.empty());
  assert(!error.empty());
}

void testZipForgedSizeDoesNotAllocateDeclaredPayload(bool concurrent) {
  TempDirectory temporary;
  const auto path = temporary.path() / "forged-size.zip";
  writeStoredZipContents(path, "chart.bms", "#TITLE small chart\n", true);
  constexpr std::size_t forgedBytes = 32 * 1024 * 1024;
  assert(understateZipUncompressedSizes(path, "chart.bms", forgedBytes));
  std::vector<archive_file::Entry> entries;
  std::string error;
  assert(archive_file::listEntries(path, entries, &error));
  assert(entries.size() == 1 && entries.front().size == forgedBytes);
  bounded_allocation_probe::rejectedEntrySize = forgedBytes;
  bounded_allocation_probe::rejectedAllocations = 0;
  bounded_allocation_probe::allocationFailureKind = 1;
  bounded_allocation_probe::rejectEntryAllocation = true;
  const auto checkpoint = [] {
    bounded_allocation_probe::rejectEntryAllocation = true;
    return true;
  };
  std::atomic_size_t received = 0;
  const auto consume = [&](archive_file::FileData &&) { ++received; return true; };
  bool read = false;
  bool threw = false;
  try {
    read = concurrent ? archive_file::readArchiveEntriesConcurrently(
        path, {"chart.bms"}, consume, 2, forgedBytes * 2 + 65536, &error, checkpoint)
        : archive_file::readArchiveEntriesStreaming(
            path, {"chart.bms"}, consume, &error, checkpoint);
  } catch (const std::bad_alloc &) {
    threw = true;
  }
  bounded_allocation_probe::rejectEntryAllocation = false;
  bounded_allocation_probe::rejectedEntrySize = 0;
  assert(!threw && bounded_allocation_probe::rejectedAllocations == 0);
  assert(!read && received == 0 && !error.empty());
}

void testBoundedReadRejectsOversizedSevenZipEntry() {
  TempDirectory temporary;
  const auto archivePath = temporary.path() / "bounded.7z";
  const std::string payload = "seven zip bounded read regression payload 12345";
  writeSevenZip(archivePath, payload);

  std::vector<unsigned char> bytes;
  std::string error;
  assert(archive_file::readFileBounded(
      archive_file::makeVirtualPath(archivePath, "readme.txt"), bytes,
      payload.size(), &error));
  assert(std::string_view(reinterpret_cast<const char *>(bytes.data()),
                          bytes.size()) == payload);

  bytes.clear();
  error.clear();
  assert(!archive_file::readFileBounded(
      archive_file::makeVirtualPath(archivePath, "readme.txt"), bytes,
      payload.size() - 1U, &error));
  assert(bytes.empty());
  assert(error.find("exceeds bounded read limit") != std::string::npos);
}

void testBzipZipFallbackUsesNamesAfterFilteredMetadata() {
  // Python zipfile ZIP_BZIP2: .DS_Store precedes two supported media paths.
  // miniz indexes the raw positions 1 and 2; libarchive skips .DS_Store.
  constexpr unsigned char fixture[] = {
      0x50,0x4b,0x03,0x04,0x2e,0x00,0x00,0x00,0x0c,0x00,0x00,0x00,0x21,0x5c,0x14,0x34,
      0x14,0x4f,0x2b,0x00,0x00,0x00,0x08,0x00,0x00,0x00,0x09,0x00,0x00,0x00,0x2e,0x44,
      0x53,0x5f,0x53,0x74,0x6f,0x72,0x65,0x42,0x5a,0x68,0x39,0x31,0x41,0x59,0x26,0x53,
      0x59,0x01,0xfe,0xbf,0xbc,0x00,0x00,0x02,0x81,0x80,0x26,0x02,0x04,0x00,0x20,0x00,
      0x30,0xcd,0x00,0xc1,0xa0,0xad,0x21,0x38,0xbb,0x92,0x29,0xc2,0x84,0x80,0x0f,0xf5,
      0xfd,0xe0,0x50,0x4b,0x03,0x04,0x2e,0x00,0x00,0x00,0x0c,0x00,0x00,0x00,0x21,0x5c,
      0x57,0xee,0x71,0x92,0x2a,0x00,0x00,0x00,0x05,0x00,0x00,0x00,0x09,0x00,0x00,0x00,
      0x66,0x69,0x72,0x73,0x74,0x2e,0x77,0x61,0x76,0x42,0x5a,0x68,0x39,0x31,0x41,0x59,
      0x26,0x53,0x59,0xb2,0x39,0x0b,0xdd,0x00,0x00,0x00,0x01,0x80,0x01,0x20,0x1c,0x00,
      0x20,0x00,0x21,0x83,0x41,0x9a,0x02,0x5c,0x71,0x77,0x24,0x53,0x85,0x09,0x0b,0x23,
      0x90,0xbd,0xd0,0x50,0x4b,0x03,0x04,0x2e,0x00,0x00,0x00,0x0c,0x00,0x00,0x00,0x21,
      0x5c,0x69,0x11,0x1f,0xb6,0x2a,0x00,0x00,0x00,0x06,0x00,0x00,0x00,0x0a,0x00,0x00,
      0x00,0x73,0x65,0x63,0x6f,0x6e,0x64,0x2e,0x77,0x61,0x76,0x42,0x5a,0x68,0x39,0x31,
      0x41,0x59,0x26,0x53,0x59,0x26,0x8a,0x02,0x34,0x00,0x00,0x02,0x81,0x80,0x0e,0x01,
      0x88,0x00,0x20,0x00,0x22,0x18,0x68,0x30,0x07,0x02,0x98,0x5d,0xc9,0x14,0xe1,0x42,
      0x40,0x9a,0x28,0x08,0xd0,0x50,0x4b,0x01,0x02,0x2e,0x03,0x2e,0x00,0x00,0x00,0x0c,
      0x00,0x00,0x00,0x21,0x5c,0x14,0x34,0x14,0x4f,0x2b,0x00,0x00,0x00,0x08,0x00,0x00,
      0x00,0x09,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x80,0x01,0x00,
      0x00,0x00,0x00,0x2e,0x44,0x53,0x5f,0x53,0x74,0x6f,0x72,0x65,0x50,0x4b,0x01,0x02,
      0x2e,0x03,0x2e,0x00,0x00,0x00,0x0c,0x00,0x00,0x00,0x21,0x5c,0x57,0xee,0x71,0x92,
      0x2a,0x00,0x00,0x00,0x05,0x00,0x00,0x00,0x09,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
      0x00,0x00,0x00,0x00,0x80,0x01,0x52,0x00,0x00,0x00,0x66,0x69,0x72,0x73,0x74,0x2e,
      0x77,0x61,0x76,0x50,0x4b,0x01,0x02,0x2e,0x03,0x2e,0x00,0x00,0x00,0x0c,0x00,0x00,
      0x00,0x21,0x5c,0x69,0x11,0x1f,0xb6,0x2a,0x00,0x00,0x00,0x06,0x00,0x00,0x00,0x0a,
      0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x80,0x01,0xa3,0x00,0x00,
      0x00,0x73,0x65,0x63,0x6f,0x6e,0x64,0x2e,0x77,0x61,0x76,0x50,0x4b,0x05,0x06,0x00,
      0x00,0x00,0x00,0x03,0x00,0x03,0x00,0xa6,0x00,0x00,0x00,0xf5,0x00,0x00,0x00,0x00,
      0x00,
  };
  TempDirectory temporary;
  const auto path = temporary.path() / "metadata-bzip.zip";
  {
    std::ofstream output(path, std::ios::binary);
    output.write(reinterpret_cast<const char *>(fixture), sizeof(fixture));
  }
  std::vector<archive_file::Entry> entries;
  assert(archive_file::listEntries(path, entries) && entries.size() == 2);
  assert(entries[0].order == 1 && entries[1].order == 2);
  const std::vector<std::filesystem::path> paths{"first.wav", "second.wav"};
  std::vector<std::string> contents;
  const auto consume = [&](archive_file::FileData &&file) {
    contents.emplace_back(file.bytes.begin(), file.bytes.end());
    return true;
  };
  std::string error;
  assert(archive_file::readArchiveEntriesStreamingBounded(path, paths, consume, 6, &error));
  assert((contents == std::vector<std::string>{"first", "second"}));
  contents.clear();
  archive_file::BoundedArchiveReader retained(path);
  assert(retained.read(paths, consume, 6, &error));
  assert((contents == std::vector<std::string>{"first", "second"}));
  contents.clear();
  assert(archive_file::readArchiveEntriesStreaming(path, paths, consume, &error));
  assert((contents == std::vector<std::string>{"first", "second"}));
  std::vector<archive_file::FileData> files;
  assert(archive_file::readArchiveEntries(path, paths, files, &error) && files.size() == 2);
  assert(std::string(files[0].bytes.begin(), files[0].bytes.end()) == "first");
  assert(std::string(files[1].bytes.begin(), files[1].bytes.end()) == "second");
  assert(archive_file::readArchiveEntriesInRange(path, paths, {2, 2}, files, &error));
  assert(files.size() == 1 && files.front().path == "second.wav");
  assert(std::string(files.front().bytes.begin(), files.front().bytes.end()) == "second");
  contents.clear();
  assert(!retained.read(paths, consume, 4, &error) && contents.empty());
  unsigned callbacks = 0;
  assert(!archive_file::readArchiveEntriesStreaming(path, paths,
      [&](auto &&) { ++callbacks; return false; }, &error));
  assert(callbacks == 1);
}

void testBzipZipFallbackStopsBeforeOversizedAllocation() {
  constexpr unsigned char fixture[] = {
      0x50,0x4b,0x03,0x04,0x2e,0x00,0x00,0x00,0x0c,0x00,0x61,0xae,0x28,0x5d,0xc9,0xbe,
      0xf6,0x81,0x30,0x00,0x00,0x00,0x00,0x00,0x10,0x00,0x0b,0x00,0x00,0x00,0x61,0x72,
      0x74,0x77,0x6f,0x72,0x6b,0x2e,0x70,0x6e,0x67,0x42,0x5a,0x68,0x39,0x31,0x41,0x59,
      0x26,0x53,0x59,0x6d,0xc2,0x25,0x57,0x00,0x08,0x0a,0x44,0x00,0x80,0x04,0x20,0x00,
      0x00,0x08,0x20,0x00,0x30,0xcc,0x05,0x49,0xea,0x71,0x06,0x01,0x40,0x60,0x1e,0x2e,
      0xe4,0x8a,0x70,0xa1,0x20,0xdb,0x84,0x4a,0xae,0x50,0x4b,0x01,0x02,0x2e,0x03,0x2e,
      0x00,0x00,0x00,0x0c,0x00,0x61,0xae,0x28,0x5d,0xc9,0xbe,0xf6,0x81,0x30,0x00,0x00,
      0x00,0x00,0x00,0x10,0x00,0x0b,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
      0x00,0x80,0x01,0x00,0x00,0x00,0x00,0x61,0x72,0x74,0x77,0x6f,0x72,0x6b,0x2e,0x70,
      0x6e,0x67,0x50,0x4b,0x05,0x06,0x00,0x00,0x00,0x00,0x01,0x00,0x01,0x00,0x39,0x00,
      0x00,0x00,0x59,0x00,0x00,0x00,0x00,0x00};
  TempDirectory temporary;
  const auto valid = temporary.path() / "valid-bzip.zip";
  const auto forged = temporary.path() / "forged-bzip.zip";
  for (const auto &path : {valid, forged}) {
    std::ofstream output(path, std::ios::binary);
    output.write(reinterpret_cast<const char *>(fixture), sizeof(fixture));
  }
  assert(understateZipUncompressedSizes(forged, "artwork.png", 1));
  {
    std::fstream output(forged, std::ios::binary | std::ios::in | std::ios::out);
    const unsigned char declaredSize[] = {1, 0, 0, 0};
    output.seekp(22);
    output.write(reinterpret_cast<const char *>(declaredSize), sizeof(declaredSize));
  }
  std::vector<archive_file::Entry> entries;
  std::string error;
  assert(archive_file::listEntries(forged, entries, &error));
  assert(entries.size() == 1 && entries.front().size == 1);
  for (const std::size_t budget : {128u * 1024u, 350000u}) {
    std::vector<unsigned char> bytes;
    bounded_allocation_probe::largest = 0;
    bounded_allocation_probe::enabled = true;
    const bool succeeded = archive_file::readFileBounded(
        archive_file::makeVirtualPath(forged, "artwork.png"), bytes, budget, &error);
    bounded_allocation_probe::enabled = false;
    std::cerr << "BZIP2 fallback largest allocation: "
              << bounded_allocation_probe::largest << " budget: " << budget
              << " error: " << error << '\n';
    assert(!succeeded && bytes.empty());
    assert(bounded_allocation_probe::largest <= budget);
    // Updated libarchive rejects the understated size before emitting a block
    // to our bounded accumulator. The output and allocation guarantees remain.
    assert(error.find("larger than the declared entry size") != std::string::npos);
    bool consumed = false;
    bounded_allocation_probe::largest = 0;
    bounded_allocation_probe::enabled = true;
    const bool streamed = archive_file::readArchiveEntriesStreamingBounded(
        forged, {"artwork.png"}, [&](archive_file::FileData &&) { consumed = true; return true; }, budget, &error);
    bounded_allocation_probe::enabled = false;
    assert(!streamed && !consumed && bounded_allocation_probe::largest <= budget);
    archive_file::UnzipBudget unzipBudget{.limits = {.maximumWorkers = 1, .maximumMemoryBytes = budget}};
    std::filesystem::path outputFolder;
    bounded_allocation_probe::largest = 0;
    bounded_allocation_probe::enabled = true;
    const auto unzipped = archive_file::unzipArchiveFully(forged, temporary.path() / std::to_string(budget),
        &error, nullptr, nullptr, nullptr, false,
        [&](const auto &folder, const auto &) { outputFolder = folder; return true; }, &unzipBudget);
    bounded_allocation_probe::enabled = false;
    // Full unzip streams to disk within the memory budget. A forged size can
    // fail after partial writes, but must never certify the output as complete.
    assert(!unzipped && bounded_allocation_probe::largest <= budget);
    assert(error.find("larger than the declared entry size") != std::string::npos);
    assert(std::filesystem::exists(outputFolder / ".asobmashow_unzip_incomplete"));
    assert(!std::filesystem::exists(outputFolder / ".asobmashow_unzip_complete"));
    assert(std::filesystem::exists(forged));
  }
  std::vector<unsigned char> bytes;
  assert(archive_file::readFileBounded(
      archive_file::makeVirtualPath(valid, "artwork.png"), bytes, 1048576, &error));
  assert(bytes.size() == 1048576);
  assert(std::ranges::all_of(bytes, [](unsigned char value) { return value == 'A'; }));
  const auto corrupt = temporary.path() / "corrupt-bzip.zip";
  {
    auto corruptedFixture = std::to_array(fixture);
    corruptedFixture[14] ^= 1;
    corruptedFixture[105] ^= 1;
    std::ofstream output(corrupt, std::ios::binary);
    output.write(reinterpret_cast<const char *>(corruptedFixture.data()),
                 corruptedFixture.size());
  }
  assert(!archive_file::readFileBounded(
      archive_file::makeVirtualPath(corrupt, "artwork.png"), bytes, 1048576, &error));
  assert(bytes.empty());
  assert(!archive_file::readFileBounded(
      archive_file::makeVirtualPath(forged, "artwork.png"), bytes, 1048576, &error));
  assert(bytes.empty());
  assert(error.find("exceeds bounded read limit") == std::string::npos);
  std::vector<unsigned char> cancelledBytes;
  std::stop_source stop;
  bounded_allocation_probe::cancelOnChunk = &stop;
  const bool cancelledRead = archive_file::readFileBounded(
      archive_file::makeVirtualPath(valid, "artwork.png"), cancelledBytes,
      1048576, &error, stop.get_token());
  bounded_allocation_probe::cancelOnChunk = nullptr;
  assert(stop.stop_requested());
  assert(!cancelledRead && cancelledBytes.empty());
}

void testIndependentSevenZipCacheMissesOpenConcurrently() {
  TempDirectory temporary;
  const auto firstPath = temporary.path() / "first.7z";
  const auto secondPath = temporary.path() / "second.7z";
  writeSevenZip(firstPath, "first");
  writeSevenZip(secondPath, "second");

  std::mutex barrierMutex;
  std::condition_variable barrierCv;
  int arrived = 0;
  bool timedOut = false;
  std::atomic_bool firstListed{false};
  std::atomic_bool secondListed{false};

  auto listOne = [&](const std::filesystem::path &path,
                     std::atomic_bool &listedResult) {
    int pauseCalls = 0;
    std::vector<archive_file::Entry> entries;
    std::string error;
    const bool listed = archive_file::listEntries(
        path, entries, &error, [&] {
          if (++pauseCalls != 3) {
            return true;
          }
          std::unique_lock lock(barrierMutex);
          ++arrived;
          barrierCv.notify_all();
          if (!barrierCv.wait_for(lock, 2s, [&] { return arrived == 2; })) {
            timedOut = true;
            barrierCv.notify_all();
          }
          return true;
        });
    listedResult.store(listed && entries.size() == 1,
                       std::memory_order_release);
  };

  std::thread first(listOne, std::cref(firstPath), std::ref(firstListed));
  std::thread second(listOne, std::cref(secondPath), std::ref(secondListed));
  first.join();
  second.join();

  assert(firstListed.load(std::memory_order_acquire));
  assert(secondListed.load(std::memory_order_acquire));
  assert(arrived == 2);
  assert(!timedOut);

  const auto logLines = archive_file::debugLogLines();
  const auto sevenZipIndexes = std::count_if(
      logLines.begin(), logLines.end(), [](const std::string &line) {
        return line.find("Indexed archive with 7-Zip SDK:") !=
               std::string::npos;
      });
  assert(sevenZipIndexes == 2);
}

void testSevenZipReadUsesCurrentOperationPauseCallback() {
  TempDirectory temporary;
  const auto archivePath = temporary.path() / "sound.7z";
  std::string soundData(3 * 1024 * 1024, '\0');
  std::uint32_t randomState = 0x9e3779b9u;
  for (char &byte : soundData) {
    randomState ^= randomState << 13;
    randomState ^= randomState >> 17;
    randomState ^= randomState << 5;
    byte = static_cast<char>(randomState & 0xffu);
  }
  writeSevenZip(archivePath, soundData);

  std::atomic_bool indexingActive{true};
  std::vector<archive_file::Entry> entries;
  std::string error;
  assert(archive_file::listEntries(archivePath, entries, &error, [&] {
    return indexingActive.load(std::memory_order_acquire);
  }));
  assert(entries.size() == 1);

  indexingActive.store(false, std::memory_order_release);
  std::vector<archive_file::FileData> files;
  const archive_file::EntryRange range{.start = entries.front().order,
                                       .end = entries.front().order};
  assert(archive_file::readArchiveEntriesInRange(
      archivePath, {"readme.txt"}, range, files, &error,
      [] { return true; }));
  assert(files.size() == 1);
  const std::string contents(files.front().bytes.begin(),
                             files.front().bytes.end());
  assert(contents == soundData);

  const auto logLines = archive_file::debugLogLines();
  assert(std::any_of(logLines.begin(), logLines.end(), [&](const auto &line) {
    return line.find("Read archive range via 7-Zip SDK:") !=
               std::string::npos &&
           line.find(archivePath.filename().string()) != std::string::npos;
  }));
}

void testEncodedHeaderSevenZipUsesSdk() {
  const std::filesystem::path payloadPath = "encoded-header-payload.txt";
  for (std::string_view fixtureName : {"encoded-header-lzma.7z",
                                       "encoded-header-lzma2.7z"}) {
    const auto fixture = std::filesystem::path(__FILE__).parent_path() /
                         "fixtures/archive" / fixtureName;

    std::vector<archive_file::Entry> entries;
    std::string error;
    assert(archive_file::listEntries(fixture, entries, &error));
    assert(entries.size() == 1);
    assert(entries.front().path == payloadPath);

    std::vector<archive_file::FileData> files;
    assert(archive_file::readArchiveEntries(fixture, {payloadPath}, files,
                                            &error));
    assert(files.size() == 1);
    assert(files.front().path == payloadPath);
    const std::string payload(files.front().bytes.begin(),
                              files.front().bytes.end());
    assert(payload == "compressed-header-payload\n");

    const auto logLines = archive_file::debugLogLines();
    const auto hasFixtureLog = [&](std::string_view prefix) {
      return std::any_of(logLines.begin(), logLines.end(),
                         [&](const auto &line) {
                           return line.find(prefix) != std::string::npos &&
                                  line.find(fixtureName) != std::string::npos;
                         });
    };
    assert(hasFixtureLog("Indexed archive with 7-Zip SDK:"));
    assert(hasFixtureLog("Read archive batch via 7-Zip SDK:"));
  }
}

void testDeltaFilteredSevenZipUsesSdk() {
  TempDirectory temporary;
  const auto archivePath = temporary.path() / "delta-lzma2.7z";
  std::ofstream output(archivePath, std::ios::binary | std::ios::trunc);
  assert(output);
  output.write(reinterpret_cast<const char *>(kDeltaLzma2SevenZip.data()),
               static_cast<std::streamsize>(kDeltaLzma2SevenZip.size()));
  output.close();

  const std::filesystem::path payloadPath = "delta-sound.wav";
  std::vector<archive_file::Entry> entries;
  std::string error;
  assert(archive_file::listEntries(archivePath, entries, &error));
  assert(entries.size() == 1);
  assert(entries.front().path == payloadPath);

  const archive_file::EntryRange range{.start = entries.front().order,
                                       .end = entries.front().order};
  std::vector<archive_file::FileData> files;
  assert(archive_file::readArchiveEntriesInRange(
      archivePath, {payloadPath}, range, files, &error));
  assert(files.size() == 1);
  const std::string_view payload(
      reinterpret_cast<const char *>(files.front().bytes.data()),
      files.front().bytes.size());
  assert(payload == kDeltaSoundPayload);

  const auto logLines = archive_file::debugLogLines();
  assert(std::any_of(logLines.begin(), logLines.end(), [&](const auto &line) {
    return line.find("Read archive range via 7-Zip SDK:") !=
               std::string::npos &&
           line.find(archivePath.filename().string()) != std::string::npos;
  }));
}

void testBoundedStreamingRejectsOversizedPayload() {
  TempDirectory temporary;
  const auto path = temporary.path() / "bounded.zip";
  writeStoredZipContents(path, "payload.bin", std::string(128 * 1024, 'x'), true);
  std::string error;
  std::size_t received = 0;
  const auto consume = [&](archive_file::FileData &&file) {
    ++received;
    assert(file.bytes.size() <= 128 * 1024);
    return true;
  };
  assert(!archive_file::readArchiveEntriesStreamingBounded(path, {"payload.bin"}, consume, 1024, &error));
  assert(received == 0 && !error.empty());
  assert(archive_file::readArchiveEntriesStreamingBounded(path, {"payload.bin"}, consume, 128 * 1024, &error));
  assert(received == 1);
  archive_file::clearArchiveIndexCacheForTesting();
  assert(understateZipUncompressedSizes(path, "payload.bin", 1));
  assert(!archive_file::readArchiveEntriesStreamingBounded(path, {"payload.bin"}, consume, 1024, &error));
  assert(received == 1);
}

void testConcurrentReaderRejectsOversizedPayload() {
  TempDirectory temporary;
  const auto path = temporary.path() / "bounded-concurrent.zip";
  writeStoredZipContents(path, "payload.bin", std::string(128 * 1024, 'x'), true);
  std::atomic_size_t received = 0;
  std::string error;
  assert(!archive_file::readArchiveEntriesConcurrently(path, {"payload.bin"},
      [&](archive_file::FileData &&) { ++received; return true; }, 2, 1024, &error));
  assert(received == 0 && !error.empty());
}

void testConcurrentStoredZipFitsExactBudget() {
  TempDirectory temporary;
  const auto path = temporary.path() / "exact-budget.zip";
  const std::string payload(128 * 1024, 'x');
  writeStoredZipContents(path, "payload.bin", payload);
  std::size_t received = 0;
  std::string error;
  assert(archive_file::readArchiveEntriesConcurrently(
      path, {"payload.bin"}, [&](archive_file::FileData &&file) {
        assert(std::string(file.bytes.begin(), file.bytes.end()) == payload);
        ++received;
        return true;
      }, 2, payload.size(), &error));
  assert(received == 1);
}

void testConcurrentDeflatedZipAccountsForOutputGrowth() {
  TempDirectory temporary;
  const auto path = temporary.path() / "growth-budget.zip";
  const std::string payload(256 * 1024 + 1, 'x');
  writeStoredZipContents(path, "payload.bin", payload, true);
  std::size_t received = 0;
  const auto consume = [&](archive_file::FileData &&file) {
    assert(std::string(file.bytes.begin(), file.bytes.end()) == payload);
    ++received;
    return true;
  };
  std::string error;
  // During growth the old output allocation remains live alongside the new
  // one. A budget that fits only the final output and input scratch is too small.
  assert(!archive_file::readArchiveEntriesConcurrently(
      path, {"payload.bin"}, consume, 2, payload.size() + 65536, &error));
  assert(received == 0);
  assert(archive_file::readArchiveEntriesConcurrently(
      path, {"payload.bin"}, consume, 2, payload.size() * 2 + 65536, &error));
  assert(received == 1);
}

void testConcurrentDeflatedZipBoundedScratch() {
  TempDirectory temporary;
  const auto path = temporary.path() / "bounded-deflate.zip";
  const std::string payload(65537, 'x');
  // More than 5 MiB of valid compressed input, including a long suffix that
  // must still be consumed after the output buffer is full.
  writeZipWithEmptyDeflateBlocks(path, payload, false);
  std::string error;
  std::size_t received = 0;
  const auto caller = std::this_thread::get_id();
  assert(archive_file::readArchiveEntriesConcurrently(
      path, {"payload.bin"}, [&](archive_file::FileData &&file) {
        bounded_allocation_probe::enabled = false;
        assert(bounded_allocation_probe::largest <= payload.size());
        assert(std::string(file.bytes.begin(), file.bytes.end()) == payload);
        ++received;
        return true;
      }, 2, payload.size() + 64 * 1024, &error, [&] {
        if (std::this_thread::get_id() != caller) {
          bounded_allocation_probe::enabled = true;
        }
        return true;
      }));
  assert(received == 1);
  assert(!archive_file::readArchiveEntriesConcurrently(
      path, {"payload.bin"}, [](archive_file::FileData &&) {
        assert(false && "Entry exceeds the output-plus-scratch budget");
        return true;
      }, 2, payload.size() + 64 * 1024 - 1, &error));
}

void testConcurrentMappedZipNeedsNoCompressedAllocation() {
  TempDirectory temporary;
  const auto path = temporary.path() / "mapped-deflate.zip";
  const std::string payload(128 * 1024 + 1, 'x');
  writeZipWithEmptyDeflateBlocks(path, payload, true);
  const auto caller = std::this_thread::get_id();
  bounded_allocation_probe::rejectedEntrySize = 64 * 1024;
  bounded_allocation_probe::rejectedAllocations = 0;
  bounded_allocation_probe::allocationFailureKind = 1;
  std::size_t received = 0;
  std::string error;
  const bool read = archive_file::readArchiveEntriesConcurrently(
      path, {"payload.bin"}, [&](archive_file::FileData &&file) {
        bounded_allocation_probe::rejectEntryAllocation = false;
        assert(std::string(file.bytes.begin(), file.bytes.end()) == payload);
        ++received;
        return true;
      }, 2, payload.size() + 64 * 1024, &error, [&] {
        bounded_allocation_probe::rejectEntryAllocation =
            std::this_thread::get_id() != caller;
        return true;
      });
  bounded_allocation_probe::rejectEntryAllocation = false;
  bounded_allocation_probe::rejectedEntrySize = 0;
  assert(read && received == 1);
  assert(bounded_allocation_probe::rejectedAllocations == 0);
}

void testConcurrentZipFallbackTruncatedDuringRead() {
  archive_file::setZipMappingEnabledForTesting(false);
  TempDirectory temporary;
  const auto path = temporary.path() / "truncated-deflate.zip";
  const std::string payload(128 * 1024 + 1, 'x');
  writeZipWithEmptyDeflateBlocks(path, payload, true);
  bounded_allocation_probe::observedEntry = nullptr;
  bounded_allocation_probe::observedEntrySize = payload.size();
  std::atomic_bool truncated = false;
  std::string error;
  assert(!archive_file::readArchiveEntriesConcurrently(
      path, {"payload.bin"}, [](archive_file::FileData &&) {
        assert(false && "Truncated ZIP must not deliver an entry");
        return true;
      }, 2, 16 * 1024 * 1024, &error, [&] {
        if (bounded_allocation_probe::observedEntry && !truncated.exchange(true)) {
          std::filesystem::resize_file(path, 0);
        }
        return true;
      }));
  bounded_allocation_probe::observedEntrySize = 0;
  bounded_allocation_probe::observedEntry = nullptr;
  archive_file::setZipMappingEnabledForTesting(true);
  assert(truncated && !error.empty());
}

void testConcurrentOversizedEntries(const std::string &format, int allocationFailure = 0) {
  TempDirectory temporary;
  const bool zip = format == "stored" || format == "deflated";
  constexpr std::size_t rar5EntryBytes = 1024 * 1024;
  constexpr int parallelRar5EntryCount = 513;
  static_assert(parallelRar5EntryCount * rar5EntryBytes > 512U * 1024U * 1024U);
  const auto path = temporary.path() / (zip ? "oversized.zip" : "oversized.rar");
  std::vector<std::filesystem::path> paths;
  if (zip) {
    auto writer = makeArchiveWriteHandle();
    assert(archive_write_set_format_zip(writer.get()) == ARCHIVE_OK);
    assert(archive_write_set_options(writer.get(), format == "stored"
        ? "zip:compression=store" : "zip:compression=deflate") == ARCHIVE_OK);
    assert(archive_write_open_filename(writer.get(), path.string().c_str()) == ARCHIVE_OK);
    for (int index = 0; index < 8; ++index) {
      const std::string name = std::to_string(index) + ".bin";
      paths.emplace_back(name);
      // Include empty entries to check that zero-byte reservations cannot
      // overlap an oversized entry's callback.
      const std::string payload(index % 2 == 0 ? 4096 : 0, 'x');
      ArchiveEntryHandle entry(archive_entry_new(), archive_entry_free);
      archive_entry_set_pathname(entry.get(), name.c_str());
      archive_entry_set_filetype(entry.get(), AE_IFREG);
      archive_entry_set_size(entry.get(), payload.size());
      assert(archive_write_header(writer.get(), entry.get()) == ARCHIVE_OK);
      assert(archive_write_data(writer.get(), payload.data(), payload.size()) ==
             static_cast<la_ssize_t>(payload.size()));
      assert(archive_write_finish_entry(writer.get()) == ARCHIVE_OK);
    }
    assert(archive_write_close(writer.get()) == ARCHIVE_OK);
  } else {
    std::ofstream output(path, std::ios::binary);
    if (format == "rar4") {
      output.write(reinterpret_cast<const char *>(archive_rar_fixtures::rar4),
                   sizeof(archive_rar_fixtures::rar4));
      paths = {"test.txt", "testdir/test.txt"};
    } else if (format == "rar5-parallel") {
      // Repeat a valid independent 1 MiB member with unique names to exceed
      // the 512 MiB single-handle threshold without a large on-disk fixture.
      const auto *fixture = archive_rar_fixtures::nonSolid;
      output.write(reinterpret_cast<const char *>(fixture), 25);
      for (int index = 0; index < parallelRar5EntryCount; ++index) {
        std::vector<unsigned char> member(fixture + 25, fixture + 123);
        const std::string number = std::to_string(index);
        const std::string name = "f" + std::string(4 - number.size(), '0') + number + ".bin";
        paths.emplace_back(name);
        std::copy(name.begin(), name.end(), member.begin() + 29);
        std::uint32_t crc = 0xffffffffu;
        for (std::size_t offset = 4; offset < 38; ++offset) {
          crc ^= member[offset];
          for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1u) ^ ((crc & 1u) ? 0xedb88320u : 0u);
        }
        writeLeU32(member.data(), crc ^ 0xffffffffu);
        output.write(reinterpret_cast<const char *>(member.data()), member.size());
      }
      output.write(reinterpret_cast<const char *>(fixture + 417), 8);
    } else {
      const auto *fixture = format == "rar5-solid"
          ? archive_rar_fixtures::solid : archive_rar_fixtures::nonSolid;
      output.write(reinterpret_cast<const char *>(fixture),
                   sizeof(archive_rar_fixtures::nonSolid));
      paths = {"file0.bin", "file1.bin", "file2.bin", "file3.bin"};
    }
  }

  if (allocationFailure != 0) {
    std::vector<archive_file::Entry> entries;
    std::string error;
    assert(archive_file::listEntries(path, entries, &error));
    const auto caller = std::this_thread::get_id();
    std::atomic_size_t receivedNonempty = 0;
    bounded_allocation_probe::rejectedEntrySize = zip ? 4096 :
        format == "rar4" ? 20 : rar5EntryBytes;
    bounded_allocation_probe::allocationFailureKind = allocationFailure;
    bounded_allocation_probe::rejectedAllocations = 0;
    const bool read = archive_file::readArchiveEntriesConcurrently(
        path, paths, [&](archive_file::FileData &&file) {
          if (!file.bytes.empty()) ++receivedNonempty;
          return true;
        }, 4, 1, &error, [&] {
          // Direct ZIP/RAR4 and large RAR5 run on worker threads. Small/solid
          // RAR5 uses the SDK on this thread, with the same no-throw callbacks.
          bounded_allocation_probe::rejectEntryAllocation =
              std::this_thread::get_id() != caller ||
              format == "rar5" || format == "rar5-solid";
          return true;
        }, archive_file::ConcurrentReadMemoryPolicy::AllowSingleOversizedEntry);
    bounded_allocation_probe::rejectEntryAllocation = false;
    bounded_allocation_probe::rejectedEntrySize = 0;
    assert(bounded_allocation_probe::rejectedAllocations > 0);
    assert(!read && !error.empty() && receivedNonempty == 0);
    // The failed read must release its SDK handle and reservations so another
    // read of the same archive can deliver an entry and cancel normally.
    std::atomic_bool recovered = false;
    error.clear();
    assert(!archive_file::readArchiveEntriesConcurrently(
        path, paths, [&](archive_file::FileData &&file) {
          if (file.bytes.empty()) return true;
          recovered = true;
          return false;
        }, 4, 1, &error, nullptr,
        archive_file::ConcurrentReadMemoryPolicy::AllowSingleOversizedEntry));
    assert(recovered && error == "Archive file consumer cancelled.");
    return;
  }

  // Keep every byte of the 513 MiB parallel-dispatch regression covered without
  // running an unoptimized predicate once per byte in the test executable.
  std::array<std::string, 4> expectedRar5Payloads;
  if (!zip && format != "rar4") {
    const std::size_t count = format == "rar5-parallel" ? 1 : 4;
    for (std::size_t index = 0; index < count; ++index) {
      expectedRar5Payloads[index].assign(rar5EntryBytes, static_cast<char>('a' + index));
    }
  }

  std::atomic_int active = 0;
  std::atomic_bool oversizedActive = false;
  std::mutex receivedMutex;
  std::set<std::filesystem::path> received;
  std::string error;
  const auto consume = [&](archive_file::FileData &&file) {
    const bool oversized = file.bytes.size() > 1;
    const auto count = ++active;
    if (oversized) {
      assert(count == 1);
      assert(!oversizedActive.exchange(true));
    } else {
      assert(!oversizedActive.load());
    }
    if (zip) {
      const bool empty = (file.path.string().front() - '0') % 2 != 0;
      assert(file.bytes.size() == (empty ? 0 : 4096));
      assert(std::all_of(file.bytes.begin(), file.bytes.end(), [](auto b) { return b == 'x'; }));
    } else if (format == "rar4") {
      assert(std::string(file.bytes.begin(), file.bytes.end()) == "test text document\r\n");
    } else {
      const auto index = format == "rar5-parallel" ? 0 : file.path.string()[4] - '0';
      assert(index >= 0 && index < static_cast<int>(expectedRar5Payloads.size()));
      assert(file.bytes.size() == rar5EntryBytes);
      assert(std::string_view(reinterpret_cast<const char *>(file.bytes.data()),
                             file.bytes.size()) == expectedRar5Payloads[index]);
    }
    std::this_thread::sleep_for(1ms);
    {
      std::lock_guard lock(receivedMutex);
      assert(received.insert(file.path).second);
    }
    if (oversized) oversizedActive = false;
    --active;
    return true;
  };
  const bool read = archive_file::readArchiveEntriesConcurrently(
      path, paths, consume, 4, 1, &error, nullptr,
      archive_file::ConcurrentReadMemoryPolicy::AllowSingleOversizedEntry);
  if (!read) std::cerr << format << ": " << error << '\n';
  assert(read && received.size() == paths.size());

  // The default policy must still reject the same nonempty entries before
  // invoking their consumers, including RAR5's single-handle optimization.
  std::atomic_size_t receivedNonempty = 0;
  assert(!archive_file::readArchiveEntriesConcurrently(
      path, paths, [&](archive_file::FileData &&file) {
        if (!file.bytes.empty()) ++receivedNonempty;
        return true;
      }, 4, 1, &error));
  assert(receivedNonempty == 0);

  if (format == "stored" || format == "deflated" || format == "rar4" ||
      format == "rar5-parallel") {
    std::atomic_bool callbackEntered = false;
    std::atomic_bool cancellationObserved = false;
    std::atomic_int callbacks = 0;
    error.clear();
    assert(!archive_file::readArchiveEntriesConcurrently(
        path, paths, [&](archive_file::FileData &&) {
          ++callbacks;
          callbackEntered = true;
          const auto deadline = std::chrono::steady_clock::now() + 5s;
          while (!cancellationObserved && std::chrono::steady_clock::now() < deadline)
            std::this_thread::yield();
          assert(cancellationObserved);
          return true;
        }, 2, 1, &error, [&] {
          if (callbackEntered) {
            cancellationObserved = true;
            return false;
          }
          return true;
        }, archive_file::ConcurrentReadMemoryPolicy::AllowSingleOversizedEntry));
    assert(callbacks > 0 && cancellationObserved);
    assert(error == "Operation cancelled");
  }
}

void testLargeEntriesUseSerialFallback(const std::string &extension) {
  TempDirectory temporary;
  const auto path = temporary.path() / ("large-serial" + extension);
  constexpr std::size_t entryBudgetBytes = 1024 * 1024;
  // This caller-supplied limit needs an oversized entry, not a fixed large size.
  // Keep multiple 64 KiB extraction chunks and exceed the limit by one byte.
  const std::string payload(entryBudgetBytes + 1, 'x');
  if (extension == ".7z" || extension == ".cb7") {
    writeSevenZip(path, payload, true);
  } else {
    auto writer = makeArchiveWriteHandle();
    assert(archive_write_set_format_pax_restricted(writer.get()) == ARCHIVE_OK);
    if (extension == ".tar.gz") assert(archive_write_add_filter_gzip(writer.get()) == ARCHIVE_OK);
    if (extension == ".tar.bz2") assert(archive_write_add_filter_bzip2(writer.get()) == ARCHIVE_OK);
    if (extension == ".tar.xz") assert(archive_write_add_filter_xz(writer.get()) == ARCHIVE_OK);
    if (extension == ".tar.zst") assert(archive_write_add_filter_zstd(writer.get()) == ARCHIVE_OK);
    assert(archive_write_open_filename(writer.get(), path.string().c_str()) == ARCHIVE_OK);
    ArchiveEntryHandle entry(archive_entry_new(), archive_entry_free);
    archive_entry_set_pathname(entry.get(), "chart.bms");
    archive_entry_set_filetype(entry.get(), AE_IFREG);
    archive_entry_set_size(entry.get(), payload.size());
    assert(archive_write_header(writer.get(), entry.get()) == ARCHIVE_OK);
    assert(archive_write_data(writer.get(), payload.data(), payload.size()) ==
           static_cast<la_ssize_t>(payload.size()));
    assert(archive_write_close(writer.get()) == ARCHIVE_OK);
  }
  std::vector<archive_file::Entry> entries;
  std::string error;
  assert(archive_file::listEntries(path, entries, &error));
  std::vector<std::filesystem::path> paths;
  for (const auto &entry : entries) if (!entry.directory) paths.push_back(entry.path);
  assert(!paths.empty());
  std::size_t received = 0;
  const auto consume = [&](archive_file::FileData &&file) {
    assert(std::string_view(reinterpret_cast<const char *>(file.bytes.data()),
                            file.bytes.size()) == payload);
    ++received;
    return true;
  };
  assert(!archive_file::readArchiveEntriesConcurrently(
      path, paths, consume, 4, entryBudgetBytes, &error, nullptr,
      archive_file::ConcurrentReadMemoryPolicy::AllowSingleOversizedEntry));
  assert(received == 0);
  assert(archive_file::readArchiveEntriesStreaming(path, paths, consume, &error));
  assert(received == paths.size());
  received = 0;
  error.clear();
  assert(!archive_file::readArchiveEntriesStreamingBounded(
      path, paths, consume, entryBudgetBytes, &error));
  assert(received == 0);
  assert(error == "Archive entry exceeds bounded read limit.");
}

void testSerialZipUnzipDoesNotMaterializeLargeMembers() {
  TempDirectory temporary;
  const auto path = temporary.path() / "large.zip";
  writeStoredZipContents(path, "payload.bin", std::string(4 * 1024 * 1024, 'x'), true);
  archive_file::UnzipBudget budget{.limits = {.maximumWorkers = 1, .maximumMemoryBytes = 1024 * 1024}};
  bounded_allocation_probe::largest = 0;
  bounded_allocation_probe::enabled = true;
  std::string error;
  const auto result = archive_file::unzipArchiveFully(path, temporary.path() / "output", &error,
      nullptr, nullptr, nullptr, true, nullptr, &budget);
  bounded_allocation_probe::enabled = false;
  assert(result && std::filesystem::file_size(result->outputFolder / "payload.bin") == 4 * 1024 * 1024);
  assert(bounded_allocation_probe::largest < 1024 * 1024);
}

void testFullUnzipCountsEntriesAndImplicitDirectories() {
  TempDirectory temporary;
  const auto path = temporary.path() / "deep.zip";
  writeStoredZipContents(path, "first/second/empty.bin", "");
  archive_file::UnzipBudget budget{.limits = {.maximumArchiveEntries = 2}};
  std::string error;
  bool prepared = false;
  const auto rejected = archive_file::unzipArchiveFully(path, temporary.path() / "rejected", &error,
      nullptr, nullptr, nullptr, true, [&](const auto &, const auto &) { prepared = true; return true; }, &budget);
  assert(!rejected && !prepared && error.find("entry-count") != std::string::npos);
  archive_file::UnzipBudget shared{.limits = {.maximumArchiveEntries = 3, .maximumTotalEntries = 5}};
  const auto first = archive_file::unzipArchiveFully(path, temporary.path() / "accepted", &error,
      nullptr, nullptr, nullptr, true, nullptr, &shared);
  assert(first && shared.admittedEntries == 3);
  const auto reused = archive_file::unzipArchiveFully(path, temporary.path() / "accepted", &error,
      nullptr, nullptr, nullptr, true, nullptr, &shared);
  assert(reused && shared.admittedEntries == 3);
  const auto second = archive_file::unzipArchiveFully(path, temporary.path() / "second", &error,
      nullptr, nullptr, nullptr, true, nullptr, &shared);
  assert(!second && shared.admittedEntries == 3 && shared.exhausted);
  assert(std::filesystem::exists(path));
}

void testFullUnzipCountsExplicitDirectoriesAndEmptyFiles(const std::string &extension) {
  TempDirectory temporary;
  const auto path = temporary.path() / ("empty-entries" + extension);
  auto writer = makeArchiveWriteHandle();
  assert((extension == ".zip" ? archive_write_set_format_zip(writer.get()) :
      extension == ".7z" ? archive_write_set_format_7zip(writer.get()) :
      archive_write_set_format_pax_restricted(writer.get())) == ARCHIVE_OK);
  assert(archive_write_open_filename(writer.get(), path.string().c_str()) == ARCHIVE_OK);
  for (const auto *name : {"dir/", "dir/empty.bin", "other.bin"}) {
    ArchiveEntryHandle entry(archive_entry_new(), archive_entry_free);
    archive_entry_set_pathname(entry.get(), name);
    archive_entry_set_filetype(entry.get(), std::string_view(name).ends_with('/') ? AE_IFDIR : AE_IFREG);
    archive_entry_set_perm(entry.get(), 0755);
    archive_entry_set_size(entry.get(), 0);
    assert(archive_write_header(writer.get(), entry.get()) == ARCHIVE_OK);
    assert(archive_write_finish_entry(writer.get()) == ARCHIVE_OK);
  }
  assert(archive_write_close(writer.get()) == ARCHIVE_OK);
  std::string error;
  archive_file::UnzipBudget exact{.limits = {.maximumArchiveEntries = 3, .maximumTotalEntries = 3}};
  const auto accepted = archive_file::unzipArchiveFully(path, temporary.path() / "exact", &error,
      nullptr, nullptr, nullptr, true, nullptr, &exact);
  assert(accepted && exact.admittedEntries == 3 && accepted->fileCount == 2);
  archive_file::UnzipBudget limitedBudget{.limits = {.maximumArchiveEntries = 2}};
  bool prepared = false;
  assert(!archive_file::unzipArchiveFully(path, temporary.path() / "small", &error,
      nullptr, nullptr, nullptr, true, [&](const auto &, const auto &) { prepared = true; return true; }, &limitedBudget));
  assert(!prepared && error.find("entry-count") != std::string::npos);
}

void testFullUnzipPreservesUnownedHashedFallback() {
  TempDirectory temporary;
  const auto path = temporary.path() / "packed.zip";
  const auto root = temporary.path() / "output";
  writeStoredZipContents(path, "payload.bin", "archive payload");
  for (int candidate = 1; candidate <= 100; ++candidate) {
    std::filesystem::create_directories(root / (candidate == 1 ? "packed" : "packed " + std::to_string(candidate)));
  }
  std::string error;
  const auto first = archive_file::unzipArchiveFully(path, root, &error);
  assert(first);
  std::ofstream(first->outputFolder / "precious.txt") << "unrelated user data";
  std::filesystem::remove(first->outputFolder / ".asobmashow_unzip_complete");
  const auto second = archive_file::unzipArchiveFully(path, root, &error);
  assert(!second || second->outputFolder != first->outputFolder);
  std::ifstream preserved(first->outputFolder / "precious.txt");
  assert(std::string((std::istreambuf_iterator<char>(preserved)), {}) == "unrelated user data");
}

void testFullUnzipRejectsReservedRootNames() {
  for (const std::string name : {".asobmashow_unzip_incomplete", ".asobmashow_unzip_complete",
       ".asobmashow_unzip_complete.tmp", ".ASOBMASHOW_UNZIP_COMPLETE",
       ".asobmashow_unzip_incomplete/child.bin", ".asobmashow_unzip_complete. "}) {
    TempDirectory temporary;
    const auto path = temporary.path() / "reserved.zip";
    writeStoredZipContents(path, name, "archive payload");
    bool prepared = false;
    std::string error;
    const auto result = archive_file::unzipArchiveFully(path, temporary.path() / "output", &error,
        nullptr, nullptr, nullptr, true, [&](const auto &, const auto &) { prepared = true; return true; });
    assert(!result && !prepared && error.find("reserved") != std::string::npos);
    assert(std::filesystem::exists(path));
  }
  TempDirectory temporary;
  const auto path = temporary.path() / "nested.zip";
  writeStoredZipContents(path, "song/.asobmashow_unzip_complete", "ordinary nested file");
  std::string error;
  const auto result = archive_file::unzipArchiveFully(path, temporary.path() / "output", &error);
  assert(result);
  std::ifstream nested(result->outputFolder / "song/.asobmashow_unzip_complete");
  assert(std::string((std::istreambuf_iterator<char>(nested)), {}) == "ordinary nested file");
}

void testMixedEncryptionSevenZipRejectsFullUnzip(const std::string &cacheState) {
  TempDirectory temporary;
  const auto path = temporary.path() / "mixed.7z";
  const auto cacheDirectory = temporary.path() / "cache";
  std::ofstream archive(path, std::ios::binary);
  archive.write(reinterpret_cast<const char *>(archive_sevenzip_fixtures::mixedEncryption),
                sizeof(archive_sevenzip_fixtures::mixedEncryption));
  archive.close();
  archive_file::clearArchiveIndexCacheForTesting();
  archive_file::setArchiveIndexCacheDirectory(cacheDirectory);
  std::vector<archive_file::Entry> entries;
  std::string error;
  if (cacheState != "cold") {
    assert(archive_file::listEntries(path, entries, &error));
    assert(entries.size() == 1 && entries.front().path == "chart.bms");
    if (cacheState == "legacy") {
      const auto cacheFile = std::filesystem::directory_iterator(cacheDirectory)->path();
      std::fstream cache(cacheFile, std::ios::binary | std::ios::in | std::ios::out);
      cache.put(4);
      assert(cache.good());
      cache.close();
      std::filesystem::resize_file(cacheFile, std::filesystem::file_size(cacheFile) - 1);
    }
    if (cacheState != "memory") {
      archive_file::clearArchiveIndexCacheForTesting();
      archive_file::setArchiveIndexCacheDirectory(cacheDirectory);
    }
    if (cacheState == "disk") assert(archive_file::listEntries(path, entries, &error));
  }
  for (const bool reuse : {false, true}) {
    bool prepared = false;
    const auto result = archive_file::unzipArchiveFully(path, temporary.path() / "output", &error,
        nullptr, nullptr, nullptr, reuse,
        [&](const auto &, const auto &) { prepared = true; return true; });
    assert(!result && !prepared && error.find("encrypted") != std::string::npos);
    assert(std::filesystem::exists(path));
    assert(!std::filesystem::exists(temporary.path() / "output"));
  }
  assert(archive_file::listEntries(path, entries, &error));
  assert(entries.size() == 1 && entries.front().path == "chart.bms");
  std::vector<unsigned char> bytes;
  assert(archive_file::readFile(archive_file::makeVirtualPath(path, "chart.bms"), bytes, &error));
  assert(std::string(bytes.begin(), bytes.end()) == archive_sevenzip_fixtures::mixedChart);
  const bool restoredFromDisk = archive_file::debugLogText().find(
      "Loaded archive index from disk cache: " + path.string()) != std::string::npos;
  assert(restoredFromDisk == (cacheState == "disk"));
  archive_file::clearArchiveIndexCacheForTesting();
}

void testForgedEncryptionFlagCannotCertifyFullUnzip(const std::string &mode) {
  TempDirectory temporary;
  const auto path = temporary.path() / "mixed.7z";
  const auto cacheDirectory = temporary.path() / "cache";
  const auto outputRoot = temporary.path() / "output";
  const auto completedFolder = outputRoot / "mixed";
  std::ofstream archive(path, std::ios::binary);
  archive.write(reinterpret_cast<const char *>(archive_sevenzip_fixtures::mixedEncryption),
                sizeof(archive_sevenzip_fixtures::mixedEncryption));
  archive.close();
  const auto identity = archive_source_identity::KeyForPath(path);
  archive_file::setArchiveIndexCacheDirectory(cacheDirectory);
  std::vector<archive_file::Entry> entries;
  std::string error;
  assert(archive_file::listEntries(path, entries, &error));
  const auto cacheFile = std::filesystem::directory_iterator(cacheDirectory)->path();
  {
    std::fstream cache(cacheFile, std::ios::binary | std::ios::in | std::ios::out);
    cache.seekg(-1, std::ios::end);
    assert(cache.get() == 1);
    cache.seekp(-1, std::ios::end);
    cache.put(0);
    assert(cache.good());
  }
  archive_file::clearArchiveIndexCacheForTesting();
  archive_file::setArchiveIndexCacheDirectory(cacheDirectory);
  if (mode != "disk") {
    assert(archive_file::listEntries(path, entries, &error));
    assert(entries.size() == 1 && entries.front().path == "chart.bms");
    assert(archive_file::debugLogText().find("Loaded archive index from disk cache: " +
        path.string()) != std::string::npos);
  }
  if (mode == "reuse") {
    std::filesystem::create_directories(completedFolder);
    std::ofstream(completedFolder / "chart.bms") << archive_sevenzip_fixtures::mixedChart;
    std::ofstream(completedFolder / ".asobmashow_unzip_complete") << identity << '\n' << path.string() << '\n';
    assert(archive_file::unzipFolderHasMatchingCompleteMarker(completedFolder, path, identity));
  }
  archive_file::UnzipBudget budget{.limits = {.maximumWorkers = 1}};
  bool prepared = false;
  const auto result = archive_file::unzipArchiveFully(path, outputRoot, &error,
      nullptr, nullptr, nullptr, mode == "reuse",
      [&](const auto &, const auto &) { prepared = true; return true; }, &budget);
  assert(!result && !prepared && error.find("encrypted") != std::string::npos);
  assert(archive_source_identity::KeyForPath(path) == identity);
  assert(mode == "reuse" || !std::filesystem::exists(outputRoot));
  assert(!std::filesystem::exists(outputRoot / "mixed 2"));
  archive_file::clearArchiveIndexCacheForTesting();
}

void testForgedManifestCannotCertifyFullUnzip(const std::string &mode) {
  TempDirectory temporary;
  const auto path = temporary.path() / "manifest.zip";
  const auto cacheDirectory = temporary.path() / "cache";
  writeStoredZip(path, {"first.bms", "second.bms"});
  const auto identity = archive_source_identity::KeyForPath(path);
  archive_file::setArchiveIndexCacheDirectory(cacheDirectory);
  std::vector<archive_file::Entry> entries;
  std::string error;
  assert(archive_file::listEntries(path, entries, &error));
  const auto cacheFile = std::filesystem::directory_iterator(cacheDirectory)->path();
  std::ifstream input(cacheFile, std::ios::binary);
  std::string bytes((std::istreambuf_iterator<char>(input)), {});
  input.close();
  std::size_t offset = 1;
  const auto readSize = [&] {
    std::uint64_t value = 0;
    assert(offset + sizeof(value) <= bytes.size());
    std::memcpy(&value, bytes.data() + offset, sizeof(value));
    offset += sizeof(value);
    return value;
  };
  const auto keySize = readSize();
  offset += keySize + 8 + 8 + 1 + 1;
  const auto countOffset = offset;
  assert(readSize() == 2);
  const auto firstLength = readSize();
  assert(bytes.substr(offset, firstLength) == "first.bms");
  if (mode == "rename") {
    bytes.replace(offset, firstLength, "alias.bms");
  } else {
    offset += firstLength + 1 + 8 + 8 + 8 + 1;
    const auto secondOffset = offset;
    const auto secondLength = readSize();
    assert(bytes.substr(offset, secondLength) == "second.bms");
    bytes.erase(secondOffset, 8 + secondLength + 1 + 8 + 8 + 8 + 1);
    const std::uint64_t count = 1;
    std::memcpy(bytes.data() + countOffset, &count, sizeof(count));
  }
  std::ofstream(cacheFile, std::ios::binary | std::ios::trunc).write(bytes.data(), bytes.size());
  archive_file::clearArchiveIndexCacheForTesting();
  archive_file::setArchiveIndexCacheDirectory(cacheDirectory);
  assert(archive_file::listEntries(path, entries, &error));
  assert(entries.size() == (mode == "rename" ? 2 : 1));
  assert(entries.front().path == (mode == "rename" ? "alias.bms" : "first.bms"));
  archive_file::UnzipBudget budget{.limits = {.maximumWorkers = 1,
      .maximumArchiveEntries = mode == "limit" ? 1u : 100u}};
  const auto result = archive_file::unzipArchiveFully(path, temporary.path() / "output", &error,
      nullptr, nullptr, nullptr, false, nullptr, &budget);
  if (mode == "limit") {
    assert(!result && budget.exhausted && error.find("entry-count") != std::string::npos);
    assert(!std::filesystem::exists(temporary.path() / "output"));
  } else {
    assert(result && result->fileCount == 2);
    for (const auto *name : {"first.bms", "second.bms"}) {
      std::ifstream extracted(result->outputFolder / name, std::ios::binary);
      assert(std::string((std::istreambuf_iterator<char>(extracted)), {}) == "entry");
    }
    assert(!std::filesystem::exists(result->outputFolder / "alias.bms"));
  }
  assert(archive_source_identity::KeyForPath(path) == identity);
  archive_file::clearArchiveIndexCacheForTesting();
}

void testSharedIndexRestoreAndBuilderCancellation() {
  for (const bool disk : {false, true}) for (const bool cancel : {false, true}) {
    TempDirectory temporary;
    const auto path = temporary.path() / "shared-index.zip";
    const auto cache = temporary.path() / "cache";
    std::vector<std::string> paths;
    for (int i = 0; i < 700; ++i) paths.push_back(std::to_string(i) + ".bms");
    writeStoredZip(path, paths);
    archive_file::setArchiveIndexCacheDirectory(cache);
    if (disk) {
      assert(archive_file::indexedEntries(path));
      archive_file::clearArchiveIndexCacheForTesting();
      archive_file::setArchiveIndexCacheDirectory(cache);
    }
    archive_file::resetSingleFlightWaiterCountForTesting();
    std::promise<void> paused, resume;
    auto release = resume.get_future();
    std::string error;
    auto owner = std::async(std::launch::async, [&] {
      int checkpoints = 0;
      return archive_file::indexedEntries(path, &error, [&] {
        if (++checkpoints != 2) return true;
        paused.set_value();
        assert(release.wait_for(10s) == std::future_status::ready);
        return !cancel;
      });
    });
    assert(paused.get_future().wait_for(5s) == std::future_status::ready);
    auto read = [&] { return archive_file::indexedEntries(path); };
    auto first = std::async(std::launch::async, read);
    auto second = std::async(std::launch::async, read);
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    while (archive_file::singleFlightWaiterCountForTesting() < 2 && std::chrono::steady_clock::now() < deadline)
      std::this_thread::sleep_for(1ms);
    assert(archive_file::singleFlightWaiterCountForTesting() == 2);
    std::string cancelled;
    assert(!archive_file::indexedEntries(path, &cancelled, [] { return false; }));
    assert(cancelled == "Operation cancelled");
    resume.set_value();
    const auto result = owner.get();
    const auto shared = first.get();
    assert(shared && shared->size() == paths.size() && second.get() == shared);
    if (cancel) assert(!result && error == "Operation cancelled");
    else assert(result == shared);
    const auto lines = archive_file::debugLogLines();
    const auto restored = std::count_if(lines.begin(), lines.end(), [&](const auto &line) {
      return line.find("Loaded archive index from disk cache: " + path.string()) != std::string::npos;
    });
    assert(restored == (disk ? 1 : 0));
    archive_file::clearArchiveIndexCacheForTesting();
  }
}

void testLiveManifestPromotionCoalescesAndCancelsWaiters() {
  TempDirectory temporary;
  const auto path = temporary.path() / "promotion.zip";
  const auto cacheDirectory = temporary.path() / "cache";
  writeStoredZip(path, {"song/chart.bms"});
  archive_file::setArchiveIndexCacheDirectory(cacheDirectory);
  std::vector<archive_file::Entry> entries;
  assert(archive_file::listEntries(path, entries));
  archive_file::clearArchiveIndexCacheForTesting();
  archive_file::setArchiveIndexCacheDirectory(cacheDirectory);
  assert(archive_file::listEntries(path, entries));
  archive_file::resetSingleFlightWaiterCountForTesting();
  std::promise<void> paused;
  auto pausedFuture = paused.get_future();
  std::promise<void> resume;
  auto resumeFuture = resume.get_future().share();
  auto builder = std::async(std::launch::async, [&] {
    int checkpoints = 0;
    return archive_file::unzipArchiveFully(path, temporary.path() / "builder", nullptr,
        nullptr, nullptr, [&] {
          if (++checkpoints == 2) {
            paused.set_value();
            assert(resumeFuture.wait_for(10s) == std::future_status::ready);
          }
          return true;
        });
  });
  assert(pausedFuture.wait_for(10s) == std::future_status::ready);
  auto healthy = std::async(std::launch::async, [&] {
    return archive_file::unzipArchiveFully(path, temporary.path() / "healthy");
  });
  std::stop_source stop;
  const auto token = stop.get_token();
  std::string cancelledError;
  auto cancelled = std::async(std::launch::async, [&] {
    return archive_file::unzipArchiveFully(path, temporary.path() / "cancelled", &cancelledError, &token);
  });
  const auto deadline = std::chrono::steady_clock::now() + 2s;
  while (archive_file::singleFlightWaiterCountForTesting() < 2 && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(1ms);
  }
  const auto waiterCount = archive_file::singleFlightWaiterCountForTesting();
  stop.request_stop();
  const bool cancelledWhilePaused = cancelled.wait_for(2s) == std::future_status::ready;
  assert(archive_file::listEntries(path, entries));
  resume.set_value();
  assert(waiterCount == 2 && cancelledWhilePaused);
  assert(!cancelled.get() && cancelledError == "Unzip cancelled");
  assert(builder.get() && healthy.get());
  assert(archive_file::unzipArchiveFully(path, temporary.path() / "repeat"));
  const auto lines = archive_file::debugLogLines();
  const auto indexed = std::count_if(lines.begin(), lines.end(), [&](const auto &line) {
    return line.find("Indexed archive with ") != std::string::npos &&
           line.find(path.string()) != std::string::npos;
  });
  assert(indexed == 2);
  archive_file::clearArchiveIndexCacheForTesting();
}

void testFullUnzipIncompleteMarkerRecordsOwnership() {
  TempDirectory temporary;
  const auto path = temporary.path() / "cancelled.zip";
  writeStoredZipContents(path, "payload.bin", "archive payload");
  std::stop_source stop;
  const auto token = stop.get_token();
  std::filesystem::path folder;
  std::string key;
  std::string error;
  const auto result = archive_file::unzipArchiveFully(path, temporary.path() / "output", &error,
      &token, [&](const archive_file::UnzipProgress &progress) {
        if (progress.current > 0) stop.request_stop();
      }, nullptr, true, [&](const auto &destination, const auto &identity) {
        folder = destination;
        key = identity;
        return true;
      });
  assert(!result && stop.stop_requested());
  std::ifstream marker(folder / ".asobmashow_unzip_incomplete");
  std::string actualKey, actualPath;
  assert(std::getline(marker, actualKey) && std::getline(marker, actualPath));
  assert(actualKey == key && std::filesystem::path(actualPath) == path);
}

void testUnzipMarkerMatchesRelocatedContainer() {
  TempDirectory temporary;
  const auto previous = temporary.path() / "old-container/Documents/archive.zip";
  const auto current = temporary.path() / "new-container/Documents/archive.zip";
  const auto folder = temporary.path() / "output";
  std::filesystem::create_directory(folder);
  std::ofstream(folder / ".asobmashow_unzip_incomplete") << "identity\n" << previous.string() << '\n';
  archive_file::setCachePathNormalizer([&](std::filesystem::path &path) {
    if (path == previous || path == current) path = "Documents/archive.zip";
  });
  const bool matches = archive_file::unzipFolderHasMatchingIncompleteMarker(folder, current, "identity");
  archive_file::setCachePathNormalizer({});
  assert(matches);
}

void testFullUnzipRejectsBudgetBeforePreparingOutput() {
  TempDirectory temporary;
  const auto path = temporary.path() / "oversized.zip";
  writeStoredZipContents(path, "payload.bin", std::string(1024, 'x'), true);
  archive_file::UnzipBudget budget{.limits = {.maximumArchiveBytes = 1023}};
  bool prepared = false;
  std::string error;
  const auto result = archive_file::unzipArchiveFully(
      path, temporary.path() / "output", &error, nullptr, nullptr, nullptr, true,
      [&](const auto &, const auto &) { prepared = true; return true; }, &budget);
  assert(!result && !prepared && budget.exhausted && budget.writtenBytes == 0);
  assert(error.find("expanded-byte limit") != std::string::npos);
}

void writeFullUnzipBudgetFixture(const std::filesystem::path &path, std::size_t bytes = 1024) {
  auto writer = makeArchiveWriteHandle();
  const auto extension = path.extension();
  const int format = extension == ".7z" ? archive_write_set_format_7zip(writer.get()) :
      extension == ".zip" ? archive_write_set_format_zip(writer.get()) :
                            archive_write_set_format_pax_restricted(writer.get());
  assert(format == ARCHIVE_OK);
  if (extension == ".7z")
    assert(archive_write_set_options(writer.get(), "7zip:compression-level=1") == ARCHIVE_OK);
  assert(archive_write_open_filename(writer.get(), path.string().c_str()) == ARCHIVE_OK);
  const std::string payload(bytes, 'x');
  for (const auto *name : {"first.bin", "second.bin"}) {
    ArchiveEntryHandle entry(archive_entry_new(), archive_entry_free);
    archive_entry_set_pathname(entry.get(), name);
    archive_entry_set_filetype(entry.get(), AE_IFREG);
    archive_entry_set_perm(entry.get(), 0644);
    archive_entry_set_size(entry.get(), payload.size());
    assert(archive_write_header(writer.get(), entry.get()) == ARCHIVE_OK);
    assert(archive_write_data(writer.get(), payload.data(), payload.size()) == static_cast<la_ssize_t>(bytes));
    assert(archive_write_finish_entry(writer.get()) == ARCHIVE_OK);
  }
  assert(archive_write_close(writer.get()) == ARCHIVE_OK);
}

void testSingleArchiveOverlapsDecodingAndWriting(const std::string &extension) {
  TempDirectory temporary;
  const auto path = temporary.path() / ("pipeline" + extension);
  writeFullUnzipBudgetFixture(path, 1024 * 1024);
  archive_file::UnzipBudget budget{.limits = {.maximumWorkers = 2}};
  std::set<std::thread::id> threads;
  std::mutex mutex;
  std::string error;
  const auto result = archive_file::unzipArchiveFully(
      path, temporary.path() / "output", &error, nullptr, nullptr, [&] {
        std::lock_guard lock(mutex);
        threads.insert(std::this_thread::get_id());
        return true;
      }, false, nullptr, &budget);
  assert(result && threads.size() == 2 && budget.writtenBytes == 2 * 1024 * 1024);
  for (const auto *name : {"first.bin", "second.bin"}) {
    const auto bytes = readTestFile(result->outputFolder / name);
    assert(bytes == std::string(1024 * 1024, 'x'));
  }
}

void testParallelZipPreservesUnsupportedCompressionFallback() {
  constexpr unsigned char fixture[] = {
      0x50,0x4b,0x03,0x04,0x2e,0x00,0x00,0x00,0x0c,0x00,0x23,0x8f,0x2b,0x5d,0xb9,0x97,
      0x55,0x7c,0x2d,0x00,0x00,0x00,0x00,0x04,0x00,0x00,0x09,0x00,0x00,0x00,0x66,0x69,
      0x72,0x73,0x74,0x2e,0x62,0x69,0x6e,0x42,0x5a,0x68,0x39,0x31,0x41,0x59,0x26,0x53,
      0x59,0x51,0xd4,0xf6,0x50,0x00,0x00,0x04,0x41,0x00,0xc0,0x00,0x20,0x00,0x00,0x08,
      0x20,0x00,0x30,0xcc,0x05,0x53,0x6a,0x62,0x28,0x3c,0x5d,0xc9,0x14,0xe1,0x42,0x41,
      0x47,0x53,0xd9,0x40,0x50,0x4b,0x03,0x04,0x14,0x00,0x00,0x00,0x08,0x00,0x23,0x8f,
      0x2b,0x5d,0xec,0x0a,0x0d,0x43,0x0b,0x00,0x00,0x00,0x00,0x04,0x00,0x00,0x0a,0x00,
      0x00,0x00,0x73,0x65,0x63,0x6f,0x6e,0x64,0x2e,0x62,0x69,0x6e,0x4b,0x4a,0x1a,0x05,
      0xa3,0x60,0x14,0x8c,0x54,0x00,0x00,0x50,0x4b,0x01,0x02,0x2e,0x03,0x2e,0x00,0x00,
      0x00,0x0c,0x00,0x23,0x8f,0x2b,0x5d,0xb9,0x97,0x55,0x7c,0x2d,0x00,0x00,0x00,0x00,
      0x04,0x00,0x00,0x09,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x80,
      0x01,0x00,0x00,0x00,0x00,0x66,0x69,0x72,0x73,0x74,0x2e,0x62,0x69,0x6e,0x50,0x4b,
      0x01,0x02,0x14,0x03,0x14,0x00,0x00,0x00,0x08,0x00,0x23,0x8f,0x2b,0x5d,0xec,0x0a,
      0x0d,0x43,0x0b,0x00,0x00,0x00,0x00,0x04,0x00,0x00,0x0a,0x00,0x00,0x00,0x00,0x00,
      0x00,0x00,0x00,0x00,0x00,0x00,0x80,0x01,0x54,0x00,0x00,0x00,0x73,0x65,0x63,0x6f,
      0x6e,0x64,0x2e,0x62,0x69,0x6e,0x50,0x4b,0x05,0x06,0x00,0x00,0x00,0x00,0x02,0x00,
      0x02,0x00,0x6f,0x00,0x00,0x00,0x87,0x00,0x00,0x00,0x00,0x00};
  TempDirectory temporary;
  for (const bool reversed : {false, true}) {
    const auto path = temporary.path() / (reversed ? "reversed.zip" : "mixed.zip");
    std::vector<unsigned char> contents(std::begin(fixture), std::end(fixture));
    if (reversed) {
      contents.clear();
      contents.insert(contents.end(), fixture + 84, fixture + 135);
      contents.insert(contents.end(), fixture, fixture + 84);
      contents.insert(contents.end(), fixture + 190, fixture + 246);
      contents.insert(contents.end(), fixture + 135, fixture + 190);
      contents.insert(contents.end(), fixture + 246, std::end(fixture));
      writeLeU32(contents.data() + 135 + 42, 0);
      writeLeU32(contents.data() + 191 + 42, 51);
    }
    std::ofstream output(path, std::ios::binary);
    output.write(reinterpret_cast<const char *>(contents.data()), contents.size());
    output.close();
    for (std::size_t workers : {1, 4}) {
      archive_file::UnzipBudget budget{.limits = {.maximumWorkers = workers}};
      std::string error;
      const auto result = archive_file::unzipArchiveFully(
          path, temporary.path() / (std::to_string(workers) + (reversed ? "-reversed" : "")), &error, nullptr,
          nullptr, nullptr, false, nullptr, &budget);
      assert(result && budget.writtenBytes == 2048);
      for (const auto &[name, value] : {std::pair{"first.bin", 'a'}, {"second.bin", 'b'}}) {
        std::ifstream input(result->outputFolder / name, std::ios::binary);
        const std::string actual((std::istreambuf_iterator<char>(input)), {});
        assert(actual == std::string(1024, value));
      }
    }
  }
}

void testSingleEntryZipPreservesIndexedFilename() {
  static constexpr unsigned char fixture[] = {
      0x50,0x4b,0x03,0x04,0x14,0x00,0x00,0x00,0x08,0x00,0x00,0x00,0x21,0x00,0x63,0xf0,
      0xd7,0x48,0x0b,0x00,0x00,0x00,0x00,0x04,0x00,0x00,0x0a,0x00,0x13,0x00,0x6c,0x69,
      0x73,0x74,0x65,0x64,0x2e,0x62,0x69,0x6e,0x75,0x70,0x0f,0x00,0x01,0xaa,0xcd,0x69,
      0xc3,0x6d,0x61,0x70,0x70,0x65,0x64,0x2e,0x62,0x69,0x6e,0xab,0xa8,0x18,0x05,0xa3,
      0x60,0x14,0x8c,0x54,0x00,0x00,0x50,0x4b,0x01,0x02,0x14,0x03,0x14,0x00,0x00,0x00,
      0x08,0x00,0x00,0x00,0x21,0x00,0x63,0xf0,0xd7,0x48,0x0b,0x00,0x00,0x00,0x00,0x04,
      0x00,0x00,0x0a,0x00,0x13,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x80,0x01,
      0x00,0x00,0x00,0x00,0x6c,0x69,0x73,0x74,0x65,0x64,0x2e,0x62,0x69,0x6e,0x75,0x70,
      0x0f,0x00,0x01,0xaa,0xcd,0x69,0xc3,0x6d,0x61,0x70,0x70,0x65,0x64,0x2e,0x62,0x69,
      0x6e,0x50,0x4b,0x05,0x06,0x00,0x00,0x00,0x00,0x01,0x00,0x01,0x00,0x4b,0x00,0x00,
      0x00,0x46,0x00,0x00,0x00,0x00,0x00};
  TempDirectory temporary;
  const auto path = temporary.path() / "unicode-path.zip";
  std::ofstream output(path, std::ios::binary);
  output.write(reinterpret_cast<const char *>(fixture), sizeof(fixture));
  output.close();
  std::filesystem::path indexedName;
  assert(archive_file::visitIndexEntries(path, [&](const auto &entry) {
    indexedName = entry.path;
    return true;
  }));
  assert(indexedName == "mapped.bin");
  for (std::size_t workers : {1, 4}) {
    archive_file::UnzipBudget budget{.limits = {.maximumWorkers = workers}};
    std::string error;
    const auto result = archive_file::unzipArchiveFully(
        path, temporary.path() / std::to_string(workers), &error, nullptr,
        nullptr, nullptr, false, nullptr, &budget);
    assert(result && budget.writtenBytes == 1024);
    std::ifstream input(result->outputFolder / indexedName, std::ios::binary);
    const std::string actual((std::istreambuf_iterator<char>(input)), {});
    assert(actual == std::string(1024, 'x'));
    assert(!std::filesystem::exists(result->outputFolder / "listed.bin"));
  }
}

void testFullSevenZipKeepsCompressionBlocksTogether(const unsigned char *fixture,
                                                    std::size_t fixtureSize,
                                                    std::size_t workers,
                                                    std::size_t expectedThreads,
                                                    std::uint64_t memory = 256ull * 1024 * 1024,
                                                    bool verifyPreparedHeaders = false) {
  TempDirectory temporary;
  const auto path = temporary.path() / "blocks.7z";
  std::ofstream output(path, std::ios::binary);
  output.write(reinterpret_cast<const char *>(fixture), fixtureSize);
  output.close();
  archive_file::UnzipBudget budget{.limits = {.maximumArchiveBytes = 2 * 1024 * 1024,
      .maximumTotalBytes = 2 * 1024 * 1024, .maximumWorkers = workers,
      .maximumMemoryBytes = memory}};
  std::set<std::thread::id> threads;
  std::uint64_t completed = 0;
  std::string error;
  const auto result = archive_file::unzipArchiveFully(path, temporary.path() / "output", &error,
      nullptr, [&](const archive_file::UnzipProgress &progress) {
        if (progress.fraction > 0.08 && progress.fraction < 0.98 && progress.current > 0) {
          if (verifyPreparedHeaders && completed == 0) {
            std::size_t prepared = 0;
            for (const auto &line : archive_file::debugLogLines()) {
              if (line.find("Prepared full 7-Zip extraction worker: " + path.string()) != std::string::npos) ++prepared;
            }
            assert(prepared == expectedThreads);
          }
          assert(progress.current >= completed && progress.total == 9);
          completed = progress.current;
          threads.insert(std::this_thread::get_id());
        }
      }, nullptr, false, nullptr, &budget);
  assert(result && result->fileCount == 9 && completed == 9);
  assert(budget.writtenBytes == 2 * 1024 * 1024 && budget.pendingWriteBytes == 0);
  assert(std::filesystem::is_directory(result->outputFolder / "emptydir"));
  assert(std::filesystem::file_size(result->outputFolder / "empty.bin") == 0);
  for (std::size_t index = 0; index < 8; ++index) {
    const auto actual = readTestFile(result->outputFolder / ("file" + std::to_string(index) + ".bin"));
    assert(actual == std::string(256 * 1024, static_cast<char>('a' + index / 2)));
  }
  std::cerr << "7z extraction progress threads: " << threads.size() << " expected=" << expectedThreads << '\n';
  assert(threads.size() == expectedThreads);
}

void testFullSevenZipDictionaryAdmission(unsigned char dictionary, std::size_t expectedThreads) {
  std::vector<unsigned char> bytes(std::begin(archive_sevenzip_fixtures::blocksLzma2),
                                   std::end(archive_sevenzip_fixtures::blocksLzma2));
  for (std::size_t offset : {0x293, 0x298, 0x29d, 0x2a2}) {
    assert(bytes[offset] == 0x10);
    bytes[offset] = dictionary;
  }
  const auto checksum = [&](std::size_t begin, std::size_t end) {
    std::uint32_t crc = 0xffffffffu;
    for (std::size_t offset = begin; offset < end; ++offset) {
      crc ^= bytes[offset];
      for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1u) ^ ((crc & 1u) ? 0xedb88320u : 0u);
    }
    return crc ^ 0xffffffffu;
  };
  writeLeU32(bytes.data() + 28, checksum(32 + readLeU32(bytes.data() + 12), bytes.size()));
  writeLeU32(bytes.data() + 8, checksum(12, 32));
  testFullSevenZipKeepsCompressionBlocksTogether(bytes.data(), bytes.size(), 4, expectedThreads);
}

void testFullRarUsesIndependentEntryWorkers(bool rar4, bool solid, std::size_t workers,
                                           std::uint64_t memory = 256ull * 1024 * 1024,
                                           bool mixedVersions = false) {
  TempDirectory temporary;
  const auto path = temporary.path() / "parallel.rar";
  const auto *bytes = rar4 ? archive_rar_fixtures::rar4 :
      solid ? archive_rar_fixtures::solid : archive_rar_fixtures::nonSolid;
  const auto size = rar4 ? sizeof(archive_rar_fixtures::rar4) : sizeof(archive_rar_fixtures::nonSolid);
  std::vector<unsigned char> fixture(bytes, bytes + size);
  if (mixedVersions) {
    const std::size_t header = 90;
    fixture[header + 24] = 29;
    std::uint32_t crc = 0xffffffffu;
    for (std::size_t offset = header + 2; offset < header + 50; ++offset) {
      crc ^= fixture[offset];
      for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1u) ^ ((crc & 1u) ? 0xedb88320u : 0u);
    }
    crc ^= 0xffffffffu;
    fixture[header] = static_cast<unsigned char>(crc);
    fixture[header + 1] = static_cast<unsigned char>(crc >> 8);
  }
  std::ofstream output(path, std::ios::binary);
  output.write(reinterpret_cast<const char *>(fixture.data()), fixture.size());
  output.close();
  archive_file::UnzipBudget budget{.limits = {.maximumArchiveBytes = rar4 ? 48ull : 4ull * 1024 * 1024,
      .maximumTotalBytes = rar4 ? 48ull : 4ull * 1024 * 1024, .maximumWorkers = workers,
      .maximumMemoryBytes = memory}};
  std::set<std::thread::id> threads;
  std::uint64_t completed = 0;
  std::string error;
  const auto result = archive_file::unzipArchiveFully(path, temporary.path() / "output", &error,
      nullptr, [&](const archive_file::UnzipProgress &progress) {
        if (progress.fraction > 0.08 && progress.fraction < 0.98 && progress.current > 0) {
          assert(progress.current >= completed);
          completed = progress.current;
          threads.insert(std::this_thread::get_id());
        }
      }, nullptr, false, nullptr, &budget);
  assert(result);
  std::cerr << "RAR workers: version=" << (rar4 ? 4 : 5) << " solid=" << solid
            << " requested=" << workers << " observed=" << threads.size() << '\n';
  assert(threads.size() == (solid || mixedVersions || workers == 1 || (rar4 && memory < 640ull * 1024 * 1024)
      ? 1 : rar4 ? 3 : workers - 1));
  const std::size_t fileCount = rar4 ? 3 : 4;
  assert(completed == fileCount);
  assert(budget.writtenBytes == (rar4 ? 48 : 4 * 1024 * 1024));
  assert(budget.pendingWriteBytes == 0);
  for (std::size_t index = 0; index < fileCount; ++index) {
    const std::string name = rar4 ? index == 0 ? "test.txt" :
        index == 1 ? "testlink" : "testdir/test.txt" : "file" + std::to_string(index) + ".bin";
    const auto actual = readTestFile(result->outputFolder / name);
    const std::string expected = rar4 ? index == 1 ? "test.txt" : "test text document\r\n" :
        std::string(1024 * 1024, static_cast<char>('a' + index));
    assert(actual == expected);
  }
}

void testFullRarSerializesLargeDictionaries() {
  TempDirectory temporary;
  const auto path = temporary.path() / "constrained.rar";
  std::vector<unsigned char> bytes(std::begin(archive_rar_fixtures::nonSolid),
                                   std::end(archive_rar_fixtures::nonSolid));
  for (std::size_t header : {25, 123, 221, 319}) {
    bytes[header + 26] = 0x5b;
    std::uint32_t crc = 0xffffffffu;
    for (std::size_t offset = header + 4; offset < header + 38; ++offset) {
      crc ^= bytes[offset];
      for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1u) ^ ((crc & 1u) ? 0xedb88320u : 0u);
    }
    writeLeU32(bytes.data() + header, crc ^ 0xffffffffu);
  }
  std::ofstream output(path, std::ios::binary);
  output.write(reinterpret_cast<const char *>(bytes.data()), bytes.size());
  output.close();
  archive_file::UnzipBudget budget{.limits = {.maximumWorkers = 4,
      .maximumMemoryBytes = 256ull * 1024 * 1024}};
  std::set<std::thread::id> threads;
  std::string error;
  const auto result = archive_file::unzipArchiveFully(path, temporary.path() / "output", &error,
      nullptr, [&](const archive_file::UnzipProgress &progress) {
        if (progress.fraction > 0.08 && progress.fraction < 0.98 && progress.current > 0) {
          threads.insert(std::this_thread::get_id());
        }
      }, nullptr, false, nullptr, &budget);
  assert(result && threads.size() == 1 && budget.writtenBytes == 4 * 1024 * 1024);
  const auto actual = readTestFile(result->outputFolder / "file0.bin");
  assert(actual == std::string(1024 * 1024, 'a'));
}

void testParallelSdkFailurePreservesOriginal(int failureKind, bool sevenZip = false) {
  TempDirectory temporary;
  const auto path = temporary.path() / (sevenZip ? "failure.7z" : "failure.rar");
  const auto *fixture = sevenZip ? archive_sevenzip_fixtures::blocksLzma2 : archive_rar_fixtures::nonSolid;
  const auto size = sevenZip ? sizeof(archive_sevenzip_fixtures::blocksLzma2) : sizeof(archive_rar_fixtures::nonSolid);
  std::vector<unsigned char> bytes(fixture, fixture + size);
  if (failureKind == 2) bytes[sevenZip ? 50 : 70] ^= 0x10;
  std::ofstream output(path, std::ios::binary);
  output.write(reinterpret_cast<const char *>(bytes.data()), bytes.size());
  output.close();
  archive_file::UnzipBudget budget{.limits = {.maximumWorkers = 4,
      .maximumMemoryBytes = 256ull * 1024 * 1024}};
  std::stop_source stop;
  std::atomic_bool pauseCancelled{false};
  const auto token = stop.get_token();
  std::filesystem::path folder;
  std::string error;
  const auto result = archive_file::unzipArchiveFully(path, temporary.path() / "output", &error,
      &token, [&](const archive_file::UnzipProgress &progress) {
        if (failureKind == 0 && progress.current > 0) stop.request_stop();
        if (failureKind == 4 && progress.current > 0) pauseCancelled = true;
      }, [&] { return !pauseCancelled; }, false, [&](const auto &destination, const auto &) {
        folder = destination;
        if (failureKind == 1) budget.limits.maximumTotalBytes = 1024 * 1024;
        if (failureKind == 3) budget.limits.reservedFreeBytes = std::numeric_limits<std::uint64_t>::max();
        return true;
      }, &budget);
  assert(!result && !error.empty());
  assert(budget.pendingWriteBytes == 0);
  assert(std::filesystem::exists(path));
  assert(std::filesystem::exists(folder / ".asobmashow_unzip_incomplete"));
  assert(!std::filesystem::exists(folder / ".asobmashow_unzip_complete"));
  bool parallelStarted = false;
  for (const auto &line : archive_file::debugLogLines()) {
    parallelStarted = parallelStarted || line.find(std::string("Starting parallel full ") +
        (sevenZip ? "7-Zip" : "RAR") + " unzip: " + path.string()) != std::string::npos;
    assert(line.find("Starting batched full unzip: " + path.string()) == std::string::npos);
  }
  assert(parallelStarted);
  if (sevenZip) assert(budget.writtenBytes <= 2 * 1024 * 1024);
  if (failureKind == 0) assert(error == "Unzip cancelled" && stop.stop_requested());
  if (failureKind == 4) assert(error == "Unzip cancelled" && pauseCancelled);
  if (failureKind == 1) assert(budget.exhausted && budget.writtenBytes <= 1024 * 1024 &&
      error.find("expanded-byte limit") != std::string::npos);
  if (failureKind == 3) assert(budget.exhausted && budget.writtenBytes == 0 &&
      error.find("free-space") != std::string::npos);
}

void testFullRarRebuildsMismatchedCachedPath() {
  TempDirectory temporary;
  const auto path = temporary.path() / "mismatched.rar";
  std::ofstream output(path, std::ios::binary);
  output.write(reinterpret_cast<const char *>(archive_rar_fixtures::rar4), sizeof(archive_rar_fixtures::rar4));
  output.close();
  const auto cacheDirectory = temporary.path() / "index";
  archive_file::setArchiveIndexCacheDirectory(cacheDirectory);
  std::vector<archive_file::Entry> entries;
  std::string error;
  assert(archive_file::listEntries(path, entries, &error) && entries.size() == 3);
  assert(entries.front().path == "test.txt");
  const auto cachePath = std::filesystem::directory_iterator(cacheDirectory)->path();
  {
    std::fstream cache(cachePath, std::ios::binary | std::ios::in | std::ios::out);
    cache.seekg(1);
    std::uint64_t keySize = 0;
    cache.read(reinterpret_cast<char *>(&keySize), sizeof(keySize));
    cache.seekg(static_cast<std::streamoff>(keySize) + 8 + 8 + 1 + 1 + 8 + 8, std::ios::cur);
    cache.seekp(cache.tellg());
    cache.put('r');
    assert(cache.good());
  }
  archive_file::clearArchiveIndexCacheForTesting();
  archive_file::setArchiveIndexCacheDirectory(cacheDirectory);
  assert(archive_file::listEntries(path, entries, &error) && entries.front().path == "rest.txt");
  archive_file::UnzipBudget serialBudget{.limits = {.maximumWorkers = 1}};
  const auto serial = archive_file::unzipArchiveFully(path, temporary.path() / "serial", &error,
      nullptr, nullptr, nullptr, false, nullptr, &serialBudget);
  assert(serial && std::filesystem::exists(path));
  archive_file::UnzipBudget budget{.limits = {.maximumWorkers = 4,
      .maximumMemoryBytes = 1024ull * 1024 * 1024}};
  const auto result = archive_file::unzipArchiveFully(path, temporary.path() / "output", &error,
      nullptr, nullptr, nullptr, false, nullptr, &budget);
  assert(result && std::filesystem::exists(path));
  for (const auto &folder : {serial->outputFolder, result->outputFolder}) {
    assert(std::filesystem::exists(folder / ".asobmashow_unzip_complete"));
    assert(!std::filesystem::exists(folder / "rest.txt"));
    std::ifstream restored(folder / "test.txt", std::ios::binary);
    assert(std::string((std::istreambuf_iterator<char>(restored)), {}) == "test text document\r\n");
  }
  archive_file::clearArchiveIndexCacheForTesting();
}

void writeFullUnzipOutputCollisionFixture(const std::filesystem::path &path,
                                         const std::vector<std::string> &names) {
  assert(names.size() == 4);
  const auto extension = path.extension();
  if (extension == ".rar") {
    std::vector<unsigned char> bytes(std::begin(archive_rar_fixtures::nonSolid),
                                     std::end(archive_rar_fixtures::nonSolid));
    const std::array<std::size_t, 4> headers{25, 123, 221, 319};
    for (std::size_t index = names.size(); index-- > 0;) {
      const auto header = headers[index];
      const auto &name = names[index];
      assert(!name.ends_with('/') && name.size() < 100);
      assert(bytes[header + 4] == 33 && bytes[header + 28] == 9);
      bytes.erase(bytes.begin() + header + 29, bytes.begin() + header + 38);
      bytes.insert(bytes.begin() + header + 29, name.begin(), name.end());
      bytes[header + 4] = static_cast<unsigned char>(24 + name.size());
      bytes[header + 28] = static_cast<unsigned char>(name.size());
      std::uint32_t crc = 0xffffffffu;
      for (std::size_t offset = header + 4; offset < header + 29 + name.size(); ++offset) {
        crc ^= bytes[offset];
        for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1u) ^ ((crc & 1u) ? 0xedb88320u : 0u);
      }
      writeLeU32(bytes.data() + header, crc ^ 0xffffffffu);
    }
    std::ofstream output(path, std::ios::binary);
    output.write(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    output.close();
    assert(output.good());
    return;
  }
  auto writer = makeArchiveWriteHandle();
  assert((extension == ".7z" ? archive_write_set_format_7zip(writer.get()) :
          extension == ".tar" ? archive_write_set_format_pax_restricted(writer.get()) :
                                archive_write_set_format_zip(writer.get())) == ARCHIVE_OK);
  if (extension == ".7z")
    assert(archive_write_set_options(writer.get(), "7zip:compression-level=1") == ARCHIVE_OK);
  assert(archive_write_open_filename(writer.get(), path.string().c_str()) == ARCHIVE_OK);
  char value = 'a';
  for (const auto &name : names) {
    const bool directory = name.ends_with('/');
    const std::string payload(directory ? 0 : 1024, value++);
    ArchiveEntryHandle entry(archive_entry_new(), archive_entry_free);
    archive_entry_set_pathname(entry.get(), name.c_str());
    archive_entry_set_filetype(entry.get(), directory ? AE_IFDIR : AE_IFREG);
    archive_entry_set_perm(entry.get(), 0644);
    archive_entry_set_size(entry.get(), payload.size());
    assert(archive_write_header(writer.get(), entry.get()) == ARCHIVE_OK);
    assert(archive_write_data(writer.get(), payload.data(), payload.size()) == static_cast<la_ssize_t>(payload.size()));
    assert(archive_write_finish_entry(writer.get()) == ARCHIVE_OK);
  }
  assert(archive_write_close(writer.get()) == ARCHIVE_OK);
}

void testFullUnzipOutputCollisions(const std::string &extension, std::size_t workers,
                                  const std::string &selectedCase = "") {
  struct Fixture {
    std::string name;
    std::vector<std::string> paths;
    bool collision;
  };
  const std::vector<Fixture> fixtures{
      {"duplicate", {"before.bin", "same.bin", "same.bin", "after.bin"}, true},
      {"case", {"before.bin", "File.bin", "file.bin", "after.bin"}, true},
      {"unicode", {"before.bin", "\xc3\xa9.bin", "e\xcc\x81.bin", "after.bin"}, true},
      {"directory-case", {"before.bin", "Song/a.bin", "song/b.bin", "after.bin"}, true},
      {"prefix", {"before.bin", "node", "node/child.bin", "after.bin"}, true},
      {"prefix-reversed", {"before.bin", "node/child.bin", "node", "after.bin"}, true},
      {"directory", {"before.bin", "node/", "node", "after.bin"}, true},
      {"short-name-first", {"before.bin", "LONGFI~1.BIN", "LongFileName.bin", "after.bin"}, false},
      {"long-name-first", {"before.bin", "LongFileName.bin", "LONGFI~1.BIN", "after.bin"}, false},
      {"shared-parent", {"song/a.bin", "song/b.bin", "song/sub/c.bin", "song/sub/d.bin"}, false},
      {"nonalias-prefix", {"song/a", "song/ab", "song/b/a", "song/b/ab"}, false},
      {"explicit-parent", {"song/", "song/a.bin", "song/b.bin", "song/sub/c.bin"}, false}};
  bool exercised = false;
  for (const auto &fixture : fixtures) {
    if (!selectedCase.empty() && fixture.name != selectedCase) continue;
    if (fixture.name.ends_with("name-first") && extension != ".zip") continue;
    if (extension == ".rar" && (fixture.name == "directory" || fixture.name == "explicit-parent")) continue;
    exercised = true;
    TempDirectory temporary;
    bool collision = fixture.collision;
    if (fixture.name == "case" || fixture.name == "unicode" || fixture.name == "directory-case" ||
        fixture.name.ends_with("name-first")) {
      const auto probe = temporary.path() / "probe";
      std::filesystem::create_directory(probe);
      if (fixture.name == "directory-case") {
        assert(std::filesystem::create_directory(probe / "Song"));
        collision = std::filesystem::exists(probe / "song");
      } else {
        std::ofstream output(probe / fixture.paths[1], std::ios::binary);
        output.put('x');
        output.close();
        assert(output.good());
        collision = std::filesystem::exists(probe / fixture.paths[2]);
      }
    }
    const auto path = temporary.path() / (fixture.name + extension);
    writeFullUnzipOutputCollisionFixture(path, fixture.paths);
    std::vector<archive_file::Entry> entries;
    std::string error;
    assert(archive_file::listEntries(path, entries, &error) && entries.size() == fixture.paths.size());
    std::multiset<std::string> expectedFiles;
    for (const auto &name : fixture.paths) {
      if (!name.ends_with('/')) expectedFiles.insert(name);
    }
    std::multiset<std::string> indexedFiles;
    for (const auto &entry : entries) {
      if (!entry.directory) indexedFiles.insert(fspath_to_utf8(entry.path));
    }
    if (fixture.name == "unicode") {
      assert(indexedFiles.count("before.bin") == 1 && indexedFiles.count("after.bin") == 1);
      const auto composedCount = indexedFiles.count(fixture.paths[1]);
      const auto decomposedCount = indexedFiles.count(fixture.paths[2]);
      assert(composedCount + decomposedCount == 2);
      collision = collision || composedCount == 2 || decomposedCount == 2;
    } else {
      assert(indexedFiles == expectedFiles);
    }
    std::ifstream originalInput(path, std::ios::binary);
    const std::string original((std::istreambuf_iterator<char>(originalInput)), {});
    originalInput.close();
    const auto outputRoot = temporary.path() / "output";
    archive_file::UnzipBudget budget{.limits = {.maximumWorkers = workers,
        .maximumMemoryBytes = 256ull * 1024 * 1024}};
    std::cerr << "Full unzip output collision: " << extension << ' ' << fixture.name
              << " workers=" << workers << " reject=" << collision << '\n';
    const auto result = archive_file::unzipArchiveFully(path, outputRoot, &error,
        nullptr, nullptr, nullptr, false, nullptr, &budget);
    assert(std::filesystem::exists(path));
    std::ifstream retainedInput(path, std::ios::binary);
    assert(std::string((std::istreambuf_iterator<char>(retainedInput)), {}) == original);
    assert(budget.pendingWriteBytes == 0);
    if (collision) {
      assert(!result && !error.empty());
      assert(budget.writtenBytes == 0);
      if (std::filesystem::exists(outputRoot)) {
        for (const auto &entry : std::filesystem::recursive_directory_iterator(outputRoot)) {
          assert(entry.path().filename() != ".asobmashow_unzip_complete");
          assert(entry.path().filename() != ".asobmashow_unzip_complete.tmp");
          if (entry.is_regular_file() && entry.path().filename() != ".asobmashow_unzip_incomplete") {
            assert(entry.file_size() == 0);
          }
        }
      }
    } else {
      const std::size_t payloadSize = extension == ".rar" ? 1024 * 1024 : 1024;
      if (!result) {
        std::cerr << "Full unzip failed: " << error << '\n';
      } else if (result->fileCount != expectedFiles.size()) {
        std::cerr << "Full unzip file count: " << result->fileCount
                  << " expected=" << expectedFiles.size() << '\n';
      }
      assert(result && result->fileCount == expectedFiles.size());
      assert(budget.writtenBytes == payloadSize * expectedFiles.size());
      assert(std::filesystem::exists(result->outputFolder / ".asobmashow_unzip_complete"));
      assert(!std::filesystem::exists(result->outputFolder / ".asobmashow_unzip_incomplete"));
      for (std::size_t index = 0; index < fixture.paths.size(); ++index) {
        const auto destination = result->outputFolder / fixture.paths[index];
        if (fixture.paths[index].ends_with('/')) {
          assert(std::filesystem::is_directory(destination));
          continue;
        }
        const auto actual = readTestFile(destination);
        assert(actual == std::string(payloadSize, static_cast<char>('a' + index)));
      }
    }
  }
  assert(exercised);
}

void testFullUnzipKeepsReservedOutputIdentities(const std::string &extension,
                                               std::size_t workers) {
  TempDirectory temporary;
  const auto archivePath = temporary.path() / ("reservations" + extension);
  const std::vector<std::string> names{
      "file0.bin", "file1.bin", "song/file2.bin", "song/file3.bin"};
  writeFullUnzipOutputCollisionFixture(archivePath, names);
  const auto identities = temporary.path() / "identities";
  assert(std::filesystem::create_directory(identities));
  std::filesystem::path outputFolder;
  bool captured = false;
  std::string error;
  archive_file::UnzipBudget budget{.limits = {.maximumWorkers = workers,
      .maximumMemoryBytes = 256ull * 1024 * 1024}};
  const auto result = archive_file::unzipArchiveFully(
      archivePath, temporary.path() / "output", &error, nullptr, nullptr,
      [&] {
        if (captured || outputFolder.empty()) return true;
        for (const auto &name : names) {
          if (!std::filesystem::is_regular_file(outputFolder / name) ||
              std::filesystem::file_size(outputFolder / name) != 0) return true;
        }
        for (std::size_t index = 0; index < names.size(); ++index) {
          std::filesystem::create_hard_link(outputFolder / names[index],
                                            identities / std::to_string(index));
        }
        captured = true;
        return true;
      }, false, [&](const auto &folder, const auto &) { outputFolder = folder; return true; }, &budget);
  assert(result && captured);
  const std::size_t payloadSize = extension == ".rar" ? 1024 * 1024 : 1024;
  for (std::size_t index = 0; index < names.size(); ++index) {
    const auto identity = identities / std::to_string(index);
    assert(std::filesystem::equivalent(identity, result->outputFolder / names[index]));
    assert(readTestFile(identity) ==
           std::string(payloadSize, static_cast<char>('a' + index)));
  }
}

void testPipelinedUnzipCancellationDrainsWithoutCompleting(const std::string &extension) {
  TempDirectory temporary;
  const auto path = temporary.path() / ("cancel-pipeline" + extension);
  writeFullUnzipBudgetFixture(path, 1024 * 1024);
  archive_file::UnzipBudget budget{.limits = {.maximumWorkers = 2}};
  std::stop_source stop;
  const auto token = stop.get_token();
  const auto caller = std::this_thread::get_id();
  std::filesystem::path output;
  std::string error;
  const auto result = archive_file::unzipArchiveFully(
      path, temporary.path() / "output", &error, &token, nullptr, [&] {
        if (std::this_thread::get_id() != caller) stop.request_stop();
        return !stop.stop_requested();
      }, false, [&](const auto &folder, const auto &) { output = folder; return true; }, &budget);
  assert(!result && stop.stop_requested() && budget.writtenBytes == 0);
  assert(error == "Unzip cancelled");
  assert(std::filesystem::exists(path));
  assert(std::filesystem::exists(output / ".asobmashow_unzip_incomplete"));
  assert(!std::filesystem::exists(output / ".asobmashow_unzip_complete"));
}

void testFullUnzipRuntimeSpaceCheckPreservesIncompleteOutput(const std::string &extension) {
  TempDirectory temporary;
  const auto path = temporary.path() / ("space" + extension);
  writeFullUnzipBudgetFixture(path);
  archive_file::UnzipBudget budget{.limits = {.maximumWorkers = 1}};
  std::filesystem::path output;
  bool wroteFile = false;
  std::string error;
  const auto result = archive_file::unzipArchiveFully(
      path, temporary.path() / "output", &error, nullptr,
      [&](const archive_file::UnzipProgress &progress) {
        if (progress.current > 0 && progress.fraction < 0.98) {
          wroteFile = true;
          budget.limits.reservedFreeBytes = std::numeric_limits<std::uint64_t>::max();
        }
      }, nullptr, true,
      [&](const auto &folder, const auto &) { output = folder; return true; }, &budget);
  assert(wroteFile && !result && budget.exhausted && budget.writtenBytes == 1024);
  assert(error.find("free-space") != std::string::npos);
  assert(std::filesystem::exists(path));
  assert(std::filesystem::exists(output / ".asobmashow_unzip_incomplete"));
  assert(!std::filesystem::exists(output / ".asobmashow_unzip_complete"));
}

void testFullUnzipRuntimeByteLimitCannotRestartFallback(const std::string &extension) {
  TempDirectory temporary;
  const auto path = temporary.path() / ("runtime" + extension);
  writeFullUnzipBudgetFixture(path);
  const auto cacheDirectory = temporary.path() / "index";
  archive_file::setArchiveIndexCacheDirectory(cacheDirectory);
  std::vector<archive_file::Entry> entries;
  std::string error;
  assert(archive_file::listEntries(path, entries, &error) && entries.size() == 2);
  const auto cachePath = std::filesystem::directory_iterator(cacheDirectory)->path();
  {
    std::fstream cache(cachePath, std::ios::binary | std::ios::in | std::ios::out);
    const auto readSize = [&] {
      std::uint64_t size = 0;
      cache.read(reinterpret_cast<char *>(&size), sizeof(size));
      assert(cache.good());
      return size;
    };
    cache.seekg(1);
    const auto keySize = readSize();
    cache.seekg(static_cast<std::streamoff>(keySize) + 8 + 8 + 1 + 1, std::ios::cur);
    assert(readSize() == 2);
    for (int entryIndex = 0; entryIndex < 2; ++entryIndex) {
      const auto pathSize = readSize();
      cache.seekg(static_cast<std::streamoff>(pathSize) + 1, std::ios::cur);
      const auto sizeOffset = cache.tellg();
      cache.seekp(sizeOffset);
      const std::uint64_t understatedSize = 1;
      cache.write(reinterpret_cast<const char *>(&understatedSize), sizeof(understatedSize));
      cache.seekg(sizeOffset + std::streamoff(8 + 8 + 8 + 1));
    }
    assert(cache.good());
  }
  archive_file::clearArchiveIndexCacheForTesting();
  archive_file::setArchiveIndexCacheDirectory(cacheDirectory);
  assert(archive_file::listEntries(path, entries, &error) && entries.size() == 2);
  assert(entries[0].size == 1 && entries[1].size == 1);
  archive_file::UnzipBudget rejected{.limits = {.maximumArchiveBytes = 1024, .maximumWorkers = 1}};
  assert(!archive_file::unzipArchiveFully(path, temporary.path() / "rejected", &error,
      nullptr, nullptr, nullptr, false, nullptr, &rejected));
  assert(rejected.exhausted && rejected.writtenBytes == 0);
  assert(!std::filesystem::exists(temporary.path() / "rejected/runtime"));
  archive_file::UnzipBudget budget{.limits = {.maximumArchiveBytes = 2048, .maximumWorkers = 1}};
  std::filesystem::path output;
  const auto result = archive_file::unzipArchiveFully(
      path, temporary.path() / "output", &error, nullptr, nullptr, nullptr, true,
      [&](const auto &folder, const auto &) {
        output = folder;
        budget.limits.maximumArchiveBytes = 1024;
        return true;
      }, &budget);
  assert(!result && budget.exhausted && budget.writtenBytes == 1024);
  assert(error.find("expanded-byte limit") != std::string::npos);
  assert(std::filesystem::file_size(output / "first.bin") == 1024);
  assert(!std::filesystem::exists(output / "second.bin") ||
         std::filesystem::file_size(output / "second.bin") == 0);
  assert(std::filesystem::exists(output / ".asobmashow_unzip_incomplete"));
  assert(!std::filesystem::exists(output / ".asobmashow_unzip_complete"));
  archive_file::setArchiveIndexCacheDirectory({});
  archive_file::clearArchiveIndexCacheForTesting();
}

void testFullUnzipExactBudgetAndReuseDoNotChargeEstimatedBytes(const std::string &extension) {
  TempDirectory temporary;
  const auto path = temporary.path() / ("exact" + extension);
  writeFullUnzipBudgetFixture(path);
  archive_file::UnzipBudget budget{
      .limits = {.maximumArchiveBytes = 2048, .maximumTotalBytes = 2048}};
  std::string error;
  const auto result = archive_file::unzipArchiveFully(
      path, temporary.path() / "output", &error, nullptr, nullptr, nullptr, true,
      nullptr, &budget);
  assert(result && !budget.exhausted && budget.writtenBytes == 2048);
  assert(std::filesystem::file_size(result->outputFolder / "first.bin") == 1024);
  assert(std::filesystem::file_size(result->outputFolder / "second.bin") == 1024);
  const auto reused = archive_file::unzipArchiveFully(
      path, temporary.path() / "output", &error, nullptr, nullptr, nullptr, true,
      nullptr, &budget);
  assert(reused && reused->outputFolder == result->outputFolder);
  assert(!budget.exhausted && budget.writtenBytes == 2048);
}

void testFullUnzipUnderstatedSizeCannotExceedRuntimeBudget() {
  TempDirectory temporary;
  const auto path = temporary.path() / "understated.zip";
  writeStoredZipContents(path, "payload.bin", std::string(128 * 1024, 'x'), true);
  assert(understateZipUncompressedSizes(path, "payload.bin", 1));
  archive_file::UnzipBudget budget{.limits = {.maximumArchiveBytes = 1024}};
  std::filesystem::path output;
  std::string error;
  const auto result = archive_file::unzipArchiveFully(
      path, temporary.path() / "output", &error, nullptr, nullptr, nullptr, true,
      [&](const auto &folder, const auto &) { output = folder; return true; }, &budget);
  assert(!result && !output.empty());
  assert(budget.writtenBytes <= 1024);
  assert(!std::filesystem::exists(output / ".asobmashow_unzip_complete"));
  const auto payload = output / "payload.bin";
  assert(!std::filesystem::exists(payload) || std::filesystem::file_size(payload) <= 1024);
}

void testFullUnzipHonorsPauseDuringExtraction() {
  TempDirectory temporary;
  const auto archivePath = temporary.path() / "pause-during-unzip.zip";
  writeStoredZip(archivePath,
                 {"folder/first.bms", "folder/second.bms",
                  "folder/third.bms"});

  bool wroteFirstFile = false;
  int pauseCalls = 0;
  std::string error;
  const auto result = archive_file::unzipArchiveFully(
      archivePath, temporary.path() / "output", &error, nullptr,
      [&](const archive_file::UnzipProgress &progress) {
        if (progress.current > 0) wroteFirstFile = true;
      },
      [&] {
        ++pauseCalls;
        return !wroteFirstFile;
      });

  assert(!result.has_value());
  assert(wroteFirstFile);
  assert(pauseCalls > 0);
  assert(error == "Unzip cancelled");
}

void testArchiveIndexRejectsPreservedMetadataReplacement(bool coldCache,
                                                        bool replaceFile) {
  TempDirectory temporary;
  const auto archivePath = temporary.path() / "source.zip";
  const auto replacementPath = temporary.path() / "replacement.zip";
  const auto cacheDir = temporary.path() / "indexes";
  writeStoredZip(archivePath, {"old.wav"});
  writeStoredZip(replacementPath, {"new.wav"});
  const auto size = std::filesystem::file_size(archivePath);
  assert(std::filesystem::file_size(replacementPath) == size);
  const auto modified = std::filesystem::last_write_time(archivePath);
  const auto oldKey = archive_file::cacheKeyForPath(archivePath);
  const auto thumbnail = archive_file::makeVirtualPath(archivePath, "cover.rgba");
  const auto oldThumbnail = archive_file::materializedFileCachePath(thumbnail);
  archive_file::setArchiveIndexCacheDirectory(cacheDir);
  std::vector<archive_file::Entry> entries;
  std::string error;
  assert(archive_file::listEntries(archivePath, entries, &error));
  assert(entries.size() == 1 && entries.front().path == "old.wav");
  if (replaceFile) {
    std::filesystem::rename(replacementPath, archivePath);
  } else {
    std::filesystem::copy_file(replacementPath, archivePath,
                               std::filesystem::copy_options::overwrite_existing);
  }
  std::filesystem::last_write_time(archivePath, modified);
  assert(archive_file::cacheKeyForPath(archivePath) == oldKey);
  assert(archive_file::materializedFileCachePath(thumbnail) != oldThumbnail);
  if (coldCache) {
    archive_file::clearArchiveIndexCacheForTesting();
    archive_file::setArchiveIndexCacheDirectory(cacheDir);
  }
  entries.clear();
  assert(archive_file::listEntries(archivePath, entries, &error));
  assert(entries.size() == 1 && entries.front().path == "new.wav");
  archive_file::clearArchiveIndexCacheForTesting();
}

void testIndexVisitorStreamsAndReleasesStorageOnlyIndexes() {
  TempDirectory temporary;
  const auto archive = temporary.path() / "visit.zip";
  const auto cache = temporary.path() / "index";
  std::vector<std::string> paths;
  for (int i = 0; i < 1000; ++i) paths.push_back("folder/entry-" + std::to_string(i) + ".wav");
  writeStoredZip(archive, paths);
  archive_file::clearArchiveIndexCacheForTesting();
  archive_file::setArchiveIndexCacheDirectory(cache);
  std::string error;
  std::size_t entries = 0;
  assert(archive_file::visitIndexEntries(archive, [&](const auto &) { ++entries; return true; }, &error));
  assert(entries == 1000);
  assert(archive_file::residentArchiveIndexCountForTesting() == 0);
  bounded_allocation_probe::largest = 0;
  bounded_allocation_probe::enabled = true;
  entries = 0;
  const bool streamed = archive_file::visitIndexEntries(archive, [&](const auto &) { ++entries; return true; }, &error);
  bounded_allocation_probe::enabled = false;
  assert(streamed && entries == 1000);
  assert(bounded_allocation_probe::largest < 64 * 1024);
  assert(archive_file::residentArchiveIndexCountForTesting() == 0);

  const auto cacheFile = std::filesystem::directory_iterator(cache)->path();
  const auto validCache = readTestFile(cacheFile);
  auto corruptCache = validCache;
  const auto secondPath = corruptCache.find(paths[1]);
  assert(secondPath != std::string::npos);
  corruptCache[secondPath] = '/';
  {
    std::ofstream output(cacheFile, std::ios::binary | std::ios::trunc);
    output.write(corruptCache.data(), static_cast<std::streamsize>(corruptCache.size()));
    assert(output);
  }
  // Stopping the visitor is not cache corruption, even if unread records are bad.
  entries = 0;
  assert(!archive_file::visitIndexEntries(archive, [&](const auto &) { ++entries; return false; }, &error));
  assert(entries == 1 && readTestFile(cacheFile) == corruptCache);
  error.clear();
  entries = 0;
  bounded_allocation_probe::largest = 0;
  bounded_allocation_probe::enabled = true;
  const bool corruptStreamed = archive_file::visitIndexEntries(
      archive, [&](const auto &) { ++entries; return true; }, &error);
  bounded_allocation_probe::enabled = false;
  assert(!corruptStreamed && entries == 1 && !error.empty());
  // A failed measurement must not materialize all archive entries to repair
  // the cache. Discard it and leave rebuilding to a later independent request.
  assert(bounded_allocation_probe::largest < 64 * 1024);
  assert(!std::filesystem::exists(cacheFile));
  assert(archive_file::residentArchiveIndexCountForTesting() == 0);
  error.clear();
  entries = 0;
  assert(archive_file::visitIndexEntries(archive, [&](const auto &) { ++entries; return true; }, &error));
  assert(entries == 1000 && readTestFile(cacheFile) == validCache);
  assert(archive_file::residentArchiveIndexCountForTesting() == 0);

  // Scanning borrows the resident records in archive order. A later lookup
  // must reuse the same directory without copying its paths.
  const auto resident = archive_file::indexedEntries(archive, &error);
  assert(resident && resident->size() == paths.size());
  assert(archive_file::residentArchiveIndexCountForTesting() == 1);
  entries = 0;
  assert(archive_file::visitIndexEntries(archive, [&](const auto &entry) {
    assert(&entry == &resident->at(entries));
    assert(entry.path == paths[entries]);
    ++entries;
    return true;
  }, &error));
  assert(entries == paths.size());
  assert(archive_file::indexedEntries(archive, &error) == resident);
  assert(archive_file::residentArchiveIndexCountForTesting() == 1);
  archive_file::clearArchiveIndexCacheForTesting();
  // A scanner can finish classifying even after the cache evicts its index.
  assert(resident->front().path == paths.front() && resident->back().path == paths.back());
  entries = 0;
  assert(!archive_file::visitIndexEntries(archive, [&](const auto &) { ++entries; return false; }, &error));
  assert(entries == 1 && archive_file::residentArchiveIndexCountForTesting() == 0);
  archive_file::setArchiveIndexCacheDirectory({});
}

void testArchiveIndexPersistsAcrossColdCacheRestart() {
  constexpr int kEntryCount = 20;
  TempDirectory temporary;
  const auto archivePath = temporary.path() / "persist.zip";
  std::vector<std::string> entryPaths;
  entryPaths.reserve(kEntryCount);
  for (int index = 0; index < kEntryCount; ++index) {
    entryPaths.push_back("folder/entry-" + std::to_string(index) + ".bms");
  }
  writeStoredZip(archivePath, entryPaths);
  const auto cacheDir = temporary.path() / "idx";
  std::filesystem::create_directories(cacheDir);

  archive_file::setArchiveIndexCacheDirectory(cacheDir);

  std::vector<archive_file::Entry> firstEntries;
  std::string error;
  assert(archive_file::listEntries(archivePath, firstEntries, &error));
  assert(firstEntries.size() == kEntryCount);

  // Simulate a cold restart: drop the in-memory index and re-list. The
  // persisted index file should be reloaded from disk (same size/mtime),
  // reproducing the same entry count without rebuilding from the archive.
  archive_file::clearArchiveIndexCacheForTesting();
  archive_file::setArchiveIndexCacheDirectory(cacheDir);
  std::vector<archive_file::Entry> reloadedEntries;
  assert(archive_file::listEntries(archivePath, reloadedEntries, &error));
  assert(reloadedEntries.size() == kEntryCount);

  // A changed archive (different mtime) must not trust the stale disk index;
  // it rebuilds and still yields the correct count.
  std::error_code touchError;
  std::filesystem::last_write_time(
      archivePath, std::filesystem::file_time_type(
                       std::filesystem::last_write_time(archivePath) +
                       std::chrono::seconds(2)),
      touchError);
  assert(!touchError);
  archive_file::clearArchiveIndexCacheForTesting();
  archive_file::setArchiveIndexCacheDirectory(cacheDir);
  std::vector<archive_file::Entry> rebuiltEntries;
  assert(archive_file::listEntries(archivePath, rebuiltEntries, &error));
  assert(rebuiltEntries.size() == kEntryCount);

  archive_file::setArchiveIndexCacheDirectory({});
  archive_file::clearArchiveIndexCacheForTesting();
}

void testArchiveIndexPrunesOrphanedCacheFiles() {
  TempDirectory temporary;
  const auto cacheDir = temporary.path() / "idx";
  std::filesystem::create_directories(cacheDir);
  archive_file::setArchiveIndexCacheDirectory(cacheDir);

  const auto keepArchive = temporary.path() / "keep.zip";
  const auto removedArchive = temporary.path() / "removed.zip";
  writeStoredZip(keepArchive, {"keep/a.bms"});
  writeStoredZip(removedArchive, {"removed/a.bms"});

  std::string error;
  std::vector<archive_file::Entry> entries;
  assert(archive_file::listEntries(keepArchive, entries, &error));
  assert(archive_file::listEntries(removedArchive, entries, &error));

  // Both archives have cache files.
  std::size_t before = 0;
  for (const auto &entry : std::filesystem::directory_iterator(cacheDir)) {
    if (entry.is_regular_file()) {
      ++before;
    }
  }
  assert(before == 2);

  // Prune with only the still-present archive listed: removed.zip's cache file
  // is dropped, keep.zip's is retained.
  const std::size_t pruned =
      archive_file::pruneArchiveIndexCache({keepArchive});
  assert(pruned == 1);

  std::size_t after = 0;
  for (const auto &entry : std::filesystem::directory_iterator(cacheDir)) {
    if (entry.is_regular_file()) {
      ++after;
    }
  }
  assert(after == 1);

  // The surviving archive still reloads from disk after clearing memory.
  archive_file::clearArchiveIndexCacheForTesting();
  archive_file::setArchiveIndexCacheDirectory(cacheDir);
  std::vector<archive_file::Entry> reloaded;
  assert(archive_file::listEntries(keepArchive, reloaded, &error));
  assert(reloaded.size() == 1);

  archive_file::setArchiveIndexCacheDirectory({});
  archive_file::clearArchiveIndexCacheForTesting();
}

void testArchiveIndexPrunesOrphanedTmpCacheFiles() {
  TempDirectory temporary;
  const auto cacheDir = temporary.path() / "idx";
  std::filesystem::create_directories(cacheDir);
  archive_file::setArchiveIndexCacheDirectory(cacheDir);

  const auto keepArchive = temporary.path() / "keep.zip";
  const auto removedArchive = temporary.path() / "removed.zip";
  writeStoredZip(keepArchive, {"keep/a.bms"});
  writeStoredZip(removedArchive, {"removed/a.bms"});

  std::string error;
  std::vector<archive_file::Entry> entries;
  assert(archive_file::listEntries(keepArchive, entries, &error));
  assert(archive_file::listEntries(removedArchive, entries, &error));

  std::vector<std::filesystem::path> indexes;
  for (const auto &entry : std::filesystem::directory_iterator(cacheDir)) {
    if (entry.path().extension() == ".idx") indexes.push_back(entry.path());
  }
  assert(indexes.size() == 2);
  // Simulate interrupted legacy and exclusive writes, including a crash
  // before the first successful publication for a third archive.
  indexes.push_back(cacheDir / "archive-index-0000000000000000.idx");
  const auto stale = std::filesystem::file_time_type::clock::now() - 48h;
  for (const auto &index : indexes) {
    for (const auto suffix : {".tmp", ".tmp-0123456789abcdef"}) {
      const auto abandoned = index.string() + suffix;
      std::ofstream(abandoned) << "interrupted";
      std::filesystem::last_write_time(abandoned, stale);
    }
    std::ofstream(index.string() + ".tmp-0000000000000001") << "in-flight";
  }

  // Discard the removed index and all six stale siblings. Fresh writes
  // survive even when their archive is missing from this scan.
  const std::size_t pruned =
      archive_file::pruneArchiveIndexCache({keepArchive});
  assert(pruned == 7);
  for (const auto &index : indexes) {
    assert(!std::filesystem::exists(index.string() + ".tmp"));
    assert(!std::filesystem::exists(index.string() + ".tmp-0123456789abcdef"));
    assert(readTestFile(index.string() + ".tmp-0000000000000001") == "in-flight");
  }

  archive_file::setArchiveIndexCacheDirectory({});
  archive_file::clearArchiveIndexCacheForTesting();
}

void testArchiveIndexPruningPreservesUnrelatedFiles() {
  TempDirectory temporary;
  const auto cacheDir = temporary.path() / "idx";
  std::filesystem::create_directories(cacheDir);
  archive_file::setArchiveIndexCacheDirectory(cacheDir);
  const char *names[] = {"short", "sixsix", "seven77", "user.idx", "user.idx.tmp",
                         "archive-index-123.idx", "archive-index-000000000000000z.idx.tmp"};
  for (const auto *name : names) std::ofstream(cacheDir / name) << "unrelated";
  assert(archive_file::pruneArchiveIndexCache({}) == 0);
  for (const auto *name : names) assert(readTestFile(cacheDir / name) == "unrelated");
#ifndef _WIN32
  const auto linkedRoot = temporary.path() / "linked-index";
  std::filesystem::create_directory_symlink(cacheDir, linkedRoot);
  const auto target = cacheDir / "archive-index-0000000000000000.idx";
  std::ofstream(target) << "outside";
  archive_file::setArchiveIndexCacheDirectory(linkedRoot);
  assert(archive_file::pruneArchiveIndexCache({}) == 0);
  assert(readTestFile(target) == "outside");
#endif
  archive_file::clearArchiveIndexCacheForTesting();
}

void testCorruptIndexPathIsRebuilt(const std::string &kind) {
  std::stop_source cancellation;
  const auto token = cancellation.get_token();
  std::jthread watchdog([&](std::stop_token stop) {
    std::mutex mutex;
    std::condition_variable_any finished;
    std::unique_lock lock(mutex);
    finished.wait_for(lock, stop, 2s, [] { return false; });
    if (stop.stop_requested()) return;
    cancellation.request_stop();
    std::cerr << "Requesting cancellation for cached-path unzip: " << kind << '\n';
    if (!finished.wait_for(lock, stop, 3s, [] { return false; }) && !stop.stop_requested()) {
      std::cerr << "FAIL: cached-path unzip exceeded process timeout: " << kind << '\n';
      std::_Exit(86);
    }
  });
  TempDirectory temporary;
  const auto archivePath = temporary.path() / "corrupt-path.zip";
  const auto cacheDirectory = temporary.path() / "idx";
  const auto outputRoot = temporary.path() / "output";
  const std::string forged = kind == "root" ? "/ong/chart0.bms" :
      kind == "traversal" ? "../escaped/reservation.bin" :
      kind == "dot" ? "song/./chart0.bms" :
      kind == "normalized-traversal" ? "song/../chart0.bms" :
      kind == "separators" ? "song//chart0.bms" :
      kind == "backslash" ? "song\\chart0.bms" :
      std::string("song/ch\0rt0.bms", 15);
  const std::string original = kind == "root" ? "song/chart0.bms" :
      std::string(forged.size() - 4, 'a') + ".bms";
  writeStoredZip(archivePath, {original, "other.bms"});
  const auto readBytes = [](const std::filesystem::path &path) {
    std::ifstream input(path, std::ios::binary);
    assert(input);
    return std::string((std::istreambuf_iterator<char>(input)), {});
  };
  const auto archiveBytes = readBytes(archivePath);
  const auto archiveTime = std::filesystem::last_write_time(archivePath);
  const auto archiveIdentity = archive_source_identity::KeyForPath(archivePath);
  archive_file::setArchiveIndexCacheDirectory(cacheDirectory);
  std::vector<archive_file::Entry> entries;
  std::string error;
  assert(archive_file::listEntries(archivePath, entries, &error));
  assert(entries.size() == 2 && entries.front().path == original);
  const auto cacheFile = std::filesystem::directory_iterator(cacheDirectory)->path();
  const auto originalCache = readBytes(cacheFile);
  {
    std::fstream cache(cacheFile, std::ios::binary | std::ios::in | std::ios::out);
    const auto readSize = [&] {
      std::uint64_t value = 0;
      cache.read(reinterpret_cast<char *>(&value), sizeof(value));
      assert(cache.good());
      return value;
    };
    cache.seekg(1);
    const auto keySize = readSize();
    cache.seekg(static_cast<std::streamoff>(keySize) + 8 + 8 + 1 + 1, std::ios::cur);
    assert(readSize() == 2);
    assert(readSize() == forged.size());
    const auto pathOffset = cache.tellg();
    cache.seekp(pathOffset);
    cache.write(forged.data(), static_cast<std::streamsize>(forged.size()));
    cache.close();
    assert(cache);
    auto expectedCache = originalCache;
    expectedCache.replace(static_cast<std::size_t>(pathOffset), forged.size(), forged);
    assert(readBytes(cacheFile) == expectedCache);
  }
  for (int restart = 0; restart < 2; ++restart) {
    archive_file::clearArchiveIndexCacheForTesting();
    archive_file::setArchiveIndexCacheDirectory(cacheDirectory);
    assert(archive_file::listEntries(archivePath, entries, &error));
    assert(entries.size() == 2 && entries.front().path == original);
    archive_file::UnzipBudget budget{.limits = {.maximumWorkers = 2}};
    bool outsideReservation = false;
    const auto result = archive_file::unzipArchiveFully(archivePath, outputRoot, &error,
        &token, nullptr, [&] {
          outsideReservation |= std::filesystem::exists(outputRoot / "escaped");
          return true;
        }, false, nullptr, &budget);
    assert(!outsideReservation && !std::filesystem::exists(outputRoot / "escaped"));
    assert(result && result->fileCount == 2);
    assert(std::filesystem::exists(result->outputFolder / original));
    assert(readBytes(result->outputFolder / original) == "entry");
    assert(readBytes(result->outputFolder / "other.bms") == "entry");
    assert(readBytes(archivePath) == archiveBytes);
    assert(std::filesystem::last_write_time(archivePath) == archiveTime);
    assert(archive_source_identity::KeyForPath(archivePath) == archiveIdentity);
    assert(archive_file::listEntries(archivePath, entries, &error));
    assert(entries.size() == 2 && entries.front().path == original);
    const bool restoredFromDisk = archive_file::debugLogText().find(
        "Loaded archive index from disk cache: " + archivePath.string()) != std::string::npos;
    assert(restoredFromDisk == (restart == 1));
  }
  archive_file::clearArchiveIndexCacheForTesting();
}

void testCanonicalDiskCachePreservesSupportedNames() {
  TempDirectory temporary;
  const auto archivePath = temporary.path() / "valid-paths.zip";
  const auto cacheDirectory = temporary.path() / "idx";
  const std::vector<std::string> names = {
      "nested/deeper/chart.bms", "space dir/ [mix] #1.bms", "hidden/.chart.bms",
      "unicode/한글-日本語-é.bms"};
  writeStoredZip(archivePath, names);
  archive_file::setArchiveIndexCacheDirectory(cacheDirectory);
  std::vector<archive_file::Entry> entries;
  std::string error;
  assert(archive_file::listEntries(archivePath, entries, &error));
  archive_file::clearArchiveIndexCacheForTesting();
  archive_file::setArchiveIndexCacheDirectory(cacheDirectory);
  assert(archive_file::listEntries(archivePath, entries, &error));
  const auto result = archive_file::unzipArchiveFully(archivePath, temporary.path() / "output", &error);
  assert(result && result->fileCount == names.size());
  assert(archive_file::debugLogText().find("Loaded archive index from disk cache: " +
      archivePath.string()) != std::string::npos);
  for (const auto &name : names) {
    std::vector<unsigned char> bytes;
    assert(archive_file::readFile(archive_file::makeVirtualPath(archivePath, utf8_to_path_t(name)), bytes, &error));
    assert(std::string(bytes.begin(), bytes.end()) == "entry");
    std::ifstream extracted(result->outputFolder / utf8_to_path_t(name), std::ios::binary);
    assert(std::string((std::istreambuf_iterator<char>(extracted)), {}) == "entry");
  }
  archive_file::clearArchiveIndexCacheForTesting();
}

void testCorruptIndexEntryCountIsRejected() {
  TempDirectory temporary;
  const auto archivePath = temporary.path() / "corrupt-count.zip";
  writeStoredZip(archivePath, {"folder/a.bms", "folder/b.bms"});
  const auto cacheDir = temporary.path() / "idx";
  std::filesystem::create_directories(cacheDir);
  archive_file::setArchiveIndexCacheDirectory(cacheDir);

  std::string error;
  std::vector<archive_file::Entry> entries;
  assert(archive_file::listEntries(archivePath, entries, &error));
  assert(entries.size() == 2);

  std::filesystem::path cacheFile;
  for (const auto &entry : std::filesystem::directory_iterator(cacheDir)) {
    std::error_code typeError;
    if (entry.is_regular_file(typeError) && !typeError &&
        entry.path().extension() == ".idx") {
      cacheFile = entry.path();
      break;
    }
  }
  assert(!cacheFile.empty());

  std::ifstream input(cacheFile, std::ios::binary);
  assert(input);
  std::string bytes((std::istreambuf_iterator<char>(input)),
                    std::istreambuf_iterator<char>());
  input.close();
  // Layout: version(1) + keyLen(8) + key + size(8) + mtime(8) + backend(1) +
  // sevenZipFormat(1) + entryCount(8). Overwrite the entry count with a value
  // far larger than the file could ever hold; the loader must reject it
  // instead of allocating an unbounded entry vector.
  assert(bytes.size() >= 1 + 8 + 8 + 8 + 1 + 1 + 8);
  const std::uint64_t keyLen =
      static_cast<std::uint64_t>(static_cast<unsigned char>(bytes[1])) |
      (static_cast<std::uint64_t>(static_cast<unsigned char>(bytes[2])) << 8) |
      (static_cast<std::uint64_t>(static_cast<unsigned char>(bytes[3])) << 16) |
      (static_cast<std::uint64_t>(static_cast<unsigned char>(bytes[4])) << 24) |
      (static_cast<std::uint64_t>(static_cast<unsigned char>(bytes[5])) << 32) |
      (static_cast<std::uint64_t>(static_cast<unsigned char>(bytes[6])) << 40) |
      (static_cast<std::uint64_t>(static_cast<unsigned char>(bytes[7])) << 48) |
      (static_cast<std::uint64_t>(static_cast<unsigned char>(bytes[8])) << 56);
  const std::size_t entryCountOffset = 1 + 8 + static_cast<std::size_t>(keyLen) +
                                       8 + 8 + 1 + 1;
  assert(entryCountOffset + 8 <= bytes.size());
  bytes[entryCountOffset + 0] = '\xff';
  bytes[entryCountOffset + 1] = '\xff';
  bytes[entryCountOffset + 2] = '\xff';
  bytes[entryCountOffset + 3] = '\xff';
  bytes[entryCountOffset + 4] = '\xff';
  bytes[entryCountOffset + 5] = '\xff';
  bytes[entryCountOffset + 6] = '\xff';
  bytes[entryCountOffset + 7] = '\xff';
  {
    std::ofstream output(cacheFile, std::ios::binary | std::ios::trunc);
    assert(output);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    output.close();
  }

  // A corrupt index is discarded and the archive is re-listed instead of
  // crashing on an unbounded reserve.
  archive_file::clearArchiveIndexCacheForTesting();
  archive_file::setArchiveIndexCacheDirectory(cacheDir);
  entries.clear();
  error.clear();
  assert(archive_file::listEntries(archivePath, entries, &error));
  assert(entries.size() == 2);

  archive_file::setArchiveIndexCacheDirectory({});
  archive_file::clearArchiveIndexCacheForTesting();
}

void testSingleFlightWaiterCancellation(bool completeBuilderDuringWaiterCallback) {
  TempDirectory temporary;
  const auto archivePath = temporary.path() /
      (completeBuilderDuringWaiterCallback ? "completed-builder.zip"
                                          : "paused-builder.zip");
  const auto callbackArchivePath = temporary.path() / "callback.zip";
  writeStoredZip(archivePath, {"song.bms"});
  writeStoredZip(callbackArchivePath, {"callback.bms"});
  archive_file::clearArchiveIndexCacheForTesting();
  archive_file::resetSingleFlightWaiterCountForTesting();

  std::promise<void> builderPaused;
  auto builderPausedFuture = builderPaused.get_future();
  std::promise<void> resumeBuilder;
  auto resumeBuilderFuture = resumeBuilder.get_future().share();
  auto builder = std::async(std::launch::async, [&] {
    bool paused = false;
    std::vector<archive_file::Entry> entries;
    std::string error;
    const bool listed = archive_file::listEntries(
        archivePath, entries, &error, [&] {
          if (!paused) {
            paused = true;
            builderPaused.set_value();
            assert(resumeBuilderFuture.wait_for(10s) ==
                   std::future_status::ready);
          }
          return true;
        });
    assert(listed);
    assert(error.empty());
    assert(entries.size() == 1);
    assert(entries.front().path == "song.bms");
  });
  assert(builderPausedFuture.wait_for(10s) == std::future_status::ready);

  auto healthyWaiter = std::async(std::launch::async, [&] {
    std::vector<archive_file::Entry> entries;
    std::string error;
    const bool listed = archive_file::listEntries(archivePath, entries, &error);
    assert(listed);
    assert(error.empty());
    assert(entries.size() == 1);
    assert(entries.front().path == "song.bms");
  });
  std::atomic_bool cancelWaiter{false};
  std::promise<void> waiterPaused;
  auto waiterPausedFuture = waiterPaused.get_future();
  std::promise<void> resumeWaiter;
  auto resumeWaiterFuture = resumeWaiter.get_future().share();
  std::vector<archive_file::Entry> cancelledEntries;
  std::string cancelledError;
  auto cancelledWaiter = std::async(std::launch::async, [&] {
    return archive_file::listEntries(
        archivePath, cancelledEntries, &cancelledError, [&] {
          if (!cancelWaiter.load(std::memory_order_acquire)) {
            return true;
          }
          waiterPaused.set_value();
          assert(resumeWaiterFuture.wait_for(10s) == std::future_status::ready);
          std::vector<archive_file::Entry> callbackEntries;
          std::string callbackError;
          const bool listed = archive_file::listEntries(
              callbackArchivePath, callbackEntries, &callbackError);
          assert(listed);
          assert(callbackError.empty());
          assert(callbackEntries.size() == 1);
          assert(callbackEntries.front().path == "callback.bms");
          return false;
        });
  });

  const auto registrationDeadline = std::chrono::steady_clock::now() + 10s;
  while (archive_file::singleFlightWaiterCountForTesting() < 2 &&
         std::chrono::steady_clock::now() < registrationDeadline) {
    std::this_thread::sleep_for(1ms);
  }
  assert(archive_file::singleFlightWaiterCountForTesting() == 2);
  cancelWaiter.store(true, std::memory_order_release);
  bool cancelledWhileBuilderPaused = false;
  if (completeBuilderDuringWaiterCallback) {
    assert(waiterPausedFuture.wait_for(10s) == std::future_status::ready);
    resumeBuilder.set_value();
    assert(builder.wait_for(10s) == std::future_status::ready);
    assert(healthyWaiter.wait_for(10s) == std::future_status::ready);
    resumeWaiter.set_value();
  } else {
    resumeWaiter.set_value();
    cancelledWhileBuilderPaused =
        cancelledWaiter.wait_for(2s) == std::future_status::ready;
    assert(builder.wait_for(0ms) == std::future_status::timeout);
    assert(healthyWaiter.wait_for(0ms) == std::future_status::timeout);
    resumeBuilder.set_value();
  }
  assert(builder.wait_for(10s) == std::future_status::ready);
  assert(healthyWaiter.wait_for(10s) == std::future_status::ready);
  assert(cancelledWaiter.wait_for(10s) == std::future_status::ready);
  builder.get();
  healthyWaiter.get();
  const bool cancelledListed = cancelledWaiter.get();
  assert(completeBuilderDuringWaiterCallback || cancelledWhileBuilderPaused);
  assert(!cancelledListed);
  assert(cancelledEntries.empty());
  assert(cancelledError == "Operation cancelled");

  std::vector<archive_file::Entry> cachedEntries;
  std::string cachedError;
  assert(archive_file::listEntries(archivePath, cachedEntries, &cachedError));
  assert(cachedError.empty());
  assert(cachedEntries.size() == 1);
  assert(cachedEntries.front().path == "song.bms");
  const auto logLines = archive_file::debugLogLines();
  const auto indexAttempts = std::count_if(
      logLines.begin(), logLines.end(), [&](const std::string &line) {
        return line.find("Indexing archive:") != std::string::npos &&
               line.find(archivePath.filename().string()) != std::string::npos;
      });
  assert(indexAttempts == 1);
}

void testSingleFlightWaitersDoNotEachReindexAfterFailedBuild() {
  constexpr int kWorkerCount = 6;
  TempDirectory temporary;
  // A file that pretends to be a ZIP but cannot be indexed: every build
  // attempt fails, which is what the single-flight waiters must observe
  // instead of each queueing its own full index build.
  const auto archivePath = temporary.path() / "broken.zip";
  {
    std::ofstream file(archivePath, std::ios::binary);
    file << "not a real zip archive payload";
  }
  archive_file::setArchiveIndexCacheDirectory({});
  archive_file::clearArchiveIndexCacheForTesting();
  archive_file::resetSingleFlightWaiterCountForTesting();

  struct Gate {
    std::mutex mutex;
    std::condition_variable cv;
    int arrived = 0;
    bool builderInsideBuild = false;
  };
  Gate gate;

  // Only the single-flight builder thread reaches a pause callback while
  // inside the index build body. Hold it there until every non-builder worker
  // is deterministically registered inside the single-flight wait (counted by
  // the production test hook), then abort the build. No timing heuristic: the
  // build cannot finish while the callback is blocked, so once the waiter
  // count is complete no worker can still fall through to a second build.
  auto pauseCallback = [&] {
    std::unique_lock<std::mutex> lock(gate.mutex);
    gate.builderInsideBuild = true;
    gate.cv.notify_all();
    const bool allWaitersRegistered = gate.cv.wait_for(
        lock, 10s, [&] {
          return archive_file::singleFlightWaiterCountForTesting() >=
                 static_cast<std::uint32_t>(kWorkerCount - 1);
        });
    return allWaitersRegistered;
  };

  std::vector<std::atomic_bool> results(kWorkerCount);
  std::vector<std::thread> workers;
  workers.reserve(kWorkerCount);
  for (int index = 0; index < kWorkerCount; ++index) {
    workers.emplace_back([&, index] {
      {
        std::unique_lock<std::mutex> lock(gate.mutex);
        ++gate.arrived;
        gate.cv.notify_all();
      }
      std::vector<archive_file::Entry> entries;
      std::string error;
      const bool listed = archive_file::listEntries(archivePath, entries,
                                                    &error, pauseCallback);
      results[index].store(listed, std::memory_order_release);
    });
  }

  {
    std::unique_lock<std::mutex> lock(gate.mutex);
    const bool primaryReachedGate = gate.cv.wait_for(lock, 10s, [&] {
      return gate.builderInsideBuild && gate.arrived == kWorkerCount;
    });
    assert(primaryReachedGate);
  }
  for (auto &worker : workers) {
    worker.join();
  }
  for (int index = 0; index < kWorkerCount; ++index) {
    assert(!results[index].load(std::memory_order_acquire));
  }

  // The one aborting builder logged the index attempt; no waiter re-indexed.
  const auto logLines = archive_file::debugLogLines();
  const std::string archiveName = archivePath.filename().string();
  const std::size_t indexAttempts = std::count_if(
      logLines.begin(), logLines.end(), [&](const std::string &line) {
        return line.find("Indexing archive:") != std::string::npos &&
               line.find(archiveName) != std::string::npos;
      });
  assert(indexAttempts == 1);
}

void testDebugLogRetainsNewestThousandLines() {
  for (int index = 0; index <= 1000; ++index) {
    archive_file::appendDebugLogLine("retention-marker-" +
                                     std::to_string(index));
  }

  const auto logLines = archive_file::debugLogLines();
  assert(logLines.size() == 1000);
  assert(logLines.front().find("retention-marker-1") != std::string::npos);
  assert(logLines.back().find("retention-marker-1000") != std::string::npos);
}

void testTemporaryCacheFacadeUsesPrivateRootAndLiveProtectionIdentity() {
  TempDirectory temporary;
  struct TemporaryRootEnvironment {
    std::array<const char *, 3> names{"TMPDIR", "TMP", "TEMP"};
    std::array<std::optional<std::string>, 3> previous;
    static void set(const char *name, const std::optional<std::string> &value) {
#ifdef _WIN32
      assert(_putenv_s(name, value ? value->c_str() : "") == 0);
#else
      assert((value ? setenv(name, value->c_str(), 1) : unsetenv(name)) == 0);
#endif
    }
    explicit TemporaryRootEnvironment(const std::filesystem::path &root) {
      for (std::size_t index = 0; index < names.size(); ++index) {
        if (const char *value = std::getenv(names[index])) previous[index] = value;
        set(names[index], root.string());
      }
    }
    ~TemporaryRootEnvironment() {
      for (std::size_t index = 0; index < names.size(); ++index) set(names[index], previous[index]);
    }
  } environment(temporary.path());
  // Never run cache cleanup unless the facade is confined to our owned root.
  assert(std::filesystem::equivalent(std::filesystem::temp_directory_path(), temporary.path()));
  const auto root = temporary.path() / "AsoBMaShowArchiveCache";
  const auto source = temporary.path() / "source.wav";
  const std::vector<unsigned char> bytes{'a', 'b'};
  std::string error;
  const auto output = archive_file::materializeFileBytes(source, bytes, &error);
  assert(output && output->parent_path() == root);
  assert(*output == archive_file::materializedFileCachePath(source));
  const auto other = archive_file::materializeFileBytes(temporary.path() / "other.wav", {'x', 'y', 'z'}, &error);
  assert(other && other != output && other->parent_path() == root);

  const auto alias = temporary.path() / "protected-alias";
  archive_file::setCachePathNormalizer([&](std::filesystem::path &path) {
    if (path == alias) path = *output;
  });
  struct ResetNormalizer {
    ~ResetNormalizer() { archive_file::setCachePathNormalizer({}); }
  } reset;
  archive_file::TemporaryCacheUsageResult usage;
  assert(archive_file::measureTemporaryCache(usage, &error));
  assert(usage.path == root && usage.bytes == 5 && usage.entries == 2);
  std::stop_source cancellation;
  cancellation.request_stop();
  const auto token = cancellation.get_token();
  assert(!archive_file::measureTemporaryCache(usage, &error, &token));
  assert(error == "Archive cache measurement cancelled.");

  archive_file::TemporaryCacheCleanupResult cleaned;
  assert(archive_file::cleanupTemporaryCache(cleaned, {alias}, &error));
  assert(cleaned.path == root && cleaned.removedEntries == 1 && cleaned.removedBytes == 3 && cleaned.skippedEntries == 1);
  assert(std::filesystem::exists(*output) && !std::filesystem::exists(*other));
  std::vector<unsigned char> retained;
  assert(archive_file::readFile(*output, retained, &error) && retained == bytes);
  assert(archive_file::cleanupTemporaryCache(cleaned, {}, &error));
  assert(cleaned.removedEntries == 1 && cleaned.removedBytes == 2 && !std::filesystem::exists(root));
  assert(archive_file::measureTemporaryCache(usage, &error, &token) && !usage.cacheExisted);
  std::atomic_bool cancelled = true;
  assert(!archive_file::materializeFileBytes(source, bytes, &error, &cancelled));
  assert(error == "Materialize cancelled." && !std::filesystem::exists(root));

  const auto archive = temporary.path() / "cover.zip";
  const auto cover = archive_file::makeVirtualPath(archive, "song/cover.bmp");
  const auto aliasCover = archive_file::makeVirtualPath(archive, "SONG/COVER.BMP");
  const std::string payload(2 * 1024 * 1024, 'b');
  writeStoredZipContents(archive, "song/cover.bmp", payload);
  assert(!archive_file::cachedMaterializedFile(cover));
  const auto first = archive_file::materializeFile(cover, &error);
  assert(first && std::filesystem::file_size(*first) == payload.size());
  bounded_allocation_probe::largest = 0;
  bounded_allocation_probe::enabled = true;
  const auto hit = archive_file::materializeFile(aliasCover, &error);
  bounded_allocation_probe::enabled = false;
  assert(first == hit && bounded_allocation_probe::largest < 64 * 1024);
  assert(archive_file::cachedMaterializedFile(cover) == hit);
  assert(!archive_file::cachedMaterializedFile(cover, &cancelled));
  std::filesystem::resize_file(*first, 7);
  assert(!archive_file::cachedMaterializedFile(cover));
  assert(archive_file::materializeFile(cover) == first && std::filesystem::file_size(*first) == payload.size());
  assert(std::filesystem::remove(*first) && !archive_file::cachedMaterializedFile(cover));
  assert(archive_file::materializeFile(cover) == first && std::filesystem::exists(*first));
  const auto modified = std::filesystem::last_write_time(archive);
  const auto replacement = temporary.path() / "replacement.zip";
  writeStoredZipContents(replacement, "song/cover.bmp", std::string(payload.size(), 'c'));
  std::filesystem::remove(archive);
  std::filesystem::rename(replacement, archive);
  std::filesystem::last_write_time(archive, modified);
  assert(!archive_file::cachedMaterializedFile(cover));
  const auto updated = archive_file::materializeFile(cover);
  assert(updated && updated != first && std::ifstream(*updated, std::ios::binary).get() == 'c');
}

void testCompressedTarForwardCursorReuse(std::string extension = ".tar.gz") {
  TempDirectory temporary;
  const auto path = temporary.path() / ("forward" + extension);
  constexpr std::size_t payloadSize = 32 * 1024 + 17;
  const auto payloadFor = [](unsigned index) {
    std::string payload(payloadSize, '\0');
    std::uint32_t random = index + 1;
    for (auto &byte : payload) { random = random * 1664525U + 1013904223U; byte = static_cast<char>(random >> 24); }
    return payload;
  };
  {
    auto writer = makeArchiveWriteHandle();
    assert(archive_write_set_format_pax_restricted(writer.get()) == ARCHIVE_OK);
    if (extension == ".tar.gz") assert(archive_write_add_filter_gzip(writer.get()) == ARCHIVE_OK);
    if (extension == ".tar.bz2") assert(archive_write_add_filter_bzip2(writer.get()) == ARCHIVE_OK);
    if (extension == ".tar.xz") assert(archive_write_add_filter_xz(writer.get()) == ARCHIVE_OK);
    if (extension == ".tar.zst") assert(archive_write_add_filter_zstd(writer.get()) == ARCHIVE_OK);
    assert(archive_write_open_filename(writer.get(), path.string().c_str()) == ARCHIVE_OK);
    for (unsigned i = 0; i < 6; ++i) {
      ArchiveEntryHandle entry(archive_entry_new(), archive_entry_free);
      const auto name = std::to_string(i) + ".txt";
      const auto payload = payloadFor(i);
      archive_entry_set_pathname(entry.get(), name.c_str());
      archive_entry_set_filetype(entry.get(), AE_IFREG);
      archive_entry_set_size(entry.get(), payload.size());
      assert(archive_write_header(writer.get(), entry.get()) == ARCHIVE_OK);
      assert(archive_write_data(writer.get(), payload.data(), payload.size()) == static_cast<la_ssize_t>(payload.size()));
    }
    assert(archive_write_close(writer.get()) == ARCHIVE_OK);
  }
  std::vector<archive_file::Entry> entries;
  assert(archive_file::listEntries(path, entries));
  const auto before = archive_file::archiveReaderStatsForTesting();
  for (unsigned i = 0; i < 6; ++i) {
    const auto name = std::to_string(i) + ".txt";
    const auto virtualPath = archive_file::makeVirtualPath(path, name);
    auto consume = [&](archive_file::FileData &&file) {
      assert(std::string(file.bytes.begin(), file.bytes.end()) == payloadFor(i));
      return true;
    };
    std::vector<archive_file::FileData> files;
    std::vector<unsigned char> bytes;
    switch (i) {
    case 0: assert(archive_file::readArchiveEntriesStreamingBounded(path, {name}, consume, payloadSize)); break;
    case 1: assert(archive_file::readArchiveEntriesStreaming(path, {name}, consume)); break;
    case 2:
      assert(archive_file::readArchiveEntries(path, {name}, files) && files.size() == 1);
      assert(consume(std::move(files.front()))); break;
    case 3:
      assert(archive_file::readFileBounded(virtualPath, bytes, payloadSize));
      assert(std::string(bytes.begin(), bytes.end()) == payloadFor(3)); break;
    case 4:
      assert(archive_file::readFile(virtualPath, bytes));
      assert(std::string(bytes.begin(), bytes.end()) == payloadFor(4)); break;
    default:
      assert(archive_file::readArchiveEntriesInRange(path, {name}, {i, i}, files) && files.size() == 1);
      assert(consume(std::move(files.front()))); break;
    }
  }
  const auto after = archive_file::archiveReaderStatsForTesting();
  const bool retained = extension == ".tar.gz" || extension == ".tar.bz2";
  assert(after.libarchiveOpens == before.libarchiveOpens + (retained ? 1 : 6));
  assert(after.libarchiveHeaders == before.libarchiveHeaders + (retained ? 6 : 21));
  std::vector<unsigned char> earlier;
  assert(archive_file::readFileBounded(archive_file::makeVirtualPath(path, "0.txt"), earlier, payloadSize));
  assert(std::string(earlier.begin(), earlier.end()) == payloadFor(0));
  assert(archive_file::archiveReaderStatsForTesting().libarchiveOpens == after.libarchiveOpens + 1);

  const auto replacement = temporary.path() / ("replacement" + extension);
  const auto mtime = std::filesystem::last_write_time(path);
  std::filesystem::copy_file(path, replacement);
  std::filesystem::last_write_time(replacement, mtime);
  std::filesystem::rename(replacement, path);
  const auto replacementOpens = archive_file::archiveReaderStatsForTesting().libarchiveOpens;
  assert(archive_file::readFileBounded(archive_file::makeVirtualPath(path, "1.txt"), earlier, payloadSize));
  assert(std::string(earlier.begin(), earlier.end()) == payloadFor(1));
  // Replacement rebuilds the index and opens a fresh payload cursor.
  assert(archive_file::archiveReaderStatsForTesting().libarchiveOpens == replacementOpens + 2);
  unsigned cancelledCallbacks = 0;
  assert(!archive_file::readArchiveEntriesStreamingBounded(path, {"2.txt"},
      [&](auto &&) { ++cancelledCallbacks; return false; }, payloadSize));
  assert(cancelledCallbacks == 1);
  const auto failedOpens = archive_file::archiveReaderStatsForTesting().libarchiveOpens;
  assert(archive_file::readFileBounded(archive_file::makeVirtualPath(path, "3.txt"), earlier, payloadSize));
  assert(std::string(earlier.begin(), earlier.end()) == payloadFor(3));
  assert(archive_file::archiveReaderStatsForTesting().libarchiveOpens == failedOpens + 1);
}

void testTarGlobalPaxUsesSequentialReader() {
  TempDirectory temporary;
  const auto path = temporary.path() / "global.tar";
  const auto members = temporary.path() / "members.tar";
  {
    auto writer = makeArchiveWriteHandle();
    assert(archive_write_set_format_ustar(writer.get()) == ARCHIVE_OK);
    assert(archive_write_open_filename(writer.get(), members.string().c_str()) == ARCHIVE_OK);
    for (const auto *name : {"first.bin", "last.bin"}) {
      ArchiveEntryHandle entry(archive_entry_new(), archive_entry_free);
      archive_entry_set_pathname(entry.get(), name);
      archive_entry_set_filetype(entry.get(), AE_IFREG);
      archive_entry_set_size(entry.get(), 4);
      assert(archive_write_header(writer.get(), entry.get()) == ARCHIVE_OK);
      assert(archive_write_data(writer.get(), "data", 4) == 4);
    }
    assert(archive_write_close(writer.get()) == ARCHIVE_OK);
  }
  std::array<char, 512> header{};
  std::memcpy(header.data(), "GlobalPax", 9);
  std::snprintf(header.data() + 100, 8, "%07o", 0644);
  std::snprintf(header.data() + 108, 8, "%07o", 0);
  std::snprintf(header.data() + 116, 8, "%07o", 0);
  // libarchive rejects unsupported global attributes that it would otherwise
  // apply to members. An informational comment still exercises the g header.
  const std::string attributes = "15 comment=123\n";
  std::snprintf(header.data() + 124, 12, "%011llo", static_cast<unsigned long long>(attributes.size()));
  std::snprintf(header.data() + 136, 12, "%011o", 0);
  std::memset(header.data() + 148, ' ', 8);
  header[156] = 'g';
  std::memcpy(header.data() + 257, "ustar", 5);
  std::memcpy(header.data() + 263, "00", 2);
  unsigned checksum = 0;
  for (const unsigned char value : header) checksum += value;
  std::snprintf(header.data() + 148, 7, "%06o", checksum);
  header[155] = ' ';
  {
    std::ofstream output(path, std::ios::binary);
    output.write(header.data(), header.size());
    output.write(attributes.data(), attributes.size());
    const std::string padding(512 - attributes.size(), '\0');
    output.write(padding.data(), padding.size());
    std::ifstream input(members, std::ios::binary);
    output << input.rdbuf();
  }
  std::vector<archive_file::Entry> entries;
  assert(archive_file::listEntries(path, entries) && entries.size() == 2);
  const auto before = archive_file::archiveReaderStatsForTesting().libarchiveHeaders;
  std::vector<unsigned char> bytes;
  assert(archive_file::readFileBounded(archive_file::makeVirtualPath(path, "last.bin"), bytes, 4));
  assert(std::string(bytes.begin(), bytes.end()) == "data");
  assert(archive_file::archiveReaderStatsForTesting().libarchiveHeaders == before + 2);

  const auto unsupported = temporary.path() / "unsupported-global.tar";
  std::filesystem::copy_file(path, unsupported);
  {
    std::fstream output(unsupported, std::ios::binary | std::ios::in | std::ios::out);
    output.seekp(512);
    output.write("15 uid=1234567\n", 15);
  }
  std::string error;
  assert(!archive_file::listEntries(unsupported, entries, &error));
  assert(error.find("Unsupported pax global") != std::string::npos);
}

void testTarSparseAndPersistedOffsetValidation() {
  TempDirectory temporary;
  const auto path = temporary.path() / "sparse.tar";
  const auto cache = temporary.path() / "cache";
  std::string payload(128 * 1024 + 7, '\0');
  payload.replace(0, 4, "head");
  payload.replace(payload.size() - 4, 4, "tail");
  {
    auto writer = makeArchiveWriteHandle();
    assert(archive_write_set_format_pax(writer.get()) == ARCHIVE_OK);
    assert(archive_write_open_filename(writer.get(), path.string().c_str()) == ARCHIVE_OK);
    for (unsigned i = 0; i < 2; ++i) {
      ArchiveEntryHandle entry(archive_entry_new(), archive_entry_free);
      archive_entry_set_pathname(entry.get(), i ? "sparse.wav" : "earlier.txt");
      archive_entry_set_filetype(entry.get(), AE_IFREG);
      archive_entry_set_size(entry.get(), i ? payload.size() : 0);
      if (i) {
        archive_entry_sparse_add_entry(entry.get(), 0, 4);
        archive_entry_sparse_add_entry(entry.get(), payload.size() - 4, 4);
      }
      assert(archive_write_header(writer.get(), entry.get()) == ARCHIVE_OK);
      if (i) assert(archive_write_data(writer.get(), payload.data(), payload.size()) == static_cast<la_ssize_t>(payload.size()));
    }
    assert(archive_write_close(writer.get()) == ARCHIVE_OK);
  }
  archive_file::clearArchiveIndexCacheForTesting();
  archive_file::setArchiveIndexCacheDirectory(cache);
  std::vector<archive_file::Entry> entries;
  assert(archive_file::listEntries(path, entries));
  assert(entries.size() == 2 && entries.back().offset > 0);
  archive_file::clearArchiveIndexCacheForTesting();
  archive_file::setArchiveIndexCacheDirectory(cache);
  std::vector<unsigned char> bytes;
  const auto file = archive_file::makeVirtualPath(path, "sparse.wav");
  assert(archive_file::readFileBounded(file, bytes, payload.size()));
  assert(std::string(bytes.begin(), bytes.end()) == payload);
  assert(!archive_file::readFileBounded(file, bytes, payload.size() - 1) && bytes.empty());
  // A corrupt private cache can point at another valid TAR header. Reparse the
  // selected header rather than trusting cached offsets/names as payload data.
  const auto cachePath = std::filesystem::directory_iterator(cache)->path();
  std::ifstream input(cachePath, std::ios::binary);
  std::string stored((std::istreambuf_iterator<char>(input)), {});
  input.close();
  const auto position = stored.find("sparse.wav");
  assert(position != std::string::npos);
  const std::uint64_t wrongOffset = 0;
  std::memcpy(stored.data() + position + std::strlen("sparse.wav") + 17, &wrongOffset, sizeof(wrongOffset));
  { std::ofstream output(cachePath, std::ios::binary | std::ios::trunc); output.write(stored.data(), stored.size()); }
  archive_file::clearArchiveIndexCacheForTesting();
  archive_file::setArchiveIndexCacheDirectory(cache);
  assert(!archive_file::readFile(file, bytes) && bytes.empty());
  std::size_t callbacks = 0;
  assert(!archive_file::readArchiveEntriesStreaming(path, {"sparse.wav"},
      [&](auto &&) { ++callbacks; return true; }));
  assert(callbacks == 0);
  archive_file::setArchiveIndexCacheDirectory({});
}

void testRar5WorkersReuseExclusiveReaders() {
  TempDirectory temporary;
  const auto path = temporary.path() / "workers.rar";
  {
    std::ofstream output(path, std::ios::binary);
    output.write(reinterpret_cast<const char *>(archive_rar_fixtures::nonSolid),
                 sizeof(archive_rar_fixtures::nonSolid));
  }
  std::vector<archive_file::Entry> entries;
  assert(archive_file::listEntries(path, entries));
  std::vector<std::filesystem::path> paths;
  for (const auto &entry : entries) if (!entry.directory) paths.push_back(entry.path);
  archive_file::forceRar5WorkersForTesting(true);
  const auto opens = archive_file::archiveReaderStatsForTesting().sevenZipOpens;
  for (int round = 0; round < 2; ++round) {
    std::mutex mutex;
    std::condition_variable ready;
    unsigned arrived = 0;
    assert(archive_file::readArchiveEntriesConcurrently(path, paths,
        [&](archive_file::FileData &&file) {
          const auto expected = static_cast<unsigned char>('a' + file.path.string()[4] - '0');
          assert(file.bytes.size() == 1024 * 1024);
          assert(std::all_of(file.bytes.begin(), file.bytes.end(), [&](auto byte) { return byte == expected; }));
          std::unique_lock lock(mutex);
          ++arrived;
          ready.notify_all();
          assert(ready.wait_for(lock, 5s, [&] { return arrived >= 2; }));
          return true;
        }, 2, 2 * 1024 * 1024));
    assert(arrived == paths.size());
    assert(archive_file::archiveReaderStatsForTesting().sevenZipOpens == opens + 1);
  }
  archive_file::forceRar5WorkersForTesting(false);
}

void testTarReadersUseIndexedHeaders(bool gnu = false) {
  // The fixture writer runs before the production reader initializes its UTF-8
  // locale in this focused test. libarchive needs both native and UTF-8 names.
  bool utf8Locale = false;
  for (const char *locale : {"C.UTF-8", "en_US.UTF-8", ".UTF-8"}) {
    if (std::setlocale(LC_CTYPE, locale)) { utf8Locale = true; break; }
  }
  assert(utf8Locale);
  TempDirectory temporary;
  const auto path = temporary.path() / "indexed.tar";
  const std::string name = (gnu ? "long/" : "곡/") + std::string(130, 'x') + ".wav";
  {
    auto writer = makeArchiveWriteHandle();
    assert((gnu ? archive_write_set_format_gnutar(writer.get()) :
        archive_write_set_format_pax_restricted(writer.get())) == ARCHIVE_OK);
    assert(archive_write_open_filename(writer.get(), path.string().c_str()) == ARCHIVE_OK);
    for (unsigned i = 0; i < 65; ++i) {
      ArchiveEntryHandle entry(archive_entry_new(), archive_entry_free);
      const auto entryName = i == 64 ? name : std::to_string(i) + ".txt";
      archive_entry_set_pathname_utf8(entry.get(), entryName.c_str());
      archive_entry_set_filetype(entry.get(), AE_IFREG);
      archive_entry_set_size(entry.get(), i == 64 ? 4 : 0);
      const auto status = archive_write_header(writer.get(), entry.get());
      if (status != ARCHIVE_OK) std::cerr << "TAR fixture header: " << archive_error_string(writer.get()) << '\n';
      assert(status == ARCHIVE_OK);
      if (i == 64) assert(archive_write_data(writer.get(), "last", 4) == 4);
    }
    assert(archive_write_close(writer.get()) == ARCHIVE_OK);
  }
  std::vector<archive_file::Entry> entries;
  assert(archive_file::listEntries(path, entries));
  assert(entries.size() == 65 && entries.back().offset >= 64 * 512);
  const auto before = archive_file::archiveReaderStatsForTesting().libarchiveHeaders;
  // libarchive applies the platform Unicode normalization when listing.
  const auto listedName = entries.back().path;
  const auto file = archive_file::makeVirtualPath(path, listedName);
  std::vector<unsigned char> bytes;
  std::string readError;
  const bool read = archive_file::readFile(file, bytes, &readError);
  if (!read) std::cerr << "TAR indexed " << gnu << " indexed=" << entries.back().path << " requested=" << name << " error=" << readError << '\n';
  assert(read);
  assert(std::string(bytes.begin(), bytes.end()) == "last");
  assert(archive_file::readFileBounded(file, bytes, 4));
  assert(std::string(bytes.begin(), bytes.end()) == "last");
  auto consume = [](archive_file::FileData &&data) {
    assert(std::string(data.bytes.begin(), data.bytes.end()) == "last"); return true;
  };
  std::vector<archive_file::FileData> files;
  assert(archive_file::readArchiveEntries(path, {listedName}, files) && files.size() == 1);
  assert(consume(std::move(files.front())));
  assert(archive_file::readArchiveEntriesStreaming(path, {listedName}, consume));
  assert(archive_file::readArchiveEntriesStreamingBounded(path, {listedName}, consume, 4));
  assert(archive_file::readArchiveEntriesInRange(path, {listedName}, {64, 64}, files) && files.size() == 1);
  assert(consume(std::move(files.front())));
  assert(archive_file::archiveReaderStatsForTesting().libarchiveHeaders - before == 6 &&
         "selected TAR reads must not walk preceding headers");
  assert(!archive_file::readFileBounded(file, bytes, 3) && bytes.empty());
  unsigned callbacks = 0;
  assert(!archive_file::readArchiveEntriesStreaming(path, {listedName},
      [&](auto &&) { ++callbacks; return false; }));
  assert(callbacks == 1);
  std::filesystem::resize_file(path, entries.back().offset + 512);
  assert(!archive_file::readFileBounded(file, bytes, 4));
}

void testSevenZipReadersAreExclusiveAndReusable() {
  TempDirectory temporary;
  const auto path = temporary.path() / "shared.7z";
  writeSevenZip(path, "entry");
  const auto opens = archive_file::archiveReaderStatsForTesting().sevenZipOpens;
  std::vector<archive_file::Entry> entries;
  assert(archive_file::listEntries(path, entries));
  for (int round = 0; round < 2; ++round) {
    assert(archive_file::readArchiveEntriesStreamingBounded(path, {"readme.txt"},
        [&](archive_file::FileData &&data) {
          assert(std::string(data.bytes.begin(), data.bytes.end()) == "entry");
          std::vector<unsigned char> nested;
          unsigned checkpoints = 0;
          // The old shared handle waits on its own callback. Cancel that wait
          // deterministically so the regression fails instead of hanging.
          const bool read = archive_file::readFileBoundedWithCheckpoint(
              archive_file::makeVirtualPath(path, "readme.txt"), nested, 1024,
              nullptr, {}, [&] { return ++checkpoints < 64; });
          assert(read && "nested SDK consumers need independent reader leases");
          assert(std::string(nested.begin(), nested.end()) == "entry");
          return true;
        }, 1024));
  }
  assert(archive_file::archiveReaderStatsForTesting().sevenZipOpens == opens + 2);
}

void testBoundedRarBatchOpensOnce() {
  TempDirectory temporary;
  const auto path = temporary.path() / "batch.rar";
  {
    std::ofstream output(path, std::ios::binary);
    output.write(reinterpret_cast<const char *>(archive_rar_fixtures::rar4),
                 sizeof(archive_rar_fixtures::rar4));
  }
  std::vector<archive_file::Entry> entries;
  assert(archive_file::listEntries(path, entries));
  std::vector<std::filesystem::path> paths;
  for (const auto &entry : entries) if (!entry.directory) paths.push_back(entry.path);
  assert(paths.size() > 1);
  const auto opens = archive_file::archiveReaderStatsForTesting().rarOpens;
  std::size_t emitted = 0;
  assert(archive_file::readArchiveEntriesStreamingBounded(path, paths,
      [&](archive_file::FileData &&file) { assert(!file.bytes.empty()); ++emitted; return true; }, 1024));
  assert(emitted == paths.size());
  assert(archive_file::archiveReaderStatsForTesting().rarOpens == opens + 1 &&
         "one bounded RAR batch must not reopen the archive per member");
}

void testZipMetadataListingKeepsZip64UnicodeAndDirectoryFlags() {
  TempDirectory temporary;
  const auto path = temporary.path() / "metadata.zip";
  {
    std::ofstream output(path, std::ios::binary);
    output.write(reinterpret_cast<const char *>(zip64MetadataFixture), sizeof(zip64MetadataFixture));
  }
  std::vector<archive_file::Entry> entries;
  assert(archive_file::listEntries(path, entries));
  assert(entries.size() == 3);
  assert(entries[0].path == "first.wav" && entries[0].size == 5);
  assert(entries[1].path == std::filesystem::path(u8"곡.wav") && entries[1].size == 6);
  assert(entries[2].path == "folder" && entries[2].directory);
  std::vector<unsigned char> bytes;
  assert(archive_file::readFile(archive_file::makeVirtualPath(path, entries[1].path), bytes));
  assert(std::string(bytes.begin(), bytes.end()) == "second");
}

void testArchiveIndexRetentionKeepsActiveVisitorsValid() {
  TempDirectory temporary;
  archive_file::clearArchiveIndexCacheForTesting();
  archive_file::setArchiveIndexCacheLimitsForTesting(2, 1024 * 1024);
  std::vector<archive_file::Entry> entries;
  const auto first = temporary.path() / "first.zip";
  writeStoredZipContents(first, "sound.wav", "first", true);
  assert(archive_file::listEntries(first, entries));
  assert(archive_file::visitIndexEntries(first, [&](const auto &borrowed) {
    for (int i = 0; i < 4; ++i) {
      const auto path = temporary.path() / (std::to_string(i) + ".zip");
      writeStoredZipContents(path, "other.wav", "other", true);
      assert(archive_file::listEntries(path, entries));
      assert(archive_file::residentArchiveIndexCountForTesting() <= 2);
    }
    assert(borrowed.path == "sound.wav" && borrowed.size == 5);
    return true;
  }));
  // An evicted index remains readable and can be reconstructed on demand.
  std::vector<unsigned char> bytes;
  assert(archive_file::readFile(archive_file::makeVirtualPath(first, "sound.wav"), bytes));
  assert(std::string(bytes.begin(), bytes.end()) == "first");
  archive_file::setArchiveIndexCacheLimitsForTesting(16, 1);
  assert(archive_file::residentArchiveIndexCountForTesting() == 1);
  assert(archive_file::listEntries(first, entries));
  assert(entries.size() == 1 && archive_file::residentArchiveIndexCountForTesting() == 1);
  archive_file::setArchiveIndexCacheLimitsForTesting(16, 64U * 1024U * 1024U);
  archive_file::clearArchiveIndexCacheForTesting();
}

void testMetadataVisitorsDoNotBuildFilenameTables() {
  TempDirectory temporary;
  const auto path = temporary.path() / "metadata.zip";
  writeStoredZipContents(path, "sound.wav", "first", true);
  const auto builds = archive_file::indexLookupBuildCountForTesting();
  std::size_t visits = 0;
  assert(archive_file::visitIndexEntries(path, [&](const auto &) { ++visits; return true; }));
  assert(visits == 1);
  const auto entries = archive_file::indexedEntries(path);
  assert(entries && entries->size() == 1);
  assert(archive_file::indexLookupBuildCountForTesting() == builds &&
         "storage visits and browsing lists must not allocate filename lookup tables");
  std::vector<unsigned char> bytes;
  assert(archive_file::readFile(archive_file::makeVirtualPath(path, "sound.wav"), bytes));
  assert(archive_file::indexLookupBuildCountForTesting() == builds + 1);
  assert(archive_file::indexedEntries(path) == entries);
  assert(archive_file::readFile(archive_file::makeVirtualPath(path, "SOUND.WAV"), bytes));
  assert(archive_file::indexLookupBuildCountForTesting() == builds + 1);
}

void testSharedZipReadersReuseDirectory() {
  TempDirectory temporary;
  const auto path = temporary.path() / "shared.zip";
  writeStoredZipContents(path, "sound.wav", "first", true);
  const auto opens = archive_file::zipDirectoryOpenCountForTesting();
  std::vector<archive_file::Entry> entries;
  assert(archive_file::listEntries(path, entries));
  const auto file = archive_file::makeVirtualPath(path, "sound.wav");
  auto consume = [](archive_file::FileData &&data) {
    assert(std::string(data.bytes.begin(), data.bytes.end()) == "first");
    return true;
  };
  for (int batch = 0; batch < 3; ++batch) {
    std::vector<unsigned char> bytes;
    assert(archive_file::readFile(file, bytes));
    assert(std::string(bytes.begin(), bytes.end()) == "first");
    assert(archive_file::readFileBounded(file, bytes, 1024));
    std::vector<archive_file::FileData> files;
    assert(archive_file::readArchiveEntries(path, {"sound.wav"}, files));
    assert(files.size() == 1);
    assert(archive_file::readArchiveEntriesStreaming(path, {"sound.wav"}, consume));
    assert(archive_file::readArchiveEntriesStreamingBounded(path, {"sound.wav"}, consume, 1024));
    assert(archive_file::readArchiveEntriesConcurrently(path, {"sound.wav"}, consume, 2, 1024));
    assert(archive_file::readArchiveEntriesInRange(path, {"sound.wav"}, {0, 10}, files));
  }
  assert(archive_file::zipDirectoryOpenCountForTesting() - opens == 1 &&
         "all shared ZIP paths must reuse validated central directory state");
  const auto mtime = std::filesystem::last_write_time(path);
  const auto replacement = temporary.path() / "replacement.zip";
  writeStoredZipContents(replacement, "sound.wav", "other", true);
  std::filesystem::last_write_time(replacement, mtime);
  std::filesystem::rename(replacement, path);
  std::vector<unsigned char> bytes;
  assert(archive_file::readFile(file, bytes));
  assert(std::string(bytes.begin(), bytes.end()) == "other");
  assert(archive_file::zipDirectoryOpenCountForTesting() - opens == 2);
  // A consumer may read another entry while other readers of this archive are
  // active. Each cursor must remain exclusive; no cache lock spans callbacks.
  std::mutex mutex;
  std::condition_variable ready;
  unsigned arrived = 0;
  std::vector<std::future<bool>> tasks;
  for (int i = 0; i < 3; ++i) tasks.push_back(std::async(std::launch::async, [&] {
    return archive_file::readArchiveEntriesStreamingBounded(path, {"sound.wav"},
        [&](archive_file::FileData &&data) {
          assert(std::string(data.bytes.begin(), data.bytes.end()) == "other");
          {
            std::unique_lock lock(mutex);
            ++arrived;
            ready.notify_all();
            ready.wait(lock, [&] { return arrived == 3; });
          }
          std::vector<unsigned char> nested;
          assert(archive_file::readFileBounded(file, nested, 1024));
          assert(std::string(nested.begin(), nested.end()) == "other");
          return true;
        }, 1024);
  }));
  for (auto &task : tasks) assert(task.get());
}

void testBoundedZipReaderReusesDirectory() {
  TempDirectory temporary;
  const auto path = temporary.path() / "preview.zip";
  writeStoredZipContents(path, "sound.wav", "first", true);
  archive_file::BoundedArchiveReader reader(path);
  auto read = [&](const std::string &expected) {
    std::string result;
    assert(reader.read({"sound.wav"}, [&](archive_file::FileData &&file) {
      result.assign(file.bytes.begin(), file.bytes.end());
      return true;
    }, 1024));
    assert(result == expected);
  };
  const auto opens = archive_file::zipStreamingOpenCountForTesting();
  for (int batch = 0; batch < 20; ++batch) read("first");
  assert(archive_file::zipStreamingOpenCountForTesting() - opens == 1 &&
         "progressive batches must not reopen the ZIP directory");
  // A replaced source must never read bytes using the retained old directory.
  writeStoredZipContents(path, "sound.wav", "replacement-longer", true);
  read("replacement-longer");
  assert(archive_file::zipStreamingOpenCountForTesting() - opens == 2);
  bool emitted = false;
  auto consume = [&](archive_file::FileData &&) { emitted = true; return true; };
  assert(!reader.read({"sound.wav"}, consume, 2));
  assert(!emitted);
  assert(!reader.read({"sound.wav"}, consume, 1024, nullptr, [] { return false; }));
  assert(!emitted);
  read("replacement-longer");
  assert(!reader.read({"sound.wav"}, [](archive_file::FileData &&) { return false; }, 1024));
  read("replacement-longer");
  bool threw = false;
  try {
    reader.read({"sound.wav"}, [](archive_file::FileData &&) -> bool {
      throw std::runtime_error("consumer failed");
    }, 1024);
  } catch (const std::runtime_error &) { threw = true; }
  assert(threw);
  read("replacement-longer");
  // Simultaneous callers share directory state but never its seek cursor.
  auto first = std::async(std::launch::async, [&] { read("replacement-longer"); });
  auto second = std::async(std::launch::async, [&] { read("replacement-longer"); });
  first.get();
  second.get();
}

void testConcurrentZipMappingFallback() {
  archive_file::setZipMappingEnabledForTesting(false);
  testConcurrentDeflatedZipBoundedScratch();
  testZipChunkedReadBoundaryIntegrity(true);
  testLargeZipCancellation(true, true, false);
  testLargeZipCancellation(true, true, true);
  for (bool prefix : {false, true}) {
    testZipCancellationDuringEmptyDeflateBlocks(prefix, 0);
  }
  archive_file::setZipMappingEnabledForTesting(true);
}

} // namespace

int RunStorageMeasurementTests();
int RunStorageInventoryTaskTests();
int RunChartReadmeTests();
int main(int argc, char **argv) {
  if (argc == 2 && std::string(argv[1]) == "--chart-readme") return RunChartReadmeTests();
  if (argc == 2 && std::string(argv[1]) == "--zip-name-fallback") {
    testBzipZipFallbackUsesNamesAfterFilteredMetadata();
    return 0;
  }
  if (argc == 2 && std::string(argv[1]) == "--storage-inventory-task") return RunStorageInventoryTaskTests();
  if (argc == 2 && std::string(argv[1]) == "--storage-measurement") return RunStorageMeasurementTests();
  if (argc == 2 && std::string(argv[1]) == "--sdk-reader-reuse") {
    testSevenZipReadersAreExclusiveAndReusable();
    testRar5WorkersReuseExclusiveReaders();
    return 0;
  }
  if (argc == 2 && std::string(argv[1]) == "--sequential-reuse") {
    for (const auto *extension : {".tar.gz", ".tar.bz2", ".tar.xz", ".tar.zst"})
      testCompressedTarForwardCursorReuse(extension);
    return 0;
  }
  if (argc == 2 && std::string(argv[1]) == "--tar-indexed") {
    testTarReadersUseIndexedHeaders();
    testTarReadersUseIndexedHeaders(true);
    testTarSparseAndPersistedOffsetValidation();
    testTarGlobalPaxUsesSequentialReader();
    return 0;
  }
  if (argc == 2 && std::string(argv[1]) == "--rar-batch-reuse") {
    testBoundedRarBatchOpensOnce();
    return 0;
  }
  if (argc == 2 && std::string(argv[1]) == "--index-visitor") {
    testZipMetadataListingKeepsZip64UnicodeAndDirectoryFlags();
    testArchiveIndexRetentionKeepsActiveVisitorsValid();
    testMetadataVisitorsDoNotBuildFilenameTables();
    testIndexVisitorStreamsAndReleasesStorageOnlyIndexes();
    return 0;
  }
  if (argc == 2 && std::string(argv[1]) == "--resource-paths") {
    testLooseResourceCaseFallback();
    testFileExtensionResolutionSharesPriorityAcrossStorage(false);
    testFileExtensionResolutionSharesPriorityAcrossStorage(true);
    return 0;
  }
  if (argc == 2 && std::string(argv[1]) == "--bounded-reader") {
    testZipForgedSizeDoesNotAllocateDeclaredPayload(false);
    testZipForgedSizeDoesNotAllocateDeclaredPayload(true);
    testSharedZipReadersReuseDirectory();
    testBoundedZipReaderReusesDirectory();
    testZipProbeInputBudget();
    return 0;
  }
  if (argc == 2 && std::string(argv[1]) == "--mapped-zip") {
    testConcurrentDeflatedZipAccountsForOutputGrowth();
    testConcurrentMappedZipNeedsNoCompressedAllocation();
    testConcurrentZipMappingFallback();
    return 0;
  }
  if (argc == 2 && std::string(argv[1]) == "--bounded-zip-scratch") {
    testConcurrentDeflatedZipBoundedScratch();
    testConcurrentZipFallbackTruncatedDuringRead();
    return 0;
  }
  if (argc == 3 && std::string(argv[1]) == "--unicode-entry") {
    try {
      testUnicodeZipArtworkPaths(argv[2]);
    } catch (const std::exception &error) {
      std::cerr << "Unicode archive regression: " << error.what() << '\n';
      return 1;
    }
    return 0;
  }
  if (argc == 2 && std::string(argv[1]) == "--source-reference") {
    testReferencedArchivesUseOriginalSource();
    return 0;
  }
  if (argc == 4 && std::string(argv[1]) == "--allocation-failure") {
    testConcurrentOversizedEntries(argv[2], std::stoi(argv[3]));
    return 0;
  }
  if (argc == 3 && std::string(argv[1]) == "--oversized-entry") {
    testConcurrentOversizedEntries(argv[2]);
    return 0;
  }
  if (argc == 2 && std::string(argv[1]) == "--temporary-cache") {
    testTemporaryCacheFacadeUsesPrivateRootAndLiveProtectionIdentity();
    return 0;
  }
  if (argc == 2 && std::string(argv[1]) == "--output-reservations") {
    testFullUnzipKeepsReservedOutputIdentities(".zip", 4);
    return 0;
  }
  if (argc == 5 && std::string(argv[1]) == "--output-collision") {
    testFullUnzipOutputCollisions(argv[2], std::stoul(argv[4]), argv[3]);
    return 0;
  }
  if (argc == 2 && std::string(argv[1]) == "--live-manifest-promotion") {
    testLiveManifestPromotionCoalescesAndCancelsWaiters();
    return 0;
  }
  if (argc == 3 && std::string(argv[1]) == "--forged-encryption") {
    testForgedEncryptionFlagCannotCertifyFullUnzip(argv[2]);
    return 0;
  }
  if (argc == 3 && std::string(argv[1]) == "--forged-manifest") {
    testForgedManifestCannotCertifyFullUnzip(argv[2]);
    return 0;
  }
  if (argc == 3 && std::string(argv[1]) == "--corrupt-index-path") {
    testCorruptIndexPathIsRebuilt(argv[2]);
    return 0;
  }
  if (argc == 2 && std::string(argv[1]) == "--valid-index-paths") {
    testCanonicalDiskCachePreservesSupportedNames();
    return 0;
  }
  if (argc == 3 && std::string(argv[1]) == "--mixed-encryption") {
    testMixedEncryptionSevenZipRejectsFullUnzip(argv[2]);
    return 0;
  }
  testTemporaryCacheFacadeUsesPrivateRootAndLiveProtectionIdentity();
  testZipIndexAmortizesPausePolling();
  testZipIndexPreservesFilenameBeyondEmbeddedStatBuffer();
  testGameplayBmsResourceAvailabilityPublishesLoaderResult();
  testGameplayBmsResourceAvailabilityResolvesVirtualChartNeighbors();
  testZipIndexRejectsEmbeddedNulInShortFilename();
  testZipIndexPausePollingStillCancelsDuringLargeDirectory();
  testZipIndexUsesCommonSystemEntryFilter();
  testBoundedReadRejectsOversizedIndexedEntryBeforeExtraction();
  testBoundedReadStreamsOrdinaryPlatformPathExactlyOnce();
  testIndependentSevenZipCacheMissesOpenConcurrently();
  testSevenZipArchiveLevelSolidDetection();
  testLegacySolidIndexIsRebuilt();
  // Deliberately registered after the 7-Zip index-count assertion above:
  // these bounded-read tests index real archives, which would otherwise pollute
  // that assertion's retained debug-log window.
  testZipBoundedReadStreamsFullInBoundsEntry();
  for (const auto *operation : {"read", "missing", "extract"}) {
    testUnicodeZipArtworkPaths(operation);
  }
  testZipBoundedReadAcceptsEmptyStoredEntry();
  testZipBoundedReadRejectsCorruptStoredPayloadWithUnchangedCrc();
  testChartImageBatch();
  testSharedVisualLookup();
  testBoundedReadFallsBackToAlternativeAudioExtension();
  testLooseResourceCaseFallback();
  testFileExtensionResolutionSharesPriorityAcrossStorage(false);
  testFileExtensionResolutionSharesPriorityAcrossStorage(true);
  testZipBoundedReadRejectsCentralDirectoryUnderstatedSize();
  testBoundedReadRejectsOversizedSevenZipEntry();
  testBzipZipFallbackUsesNamesAfterFilteredMetadata();
  testBzipZipFallbackStopsBeforeOversizedAllocation();
  testSevenZipReadUsesCurrentOperationPauseCallback();
  testEncodedHeaderSevenZipUsesSdk();
  testDeltaFilteredSevenZipUsesSdk();
  for (const auto *cacheState : {"cold", "memory", "disk", "legacy"}) {
    testMixedEncryptionSevenZipRejectsFullUnzip(cacheState);
  }
  testFullUnzipHonorsPauseDuringExtraction();
  testParallelZipPreservesUnsupportedCompressionFallback();
  testSingleEntryZipPreservesIndexedFilename();
  testFullRarUsesIndependentEntryWorkers(false, false, 1);
  testFullSevenZipKeepsCompressionBlocksTogether(archive_sevenzip_fixtures::solidLzma2,
      sizeof(archive_sevenzip_fixtures::solidLzma2), 4, 1);
  testFullSevenZipKeepsCompressionBlocksTogether(archive_sevenzip_fixtures::filteredBlocks,
      sizeof(archive_sevenzip_fixtures::filteredBlocks), 4, 1);
  testFullSevenZipKeepsCompressionBlocksTogether(archive_sevenzip_fixtures::blocksLzma,
      sizeof(archive_sevenzip_fixtures::blocksLzma), 1, 1);
  testFullSevenZipKeepsCompressionBlocksTogether(archive_sevenzip_fixtures::blocksLzma,
      sizeof(archive_sevenzip_fixtures::blocksLzma), 4, 3);
  testFullSevenZipKeepsCompressionBlocksTogether(archive_sevenzip_fixtures::blocksLzma2,
      sizeof(archive_sevenzip_fixtures::blocksLzma2), 4, 3);
  testFullSevenZipKeepsCompressionBlocksTogether(archive_sevenzip_fixtures::blocksLzma2,
      sizeof(archive_sevenzip_fixtures::blocksLzma2), 4, 1, 128ull * 1024 * 1024);
  testFullSevenZipKeepsCompressionBlocksTogether(archive_sevenzip_fixtures::blocksLzma2,
      sizeof(archive_sevenzip_fixtures::blocksLzma2), 8, 2, 192ull * 1024 * 1024);
  testFullSevenZipDictionaryAdmission(19, 3);
  testFullSevenZipDictionaryAdmission(28, 1);
  testFullSevenZipKeepsCompressionBlocksTogether(archive_sevenzip_fixtures::compressedHeader,
      sizeof(archive_sevenzip_fixtures::compressedHeader), 4, 3, 256ull * 1024 * 1024, true);
  for (int failureKind = 0; failureKind < 5; ++failureKind) {
    testParallelSdkFailurePreservesOriginal(failureKind, true);
  }
  testFullRarUsesIndependentEntryWorkers(false, true, 4);
  testFullRarUsesIndependentEntryWorkers(false, false, 4);
  testFullRarUsesIndependentEntryWorkers(true, false, 4);
  testFullRarUsesIndependentEntryWorkers(true, false, 4, 1024ull * 1024 * 1024);
  testFullRarUsesIndependentEntryWorkers(true, false, 4, 1024ull * 1024 * 1024, true);
  testFullRarRebuildsMismatchedCachedPath();
  testFullRarSerializesLargeDictionaries();
  for (int failureKind = 0; failureKind < 4; ++failureKind) testParallelSdkFailurePreservesOriginal(failureKind);
  for (const auto *extension : {".zip", ".7z", ".tar", ".rar"}) {
    for (std::size_t workers : {1, 4}) {
      testFullUnzipOutputCollisions(extension, workers);
      testFullUnzipKeepsReservedOutputIdentities(extension, workers);
    }
  }
  testPipelinedUnzipCancellationDrainsWithoutCompleting(".7z");
  testPipelinedUnzipCancellationDrainsWithoutCompleting(".tar");
  testSingleArchiveOverlapsDecodingAndWriting(".7z");
  testSingleArchiveOverlapsDecodingAndWriting(".tar");
  testFullUnzipRejectsBudgetBeforePreparingOutput();
  testFullUnzipPreservesUnownedHashedFallback();
  testFullUnzipRejectsReservedRootNames();
  testFullUnzipIncompleteMarkerRecordsOwnership();
  for (const auto *mode : {"disk", "memory", "reuse"}) testForgedEncryptionFlagCannotCertifyFullUnzip(mode);
  for (const auto *mode : {"omission", "rename", "limit"}) testForgedManifestCannotCertifyFullUnzip(mode);
  testSharedIndexRestoreAndBuilderCancellation();
  testLiveManifestPromotionCoalescesAndCancelsWaiters();
  testBoundedZipReaderReusesDirectory();
  testZipProbeInputBudget();
  testBoundedStreamingRejectsOversizedPayload();
  testZipForgedSizeDoesNotAllocateDeclaredPayload(false);
  testZipForgedSizeDoesNotAllocateDeclaredPayload(true);
  testConcurrentReaderRejectsOversizedPayload();
  testConcurrentStoredZipFitsExactBudget();
  testConcurrentDeflatedZipAccountsForOutputGrowth();
  testConcurrentZipMappingFallback();
  testConcurrentMappedZipNeedsNoCompressedAllocation();
  testConcurrentDeflatedZipBoundedScratch();
  testConcurrentZipFallbackTruncatedDuringRead();
  for (const auto *format : {"stored", "deflated", "rar4", "rar5",
                             "rar5-solid", "rar5-parallel"}) {
    testConcurrentOversizedEntries(format);
    testConcurrentOversizedEntries(format, 1);
    testConcurrentOversizedEntries(format, 2);
  }
  for (const auto *extension : {".7z", ".cb7", ".tar", ".tar.gz",
                                ".tar.bz2", ".tar.xz", ".tar.zst"}) {
    testLargeEntriesUseSerialFallback(extension);
  }
  testSerialZipUnzipDoesNotMaterializeLargeMembers();
  testFullUnzipCountsEntriesAndImplicitDirectories();
  for (const auto *extension : {".zip", ".7z", ".tar"}) testFullUnzipCountsExplicitDirectoriesAndEmptyFiles(extension);
  testUnzipMarkerMatchesRelocatedContainer();
  testFullUnzipUnderstatedSizeCannotExceedRuntimeBudget();
  for (const auto *extension : {".zip", ".7z", ".tar"}) {
    testFullUnzipRuntimeSpaceCheckPreservesIncompleteOutput(extension);
    testFullUnzipRuntimeByteLimitCannotRestartFallback(extension);
    testFullUnzipExactBudgetAndReuseDoNotChargeEstimatedBytes(extension);
  }
  testSevenZipReadersAreExclusiveAndReusable();
  testRar5WorkersReuseExclusiveReaders();
  testTarReadersUseIndexedHeaders();
  testTarReadersUseIndexedHeaders(true);
  testTarSparseAndPersistedOffsetValidation();
  testTarGlobalPaxUsesSequentialReader();
  for (const auto *extension : {".tar.gz", ".tar.bz2", ".tar.xz", ".tar.zst"})
    testCompressedTarForwardCursorReuse(extension);
  testBoundedRarBatchOpensOnce();
  testZipMetadataListingKeepsZip64UnicodeAndDirectoryFlags();
  testArchiveIndexRetentionKeepsActiveVisitorsValid();
  testMetadataVisitorsDoNotBuildFilenameTables();
  testIndexVisitorStreamsAndReleasesStorageOnlyIndexes();
  testArchiveIndexPersistsAcrossColdCacheRestart();
  for (const bool coldCache : {true, false}) {
    for (const bool replaceFile : {false, true}) {
      testArchiveIndexRejectsPreservedMetadataReplacement(coldCache, replaceFile);
    }
  }
  testArchiveIndexPrunesOrphanedCacheFiles();
  testArchiveIndexPrunesOrphanedTmpCacheFiles();
  testArchiveIndexPruningPreservesUnrelatedFiles();
  for (const auto *kind : {"root", "traversal", "dot", "normalized-traversal", "separators", "backslash", "nul"}) {
    testCorruptIndexPathIsRebuilt(kind);
  }
  testCanonicalDiskCachePreservesSupportedNames();
  testCorruptIndexEntryCountIsRejected();
  testSingleFlightWaiterCancellation(false);
  testSingleFlightWaiterCancellation(true);
  testSingleFlightWaitersDoNotEachReindexAfterFailedBuild();
  for (bool deflated : {false, true}) {
    testZipChunkedReadBoundaryIntegrity(deflated);
    testLargeZipCancellation(deflated, true, false);
    testLargeZipCancellation(deflated, true, true);
    testLargeZipCancellation(deflated, false, false);
  }
  for (bool emptyPrefix : {false, true}) {
    for (int operation = 0; operation < 4; ++operation) {
      testZipCancellationDuringEmptyDeflateBlocks(emptyPrefix, operation);
    }
  }
  testZipInputCallbackRestoresAcrossEntries();
  for (bool sevenZip : {false, true}) {
    for (bool ranged : {false, true}) {
      testBatchCancellationDoesNotRestartFallback(sevenZip, ranged);
    }
  }
  for (int operation = 0; operation < 6; ++operation) {
    testIndependentSevenZipHandleConsumers(operation);
  }
  testDebugLogRetainsNewestThousandLines();
  return 0;
}
