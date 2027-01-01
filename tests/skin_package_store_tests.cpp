#include "skin/SkinCommitCoordinator.h"
#include "skin/package/SkinPackageOperationService.h"
#include "skin/package/SkinPackageStore.h"
#include "skin/package/SkinPathPolicy.h"
#include "skin/package/SkinDirectoryRename.h"
#include "FileChecksum.h"
#include "support/ReadOnlyTreeCleanup.h"

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {

namespace fs = std::filesystem;
using namespace skin;

int failures = 0;

void expect(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
  }
}

bool hasDiagnostic(std::span<const SkinDiagnostic> diagnostics,
                   std::string_view code) {
  return std::ranges::any_of(diagnostics,
                             [&](const SkinDiagnostic &diagnostic) {
                               return diagnostic.code == code;
                             });
}

class TempDirectory {
public:
  TempDirectory() {
    static std::atomic_uint64_t serial{0};
    root_ = fs::canonical(fs::temp_directory_path()) /
            ("asobmashow-skin-store-" +
             std::to_string(
                 std::chrono::steady_clock::now().time_since_epoch().count()) +
             "-" + std::to_string(++serial));
    fs::create_directories(root_);
  }

  ~TempDirectory() {
    if (const auto error = ::test_support::removeReadOnlyTree(root_)) {
      expect(false, "package store fixture cleanup failed: " + error.message());
    }
  }

  const fs::path &root() const noexcept { return root_; }

private:
  fs::path root_;
};

void testDirectoryPublicationFallbackPreservesRecoveryStates() {
#if !defined(_WIN32)
  TempDirectory temporary;
  const auto &root = temporary.root();
  fs::create_directory(root / "source");
  std::ofstream(root / "source/payload") << "prepared package";
  const int parent = ::open(root.c_str(), O_RDONLY | O_DIRECTORY);
  const int source = ::openat(parent, "source", O_RDONLY | O_DIRECTORY);
  struct stat original{};
  expect(parent >= 0 && source >= 0 && ::fstat(source, &original) == 0,
         "retain prepared package identity");
  fs::create_directory(root / "existing");
  expect(skinRenameDirectoryUnderMutationLock(parent, "source", parent,
                                             "existing") != 0 &&
             fs::is_directory(root / "existing") &&
             fs::exists(root / "source/payload"),
         "fallback never replaces an existing empty directory");
  std::ofstream(root / "existing/sentinel") << "keep";
  expect(skinRenameDirectoryUnderMutationLock(parent, "source", parent,
                                             "existing") != 0 &&
             fs::exists(root / "existing/sentinel"),
         "fallback preserves populated destination");
  fs::create_directory_symlink(root / "existing", root / "linked");
  expect(skinRenameDirectoryUnderMutationLock(parent, "source", parent,
                                             "linked") != 0 &&
             fs::is_symlink(root / "linked"),
         "fallback refuses a destination symlink");
  expect(skinRenameDirectoryUnderMutationLock(parent, "source", source,
                                             "nested") != 0 &&
             !fs::exists(root / "source/nested"),
         "failed rename leaves the destination absent for journal recovery");
  expect(skinRenameDirectoryUnderMutationLock(parent, "source", parent,
                                             "published") == 0 &&
             !fs::exists(root / "source") &&
             fs::exists(root / "published/payload"),
         "fallback publishes the complete prepared tree");
  struct stat published{};
  expect(::fstatat(parent, "published", &published, AT_SYMLINK_NOFOLLOW) == 0 &&
             original.st_dev == published.st_dev &&
             original.st_ino == published.st_ino,
         "publication retains the original directory identity");
  ::close(source);
  ::close(parent);
#endif
}

SkinStorageRoots rootsBelow(const fs::path &root) {
  return {.visiblePackages = root / "Documents/Skins",
          .privateRevisions = root / "ApplicationSupport/revisions",
          .privateCatalog = root / "ApplicationSupport/catalog",
          .profileOverlays = root / "ApplicationSupport/overlays"};
}

void writeText(const fs::path &path, std::string_view contents) {
  fs::create_directories(path.parent_path());
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output << contents;
}

fs::path pathFromUtf8(std::string_view value) {
  std::u8string utf8;
  utf8.reserve(value.size());
  for (const unsigned char byte : value) {
    utf8.push_back(static_cast<char8_t>(byte));
  }
  return fs::path(utf8);
}

class SharedDeleteWriter {
public:
  explicit SharedDeleteWriter(const fs::path &path) {
#if defined(_WIN32)
    handle_ = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                          FILE_SHARE_READ | FILE_SHARE_WRITE |
                              FILE_SHARE_DELETE,
                          nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                          nullptr);
#else
    stream_.open(path, std::ios::in | std::ios::out);
#endif
  }

  ~SharedDeleteWriter() { close(); }

  bool isOpen() const noexcept {
#if defined(_WIN32)
    return handle_ != INVALID_HANDLE_VALUE;
#else
    return stream_.is_open();
#endif
  }

  bool overwrite(std::string_view bytes) {
#if defined(_WIN32)
    if (!isOpen() || SetFilePointer(handle_, 0, nullptr, FILE_BEGIN) ==
                         INVALID_SET_FILE_POINTER) {
      return false;
    }
    DWORD written = 0;
    return WriteFile(handle_, bytes.data(), static_cast<DWORD>(bytes.size()),
                     &written, nullptr) &&
           written == bytes.size() && FlushFileBuffers(handle_);
#else
    stream_.seekp(0);
    stream_ << bytes;
    stream_.flush();
    return stream_.good();
#endif
  }

  void close() noexcept {
#if defined(_WIN32)
    if (handle_ != INVALID_HANDLE_VALUE) {
      CloseHandle(handle_);
      handle_ = INVALID_HANDLE_VALUE;
    }
#else
    if (stream_.is_open()) {
      stream_.close();
    }
#endif
  }

private:
#if defined(_WIN32)
  HANDLE handle_ = INVALID_HANDLE_VALUE;
#else
  std::fstream stream_;
#endif
};

std::string readText(const fs::path &path) {
  std::ifstream input(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(input),
          std::istreambuf_iterator<char>()};
}

class NoAliases final : public SkinAliasDetector {
public:
  SkinRejectedLinkKind inspectNoFollow(const fs::path &) const override {
    return SkinRejectedLinkKind::None;
  }
};

class BlockingRecoveryObserver final : public SkinPackageStoreIoObserver {
public:
  void reached(SkinPackageStoreIoOperation operation,
               const fs::path &) const noexcept override {
    if (operation != SkinPackageStoreIoOperation::RecoveryPhysicalVerification) {
      return;
    }
    std::unique_lock lock(mutex_);
    entered_ = true;
    condition_.notify_all();
    condition_.wait(lock, [this] { return released_; });
  }

  bool waitUntilEntered(std::chrono::milliseconds timeout) const {
    std::unique_lock lock(mutex_);
    return condition_.wait_for(lock, timeout, [this] { return entered_; });
  }

  void release() const {
    std::scoped_lock lock(mutex_);
    released_ = true;
    condition_.notify_all();
  }

private:
  mutable std::mutex mutex_;
  mutable std::condition_variable condition_;
  mutable bool entered_ = false;
  mutable bool released_ = false;
};

class FakeProfileSnapshots final : public ISkinProfileSnapshotProvider {
public:
  std::optional<ProfileInventoryCommitFence> issueFence() {
    return makeInventoryCommitFence([this] { ++releaseCount; });
  }

  std::uint64_t beginSnapshotAllProfiles() override { return 1; }

  std::optional<AllSkinProfileSnapshotsResult>
  pollSnapshotAllProfiles(std::uint64_t) override {
    return AllSkinProfileSnapshotsResult{
        .complete = true,
        .inventory = ProfileInventorySnapshot{.inventoryGeneration = 1,
                                              .profiles = selectedProfiles}};
  }

  void cancelSnapshotAllProfiles(std::uint64_t) noexcept override {}

  std::optional<ProfileInventoryCommitFence>
  tryAcquireInventoryCommitFence(const ProfileInventorySnapshot &) override {
    if (beforeFence) {
      beforeFence();
    }
    if (rejectFence) {
      return std::nullopt;
    }
    return issueFence();
  }

  ProfileInventoryMutationBarrier beginInventoryMutation() override {
    throw std::logic_error("not used by catalog RED tests");
  }

  void finishInventoryMutation(
      ProfileInventoryMutationBarrier &&) noexcept override {}

  int releaseCount = 0;
  std::vector<VersionedSkinProfileSettings> selectedProfiles;
  bool rejectFence = false;
  std::function<void()> beforeFence;
};

class SelectableValidator final : public SkinEntryValidator {
public:
  SkinValidationResult validate(SkinRevisionReadView, const SkinEntryId &,
                                const EntryProfileSettings *desired,
                                std::stop_token) override {
    ++calls;
    if (beforeFirstValidation && calls == 1) {
      beforeFirstValidation();
    }
    const bool cancelNow =
        cancelled || (cancelConfigured && desired != nullptr);
    if (cancelNow || (rejectConfigured && desired != nullptr)) {
      return {.disposition = rejectConfigured
                                 ? SkinValidationDisposition::Invalid
                                 : SkinValidationDisposition::Selectable7Key,
              .cancelled = cancelNow};
    }
    if (disposition != SkinValidationDisposition::Selectable7Key) {
      return {.disposition = disposition,
              .diagnostics = {{.code = "invalid_edit", .message = "invalid file"}}};
    }
    SkinEntryMetadataSnapshot metadata;
    metadata.displayName = "Synthetic Play";
    metadata.author = "AsoBMaShow tests";
    metadata.skinType = skinType;
    metadata.authoredWidth = 1280;
    metadata.authoredHeight = 720;
    if (authoredOrder) {
      metadata.categories.push_back({.name = "Order", .items = {"Z", "A"}});
      metadata.files.push_back({.name = "Art", .pattern = "art/*",
                                .choices = {"Z.png", "A.png", "Random"}});
      metadata.files.push_back({.name = "Large", .pattern = "large/*"});
      for (int i = 0; i < 256; ++i) {
        metadata.files.back().choices.push_back(std::to_string(i) + ".png");
      }
      metadata.files.back().choices.push_back("Random");
    }
    for (std::size_t index = 0; index < metadataDeclarations; ++index) {
      metadata.categories.push_back(SkinCatalogCategoryDeclaration{
          .name = "category-" + std::to_string(index)});
    }
    const EntryProfileSettings &reportedSettings =
        desired != nullptr && configuredReconciledSettings
            ? *configuredReconciledSettings
            : (desired && echoDesired ? *desired : reconciledSettings);
    const std::optional<std::string> &digestOverride =
        desired != nullptr && useConfiguredDigestOverride
            ? configuredReportedDigestOverride
            : reportedDigestOverride;
    const std::string digest =
        digestOverride.value_or(skinConfigurationDigest(reportedSettings));
    return {.disposition = SkinValidationDisposition::Selectable7Key,
            .reconciledSettings = reportedSettings,
            .metadata = std::move(metadata),
            .configurationDigest = digest};
  }

  void setConfigurationVariant(int value) {
    reconciledSettings.options.insert_or_assign("Fixture Variant", value);
    reportedDigestOverride.reset();
  }

  [[nodiscard]] std::string currentConfigurationDigest() const {
    return skinConfigurationDigest(reconciledSettings);
  }

  SkinValidationDisposition disposition =
      SkinValidationDisposition::Selectable7Key;
  EntryProfileSettings reconciledSettings;
  std::optional<std::string> reportedDigestOverride;
  std::optional<EntryProfileSettings> configuredReconciledSettings;
  bool useConfiguredDigestOverride = false;
  std::optional<std::string> configuredReportedDigestOverride;
  bool rejectConfigured = false;
  bool cancelled = false;
  bool cancelConfigured = false;
  std::size_t metadataDeclarations = 0;
  bool authoredOrder = false;
  bool echoDesired = false;
  int skinType = 0;
  int calls = 0;
  std::function<void()> beforeFirstValidation;
};

class FormatAdmissionValidator final : public SkinEntryValidator {
public:
  SkinValidationResult validate(SkinRevisionReadView, const SkinEntryId &entry,
                                const EntryProfileSettings *,
                                std::stop_token) override {
    validatedPaths.push_back(entry.packageRelativePath);
    int skinType = 0;
    if (entry.packageRelativePath == "config/settings.json") {
      skinType = -1;
    } else if (entry.packageRelativePath == "select/select.lr2skin") {
      skinType = 5;
    }
    SkinEntryMetadataSnapshot metadata{
        .displayName = entry.packageRelativePath,
        .author = "format fixture",
        .skinType = skinType,
        .authoredWidth = 640,
        .authoredHeight = 480};
    if (metadata.skinType != 0) {
      return {.disposition = SkinValidationDisposition::UnavailableType,
              .metadata = std::move(metadata)};
    }
    EntryProfileSettings reconciled;
    return {.disposition = SkinValidationDisposition::SelectableGameplay,
            .reconciledSettings = reconciled,
            .metadata = std::move(metadata),
            .configurationDigest = skinConfigurationDigest(reconciled)};
  }

  std::vector<std::string> validatedPaths;
};

class OneShotThrowingObserver final : public SkinImportIoObserver {
public:
  explicit OneShotThrowingObserver(std::function<void()> beforeThrow = {})
      : beforeThrow_(std::move(beforeThrow)) {}

  void reached(SkinImportIoOperation operation,
               const fs::path &) const override {
    if (operation == SkinImportIoOperation::BeforeVisiblePublication &&
        throwsRemaining.fetch_sub(1) > 0) {
      if (beforeThrow_) {
        beforeThrow_();
      }
      throw std::runtime_error("injected visible publication failure");
    }
  }

private:
  std::function<void()> beforeThrow_;
  mutable std::atomic_int throwsRemaining{1};
};

class RemovalMutationObserver final : public SkinPackageStoreIoObserver {
public:
  explicit RemovalMutationObserver(std::function<void(const fs::path &)> mutate)
      : mutate_(std::move(mutate)) {}

  void reached(SkinPackageStoreIoOperation operation,
               const fs::path &path) const noexcept override {
    if (operation != SkinPackageStoreIoOperation::RemovalVisibleRetained) {
      return;
    }
    try {
      mutate_(path);
    } catch (...) {
    }
  }

private:
  std::function<void(const fs::path &)> mutate_;
};

class FakeProfileOwner final : public ISkinProfileSettingsOwner {
public:
  explicit FakeProfileOwner(VersionedSkinProfileSettings initial)
      : current(std::move(initial)) {}

  VersionedSkinProfileSettings snapshot(const SkinProfileId &, PresentationOrientation orientation = PresentationOrientation::Landscape) const override {
    expect(orientation == current.orientation, "activation reads its originating orientation");
    return current;
  }

  using ISkinProfileSettingsOwner::beginCommit;
  SkinProfileCommitResult beginCommit(const SkinProfileId &, PresentationOrientation orientation,
                                      std::uint64_t expectedGeneration,
                                      SkinProfileSettings candidate) override {
    expect(orientation == current.orientation, "activation commits its originating orientation");
    if (throwBegin) {
      throw std::runtime_error("injected owner begin failure");
    }
    if (expectedGeneration != current.generation) {
      return {.status = SkinProfileCommitResult::Status::GenerationChanged,
              .generationChanged = true,
              .snapshot = current};
    }
    pending = std::move(candidate);
    return {.status = SkinProfileCommitResult::Status::Pending, .ticket = 77};
  }

  SkinProfileCommitResult pollCommit(std::uint64_t ticket) override {
    expect(ticket == 77, "store polls the exact retained owner ticket");
    if (throwPollOnce) {
      throwPollOnce = false;
      throw std::runtime_error("injected owner poll failure");
    }
    if (terminalStatus == SkinProfileCommitResult::Status::GenerationChanged) {
      return {.status = SkinProfileCommitResult::Status::GenerationChanged,
              .ticket = ticket,
              .generationChanged = true,
              .snapshot = current};
    }
    if (terminalStatus == SkinProfileCommitResult::Status::RetryableFailure) {
      return {.status = SkinProfileCommitResult::Status::RetryableFailure,
              .ticket = ticket,
              .failure = SkinDiagnostic{.code = "injected_retry",
                                        .message = "retry profile save",
                                        .severity = DiagnosticSeverity::Error}};
    }
    if (!persisted) {
      return {.status = SkinProfileCommitResult::Status::Pending,
              .ticket = ticket};
    }
    if (pending) {
      current.settings = std::move(*pending);
      pending.reset();
      ++current.generation;
    }
    return {.status = SkinProfileCommitResult::Status::Persisted,
            .ticket = ticket,
            .snapshot = current};
  }

  void acknowledgeCommit(std::uint64_t ticket) noexcept override {
    if (ticket == 77) {
      ++acknowledgements;
    }
  }

  VersionedSkinProfileSettings current;
  std::optional<SkinProfileSettings> pending;
  bool persisted = false;
  bool throwBegin = false;
  bool throwPollOnce = false;
  SkinProfileCommitResult::Status terminalStatus =
      SkinProfileCommitResult::Status::Pending;
  int acknowledgements = 0;
};

constexpr std::string_view kOldTreeDigest =
    "e2a1d82523f74a9ac8c8a500848fb173055c60d2430b3a8d0f67d6a6e0052ee1";
constexpr std::string_view kNewTreeDigest =
    "9ec86e2e753614c8b0667f1aa0a67784c1a97337eb348c3984f5fd492abd9fd5";
constexpr std::string_view kUnreferencedTreeDigest =
    "d07465eeb4d8f2ef47c8c17cfaa7cbae798ac9a246dd0230e5b5503dfbc65647";
constexpr std::string_view kOldCatalogDigest =
    "49deb5306b817e688d1085a9f56ac2461664b7650e5673294619882ecd700510";
constexpr std::string_view kNewCatalogDigest =
    "db1cdde7ff9115aa0c8aa1b8d7d539375cc88aa29556c43bc9683f7517af7e7b";

std::string catalogDocument(std::uint64_t generation,
                            std::string_view revisionDigest) {
  return "{\"schemaVersion\":1,\"catalogGeneration\":" +
         std::to_string(generation) +
         ",\"sourceGeneration\":" + std::to_string(generation) +
         ",\"packages\":[{\"directoryName\":\"FixtureSkin\","
         "\"collisionKey\":\"fixtureskin\"}],\"entries\":[{\"entry\":{"
         "\"package\":{\"directoryName\":\"FixtureSkin\","
         "\"collisionKey\":\"fixtureskin\"},\"packageRelativePath\":"
         "\"play/play7.luaskin\",\"collisionKey\":"
         "\"fixtureskin/play/play7.luaskin\"},\"revisionDigest\":\"" +
         std::string(revisionDigest) +
         "\",\"validation\":\"selectable7Key\","
         "\"validatedConfigurationDigests\":[]}]}\n";
}

std::string journalDocument(std::string_view phase) {
  return "{\"schemaVersion\":1,\"operation\":\"replace-package\","
         "\"operationId\":\"op-17\",\"phase\":\"" +
         std::string(phase) +
         "\",\"package\":{\"directoryName\":\"FixtureSkin\","
         "\"collisionKey\":\"fixtureskin\"},\"visible\":{"
         "\"destinationDirectory\":\"FixtureSkin\","
         "\"stagingToken\":\"import-op-17\","
         "\"backupToken\":\"op-17\",\"oldPresent\":true,"
         "\"oldTreeDigest\":\"" +
         std::string(kOldTreeDigest) + "\",\"newTreeDigest\":\"" +
         std::string(kNewTreeDigest) + "\"},\"revision\":{\"oldDigest\":\"" +
         std::string(kOldTreeDigest) + "\",\"newDigest\":\"" +
         std::string(kNewTreeDigest) +
         "\",\"stagingToken\":\"revision-op-17\"},\"catalog\":{"
         "\"fileName\":\"catalog.json\","
         "\"stagingToken\":\"op-17-new.json\","
         "\"backupToken\":\"op-17-old.json\",\"oldGeneration\":7,"
         "\"newGeneration\":8,\"oldSourceGeneration\":7,"
         "\"newSourceGeneration\":8,\"oldSnapshotDigest\":\"" +
         std::string(kOldCatalogDigest) + "\",\"newSnapshotDigest\":\"" +
         std::string(kNewCatalogDigest) + "\"}}\n";
}

