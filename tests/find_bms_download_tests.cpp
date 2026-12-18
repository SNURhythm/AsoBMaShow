#include "bms_search/ArchiveDecision.h"
#include "bms_search/DownloadedArchiveWorkflow.h"
#include "bms_search/DownloadStaging.h"
#include "bms_search/DownloadStorageIdentity.h"
#include "bms_search/Internal.h"
#include "../yoga/lib/nlohmann/json.hpp"
#include "bms_search/DownloadStorageOptimization.h"
#include "bms_search/PackageDownloadCandidate.h"
#include "scene/FindBmsDialogPolicy.h"
#include "scene/FindBmsProgressPresentation.h"
#include "i18n/Localization.h"

#include <cassert>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>
#include <cstdlib>
#include <new>
#include <iostream>
#if defined(__APPLE__)
#include <malloc/malloc.h>
#elif defined(__linux__)
#include <malloc.h>
#endif

namespace verification_allocation_guard {
thread_local bool enabled = false;
thread_local std::size_t rejected = 0;
thread_local std::int64_t liveBytes = 0, baselineBytes = 0;
thread_local bool boundLiveBytes = false;
std::size_t allocationSize(void *memory) {
#if defined(__APPLE__)
  return memory ? malloc_size(memory) : 0;
#elif defined(__linux__)
  return memory ? malloc_usable_size(memory) : 0;
#else
  return 0;
#endif
}
}

void *operator new(std::size_t size) {
  if (verification_allocation_guard::enabled && size > 1024 * 1024) {
    verification_allocation_guard::rejected = size;
    throw std::bad_alloc();
  }
  if (void *memory = std::malloc(size ? size : 1)) {
    using namespace verification_allocation_guard;
    const auto allocated = static_cast<std::int64_t>(allocationSize(memory));
    if (boundLiveBytes && liveBytes + allocated > baselineBytes + 64 * 1024) {
      std::free(memory); throw std::bad_alloc();
    }
    liveBytes += allocated;
    return memory;
  }
  throw std::bad_alloc();
}

void *operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void *memory) noexcept {
  verification_allocation_guard::liveBytes -= verification_allocation_guard::allocationSize(memory);
  std::free(memory);
}
void operator delete[](void *memory) noexcept { ::operator delete(memory); }
void operator delete(void *memory, std::size_t) noexcept { ::operator delete(memory); }
void operator delete[](void *memory, std::size_t) noexcept { ::operator delete(memory); }

namespace {

using asobmshow::bms_search::FindBmsDownloadAttempt;

asobmshow::bms_search::ArchiveReaderDependencies fakeArchiveReader(
    std::vector<archive_file::Entry> entries,
    std::vector<archive_file::FileData> files, bool listSucceeds = true,
    bool readSucceeds = true) {
  return {
      .listEntries =
          [entries = std::move(entries), listSucceeds](
              const std::filesystem::path &,
              std::vector<archive_file::Entry> &output, std::uint64_t, std::string *,
              archive_file::PauseCallback) {
            output = entries;
            return listSucceeds;
          },
      .readMember =
          [files = std::move(files), readSucceeds](
              const std::filesystem::path &,
              const std::filesystem::path &innerPath, std::size_t,
              std::vector<unsigned char> &output, std::string *,
              archive_file::PauseCallback) {
            for (const auto &file : files) {
              if (readSucceeds && file.path == innerPath) {
                output = file.bytes;
                return asobmshow::bms_search::ArchiveMemberReadResult::Read;
              }
            }
            return asobmshow::bms_search::ArchiveMemberReadResult::Unavailable;
          }};
}

class CleanupPaths {
public:
  ~CleanupPaths() {
    for (auto iterator = paths_.rbegin(); iterator != paths_.rend();
         ++iterator) {
      std::error_code ignored;
      std::filesystem::remove_all(*iterator, ignored);
    }
  }

  void add(std::filesystem::path path) { paths_.push_back(std::move(path)); }

private:
  std::vector<std::filesystem::path> paths_;
};

void writeText(const std::filesystem::path &path, const std::string &text) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  assert(output);
  output << text;
  assert(output.good());
}

std::string readText(const std::filesystem::path &path) {
  std::ifstream input(path, std::ios::binary);
  assert(input);
  return {std::istreambuf_iterator<char>(input),
          std::istreambuf_iterator<char>()};
}

std::filesystem::path
testDownloadRoot(const FindBmsDownloadAttempt &attempt) {
  return std::filesystem::temp_directory_path() /
         ("AsoBMaShowFindBmsTestLibrary-" +
          attempt.root.filename().string()) /
         "BMSSEARCH";
}

void testStorageNamesDistinguishSameNamedPackages() {
  const auto first = asobmshow::bms_search::findBmsStorageNames(
      "song.zip", ".zip", "provider:file-a");
  const auto second = asobmshow::bms_search::findBmsStorageNames(
      "song.zip", ".zip", "provider:file-b");
  const auto repeated = asobmshow::bms_search::findBmsStorageNames(
      "song.zip", ".zip", "provider:file-a");
  assert(first.storageKey != second.storageKey);
  assert(first.archiveName != second.archiveName);
  assert(first.storageKey == repeated.storageKey);
  assert(first.archiveName == repeated.archiveName);
  assert(first.archiveName == first.storageKey + ".zip");
  const auto delimiter = first.storageKey.rfind("--");
  assert(delimiter != std::string::npos);
  assert(first.storageKey.size() - delimiter - 2 == 16);

  const auto unsafe = asobmshow::bms_search::findBmsStorageNames(
      "../song.zip", ".zip", "provider:file-c");
  assert(unsafe.storageKey.find('/') == std::string::npos);
  assert(unsafe.storageKey != ".");
  assert(unsafe.storageKey != "..");
}

void testStorageNamesPreserveLongAndCompoundExtensions() {
  const auto zip = asobmshow::bms_search::findBmsStorageNames(
      std::string(180, 'a'), ".zip", "zip-id");
  assert(zip.archiveName.ends_with(".zip"));
  assert(zip.archiveName.size() <= 128);
  const auto tar = asobmshow::bms_search::findBmsStorageNames(
      std::string(180, 'b') + ".tar.gz", ".zip", "tar-id");
  assert(tar.archiveName.ends_with(".tar.gz"));
  assert(tar.archiveName.size() <= 128);
  for (const std::string character : {"é", "あ", "😀"}) {
    for (const auto &extension : {".zip", ".tar.gz"}) {
      std::string basename;
      for (int i = 0; i < 70; ++i) basename += character;
      const auto names = asobmshow::bms_search::findBmsStorageNames(
          basename + extension, extension, "unicode-package");
      const auto delimiter = names.storageKey.rfind("--");
      assert(delimiter % character.size() == 0);
      assert(names.storageKey.substr(0, delimiter) == basename.substr(0, delimiter));
      assert(names.archiveName.size() <= 128);
      assert(names.archiveName.ends_with(extension));
      // Publication journals serialize these paths with strict UTF-8 JSON.
      assert(!nlohmann::json(names.archiveName).dump().empty());
      assert(!nlohmann::json(asobmshow::bms_search::safeStorageKey(basename)).dump().empty());
      const auto preferred = asobmshow::bms_search::preferredArchiveName(
          basename + extension, "", "", "", extension);
      assert(preferred.size() <= 128 && preferred.ends_with(extension));
      assert(!nlohmann::json(preferred).dump().empty());
    }
  }
  for (const std::string extension : {".zip", ".tar.gz"}) {
    const auto preferred = asobmshow::bms_search::preferredArchiveName(
        std::string(130, 'a') + extension, "", "", "", extension);
    assert(preferred.size() <= 128 && preferred.ends_with(extension));
  }
}

bool rejectPackageArchiveExtension(const std::string &) { return false; }

bool acceptPackageArchiveExtension(const std::string &) { return true; }

void testPackageCandidateRespectsBuildArchiveSupport() {
  asobmshow::bms_search::DownloadCandidate classified;
  classified.downloadUrl = "https://packages.example/download/123";
  classified.reason = "This link is not a direct archive.";

  const auto unsupported =
      asobmshow::bms_search::configurePackageDownloadCandidate(
          classified, classified.downloadUrl, "package.7z", "abc123",
          rejectPackageArchiveExtension);
  assert(!unsupported.supported);
  assert(unsupported.knownUnsupportedArchive);
  assert(!unsupported.reason.empty());
  assert(unsupported.archiveName == "package.7z");

  const auto supported =
      asobmshow::bms_search::configurePackageDownloadCandidate(
          classified, classified.downloadUrl, "package.zip", "abc123",
          acceptPackageArchiveExtension);
  assert(supported.supported);
  assert(!supported.knownUnsupportedArchive);
  assert(supported.reason.empty());
  assert(supported.archiveName == "package.zip");
}

void testPackageUrlResolution() {
  using namespace asobmshow::bms_search;
  assert(resolveUrl("https://example.test", "package.zip") ==
         "https://example.test/package.zip");
  const std::string base = "https://example.test:8443?next=/other/path#link/1";
  assert(resolveUrl(base, "/package.zip") == "https://example.test:8443/package.zip");
  assert(resolveUrl(base, "//files.test/a.zip") == "https://files.test/a.zip");
  assert(resolveUrl(base, "#new") == "https://example.test:8443?next=/other/path#new");
  assert(resolveUrl("https://example.test/dir/file?old", "?next=/a/../b") ==
         "https://example.test/dir/file?next=/a/../b");
  assert(resolveUrl("https://example.test/a/b/", "../../.././files/a.zip?sig=//x#y/../z") ==
         "https://example.test/files/a.zip?sig=//x#y/../z");
  for (const std::string link : {"file:///tmp/a.zip", "http://example.test/a.zip"}) {
    const auto resolved = resolveUrl(base, link);
    assert(resolved == link);
    assert(!configurePackageDownloadCandidate({}, resolved, "a.zip", "abc123",
                                              acceptPackageArchiveExtension).supported);
  }
}