std::string emptyCatalogDocument(std::uint64_t generation = 7) {
  return "{\"schemaVersion\":1,\"catalogGeneration\":" +
         std::to_string(generation) +
         ",\"sourceGeneration\":" + std::to_string(generation) +
         ",\"packages\":[],\"entries\":[]}\n";
}

std::string removalJournalDocument(std::string_view oldCatalogDigest,
                                   std::string_view newCatalogDigest) {
  return "{\"schemaVersion\":1,\"operation\":\"remove-package\","
         "\"operationId\":\"remove-17\",\"package\":{"
         "\"directoryName\":\"FixtureSkin\",\"collisionKey\":"
         "\"fixtureskin\"},\"retainedToken\":\"remove-17\","
         "\"oldTreeDigest\":\"" +
         std::string(kOldTreeDigest) +
         "\",\"catalog\":{\"stagingToken\":\"remove-17-new.json\","
         "\"backupToken\":\"remove-17-old.json\",\"oldGeneration\":7,"
         "\"newGeneration\":8,\"oldSourceGeneration\":7,"
         "\"newSourceGeneration\":8,\"oldSnapshotDigest\":\"" +
         std::string(oldCatalogDigest) + "\",\"newSnapshotDigest\":\"" +
         std::string(newCatalogDigest) + "\"}}\n";
}

std::string createJournalDocument(std::string_view phase,
                                  std::string_view oldCatalogDigest) {
  return "{\"schemaVersion\":1,\"operation\":\"replace-package\","
         "\"operationId\":\"create-17\",\"phase\":\"" +
         std::string(phase) +
         "\",\"package\":{\"directoryName\":\"FixtureSkin\","
         "\"collisionKey\":\"fixtureskin\"},\"visible\":{"
         "\"destinationDirectory\":\"FixtureSkin\","
         "\"stagingToken\":\"import-create-17\","
         "\"backupToken\":\"create-17\",\"oldPresent\":false,"
         "\"newTreeDigest\":\"" +
         std::string(kNewTreeDigest) + "\"},\"revision\":{\"newDigest\":\"" +
         std::string(kNewTreeDigest) +
         "\",\"stagingToken\":\"revision-create-17\"},\"catalog\":{"
         "\"fileName\":\"catalog.json\","
         "\"stagingToken\":\"create-17-new.json\","
         "\"backupToken\":\"create-17-old.json\",\"oldGeneration\":7,"
         "\"newGeneration\":8,\"oldSourceGeneration\":7,"
         "\"newSourceGeneration\":8,\"oldSnapshotDigest\":\"" +
         std::string(oldCatalogDigest) + "\",\"newSnapshotDigest\":\"" +
         std::string(kNewCatalogDigest) + "\"}}\n";
}

void writeOldTree(const fs::path &root) {
  writeText(root / "old-only.txt", "old");
  writeText(root / "play/play7.luaskin",
            "return { type = 0, generation = 'old' }");
}

void writeNewTree(const fs::path &root) {
  writeText(root / "new-only.txt", "new");
  writeText(root / "play/play7.luaskin",
            "return { type = 0, generation = 'new' }");
}

void writeUnreferencedTree(const fs::path &root) {
  writeText(root / "unreferenced.txt", "keep");
}

bool treeIsOld(const fs::path &root) {
  return readText(root / "old-only.txt") == "old" &&
         readText(root / "play/play7.luaskin") ==
             "return { type = 0, generation = 'old' }" &&
         !fs::exists(root / "new-only.txt");
}

bool treeIsNew(const fs::path &root) {
  return readText(root / "new-only.txt") == "new" &&
         readText(root / "play/play7.luaskin") ==
             "return { type = 0, generation = 'new' }" &&
         !fs::exists(root / "old-only.txt");
}

void freezeRevisionTree(const fs::path &root) {
  constexpr fs::perms writes =
      fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write;
  std::error_code error;
  for (fs::recursive_directory_iterator iterator(root, error), end;
       !error && iterator != end; ++iterator) {
    fs::permissions(iterator->path(), writes, fs::perm_options::remove, error);
  }
  expect(!error, "revision fixture descendants become immutable");
  error.clear();
  fs::permissions(root, writes, fs::perm_options::remove, error);
  expect(!error, "revision fixture root becomes immutable");
}

bool snapshotIsExactly(const SkinPackageCatalogSnapshot &snapshot,
                       std::uint64_t generation,
                       std::string_view revisionDigest) {
  return snapshot.catalogGeneration == generation &&
         snapshot.sourceGeneration == generation &&
         snapshot.packages.size() == 1 &&
         snapshot.packages.front().directoryName == "FixtureSkin" &&
         snapshot.packages.front().collisionKey == "fixtureskin" &&
         snapshot.entries.size() == 1 &&
         snapshot.entries.front().entry.packageRelativePath ==
             "play/play7.luaskin" &&
         snapshot.entries.front().revisionDigest == revisionDigest;
}

void testRecoveryFixtureDigestsBindPhysicalBytes() {
  expect(file_checksum::sha256(catalogDocument(7, kOldTreeDigest)) ==
             kOldCatalogDigest,
         "old catalog fixture digest binds its exact bytes");
  expect(file_checksum::sha256(catalogDocument(8, kNewTreeDigest)) ==
             kNewCatalogDigest,
         "new catalog fixture digest binds its exact bytes");

  TempDirectory temp;
  const SkinStorageRoots roots = rootsBelow(temp.root());
  const auto package = normalizePackageId("FixtureSkin");
  expect(package.package.has_value(), "recovery fixture package ID is valid");
  if (!package.package) {
    return;
  }
  const fs::path oldSource = temp.root() / "digest-old";
  const fs::path newSource = temp.root() / "digest-new";
  const fs::path unreferencedSource = temp.root() / "digest-unreferenced";
  writeOldTree(oldSource);
  writeNewTree(newSource);
  writeUnreferencedTree(unreferencedSource);
  NoAliases aliases;
  SkinTreeSnapshotter snapshotter(roots, aliases);
  auto oldSnapshot = snapshotter.snapshot(oldSource, *package.package, {}, {});
  auto newSnapshot = snapshotter.snapshot(newSource, *package.package, {}, {});
  auto unreferencedSnapshot =
      snapshotter.snapshot(unreferencedSource, *package.package, {}, {});
  expect(oldSnapshot.prepared.has_value() &&
             oldSnapshot.prepared->revision().lowercaseSha256 == kOldTreeDigest,
         "old tree fixture digest binds its exact files");
  expect(newSnapshot.prepared.has_value() &&
             newSnapshot.prepared->revision().lowercaseSha256 == kNewTreeDigest,
         "new tree fixture digest binds its exact files");
  expect(unreferencedSnapshot.prepared.has_value() &&
             unreferencedSnapshot.prepared->revision().lowercaseSha256 ==
                 kUnreferencedTreeDigest,
         "unreferenced tree fixture digest binds its exact files");
}

void testFakeProviderFenceReleasesExactlyOnce() {
  FakeProfileSnapshots provider;
  {
    auto fence = provider.issueFence();
    expect(fence.has_value(), "fake provider can issue a real commit fence");
    auto moved = std::move(*fence);
    (void)moved;
  }
  expect(provider.releaseCount == 1,
         "a moved fake-provider commit fence releases exactly once");
}

void testCatalogJournalReplayAtEveryDurabilityBoundary() {
  enum class RequiredGeneration { Old, New };
  struct Boundary {
    std::string_view phase;
    bool oldVisible;
    bool oldBackup;
    bool newVisible;
    bool newVisibleStaging;
    bool newRevision;
    bool newRevisionStaging;
    bool newCatalog;
    bool corruptNewRevision;
    RequiredGeneration required;
  };
  constexpr Boundary boundaries[] = {
      // A rename without its parent fsync is modeled as lost after restart.
      {"intent-written", true, false, false, true, false, true, false, false,
       RequiredGeneration::Old},
      {"intent-parent-synced", true, false, false, true, false, true, false,
       false, RequiredGeneration::Old},
      {"visible-backup-renamed", true, false, false, true, false, true, false,
       false, RequiredGeneration::Old},
      {"visible-backup-parent-synced", false, true, false, true, false, true,
       false, false, RequiredGeneration::Old},
      {"visible-published", false, true, false, true, false, true, false, false,
       RequiredGeneration::Old},
      {"visible-parent-synced", false, true, true, false, false, true, false,
       false, RequiredGeneration::Old},
      {"revision-published", false, true, true, false, false, true, false,
       false, RequiredGeneration::Old},
      {"revision-parent-synced", false, true, true, false, true, false, false,
       false, RequiredGeneration::New},
      {"catalog-published", false, true, true, false, true, false, false, false,
       RequiredGeneration::New},
      {"catalog-parent-synced", false, true, true, false, true, false, true,
       false, RequiredGeneration::New},
      // Identical advisory phases with different physical revision states
      // prove replay is driven by verified trees rather than phase alone.
      {"revision-published", false, true, true, false, true, false, false,
       false, RequiredGeneration::New},
      {"revision-parent-synced", false, true, true, false, true, false, false,
       true, RequiredGeneration::Old},
  };

  for (const Boundary &boundary : boundaries) {
    TempDirectory temp;
    const SkinStorageRoots roots = rootsBelow(temp.root());
    const fs::path visible = roots.visiblePackages / "FixtureSkin";
    const fs::path visibleStaging =
        roots.visiblePackages / "import-op-17";
    const fs::path visibleBackup =
        roots.visiblePackages.parent_path() /
        ".skin-publication-backups/op-17/FixtureSkin";
    const fs::path oldRevision =
        roots.privateRevisions / std::string(kOldTreeDigest);
    const fs::path newRevision =
        roots.privateRevisions / std::string(kNewTreeDigest);
    const fs::path unreferencedRevision =
        roots.privateRevisions / std::string(kUnreferencedTreeDigest);
    const fs::path newRevisionStaging =
        roots.privateRevisions / ".staging/revision-op-17";
    const fs::path catalogFile = roots.privateCatalog / "catalog.json";
    const fs::path catalogStaging =
        roots.privateCatalog / ".publication-staging/op-17-new.json";
    const fs::path catalogBackup =
        roots.privateCatalog / ".publication-backups/op-17-old.json";
    const fs::path journalFile =
        roots.privateCatalog / "publication-journal.json";

    if (boundary.oldVisible) {
      writeOldTree(visible);
    }
    if (boundary.oldBackup) {
      writeOldTree(visibleBackup);
    }
    if (boundary.newVisible) {
      writeNewTree(visible);
    }
    if (boundary.newVisibleStaging) {
      writeNewTree(visibleStaging);
    }
    writeOldTree(oldRevision);
    freezeRevisionTree(oldRevision);
    writeUnreferencedTree(unreferencedRevision);
    freezeRevisionTree(unreferencedRevision);
    if (boundary.newRevision) {
      writeNewTree(newRevision);
      if (boundary.corruptNewRevision) {
        writeText(newRevision / "play/play7.luaskin", "corrupt");
      }
      freezeRevisionTree(newRevision);
    }
    if (boundary.newRevisionStaging) {
      writeNewTree(newRevisionStaging);
      freezeRevisionTree(newRevisionStaging);
    }
    writeText(catalogFile, boundary.newCatalog
                               ? catalogDocument(8, kNewTreeDigest)
                               : catalogDocument(7, kOldTreeDigest));
    if (!boundary.newCatalog) {
      writeText(catalogStaging, catalogDocument(8, kNewTreeDigest));
    } else {
      writeText(catalogBackup, catalogDocument(7, kOldTreeDigest));
    }
    const std::string journal = journalDocument(boundary.phase);
    expect(journal.find(temp.root().string()) == std::string::npos,
           "publication journal owns typed identities, never host paths");
    writeText(journalFile, journal);

    SkinPackageCatalog catalog(roots.privateCatalog);
    FakeProfileSnapshots profiles;
    NoAliases aliases;
    SkinPackageStore store(roots, catalog, aliases, profiles);
    const auto recovery = store.recoverBeforeServiceStart();
    if (recovery.disposition != SkinRecoveryDisposition::Recovered) {
      for (const auto &diagnostic : recovery.diagnostics) {
        std::cerr << "  recovery diagnostic " << diagnostic.code << ": "
                  << diagnostic.message << '\n';
      }
    }
    expect(recovery.disposition == SkinRecoveryDisposition::Recovered,
           "the exclusive pre-service recovery call completes");
    const auto recovered = catalog.snapshot();
    const bool expectNew = boundary.required == RequiredGeneration::New;
    expect(expectNew ? snapshotIsExactly(*recovered, 8, kNewTreeDigest)
                     : snapshotIsExactly(*recovered, 7, kOldTreeDigest),
           std::string("journal recovery selects the physically complete ") +
               (expectNew ? "new" : "old") + " generation after " +
               std::string(boundary.phase));
    expect(expectNew ? treeIsNew(visible) : treeIsOld(visible),
           "recovery repairs the visible tree to the selected generation");
    expect(expectNew ? treeIsNew(newRevision) : treeIsOld(oldRevision),
           "recovery retains a digest-matched revision for the selection");
    if (boundary.corruptNewRevision) {
      expect(!fs::exists(newRevision),
             "recovery removes or quarantines the journal-owned corrupt final "
             "revision");
    }
    expect(fs::exists(unreferencedRevision) &&
               readText(unreferencedRevision / "unreferenced.txt") == "keep",
           "recovery preserves a valid revision not owned by the journal");
    expect(readText(catalogFile) == (expectNew
                                         ? catalogDocument(8, kNewTreeDigest)
                                         : catalogDocument(7, kOldTreeDigest)),
           "recovery repairs catalog metadata to the selected generation");
    expect(!fs::exists(visibleStaging) && !fs::exists(visibleBackup) &&
               !fs::exists(newRevisionStaging) && !fs::exists(catalogStaging) &&
               !fs::exists(catalogBackup) && !fs::exists(journalFile),
           "recovery cleans journal-owned staging and backup capabilities");
  }
}

void testCreateJournalRestoresAbsenceOrCompleteNewPackage() {
  struct Boundary {
    bool visibleNew;
    bool stagedNew;
    bool revisionNew;
    bool catalogNew;
    bool expectNew;
  };
  constexpr Boundary boundaries[] = {
      {false, true, false, false, false},
      {true, false, false, false, false},
      {true, false, true, false, true},
      {true, false, true, true, true},
  };
  const std::string oldCatalog = emptyCatalogDocument();
  const std::string oldCatalogDigest = file_checksum::sha256(oldCatalog);
  for (const Boundary &boundary : boundaries) {
    TempDirectory temp;
    const SkinStorageRoots roots = rootsBelow(temp.root());
    const fs::path visible = roots.visiblePackages / "FixtureSkin";
    const fs::path visibleStaging =
        roots.visiblePackages / "import-create-17";
    const fs::path newRevision =
        roots.privateRevisions / std::string(kNewTreeDigest);
    const fs::path catalogFile = roots.privateCatalog / "catalog.json";
    const fs::path catalogStaging =
        roots.privateCatalog / ".publication-staging/create-17-new.json";
    const fs::path catalogBackup =
        roots.privateCatalog / ".publication-backups/create-17-old.json";
    if (boundary.visibleNew) {
      writeNewTree(visible);
    }
    if (boundary.stagedNew) {
      writeNewTree(visibleStaging);
    }
    if (boundary.revisionNew) {
      writeNewTree(newRevision);
      freezeRevisionTree(newRevision);
    }
    writeText(catalogFile, boundary.catalogNew
                               ? catalogDocument(8, kNewTreeDigest)
                               : oldCatalog);
    if (boundary.catalogNew) {
      writeText(catalogBackup, oldCatalog);
    } else {
      writeText(catalogStaging, catalogDocument(8, kNewTreeDigest));
    }
    writeText(roots.privateCatalog / "publication-journal.json",
              createJournalDocument("fixture", oldCatalogDigest));

    SkinPackageCatalog catalog(roots.privateCatalog);
    FakeProfileSnapshots profiles;
    NoAliases aliases;
    SkinPackageStore store(roots, catalog, aliases, profiles);
    const auto recovered = store.recoverBeforeServiceStart();
    expect(recovered.disposition == SkinRecoveryDisposition::Recovered,
           "create recovery completes from a physical generation");
    expect(boundary.expectNew ? treeIsNew(visible) : !fs::exists(visible),
           "create recovery selects complete new or restores old absence");
    expect(boundary.expectNew
               ? snapshotIsExactly(*catalog.snapshot(), 8, kNewTreeDigest)
               : catalog.snapshot()->packages.empty(),
           "create recovery restores the matching catalog generation");
  }
}

void testCorruptNewCatalogFallsBackToCompleteOldGeneration() {
  TempDirectory temp;
  const SkinStorageRoots roots = rootsBelow(temp.root());
  const fs::path visible = roots.visiblePackages / "FixtureSkin";
  const fs::path backup = roots.visiblePackages.parent_path() /
                          ".skin-publication-backups/op-17/FixtureSkin";
  const fs::path oldRevision =
      roots.privateRevisions / std::string(kOldTreeDigest);
  const fs::path newRevision =
      roots.privateRevisions / std::string(kNewTreeDigest);
  writeNewTree(visible);
  writeOldTree(backup);
  writeOldTree(oldRevision);
  writeNewTree(newRevision);
  freezeRevisionTree(oldRevision);
  freezeRevisionTree(newRevision);
  writeText(roots.privateCatalog / "catalog.json",
            catalogDocument(7, kOldTreeDigest));
  writeText(roots.privateCatalog / ".publication-staging/op-17-new.json",
            "corrupt");
  writeText(roots.privateCatalog / "publication-journal.json",
            journalDocument("revision-parent-synced"));

  SkinPackageCatalog catalog(roots.privateCatalog);
  FakeProfileSnapshots profiles;
  NoAliases aliases;
  SkinPackageStore store(roots, catalog, aliases, profiles);
  const auto recovered = store.recoverBeforeServiceStart();
  expect(recovered.disposition == SkinRecoveryDisposition::Recovered,
         "corrupt new catalog falls back to the complete old generation");
  expect(treeIsOld(visible),
         "corrupt new catalog rollback restores the old visible tree");
  expect(snapshotIsExactly(*catalog.snapshot(), 7, kOldTreeDigest),
         "corrupt new catalog rollback retains old catalog identity");
}

void testRecoveryRejectsRepeatedBootstrapOwnership() {
  TempDirectory temp;
  const SkinStorageRoots roots = rootsBelow(temp.root());
  SkinPackageCatalog catalog(roots.privateCatalog);
  FakeProfileSnapshots profiles;
  NoAliases aliases;
  SkinPackageStore store(roots, catalog, aliases, profiles);

  const auto first = store.recoverBeforeServiceStart();
  const fs::path lateJournal =
      roots.privateCatalog / "publication-journal.json";
  writeText(lateJournal, "must-not-be-replayed");
  const auto repeated = store.recoverBeforeServiceStart();
  expect(first.disposition == SkinRecoveryDisposition::Recovered,
         "the first bootstrap caller exclusively owns recovery");
  expect(repeated.disposition == SkinRecoveryDisposition::AlreadyRecovered,
         "a repeated bootstrap call is reported without replaying recovery");
  expect(readText(lateJournal) == "must-not-be-replayed",
         "a repeated bootstrap call performs no filesystem replay");
}

void testRecoveryRejectsOverlappingBootstrapOwnership() {
  TempDirectory temp;
  const SkinStorageRoots roots = rootsBelow(temp.root());
  const fs::path visible = roots.visiblePackages / "FixtureSkin";
  const fs::path visibleStaging = roots.visiblePackages / "import-op-17";
  const fs::path oldRevision =
      roots.privateRevisions / std::string(kOldTreeDigest);
  const fs::path newRevisionStaging =
      roots.privateRevisions / ".staging/revision-op-17";
  const fs::path catalogFile = roots.privateCatalog / "catalog.json";
  const fs::path catalogStaging =
      roots.privateCatalog / ".publication-staging/op-17-new.json";
  const fs::path journalFile =
      roots.privateCatalog / "publication-journal.json";
  writeOldTree(visible);
  writeNewTree(visibleStaging);
  writeOldTree(oldRevision);
  freezeRevisionTree(oldRevision);
  writeNewTree(newRevisionStaging);
  writeText(catalogFile, catalogDocument(7, kOldTreeDigest));
  writeText(catalogStaging, catalogDocument(8, kNewTreeDigest));
  const std::string journal = journalDocument("intent-written");
  writeText(journalFile, journal);

  SkinPackageCatalog catalog(roots.privateCatalog);
  FakeProfileSnapshots profiles;
  NoAliases aliases;
  const auto observer = std::make_shared<BlockingRecoveryObserver>();
  SkinPackageStore store(roots, catalog, aliases, profiles, observer);
  auto owner = std::async(std::launch::async, [&store] {
    return store.recoverBeforeServiceStart();
  });
  const bool ownerReachedPhysicalInspection =
      observer->waitUntilEntered(std::chrono::seconds(1));
  auto overlapping = std::async(std::launch::async, [&store] {
    return store.recoverBeforeServiceStart();
  });
  const bool overlapReturnedWhileOwnerBlocked =
      overlapping.wait_for(std::chrono::milliseconds(250)) ==
      std::future_status::ready;
  const bool journalUnchangedWhileOwnerBlocked =
      readText(journalFile) == journal;
  observer->release();
  const auto ownerResult = owner.get();
  const auto overlappingResult = overlapping.get();

  expect(ownerReachedPhysicalInspection,
         "the first recovery call remains in physical verification");
  expect(overlapReturnedWhileOwnerBlocked,
         "an overlapping recovery call is rejected without waiting");
  expect(ownerResult.disposition == SkinRecoveryDisposition::Recovered,
         "the exclusive recovery owner completes after inspection resumes");
  expect(overlappingResult.disposition ==
             SkinRecoveryDisposition::ConcurrentCallRejected,
         "an overlapping caller receives the typed rejection");
  expect(journalUnchangedWhileOwnerBlocked,
         "an overlapping caller performs no filesystem replay");
}

void testMalformedAndOversizedCatalogFailBootstrap() {
  TempDirectory temp;
  const SkinStorageRoots roots = rootsBelow(temp.root());
  const fs::path path = roots.privateCatalog / "catalog.json";
  writeText(roots.privateCatalog / "catalog.json.bak", emptyCatalogDocument());
  const auto expectRejected = [&](std::string_view message) {
    SkinPackageCatalog catalog(roots.privateCatalog);
    FakeProfileSnapshots profiles;
    NoAliases aliases;
    SkinPackageStore store(roots, catalog, aliases, profiles);
    const auto recovered = store.recoverBeforeServiceStart();
    expect(recovered.disposition == SkinRecoveryDisposition::Failed, message);
    expect(catalog.snapshot()->catalogGeneration == 0 &&
               catalog.snapshot()->packages.empty(),
           "failed catalog bootstrap never exposes backup/default as durable "
           "metadata");
  };
  writeText(path, "{");
  expectRejected("malformed catalog fails closed during bootstrap");
  fs::resize_file(path, 32ULL * 1024 * 1024 + 1);
  expectRejected("oversized catalog fails closed during bootstrap");
  writeText(path, emptyCatalogDocument() + '\0' + "{}");
  expectRejected("a NUL cannot hide trailing catalog bytes");
  std::string future = emptyCatalogDocument();
  future.replace(future.find(":1,"), 3, ":4294967297,");
  writeText(path, future);
  expectRejected("future catalog schema must not truncate to version one");

  std::string valid = catalogDocument(7, kOldTreeDigest);
  valid.insert(valid.find("\"validatedConfigurationDigests\""), R"(
    "metadata":{"displayName":"Play","author":"Tests","skinType":-1,
      "authoredWidth":640,"authoredHeight":480,"categories":[],"files":[],
      "options":[{"category":"Play","name":"Mode","defaultLabel":"A",
        "choices":[{"label":"A","value":-2147483648}]}],
      "offsets":[{"category":"Play","name":"Lane","id":2147483647,
        "permissions":0}]},
  )");
  const fs::path revision = roots.privateRevisions / std::string(kOldTreeDigest);
  writeOldTree(revision);
  freezeRevisionTree(revision);
  for (const std::string key :
       {"skinType", "authoredWidth", "authoredHeight", "value", "id"}) {
    std::string invalid = valid;
    const std::string field = "\"" + key + "\":";
    const auto start = invalid.find(field) + field.size();
    invalid.replace(start, invalid.find_first_of(",}", start) - start,
                    key == "value" ? "-2147483649" : "18446744073709551615");
    writeText(path, invalid);
    expectRejected("catalog metadata must not truncate " + key);
  }
  {
    writeText(path, valid);
    SkinPackageCatalog catalog(roots.privateCatalog);
    FakeProfileSnapshots profiles;
    NoAliases aliases;
    SkinPackageStore store(roots, catalog, aliases, profiles);
    expect(store.recoverBeforeServiceStart().disposition ==
                   SkinRecoveryDisposition::Recovered &&
               catalog.snapshot()->entries.size() == 1 &&
               catalog.snapshot()->entries.front().metadata.has_value(),
           "legacy catalogs retain signed metadata at both int boundaries");
  }
#if !defined(_WIN32)
  fs::remove(path);
  if (::mkfifo(path.c_str(), 0600) != 0) {
    expect(false, "catalog FIFO fixture created");
    return;
  }
  auto recovery = std::async(std::launch::async, [&] {
    expectRejected("a FIFO is not catalog metadata");
  });
  const bool finished = recovery.wait_for(std::chrono::seconds(2)) ==
                        std::future_status::ready;
  // Unblock a regressed blocking open so the test can report the failure.
  const int writer = finished ? -1 : ::open(path.c_str(), O_RDWR | O_NONBLOCK);
  recovery.get();
  if (writer >= 0) {
    ::close(writer);
  }
  expect(finished, "a catalog FIFO without a writer cannot stall recovery");
#endif
}

void testRemovalJournalRecoversOldAndNewGenerations() {
  const std::string oldCatalog = catalogDocument(7, kOldTreeDigest);
  const std::string newCatalog = emptyCatalogDocument(8);
  const std::string oldDigest = file_checksum::sha256(oldCatalog);
  const std::string newDigest = file_checksum::sha256(newCatalog);
  for (const bool committedNew : {false, true}) {
    TempDirectory temp;
    const SkinStorageRoots roots = rootsBelow(temp.root());
    const fs::path retained = roots.visiblePackages.parent_path() /
                              ".skin-removal-staging/remove-17/FixtureSkin";
    writeOldTree(retained);
    const fs::path oldRevision =
        roots.privateRevisions / std::string(kOldTreeDigest);
    writeOldTree(oldRevision);
    freezeRevisionTree(oldRevision);
    writeText(roots.privateCatalog / "catalog.json",
              committedNew ? newCatalog : oldCatalog);
    writeText(roots.privateCatalog / ".removal-staging/remove-17-new.json",
              newCatalog);
    writeText(roots.privateCatalog / ".removal-backups/remove-17-old.json",
              oldCatalog);
    writeText(roots.privateCatalog / "removal-journal.json",
              removalJournalDocument(oldDigest, newDigest));

    SkinPackageCatalog catalog(roots.privateCatalog);
    FakeProfileSnapshots profiles;
    NoAliases aliases;
    SkinPackageStore store(roots, catalog, aliases, profiles);
    const auto recovered = store.recoverBeforeServiceStart();
    expect(recovered.disposition == SkinRecoveryDisposition::Recovered,
           "removal journal selects a complete physical generation");
    expect(committedNew ? !fs::exists(roots.visiblePackages / "FixtureSkin")
                        : treeIsOld(roots.visiblePackages / "FixtureSkin"),
           "removal recovery restores old visible or committed absence");
    expect(committedNew
               ? catalog.snapshot()->packages.empty()
               : snapshotIsExactly(*catalog.snapshot(), 7, kOldTreeDigest),
           "removal recovery installs the matching exact catalog bytes");
    expect(!fs::exists(roots.privateCatalog / "removal-journal.json"),
           "successful removal recovery consumes its journal exactly once");
  }
}

void testLiveJournalRecoveryWithoutRevisionCopies() {
  for (const bool otherPackage : {false, true}) {
    for (int phase = 0; phase <= 2; ++phase) {
      TempDirectory temp;
      auto roots = rootsBelow(temp.root());
      roots.liveSources = true;
      const auto visible = roots.visiblePackages / "FixtureSkin";
      const auto retained = roots.visiblePackages.parent_path() /
                            ".skin-removal-staging/remove-17/FixtureSkin";
      writeOldTree(phase == 0 ? visible : retained);
      auto before = nlohmann::json::parse(catalogDocument(7, kOldTreeDigest));
      auto after = nlohmann::json::parse(emptyCatalogDocument(8));
      if (otherPackage) {
        writeNewTree(roots.visiblePackages / "Other");
        auto other = nlohmann::json::parse(catalogDocument(8, kNewTreeDigest));
        auto &package = other["packages"][0];
        package["directoryName"] = "Other";
        package["collisionKey"] = "other";
        auto &entry = other["entries"][0];
        entry["entry"]["package"] = package;
        entry["entry"]["collisionKey"] = "other/play/play7.luaskin";
        for (auto *catalog : {&before, &after}) {
          (*catalog)["packages"].push_back(package);
          (*catalog)["entries"].push_back(entry);
        }
      }
      const auto original = before.dump();
      const auto removed = after.dump();
      const auto &expected = phase == 2 ? removed : original;
      writeText(roots.privateCatalog / "catalog.json", expected);
      writeText(roots.privateCatalog / ".removal-staging/remove-17-new.json", removed);
      writeText(roots.privateCatalog / ".removal-backups/remove-17-old.json", original);
      writeText(roots.privateCatalog / "removal-journal.json",
                removalJournalDocument(file_checksum::sha256(original),
                                       file_checksum::sha256(removed)));
      for (int restart = 0; restart < 2; ++restart) {
        SkinPackageCatalog catalog(roots.privateCatalog);
        FakeProfileSnapshots profiles;
        NoAliases aliases;
        SkinPackageStore store(roots, catalog, aliases, profiles);
        expect(store.recoverBeforeServiceStart().disposition ==
                       SkinRecoveryDisposition::Recovered &&
                   (phase == 2 ? !fs::exists(visible) : treeIsOld(visible)) &&
                   readText(roots.privateCatalog / "catalog.json") == expected &&
                   (!otherPackage || treeIsNew(roots.visiblePackages / "Other")) &&
                   !fs::exists(roots.privateCatalog / "removal-journal.json") &&
                   !fs::exists(roots.privateRevisions),
               "live removal recovers at each boundary without revision copies");
      }
    }
  }
  for (const bool replace : {false, true}) {
    for (const bool published : {false, true}) {
      TempDirectory temp;
      auto roots = rootsBelow(temp.root());
      roots.liveSources = true;
      const auto visible = roots.visiblePackages / "FixtureSkin";
      const auto original = replace ? catalogDocument(7, kOldTreeDigest)
                                    : emptyCatalogDocument();
      const auto token = replace ? "op-17" : "create-17";
      if (replace) {
        writeOldTree(roots.visiblePackages.parent_path() /
                     ".skin-publication-backups/op-17/FixtureSkin");
      }
      writeNewTree(published ? visible : roots.visiblePackages /
                                          (std::string("import-") + token));
      writeText(roots.privateCatalog / "catalog.json", original);
      writeText(roots.privateCatalog / ".publication-staging" /
                    (std::string(token) + "-new.json"), catalogDocument(8, kNewTreeDigest));
      writeText(roots.privateCatalog / "publication-journal.json",
                replace ? journalDocument("visible-parent-synced")
                        : createJournalDocument("visible-parent-synced",
                                                file_checksum::sha256(original)));
      for (int restart = 0; restart < 2; ++restart) {
        SkinPackageCatalog catalog(roots.privateCatalog);
        FakeProfileSnapshots profiles;
        NoAliases aliases;
        SkinPackageStore store(roots, catalog, aliases, profiles);
        expect(store.recoverBeforeServiceStart().disposition ==
                       SkinRecoveryDisposition::Recovered &&
                   (published ? treeIsNew(visible)
                              : replace ? treeIsOld(visible) : !fs::exists(visible)) &&
                   catalog.snapshot()->catalogGeneration == (published ? 8 : 7) &&
                   !fs::exists(roots.privateCatalog / "publication-journal.json") &&
                   !fs::exists(roots.privateRevisions),
               "live publication uses the verified installed or retained directory");
      }
    }
  }
}

void testRemovalRecoveryRetainsIntentWhenOwnedCleanupCannotFinish() {
  TempDirectory temp;
  const SkinStorageRoots roots = rootsBelow(temp.root());
  const std::string oldCatalog = catalogDocument(7, kOldTreeDigest);
  const std::string newCatalog = emptyCatalogDocument(8);
  const std::string oldDigest = file_checksum::sha256(oldCatalog);
  const std::string newDigest = file_checksum::sha256(newCatalog);
  writeOldTree(roots.visiblePackages / "FixtureSkin");
  const fs::path oldRevision =
      roots.privateRevisions / std::string(kOldTreeDigest);
  writeOldTree(oldRevision);
  freezeRevisionTree(oldRevision);
  writeText(roots.privateCatalog / "catalog.json", oldCatalog);
  writeText(roots.privateCatalog / ".removal-staging/remove-17-new.json",
            newCatalog);
  const fs::path cleanupTarget = temp.root() / "outside-removal-cleanup";
  fs::create_directories(cleanupTarget);
  writeText(cleanupTarget / "sentinel.txt",
            "must remain outside transaction ownership");
  std::error_code linkError;
  fs::create_directory_symlink(
      cleanupTarget, roots.privateCatalog / ".recovery-quarantine", linkError);
  if (linkError) {
    return;
  }
  writeText(roots.privateCatalog / "removal-journal.json",
            removalJournalDocument(oldDigest, newDigest));

  SkinPackageCatalog catalog(roots.privateCatalog);
  FakeProfileSnapshots profiles;
  NoAliases aliases;
  SkinPackageStore store(roots, catalog, aliases, profiles);
  const auto recovered = store.recoverBeforeServiceStart();
  expect(recovered.disposition == SkinRecoveryDisposition::Failed,
         "removal recovery fails closed when an owned cleanup path is a link");
  expect(fs::exists(roots.privateCatalog / "removal-journal.json"),
         "failed removal cleanup retains the durable intent for restart");
  expect(readText(cleanupTarget / "sentinel.txt") ==
             "must remain outside transaction ownership",
         "removal cleanup never follows an unowned link target");
}

void testStableRevisionRestoresCorruptedTransactionCopies() {
  const std::string oldCatalog = catalogDocument(7, kOldTreeDigest);
  const std::string newCatalog = emptyCatalogDocument(8);
  {
    TempDirectory temp;
    const SkinStorageRoots roots = rootsBelow(temp.root());
    const fs::path stableOld =
        roots.privateRevisions / std::string(kOldTreeDigest);
    writeOldTree(stableOld);
    freezeRevisionTree(stableOld);
    writeNewTree(roots.visiblePackages.parent_path() /
                 ".skin-publication-backups/op-17/FixtureSkin");
    writeText(roots.privateCatalog / "catalog.json", oldCatalog);
    writeText(roots.privateCatalog / ".publication-staging/op-17-new.json",
              newCatalog);
    writeText(roots.privateCatalog / ".publication-backups/op-17-old.json",
              oldCatalog);
    writeText(roots.privateCatalog / "publication-journal.json",
              journalDocument("visible-backup-parent-synced"));

    SkinPackageCatalog catalog(roots.privateCatalog);
    FakeProfileSnapshots profiles;
    NoAliases aliases;
    SkinPackageStore store(roots, catalog, aliases, profiles);
    expect(store.recoverBeforeServiceStart().disposition ==
                   SkinRecoveryDisposition::Recovered &&
               treeIsOld(roots.visiblePackages / "FixtureSkin"),
           "publication recovery rematerializes immutable old bytes when the "
           "renamed backup was corrupted through an open descendant");
  }
  {
    TempDirectory temp;
    const SkinStorageRoots roots = rootsBelow(temp.root());
    const fs::path stableOld =
        roots.privateRevisions / std::string(kOldTreeDigest);
    writeOldTree(stableOld);
    freezeRevisionTree(stableOld);
    writeNewTree(roots.visiblePackages.parent_path() /
                 ".skin-removal-staging/remove-17/FixtureSkin");
    writeText(roots.privateCatalog / "catalog.json", oldCatalog);
    writeText(roots.privateCatalog / ".removal-staging/remove-17-new.json",
              newCatalog);
    writeText(roots.privateCatalog / ".removal-backups/remove-17-old.json",
              oldCatalog);
    writeText(roots.privateCatalog / "removal-journal.json",
              removalJournalDocument(file_checksum::sha256(oldCatalog),
                                     file_checksum::sha256(newCatalog)));

    SkinPackageCatalog catalog(roots.privateCatalog);
    FakeProfileSnapshots profiles;
    NoAliases aliases;
    SkinPackageStore store(roots, catalog, aliases, profiles);
    expect(store.recoverBeforeServiceStart().disposition ==
                   SkinRecoveryDisposition::Recovered &&
               treeIsOld(roots.visiblePackages / "FixtureSkin"),
           "removal recovery rematerializes immutable old bytes when retained "
           "staging was corrupted through an open descendant");
  }
}

void testIntentOnlyRecoveryNeedsNoUnjournaledCatalogArtifacts() {
  const std::string oldCatalog = catalogDocument(7, kOldTreeDigest);
  for (const bool removal : {false, true}) {
    TempDirectory temp;
    const SkinStorageRoots roots = rootsBelow(temp.root());
    writeOldTree(roots.visiblePackages / "FixtureSkin");
    const fs::path stableOld =
        roots.privateRevisions / std::string(kOldTreeDigest);
    writeOldTree(stableOld);
    freezeRevisionTree(stableOld);
    writeText(roots.privateCatalog / "catalog.json", oldCatalog);
    const fs::path journal = roots.privateCatalog /
                             (removal ? "removal-journal.json"
                                      : "publication-journal.json");
    const std::string intent =
        removal ? removalJournalDocument(
                      file_checksum::sha256(oldCatalog),
                      file_checksum::sha256(emptyCatalogDocument(8)))
                : journalDocument("intent-written");
    FakeProfileSnapshots profiles;
    NoAliases aliases;
    const auto expectRejected = [&](std::string_view message) {
      SkinPackageCatalog catalog(roots.privateCatalog);
      SkinPackageStore store(roots, catalog, aliases, profiles);
      expect(store.recoverBeforeServiceStart().disposition ==
                     SkinRecoveryDisposition::Failed &&
                 fs::exists(fs::symlink_status(journal)) &&
                 catalog.snapshot()->catalogGeneration == 0 &&
                 treeIsOld(roots.visiblePackages / "FixtureSkin"),
             message);
    };
    std::string invalidToken = intent;
    invalidToken.insert(invalidToken.find("new.json"), R"(\u0000)");
    writeText(journal, invalidToken);
    expectRejected("journal staging tokens cannot contain an escaped NUL");
    std::string future = intent;
    future.replace(future.find(":1,"), 3, ":4294967297,");
    writeText(journal, future);
    expectRejected("journal version checks reject overflowing integers");
#if !defined(_WIN32)
    fs::remove(journal);
    const fs::path outside = temp.root() / "outside.json";
    fs::create_symlink(outside, journal);
    expectRejected("a dangling journal link is not absent intent");
    writeText(outside, intent);
    expectRejected("recovery never follows a journal link to a valid intent");
    fs::remove(journal);
    fs::create_hard_link(outside, journal);
    expectRejected("recovery rejects multiply linked journal files");
    fs::remove(journal);
#endif
    writeText(journal, intent);
    SkinPackageCatalog catalog(roots.privateCatalog);
    SkinPackageStore store(roots, catalog, aliases, profiles);
    expect(store.recoverBeforeServiceStart().disposition ==
                   SkinRecoveryDisposition::Recovered &&
               treeIsOld(roots.visiblePackages / "FixtureSkin") &&
               snapshotIsExactly(*catalog.snapshot(), 7, kOldTreeDigest),
           removal
               ? "removal intent recovers before any catalog artifact exists"
               : "publication intent recovers before any catalog artifact "
                 "exists");
  }
}