void testPixelDrainPackageUsesDownloadApi() {
  using namespace asobmshow::bms_search;
  struct Link {
    const char *url;
    const char *downloadUrl;
  };
  for (const auto &link : {
           Link{"https://pixeldrain.net/u/aB12Cd34",
                "https://pixeldrain.net/api/file/aB12Cd34?download"},
           Link{"https://pixeldrain.com/u/aB12Cd34?download#preview",
                "https://pixeldrain.com/api/file/aB12Cd34?download"},
           Link{"https://pixeldra.in/u/aB12Cd34",
                "https://pixeldra.in/api/file/aB12Cd34?download"},
           Link{"https://pixeldra.in/d/aB12Cd34/folder/song%23name.zip?download#preview",
                "https://pixeldra.in/api/filesystem/aB12Cd34/folder/song%23name.zip?attach"},
           Link{"https://PIXELDRAIN.NET/u/aB12Cd34/",
                "https://pixeldrain.net/api/file/aB12Cd34?download"},
           Link{"https://pixeldrain.net/d/h76bfTjz/-Never%20ending%20journey-.7z",
                "https://pixeldrain.net/api/filesystem/h76bfTjz/-Never%20ending%20journey-.7z?attach"},
           Link{"https://pixeldrain.com/d/aB12Cd34/folder/song%23name.zip?download#preview",
                "https://pixeldrain.com/api/filesystem/aB12Cd34/folder/song%23name.zip?attach"}}) {
    DownloadCandidate classified;
    classified.downloadUrl = link.url;
    classified.reason = "This link is not a direct archive.";
    const auto candidate = configurePackageDownloadCandidate(
        classified, link.url, "song.zip", "abc123",
        acceptPackageArchiveExtension);
    assert(candidate.downloadUrl == link.downloadUrl);
    assert(candidate.originalUrl == link.url);
    assert(candidate.archiveName == "song.zip");
    assert(candidate.supported);
    assert(candidate.reason.empty());

    const auto fallback = configurePackageDownloadCandidate(
        classified, link.url, "", "abc123", acceptPackageArchiveExtension);
    assert(fallback.downloadUrl == link.downloadUrl);
    assert(fallback.archiveName == (archiveNameFromUrl(link.url).empty()
        ? "abc123.7z" : archiveNameFromUrl(link.url)));
    const auto unsupported = configurePackageDownloadCandidate(
        classified, link.url, "song.7z", "abc123",
        rejectPackageArchiveExtension);
    assert(!unsupported.supported);
    assert(unsupported.knownUnsupportedArchive);
  }
}

void testPixelDrainPackageLeavesOtherUrlsUnchanged() {
  using namespace asobmshow::bms_search;
  for (const std::string url : {
           "https://pixeldrain.net/api/file/aB12Cd34?download&token=abc",
           "https://pixeldrain.net/api/filesystem/h76bfTjz/song.7z?download",
           "https://pixeldrain.net/d/",
           "https://pixeldrain.net/d/h76bfTjz",
           "https://pixeldrain.net/d/h76bfTjz/",
           "https://pixeldrain.net.example/d/h76bfTjz/song.7z",
           "https://pixeldrain.net/l/aB12Cd34",
           "https://pixeldrain.net/u/",
           "https://pixeldrain.net/u/aB12Cd34/extra",
           "https://pixeldrain.net/u/..",
           "https://pixeldrain.net/u/a%2Fb",
           "https://pixeldrain.net.example/u/aB12Cd34",
           "https://notpixeldrain.net/u/aB12Cd34",
           "https://pixeldra.in.example/u/aB12Cd34",
           "https://notpixeldra.in/d/aB12Cd34/song.zip",
           "https://example.com/u/aB12Cd34",
           "ftp://pixeldrain.net/u/aB12Cd34"}) {
    const auto candidate = configurePackageDownloadCandidate(
        {}, url, "song.zip", "abc123", acceptPackageArchiveExtension);
    assert(candidate.downloadUrl == url);
  }
  DownloadCandidate classified;
  classified.downloadUrl = "https://example.com/already-resolved.zip";
  const auto candidate = configurePackageDownloadCandidate(
      classified, "https://example.com/share", "song.zip", "abc123",
      acceptPackageArchiveExtension);
  assert(candidate.downloadUrl == classified.downloadUrl);
}

BmsSearchPendingArtifact extractedArtifact(
    const FindBmsDownloadAttempt &attempt,
    const std::filesystem::path &downloadRoot) {
  return {.kind = BmsSearchPendingArtifactKind::ExtractedDirectory,
          .stagingRoot = attempt.root,
          .sourcePath = attempt.extractedPath,
          .downloadRoot = downloadRoot,
          .destinationPath = downloadRoot / "package"};
}

void testExtractedCommitMergesTransactionally() {
  CleanupPaths cleanup;
  std::string error;
  const auto attempt = asobmshow::bms_search::createFindBmsDownloadAttempt(
      "package.zip", error);
  assert(attempt);
  cleanup.add(attempt->root);
  const auto downloadRoot = testDownloadRoot(*attempt);
  cleanup.add(downloadRoot.parent_path());
  const auto artifact = extractedArtifact(*attempt, downloadRoot);
  writeText(artifact.destinationPath / "preserved.txt", "old");
  writeText(artifact.destinationPath / "chart.bms", "old chart");
  writeText(attempt->extractedPath / "chart.bms", "new chart");

  assert(asobmshow::bms_search::commitFindBmsPendingArtifact(artifact, error));
  assert(readText(artifact.destinationPath / "chart.bms") == "new chart");
  assert(readText(artifact.destinationPath / "preserved.txt") == "old");
  assert(!std::filesystem::exists(attempt->root));
}

#if !defined(_WIN32)
void testExtractedOverlayDoesNotFollowPreservedSymlinks() {
  for (const bool cancelSwap : {false, true}) {
    CleanupPaths cleanup;
    std::string error;
    const auto attempt = asobmshow::bms_search::createFindBmsDownloadAttempt("package.zip", error);
    assert(attempt);
    cleanup.add(attempt->root);
    const auto downloadRoot = testDownloadRoot(*attempt);
    cleanup.add(downloadRoot.parent_path());
    const auto artifact = extractedArtifact(*attempt, downloadRoot);
    const auto outside = downloadRoot.parent_path() / "unrelated";
    writeText(outside / "chart.bms", "outside chart");
    writeText(outside / "media/sound.wav", "outside sound");
    std::filesystem::create_directories(artifact.destinationPath);
    std::filesystem::create_symlink(outside / "chart.bms", artifact.destinationPath / "chart.bms");
    std::filesystem::create_directory_symlink(outside / "media", artifact.destinationPath / "media");
    std::filesystem::create_symlink(outside / "missing", artifact.destinationPath / "new.bms");
    std::filesystem::create_symlink(outside / "chart.bms", artifact.destinationPath / "preserved-link");
    writeText(attempt->extractedPath / "chart.bms", "downloaded chart");
    writeText(attempt->extractedPath / "media/sound.wav", "downloaded sound");
    writeText(attempt->extractedPath / "new.bms", "downloaded new chart");
    const auto rename = [&](const auto &from, const auto &to, auto &failure) {
      if (cancelSwap) failure = std::make_error_code(std::errc::operation_canceled);
      else std::filesystem::rename(from, to, failure);
    };
    const auto installed = asobmshow::bms_search::commitFindBmsPendingArtifact(artifact, error, rename);
    assert(readText(outside / "chart.bms") == "outside chart");
    assert(readText(outside / "media/sound.wav") == "outside sound");
    assert(!std::filesystem::exists(outside / "missing"));
    assert(installed == !cancelSwap);
    assert(std::filesystem::is_symlink(artifact.destinationPath / "preserved-link"));
    if (installed) {
      assert(!std::filesystem::is_symlink(artifact.destinationPath / "chart.bms"));
      assert(!std::filesystem::is_symlink(artifact.destinationPath / "media"));
      assert(readText(artifact.destinationPath / "chart.bms") == "downloaded chart");
      assert(readText(artifact.destinationPath / "media/sound.wav") == "downloaded sound");
      assert(readText(artifact.destinationPath / "new.bms") == "downloaded new chart");
    } else {
      assert(std::filesystem::is_symlink(artifact.destinationPath / "chart.bms"));
      assert(std::filesystem::is_symlink(artifact.destinationPath / "media"));
      assert(std::filesystem::exists(attempt->root));
    }
  }
}
#endif

void testCancellationBeforePublicationPreservesDestination() {
  for (const bool packed : {false, true}) {
    CleanupPaths cleanup;
    std::string error;
    const auto attempt = asobmshow::bms_search::createFindBmsDownloadAttempt("package.zip", error);
    assert(attempt);
    cleanup.add(attempt->root);
    const auto downloadRoot = testDownloadRoot(*attempt);
    cleanup.add(downloadRoot.parent_path());
    auto artifact = extractedArtifact(*attempt, downloadRoot);
    if (packed) {
      artifact.kind = BmsSearchPendingArtifactKind::Archive;
      artifact.sourcePath = attempt->archivePath;
      artifact.destinationPath = downloadRoot / "_archives/package.zip";
    }
    const auto source = packed ? artifact.sourcePath : artifact.sourcePath / "chart.bms";
    const auto destination = packed ? artifact.destinationPath : artifact.destinationPath / "chart.bms";
    writeText(source, "downloaded");
    writeText(destination, "original");
    const auto transaction = downloadRoot / ".asobmashow-transactions" / attempt->root.filename();
    bool prepared = false;
    const auto beforePublication = [&] {
      prepared = true;
      const auto copy = packed ? transaction / "commit" : transaction / "commit/chart.bms";
      assert(readText(copy) == "downloaded");
      return false; // Cancel arrived while preparing the private copy.
    };
    assert(!asobmshow::bms_search::commitFindBmsPendingArtifact(artifact, error, {}, nullptr, {}, beforePublication));
    assert(prepared && error == "Download cancelled.");
    assert(readText(destination) == "original");
    assert(readText(source) == "downloaded");
    assert(!std::filesystem::exists(transaction));
  }
}

void testExtractedCommitConflictCleansPrivateTransaction() {
  CleanupPaths cleanup;
  std::string error;
  const auto attempt = asobmshow::bms_search::createFindBmsDownloadAttempt(
      "package.zip", error);
  assert(attempt);
  cleanup.add(attempt->root);
  const auto downloadRoot = testDownloadRoot(*attempt);
  cleanup.add(downloadRoot.parent_path());
  const auto artifact = extractedArtifact(*attempt, downloadRoot);
  writeText(attempt->extractedPath / "chart.bms", "new chart");
  writeText(artifact.destinationPath, "not a directory");

  assert(!asobmshow::bms_search::commitFindBmsPendingArtifact(artifact,
                                                              error));
  assert(error == "Existing Find BMS destination is not a folder.");
  assert(readText(artifact.destinationPath) == "not a directory");
  assert(!std::filesystem::exists(downloadRoot /
                                  ".asobmashow-transactions"));
}