void testOperationNamesDoNotReusePreseededPriorProcessArtifacts() {
  TempDirectory temp;
  const SkinStorageRoots roots = rootsBelow(temp.root());
  const auto package = normalizePackageId("FixtureSkin");
  if (!package.package) {
    expect(false, "operation-identity fixture package ID is valid");
    return;
  }
  const fs::path source = temp.root() / "operation-identity-source";
  writeNewTree(source);
  const fs::path priorBackup = roots.visiblePackages.parent_path() /
                               ".skin-publication-backups/publish-1";
  writeText(priorBackup / "sentinel.txt", "prior-process-backup");
  const fs::path priorCatalogStaging =
      roots.privateCatalog / ".publication-staging/publish-1-new.json";
  const fs::path priorCatalogBackup =
      roots.privateCatalog / ".publication-backups/publish-1-old.json";
  writeText(priorCatalogStaging, "prior-process-staging");
  writeText(priorCatalogBackup, "prior-process-catalog-backup");

  NoAliases aliases;
  SkinArchiveImporter importer(roots, aliases);
  auto prepared = importer.prepareFolder(source, *package.package, {}, {});
  expect(prepared.prepared.has_value(),
         "operation-identity candidate prepares");
  if (!prepared.prepared) {
    return;
  }
  SkinPackageCatalog catalog(roots.privateCatalog);
  FakeProfileSnapshots profiles;
  SelectableValidator validator;
  SkinPackageStore store(roots, catalog, aliases, profiles);
  expect(store.recoverBeforeServiceStart().disposition ==
             SkinRecoveryDisposition::Recovered,
         "operation-identity fixture bootstraps storage");
  const auto published = store.publish(
      std::move(*prepared.prepared), PackageCollisionPolicy::Reject,
      ProfileInventorySnapshot{.inventoryGeneration = 1}, validator, {}, {});
  expect(published.published,
         "a new lifetime publishes without colliding with prior artifacts");
  expect(readText(priorBackup / "sentinel.txt") == "prior-process-backup" &&
             readText(priorCatalogStaging) == "prior-process-staging" &&
             readText(priorCatalogBackup) == "prior-process-catalog-backup",
         "new operations preserve every preseeded prior-process artifact");
  std::error_code reservationError;
  std::size_t reservations = 0;
  for (fs::directory_iterator entry(
           roots.privateCatalog / ".operation-reservations", reservationError),
       end;
       !reservationError && entry != end; ++entry) {
    ++reservations;
  }
  expect(!reservationError && reservations == 0,
         "successful publication releases its exclusive operation reservation");
}

void testBootstrapCleansOnlyBoundedRecognizableOwnedArtifacts() {
#if !defined(_WIN32)
  TempDirectory temp;
  const SkinStorageRoots roots = rootsBelow(temp.root());
  const std::string ownedOperation = "op-" + std::string(32, 'a');
  const std::string ownedQuarantine = "q-" + std::string(32, 'b');
  const fs::path reservation =
      roots.privateCatalog / ".operation-reservations" / ownedOperation;
  const fs::path quarantine =
      roots.privateCatalog / ".recovery-quarantine" / ownedQuarantine;
  const fs::path catalogStaging = roots.privateCatalog /
                                  ".publication-staging" /
                                  (ownedOperation + "-new.json");
  writeText(reservation / "owned.txt", "owned");
  writeText(quarantine / "owned.txt", "owned");
  writeText(catalogStaging, "owned regular staging");

  const fs::path unknown =
      roots.privateCatalog / ".operation-reservations/user-preserved";
  writeText(unknown / "keep.txt", "unknown");
  const fs::path outside = temp.root() / "outside-owned-cleanup";
  writeText(outside / "keep.txt", "outside");
  const fs::path linkedOwned = roots.privateCatalog /
                               ".operation-reservations" /
                               ("op-" + std::string(32, 'c'));
  std::error_code linkError;
  fs::create_directory_symlink(outside, linkedOwned, linkError);

  SkinPackageCatalog catalog(roots.privateCatalog);
  FakeProfileSnapshots profiles;
  NoAliases aliases;
  SkinPackageStore store(roots, catalog, aliases, profiles);
  expect(store.recoverBeforeServiceStart().disposition ==
             SkinRecoveryDisposition::Recovered,
         "owned-artifact cleanup bootstraps an empty catalog");
  expect(!fs::exists(reservation) && !fs::exists(quarantine) &&
             !fs::exists(catalogStaging),
         "bootstrap retries recognizable owner-created file and directory "
         "artifacts");
  expect(
      fs::exists(unknown / "keep.txt") && fs::is_symlink(linkedOwned) &&
          readText(outside / "keep.txt") == "outside",
      "bootstrap preserves unknown entries and recognizable reparse entries");
#endif
}

void testInventoryFenceAndDescendantEditReturnPreparedWithoutMutation() {
  for (const bool editDescendant : {false, true}) {
    TempDirectory temp;
    const SkinStorageRoots roots = rootsBelow(temp.root());
    const auto package = normalizePackageId("FixtureSkin");
    if (!package.package) {
      expect(false, "inventory-race fixture package ID is valid");
      return;
    }
    writeOldTree(roots.visiblePackages / "FixtureSkin");
    const fs::path source = temp.root() / "inventory-candidate";
    writeNewTree(source);
    NoAliases aliases;
    SkinArchiveImporter importer(roots, aliases);
    auto prepared = importer.prepareFolder(source, *package.package, {}, {});
    expect(prepared.prepared.has_value(), "inventory-race candidate prepares");
    if (!prepared.prepared) {
      continue;
    }
    const std::string revision =
        prepared.prepared->candidateRevision().lowercaseSha256;
    SkinPackageCatalog catalog(roots.privateCatalog);
    FakeProfileSnapshots profiles;
    if (editDescendant) {
      profiles.beforeFence = [&] {
        writeText(roots.visiblePackages / "FixtureSkin/old-only.txt",
                  "edited immediately before commit");
      };
    } else {
      profiles.rejectFence = true;
    }
    SelectableValidator validator;
    SkinPackageStore store(roots, catalog, aliases, profiles);
    auto published = store.publish(
        std::move(*prepared.prepared), PackageCollisionPolicy::Replace,
        ProfileInventorySnapshot{.inventoryGeneration = 1}, validator, {}, {});
    expect(published.retryableInventoryRace &&
               published.retryPrepared.has_value() && !published.published,
           editDescendant
               ? "descendant edit at the fence returns the exact prepared "
                 "candidate"
               : "stale inventory fence returns the exact prepared candidate");
    expect(catalog.snapshot()->catalogGeneration == 0 &&
               !fs::exists(roots.privateCatalog / "publication-journal.json") &&
               !fs::exists(roots.privateRevisions / revision),
           "inventory race performs zero journal/catalog/revision mutation");
  }
}

void testMixedFormatCandidatesPublishOnlyValidatedGameplayHeaders() {
  TempDirectory temp;
  const SkinStorageRoots roots = rootsBelow(temp.root());
  const auto package = normalizePackageId("FormatPackage");
  expect(package.package.has_value(), "format package ID is valid");
  if (!package.package) {
    return;
  }
  const fs::path source = temp.root() / "format-package";
  writeText(source / "play/lua.luaskin", "return {type = 0}\n");
  writeText(source / "play/json.json", R"json({"type":0})json");
  writeText(source / "play/lr2.lr2skin", "#INFORMATION,0,LR2,fixture\n");
  writeText(source / "config/settings.json",
            R"json({"application":"configuration"})json");
  writeText(source / "select/select.lr2skin",
            "#INFORMATION,5,Select,fixture\n");
  writeText(source / "play/readme.txt", "not a skin entry\n");

  NoAliases aliases;
  SkinArchiveImporter importer(roots, aliases);
  auto prepared =
      importer.prepareFolder(source, *package.package, {}, {});
  expect(prepared.prepared.has_value(),
         "mixed-format package prepares before header admission");
  if (!prepared.prepared) {
    return;
  }

  SkinPackageCatalog catalog(roots.privateCatalog);
  FakeProfileSnapshots profiles;
  FormatAdmissionValidator validator;
  SkinPackageStore store(roots, catalog, aliases, profiles);
  expect(store.recoverBeforeServiceStart().disposition ==
             SkinRecoveryDisposition::Recovered,
         "mixed-format store bootstraps");
  const auto published = store.publish(
      std::move(*prepared.prepared), PackageCollisionPolicy::Reject,
      ProfileInventorySnapshot{.inventoryGeneration = 1}, validator, {}, {});

  const auto snapshot = catalog.snapshot();
  const std::size_t selectable = static_cast<std::size_t>(std::ranges::count_if(
      snapshot->entries, [](const SkinCatalogEntrySnapshot &entry) {
        return entry.validation ==
               SkinValidationDisposition::SelectableGameplay;
      }));
  const std::size_t unavailable =
      static_cast<std::size_t>(std::ranges::count_if(
          snapshot->entries, [](const SkinCatalogEntrySnapshot &entry) {
            return entry.validation == SkinValidationDisposition::UnavailableType;
          }));
  const std::size_t invalid = static_cast<std::size_t>(std::ranges::count_if(
      snapshot->entries, [](const SkinCatalogEntrySnapshot &entry) {
        return entry.validation == SkinValidationDisposition::Invalid;
      }));
  expect(published.published && published.entries.size() == 5 &&
             validator.validatedPaths.size() == 5 &&
             snapshot->entries.size() == 5 && selectable == 3 &&
             unavailable == 2 && invalid == 0,
         "header admission publishes exactly three gameplay formats while "
         "generic JSON and non-gameplay LR2 remain nonfatal and unavailable");
}

void testNormalizedPhysicalCollisionsRejectOrReplaceAsOnePackage() {
  struct AliasPair {
    std::string existing;
    std::string candidate;
  };
  const std::vector<AliasPair> pairs = {
      {"FixtureSkin", "fixtureskin"},
      {"Straße", "STRASSE"},
      {"Caf\xC3\xA9", "Cafe\xCC\x81"},
  };
  for (const AliasPair &pair : pairs) {
    const auto existingId = normalizePackageId(pair.existing);
    const auto candidateId = normalizePackageId(pair.candidate);
    expect(existingId.package && candidateId.package &&
               existingId.package->collisionKey ==
                   candidateId.package->collisionKey,
           "collision fixture aliases normalize to one package identity");
    if (!existingId.package || !candidateId.package ||
        existingId.package->collisionKey != candidateId.package->collisionKey) {
      continue;
    }
    for (const PackageCollisionPolicy policy :
         {PackageCollisionPolicy::Reject, PackageCollisionPolicy::Replace}) {
      TempDirectory temp;
      const SkinStorageRoots roots = rootsBelow(temp.root());
      const fs::path existingPath =
          roots.visiblePackages / pathFromUtf8(pair.existing);
      writeOldTree(existingPath);
      const fs::path source = temp.root() / "collision-candidate";
      writeNewTree(source);
      NoAliases aliases;
      SkinArchiveImporter importer(roots, aliases);
      auto prepared =
          importer.prepareFolder(source, *candidateId.package, {}, {});
      expect(prepared.prepared.has_value(),
             "normalized-collision candidate prepares");
      if (!prepared.prepared) {
        for (const auto &diagnostic : prepared.diagnostics) {
          std::cerr << "  preparation diagnostic " << diagnostic.code << ": "
                    << diagnostic.message << '\n';
        }
        continue;
      }
      SkinPackageCatalog catalog(roots.privateCatalog);
      FakeProfileSnapshots profiles;
      SelectableValidator validator;
      SkinPackageStore store(roots, catalog, aliases, profiles);
      expect(store.recoverBeforeServiceStart().disposition ==
                 SkinRecoveryDisposition::Recovered,
             "collision fixture bootstraps store");
      auto result =
          store.publish(std::move(*prepared.prepared), policy,
                        ProfileInventorySnapshot{.inventoryGeneration = 1},
                        validator, {}, {});
      std::size_t matchingChildren = 0;
      std::error_code error;
      for (fs::directory_iterator child(roots.visiblePackages, error), end;
           !error && child != end; ++child) {
        const auto name = child->path().filename().u8string();
        const std::string utf8(reinterpret_cast<const char *>(name.data()),
                               name.size());
        const auto normalized = normalizePackageId(utf8);
        if (normalized.package && normalized.package->collisionKey ==
                                      candidateId.package->collisionKey) {
          ++matchingChildren;
        }
      }
      if (policy == PackageCollisionPolicy::Reject) {
        expect(!result.published && matchingChildren == 1 &&
                   treeIsOld(existingPath),
               "Reject uses normalized collision identity without adding an "
               "alias root");
      } else {
        expect(result.published && matchingChildren == 1,
               "Replace atomically leaves one normalized physical package");
      }
    }
  }
}

void testAmbiguousPhysicalCollisionCannotPersistDuplicateCatalogIdentity() {
  TempDirectory temp;
  const SkinStorageRoots roots = rootsBelow(temp.root());
  const fs::path first = roots.visiblePackages / "FixtureSkin";
  const fs::path second = roots.visiblePackages / "fixtureskin";
  writeOldTree(first);
  writeNewTree(second);
  std::error_code equivalentError;
  if (fs::equivalent(first, second, equivalentError) && !equivalentError) {
    return;
  }
  SkinPackageCatalog catalog(roots.privateCatalog);
  FakeProfileSnapshots profiles;
  NoAliases aliases;
  SelectableValidator validator;
  SkinPackageStore store(roots, catalog, aliases, profiles);
  expect(store.recoverBeforeServiceStart().disposition ==
             SkinRecoveryDisposition::Recovered,
         "ambiguous collision fixture bootstraps store");
  const auto scan = store.rescanVisibleSources(
      {}, {}, ProfileInventorySnapshot{.inventoryGeneration = 1}, validator);
  expect(!scan.diagnostics.empty() && catalog.snapshot()->packages.empty() &&
             catalog.snapshot()->entries.empty(),
         "ambiguous normalized direct children fail closed without duplicate "
         "catalog identities");
  catalog.flush();
  SkinPackageCatalog restartedCatalog(roots.privateCatalog);
  FakeProfileSnapshots restartedProfiles;
  SkinPackageStore restarted(roots, restartedCatalog, aliases,
                             restartedProfiles);
  expect(restarted.recoverBeforeServiceStart().disposition ==
                 SkinRecoveryDisposition::Recovered &&
             restartedCatalog.snapshot()->packages.empty(),
         "restart never reloads a duplicate normalized catalog identity");
}

void testRescanIgnoresLegacyRuntimeDirectory() {
  TempDirectory temp;
  const SkinStorageRoots roots = rootsBelow(temp.root());
  writeOldTree(roots.visiblePackages / "FixtureSkin");
  writeText(roots.visiblePackages / "_runtime/catalog/catalog.json", "{}");
  SkinPackageCatalog catalog(roots.privateCatalog);
  FakeProfileSnapshots profiles;
  NoAliases aliases;
  SelectableValidator validator;
  SkinPackageStore store(roots, catalog, aliases, profiles);
  expect(store.recoverBeforeServiceStart().disposition ==
             SkinRecoveryDisposition::Recovered,
         "legacy runtime exclusion fixture bootstraps store");
  const auto scan = store.rescanVisibleSources(
      {}, {}, ProfileInventorySnapshot{.inventoryGeneration = 1}, validator);
  expect(!scan.cancelled && catalog.snapshot()->packages.size() == 1 &&
             catalog.snapshot()->packages.front().directoryName ==
                 "FixtureSkin",
         "the legacy runtime directory is not scanned as a visible skin");
}

void testRescanFollowsVisiblePackageDirectorySymlink() {
  TempDirectory temp;
  const SkinStorageRoots roots = rootsBelow(temp.root());
  const fs::path source = temp.root() / "linked-source";
  writeOldTree(source);
  std::error_code linkError;
  fs::create_directory_symlink(source, roots.visiblePackages / "FixtureSkin",
                               linkError);
  if (linkError) {
    return;
  }
  SkinPackageCatalog catalog(roots.privateCatalog);
  FakeProfileSnapshots profiles;
  NoAliases aliases;
  SelectableValidator validator;
  SkinPackageStore store(roots, catalog, aliases, profiles);
  expect(store.recoverBeforeServiceStart().disposition ==
             SkinRecoveryDisposition::Recovered,
         "linked-package scan fixture bootstraps store");
  const auto scan = store.rescanVisibleSources(
      {}, {}, ProfileInventorySnapshot{.inventoryGeneration = 1}, validator);
  expect(!scan.cancelled && catalog.snapshot()->packages.size() == 1 &&
             catalog.snapshot()->packages.front().directoryName ==
                 "FixtureSkin",
         "rescan follows a direct visible package-directory symlink");
}

void testRescanAcceptsVisibleEditDuringValidation() {
  TempDirectory temp;
  const SkinStorageRoots roots = rootsBelow(temp.root());
  const fs::path visible = roots.visiblePackages / "FixtureSkin";
  writeOldTree(visible);
  SkinPackageCatalog catalog(roots.privateCatalog);
  FakeProfileSnapshots profiles;
  NoAliases aliases;
  SelectableValidator validator;
  validator.beforeFirstValidation = [&] {
    writeText(visible / "edited-during-scan.txt", "manual Files edit");
  };
  SkinPackageStore store(roots, catalog, aliases, profiles);
  expect(store.recoverBeforeServiceStart().disposition ==
             SkinRecoveryDisposition::Recovered,
         "visible-edit scan fixture bootstraps store");
  const auto scan = store.rescanVisibleSources(
      {}, {}, ProfileInventorySnapshot{.inventoryGeneration = 1}, validator);
  expect(!scan.cancelled,
         "visible edits do not cancel a readable snapshot scan");
  expect(!scan.retryableInventoryRace,
         "visible edits do not create an inventory race");
  expect(!hasDiagnostic(scan.diagnostics, "skin_package_source_changed"),
         "visible edits do not report a package-source fence failure");
  expect(catalog.snapshot()->packages.size() == 1 &&
             catalog.snapshot()->packages.front().directoryName ==
                 "FixtureSkin",
         "a readable snapshot remains published after a Files edit during "
         "validation");
}

void testLiveSourceStorageBelowSearchOnlyParent() {
#if !defined(_WIN32)
  TempDirectory temp;
  const fs::path parent = temp.root() / "search-only";
  fs::create_directory(parent);
  struct RestorePermissions {
    fs::path path;
    ~RestorePermissions() { fs::permissions(path, fs::perms::owner_all); }
  } restore{parent};
  const auto package = normalizePackageId("FixtureSkin");
  const fs::path source = temp.root() / "Unpacked/FixtureSkin";
  writeNewTree(source);
  // The app-owned child is writable; only its system-owned parent is search-only.
  const fs::path app = parent / "app";
  fs::create_directory(app);
  auto roots = rootsBelow(app);
  roots.liveSources = true;
  fs::permissions(parent, fs::perms::owner_exec);
  SkinPackageCatalog catalog(roots.privateCatalog);
  FakeProfileSnapshots profiles;
  NoAliases aliases;
  SelectableValidator validator;
  SkinPackageStore store(roots, catalog, aliases, profiles);
  const auto recovered = store.recoverBeforeServiceStart();
  expect(recovered.disposition == SkinRecoveryDisposition::Recovered,
         "skin storage bootstraps below a search-only platform parent");
  if (recovered.disposition != SkinRecoveryDisposition::Recovered) return;
  auto prepared = store.prepareFolder(source, *package.package, {}, {});
  expect(prepared.prepared.has_value(),
         "skin import traverses a search-only platform parent");
  if (!prepared.prepared) return;
  const auto published = store.publish(
      std::move(*prepared.prepared), PackageCollisionPolicy::Reject,
      ProfileInventorySnapshot{.inventoryGeneration = 1}, validator, {}, {});
  expect(published.published,
         "skin publication and catalog persistence work below a search-only parent");
  catalog.flush();
  SkinPackageCatalog restartedCatalog(roots.privateCatalog);
  SkinPackageStore restarted(roots, restartedCatalog, aliases, profiles);
  expect(restarted.recoverBeforeServiceStart().disposition ==
             SkinRecoveryDisposition::Recovered &&
             restartedCatalog.snapshot()->entries.size() == 1,
         "skin catalog is readable after restarting below a search-only parent");
#endif
}