void testDeleteRemovesOnlyAttempt() {
  CleanupPaths cleanup;
  std::string error;
  const auto attempt = asobmshow::bms_search::createFindBmsDownloadAttempt(
      "package.zip", error);
  assert(attempt);
  cleanup.add(attempt->root);
  const auto downloadRoot = testDownloadRoot(*attempt);
  cleanup.add(downloadRoot.parent_path());
  const auto artifact = extractedArtifact(*attempt, downloadRoot);
  writeText(artifact.destinationPath / "existing.bms", "existing");
  writeText(attempt->extractedPath / "wrong.bms", "wrong");

  assert(asobmshow::bms_search::deleteFindBmsPendingArtifact(artifact, error));
  assert(!std::filesystem::exists(attempt->root));
  assert(readText(artifact.destinationPath / "existing.bms") == "existing");
}

void testUnsafeStagingRootIsRefused() {
  const auto base = asobmshow::bms_search::findBmsStagingBasePath();
  const BmsSearchPendingArtifact artifact{
      .kind = BmsSearchPendingArtifactKind::ExtractedDirectory,
      .stagingRoot = base,
      .sourcePath = base / "extracted",
      .downloadRoot = base / "library/BMSSEARCH",
      .destinationPath = base / "library/BMSSEARCH/package"};
  std::string error;
  assert(!asobmshow::bms_search::deleteFindBmsPendingArtifact(artifact,
                                                              error));
  assert(!error.empty());
}

void testCommitRestoresDestinationWhenSwapFails() {
  CleanupPaths cleanup;
  std::string error;
  const auto attempt = asobmshow::bms_search::createFindBmsDownloadAttempt(
      "package.zip", error);
  assert(attempt);
  cleanup.add(attempt->root);
  const auto downloadRoot = testDownloadRoot(*attempt);
  cleanup.add(downloadRoot.parent_path());
  const auto artifact = extractedArtifact(*attempt, downloadRoot);
  writeText(artifact.destinationPath / "chart.bms", "old chart");
  writeText(attempt->extractedPath / "chart.bms", "new chart");
  bool sawPrivateCommitPath = false;
  auto failCommitSwap =
      [destination = artifact.destinationPath, downloadRoot,
       &sawPrivateCommitPath](
          const std::filesystem::path &from, const std::filesystem::path &to,
          std::error_code &renameError) {
        const auto transactionRoot =
            downloadRoot / ".asobmashow-transactions";
        if (from.filename() == "commit" &&
            from.parent_path().parent_path() == transactionRoot &&
            to == destination) {
          sawPrivateCommitPath = true;
          renameError = std::make_error_code(std::errc::io_error);
          return;
        }
        std::filesystem::rename(from, to, renameError);
      };

  assert(!asobmshow::bms_search::commitFindBmsPendingArtifact(
      artifact, error, failCommitSwap));
  assert(sawPrivateCommitPath);
  assert(readText(artifact.destinationPath / "chart.bms") == "old chart");
  assert(std::filesystem::exists(attempt->root));
  assert(!std::filesystem::exists(downloadRoot /
                                  ".asobmashow-transactions"));
  assert(!error.empty());
}

void testArchiveCommitAndResolution() {
  CleanupPaths cleanup;
  std::string error;
  const auto attempt = asobmshow::bms_search::createFindBmsDownloadAttempt(
      "package.zip", error);
  assert(attempt);
  cleanup.add(attempt->root);
  const auto downloadRoot = testDownloadRoot(*attempt);
  cleanup.add(downloadRoot.parent_path());
  writeText(attempt->archivePath, "archive bytes");
  const auto extractedAlternate = downloadRoot / "package";
  writeText(extractedAlternate / "stale.bms", "stale chart");
  const BmsSearchPendingArtifact artifact{
      .kind = BmsSearchPendingArtifactKind::Archive,
      .stagingRoot = attempt->root,
      .sourcePath = attempt->archivePath,
      .downloadRoot = downloadRoot,
      .destinationPath = downloadRoot / "_archives/package.zip",
      .archiveName = "package.zip",
      .storageKey = "package",
      .alternateDestinationPath = extractedAlternate};
  BmsSearchResult result;
  result.status = BmsSearchResult::Status::HashMismatch;
  result.pendingArtifact = artifact;

  BmsSearchService service;
  result = service.resolvePendingArtifact(
      std::move(result), BmsSearchPendingArtifactDecision::Keep);
  assert(!result.pendingArtifact);
  assert(result.outputPath == artifact.destinationPath);
  assert(result.removedPaths ==
         std::vector<std::filesystem::path>{extractedAlternate});
  assert(readText(artifact.destinationPath) == "archive bytes");
  const auto keptMessage = findBmsDownloadFailureMessage(result);
  i18n::setLanguage(i18n::Language::Korean);
  assert(keptMessage.resolve() == "일치하지 않는 파일을 보관했습니다.");
  i18n::setLanguage(i18n::Language::Japanese);
  assert(keptMessage.resolve() == "一致しないファイルを保持しました。");
  i18n::setLanguage(i18n::Language::English);
}

void testArchiveCommitRemovesExtractedAlternate() {
  CleanupPaths cleanup;
  std::string error;
  const auto attempt = asobmshow::bms_search::createFindBmsDownloadAttempt(
      "package.zip", error);
  assert(attempt);
  cleanup.add(attempt->root);
  const auto downloadRoot = testDownloadRoot(*attempt);
  cleanup.add(downloadRoot.parent_path());
  writeText(attempt->archivePath, "archive bytes");
  const auto extractedAlternate = downloadRoot / "package";
  writeText(extractedAlternate / "stale.bms", "stale chart");
  const BmsSearchPendingArtifact artifact{
      .kind = BmsSearchPendingArtifactKind::Archive,
      .stagingRoot = attempt->root,
      .sourcePath = attempt->archivePath,
      .downloadRoot = downloadRoot,
      .destinationPath = downloadRoot / "_archives/package.zip",
      .archiveName = "package.zip",
      .storageKey = "package",
      .alternateDestinationPath = extractedAlternate};

  std::vector<std::filesystem::path> removedPaths;
  assert(asobmshow::bms_search::commitFindBmsPendingArtifact(
      artifact, error, {}, &removedPaths));
  assert(readText(artifact.destinationPath) == "archive bytes");
  assert(!std::filesystem::exists(extractedAlternate));
  assert(removedPaths ==
         std::vector<std::filesystem::path>{extractedAlternate});
}

void testExtractedCommitRemovesArchiveAlternate() {
  CleanupPaths cleanup;
  std::string error;
  const auto attempt = asobmshow::bms_search::createFindBmsDownloadAttempt(
      "package.zip", error);
  assert(attempt);
  cleanup.add(attempt->root);
  const auto downloadRoot = testDownloadRoot(*attempt);
  cleanup.add(downloadRoot.parent_path());
  writeText(attempt->extractedPath / "chart.bms", "new chart");
  const auto archiveAlternate = downloadRoot / "_archives/package.zip";
  writeText(archiveAlternate, "stale archive");
  const BmsSearchPendingArtifact artifact{
      .kind = BmsSearchPendingArtifactKind::ExtractedDirectory,
      .stagingRoot = attempt->root,
      .sourcePath = attempt->extractedPath,
      .downloadRoot = downloadRoot,
      .destinationPath = downloadRoot / "package",
      .archiveName = "package.zip",
      .storageKey = "package",
      .alternateDestinationPath = archiveAlternate};

  std::vector<std::filesystem::path> removedPaths;
  assert(asobmshow::bms_search::commitFindBmsPendingArtifact(
      artifact, error, {}, &removedPaths));
  assert(readText(artifact.destinationPath / "chart.bms") == "new chart");
  assert(!std::filesystem::exists(archiveAlternate));
  assert(removedPaths ==
         std::vector<std::filesystem::path>{archiveAlternate});
}

void testExtractedCommitRemovesSameKeyArchiveWithDifferentExtension() {
  CleanupPaths cleanup;
  std::string error;
  const auto attempt = asobmshow::bms_search::createFindBmsDownloadAttempt(
      "package.zip", error);
  assert(attempt);
  cleanup.add(attempt->root);
  const auto downloadRoot = testDownloadRoot(*attempt);
  cleanup.add(downloadRoot.parent_path());
  writeText(attempt->extractedPath / "chart.bms", "new chart");
  const auto staleArchive = downloadRoot / "_archives/package.7z";
  writeText(staleArchive, "stale archive");
  const BmsSearchPendingArtifact artifact{
      .kind = BmsSearchPendingArtifactKind::ExtractedDirectory,
      .stagingRoot = attempt->root,
      .sourcePath = attempt->extractedPath,
      .downloadRoot = downloadRoot,
      .destinationPath = downloadRoot / "package",
      .archiveName = "package.zip",
      .storageKey = "package",
      .alternateDestinationPath = downloadRoot / "_archives/package.zip"};

  assert(asobmshow::bms_search::commitFindBmsPendingArtifact(artifact, error));
  assert(readText(artifact.destinationPath / "chart.bms") == "new chart");
  assert(!std::filesystem::exists(staleArchive));
}

void testCommitRemovesRenamedRepresentationsWithSameStorageId() {
  CleanupPaths cleanup;
  std::string error;
  const std::string storageId = "0123456789abcdef";
  const std::string otherStorageId = "fedcba9876543210";
  const std::string storageKey = "new-name--" + storageId;
  const auto attempt = asobmshow::bms_search::createFindBmsDownloadAttempt(
      storageKey + ".zip", error);
  assert(attempt);
  cleanup.add(attempt->root);
  const auto downloadRoot = testDownloadRoot(*attempt);
  cleanup.add(downloadRoot.parent_path());
  writeText(attempt->extractedPath / "chart.bms", "new chart");

  const auto renamedExtracted = downloadRoot / ("old-name--" + storageId);
  const auto renamedArchive =
      downloadRoot / "_archives" / ("old-name--" + storageId + ".7z");
  const auto otherExtracted =
      downloadRoot / ("other-name--" + otherStorageId);
  const auto otherArchive = downloadRoot / "_archives" /
                            ("other-name--" + otherStorageId + ".7z");
  writeText(renamedExtracted / "old.bms", "old chart");
  writeText(renamedArchive, "old archive");
  writeText(otherExtracted / "other.bms", "other chart");
  writeText(otherArchive, "other archive");

  const BmsSearchPendingArtifact artifact{
      .kind = BmsSearchPendingArtifactKind::ExtractedDirectory,
      .stagingRoot = attempt->root,
      .sourcePath = attempt->extractedPath,
      .downloadRoot = downloadRoot,
      .destinationPath = downloadRoot / storageKey,
      .archiveName = storageKey + ".zip",
      .storageKey = storageKey,
      .alternateDestinationPath =
          downloadRoot / "_archives" / (storageKey + ".zip")};

  std::vector<std::filesystem::path> removedPaths;
  assert(asobmshow::bms_search::commitFindBmsPendingArtifact(
      artifact, error, {}, &removedPaths));
  assert(readText(artifact.destinationPath / "chart.bms") == "new chart");
  assert(!std::filesystem::exists(renamedExtracted));
  assert(!std::filesystem::exists(renamedArchive));
  assert(std::filesystem::exists(otherExtracted));
  assert(std::filesystem::exists(otherArchive));
  assert(removedPaths.size() == 2);
  assert(std::find(removedPaths.begin(), removedPaths.end(),
                   renamedExtracted) != removedPaths.end());
  assert(std::find(removedPaths.begin(), removedPaths.end(), renamedArchive) !=
         removedPaths.end());
  assert(std::find(removedPaths.begin(), removedPaths.end(), otherExtracted) ==
         removedPaths.end());
  assert(std::find(removedPaths.begin(), removedPaths.end(), otherArchive) ==
         removedPaths.end());
}

#if !defined(_WIN32)
void testAlternateCleanupFailureDoesNotFailCommit() {
  CleanupPaths cleanup;
  std::string error;
  const auto attempt = asobmshow::bms_search::createFindBmsDownloadAttempt(
      "package.zip", error);
  assert(attempt);
  cleanup.add(attempt->root);
  const auto downloadRoot = testDownloadRoot(*attempt);
  cleanup.add(downloadRoot.parent_path());
  writeText(attempt->archivePath, "archive bytes");
  const auto extractedAlternate = downloadRoot / "package";
  writeText(extractedAlternate / "stale.bms", "stale chart");
  const BmsSearchPendingArtifact artifact{
      .kind = BmsSearchPendingArtifactKind::Archive,
      .stagingRoot = attempt->root,
      .sourcePath = attempt->archivePath,
      .downloadRoot = downloadRoot,
      .destinationPath = downloadRoot / "_archives/package.zip",
      .archiveName = "package.zip",
      .storageKey = "package",
      .alternateDestinationPath = extractedAlternate};
  std::error_code permissionError;
  std::filesystem::permissions(
      extractedAlternate,
      std::filesystem::perms::owner_read |
          std::filesystem::perms::owner_exec,
      std::filesystem::perm_options::replace, permissionError);
  assert(!permissionError);

  std::vector<std::filesystem::path> removedPaths;
  const bool committed = asobmshow::bms_search::commitFindBmsPendingArtifact(
      artifact, error, {}, &removedPaths);
  std::error_code restoreError;
  std::filesystem::permissions(extractedAlternate,
                               std::filesystem::perms::owner_all,
                               std::filesystem::perm_options::replace,
                               restoreError);

  assert(!restoreError);
  assert(committed);
  assert(error.empty());
  assert(readText(artifact.destinationPath) == "archive bytes");
  assert(std::filesystem::exists(extractedAlternate / "stale.bms"));
  assert(removedPaths.empty());
  assert(!std::filesystem::exists(attempt->root));
}
#endif

void testFailedResolutionRetainsPendingArtifact() {
  CleanupPaths cleanup;
  std::string error;
  const auto attempt = asobmshow::bms_search::createFindBmsDownloadAttempt(
      "package.zip", error);
  assert(attempt);
  cleanup.add(attempt->root);
  const auto downloadRoot = testDownloadRoot(*attempt);
  cleanup.add(downloadRoot.parent_path());
  const BmsSearchPendingArtifact artifact{
      .kind = BmsSearchPendingArtifactKind::Archive,
      .stagingRoot = attempt->root,
      .sourcePath = attempt->archivePath,
      .downloadRoot = downloadRoot,
      .destinationPath = downloadRoot / "_archives/package.zip"};
  writeText(artifact.destinationPath, "existing archive");
  BmsSearchResult result;
  result.status = BmsSearchResult::Status::HashMismatch;
  result.pendingArtifact = artifact;

  BmsSearchService service;
  result = service.resolvePendingArtifact(
      std::move(result), BmsSearchPendingArtifactDecision::Keep);
  assert(result.pendingArtifact);
  assert(result.pendingArtifact->stagingRoot == artifact.stagingRoot);
  assert(readText(artifact.destinationPath) == "existing archive");
  assert(std::filesystem::exists(attempt->root));
  assert(!result.message.empty());
}

void testAlreadyMissingAttemptCanBeDeleted() {
  std::string error;
  const auto attempt = asobmshow::bms_search::createFindBmsDownloadAttempt(
      "package.zip", error);
  assert(attempt);
  const auto downloadRoot = testDownloadRoot(*attempt);
  CleanupPaths cleanup;
  cleanup.add(downloadRoot.parent_path());
  const auto artifact = extractedArtifact(*attempt, downloadRoot);
  std::filesystem::remove_all(attempt->root);
  assert(asobmshow::bms_search::deleteFindBmsPendingArtifact(artifact, error));
}

void testUnsafeArchiveNameAndDownloadRootAreRefused() {
  std::string error;
  assert(!asobmshow::bms_search::createFindBmsDownloadAttempt("../bad.zip",
                                                              error));
  assert(!error.empty());

  const auto attempt = asobmshow::bms_search::createFindBmsDownloadAttempt(
      "package.zip", error);
  assert(attempt);
  CleanupPaths cleanup;
  cleanup.add(attempt->root);
  writeText(attempt->extractedPath / "chart.bms", "chart");
  const BmsSearchPendingArtifact artifact{
      .kind = BmsSearchPendingArtifactKind::ExtractedDirectory,
      .stagingRoot = attempt->root,
      .sourcePath = attempt->extractedPath,
      .downloadRoot = attempt->root / "BMSSEARCH",
      .destinationPath = attempt->root / "BMSSEARCH/package"};
  error.clear();
  assert(!asobmshow::bms_search::commitFindBmsPendingArtifact(artifact,
                                                              error));
  assert(!error.empty());
}

void testUnsafeAlternateDestinationIsRefused() {
  CleanupPaths cleanup;
  std::string error;
  const auto attempt = asobmshow::bms_search::createFindBmsDownloadAttempt(
      "package.zip", error);
  assert(attempt);
  cleanup.add(attempt->root);
  const auto downloadRoot = testDownloadRoot(*attempt);
  cleanup.add(downloadRoot.parent_path());
  writeText(attempt->archivePath, "archive");
  const auto outsidePath = downloadRoot.parent_path() / "outside";
  writeText(outsidePath / "chart.bms", "outside chart");
  const BmsSearchPendingArtifact artifact{
      .kind = BmsSearchPendingArtifactKind::Archive,
      .stagingRoot = attempt->root,
      .sourcePath = attempt->archivePath,
      .downloadRoot = downloadRoot,
      .destinationPath = downloadRoot / "_archives/package.zip",
      .archiveName = "package.zip",
      .storageKey = "package",
      .alternateDestinationPath = outsidePath};

  assert(!asobmshow::bms_search::commitFindBmsPendingArtifact(artifact, error));
  assert(!error.empty());
  assert(std::filesystem::exists(outsidePath / "chart.bms"));
}

void testDirectArchiveSha256MatchStaysPacked() {
  const std::string chart = "#TITLE TEST\n#00111:01\n";
  const std::vector<unsigned char> bytes(chart.begin(), chart.end());
  const std::string sha256 = bms_parser::sha256(bytes);
  const archive_file::Entry entry{.path = "song/chart.bms",
                                  .directory = false,
                                  .size = bytes.size(),
                                  .solid = false};
  const archive_file::FileData file{.path = entry.path, .bytes = bytes};
  const auto decision = asobmshow::bms_search::decideDownloadedArchive(
      "package.zip", sha256, true, nullptr,
      fakeArchiveReader({entry}, {file}));
  assert(decision.disposition ==
         asobmshow::bms_search::DirectArchiveDisposition::KeepArchive);
  assert(decision.foundBmsFile);
}

void testDirectArchiveDisabledDoesNotInspect() {
  bool listed = false;
  asobmshow::bms_search::ArchiveReaderDependencies reader;
  reader.listEntries =
      [&listed](const std::filesystem::path &,
                std::vector<archive_file::Entry> &, std::uint64_t, std::string *,
                archive_file::PauseCallback) {
        listed = true;
        return true;
      };
  const auto decision = asobmshow::bms_search::decideDownloadedArchive(
      "package.zip", "", false, nullptr, reader);
  assert(decision.disposition ==
         asobmshow::bms_search::DirectArchiveDisposition::Unarchive);
  assert(!listed);
}

void testDirectArchiveMismatchIsConfirmed() {
  const std::string chart = "#TITLE TEST\n";
  const std::vector<unsigned char> bytes(chart.begin(), chart.end());
  const archive_file::Entry entry{.path = "chart.bms",
                                  .directory = false,
                                  .size = bytes.size(),
                                  .solid = false};
  const archive_file::FileData file{.path = entry.path, .bytes = bytes};
  const auto decision = asobmshow::bms_search::decideDownloadedArchive(
      "package.zip", std::string(64, '0'), true, nullptr,
      fakeArchiveReader({entry}, {file}));
  assert(decision.disposition ==
         asobmshow::bms_search::DirectArchiveDisposition::HashMismatch);
}

void testDirectArchiveIncompleteReadFallsBack() {
  const archive_file::Entry entry{.path = "chart.bms",
                                  .directory = false,
                                  .size = 10,
                                  .solid = false};
  const auto decision = asobmshow::bms_search::decideDownloadedArchive(
      "package.zip", std::string(64, '0'), true, nullptr,
      fakeArchiveReader({entry}, {}));
  assert(decision.disposition ==
         asobmshow::bms_search::DirectArchiveDisposition::Unarchive);
}

void testSolidEmptyAndFailedListingsFallBack() {
  const archive_file::Entry solidEntry{.path = "chart.bms",
                                       .directory = false,
                                       .size = 10,
                                       .solid = true};
  auto solid = asobmshow::bms_search::decideDownloadedArchive(
      "package.7z", std::string(64, '0'), true, nullptr,
      fakeArchiveReader({solidEntry}, {}));
  assert(solid.disposition ==
         asobmshow::bms_search::DirectArchiveDisposition::Unarchive);

  auto empty = asobmshow::bms_search::decideDownloadedArchive(
      "package.zip", "", true, nullptr, fakeArchiveReader({}, {}));
  assert(empty.disposition ==
         asobmshow::bms_search::DirectArchiveDisposition::Unarchive);

  auto failed = asobmshow::bms_search::decideDownloadedArchive(
      "package.zip", "", true, nullptr,
      fakeArchiveReader({}, {}, false, true));
  assert(failed.disposition ==
         asobmshow::bms_search::DirectArchiveDisposition::Unarchive);
}