void testRecoveryStillRejectsLinkedStorageAncestor() {
#if !defined(_WIN32)
  TempDirectory temp;
  const fs::path actual = temp.root() / "actual";
  const fs::path linked = temp.root() / "linked";
  fs::create_directory(actual);
  fs::create_directory_symlink(actual, linked);
  auto roots = rootsBelow(linked);
  roots.liveSources = true;
  SkinPackageCatalog catalog(roots.privateCatalog);
  FakeProfileSnapshots profiles;
  NoAliases aliases;
  SkinPackageStore store(roots, catalog, aliases, profiles);
  const auto recovered = store.recoverBeforeServiceStart();
  expect(recovered.disposition == SkinRecoveryDisposition::Failed &&
             hasDiagnostic(recovered.diagnostics, "skin_package_recovery_storage_unavailable"),
         "search-only traversal does not follow a linked skin storage ancestor");
  expect(!fs::exists(actual / "Documents") && !fs::exists(actual / "ApplicationSupport"),
         "rejecting a linked storage ancestor creates no directories through it");
#endif
}

void testLiveSourceRecoveryUsesCatalogMetadataWithoutRevisionCopies() {
  TempDirectory temp;
  auto roots = rootsBelow(temp.root());
  roots.liveSources = true;
  writeOldTree(roots.visiblePackages / "FixtureSkin");
  SkinPackageCatalog catalog(roots.privateCatalog);
  FakeProfileSnapshots profiles;
  NoAliases aliases;
  SelectableValidator validator;
  SkinPackageStore store(roots, catalog, aliases, profiles);
  expect(store.recoverBeforeServiceStart().disposition ==
             SkinRecoveryDisposition::Recovered,
         "live-source storage bootstraps from catalog metadata only");
  const auto scanned = store.rescanVisibleSources(
      {}, {}, ProfileInventorySnapshot{.inventoryGeneration = 1}, validator);
  expect(!scanned.cancelled && catalog.snapshot()->entries.size() == 1,
         "live-source storage publishes the visible package catalog");
  expect(!fs::exists(roots.privateRevisions),
         "live-source scans never create a private package revision tree");

  catalog.flush();
  SkinPackageCatalog restartedCatalog(roots.privateCatalog);
  FakeProfileSnapshots restartedProfiles;
  SkinPackageStore restarted(roots, restartedCatalog, aliases,
                             restartedProfiles);
  const auto recovered = restarted.recoverBeforeServiceStart();
  expect(
      recovered.disposition == SkinRecoveryDisposition::Recovered,
      "startup rehydrates live package leases without validating every skin");
  expect(!fs::exists(roots.privateRevisions),
         "startup never recreates a private live-source revision tree");
  expect(restarted.collectGarbage().revisionsRemoved == 0 &&
             !fs::exists(roots.privateRevisions),
         "live-source garbage collection does not create a revision root");
}

void testUnpublishedImportsStayOutOfRescanAndCommittedBackupsAreReleased() {
  TempDirectory temp;
  auto roots = rootsBelow(temp.root());
  roots.liveSources = true;
  const auto package = *normalizePackageId("import-2").package;
  const fs::path source = temp.root() / "picked";
  writeNewTree(source);
  writeOldTree(roots.visiblePackages / "import-1");
  SkinPackageCatalog catalog(roots.privateCatalog);
  FakeProfileSnapshots profiles;
  NoAliases aliases;
  SelectableValidator validator;
  SkinPackageStore store(roots, catalog, aliases, profiles);
  expect(store.recoverBeforeServiceStart().disposition == SkinRecoveryDisposition::Recovered,
         "pending import fixture recovers");
  auto prepared = store.prepareFolder(source, package, {}, {});
  if (!prepared.prepared) {
    expect(false, "pending import fixture prepares visible staging");
    return;
  }
  const auto staging = prepared.prepared->visibleStagingRoot().filename();
  auto copy = rootsBelow(temp.root() / "restart");
  copy.liveSources = true;
  fs::create_directories(copy.visiblePackages.parent_path());
  fs::create_directories(copy.privateCatalog.parent_path());
  fs::copy(roots.visiblePackages, copy.visiblePackages, fs::copy_options::recursive);
  fs::copy(roots.privateCatalog, copy.privateCatalog, fs::copy_options::recursive);
  for (int pass = 0; pass < 2; ++pass) {
    SkinPackageCatalog restartedCatalog(copy.privateCatalog);
    SkinPackageStore restarted(copy, restartedCatalog, aliases, profiles);
    expect(restarted.recoverBeforeServiceStart().disposition == SkinRecoveryDisposition::Recovered,
           "pre-journal crash recovers twice");
    const auto scan = restarted.rescanVisibleSources(
        {}, {}, ProfileInventorySnapshot{.inventoryGeneration = 1}, validator);
    const auto snapshot = restartedCatalog.snapshot();
    expect(!scan.cancelled && snapshot->packages.size() == 1 &&
               snapshot->packages.front().directoryName == "import-1" &&
               treeIsOld(copy.visiblePackages / "import-1"),
           "pre-journal staging is excluded while a manually installed import-1 stays selectable");
  }
  auto installed = store.publish(
      std::move(*prepared.prepared), PackageCollisionPolicy::Reject,
      ProfileInventorySnapshot{.inventoryGeneration = 1}, validator, {}, {});
  expect(installed.published && !fs::exists(roots.privateCatalog / ".pending-imports" / staging),
         "first import of a staging-shaped package succeeds and releases its reservation");
  auto duplicate = store.prepareFolder(source, package, {}, {});
  if (!duplicate.prepared) {
    expect(false, "duplicate prepares");
    return;
  }
  const auto rejected = store.publish(
      std::move(*duplicate.prepared), PackageCollisionPolicy::Reject,
      ProfileInventorySnapshot{.inventoryGeneration = 1}, validator, {}, {});
  expect(!rejected.published && hasDiagnostic(rejected.diagnostics, "skin_package_collision"),
         "an actual package collision still requires explicit replacement");
  writeText(source / "new-only.txt", "changed");
  auto updated = store.prepareFolder(source, package, {}, {});
  if (!updated.prepared) {
    expect(false, "replacement prepares");
    return;
  }
  const auto quarantine = roots.visiblePackages.parent_path() / ".skin-recovery-quarantine";
  const auto empty = [](const fs::path &path) { return !fs::exists(path) || fs::is_empty(path); };
  const auto replaced = store.publish(
      std::move(*updated.prepared), PackageCollisionPolicy::Replace,
      ProfileInventorySnapshot{.inventoryGeneration = 1}, validator, {}, {});
  expect(replaced.published && empty(quarantine) &&
             empty(roots.privateCatalog / ".recovery-quarantine"),
         "committed replacement reclaims the exact old tree and metadata before restart");
  const auto removed = store.removePackage(package, {});
  expect(removed.removed && empty(quarantine) &&
             empty(roots.privateCatalog / ".recovery-quarantine") &&
             treeIsOld(roots.visiblePackages / "import-1"),
         "committed removal reclaims quarantine without touching neighboring packages");
}

void testLiveSourceImportPublishesOnlyIntoDocumentsSkins() {
  TempDirectory temp;
  auto roots = rootsBelow(temp.root());
  roots.liveSources = true;
  const auto package = normalizePackageId("FixtureSkin");
  const fs::path source = temp.root() / "Unpacked/FixtureSkin";
  writeNewTree(source);
  SkinPackageCatalog catalog(roots.privateCatalog);
  FakeProfileSnapshots profiles;
  NoAliases aliases;
  SelectableValidator validator;
  SkinPackageStore store(roots, catalog, aliases, profiles);
  expect(store.recoverBeforeServiceStart().disposition ==
             SkinRecoveryDisposition::Recovered,
         "live-source import storage bootstraps");
  if (!package.package) {
    expect(false, "live-source import package identity is valid");
    return;
  }
  auto prepared = store.prepareFolder(source, *package.package, {}, {});
  expect(prepared.prepared.has_value(),
         "a folder import prepares a live-source package");
  if (!prepared.prepared) {
    return;
  }
  expect(prepared.prepared->readView().root() ==
             prepared.prepared->visibleStagingRoot(),
         "live folder preparation validates the exact visible staging tree");
  validator.authoredOrder = true;
  const auto published = store.publish(
      std::move(*prepared.prepared), PackageCollisionPolicy::Reject,
      ProfileInventorySnapshot{.inventoryGeneration = 1}, validator, {}, {});
  expect(published.published,
         "a live-source folder import publishes into Documents/Skins");
  expect(
      fs::exists(roots.visiblePackages / "FixtureSkin" / "play/play7.luaskin"),
      "the imported package is available from its visible source root");
  expect(!fs::exists(roots.privateRevisions),
         "import completion leaves no private revision payload copy");
  const auto preservesOrder = [](const SkinPackageCatalog &catalog) {
    const auto snapshot = catalog.snapshot();
    if (snapshot->entries.empty() || !snapshot->entries.front().metadata) return false;
    const auto &metadata = *snapshot->entries.front().metadata;
    return !metadata.categories.empty() && !metadata.files.empty() &&
           metadata.categories.front().items == std::vector<std::string>{"Z", "A"} &&
           metadata.files.front().choices == std::vector<std::string>{"Z.png", "A.png", "Random"} &&
           metadata.files.back().choices.size() == 257 &&
           metadata.files.back().choices[255] == "255.png" &&
           metadata.files.back().choices.back() == "Random";
  };
  expect(preservesOrder(catalog), "category and file choices retain author order after import");
  SkinPackageCatalog reopened(roots.privateCatalog);
  SkinPackageStore restarted(roots, reopened, aliases, profiles);
  expect(restarted.recoverBeforeServiceStart().disposition == SkinRecoveryDisposition::Recovered &&
             preservesOrder(reopened), "authored order survives catalog recovery");
}

void testLiveSourceStartupMigratesOnlyLegacyCatalogMetadata() {
  TempDirectory temp;
  auto roots = rootsBelow(temp.root());
  roots.liveSources = true;
  writeOldTree(roots.visiblePackages / "FixtureSkin");
  NoAliases aliases;
  SelectableValidator validator;
  const fs::path legacyRoot = roots.visiblePackages.parent_path() / "_runtime";
  {
    auto legacyRoots = roots;
    legacyRoots.liveSources = false;
    legacyRoots.privateRevisions = legacyRoot / "revisions";
    legacyRoots.privateCatalog = legacyRoot / "catalog";
    legacyRoots.profileOverlays = legacyRoot / "profileOverlays";
    SkinPackageCatalog legacyCatalog(legacyRoots.privateCatalog);
    FakeProfileSnapshots legacyProfiles;
    SkinPackageStore legacyStore(legacyRoots, legacyCatalog, aliases,
                                 legacyProfiles);
    expect(legacyStore.recoverBeforeServiceStart().disposition ==
               SkinRecoveryDisposition::Recovered,
           "legacy runtime fixture creates a catalog generation");
    const auto scanned = legacyStore.rescanVisibleSources(
        {}, {}, ProfileInventorySnapshot{.inventoryGeneration = 1}, validator);
    expect(!scanned.cancelled && legacyCatalog.snapshot()->entries.size() == 1,
           "legacy runtime fixture writes one cataloged skin");
    legacyCatalog.flush();
  }

  SkinPackageCatalog catalog(roots.privateCatalog);
  FakeProfileSnapshots profiles;
  SkinPackageStore store(roots, catalog, aliases, profiles);
  expect(store.recoverBeforeServiceStart().disposition ==
                 SkinRecoveryDisposition::Recovered &&
             catalog.snapshot()->entries.size() == 1,
         "live startup migrates catalog metadata without a visible rescan");
  expect(!fs::exists(roots.privateRevisions),
         "legacy catalog migration never creates a new revision payload tree");
}

void testEncoderInvalidSnapshotPerformsZeroPublicationMutation() {
  TempDirectory temp;
  const SkinStorageRoots roots = rootsBelow(temp.root());
  const auto package = normalizePackageId("FixtureSkin");
  if (!package.package) {
    expect(false, "encoder validation fixture package ID is valid");
    return;
  }
  const fs::path source = temp.root() / "encoder-invalid";
  writeNewTree(source);
  NoAliases aliases;
  SkinArchiveImporter importer(roots, aliases);
  auto prepared = importer.prepareFolder(source, *package.package, {}, {});
  expect(prepared.prepared.has_value(),
         "encoder-invalid candidate prepares");
  if (!prepared.prepared) {
    for (const auto &diagnostic : prepared.diagnostics) {
      std::cerr << "  preparation diagnostic " << diagnostic.code << ": "
                << diagnostic.message << '\n';
    }
    return;
  }
  const std::string revision =
      prepared.prepared->candidateRevision().lowercaseSha256;
  SkinPackageCatalog catalog(roots.privateCatalog);
  FakeProfileSnapshots profiles;
  SelectableValidator validator;
  validator.metadataDeclarations = 257;
  SkinPackageStore store(roots, catalog, aliases, profiles);
  expect(store.recoverBeforeServiceStart().disposition ==
             SkinRecoveryDisposition::Recovered,
         "encoder validation fixture bootstraps store");
  const auto result = store.publish(
      std::move(*prepared.prepared), PackageCollisionPolicy::Reject,
      ProfileInventorySnapshot{.inventoryGeneration = 1}, validator, {}, {});
  expect(!result.published && catalog.snapshot()->catalogGeneration == 0 &&
             !fs::exists(roots.visiblePackages / "FixtureSkin") &&
             !fs::exists(roots.privateRevisions / revision) &&
             !fs::exists(roots.privateCatalog / "publication-journal.json"),
         "decoder-invalid metadata is rejected before any publication "
         "mutation");
}

void testConfiguredValidationFailureAndCancellationPreserveOldPackage() {
  for (const bool cancelConfigured : {false, true}) {
    TempDirectory temp;
    const SkinStorageRoots roots = rootsBelow(temp.root());
    const auto package = normalizePackageId("FixtureSkin");
    if (!package.package) {
      expect(false, "configured-validation fixture package ID is valid");
      return;
    }
    const fs::path oldSource = temp.root() / "configured-old";
    writeOldTree(oldSource);
    NoAliases aliases;
    SkinArchiveImporter importer(roots, aliases);
    auto oldPrepared =
        importer.prepareFolder(oldSource, *package.package, {}, {});
    SkinPackageCatalog catalog(roots.privateCatalog);
    FakeProfileSnapshots profiles;
    SelectableValidator validator;
    SkinPackageStore store(roots, catalog, aliases, profiles);
    expect(store.recoverBeforeServiceStart().disposition ==
               SkinRecoveryDisposition::Recovered,
           "configured-validation fixture bootstraps store roots");
    auto initial = store.publish(
        std::move(*oldPrepared.prepared), PackageCollisionPolicy::Reject,
        ProfileInventorySnapshot{.inventoryGeneration = 1}, validator, {}, {});
    expect(initial.published && initial.entries.size() == 1,
           "configured-validation fixture publishes old package");
    if (!initial.published || initial.entries.empty()) {
      continue;
    }
    const auto before = store.catalogSnapshot();
    ProfileInventorySnapshot inventory{.inventoryGeneration = 2};
    VersionedSkinProfileSettings selected{
        .profileId =
            SkinProfileId{.opaque = "12345678-1234-1234-1234-123456789abc"},
        .generation = 9};
    selected.settings.selected7KeyEntry = initial.entries.front();
    selected.settings.entries.emplace(initial.entries.front(),
                                      EntryProfileSettings{});
    selected.orientation = PresentationOrientation::Portrait;
    inventory.profiles.push_back(std::move(selected));

    const fs::path replacementSource = temp.root() / "configured-new";
    writeNewTree(replacementSource);
    auto replacement =
        importer.prepareFolder(replacementSource, *package.package, {}, {});
    validator.rejectConfigured = !cancelConfigured;
    validator.cancelConfigured = cancelConfigured;
    auto rejected = store.publish(std::move(*replacement.prepared),
                                  PackageCollisionPolicy::Replace,
                                  std::move(inventory), validator, {}, {});
    expect(!rejected.published,
           cancelConfigured
               ? "selected-profile cancellation rejects replacement"
               : "selected-profile validation failure rejects replacement");
    expect(treeIsOld(roots.visiblePackages / "FixtureSkin") &&
               store.catalogSnapshot()->catalogGeneration ==
                   before->catalogGeneration &&
               store.catalogSnapshot()->entries.front().revisionDigest ==
                   before->entries.front().revisionDigest,
           "selected-profile rejection preserves the whole old tree/catalog");
    if (cancelConfigured) {
      expect(!hasDiagnostic(rejected.diagnostics,
                            "skin_configuration_digest_mismatch"),
             "cancellation remains cancellation without a synthetic digest "
             "integrity diagnostic");
    }
  }
}

void testMismatchedValidatorDigestCannotPublishSelectableOrPrepareActivation() {
  TempDirectory temp;
  const SkinStorageRoots roots = rootsBelow(temp.root());
  const auto package = normalizePackageId("FixtureSkin");
  if (!package.package) {
    expect(false, "digest-mismatch fixture package ID is valid");
    return;
  }
  const fs::path source = temp.root() / "digest-mismatch-source";
  writeText(source / "play/play7.luaskin", "return { type = 0 }");
  NoAliases aliases;
  SkinArchiveImporter importer(roots, aliases);
  auto prepared = importer.prepareFolder(source, *package.package, {}, {});
  if (!prepared.prepared) {
    expect(false, "digest-mismatch fixture prepares a package");
    return;
  }

  SkinPackageCatalog catalog(roots.privateCatalog);
  FakeProfileSnapshots profiles;
  SelectableValidator validator;
  validator.reportedDigestOverride = std::string(64, 'f');
  SkinPackageStore store(roots, catalog, aliases, profiles);
  expect(store.recoverBeforeServiceStart().disposition ==
             SkinRecoveryDisposition::Recovered,
         "digest-mismatch fixture bootstraps storage");
  const auto published = store.publish(
      std::move(*prepared.prepared), PackageCollisionPolicy::Reject,
      ProfileInventorySnapshot{.inventoryGeneration = 1}, validator, {}, {});
  const auto mismatchedCatalog = store.catalogSnapshot();
  expect(published.published && mismatchedCatalog->entries.size() == 1 &&
             mismatchedCatalog->entries.front().validation ==
                 SkinValidationDisposition::Invalid &&
             mismatchedCatalog->entries.front()
                 .validatedConfigurationDigests.empty(),
         "a mismatched validator digest cannot publish a selectable entry or "
         "add a validated digest");

  validator.reportedDigestOverride.reset();
  const auto rescanned = store.rescanVisibleSources(
      {}, {}, ProfileInventorySnapshot{.inventoryGeneration = 2}, validator);
  const auto selectableCatalog = store.catalogSnapshot();
  expect(!rescanned.cancelled && selectableCatalog->entries.size() == 1 &&
             selectableCatalog->entries.front().validation ==
                 SkinValidationDisposition::Selectable7Key,
         "a matching settings digest can make the same immutable revision "
         "selectable on a later scan");
  if (selectableCatalog->entries.empty()) {
    return;
  }

  const SkinEntryId entry = selectableCatalog->entries.front().entry;
  VersionedSkinProfileSettings base{
      .profileId =
          SkinProfileId{.opaque = "12345678-1234-1234-1234-123456789abc"},
      .generation = 1};
  base.settings.gameplayCompatibilityEnabled = true;
  base.settings.selected7KeyEntry = entry;
  base.settings.entries.emplace(entry, validator.reconciledSettings);
  validator.reconciledSettings.filePaths.emplace(
      "Unsafe host path", "/private/var/mobile/secret.png");
  const std::string matchingRawButNoncanonicalDigest =
      validator.currentConfigurationDigest();
  const auto noncanonical =
      store.prepareActivation(base, entry, base.settings, validator, {});
  expect(!noncanonical.prepared &&
             hasDiagnostic(noncanonical.diagnostics,
                           "skin_configuration_digest_mismatch"),
         "matching raw digest cannot admit reconciliation maps that profile "
         "sanitization would change");
  expect(std::ranges::none_of(store.catalogSnapshot()
                                  ->entries.front()
                                  .validatedConfigurationDigests,
                              [&](const std::string &digest) {
                                return digest ==
                                       matchingRawButNoncanonicalDigest;
                              }),
         "a noncanonical raw digest never becomes a durable catalog identity");
  validator.reconciledSettings.filePaths.clear();
  validator.reportedDigestOverride = std::string(64, 'e');
  const auto activation =
      store.prepareActivation(base, entry, base.settings, validator, {});
  expect(!activation.prepared,
         "a mismatched validator digest cannot prepare an activation");
}

void testConfiguredReplacementRejectsMismatchedValidatorDigest() {
  TempDirectory temp;
  const SkinStorageRoots roots = rootsBelow(temp.root());
  const auto package = normalizePackageId("FixtureSkin");
  if (!package.package) {
    expect(false, "configured digest replacement package ID is valid");
    return;
  }
  const fs::path oldSource = temp.root() / "configured-digest-old";
  writeOldTree(oldSource);
  NoAliases aliases;
  SkinArchiveImporter importer(roots, aliases);
  auto oldPrepared =
      importer.prepareFolder(oldSource, *package.package, {}, {});
  SkinPackageCatalog catalog(roots.privateCatalog);
  FakeProfileSnapshots profiles;
  SelectableValidator validator;
  SkinPackageStore store(roots, catalog, aliases, profiles);
  expect(store.recoverBeforeServiceStart().disposition ==
             SkinRecoveryDisposition::Recovered,
         "configured digest replacement fixture bootstraps storage");
  auto initial = store.publish(
      std::move(*oldPrepared.prepared), PackageCollisionPolicy::Reject,
      ProfileInventorySnapshot{.inventoryGeneration = 1}, validator, {}, {});
  if (!initial.published || initial.entries.empty()) {
    expect(false, "configured digest replacement fixture publishes old tree");
    return;
  }
  const auto before = store.catalogSnapshot();
  const SkinEntryId entry = initial.entries.front();

  ProfileInventorySnapshot inventory{.inventoryGeneration = 2};
  VersionedSkinProfileSettings selected{
      .profileId =
          SkinProfileId{.opaque = "12345678-1234-1234-1234-123456789abc"},
      .generation = 7};
  selected.settings.selected7KeyEntry = entry;
  selected.settings.entries.emplace(entry, EntryProfileSettings{});
  selected.orientation = PresentationOrientation::Portrait;
    inventory.profiles.push_back(std::move(selected));

  const fs::path replacementSource = temp.root() / "configured-digest-new";
  writeNewTree(replacementSource);
  auto replacement =
      importer.prepareFolder(replacementSource, *package.package, {}, {});
  validator.useConfiguredDigestOverride = true;
  validator.configuredReportedDigestOverride = std::string(64, 'd');
  const auto rejected = store.publish(std::move(*replacement.prepared),
                                      PackageCollisionPolicy::Replace,
                                      std::move(inventory), validator, {}, {});
  const auto after = store.catalogSnapshot();
  expect(!rejected.published &&
             hasDiagnostic(rejected.diagnostics,
                           "skin_configuration_digest_mismatch"),
         "configured replacement rejects a mismatched validator digest");
  expect(treeIsOld(roots.visiblePackages / "FixtureSkin") &&
             after->catalogGeneration == before->catalogGeneration &&
             after->sourceGeneration == before->sourceGeneration &&
             after->entries.front().revisionDigest ==
                 before->entries.front().revisionDigest &&
             after->entries.front().validatedConfigurationDigests ==
                 before->entries.front().validatedConfigurationDigests,
         "configured digest rejection preserves the exact old tree and "
         "catalog identity");
}

void testSelectedReplacementRebindsEveryMatchingConfiguration(bool live) {
  TempDirectory temp;
  auto roots = rootsBelow(temp.root());
  roots.liveSources = live;
  const auto package = *normalizePackageId("FixtureSkin").package;
  const auto original = temp.root() / "original";
  const auto edited = temp.root() / "edited";
  writeOldTree(original);
  writeNewTree(edited);
  NoAliases aliases;
  FakeProfileSnapshots profiles;
  SelectableValidator validator;
  validator.echoDesired = true;
  SkinPackageCatalog catalog(roots.privateCatalog);
  SkinPackageStore store(roots, catalog, aliases, profiles);
  store.recoverBeforeServiceStart();
  ProfileInventorySnapshot inventory{.inventoryGeneration = 1};
  auto install = [&](const auto &folder) {
    auto prepared = store.prepareFolder(folder, package, {}, {});
    return store.publish(std::move(*prepared.prepared), PackageCollisionPolicy::Replace,
                         inventory, validator, {}, {});
  };
  const auto initial = install(original);
  if (!initial.published || initial.entries.empty()) {
    expect(false, "replacement activation fixture installs");
    return;
  }
  const auto entry = initial.entries.front();
  for (const auto orientation : {PresentationOrientation::Landscape,
                                 PresentationOrientation::Portrait}) {
    VersionedSkinProfileSettings profile{
        .profileId = {.opaque = "12345678-1234-1234-1234-123456789abc"},
        .generation = 3, .orientation = orientation};
    for (const int target : {0, -7}) {
      profile.settings.selectedSkinEntries.emplace(target, entry);
      profile.settings.entriesForTarget(target)[entry].options["Choice"] =
          target + (orientation == PresentationOrientation::Portrait ? 20 : 10);
    }
    profile.settings.sanitize();
    inventory.profiles.push_back(std::move(profile));
  }
  for (const auto &folder : {edited, edited}) {
    expect(install(folder).published, "edited and identical replacements both publish");
    for (const auto &profile : inventory.profiles) {
      for (const int target : {0, -7}) {
        const auto &settings = profile.settings.entriesForTarget(target).at(entry);
        const auto ready = store.acquireValidatedActivation(
            profile.profileId, entry, skinConfigurationDigest(settings), profile.orientation);
        expect(ready.activation && ready.activation->reconciledSettings == settings &&
                   ready.activation->revision.revision().lowercaseSha256 ==
                       catalog.snapshot()->entries.front().revisionDigest,
               "each orientation and mode can immediately acquire the new validated revision");
      }
    }
  }
}

void testReplacementChoiceRecoveryAfterInterruption() {
  TempDirectory temp;
  auto roots = rootsBelow(temp.root());
  roots.liveSources = true;
  const auto package = *normalizePackageId("FixtureSkin").package;
  const auto original = temp.root() / "full";
  const auto reduced = temp.root() / "reduced";
  writeOldTree(original);
  writeNewTree(reduced);
  NoAliases aliases;
  FakeProfileSnapshots profiles;
  SelectableValidator validator;
  validator.echoDesired = true;
  ProfileInventorySnapshot inventory{.inventoryGeneration = 1};
  SkinEntryId entry;
  auto choices = [](int target, PresentationOrientation orientation) {
    const int number = target + (orientation == PresentationOrientation::Landscape ? 10 : 20);
    EntryProfileSettings value;
    value.options["Removed"] = number;
    value.filePaths["Art"] = "image" + std::to_string(number) + ".png";
    value.offsets["Position"] = {.x = number, .y = -number, .a = 31};
    return value;
  };
  auto publish = [&](const auto &folder) {
    SkinPackageCatalog catalog(roots.privateCatalog);
    SkinPackageStore store(roots, catalog, aliases, profiles);
    store.recoverBeforeServiceStart();
    auto prepared = store.prepareFolder(folder, package, {}, {});
    return store.publish(std::move(*prepared.prepared), PackageCollisionPolicy::Replace,
                         inventory, validator, {}, {});
  };
  auto initial = publish(original);
  if (!initial.published || initial.entries.empty()) {
    expect(false, "revision-choice fixture installs");
    return;
  }
  entry = initial.entries.front();
  for (const auto orientation : {PresentationOrientation::Landscape,
                                 PresentationOrientation::Portrait}) {
    VersionedSkinProfileSettings profile{
        .profileId = {.opaque = "12345678-1234-1234-1234-123456789abc"},
        .generation = 4, .orientation = orientation};
    for (const int target : {0, -7}) {
      profile.settings.selectedSkinEntries.emplace(target, entry);
      profile.settings.entriesForTarget(target)[entry] = choices(target, orientation);
    }
    profile.settings.sanitize();
    inventory.profiles.push_back(std::move(profile));
  }
  validator.configuredReconciledSettings = EntryProfileSettings{};
  expect(publish(reduced).published, "replacement can remove options");
  std::vector<fs::path> backups;
  for (const auto &file : fs::directory_iterator(roots.privateCatalog)) {
    if (file.path().filename().string().starts_with("choices-") &&
        file.path().extension() == ".json") {
      backups.push_back(file.path());
    }
  }
  expect(backups.size() == 4, "each scope has a distinct private choice backup");
  for (const auto &path : backups) {
    const auto bytes = readText(path);
    expect(bytes.find("viewport") == std::string::npos &&
               bytes.find(inventory.profiles.front().profileId.opaque) == std::string::npos,
           "choice backup excludes layout and raw profile identity");
    fs::rename(path, path.string() + ".saved");
    fs::create_directory(path);
  }
  if (!backups.empty()) {
    const auto blocked = publish(original);
    expect(!blocked.published &&
               hasDiagnostic(blocked.diagnostics, "skin_package_choice_backup_failed") &&
               treeIsNew(roots.visiblePackages / "FixtureSkin"),
           "a backup write failure preserves the complete installed package");
  }
  for (const auto &path : backups) {
    fs::remove(path);
    fs::rename(path.string() + ".saved", path);
  }
  // A later profile save kept the reduced configuration and changed layout.
  for (auto &profile : inventory.profiles) {
    for (const int target : {0, -7}) {
      auto &value = profile.settings.entriesForTarget(target).at(entry);
      value = {};
      value.viewport.playAreaZoom = 1.25F;
    }
  }
  validator.configuredReconciledSettings.reset();
  expect(publish(original).published, "the exact original revision can be reinstalled");
  // The process stops before activation can update the profile.
  SkinPackageCatalog restartedCatalog(roots.privateCatalog);
  SkinPackageStore restarted(roots, restartedCatalog, aliases, profiles);
  restarted.recoverBeforeServiceStart();
  for (const auto &profile : inventory.profiles) {
    for (const int target : {0, -7}) {
      const auto activation = restarted.prepareActivation(
          profile, entry, profile.settings, validator, {}, target);
      auto expected = choices(target, profile.orientation);
      expected.viewport.playAreaZoom = 1.25F;
      expect(activation.prepared && activation.prepared->activation.reconciledSettings == expected,
             "restart restores only the matching revision and mode's choices, retaining current layout");
    }
  }
  auto other = inventory.profiles.front();
  other.profileId.opaque = "12345678-1234-1234-1234-123456789abd";
  const auto independent = restarted.prepareActivation(other, entry, other.settings, validator, {}, 0);
  expect(independent.prepared && independent.prepared->activation.reconciledSettings.options.empty(),
         "revision preferences never cross profile boundaries");
  const auto &base = inventory.profiles.front();
  auto edited = base.settings;
  edited.entries.at(entry).options["Removed"] = 99;
  const auto intentional = restarted.prepareActivation(base, entry, edited, validator, {}, 0);
  expect(intentional.prepared &&
             intentional.prepared->activation.reconciledSettings == edited.entries.at(entry),
         "an explicit edit takes precedence over a saved revision preference");
}

void testRescanAcceptsSharedOrientationConfiguration() {
  TempDirectory temp;
  const auto roots = rootsBelow(temp.root());
  const auto package = normalizePackageId("FixtureSkin");
  const auto source = temp.root() / "shared-orientation-old";
  writeOldTree(source);
  NoAliases aliases;
  SkinArchiveImporter importer(roots, aliases);
  auto prepared = importer.prepareFolder(source, *package.package, {}, {});
  SkinPackageCatalog catalog(roots.privateCatalog);
  FakeProfileSnapshots profiles;
  SelectableValidator validator;
  SkinPackageStore store(roots, catalog, aliases, profiles);
  expect(store.recoverBeforeServiceStart().disposition == SkinRecoveryDisposition::Recovered,
         "shared orientation rescan fixture recovers");
  auto initial = store.publish(std::move(*prepared.prepared), PackageCollisionPolicy::Reject,
      ProfileInventorySnapshot{.inventoryGeneration = 1}, validator, {}, {});
  if (!initial.published || initial.entries.empty()) {
    expect(false, "shared orientation rescan fixture publishes");
    return;
  }
  const auto before = store.catalogSnapshot();
  const auto entry = initial.entries.front();
  EntryProfileSettings configured;
  configured.options["Fixture Variant"] = 7;
  validator.configuredReconciledSettings = configured;
  ProfileInventorySnapshot inventory{.inventoryGeneration = 2};
  for (const auto orientation : {PresentationOrientation::Landscape,
                                 PresentationOrientation::Portrait}) {
    VersionedSkinProfileSettings selected{
        .profileId = SkinProfileId{.opaque = "12345678-1234-1234-1234-123456789abc"},
        .generation = 11};
    selected.settings.selected7KeyEntry = entry;
    selected.settings.entries.emplace(entry, configured);
    selected.orientation = orientation;
    inventory.profiles.push_back(std::move(selected));
  }
  fs::remove_all(roots.visiblePackages / "FixtureSkin");
  writeNewTree(roots.visiblePackages / "FixtureSkin");
  const auto scanned = store.rescanVisibleSources({}, {}, std::move(inventory), validator);
  const auto after = store.catalogSnapshot();
  expect(!scanned.cancelled && after->entries.size() == 1,
         "shared orientation configuration rescans");
  if (after->entries.empty()) return;
  const auto &updated = after->entries.front();
  expect(updated.revisionDigest != before->entries.front().revisionDigest &&
             !hasDiagnostic(updated.diagnostics, "skin_package_last_known_good_retained"),
         "a repeated valid orientation configuration advances the edited skin revision");
  expect(updated.validatedConfigurationDigests.size() == 2 &&
             std::ranges::count(updated.validatedConfigurationDigests,
                                skinConfigurationDigest(configured)) == 1 &&
             std::ranges::count(updated.validatedConfigurationDigests,
                                validator.currentConfigurationDigest()) == 1,
         "default and shared orientation digests are retained exactly once");
}

void testRescanDigestMismatchRetainsExactLastKnownGoodEntry() {
  for (const bool configuredValidation : {false, true}) {
    TempDirectory temp;
    const SkinStorageRoots roots = rootsBelow(temp.root());
    const auto package = normalizePackageId("FixtureSkin");
    if (!package.package) {
      expect(false, "rescan digest mismatch package ID is valid");
      return;
    }
    const fs::path oldSource = temp.root() / "rescan-digest-old";
    writeOldTree(oldSource);
    NoAliases aliases;
    SkinArchiveImporter importer(roots, aliases);
    auto oldPrepared =
        importer.prepareFolder(oldSource, *package.package, {}, {});
    SkinPackageCatalog catalog(roots.privateCatalog);
    FakeProfileSnapshots profiles;
    SelectableValidator validator;
    SkinPackageStore store(roots, catalog, aliases, profiles);
    expect(store.recoverBeforeServiceStart().disposition ==
               SkinRecoveryDisposition::Recovered,
           "rescan digest mismatch fixture bootstraps storage");
    auto initial = store.publish(
        std::move(*oldPrepared.prepared), PackageCollisionPolicy::Reject,
        ProfileInventorySnapshot{.inventoryGeneration = 1}, validator, {}, {});
    if (!initial.published || initial.entries.empty()) {
      expect(false, "rescan digest mismatch fixture publishes old tree");
      continue;
    }
    const auto before = store.catalogSnapshot();
    const SkinEntryId entry = initial.entries.front();
    ProfileInventorySnapshot inventory{.inventoryGeneration = 2};
    if (configuredValidation) {
      VersionedSkinProfileSettings selected{
          .profileId =
              SkinProfileId{.opaque = "12345678-1234-1234-1234-123456789abc"},
          .generation = 11};
      selected.settings.selected7KeyEntry = entry;
      selected.settings.entries.emplace(entry, EntryProfileSettings{});
      selected.orientation = PresentationOrientation::Portrait;
    inventory.profiles.push_back(std::move(selected));
      validator.useConfiguredDigestOverride = true;
      validator.configuredReportedDigestOverride = std::string(64, 'c');
    } else {
      validator.reportedDigestOverride = std::string(64, 'b');
    }
    fs::remove_all(roots.visiblePackages / "FixtureSkin");
    writeNewTree(roots.visiblePackages / "FixtureSkin");

    const auto scanned =
        store.rescanVisibleSources({}, {}, std::move(inventory), validator);
    const auto after = store.catalogSnapshot();
    expect(!scanned.cancelled && after->entries.size() == 1,
           "digest-mismatched rescan completes with one retained entry");
    if (after->entries.empty()) {
      continue;
    }
    const auto &retained = after->entries.front();
    expect(retained.validation == SkinValidationDisposition::Selectable7Key &&
               retained.revisionDigest ==
                   before->entries.front().revisionDigest &&
               retained.validatedConfigurationDigests ==
                   before->entries.front().validatedConfigurationDigests,
           configuredValidation
               ? "configured rescan mismatch retains exact last-known-good "
                 "revision and digests"
               : "default rescan mismatch retains exact last-known-good "
                 "revision and digests");
    expect(hasDiagnostic(retained.diagnostics,
                         "skin_configuration_digest_mismatch") &&
               hasDiagnostic(retained.diagnostics,
                             "skin_package_last_known_good_retained") &&
               treeIsNew(roots.visiblePackages / "FixtureSkin"),
           "digest mismatch is diagnosed while the manual visible edit "
           "remains untouched");
  }
}