void testDirectArchiveMd5AndNoHashBehavior() {
  const std::string chart = "#TITLE MD5\n";
  const std::vector<unsigned char> bytes(chart.begin(), chart.end());
  const archive_file::Entry entry{.path = "chart.bme",
                                  .directory = false,
                                  .size = bytes.size(),
                                  .solid = false};
  const archive_file::FileData file{.path = entry.path, .bytes = bytes};
  auto md5 = asobmshow::bms_search::decideDownloadedArchive(
      "package.zip", bms_parser::md5(chart), true, nullptr,
      fakeArchiveReader({entry}, {file}));
  assert(md5.disposition ==
         asobmshow::bms_search::DirectArchiveDisposition::KeepArchive);

  auto noHash = asobmshow::bms_search::decideDownloadedArchive(
      "package.zip", "not-a-hash", true, nullptr,
      fakeArchiveReader({entry}, {file}));
  assert(noHash.disposition ==
         asobmshow::bms_search::DirectArchiveDisposition::KeepArchive);
  assert(noHash.foundBmsFile);

  const archive_file::Entry asset{.path = "readme.txt",
                                  .directory = false,
                                  .size = 1,
                                  .solid = false};
  auto noBmsWithHash = asobmshow::bms_search::decideDownloadedArchive(
      "package.zip", std::string(32, '0'), true, nullptr,
      fakeArchiveReader({asset}, {}));
  assert(noBmsWithHash.disposition ==
         asobmshow::bms_search::DirectArchiveDisposition::HashMismatch);

  auto noBmsNoHash = asobmshow::bms_search::decideDownloadedArchive(
      "package.zip", "", true, nullptr, fakeArchiveReader({asset}, {}));
  assert(noBmsNoHash.disposition ==
         asobmshow::bms_search::DirectArchiveDisposition::KeepArchive);
  assert(!noBmsNoHash.foundBmsFile);
}

void testDirectArchiveNoHashUnreadableBmsFallsBack() {
  const archive_file::Entry entry{.path = "chart.bms",
                                  .directory = false,
                                  .size = 10,
                                  .solid = false};
  const auto decision = asobmshow::bms_search::decideDownloadedArchive(
      "package.zip", "not-a-hash", true, nullptr,
      fakeArchiveReader({entry}, {}, true, false));
  assert(decision.disposition ==
         asobmshow::bms_search::DirectArchiveDisposition::Unarchive);
  assert(decision.foundBmsFile);
}

asobmshow::bms_search::DownloadedArchiveWorkflowRequest workflowRequest(
    const FindBmsDownloadAttempt &attempt,
    const std::filesystem::path &downloadRoot) {
  return {.attempt = attempt,
          .downloadRoot = downloadRoot,
          .archiveName = "package.zip",
          .storageKey = "package",
          .archiveKey = std::string(64, 'a'),
          .options = {.skipUnarchivingForNonSolidArchives = true}};
}

void testWorkflowStoragePolicyAndCommitBoundaries() {
  using namespace asobmshow::bms_search;
  using namespace storage_management;
  enum class Case { NoOp, Success, BoundedCharts, Warning, ArchiveMismatch, ExtractedMismatch,
                    Inconclusive, ChangedChart, AddedChart, RemovedChart,
                    CancelEncoding, CancelBeforeCommit, PauseCancel, Recovery, Cleanup };
  for (auto scenario : {Case::NoOp, Case::Success, Case::BoundedCharts, Case::Warning, Case::ArchiveMismatch,
      Case::ExtractedMismatch, Case::Inconclusive, Case::ChangedChart, Case::AddedChart,
      Case::RemovedChart, Case::CancelEncoding, Case::CancelBeforeCommit, Case::PauseCancel, Case::Recovery, Case::Cleanup}) {
    CleanupPaths cleanup;
    std::string error;
    auto attempt = createFindBmsDownloadAttempt("package.zip", error);
    assert(attempt); cleanup.add(attempt->root);
    auto downloadRoot = testDownloadRoot(*attempt); cleanup.add(downloadRoot.parent_path());
    writeText(attempt->archivePath, "archive");
    auto request = workflowRequest(*attempt, downloadRoot);
    if (scenario != Case::NoOp) request.options.storagePolicy.audio = AudioAction::LosslessFlac;
    std::atomic_bool cancelled = false;
    if (scenario == Case::PauseCancel) request.options.storagePauseRequested = [&] { cancelled = true; return true; };
    std::vector<std::string> steps;
    bool committed = false, optimized = false, sawStorageProgress = false;
    DownloadedArchiveWorkflowDependencies dependencies{
      .decideArchive = [&](const auto &, const auto &, bool skip, auto) {
        assert(skip == (scenario == Case::NoOp));
        return DirectArchiveDecision{.disposition = scenario == Case::NoOp
            ? DirectArchiveDisposition::KeepArchive : scenario == Case::ArchiveMismatch
            ? DirectArchiveDisposition::HashMismatch : DirectArchiveDisposition::Unarchive};
      },
      .extractArchive = [&](const auto &, const auto &root, auto &, auto, auto) {
        steps.push_back("extract");
        std::filesystem::create_directories(root / "nested");
        writeText(root / "chart.bms", "#TITLE Original\n");
        writeText(root / "nested/sabun.bme", "#TITLE Sabun\n");
        writeText(root / "nested/unreferenced.wav", "media");
        if (scenario == Case::BoundedCharts)
          for (int i = 0; i < 512; ++i) writeText(root / "nested" / (std::to_string(i) + ".bms"), "#TITLE Small chart\n");
        return true;
      },
      .decideExtracted = [&](const auto &, const auto &, auto, auto) {
        steps.push_back("verify");
        if (scenario == Case::BoundedCharts) {
          // Limit live C++ allocations, not individual reads; many small map
          // nodes must not evade the budget. SQLite has its own bounded cache.
          verification_allocation_guard::baselineBytes = verification_allocation_guard::liveBytes;
          verification_allocation_guard::boundLiveBytes = true;
        }
        return ExtractedArchiveDecision{.disposition = scenario == Case::ExtractedMismatch
            ? ExtractedArchiveDisposition::HashMismatch : scenario == Case::Inconclusive
            ? ExtractedArchiveDisposition::Inconclusive : ExtractedArchiveDisposition::Match,
            .foundBmsFile = true};
      },
      .optimizeExtracted = [&](const auto &root, const auto &policy, auto checkpoint, auto progress) {
        assert((steps == std::vector<std::string>{"extract", "verify"}));
        steps.push_back("optimize"); optimized = true;
        assert(root == attempt->extractedPath && policy == request.options.storagePolicy);
        assert(std::filesystem::exists(root / "nested/unreferenced.wav"));
        assert(checkpoint());
        progress(StorageProgress{.phase = StoragePhase::Encode, .filesTotal = 2});
        StorageReport report;
        report.converted = 1; report.reclaimedBytes = 123;
        if (scenario == Case::Warning) { report.failed = 1; report.skipped = 1; }
        if (scenario == Case::ChangedChart) writeText(root / "nested/sabun.bme", "#TITLE Modified\n");
        if (scenario == Case::AddedChart) writeText(root / "new.bms", "new chart");
        if (scenario == Case::RemovedChart) std::filesystem::remove(root / "chart.bms");
        if (scenario == Case::CancelEncoding) { cancelled = true; assert(!checkpoint()); report.cancelled = true; }
        if (scenario == Case::Recovery) report.recoveryRequired = true;
        if (scenario == Case::Cleanup) report.cleanupPending = true;
        return report;
      },
      .commitArtifact = [&](const auto &artifact, auto &, auto &) {
        steps.push_back("commit"); committed = true;
        assert(!cancelled);
        assert(artifact.kind == (scenario == Case::NoOp ? BmsSearchPendingArtifactKind::Archive
                                                       : BmsSearchPendingArtifactKind::ExtractedDirectory));
        return true;
      }};
    BmsSearchResult result;
    bool processed = processDownloadedArchive(request, cancelled,
        [&](const BmsSearchDownloadProgress &progress) {
          if (!progress.storageProgress) return;
          sawStorageProgress = true;
          assert(progress.downloadedBytes == 0 && progress.totalBytes == 0);
          if (scenario == Case::CancelBeforeCommit && progress.storageProgress->phase == StoragePhase::Commit)
            cancelled = true;
        }, result, dependencies);
    verification_allocation_guard::boundLiveBytes = false;
    assert(request.options.skipUnarchivingForNonSolidArchives); // effective override never persists
    const bool mismatch = scenario == Case::ArchiveMismatch || scenario == Case::ExtractedMismatch;
    const bool success = scenario == Case::NoOp || scenario == Case::Success || scenario == Case::BoundedCharts || scenario == Case::Warning;
    if (processed != (success || mismatch)) std::cerr << "storage workflow case " << static_cast<int>(scenario) << ": " << result.message << '\n';
    assert(processed == (success || mismatch));
    assert(committed == success);
    assert(optimized == !(scenario == Case::NoOp || mismatch || scenario == Case::Inconclusive || scenario == Case::PauseCancel));
    assert(sawStorageProgress == optimized);
    if (success) {
      assert(result.status == BmsSearchResult::Status::Downloaded);
      if (optimized) {
        assert(result.storageReport && result.storageReport->reclaimedBytes == 123);
        assert(steps.back() == "commit");
        if (scenario == Case::Warning) assert(result.storageReport->failed == 1 && result.storageReport->skipped == 1);
      } else assert(!result.storageReport);
    } else if (mismatch) {
      assert(result.status == BmsSearchResult::Status::HashMismatch && result.pendingArtifact);
      assert(!result.storageReport);
    } else {
      assert(result.status == BmsSearchResult::Status::DownloadFailed);
      assert(result.outputPath.empty() && !result.pendingArtifact);
    }
  }
}