void testTransactionFailureRetainsJournalForRestartRecovery() {
  {
    TempDirectory temp;
    const SkinStorageRoots roots = rootsBelow(temp.root());
    const auto package = normalizePackageId("FixtureSkin");
    if (!package.package) {
      expect(false, "publication rollback fixture package ID is valid");
      return;
    }
    const fs::path oldSource = temp.root() / "rollback-old";
    writeOldTree(oldSource);
    NoAliases aliases;
    SkinArchiveImporter importer(roots, aliases);
    auto oldPrepared =
        importer.prepareFolder(oldSource, *package.package, {}, {});
    SkinPackageCatalog catalog(roots.privateCatalog);
    FakeProfileSnapshots profiles;
    SelectableValidator validator;
    auto store = std::make_unique<SkinPackageStore>(roots, catalog, aliases,
                                                    profiles);
    expect(store->recoverBeforeServiceStart().disposition ==
               SkinRecoveryDisposition::Recovered,
           "publication rollback fixture bootstraps store roots");
    auto initial = store->publish(
        std::move(*oldPrepared.prepared), PackageCollisionPolicy::Reject,
        ProfileInventorySnapshot{.inventoryGeneration = 1}, validator, {}, {});
    expect(initial.published,
           "publication rollback fixture publishes old tree");

    const fs::path newSource = temp.root() / "rollback-new";
    writeNewTree(newSource);
#if defined(_WIN32)
    std::shared_ptr<SharedDeleteWriter> openOldWriter;
#else
    auto openOldWriter = std::make_shared<SharedDeleteWriter>(
        roots.visiblePackages / "FixtureSkin/old-only.txt");
    expect(openOldWriter->isOpen(),
           "publication rollback keeps an old descendant writer open");
#endif
    std::atomic_bool oldBackupMutated{false};
    auto observer = std::make_shared<OneShotThrowingObserver>([&] {
#if defined(_WIN32)
      std::error_code walkError;
      const fs::path backupRoot = roots.visiblePackages.parent_path() /
                                  ".skin-publication-backups";
      for (fs::recursive_directory_iterator iterator(backupRoot, walkError),
           end;
           !walkError && iterator != end; ++iterator) {
        if (iterator->path().filename() == "old-only.txt") {
          writeText(iterator->path(), "corrupted-through-renamed-path");
          oldBackupMutated.store(true, std::memory_order_release);
          break;
        }
      }
#else
      oldBackupMutated.store(
          openOldWriter->overwrite("corrupted-through-open-handle"),
          std::memory_order_release);
#endif
    });
    auto throwingImporter =
        std::make_unique<SkinArchiveImporter>(roots, aliases, observer);
    auto replacement = throwingImporter->prepareFolder(
        newSource, *package.package, {}, {});
    catalog.shutdown();
    bool threw = false;
    try {
      const auto attempted = store->publish(
          std::move(*replacement.prepared), PackageCollisionPolicy::Replace,
          ProfileInventorySnapshot{.inventoryGeneration = 2}, validator, {},
          {});
      (void)attempted;
    } catch (const std::runtime_error &) {
      threw = true;
    }
    if (openOldWriter) {
      openOldWriter->close();
    }
    expect(oldBackupMutated.load(std::memory_order_acquire),
           "open descendant writer corrupts the renamed publication backup");
    expect(
        threw && fs::exists(roots.privateCatalog / "publication-journal.json"),
        "throw after old visible move retains publication recovery evidence");
    expect(treeIsOld(roots.visiblePackages / "FixtureSkin"),
           "best-effort publication rollback restores old visible identity");
    replacement.prepared.reset();
    throwingImporter.reset();
    observer.reset();
    store.reset();
    SkinPackageCatalog restartedCatalog(roots.privateCatalog);
    FakeProfileSnapshots restartedProfiles;
    SkinPackageStore restarted(roots, restartedCatalog, aliases,
                               restartedProfiles);
    const auto restartedRecovery = restarted.recoverBeforeServiceStart();
    if (restartedRecovery.disposition != SkinRecoveryDisposition::Recovered) {
      for (const auto &diagnostic : restartedRecovery.diagnostics) {
        std::cerr << "  publication restart diagnostic " << diagnostic.code
                  << ": " << diagnostic.message << '\n';
      }
    }
    expect(restartedRecovery.disposition == SkinRecoveryDisposition::Recovered,
           "restart consumes retained publication evidence");
    expect(treeIsOld(roots.visiblePackages / "FixtureSkin"),
           "publication restart recovery selects the complete old generation");
  }

  {
    TempDirectory temp;
    const SkinStorageRoots roots = rootsBelow(temp.root());
    const auto package = normalizePackageId("FixtureSkin");
    if (!package.package) {
      expect(false, "removal rollback fixture package ID is valid");
      return;
    }
    const fs::path oldSource = temp.root() / "remove-rollback-old";
    writeOldTree(oldSource);
    NoAliases aliases;
    SkinArchiveImporter importer(roots, aliases);
    auto oldPrepared =
        importer.prepareFolder(oldSource, *package.package, {}, {});
    SkinPackageCatalog catalog(roots.privateCatalog);
    FakeProfileSnapshots profiles;
    SelectableValidator validator;
    std::shared_ptr<SharedDeleteWriter> openOldWriter;
    std::atomic_bool retainedTreeMutated{false};
    auto removalObserver = std::make_shared<RemovalMutationObserver>(
        [&](const fs::path &retainedRoot) {
#if defined(_WIN32)
      writeText(retainedRoot / "old-only.txt",
                "corrupted-through-renamed-path");
      retainedTreeMutated.store(true, std::memory_order_release);
#else
      if (!openOldWriter) {
        return;
      }
      retainedTreeMutated.store(
          openOldWriter->overwrite("corrupted-through-open-handle"),
                                std::memory_order_release);
#endif
    });
    SkinPackageStore store(roots, catalog, aliases, profiles, removalObserver);
    expect(store.recoverBeforeServiceStart().disposition ==
               SkinRecoveryDisposition::Recovered,
           "removal rollback fixture bootstraps store roots");
    expect(store
               .publish(std::move(*oldPrepared.prepared),
                        PackageCollisionPolicy::Reject,
                        ProfileInventorySnapshot{.inventoryGeneration = 1},
                        validator, {}, {})
               .published,
           "removal rollback fixture publishes old tree");
#if !defined(_WIN32)
    openOldWriter = std::make_shared<SharedDeleteWriter>(
        roots.visiblePackages / "FixtureSkin/old-only.txt");
    expect(openOldWriter->isOpen(),
           "removal rollback keeps an old descendant writer open");
#endif
    catalog.shutdown();
    const auto removed = store.removePackage(*package.package, {});
    if (openOldWriter) {
      openOldWriter->close();
    }
    expect(retainedTreeMutated.load(std::memory_order_acquire),
           "open descendant writer corrupts retained removal staging");
    expect(!removed.removed &&
               fs::exists(roots.privateCatalog / "removal-journal.json"),
           "failed removal rollback retains its journal and catalog copies");
    expect(treeIsOld(roots.visiblePackages / "FixtureSkin"),
           "best-effort removal rollback restores old visible identity");
    SkinPackageCatalog restartedCatalog(roots.privateCatalog);
    FakeProfileSnapshots restartedProfiles;
    SkinPackageStore restarted(roots, restartedCatalog, aliases,
                               restartedProfiles);
    expect(restarted.recoverBeforeServiceStart().disposition ==
               SkinRecoveryDisposition::Recovered,
           "restart consumes retained removal rollback evidence");
  }
}

void testGarbageCollectionRejectsLinksAndRetriesQuarantine() {
#if !defined(_WIN32)
  TempDirectory temp;
  const SkinStorageRoots roots = rootsBelow(temp.root());
  fs::create_directories(roots.privateRevisions);
  const fs::path outside = temp.root() / "outside";
  writeText(outside / "keep.txt", "outside");
  const fs::path linkedRoot = roots.privateRevisions / std::string(64, 'a');
  fs::create_directory_symlink(outside, linkedRoot);
  const fs::path nestedLink = roots.privateRevisions / std::string(64, 'b');
  writeText(nestedLink / "file.txt", "candidate");
  fs::create_symlink(outside / "keep.txt", nestedLink / "linked.txt");
  const fs::path stale =
      roots.privateRevisions / (".gc-quarantine/op-" + std::string(32, 'd'));
  writeText(stale / "old.txt", "retry");

  SkinPackageCatalog catalog(roots.privateCatalog);
  FakeProfileSnapshots profiles;
  NoAliases aliases;
  SkinPackageStore store(roots, catalog, aliases, profiles);
  const auto collected = store.collectGarbage();
  expect(collected.revisionsRemoved == 0 && fs::exists(linkedRoot) &&
             fs::exists(nestedLink) && fs::exists(outside / "keep.txt"),
         "GC rejects root and nested links without following or deleting them");
  expect(!fs::exists(stale),
         "GC retries and removes a prior safe quarantine directory");
#endif
}

void testGarbageCollectionNeverUnlinksAnExchangedQuarantinePath() {
#if !defined(_WIN32)
  TempDirectory temp;
  const SkinStorageRoots roots = rootsBelow(temp.root());
  const std::string digest(64, 'c');
  const fs::path candidate = roots.privateRevisions / digest;
  for (int index = 0; index < 2048; ++index) {
    writeText(candidate / ("entry-" + std::to_string(index) + ".txt"),
              "collectible");
  }

  SkinPackageCatalog catalog(roots.privateCatalog);
  FakeProfileSnapshots profiles;
  NoAliases aliases;
  SkinPackageStore store(roots, catalog, aliases, profiles);
  std::atomic_bool collectionFinished{false};
  std::atomic_bool exchanged{false};
  fs::path replacement;
  std::thread attacker([&] {
    const fs::path gcRoot = roots.privateRevisions / ".gc-quarantine";
    while (!collectionFinished.load(std::memory_order_acquire)) {
      std::error_code error;
      for (fs::directory_iterator operation(gcRoot, error), end;
           !error && operation != end; ++operation) {
        const fs::path target = operation->path() / digest;
        const fs::path held = operation->path() / "attacker-held-original";
        if (!fs::exists(target, error) || error) {
          error.clear();
          continue;
        }
        fs::rename(target, held, error);
        if (error) {
          error.clear();
          continue;
        }
        fs::create_directory(target, error);
        if (!error) {
          replacement = target;
          exchanged.store(true, std::memory_order_release);
          return;
        }
      }
      std::this_thread::yield();
    }
  });
  const auto collected = store.collectGarbage();
  collectionFinished.store(true, std::memory_order_release);
  attacker.join();

  expect(exchanged.load(std::memory_order_acquire),
         "GC exchange fixture replaces the quarantined pathname");
  if (exchanged.load(std::memory_order_acquire)) {
    expect(fs::exists(replacement),
           "GC keeps an attacker replacement at the retained pathname");
    expect(collected.revisionsRemoved == 0,
           "GC does not report an exchanged quarantine as deleted");
  }
#endif
}

void testManualInvalidEditRequiresAnImmutableLastKnownGood(bool live) {
  TempDirectory temp;
  auto roots = rootsBelow(temp.root());
  roots.liveSources = live;
  const auto package = normalizePackageId("FixtureSkin");
  if (!package.package) {
    expect(false, "manual-edit fixture package ID is valid");
    return;
  }
  const fs::path source = temp.root() / "manual-edit-source";
  writeText(source / "play/play7.luaskin", "return { type = 0 }");
  NoAliases aliases;
  SkinArchiveImporter importer(roots, aliases);
  auto prepared = importer.prepareFolder(source, *package.package, {}, {});
  SkinPackageCatalog catalog(roots.privateCatalog);
  FakeProfileSnapshots profiles;
  SelectableValidator validator;
  SkinPackageStore store(roots, catalog, aliases, profiles);
  expect(store.recoverBeforeServiceStart().disposition ==
             SkinRecoveryDisposition::Recovered,
         "manual-edit fixture bootstraps store roots");
  auto published = store.publish(
      std::move(*prepared.prepared), PackageCollisionPolicy::Reject,
      ProfileInventorySnapshot{.inventoryGeneration = 1}, validator, {}, {});
  if (!published.published || published.entries.empty()) {
    expect(false, "manual-edit fixture publishes an entry");
    return;
  }
  const SkinEntryId entry = published.entries.front();
  const SkinProfileId profile{.opaque = "12345678-1234-1234-1234-123456789abc"};
  VersionedSkinProfileSettings base{.profileId = profile, .generation = 3};
  base.settings.selected7KeyEntry = entry;
  base.settings.entries.emplace(entry, EntryProfileSettings{});
  validator.setConfigurationVariant(2);
  const std::string activatedDigest = validator.currentConfigurationDigest();
  auto activation =
      store.prepareActivation(base, entry, base.settings, validator, {});
  FakeProfileOwner owner(base);
  owner.persisted = true;
  const auto begun = store.beginPreparedActivationCommit(
      std::move(*activation.prepared), owner);
  const auto committed =
      store.pollPreparedActivationCommit(begun.ticket, owner);
  expect(committed.disposition ==
             ActivationCommitDisposition::ActivatedRequested,
         "manual-edit fixture activates a validated revision");

  writeText(roots.visiblePackages / "FixtureSkin/play/play7.luaskin",
            "return invalid manual edit");
  validator.disposition = SkinValidationDisposition::Invalid;
  for (int attempt = 0; attempt < 24; ++attempt) {
    if (attempt == 6) {
      writeOldTree(roots.visiblePackages / "OtherSkin");
    }
    const auto invalidScan = store.rescanVisibleSources(
        {}, {}, ProfileInventorySnapshot{.inventoryGeneration = 2, .profiles = {base}}, validator);
    const auto current = catalog.snapshot();
    const auto row = std::ranges::find(current->entries, entry, &SkinCatalogEntrySnapshot::entry);
    if (!invalidScan.sourceGeneration || row == current->entries.end() ||
        (attempt >= 6 && current->packages.size() != 2)) {
      expect(false, "repeated invalid rescans still publish unrelated packages");
      break;
    }
    if (row->diagnostics.size() != (live ? 1 : 2) ||
        !hasDiagnostic(row->diagnostics, "invalid_edit") ||
        hasDiagnostic(row->diagnostics, "skin_package_last_known_good_retained") == live) {
      expect(false, "rescan diagnostics are fresh, deduplicated and accurate about retained bytes");
      break;
    }
    expect((row->validation == SkinValidationDisposition::Invalid) == live &&
               row->validatedConfigurationDigests.empty() == live,
           "only immutable revisions can keep their validation after an invalid edit");
  }
  expect(store.acquireValidatedActivation(profile, entry, activatedDigest)
             .activation.has_value() != live,
         "invalid manual edits keep only an immutable last-known-good activation");
  expect(readText(roots.visiblePackages / "FixtureSkin/play/play7.luaskin") ==
             "return invalid manual edit",
         "invalid manual edit remains user-visible and diagnosed");

  writeText(roots.visiblePackages / "FixtureSkin/play/play7.luaskin",
            "return { type = 0, generation = 'valid-new' }");
  validator.disposition = SkinValidationDisposition::Selectable7Key;
  validator.setConfigurationVariant(3);
  const auto validScan = store.rescanVisibleSources(
      {}, {}, ProfileInventorySnapshot{.inventoryGeneration = 3}, validator);
  expect(!validScan.cancelled &&
             !store.acquireValidatedActivation(profile, entry, activatedDigest)
                  .activation,
         "valid manual revision advance invalidates the stale activation");

  fs::remove_all(roots.visiblePackages / "FixtureSkin");
  (void)store.rescanVisibleSources(
      {}, {}, ProfileInventorySnapshot{.inventoryGeneration = 4}, validator);
  expect(!store.acquireValidatedActivation(profile, entry, activatedDigest)
              .activation,
         "manual package deletion immediately hides activation from new "
         "sessions");
}

void testReplacementPublishesExactlyTheNewWholePackage() {
  TempDirectory temp;
  const SkinStorageRoots roots = rootsBelow(temp.root());
  const auto package = normalizePackageId("FixtureSkin");
  expect(package.package.has_value(), "synthetic package ID is valid");
  if (!package.package) {
    return;
  }

  writeText(roots.visiblePackages / "FixtureSkin/old-only.txt", "old");
  const fs::path source = temp.root() / "picked-folder";
  writeText(source / "play/play7.luaskin", "return { type = 0 }");
  writeText(source / "new-only.txt", "new");

  NoAliases aliases;
  SkinArchiveImporter importer(roots, aliases);
  auto prepared = importer.prepareFolder(source, *package.package, {}, {});
  expect(prepared.prepared.has_value(),
         "Task 6 prepares the replacement candidate");
  if (!prepared.prepared) {
    for (const auto &diagnostic : prepared.diagnostics) {
      std::cerr << "  prepare diagnostic " << diagnostic.code << ": "
                << diagnostic.message << '\n';
    }
    return;
  }

  SkinPackageCatalog catalog(roots.privateCatalog);
  FakeProfileSnapshots profiles;
  SelectableValidator validator;
  SkinPackageStore store(roots, catalog, aliases, profiles);
  auto result = store.publish(
      std::move(*prepared.prepared), PackageCollisionPolicy::Replace,
      ProfileInventorySnapshot{.inventoryGeneration = 1}, validator, {}, {});

  expect(result.published, "whole-package replacement publishes");
  expect(!fs::exists(roots.visiblePackages / "FixtureSkin/old-only.txt"),
         "replacement never merges an old-only file");
  expect(readText(roots.visiblePackages / "FixtureSkin/new-only.txt") == "new",
         "replacement exposes the complete new package");
  for (const auto &diagnostic : result.diagnostics) {
    expect(diagnostic.message.find(temp.root().string()) == std::string::npos,
           "publish diagnostics do not expose a raw host path");
  }
}

void testBoundedActivationCatalogPreservesSelectedConfigurations() {
  TempDirectory temp;
  auto roots = rootsBelow(temp.root());
  roots.liveSources = true;
  NoAliases aliases;
  FakeProfileSnapshots profiles;
  SelectableValidator validator;
  writeOldTree(roots.visiblePackages / "FixtureSkin");
  SkinEntryId entry;
  {
    SkinPackageCatalog catalog(roots.privateCatalog);
    SkinPackageStore store(roots, catalog, aliases, profiles);
    store.recoverBeforeServiceStart();
    store.rescanVisibleSources({}, {}, {}, validator);
    if (catalog.snapshot()->entries.empty()) {
      expect(false, "bounded activation test discovers a live skin");
      return;
    }
    entry = catalog.snapshot()->entries.front().entry;
  }
  const auto path = roots.privateCatalog / "catalog.json";
  auto full = nlohmann::json::parse(readText(path));
  auto &digests = full["entries"][0]["validatedConfigurationDigests"];
  digests = nlohmann::json::array();
  for (int i = 0; i < 256; ++i) {
    validator.setConfigurationVariant(i);
    digests.push_back(validator.currentConfigurationDigest());
    auto &selection = profiles.selectedProfiles.emplace_back();
    selection.profileId.opaque = "profile-" + std::to_string(i);
    selection.orientation = PresentationOrientation::Portrait;
    if (i == 0) {
      selection.settings.selected7KeyEntry = entry;
    } else {
      selection.settings.selectedSkinEntries.emplace(0, entry);
    }
    selection.settings.entries.emplace(entry, validator.reconciledSettings);
  }
  validator.setConfigurationVariant(300);
  const auto requested = validator.currentConfigurationDigest();
  VersionedSkinProfileSettings base{.profileId = {.opaque = "active"}, .generation = 42};
  base.settings.selectedSkinEntries.emplace(0, entry);
  base.settings.entries.emplace(entry, validator.reconciledSettings);
  base.settings.sanitize();
  for (const bool allSelected : {true, false}) {
    writeText(path, full.dump());
    if (!allSelected) {
      profiles.selectedProfiles.resize(2);
    }
    SkinPackageCatalog catalog(roots.privateCatalog);
    SkinPackageStore store(roots, catalog, aliases, profiles);
    expect(store.recoverBeforeServiceStart().disposition == SkinRecoveryDisposition::Recovered,
           "legacy 256-configuration catalog still opens");
    auto validation = store.prepareActivation(base, entry, base.settings, validator, {});
    FakeProfileOwner owner(base);
    owner.persisted = true;
    auto admitted = validation.prepared
                        ? store.beginPreparedActivationCommit(std::move(*validation.prepared), owner)
                        : CommitActivationResult{};
    if (allSelected) {
      expect(!admitted.ticket && !owner.pending,
             "a full catalog with no unreferenced configurations rejects before saving");
      continue;
    }
    const auto committed = store.pollPreparedActivationCommit(admitted.ticket, owner);
    expect(committed.disposition == ActivationCommitDisposition::ActivatedRequested &&
               store.acquireValidatedActivation(base.profileId, entry, requested).activation,
           "a previously saved 257th configuration activates without a retry loop");
    const auto snapshot = catalog.snapshot();
    const auto &kept = snapshot->entries.front().validatedConfigurationDigests;
    expect(kept.size() <= 256 &&
               std::ranges::find(kept, digests[0].get<std::string>()) != kept.end() &&
               std::ranges::find(kept, digests[1].get<std::string>()) != kept.end(),
           "trimming stale hashes preserves other profiles and orientations");
  }
  SkinPackageCatalog reopened(roots.privateCatalog);
  SkinPackageStore restored(roots, reopened, aliases, profiles);
  restored.recoverBeforeServiceStart();
  const auto snapshot = reopened.snapshot();
  expect(!snapshot->entries.empty() &&
             std::ranges::find(snapshot->entries.front().validatedConfigurationDigests, requested) !=
                 snapshot->entries.front().validatedConfigurationDigests.end(),
         "validated activation remains admitted after restarting");
}

void testActivationCommitRemovalAndLeaseAwareGarbageCollection() {
  TempDirectory temp;
  const SkinStorageRoots roots = rootsBelow(temp.root());
  const auto package = normalizePackageId("FixtureSkin");
  if (!package.package) {
    expect(false, "activation fixture package ID is valid");
    return;
  }
  const fs::path source = temp.root() / "activation-source";
  writeText(source / "play/play7.luaskin", "return { type = 0 }");
  NoAliases aliases;
  SkinArchiveImporter importer(roots, aliases);
  auto candidate = importer.prepareFolder(source, *package.package, {}, {});
  expect(candidate.prepared.has_value(),
         "activation fixture prepares a package");
  if (!candidate.prepared) {
    return;
  }
  SkinPackageCatalog catalog(roots.privateCatalog);
  FakeProfileSnapshots profiles;
  SelectableValidator validator;
  validator.skinType = 1;
  SkinPackageStore store(roots, catalog, aliases, profiles);
  expect(store.recoverBeforeServiceStart().disposition ==
             SkinRecoveryDisposition::Recovered,
         "activation fixture bootstraps the store");
  auto published = store.publish(
      std::move(*candidate.prepared), PackageCollisionPolicy::Reject,
      ProfileInventorySnapshot{.inventoryGeneration = 1}, validator, {}, {});
  expect(published.published && published.entries.size() == 1,
         "activation fixture publishes one validated entry");
  if (!published.published || published.entries.empty()) {
    return;
  }
  const SkinEntryId entry = published.entries.front();
  validator.setConfigurationVariant(2);
  const std::string activationDigest = validator.currentConfigurationDigest();
  VersionedSkinProfileSettings base{
      .profileId =
          SkinProfileId{.opaque = "12345678-1234-1234-1234-123456789abc"},
      .generation = 4};
  base.settings.selectedGameplayEntries.emplace(1, entry);
  base.settings.entries.emplace(entry, EntryProfileSettings{});
  SkinProfileSettings candidateSettings = base.settings;
  auto activation =
      store.prepareActivation(base, entry, candidateSettings, validator, {});
  expect(activation.prepared.has_value(),
         "activation preparation validates without mutating store state");
  expect(activation.prepared &&
             activation.prepared->candidateProfileSettings
                     .selectedGameplayEntries.at(1) == entry &&
             !activation.prepared->candidateProfileSettings.selected7KeyEntry,
         "activation preparation retains the matching non-7K trait selection");
  expect(
      !store.acquireValidatedActivation(base.profileId, entry, activationDigest)
           .activation,
      "prepared activation is unavailable before durable profile save");
  if (!activation.prepared) {
    return;
  }
  FakeProfileOwner owner(base);
  auto begun = store.beginPreparedActivationCommit(
      std::move(*activation.prepared), owner);
  expect(begun.disposition == ActivationCommitDisposition::PendingProfileSave &&
             begun.ticket != 0,
         "activation commit retains a distinct nonzero Store ticket");
  expect(store.pollPreparedActivationCommit(begun.ticket, owner).disposition ==
             ActivationCommitDisposition::PendingProfileSave,
         "pending owner save retains the old activation");
  owner.persisted = true;
  auto committed = store.pollPreparedActivationCommit(begun.ticket, owner);
  expect(committed.disposition ==
                 ActivationCommitDisposition::ActivatedRequested &&
             committed.activation.has_value(),
         "persisted owner save performs the activation CAS");
  expect(owner.acknowledgements == 1,
         "Store acknowledges the exact owner ticket once after CAS");
  auto acquired =
      store.acquireValidatedActivation(base.profileId, entry, activationDigest);
  expect(acquired.activation.has_value(),
         "exact profile-entry-configuration activation can be cloned");
  const auto &validatedDigests =
      store.catalogSnapshot()->entries.front().validatedConfigurationDigests;
  expect(std::ranges::find(validatedDigests, activationDigest) !=
             validatedDigests.end(),
         "activation CAS publishes a newly validated configuration digest");
  const auto repeatedTerminal =
      store.pollPreparedActivationCommit(begun.ticket, owner);
  expect(repeatedTerminal.disposition ==
             ActivationCommitDisposition::RetainedPrevious,
         "polling a terminal Store ticket again reports it as unknown");
  expect(owner.acknowledgements == 1,
         "polling a terminal Store ticket cannot acknowledge twice");

  auto portraitBase = base;
  portraitBase.orientation = PresentationOrientation::Portrait;
  validator.setConfigurationVariant(9);
  const auto portraitDigest = validator.currentConfigurationDigest();
  auto portraitPrepared = store.prepareActivation(portraitBase, entry, candidateSettings, validator, {});
  expect(portraitPrepared.prepared && portraitPrepared.prepared->orientation == PresentationOrientation::Portrait,
         "prepared activation captures portrait independently of content digest");
  if (portraitPrepared.prepared) {
    FakeProfileOwner portraitOwner(portraitBase);
    auto portraitCommit = store.beginPreparedActivationCommit(std::move(*portraitPrepared.prepared), portraitOwner);
    portraitOwner.persisted = true;
    store.pollPreparedActivationCommit(portraitCommit.ticket, portraitOwner);
    expect(store.acquireValidatedActivation(base.profileId, entry, activationDigest).activation &&
               store.acquireValidatedActivation(base.profileId, entry, portraitDigest, PresentationOrientation::Portrait).activation &&
               !store.acquireValidatedActivation(base.profileId, entry, portraitDigest).activation,
           "portrait activation retains landscape and cannot be acquired in the wrong orientation");
  }

  const auto prepareDigest = [&](char digit) {
    validator.setConfigurationVariant(static_cast<unsigned char>(digit));
    return store.prepareActivation(base, entry, candidateSettings, validator,
                                   {});
  };
  {
    auto generationChanged = prepareDigest('3');
    expect(generationChanged.prepared.has_value(),
           "generation-change activation fixture prepares");
    if (generationChanged.prepared) {
      FakeProfileOwner changedOwner(base);
      changedOwner.terminalStatus =
          SkinProfileCommitResult::Status::GenerationChanged;
      const auto started = store.beginPreparedActivationCommit(
          std::move(*generationChanged.prepared), changedOwner);
      const auto terminal =
          store.pollPreparedActivationCommit(started.ticket, changedOwner);
      expect(terminal.disposition ==
                 ActivationCommitDisposition::ProfileGenerationChanged,
             "owner generation change retains the previous activation");
      (void)store.pollPreparedActivationCommit(started.ticket, changedOwner);
      expect(changedOwner.acknowledgements == 1,
             "owner generation-change ticket is acknowledged exactly once");
    }
  }
  {
    auto retryable = prepareDigest('4');
    expect(retryable.prepared.has_value(),
           "retryable-failure activation fixture prepares");
    if (retryable.prepared) {
      FakeProfileOwner retryOwner(base);
      retryOwner.terminalStatus =
          SkinProfileCommitResult::Status::RetryableFailure;
      const auto started = store.beginPreparedActivationCommit(
          std::move(*retryable.prepared), retryOwner);
      const auto terminal =
          store.pollPreparedActivationCommit(started.ticket, retryOwner);
      expect(terminal.disposition ==
                     ActivationCommitDisposition::RetainedPrevious &&
                 !terminal.diagnostics.empty(),
             "retryable owner failure retains activation and its diagnostic");
      (void)store.pollPreparedActivationCommit(started.ticket, retryOwner);
      expect(retryOwner.acknowledgements == 1,
             "retryable owner ticket is acknowledged exactly once");
    }
  }
  {
    auto throwingPoll = prepareDigest('5');
    expect(throwingPoll.prepared.has_value(),
           "throwing-poll activation fixture prepares");
    if (throwingPoll.prepared) {
      FakeProfileOwner throwingOwner(base);
      throwingOwner.throwPollOnce = true;
      throwingOwner.persisted = true;
      const auto started = store.beginPreparedActivationCommit(
          std::move(*throwingPoll.prepared), throwingOwner);
      const auto retry =
          store.pollPreparedActivationCommit(started.ticket, throwingOwner);
      expect(retry.disposition ==
                     ActivationCommitDisposition::PendingProfileSave &&
                 !retry.diagnostics.empty(),
             "a throwing owner poll leaves the Store ticket retryable");
      const auto terminal =
          store.pollPreparedActivationCommit(started.ticket, throwingOwner);
      expect(terminal.disposition ==
                 ActivationCommitDisposition::ActivatedRequested,
             "a later owner poll completes after a transient exception");
      expect(throwingOwner.acknowledgements == 1,
             "throwing owner poll is acknowledged only after terminal CAS");
    }
  }
  {
    auto raced = prepareDigest('6');
    expect(raced.prepared.has_value(), "post-save race activation prepares");
    if (raced.prepared) {
      FakeProfileOwner racedOwner(base);
      racedOwner.persisted = true;
      const auto started = store.beginPreparedActivationCommit(
          std::move(*raced.prepared), racedOwner);
      const auto rescanned = store.rescanVisibleSources(
          {}, {}, ProfileInventorySnapshot{.inventoryGeneration = 1},
          validator);
      expect(!rescanned.retryableInventoryRace,
             "post-save race fixture advances the source generation");
      const auto terminal =
          store.pollPreparedActivationCommit(started.ticket, racedOwner);
      expect(terminal.disposition ==
                 ActivationCommitDisposition::ProfileCommittedNeedsRevalidation,
             "source race after profile save requests revalidation");
      (void)store.pollPreparedActivationCommit(started.ticket, racedOwner);
      expect(racedOwner.acknowledgements == 1,
             "post-save source race acknowledges exactly once");
    }
  }
  {
    auto throwingBegin = prepareDigest('7');
    expect(throwingBegin.prepared.has_value(),
           "throwing-begin activation fixture prepares");
    if (throwingBegin.prepared) {
      FakeProfileOwner throwingOwner(base);
      throwingOwner.throwBegin = true;
      const auto rejected = store.beginPreparedActivationCommit(
          std::move(*throwingBegin.prepared), throwingOwner);
      expect(rejected.ticket == 0 && !rejected.diagnostics.empty(),
             "throwing owner begin erases the preallocated Store ticket");
      expect(throwingOwner.acknowledgements == 0,
             "unadmitted throwing owner begin is never acknowledged");
    }
  }

  auto removed = store.removePackage(*package.package, {});
  expect(removed.removed && !fs::exists(roots.visiblePackages / "FixtureSkin"),
         "explicit removal hides discovery and removes activation keys");
  std::error_code reservationError;
  expect(fs::is_empty(roots.privateCatalog / ".operation-reservations",
                      reservationError) &&
             !reservationError,
         "successful removal releases its exclusive operation reservation");
  expect(
      !store.acquireValidatedActivation(base.profileId, entry, activationDigest)
           .activation,
      "removed package cannot start a new skin session");
  expect(store.collectGarbage().revisionsRemoved == 0,
         "a cloned active revision lease prevents garbage collection");
  acquired.activation.reset();
  committed.activation.reset();
  const auto collected = store.collectGarbage();
  expect(collected.revisionsRemoved == 1,
         "the final released revision lease makes the revision collectible");
}

void testActivationCommitRetainsOtherSelectedTraitActivation() {
  TempDirectory temp;
  const SkinStorageRoots roots = rootsBelow(temp.root());
  const auto firstPackage = normalizePackageId("FirstTraitSkin");
  const auto secondPackage = normalizePackageId("SecondTraitSkin");
  if (!firstPackage.package || !secondPackage.package) {
    expect(false, "multi-trait activation fixture package IDs are valid");
    return;
  }

  NoAliases aliases;
  SkinArchiveImporter importer(roots, aliases);
  SkinPackageCatalog catalog(roots.privateCatalog);
  FakeProfileSnapshots profiles;
  SelectableValidator validator;
  SkinPackageStore store(roots, catalog, aliases, profiles);
  expect(store.recoverBeforeServiceStart().disposition ==
             SkinRecoveryDisposition::Recovered,
         "multi-trait activation fixture bootstraps the store");

  const auto publish = [&](const SkinPackageId &package,
                           const fs::path &source, int skinType) {
    writeText(source / "play/main.luaskin",
              "return { type = " + std::to_string(skinType) + " }");
    validator.skinType = skinType;
    auto prepared = importer.prepareFolder(source, package, {}, {});
    if (!prepared.prepared) {
      expect(false, "multi-trait fixture prepares its package");
      return PublishPackageResult{};
    }
    return store.publish(std::move(*prepared.prepared),
                         PackageCollisionPolicy::Reject,
                         ProfileInventorySnapshot{.inventoryGeneration = 1},
                         validator, {}, {});
  };

  const auto firstPublished =
      publish(*firstPackage.package, temp.root() / "first-source", 0);
  const auto secondPublished =
      publish(*secondPackage.package, temp.root() / "second-source", 1);
  expect(firstPublished.published && firstPublished.entries.size() == 1 &&
             secondPublished.published && secondPublished.entries.size() == 1,
         "multi-trait fixture publishes both selected gameplay entries");
  if (!firstPublished.published || firstPublished.entries.size() != 1 ||
      !secondPublished.published || secondPublished.entries.size() != 1) {
    return;
  }

  const SkinEntryId firstEntry = firstPublished.entries.front();
  const SkinEntryId secondEntry = secondPublished.entries.front();
  VersionedSkinProfileSettings base{
      .profileId =
          SkinProfileId{.opaque = "12345678-1234-1234-1234-123456789abc"},
      .generation = 4};
  base.settings.selectedGameplayEntries.emplace(0, firstEntry);
  base.settings.selectedGameplayEntries.emplace(1, secondEntry);
  base.settings.entries.emplace(firstEntry, EntryProfileSettings{});
  base.settings.entries.emplace(secondEntry, EntryProfileSettings{});
  FakeProfileOwner owner(base);
  owner.persisted = true;

  const auto activate = [&](const SkinEntryId &entry, int skinType) {
    validator.skinType = skinType;
    const auto current = owner.snapshot(base.profileId);
    auto prepared = store.prepareActivation(current, entry, current.settings,
                                            validator, {});
    expect(prepared.prepared.has_value(),
           "each selected trait prepares a durable activation");
    if (!prepared.prepared) {
      return std::optional<ValidatedSkinActivation>{};
    }
    const auto begun = store.beginPreparedActivationCommit(
        std::move(*prepared.prepared), owner);
    expect(begun.disposition == ActivationCommitDisposition::PendingProfileSave &&
               begun.ticket != 0,
           "each selected trait activation is admitted for profile save");
    if (begun.ticket == 0) {
      return std::optional<ValidatedSkinActivation>{};
    }
    auto committed = store.pollPreparedActivationCommit(begun.ticket, owner);
    expect(committed.disposition == ActivationCommitDisposition::ActivatedRequested &&
               committed.activation,
           "each selected trait activation commits successfully");
    return std::move(committed.activation);
  };

  const auto firstActivation = activate(firstEntry, 0);
  const auto secondActivation = activate(secondEntry, 1);
  if (!firstActivation || !secondActivation) {
    return;
  }
  expect(store.acquireValidatedActivation(base.profileId, firstEntry,
                                          firstActivation->configurationDigest)
                 .activation &&
             store.acquireValidatedActivation(base.profileId, secondEntry,
                                              secondActivation
                                                  ->configurationDigest)
                 .activation,
         "committing one selected trait retains the other selected trait's "
         "activation");
}

static_assert(!std::is_copy_constructible_v<ValidatedSkinActivation>);
static_assert(!std::is_copy_constructible_v<SkinDeferredCleanup>);
static_assert(!std::is_copy_constructible_v<SkinProfileMutationBarrier>);
static_assert(std::is_move_constructible_v<SkinDeferredCleanup>);
static_assert(std::is_move_constructible_v<SkinProfileMutationBarrier>);
} // namespace

int main(int argc, char **argv) {
  testFakeProviderFenceReleasesExactlyOnce();
  if (argc == 2 && std::string_view(argv[1]) == "--fence-only") {
    return failures == 0 ? 0 : 1;
  }
  testRecoveryFixtureDigestsBindPhysicalBytes();
  testCatalogJournalReplayAtEveryDurabilityBoundary();
  testCreateJournalRestoresAbsenceOrCompleteNewPackage();
  testCorruptNewCatalogFallsBackToCompleteOldGeneration();
  testRecoveryRejectsRepeatedBootstrapOwnership();
  testRecoveryRejectsOverlappingBootstrapOwnership();
  testMalformedAndOversizedCatalogFailBootstrap();
  testRemovalJournalRecoversOldAndNewGenerations();
  testLiveJournalRecoveryWithoutRevisionCopies();
  testRemovalRecoveryRetainsIntentWhenOwnedCleanupCannotFinish();
  testStableRevisionRestoresCorruptedTransactionCopies();
  testIntentOnlyRecoveryNeedsNoUnjournaledCatalogArtifacts();
  testOperationNamesDoNotReusePreseededPriorProcessArtifacts();
  testBootstrapCleansOnlyBoundedRecognizableOwnedArtifacts();
  testInventoryFenceAndDescendantEditReturnPreparedWithoutMutation();
  testMixedFormatCandidatesPublishOnlyValidatedGameplayHeaders();
  testNormalizedPhysicalCollisionsRejectOrReplaceAsOnePackage();
  testAmbiguousPhysicalCollisionCannotPersistDuplicateCatalogIdentity();
  testRescanIgnoresLegacyRuntimeDirectory();
  testRescanFollowsVisiblePackageDirectorySymlink();
  testRescanAcceptsVisibleEditDuringValidation();
  testDirectoryPublicationFallbackPreservesRecoveryStates();
  testLiveSourceStorageBelowSearchOnlyParent();
  testRecoveryStillRejectsLinkedStorageAncestor();
  testLiveSourceRecoveryUsesCatalogMetadataWithoutRevisionCopies();
  testUnpublishedImportsStayOutOfRescanAndCommittedBackupsAreReleased();
  testLiveSourceImportPublishesOnlyIntoDocumentsSkins();
  testLiveSourceStartupMigratesOnlyLegacyCatalogMetadata();
  testEncoderInvalidSnapshotPerformsZeroPublicationMutation();
  testConfiguredValidationFailureAndCancellationPreserveOldPackage();
  testMismatchedValidatorDigestCannotPublishSelectableOrPrepareActivation();
  testConfiguredReplacementRejectsMismatchedValidatorDigest();
  testSelectedReplacementRebindsEveryMatchingConfiguration(true);
  testSelectedReplacementRebindsEveryMatchingConfiguration(false);
  testReplacementChoiceRecoveryAfterInterruption();
  testRescanDigestMismatchRetainsExactLastKnownGoodEntry();
  testRescanAcceptsSharedOrientationConfiguration();
  testTransactionFailureRetainsJournalForRestartRecovery();
  testGarbageCollectionRejectsLinksAndRetriesQuarantine();
  testGarbageCollectionNeverUnlinksAnExchangedQuarantinePath();
  testManualInvalidEditRequiresAnImmutableLastKnownGood(false);
  testManualInvalidEditRequiresAnImmutableLastKnownGood(true);
  testReplacementPublishesExactlyTheNewWholePackage();
  testActivationCommitRemovalAndLeaseAwareGarbageCollection();
  testBoundedActivationCatalogPreservesSelectedConfigurations();
  testActivationCommitRetainsOtherSelectedTraitActivation();

  if (failures != 0) {
    std::cerr << failures << " skin package store assertion(s) failed\n";
  }
  return failures == 0 ? 0 : 1;
}