void testOptimizedDownloadDoesNotRestoreRetiredMedia() {
  using namespace asobmshow::bms_search;
  CleanupPaths cleanup;
  std::string error;
  const auto attempt = createFindBmsDownloadAttempt("package.zip", error);
  assert(attempt); cleanup.add(attempt->root);
  const auto downloadRoot = testDownloadRoot(*attempt);
  cleanup.add(downloadRoot.parent_path());
  const auto destination = downloadRoot / "package";
  writeText(attempt->archivePath, "archive");
  const std::vector<std::filesystem::path> retired{
      "nested/sound.wav", "nested/lossless.flac", "nested/movie.avi", "nested/deleted.mp4"};
  // Create the old spelling first: on case-insensitive volumes, writing the
  // lowercase package name below retains this uppercase directory entry.
  writeText(destination / "nested/SOUND.WAV", "old media");
  for (const auto &path : retired) writeText(destination / path, "old media");
  const bool nativeCaseAlias = std::filesystem::equivalent(
      destination / "nested/SOUND.WAV", destination / "nested/sound.wav");
  writeText(destination / "nested/extra.wav", "unrelated media");
  writeText(destination / "sabun.bms", "unrelated chart");
  writeText(destination / "nested/failed.wav", "old retained input");
  std::filesystem::create_hard_link(destination / "nested/failed.wav",
      destination / "nested/preserved-failed-copy.wav");
  auto request = workflowRequest(*attempt, downloadRoot);
  request.options.storagePolicy.audio = storage_management::AudioAction::LosslessFlac;
  DownloadedArchiveWorkflowDependencies dependencies{
      .decideArchive = [](const auto &, const auto &, bool, auto) {
        return DirectArchiveDecision{.disposition = DirectArchiveDisposition::Unarchive};
      },
      .extractArchive = [&](const auto &, const auto &root, auto &, auto, auto) {
        writeText(root / "chart.bms", "#TITLE Original\n");
        for (const auto &path : retired) writeText(root / path, "downloaded media");
        writeText(root / "nested/failed.wav", "retained after conversion failure");
        return true;
      },
      .decideExtracted = [](const auto &, const auto &, auto, auto) {
        return ExtractedArchiveDecision{.disposition = ExtractedArchiveDisposition::Match,
                                        .foundBmsFile = true};
      },
      .optimizeExtracted = [&](const auto &root, const auto &, auto, auto) {
        // Model the optimizer's committed conversions/deletion; promotion and
        // the workflow's ownership tracking remain real.
        for (const auto &path : retired) std::filesystem::remove(root / path);
        writeText(root / "nested/sound.ogg", "optimized audio");
        writeText(root / "nested/lossless.ogg", "optimized lossless input");
        writeText(root / "nested/movie.mp4", "optimized video");
        return storage_management::StorageReport{.converted = 3, .failed = 1};
      },
      .commitArtifact = [&](const auto &artifact, auto &failure, auto &removed) {
        // A retired name cannot swallow an unrelated directory subtree.
        std::filesystem::remove(destination / "nested/movie.avi");
        writeText(destination / "nested/movie.avi/unrelated.txt", "preserved subtree");
        assert(!commitFindBmsPendingArtifact(artifact, failure, {}, &removed));
        assert(readText(destination / "nested/movie.avi/unrelated.txt") == "preserved subtree");
        std::filesystem::remove_all(destination / "nested/movie.avi");
        writeText(destination / "nested/movie.avi", "old media");
        // An unrelated hard link is not evidence of a filename alias. Fail
        // before swapping rather than discard it with a retired source.
        std::filesystem::create_hard_link(destination / "nested/sound.wav",
            destination / "nested/unrelated-link.wav");
        assert(!commitFindBmsPendingArtifact(artifact, failure, {}, &removed));
        assert(readText(destination / "nested/unrelated-link.wav") == "old media");
        assert(readText(destination / "nested/sound.wav") == "old media");
        std::filesystem::remove(destination / "nested/unrelated-link.wav");
        // A failed promotion must restore the old destination and keep the
        // private ownership index usable for a retry.
        const auto failSwap = [&](const auto &from, const auto &to, auto &renameError) {
          if (from.filename() == "commit" && to == destination)
            renameError = std::make_error_code(std::errc::io_error);
          else
            std::filesystem::rename(from, to, renameError);
        };
        assert(!commitFindBmsPendingArtifact(artifact, failure, failSwap, &removed));
        for (const auto &path : retired) assert(readText(destination / path) == "old media");
        assert(readText(destination / "nested/extra.wav") == "unrelated media");
        assert(!std::filesystem::exists(destination / "nested/sound.ogg"));
        assert(!std::filesystem::exists(downloadRoot / ".asobmashow-transactions"));
        return commitFindBmsPendingArtifact(artifact, failure, {}, &removed);
      }};
  std::atomic_bool cancelled = false;
  BmsSearchResult result;
  assert(processDownloadedArchive(request, cancelled, {}, result, dependencies));
  for (const auto &path : retired) assert(!std::filesystem::exists(destination / path));
  if (nativeCaseAlias)
    assert(!std::filesystem::exists(destination / "nested/SOUND.WAV"));
  else
    assert(readText(destination / "nested/SOUND.WAV") == "old media");
  assert(readText(destination / "nested/sound.ogg") == "optimized audio");
  assert(readText(destination / "nested/lossless.ogg") == "optimized lossless input");
  assert(readText(destination / "nested/movie.mp4") == "optimized video");
  assert(readText(destination / "nested/extra.wav") == "unrelated media");
  assert(readText(destination / "sabun.bms") == "unrelated chart");
  assert(readText(destination / "chart.bms") == "#TITLE Original\n");
  assert(readText(destination / "nested/failed.wav") == "retained after conversion failure");
  assert(readText(destination / "nested/preserved-failed-copy.wav") == "old retained input");
  assert(!std::filesystem::exists(attempt->root));
  assert(!std::filesystem::exists(destination / "original-files.sqlite"));
}

void testWorkflowKeepsDirectArchiveWithoutExtraction() {
  CleanupPaths cleanup;
  std::string error;
  const auto attempt = asobmshow::bms_search::createFindBmsDownloadAttempt(
      "package.zip", error);
  assert(attempt);
  cleanup.add(attempt->root);
  const auto downloadRoot = testDownloadRoot(*attempt);
  cleanup.add(downloadRoot.parent_path());
  writeText(attempt->archivePath, "archive");
  bool extracted = false;
  std::optional<BmsSearchPendingArtifactKind> committedKind;
  const auto removedVariant = downloadRoot / "old-package";
  asobmshow::bms_search::DownloadedArchiveWorkflowDependencies dependencies{
      .decideArchive =
          [](const std::filesystem::path &, const std::string &, bool,
             archive_file::PauseCallback) {
            return asobmshow::bms_search::DirectArchiveDecision{
                .disposition = asobmshow::bms_search::
                    DirectArchiveDisposition::KeepArchive,
                .foundBmsFile = true,
                .message = "Downloaded BMS archive."};
          },
      .extractArchive =
          [&extracted](const std::filesystem::path &,
                       const std::filesystem::path &, std::string &,
                       BmsSearchDownloadProgressCallback,
                       asobmshow::bms_search::ArchiveExtractionCancelled) {
            extracted = true;
            return false;
          },
      .decideExtracted = {},
      .commitArtifact =
          [&committedKind, &removedVariant](
              const BmsSearchPendingArtifact &artifact, std::string &,
              std::vector<std::filesystem::path> &removedPaths) {
            committedKind = artifact.kind;
            removedPaths = {removedVariant};
            return true;
          }};
  std::atomic_bool cancelled = false;
  std::vector<std::string> progress;
  BmsSearchResult result;
  assert(asobmshow::bms_search::processDownloadedArchive(
      workflowRequest(*attempt, downloadRoot), cancelled,
      [&progress](const BmsSearchDownloadProgress &update) {
        progress.push_back(update.message);
      },
      result, dependencies));
  assert(!extracted);
  assert(committedKind == BmsSearchPendingArtifactKind::Archive);
  assert(result.status == BmsSearchResult::Status::Downloaded);
  assert(result.outputPath == downloadRoot / "_archives/package.zip");
  assert(result.removedPaths ==
         std::vector<std::filesystem::path>{removedVariant});
  assert(result.message == "Downloaded BMS archive.");
  assert(std::find(progress.begin(), progress.end(),
                   "Inspecting downloaded archive") != progress.end());
  assert(std::find(progress.begin(), progress.end(),
                   "Validating archive contents") != progress.end());
  assert(std::find(progress.begin(), progress.end(),
                   "Saving downloaded archive") != progress.end());
}

void testWorkflowStagesDirectArchiveMismatch() {
  CleanupPaths cleanup;
  std::string error;
  const auto attempt = asobmshow::bms_search::createFindBmsDownloadAttempt(
      "package.zip", error);
  assert(attempt);
  cleanup.add(attempt->root);
  const auto downloadRoot = testDownloadRoot(*attempt);
  cleanup.add(downloadRoot.parent_path());
  writeText(attempt->archivePath, "archive");
  bool committed = false;
  asobmshow::bms_search::DownloadedArchiveWorkflowDependencies dependencies{
      .decideArchive =
          [](const std::filesystem::path &, const std::string &, bool,
             archive_file::PauseCallback) {
            return asobmshow::bms_search::DirectArchiveDecision{
                .disposition = asobmshow::bms_search::
                    DirectArchiveDisposition::HashMismatch,
                .foundBmsFile = true};
          },
      .extractArchive = {},
      .decideExtracted = {},
      .commitArtifact =
          [&committed](const BmsSearchPendingArtifact &, std::string &,
                       std::vector<std::filesystem::path> &) {
            committed = true;
            return true;
          }};
  std::atomic_bool cancelled = false;
  BmsSearchResult result;
  result.removedPaths = {downloadRoot / "stale-result-path"};
  assert(asobmshow::bms_search::processDownloadedArchive(
      workflowRequest(*attempt, downloadRoot), cancelled, nullptr, result,
      dependencies));
  assert(!committed);
  assert(result.status == BmsSearchResult::Status::HashMismatch);
  assert(result.outputPath.empty());
  assert(result.removedPaths.empty());
  assert(result.pendingArtifact);
  assert(result.pendingArtifact->kind == BmsSearchPendingArtifactKind::Archive);
  assert(result.pendingArtifact->alternateDestinationPath ==
         downloadRoot / "package");
  assert(result.message.find("Keep Files or Delete Files") !=
         std::string::npos);
  const auto mismatchMessage = findBmsDownloadFailureMessage(result);
  i18n::setLanguage(i18n::Language::Korean);
  assert(mismatchMessage.resolve() ==
         "다운로드한 아카이브에 선택한 BMS 채보가 없습니다. 파일 보관 또는 파일 삭제를 선택하세요.");
  i18n::setLanguage(i18n::Language::Japanese);
  assert(mismatchMessage.resolve() ==
         "ダウンロードしたアーカイブに選択したBMS譜面がありません。ファイルを保持するか削除するか選んでください。");
  i18n::setLanguage(i18n::Language::English);
}

void testWorkflowCommitsFallbackExtractionMatch() {
  CleanupPaths cleanup;
  std::string error;
  const auto attempt = asobmshow::bms_search::createFindBmsDownloadAttempt(
      "package.zip", error);
  assert(attempt);
  cleanup.add(attempt->root);
  const auto downloadRoot = testDownloadRoot(*attempt);
  cleanup.add(downloadRoot.parent_path());
  writeText(attempt->archivePath, "archive");
  std::optional<BmsSearchPendingArtifactKind> committedKind;
  asobmshow::bms_search::DownloadedArchiveWorkflowDependencies dependencies{
      .decideArchive =
          [](const std::filesystem::path &, const std::string &, bool,
             archive_file::PauseCallback) {
            return asobmshow::bms_search::DirectArchiveDecision{};
          },
      .extractArchive =
          [](const std::filesystem::path &,
             const std::filesystem::path &destination, std::string &,
             BmsSearchDownloadProgressCallback,
             asobmshow::bms_search::ArchiveExtractionCancelled) {
            writeText(destination / "chart.bms", "chart");
            return true;
          },
      .decideExtracted =
          [](const std::filesystem::path &, const std::string &,
             archive_file::PauseCallback, asobmshow::bms_search::ArchiveVerificationLimits) {
            return asobmshow::bms_search::ExtractedArchiveDecision{
                .disposition = asobmshow::bms_search::
                    ExtractedArchiveDisposition::Match,
                .foundBmsFile = true};
          },
      .commitArtifact =
          [&committedKind](const BmsSearchPendingArtifact &artifact,
                           std::string &,
                           std::vector<std::filesystem::path> &) {
            committedKind = artifact.kind;
            return true;
          }};
  std::atomic_bool cancelled = false;
  std::vector<std::string> progress;
  BmsSearchResult result;
  assert(asobmshow::bms_search::processDownloadedArchive(
      workflowRequest(*attempt, downloadRoot), cancelled,
      [&progress](const BmsSearchDownloadProgress &update) {
        progress.push_back(update.message);
      },
      result, dependencies));
  assert(committedKind == BmsSearchPendingArtifactKind::ExtractedDirectory);
  assert(result.status == BmsSearchResult::Status::Downloaded);
  assert(result.outputPath == downloadRoot / "package");
  assert(result.message == "Downloaded and unarchived BMS archive.");
  assert(std::find(progress.begin(), progress.end(), "Unarchiving archive") !=
         progress.end());
}

void testWorkflowStagesFallbackExtractionMismatch() {
  CleanupPaths cleanup;
  std::string error;
  const auto attempt = asobmshow::bms_search::createFindBmsDownloadAttempt(
      "package.zip", error);
  assert(attempt);
  cleanup.add(attempt->root);
  const auto downloadRoot = testDownloadRoot(*attempt);
  cleanup.add(downloadRoot.parent_path());
  writeText(attempt->archivePath, "archive");
  bool committed = false;
  asobmshow::bms_search::DownloadedArchiveWorkflowDependencies dependencies{
      .decideArchive =
          [](const std::filesystem::path &, const std::string &, bool,
             archive_file::PauseCallback) {
            return asobmshow::bms_search::DirectArchiveDecision{};
          },
      .extractArchive =
          [](const std::filesystem::path &,
             const std::filesystem::path &destination, std::string &,
             BmsSearchDownloadProgressCallback,
             asobmshow::bms_search::ArchiveExtractionCancelled) {
            writeText(destination / "wrong.bms", "wrong");
            return true;
          },
      .decideExtracted =
          [](const std::filesystem::path &, const std::string &,
             archive_file::PauseCallback, asobmshow::bms_search::ArchiveVerificationLimits) {
            return asobmshow::bms_search::ExtractedArchiveDecision{
                .disposition = asobmshow::bms_search::
                    ExtractedArchiveDisposition::HashMismatch,
                .foundBmsFile = true};
          },
      .commitArtifact =
          [&committed](const BmsSearchPendingArtifact &, std::string &,
                       std::vector<std::filesystem::path> &) {
            committed = true;
            return true;
          }};
  std::atomic_bool cancelled = false;
  BmsSearchResult result;
  assert(asobmshow::bms_search::processDownloadedArchive(
      workflowRequest(*attempt, downloadRoot), cancelled, nullptr, result,
      dependencies));
  assert(!committed);
  assert(result.status == BmsSearchResult::Status::HashMismatch);
  assert(result.pendingArtifact);
  assert(result.pendingArtifact->kind ==
         BmsSearchPendingArtifactKind::ExtractedDirectory);
  assert(result.pendingArtifact->sourcePath == attempt->extractedPath);
  assert(result.pendingArtifact->alternateDestinationPath ==
         downloadRoot / "_archives/package.zip");
  assert(!std::filesystem::exists(attempt->archivePath));
}

void testWorkflowKeepsMismatchDecisionWhenArchiveCleanupFails() {
  CleanupPaths cleanup;
  std::string error;
  const auto attempt = asobmshow::bms_search::createFindBmsDownloadAttempt(
      "package.zip", error);
  assert(attempt);
  cleanup.add(attempt->root);
  const auto downloadRoot = testDownloadRoot(*attempt);
  cleanup.add(downloadRoot.parent_path());
  writeText(attempt->archivePath / "locked", "archive");
  asobmshow::bms_search::DownloadedArchiveWorkflowDependencies dependencies{
      .decideArchive =
          [](const std::filesystem::path &, const std::string &, bool,
             archive_file::PauseCallback) {
            return asobmshow::bms_search::DirectArchiveDecision{};
          },
      .extractArchive =
          [](const std::filesystem::path &,
             const std::filesystem::path &destination, std::string &,
             BmsSearchDownloadProgressCallback,
             asobmshow::bms_search::ArchiveExtractionCancelled) {
            writeText(destination / "wrong.bms", "wrong");
            return true;
          },
      .decideExtracted =
          [](const std::filesystem::path &, const std::string &,
             archive_file::PauseCallback, asobmshow::bms_search::ArchiveVerificationLimits) {
            return asobmshow::bms_search::ExtractedArchiveDecision{
                .disposition = asobmshow::bms_search::
                    ExtractedArchiveDisposition::HashMismatch,
                .foundBmsFile = true};
          },
      .commitArtifact =
          [](const BmsSearchPendingArtifact &, std::string &,
             std::vector<std::filesystem::path> &) { return true; }};
  std::atomic_bool cancelled = false;
  BmsSearchResult result;
  assert(asobmshow::bms_search::processDownloadedArchive(
      workflowRequest(*attempt, downloadRoot), cancelled, nullptr, result,
      dependencies));
  assert(result.status == BmsSearchResult::Status::HashMismatch);
  assert(result.pendingArtifact);
  assert(result.pendingArtifact->kind ==
         BmsSearchPendingArtifactKind::ExtractedDirectory);
  assert(std::filesystem::exists(attempt->archivePath));
}

void testWorkflowRejectsInconclusiveExtractedValidation() {
  CleanupPaths cleanup;
  std::string error;
  const auto attempt = asobmshow::bms_search::createFindBmsDownloadAttempt(
      "package.zip", error);
  assert(attempt);
  cleanup.add(attempt->root);
  const auto downloadRoot = testDownloadRoot(*attempt);
  cleanup.add(downloadRoot.parent_path());
  writeText(attempt->archivePath, "archive");
  bool committed = false;
  asobmshow::bms_search::DownloadedArchiveWorkflowDependencies dependencies{
      .decideArchive =
          [](const std::filesystem::path &, const std::string &, bool,
             archive_file::PauseCallback) {
            return asobmshow::bms_search::DirectArchiveDecision{};
          },
      .extractArchive =
          [](const std::filesystem::path &,
             const std::filesystem::path &destination, std::string &,
             BmsSearchDownloadProgressCallback,
             asobmshow::bms_search::ArchiveExtractionCancelled) {
            writeText(destination / "chart.bms", "chart");
            return true;
          },
      .decideExtracted =
          [](const std::filesystem::path &, const std::string &,
             archive_file::PauseCallback, asobmshow::bms_search::ArchiveVerificationLimits) {
            return asobmshow::bms_search::ExtractedArchiveDecision{
                .disposition = asobmshow::bms_search::
                    ExtractedArchiveDisposition::Inconclusive,
                .foundBmsFile = true,
                .message = "Could not read extracted chart."};
          },
      .commitArtifact =
          [&committed](const BmsSearchPendingArtifact &, std::string &,
                       std::vector<std::filesystem::path> &) {
            committed = true;
            return true;
          }};
  std::atomic_bool cancelled = false;
  BmsSearchResult result;
  assert(!asobmshow::bms_search::processDownloadedArchive(
      workflowRequest(*attempt, downloadRoot), cancelled, nullptr, result,
      dependencies));
  assert(!committed);
  assert(result.status == BmsSearchResult::Status::DownloadFailed);
  assert(!result.pendingArtifact);
  assert(result.message == "Could not read extracted chart.");
}

void testExtractedDecisionMatchesSha256AndMd5() {
  CleanupPaths cleanup;
  std::string error;
  const auto attempt = asobmshow::bms_search::createFindBmsDownloadAttempt(
      "package.zip", error);
  assert(attempt);
  cleanup.add(attempt->root);
  const std::string chart = "#TITLE EXTRACTED\n#00111:01\n";
  const std::vector<unsigned char> bytes(chart.begin(), chart.end());
  writeText(attempt->extractedPath / "chart.bms", chart);

  const auto sha = asobmshow::bms_search::decideExtractedArchive(
      attempt->extractedPath, bms_parser::sha256(bytes));
  assert(sha.disposition ==
         asobmshow::bms_search::ExtractedArchiveDisposition::Match);
  assert(sha.foundBmsFile);
  const auto md5 = asobmshow::bms_search::decideExtractedArchive(
      attempt->extractedPath, bms_parser::md5(chart));
  assert(md5.disposition ==
         asobmshow::bms_search::ExtractedArchiveDisposition::Match);
}

void testExtractedDecisionDistinguishesMismatchAndInconclusive() {
  CleanupPaths cleanup;
  std::string error;
  const auto attempt = asobmshow::bms_search::createFindBmsDownloadAttempt(
      "package.zip", error);
  assert(attempt);
  cleanup.add(attempt->root);
  writeText(attempt->extractedPath / "chart.bms", "chart");

  const auto mismatch = asobmshow::bms_search::decideExtractedArchive(
      attempt->extractedPath, std::string(64, '0'));
  assert(mismatch.disposition ==
         asobmshow::bms_search::ExtractedArchiveDisposition::HashMismatch);
  const auto noHash = asobmshow::bms_search::decideExtractedArchive(
      attempt->extractedPath, "not-a-hash");
  assert(noHash.disposition ==
         asobmshow::bms_search::ExtractedArchiveDisposition::Match);
  assert(noHash.foundBmsFile);
  const auto missing = asobmshow::bms_search::decideExtractedArchive(
      attempt->root / "missing", std::string(64, '0'));
  assert(missing.disposition ==
         asobmshow::bms_search::ExtractedArchiveDisposition::Inconclusive);
}

void testPublicDownloadApiAcceptsOptions() {
  using FindMethod = BmsSearchResult (BmsSearchService::*)(
      const std::string &, const std::string &, const std::filesystem::path &,
      std::atomic_bool &, BmsSearchDownloadProgressCallback,
      const std::string &, const std::string &, BmsSearchDownloadOptions) const;
  static_assert(
      std::is_same_v<decltype(&BmsSearchService::findAndDownload), FindMethod>);
}

void testPendingMismatchCannotDismiss() {
  BmsSearchResult result;
  const auto downloading = findBmsDialogPolicy(true, result);
  assert(downloading.canDismiss && downloading.showBackgroundClose);
  assert(downloading.showCloseOrCancel);
  result.status = BmsSearchResult::Status::HashMismatch;
  result.pendingArtifact = BmsSearchPendingArtifact{};
  const auto pending = findBmsDialogPolicy(false, result);
  assert(!pending.canDismiss);
  assert(!pending.showCloseOrCancel);
  assert(!pending.showBackgroundClose);
  assert(pending.showPendingActions);
  assert(!pending.showNormalResultActions);

  const auto resolving = findBmsDialogPolicy(true, result);
  assert(!resolving.canDismiss);
  assert(!resolving.showCloseOrCancel);
  assert(!resolving.showBackgroundClose);
  assert(!resolving.showPendingActions);

  result.pendingArtifact.reset();
  const auto resolved = findBmsDialogPolicy(false, result);
  assert(resolved.canDismiss);
  assert(resolved.showCloseOrCancel);
  assert(!resolved.showBackgroundClose);
  assert(!resolved.showPendingActions);
}

void testDownloadFailureDetailPreservesCause() {
  BmsSearchResult result;
  result.status = BmsSearchResult::Status::DownloadFailed;
  result.message = "Could not install downloaded files: permission denied.";
  assert(findBmsDownloadFailureDetail(result) == result.message);

  result.message = "Download failed.";
  const auto rawDiagnostic = findBmsDownloadFailureMessage(result);
  i18n::setLanguage(i18n::Language::Korean);
  assert(rawDiagnostic.resolve() == "Download failed.");
  i18n::setLanguage(i18n::Language::English);
  result.message.clear();
  assert(findBmsDownloadFailureDetail(result) ==
         "Open the source or try again.");
}

void testExtractionProgressLocalizesWithoutChangingFilenames() {
  const std::string filename = "音楽/{filename}/Settings.wav";
  const std::string status = "Extracting " + filename;
  for (const auto language : {i18n::Language::English, i18n::Language::Korean,
                              i18n::Language::Japanese}) {
    i18n::setLanguage(language);
    const auto rendered = findBmsProgressDisplayText(status, 12, 40, true);
    assert(rendered.find(filename) != std::string::npos);
    if (language == i18n::Language::English) {
      assert(rendered == status);
    } else {
      assert(rendered != status);
      assert(rendered.find("Extracting ") == std::string::npos);
    }
    const std::string diagnostic = "Cannot read 音楽/Settings.wav";
    assert(findBmsProgressDisplayText(diagnostic, 12, 40, true) == diagnostic);
  }
  i18n::setLanguage(i18n::Language::English);
}

void testActualSourceProgressLocalizesWithoutChangingMetadata() {
  struct Expected { const char *raw; const char *korean; const char *japanese; };
  for (const auto &entry : {
           Expected{"Searching mirror {source} package source", "mirror {source} 패키지 소스 검색 중", "mirror {source}のパッケージソースを検索中"},
           Expected{"Preparing mirror {source} package download", "mirror {source} 패키지 다운로드 준비 중", "mirror {source}のパッケージのダウンロードを準備中"},
           Expected{"Inspecting downloaded archive", "다운로드한 아카이브 검사 중", "ダウンロードしたアーカイブを確認中"},
           Expected{"Validating archive contents", "아카이브 내용 검증 중", "アーカイブの内容を検証中"},
           Expected{"Saving downloaded archive", "다운로드한 아카이브 저장 중", "ダウンロードしたアーカイブを保存中"},
           Expected{"Unarchiving archive", "아카이브 압축 해제 중", "アーカイブを展開中"}}) {
    i18n::setLanguage(i18n::Language::English);
    const auto progress = findBmsProgressDisplayMessage(entry.raw, 0, 0, true);
    i18n::setLanguage(i18n::Language::Korean);
    assert(progress.resolve() == entry.korean);
    i18n::setLanguage(i18n::Language::Japanese);
    assert(progress.resolve() == entry.japanese);
  }
  const std::string diagnostic = "mirror: timeout (file {source}.zip)";
  assert(findBmsProgressDisplayText(diagnostic, 0, 0, true) == diagnostic);
  i18n::setLanguage(i18n::Language::English);
}

void testRunningDetailFollowsProgress() {
  i18n::setLanguage(i18n::Language::English);
  assert(findBmsRunningDetailMessage("").resolve() == "Searching GingerRush...");
  assert(findBmsRunningDetailMessage("Downloading archive").resolve() == "Downloading archive");
  assert(findBmsRunningDetailMessage("Extracting archive").resolve() == "Extracting archive");
  assert(findBmsRunningDetailMessage("Searching GingerRush package source").resolve() ==
         findBmsProgressDisplayText("Searching GingerRush package source", 0, 0, false));
}

void testFindBmsDownloadProgressDisplaysSizes() {
  assert(findBmsProgressDisplayText("Downloading archive", 19503513,
                                    46451917, true) ==
         "Downloading archive - 42% (18.6 MB / 44.3 MB)");
  assert(findBmsProgressDisplayText("Downloading archive", 12345678, 0,
                                    true) ==
         "Downloading archive (11.8 MB)");
  assert(findBmsProgressDisplayText("Extracting archive", 12345678,
                                    46451917, true) ==
         "Extracting archive");
}

} // namespace

#include "find_bms_extraction_fixture.h"
#include "find_bms_verification_fixture.h"
#include "find_bms_provider_fixture.h"

int main(int argc, char **argv) {
  if (argc == 2 && std::string(argv[1]) == "--verification-guard") {
    return testVerificationAllocationGuard();
  }
  if (argc == 2 && std::string(argv[1]) == "--verification") {
    return testRealVerification();
  }
  testRunningDetailFollowsProgress();
  testGingerRushOnlyLookupAndDownload();
  testGingerRushQueuedTransfer();
  testFullDownloadHistoryExplainsHowToMakeRoom();
  testExtractionLimitsAndCancellation();
#if ASOBMSHOW_HAS_LIBARCHIVE
  testUnknownSizeStreamIsBounded();
#endif
  testDownloadAttemptExtractionCleanup();
  testResolvedDownloadHandoffDoesNotStartSceneOwnedTransfer();
  testCancelledImportCleansUnpublishedCopy();
  testDurableDownloadImportsExistingFileWithoutTransport();
  testStorageNamesDistinguishSameNamedPackages();
  testStorageNamesPreserveLongAndCompoundExtensions();
  testPackageCandidateRespectsBuildArchiveSupport();
  testPackageUrlResolution();
  testPixelDrainPackageUsesDownloadApi();
  testPixelDrainPackageLeavesOtherUrlsUnchanged();
  testExtractedCommitMergesTransactionally();
#if !defined(_WIN32)
  testExtractedOverlayDoesNotFollowPreservedSymlinks();
#endif
  testExtractedCommitConflictCleansPrivateTransaction();
  testCancellationBeforePublicationPreservesDestination();
  testDeleteRemovesOnlyAttempt();
  testUnsafeStagingRootIsRefused();
  testCommitRestoresDestinationWhenSwapFails();
  testArchiveCommitAndResolution();
  testArchiveCommitRemovesExtractedAlternate();
  testExtractedCommitRemovesArchiveAlternate();
  testExtractedCommitRemovesSameKeyArchiveWithDifferentExtension();
  testCommitRemovesRenamedRepresentationsWithSameStorageId();
#if !defined(_WIN32)
  testAlternateCleanupFailureDoesNotFailCommit();
#endif
  testFailedResolutionRetainsPendingArtifact();
  testAlreadyMissingAttemptCanBeDeleted();
  testUnsafeArchiveNameAndDownloadRootAreRefused();
  testUnsafeAlternateDestinationIsRefused();
  testDirectArchiveSha256MatchStaysPacked();
  testDirectArchiveDisabledDoesNotInspect();
  testDirectArchiveMismatchIsConfirmed();
  testDirectArchiveIncompleteReadFallsBack();
  testSolidEmptyAndFailedListingsFallBack();
  testDirectArchiveMd5AndNoHashBehavior();
  testDirectArchiveNoHashUnreadableBmsFallsBack();
  testWorkflowStoragePolicyAndCommitBoundaries();
  testOptimizedDownloadDoesNotRestoreRetiredMedia();
  testWorkflowKeepsDirectArchiveWithoutExtraction();
  testWorkflowStagesDirectArchiveMismatch();
  testWorkflowCommitsFallbackExtractionMatch();
  testWorkflowStagesFallbackExtractionMismatch();
  testWorkflowKeepsMismatchDecisionWhenArchiveCleanupFails();
  testWorkflowRejectsInconclusiveExtractedValidation();
  testExtractedDecisionMatchesSha256AndMd5();
  testExtractedDecisionDistinguishesMismatchAndInconclusive();
  testPublicDownloadApiAcceptsOptions();
  testPendingMismatchCannotDismiss();
  testDownloadFailureDetailPreservesCause();
  testActualSourceProgressLocalizesWithoutChangingMetadata();
  testFindBmsDownloadProgressDisplaysSizes();
  testExtractionProgressLocalizesWithoutChangingFilenames();
  return 0;
}
