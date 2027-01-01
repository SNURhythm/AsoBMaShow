#include "SkinPackageStore.h"

#include "../SkinTargetTraits.h"

#include "../../AtomicFile.h"
#include "../../FileChecksum.h"
#include "../../targets.h"
#include "../GameplaySkinTraits.h"
#include "../beatoraja/GameplaySkinSourceFormat.h"
#include "SkinPackageMetadata.h"
#include "SkinPathPolicy.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <random>
#include <ranges>
#include <set>
#include <span>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <fcntl.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__linux__)
#include <linux/fs.h>
#include <sys/syscall.h>
#endif
#endif

#include "SkinDirectoryTraversal.h"
#include "SkinDirectoryRename.h"
#include "SkinIOSFileOpenCompatibility.h"

namespace skin {
namespace {

namespace fs = std::filesystem;
using Json = nlohmann::json;
using OrderedJson = nlohmann::ordered_json;
constexpr int kJournalSchemaVersion = 1;

// SkinConfiguration walks the authored tree and loads its headers without a
// package-size, file-count, or Lua/resource preflight policy.  Discovery and
// import must therefore use the same source-compatible policy; a type cannot
// be known until after that work has completed.
constexpr SkinSafetyPolicy beatorajaSourceCompatibilityPolicy() noexcept {
  return SkinSafetyPolicy(SkinSafetyLevel::Unrestricted);
}

struct PublicationJournal {
  std::string operationId;
  std::string phase;
  SkinPackageId package;
  std::string destinationDirectory;
  std::string oldVisibleDirectory;
  std::string visibleStagingToken;
  std::string visibleBackupToken;
  bool oldPresent = true;
  std::string oldTreeDigest;
  std::string newTreeDigest;
  std::string oldRevisionDigest;
  std::string newRevisionDigest;
  std::string oldRevisionStagingToken;
  std::string revisionStagingToken;
  std::string catalogFileName;
  std::string catalogStagingToken;
  std::string catalogBackupToken;
  std::uint64_t oldCatalogGeneration = 0;
  std::uint64_t newCatalogGeneration = 0;
  std::uint64_t oldSourceGeneration = 0;
  std::uint64_t newSourceGeneration = 0;
  std::string oldCatalogDigest;
  std::string newCatalogDigest;
};

struct RemovalJournal {
  std::string operationId;
  SkinPackageId package;
  std::string retainedToken;
  std::string oldTreeDigest;
  std::string oldRevisionDigest;
  std::string oldRevisionStagingToken;
  std::string catalogStagingToken;
  std::string catalogBackupToken;
  std::uint64_t oldCatalogGeneration = 0;
  std::uint64_t newCatalogGeneration = 0;
  std::uint64_t oldSourceGeneration = 0;
  std::uint64_t newSourceGeneration = 0;
  std::string oldCatalogDigest;
  std::string newCatalogDigest;
};

SkinDiagnostic storeDiagnostic(std::string code, std::string message) {
  return {.code = std::move(code),
          .message = std::move(message),
          .severity = DiagnosticSeverity::Error};
}

bool getString(const Json &object, std::string_view name, std::string &value) {
  const auto iterator = object.find(std::string(name));
  if (iterator == object.end() || !iterator->is_string()) {
    return false;
  }
  value = iterator->get<std::string>();
  return true;
}

bool safeToken(std::string_view token) {
#if defined(_WIN32)
  if (token.find(':') != std::string_view::npos || token.ends_with('.') ||
      token.ends_with(' ')) {
    return false;
  }
#endif
  return !token.empty() && token != "." && token != ".." &&
         token.find('\0') == std::string_view::npos &&
         token.find('/') == std::string_view::npos &&
         token.find('\\') == std::string_view::npos &&
         token.size() <= SkinPackagePolicy::maxPathBytes;
}

std::string filenameUtf8(const fs::path &path) {
  const auto value = path.filename().generic_u8string();
  return {reinterpret_cast<const char *>(value.data()), value.size()};
}

bool lowercaseSha256(std::string_view digest) {
  return digest.size() == 64 &&
         std::ranges::all_of(digest, [](unsigned char character) {
           return (character >= '0' && character <= '9') ||
                  (character >= 'a' && character <= 'f');
         });
}

bool failClosedMismatchedConfigurationDigest(const SkinEntryId &entry,
                                             SkinValidationResult &validation) {
  if (validation.cancelled ||
      validation.disposition != SkinValidationDisposition::SelectableGameplay) {
    return false;
  }

  bool sanitizeIdempotent = false;
  if (validation.reconciledSettings) {
    SkinProfileSettings sanitized;
    sanitized.entries.emplace(entry, *validation.reconciledSettings);
    sanitized.sanitize();
    const auto retained = sanitized.entries.find(entry);
    sanitizeIdempotent = retained != sanitized.entries.end() &&
                         retained->second == *validation.reconciledSettings;
  }
  if (sanitizeIdempotent && lowercaseSha256(validation.configurationDigest) &&
      validation.configurationDigest ==
          skinConfigurationDigest(*validation.reconciledSettings)) {
    return false;
  }
  validation.disposition = SkinValidationDisposition::Invalid;
  validation.reconciledSettings.reset();
  validation.metadata.reset();
  validation.configurationDigest.clear();
  validation.diagnostics.push_back(storeDiagnostic(
      "skin_configuration_digest_mismatch",
      "validated skin settings do not match their configuration digest"));
  return true;
}

bool validatesGameplayTrait(const SkinValidationResult &validation,
                            int skinType) {
  return validation.disposition ==
             SkinValidationDisposition::SelectableGameplay &&
         validation.metadata && validation.metadata->skinType == skinSourceTypeForTarget(skinType) &&
         skinTargetTraitForType(skinType).has_value();
}

std::vector<std::pair<int, SkinEntryId>>
selectedGameplayEntriesInPackage(const SkinProfileSettings &settings,
                                 const SkinPackageId &package) {
  std::vector<std::pair<int, SkinEntryId>> result;
  if (settings.selectedSkinEntries.empty() && settings.selected7KeyEntry) {
    if (settings.selected7KeyEntry->package == package) {
      result.emplace_back(0, *settings.selected7KeyEntry);
    }
    return result;
  }
  for (const auto &[skinType, entry] : settings.selectedSkinEntries) {
    if (entry.package == package && skinTargetTraitForType(skinType)) {
      result.emplace_back(skinType, entry);
    }
  }
  return result;
}

Json readJournalDocument(const fs::path &path) {
  const auto bytes = package_metadata::readFile(path);
  if (!bytes) {
    return nullptr;
  }
  Json document = Json::parse(*bytes, nullptr, false);
  if (!package_metadata::hasSchemaVersion(document, kJournalSchemaVersion)) {
    return nullptr;
  }
  return document;
}

std::optional<PublicationJournal>
loadJournal(const fs::path &path, std::vector<SkinDiagnostic> &diagnostics) {
  const Json root = readJournalDocument(path);
  if (!root.is_object()) {
    diagnostics.push_back(
        storeDiagnostic("skin_package_journal_invalid",
                        "skin package publication journal is malformed"));
    return std::nullopt;
  }
  const auto package = root.find("package");
  const auto visible = root.find("visible");
  const auto revision = root.find("revision");
  const auto catalog = root.find("catalog");
  std::string operation;
  PublicationJournal result;
  std::string packageDirectory;
  std::string packageCollisionKey;
  if (!getString(root, "operation", operation) ||
      operation != "replace-package" ||
      !getString(root, "operationId", result.operationId) ||
      !safeToken(result.operationId) ||
      !getString(root, "phase", result.phase) || package == root.end() ||
      !package->is_object() ||
      !getString(*package, "directoryName", packageDirectory) ||
      !getString(*package, "collisionKey", packageCollisionKey) ||
      visible == root.end() || !visible->is_object() ||
      revision == root.end() || !revision->is_object() ||
      catalog == root.end() || !catalog->is_object() ||
      !getString(*visible, "destinationDirectory",
                 result.destinationDirectory) ||
      !getString(*visible, "stagingToken", result.visibleStagingToken) ||
      !getString(*visible, "backupToken", result.visibleBackupToken) ||
      !getString(*visible, "newTreeDigest", result.newTreeDigest) ||
      !getString(*revision, "newDigest", result.newRevisionDigest) ||
      !getString(*revision, "stagingToken", result.revisionStagingToken) ||
      !getString(*catalog, "fileName", result.catalogFileName) ||
      !getString(*catalog, "stagingToken", result.catalogStagingToken) ||
      !getString(*catalog, "backupToken", result.catalogBackupToken) ||
      !getString(*catalog, "oldSnapshotDigest", result.oldCatalogDigest) ||
      !getString(*catalog, "newSnapshotDigest", result.newCatalogDigest)) {
    diagnostics.push_back(storeDiagnostic(
        "skin_package_journal_invalid",
        "skin package publication journal has invalid typed fields"));
    return std::nullopt;
  }
  const auto oldGeneration = catalog->find("oldGeneration");
  const auto newGeneration = catalog->find("newGeneration");
  const auto oldSourceGeneration = catalog->find("oldSourceGeneration");
  const auto newSourceGeneration = catalog->find("newSourceGeneration");
  const auto oldPresent = visible->find("oldPresent");
  const auto normalized = normalizePackageId(packageDirectory);
  const auto oldDirectory = visible->find("oldDirectory");
  if (oldDirectory != visible->end() &&
      (!oldDirectory->is_string() ||
       !getString(*visible, "oldDirectory", result.oldVisibleDirectory))) {
    diagnostics.push_back(storeDiagnostic(
        "skin_package_journal_invalid",
        "skin package publication journal has invalid old directory identity"));
    return std::nullopt;
  }
  if (result.oldVisibleDirectory.empty()) {
    result.oldVisibleDirectory = result.destinationDirectory;
  }
  const auto normalizedOld = normalizePackageId(result.oldVisibleDirectory);
  if (!normalized.package ||
      normalized.package->collisionKey != packageCollisionKey ||
      !normalizedOld.package ||
      normalizedOld.package->collisionKey != packageCollisionKey ||
      result.destinationDirectory != packageDirectory ||
      !safeToken(result.visibleStagingToken) ||
      !safeToken(result.visibleBackupToken) ||
      !safeToken(result.revisionStagingToken) ||
      !safeToken(result.catalogStagingToken) ||
      !safeToken(result.catalogBackupToken) ||
      result.catalogFileName != "catalog.json" ||
      oldPresent == visible->end() || !oldPresent->is_boolean() ||
      oldGeneration == catalog->end() || !oldGeneration->is_number_unsigned() ||
      newGeneration == catalog->end() || !newGeneration->is_number_unsigned() ||
      oldSourceGeneration == catalog->end() ||
      !oldSourceGeneration->is_number_unsigned() ||
      newSourceGeneration == catalog->end() ||
      !newSourceGeneration->is_number_unsigned() ||
      !lowercaseSha256(result.newTreeDigest) ||
      result.newTreeDigest != result.newRevisionDigest ||
      !lowercaseSha256(result.oldCatalogDigest) ||
      !lowercaseSha256(result.newCatalogDigest)) {
    diagnostics.push_back(storeDiagnostic(
        "skin_package_journal_invalid",
        "skin package publication journal identity is invalid"));
    return std::nullopt;
  }
  result.package = std::move(*normalized.package);
  result.oldPresent = oldPresent->get<bool>();
  if (result.oldPresent &&
      (!getString(*visible, "oldTreeDigest", result.oldTreeDigest) ||
       !lowercaseSha256(result.oldTreeDigest))) {
    diagnostics.push_back(storeDiagnostic(
        "skin_package_journal_invalid",
        "skin package publication journal old identity is invalid"));
    return std::nullopt;
  }
  if (result.oldPresent) {
    result.oldRevisionDigest = result.oldTreeDigest;
    const auto oldDigest = revision->find("oldDigest");
    if (oldDigest != revision->end() &&
        (!oldDigest->is_string() ||
         !getString(*revision, "oldDigest", result.oldRevisionDigest) ||
         result.oldRevisionDigest != result.oldTreeDigest)) {
      diagnostics.push_back(storeDiagnostic(
          "skin_package_journal_invalid",
          "skin package publication journal old revision is invalid"));
      return std::nullopt;
    }
    const auto oldStaging = revision->find("oldStagingToken");
    if (oldStaging != revision->end() &&
        (!oldStaging->is_string() ||
         !getString(*revision, "oldStagingToken",
                    result.oldRevisionStagingToken) ||
         !safeToken(result.oldRevisionStagingToken))) {
      diagnostics.push_back(storeDiagnostic(
          "skin_package_journal_invalid",
          "skin package publication journal old revision staging is invalid"));
      return std::nullopt;
    }
  }
  result.oldCatalogGeneration = oldGeneration->get<std::uint64_t>();
  result.newCatalogGeneration = newGeneration->get<std::uint64_t>();
  result.oldSourceGeneration = oldSourceGeneration->get<std::uint64_t>();
  result.newSourceGeneration = newSourceGeneration->get<std::uint64_t>();
  return result;
}

std::optional<RemovalJournal>
loadRemovalJournal(const fs::path &path,
                   std::vector<SkinDiagnostic> &diagnostics) {
  const Json root = readJournalDocument(path);
  if (!root.is_object()) {
    diagnostics.push_back(
        storeDiagnostic("skin_package_removal_journal_invalid",
                        "skin package removal journal is malformed"));
    return std::nullopt;
  }
  try {
    const auto package = root.find("package");
    const auto catalog = root.find("catalog");
    std::string operation;
    std::string directory;
    std::string collision;
    RemovalJournal result;
    if (!getString(root, "operation", operation) ||
        operation != "remove-package" ||
        !getString(root, "operationId", result.operationId) ||
        !safeToken(result.operationId) || package == root.end() ||
        !package->is_object() ||
        !getString(*package, "directoryName", directory) ||
        !getString(*package, "collisionKey", collision) ||
        !getString(root, "retainedToken", result.retainedToken) ||
        !safeToken(result.retainedToken) ||
        !getString(root, "oldTreeDigest", result.oldTreeDigest) ||
        !lowercaseSha256(result.oldTreeDigest) || catalog == root.end() ||
        !catalog->is_object() ||
        !getString(*catalog, "stagingToken", result.catalogStagingToken) ||
        !getString(*catalog, "backupToken", result.catalogBackupToken) ||
        !safeToken(result.catalogStagingToken) ||
        !safeToken(result.catalogBackupToken) ||
        !getString(*catalog, "oldSnapshotDigest", result.oldCatalogDigest) ||
        !getString(*catalog, "newSnapshotDigest", result.newCatalogDigest) ||
        !lowercaseSha256(result.oldCatalogDigest) ||
        !lowercaseSha256(result.newCatalogDigest)) {
      throw std::invalid_argument("invalid removal journal");
    }
    const auto revision = root.find("revision");
    result.oldRevisionDigest = result.oldTreeDigest;
    if (revision != root.end()) {
      if (!revision->is_object() ||
          !getString(*revision, "oldDigest", result.oldRevisionDigest) ||
          result.oldRevisionDigest != result.oldTreeDigest) {
        throw std::invalid_argument("invalid removal revision identity");
      }
      const auto staging = revision->find("stagingToken");
      if (staging != revision->end() &&
          (!staging->is_string() ||
           !getString(*revision, "stagingToken",
                      result.oldRevisionStagingToken) ||
           !safeToken(result.oldRevisionStagingToken))) {
        throw std::invalid_argument("invalid removal revision staging");
      }
    }
    const auto normalized = normalizePackageId(directory);
    const auto oldGeneration = catalog->find("oldGeneration");
    const auto newGeneration = catalog->find("newGeneration");
    const auto oldSourceGeneration = catalog->find("oldSourceGeneration");
    const auto newSourceGeneration = catalog->find("newSourceGeneration");
    if (!normalized.package || normalized.package->collisionKey != collision ||
        oldGeneration == catalog->end() ||
        !oldGeneration->is_number_unsigned() ||
        newGeneration == catalog->end() ||
        !newGeneration->is_number_unsigned() ||
        oldSourceGeneration == catalog->end() ||
        !oldSourceGeneration->is_number_unsigned() ||
        newSourceGeneration == catalog->end() ||
        !newSourceGeneration->is_number_unsigned()) {
      throw std::invalid_argument("invalid removal identity");
    }
    result.package = std::move(*normalized.package);
    result.oldCatalogGeneration = oldGeneration->get<std::uint64_t>();
    result.newCatalogGeneration = newGeneration->get<std::uint64_t>();
    result.oldSourceGeneration = oldSourceGeneration->get<std::uint64_t>();
    result.newSourceGeneration = newSourceGeneration->get<std::uint64_t>();
    return result;
  } catch (...) {
    diagnostics.push_back(storeDiagnostic(
        "skin_package_removal_journal_invalid",
        "skin package removal journal has invalid typed fields"));
    return std::nullopt;
  }
}

bool treeDigestMatches(const fs::path &path, const SkinPackageId &package,
                       std::string_view expected, const SkinStorageRoots &roots,
                       const SkinAliasDetector &aliases,
                       SkinSnapshotSourceRootPin sourceRootPin =
                           SkinSnapshotSourceRootPin::None) {
  std::error_code error;
  if (!fs::is_directory(path, error) || error) {
    return false;
  }
  SkinTreeSnapshotter snapshotter(roots, aliases);
  auto snapshot = snapshotter.snapshot(path, package, {}, {}, sourceRootPin);
  return snapshot.prepared &&
         snapshot.prepared->revision().lowercaseSha256 == expected;
}

struct TreeMetadataRecord {
  std::string relativePath;
  std::uint64_t device = 0;
  std::uint64_t inode = 0;
  std::uint64_t size = 0;
  std::int64_t modifiedSeconds = 0;
  std::int64_t modifiedNanoseconds = 0;
  std::int64_t changedSeconds = 0;
  std::int64_t changedNanoseconds = 0;
  bool directory = false;
  auto operator<=>(const TreeMetadataRecord &) const = default;
};

std::optional<std::vector<TreeMetadataRecord>>
treeMetadataManifest(const fs::path &root, const SkinAliasDetector &aliases,
                     bool externallyPinnedRoot = false) {
  std::vector<TreeMetadataRecord> records;
  const auto append = [&](const fs::path &path, std::string relative,
                          std::vector<TreeMetadataRecord> &target) -> bool {
    if (aliases.inspectNoFollow(path) != SkinRejectedLinkKind::None) {
      return false;
    }
#if defined(_WIN32)
    HANDLE handle = CreateFileW(
        path.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE |
            (externallyPinnedRoot && path == root ? FILE_SHARE_DELETE : 0),
        nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    BY_HANDLE_FILE_INFORMATION information{};
    FILE_ATTRIBUTE_TAG_INFO tags{};
    FILE_BASIC_INFO basic{};
    if (handle == INVALID_HANDLE_VALUE ||
        !GetFileInformationByHandle(handle, &information) ||
        !GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &tags,
                                      sizeof(tags)) ||
        !GetFileInformationByHandleEx(handle, FileBasicInfo, &basic,
                                      sizeof(basic)) ||
        (tags.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
      if (handle != INVALID_HANDLE_VALUE) {
        CloseHandle(handle);
      }
      return false;
    }
    CloseHandle(handle);
    target.push_back(TreeMetadataRecord{
        .relativePath = std::move(relative),
        .device = information.dwVolumeSerialNumber,
        .inode =
            (static_cast<std::uint64_t>(information.nFileIndexHigh) << 32U) |
            information.nFileIndexLow,
        .size = (static_cast<std::uint64_t>(information.nFileSizeHigh) << 32U) |
                information.nFileSizeLow,
        .modifiedSeconds = information.ftLastWriteTime.dwHighDateTime,
        .modifiedNanoseconds = information.ftLastWriteTime.dwLowDateTime,
        .changedSeconds = basic.ChangeTime.HighPart,
        .changedNanoseconds = basic.ChangeTime.LowPart,
        .directory = (tags.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0});
#else
    struct stat status{};
    if (::lstat(path.c_str(), &status) != 0 ||
        (!S_ISDIR(status.st_mode) && !S_ISREG(status.st_mode))) {
      return false;
    }
    target.push_back(TreeMetadataRecord{
        .relativePath = std::move(relative),
        .device = static_cast<std::uint64_t>(status.st_dev),
        .inode = static_cast<std::uint64_t>(status.st_ino),
        .size = S_ISREG(status.st_mode)
                    ? static_cast<std::uint64_t>(status.st_size)
                    : 0,
#if defined(__APPLE__)
        .modifiedSeconds = status.st_mtimespec.tv_sec,
        .modifiedNanoseconds = status.st_mtimespec.tv_nsec,
        .changedSeconds = status.st_ctimespec.tv_sec,
        .changedNanoseconds = status.st_ctimespec.tv_nsec,
#else
        .modifiedSeconds = status.st_mtim.tv_sec,
        .modifiedNanoseconds = status.st_mtim.tv_nsec,
        .changedSeconds = status.st_ctim.tv_sec,
        .changedNanoseconds = status.st_ctim.tv_nsec,
#endif
        .directory = S_ISDIR(status.st_mode)});
#endif
    return true;
  };
  if (!append(root, {}, records) || !records.front().directory) {
    return std::nullopt;
  }
  std::error_code error;
  for (fs::recursive_directory_iterator iterator(root, error), end;
       !error && iterator != end; ++iterator) {
    const fs::path relative = iterator->path().lexically_relative(root);
    const auto utf8 = relative.generic_u8string();
    const std::string relativeText(reinterpret_cast<const char *>(utf8.data()),
                                   utf8.size());
    if (!append(iterator->path(), relativeText, records) ||
        records.size() > SkinPackagePolicy::maxFiles + 1) {
      return std::nullopt;
    }
  }
  if (error) {
    return std::nullopt;
  }
  std::ranges::sort(records, {}, &TreeMetadataRecord::relativePath);
  return records;
}

#if defined(_WIN32)
bool ensureDirectoryNoFollow(const fs::path &directory) {
  try {
    std::error_code error;
    const fs::path absolute = fs::absolute(directory, error).lexically_normal();
    if (error || !absolute.is_absolute() || absolute.root_path().empty()) {
      return false;
    }
    fs::path current = absolute.root_path();
    std::vector<HANDLE> retained;
    HANDLE root = CreateFileW(
        current.c_str(),
        FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (root == INVALID_HANDLE_VALUE) {
      return false;
    }
    retained.push_back(root);
    const fs::path relative = absolute.lexically_relative(current);
    for (const fs::path &component : relative) {
      if (component.empty() || component == "." || component == "..") {
        for (HANDLE handle : retained) {
          CloseHandle(handle);
        }
        return false;
      }
      current /= component;
      if (!CreateDirectoryW(current.c_str(), nullptr)) {
        const DWORD createError = GetLastError();
        if (createError != ERROR_ALREADY_EXISTS) {
          for (HANDLE retainedHandle : retained) {
            CloseHandle(retainedHandle);
          }
          return false;
        }
      }
      HANDLE handle = CreateFileW(
          current.c_str(), FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES,
          FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
          FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
      FILE_ATTRIBUTE_TAG_INFO attributes{};
      const bool valid =
          handle != INVALID_HANDLE_VALUE &&
          GetFileInformationByHandleEx(handle, FileAttributeTagInfo,
                                       &attributes, sizeof(attributes)) &&
          (attributes.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0 &&
          (attributes.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
      if (!valid) {
        if (handle != INVALID_HANDLE_VALUE) {
          CloseHandle(handle);
        }
        for (HANDLE retainedHandle : retained) {
          CloseHandle(retainedHandle);
        }
        return false;
      }
      retained.push_back(handle);
    }
    for (HANDLE handle : retained) {
      CloseHandle(handle);
    }
    return true;
  } catch (...) {
    return false;
  }
}

class RetainedTreeCapability {
public:
  RetainedTreeCapability(const RetainedTreeCapability &) = delete;
  RetainedTreeCapability &operator=(const RetainedTreeCapability &) = delete;
  RetainedTreeCapability(RetainedTreeCapability &&other) noexcept
      : path_(std::move(other.path_)), parents_(std::move(other.parents_)),
        root_(std::exchange(other.root_, INVALID_HANDLE_VALUE)),
        existed_(other.existed_) {}
  ~RetainedTreeCapability() {
    if (root_ != INVALID_HANDLE_VALUE) {
      CloseHandle(root_);
    }
    closeAll(parents_);
  }

  static std::optional<RetainedTreeCapability> issue(const fs::path &path) {
    std::vector<HANDLE> parents;
    if (!openDirectoryChain(path.parent_path(), parents)) {
      const DWORD attributes = GetFileAttributesW(path.c_str());
      if (attributes == INVALID_FILE_ATTRIBUTES &&
          (GetLastError() == ERROR_FILE_NOT_FOUND ||
           GetLastError() == ERROR_PATH_NOT_FOUND)) {
        return RetainedTreeCapability(path, {}, INVALID_HANDLE_VALUE, false);
      }
      return std::nullopt;
    }
    HANDLE root = CreateFileW(
        path.c_str(), DELETE | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES |
                          FILE_LIST_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (root == INVALID_HANDLE_VALUE) {
      const DWORD error = GetLastError();
      if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
        return RetainedTreeCapability(path, std::move(parents), root, false);
      }
      closeAll(parents);
      return std::nullopt;
    }
    FILE_ATTRIBUTE_TAG_INFO attributes{};
    if (!GetFileInformationByHandleEx(root, FileAttributeTagInfo, &attributes,
                                      sizeof(attributes)) ||
        (attributes.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
        (attributes.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
      CloseHandle(root);
      closeAll(parents);
      return std::nullopt;
    }
    return RetainedTreeCapability(path, std::move(parents), root, true);
  }

  bool existed() const noexcept { return existed_; }
  const fs::path &currentPath() const noexcept { return path_; }
  bool matchesIssuedIdentity() const noexcept {
    if (!existed_) {
      HANDLE probe =
          CreateFileW(path_.c_str(), FILE_READ_ATTRIBUTES,
                      FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                      OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
      if (probe != INVALID_HANDLE_VALUE) {
        CloseHandle(probe);
        return false;
      }
      return GetLastError() == ERROR_FILE_NOT_FOUND ||
             GetLastError() == ERROR_PATH_NOT_FOUND;
    }
    HANDLE probe = CreateFileW(
        path_.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    BY_HANDLE_FILE_INFORMATION retainedIdentity{};
    BY_HANDLE_FILE_INFORMATION pathIdentity{};
    FILE_ATTRIBUTE_TAG_INFO attributes{};
    const bool matches =
        root_ != INVALID_HANDLE_VALUE && probe != INVALID_HANDLE_VALUE &&
        GetFileInformationByHandle(root_, &retainedIdentity) &&
        GetFileInformationByHandle(probe, &pathIdentity) &&
        GetFileInformationByHandleEx(probe, FileAttributeTagInfo, &attributes,
                                     sizeof(attributes)) &&
        (attributes.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0 &&
        (attributes.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
        retainedIdentity.dwVolumeSerialNumber ==
            pathIdentity.dwVolumeSerialNumber &&
        retainedIdentity.nFileIndexHigh == pathIdentity.nFileIndexHigh &&
        retainedIdentity.nFileIndexLow == pathIdentity.nFileIndexLow;
    if (probe != INVALID_HANDLE_VALUE) {
      CloseHandle(probe);
    }
    return matches;
  }

  bool renameTo(const fs::path &destination) noexcept {
    try {
      if (!existed_ || !matchesIssuedIdentity()) {
        return false;
      }
      std::error_code destinationError;
      fs::path retainedDestination =
          fs::absolute(destination, destinationError).lexically_normal();
      if (destinationError || !retainedDestination.is_absolute()) {
        return false;
      }
      std::vector<HANDLE> destinationParents;
      if (!openDirectoryChain(retainedDestination.parent_path(),
                              destinationParents)) {
        return false;
      }
      const std::wstring target = retainedDestination.native();
      const std::size_t leafBytes = target.size() * sizeof(wchar_t);
      std::vector<std::byte> storage(sizeof(FILE_RENAME_INFO) + leafBytes);
      auto *rename = reinterpret_cast<FILE_RENAME_INFO *>(storage.data());
      rename->ReplaceIfExists = FALSE;
      rename->RootDirectory = nullptr;
      rename->FileNameLength = static_cast<DWORD>(leafBytes);
      std::memcpy(rename->FileName, target.data(), leafBytes);
      const bool renamed =
          SetFileInformationByHandle(root_, FileRenameInfo, rename,
                                     static_cast<DWORD>(storage.size())) != 0;
      if (!renamed) {
        closeAll(destinationParents);
        return false;
      }
      HANDLE destinationProbe = CreateFileW(
          retainedDestination.c_str(), FILE_READ_ATTRIBUTES,
          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
          OPEN_EXISTING,
          FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
      BY_HANDLE_FILE_INFORMATION retainedIdentity{};
      BY_HANDLE_FILE_INFORMATION destinationIdentity{};
      FILE_ATTRIBUTE_TAG_INFO destinationTags{};
      const bool destinationMatches =
          destinationProbe != INVALID_HANDLE_VALUE &&
          GetFileInformationByHandle(root_, &retainedIdentity) &&
          GetFileInformationByHandle(destinationProbe, &destinationIdentity) &&
          GetFileInformationByHandleEx(destinationProbe, FileAttributeTagInfo,
                                       &destinationTags,
                                       sizeof(destinationTags)) &&
          (destinationTags.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ==
              0 &&
          retainedIdentity.dwVolumeSerialNumber ==
              destinationIdentity.dwVolumeSerialNumber &&
          retainedIdentity.nFileIndexHigh ==
              destinationIdentity.nFileIndexHigh &&
          retainedIdentity.nFileIndexLow == destinationIdentity.nFileIndexLow;
      if (destinationProbe != INVALID_HANDLE_VALUE) {
        CloseHandle(destinationProbe);
      }
      closeAll(parents_);
      parents_ = std::move(destinationParents);
      path_ = std::move(retainedDestination);
      return destinationMatches;
    } catch (...) {
      return false;
    }
  }

  bool removeTreeExact() noexcept {
    try {
      if (!existed_ || !matchesIssuedIdentity()) {
        return false;
      }
      if (!clearDirectoryExact(path_, root_)) {
        return false;
      }
      if (!markDelete(root_)) {
        return false;
      }
      CloseHandle(root_);
      root_ = INVALID_HANDLE_VALUE;
      existed_ = false;
      const DWORD attributes = GetFileAttributesW(path_.c_str());
      const DWORD error = GetLastError();
      return attributes == INVALID_FILE_ATTRIBUTES &&
             (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND);
    } catch (...) {
      return false;
    }
  }

private:
  RetainedTreeCapability(fs::path path, std::vector<HANDLE> parents,
                         HANDLE root, bool existed)
      : path_(std::move(path)), parents_(std::move(parents)), root_(root),
        existed_(existed) {}

  static void closeAll(std::vector<HANDLE> &handles) noexcept {
    for (HANDLE handle : handles) {
      if (handle != INVALID_HANDLE_VALUE) {
        CloseHandle(handle);
      }
    }
    handles.clear();
  }

  static bool openDirectoryChain(const fs::path &path,
                                 std::vector<HANDLE> &handles) {
    std::error_code error;
    const fs::path absolute = fs::absolute(path, error).lexically_normal();
    if (error || !absolute.is_absolute()) {
      return false;
    }
    fs::path current = absolute.root_path();
    const fs::path relative = absolute.lexically_relative(current);
    HANDLE root = CreateFileW(
        current.c_str(),
        FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (root == INVALID_HANDLE_VALUE) {
      return false;
    }
    handles.push_back(root);
    for (const fs::path &component : relative) {
      current /= component;
      HANDLE next = CreateFileW(
          current.c_str(),
          FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES,
          FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
          FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
      FILE_ATTRIBUTE_TAG_INFO attributes{};
      if (next == INVALID_HANDLE_VALUE ||
          !GetFileInformationByHandleEx(next, FileAttributeTagInfo, &attributes,
                                        sizeof(attributes)) ||
          (attributes.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
          (attributes.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        if (next != INVALID_HANDLE_VALUE) {
          CloseHandle(next);
        }
        closeAll(handles);
        return false;
      }
      handles.push_back(next);
    }
    return true;
  }

  static bool markDelete(HANDLE handle) noexcept {
    FILE_BASIC_INFO basic{};
    if (GetFileInformationByHandleEx(handle, FileBasicInfo, &basic,
                                     sizeof(basic))) {
      basic.FileAttributes &= ~FILE_ATTRIBUTE_READONLY;
      if (basic.FileAttributes == 0) {
        basic.FileAttributes = FILE_ATTRIBUTE_NORMAL;
      }
      (void)SetFileInformationByHandle(handle, FileBasicInfo, &basic,
                                       sizeof(basic));
    }
    FILE_DISPOSITION_INFO disposition{};
    disposition.DeleteFile = TRUE;
    return SetFileInformationByHandle(handle, FileDispositionInfo, &disposition,
                                      sizeof(disposition)) != 0;
  }

  static bool clearDirectoryExact(const fs::path &path,
                                  HANDLE retainedDirectory) {
    FILE_ATTRIBUTE_TAG_INFO retainedTags{};
    if (retainedDirectory == INVALID_HANDLE_VALUE ||
        !GetFileInformationByHandleEx(retainedDirectory, FileAttributeTagInfo,
                                      &retainedTags, sizeof(retainedTags)) ||
        (retainedTags.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
        (retainedTags.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
      return false;
    }
    WIN32_FIND_DATAW entry{};
    HANDLE search = FindFirstFileW((path / L"*").c_str(), &entry);
    if (search == INVALID_HANDLE_VALUE) {
      return GetLastError() == ERROR_FILE_NOT_FOUND;
    }
    bool cleared = true;
    do {
      const std::wstring_view name(entry.cFileName);
      if (name == L"." || name == L"..") {
        continue;
      }
      const fs::path childPath = path / entry.cFileName;
      HANDLE child = CreateFileW(
          childPath.c_str(),
          DELETE | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES |
              FILE_LIST_DIRECTORY,
          FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
          FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
      FILE_ATTRIBUTE_TAG_INFO childTags{};
      if (child == INVALID_HANDLE_VALUE ||
          !GetFileInformationByHandleEx(child, FileAttributeTagInfo, &childTags,
                                        sizeof(childTags))) {
        if (child != INVALID_HANDLE_VALUE) {
          CloseHandle(child);
        }
        cleared = false;
        continue;
      }
      const bool directory =
          (childTags.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
      const bool reparse =
          (childTags.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
      const bool childCleared =
          (reparse || !directory || clearDirectoryExact(childPath, child)) &&
          markDelete(child);
      CloseHandle(child);
      if (!childCleared) {
        cleared = false;
      }
    } while (FindNextFileW(search, &entry));
    const DWORD enumerationError = GetLastError();
    FindClose(search);
    return cleared && enumerationError == ERROR_NO_MORE_FILES;
  }

  fs::path path_;
  std::vector<HANDLE> parents_;
  HANDLE root_ = INVALID_HANDLE_VALUE;
  bool existed_ = false;
};
#else
class UniqueDirectoryDescriptor {
public:
  UniqueDirectoryDescriptor() = default;
  explicit UniqueDirectoryDescriptor(int value) : value_(value) {}
  UniqueDirectoryDescriptor(const UniqueDirectoryDescriptor &) = delete;
  UniqueDirectoryDescriptor &
  operator=(const UniqueDirectoryDescriptor &) = delete;
  UniqueDirectoryDescriptor(UniqueDirectoryDescriptor &&other) noexcept
      : value_(std::exchange(other.value_, -1)) {}
  UniqueDirectoryDescriptor &
  operator=(UniqueDirectoryDescriptor &&other) noexcept {
    if (this != &other) {
      reset(std::exchange(other.value_, -1));
    }
    return *this;
  }
  ~UniqueDirectoryDescriptor() { reset(); }
  int get() const noexcept { return value_; }
  explicit operator bool() const noexcept { return value_ >= 0; }

private:
  void reset(int value = -1) noexcept {
    if (value_ >= 0) {
      ::close(value_);
    }
    value_ = value;
  }
  int value_ = -1;
};

std::optional<UniqueDirectoryDescriptor>
openDirectoryNoFollow(const fs::path &directory) {
  std::error_code error;
  const fs::path absolute = fs::absolute(directory, error).lexically_normal();
  if (error || !absolute.is_absolute() || absolute.root_path().empty()) {
    return std::nullopt;
  }
  UniqueDirectoryDescriptor current(
      ::open(absolute.root_path().c_str(),
             skinAncestorDirectoryOpenFlag() | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
  if (!current) {
    return std::nullopt;
  }
  const fs::path relative = absolute.lexically_relative(absolute.root_path());
  for (auto iterator = relative.begin(); iterator != relative.end(); ++iterator) {
    const fs::path &component = *iterator;
    const int access = std::next(iterator) == relative.end()
                           ? O_RDONLY : skinAncestorDirectoryOpenFlag();
    if (component.empty() || component == "." || component == "..") {
      return std::nullopt;
    }
    UniqueDirectoryDescriptor next(
        ::openat(current.get(), component.c_str(),
                 access | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
    if (!next) {
      return std::nullopt;
    }
    current = std::move(next);
  }
  return current;
}

#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
bool ensureDirectoryNoFollow(const fs::path &directory) {
  std::error_code error;
  if (directory.empty()) {
    return false;
  }
  fs::create_directories(directory, error);
  if (error) {
    return false;
  }
  return fs::is_directory(directory, error) && !error;
}
#else
bool ensureDirectoryNoFollow(const fs::path &directory) {
  std::error_code error;
  const fs::path absolute = fs::absolute(directory, error).lexically_normal();
  if (error || !absolute.is_absolute() || absolute.root_path().empty()) {
    return false;
  }
  UniqueDirectoryDescriptor current(
      ::open(absolute.root_path().c_str(),
             skinAncestorDirectoryOpenFlag() | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
  if (!current) {
    return false;
  }
  const fs::path relative = absolute.lexically_relative(absolute.root_path());
  for (auto iterator = relative.begin(); iterator != relative.end(); ++iterator) {
    const fs::path &component = *iterator;
    const int access = std::next(iterator) == relative.end()
                           ? O_RDONLY : skinAncestorDirectoryOpenFlag();
    if (component.empty() || component == "." || component == "..") {
      return false;
    }
    int next = ::openat(current.get(), component.c_str(),
                        access | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (next < 0 && errno == ENOENT &&
        ::mkdirat(current.get(), component.c_str(), 0700) == 0) {
      next = ::openat(current.get(), component.c_str(),
                      access | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    }
    if (next < 0) {
      return false;
    }
    current = UniqueDirectoryDescriptor(next);
  }
  return true;
}
#endif

bool clearDirectoryDescriptor(int directory) {
  if (::fchmod(directory, 0700) != 0) {
    return false;
  }
  const int duplicate = ::dup(directory);
  DIR *stream = duplicate >= 0 ? ::fdopendir(duplicate) : nullptr;
  if (!stream) {
    if (duplicate >= 0) {
      ::close(duplicate);
    }
    return false;
  }
  bool cleared = true;
  while (const dirent *entry = ::readdir(stream)) {
    const std::string_view name(entry->d_name);
    if (name == "." || name == "..") {
      continue;
    }
    struct stat status{};
    if (::fstatat(directory, entry->d_name, &status, AT_SYMLINK_NOFOLLOW) !=
        0) {
      cleared = false;
      continue;
    }
    if (S_ISDIR(status.st_mode)) {
      const int child =
          ::openat(directory, entry->d_name,
                   O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
      if (child < 0 || !clearDirectoryDescriptor(child) ||
          ::unlinkat(directory, entry->d_name, AT_REMOVEDIR) != 0) {
        cleared = false;
      }
      if (child >= 0) {
        ::close(child);
      }
    } else if (::unlinkat(directory, entry->d_name, 0) != 0) {
      cleared = false;
    }
  }
  ::closedir(stream);
  return cleared;
}

bool safeLeaf(const fs::path &path) {
  const fs::path leaf = path.filename();
  return !leaf.empty() && leaf != "." && leaf != ".." &&
         leaf.native().find('/') == std::string::npos;
}

#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
// The Files-backed Documents provider accepts normal path operations, but can
// reject directory descriptor opens even for the application's own container.
// Keep the iOS transaction lifetime path-based so package publication does not
// depend on directory-descriptor support that is unavailable on device.
class RetainedTreeCapability {
public:
  static std::optional<RetainedTreeCapability> issue(const fs::path &path) {
    std::error_code error;
    const auto status = fs::symlink_status(path, error);
    if (error && error != std::errc::no_such_file_or_directory) {
      return std::nullopt;
    }
    if (status.type() == fs::file_type::not_found ||
        error == std::errc::no_such_file_or_directory) {
      return RetainedTreeCapability(path, false);
    }
    if (status.type() != fs::file_type::directory) {
      return std::nullopt;
    }
    return RetainedTreeCapability(path, true);
  }

  bool existed() const noexcept { return existed_; }
  const fs::path &currentPath() const noexcept { return path_; }

  bool matchesIssuedIdentity() const noexcept {
    std::error_code error;
    const auto status = fs::symlink_status(path_, error);
    if (error && error != std::errc::no_such_file_or_directory) {
      return false;
    }
    if (!existed_) {
      return status.type() == fs::file_type::not_found ||
             error == std::errc::no_such_file_or_directory;
    }
    return status.type() == fs::file_type::directory;
  }

  bool renameTo(const fs::path &destination) noexcept {
    try {
      if (!existed_ || !matchesIssuedIdentity()) {
        return false;
      }
      std::error_code error;
      if (fs::exists(destination, error) || error) {
        return false;
      }
      fs::rename(path_, destination, error);
      if (error) {
        return false;
      }
      path_ = destination;
      return matchesIssuedIdentity();
    } catch (...) {
      return false;
    }
  }

  bool removeTreeExact() noexcept {
    try {
      if (!existed_ || !matchesIssuedIdentity()) {
        return false;
      }
      std::error_code error;
      const auto removed = fs::remove_all(path_, error);
      if (error || removed == 0) {
        return false;
      }
      existed_ = false;
      return true;
    } catch (...) {
      return false;
    }
  }

private:
  RetainedTreeCapability(fs::path path, bool existed)
      : path_(std::move(path)), existed_(existed) {}

  fs::path path_;
  bool existed_ = false;
};
#else
class RetainedTreeCapability {
public:
  static std::optional<RetainedTreeCapability> issue(const fs::path &path) {
    if (!safeLeaf(path)) {
      return std::nullopt;
    }
    auto parent = openDirectoryNoFollow(path.parent_path());
    if (!parent) {
      std::error_code error;
      const auto status = fs::symlink_status(path, error);
      if (status.type() == fs::file_type::not_found ||
          error == std::errc::no_such_file_or_directory) {
        return RetainedTreeCapability(path);
      }
      return std::nullopt;
    }
    struct stat status{};
    if (::fstatat(parent->get(), path.filename().c_str(), &status,
                  AT_SYMLINK_NOFOLLOW) != 0) {
      if (errno == ENOENT) {
        return RetainedTreeCapability(path, std::move(*parent));
      }
      return std::nullopt;
    }
    if (!S_ISDIR(status.st_mode)) {
      return std::nullopt;
    }
    UniqueDirectoryDescriptor root(
        ::openat(parent->get(), path.filename().c_str(),
                 O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
    struct stat rootStatus{};
    if (!root || ::fstat(root.get(), &rootStatus) != 0 ||
        rootStatus.st_dev != status.st_dev ||
        rootStatus.st_ino != status.st_ino) {
      return std::nullopt;
    }
    return RetainedTreeCapability(path, std::move(*parent), std::move(root),
                                  status.st_dev, status.st_ino);
  }

  bool existed() const noexcept { return existed_; }
  const fs::path &currentPath() const noexcept { return path_; }

  bool matchesIssuedIdentity() const noexcept {
    if (!parent_) {
      std::error_code error;
      const auto status = fs::symlink_status(path_, error);
      return status.type() == fs::file_type::not_found ||
             error == std::errc::no_such_file_or_directory;
    }
    struct stat current{};
    if (::fstatat(parent_.get(), path_.filename().c_str(), &current,
                  AT_SYMLINK_NOFOLLOW) != 0) {
      return !existed_ && errno == ENOENT;
    }
    if (!existed_ || !S_ISDIR(current.st_mode)) {
      return false;
    }
    struct stat opened{};
    return ::fstat(root_.get(), &opened) == 0 && opened.st_dev == device_ &&
           opened.st_ino == inode_ && current.st_dev == device_ &&
           current.st_ino == inode_;
  }

  bool renameTo(const fs::path &destination) noexcept {
    try {
      if (!existed_ || !matchesIssuedIdentity() || !safeLeaf(destination)) {
        return false;
      }
      fs::path retainedDestination = destination;
      auto destinationParent =
          openDirectoryNoFollow(retainedDestination.parent_path());
      if (!destinationParent) {
        return false;
      }
      int result = skinRenameDirectoryNoReplace(
          parent_.get(), path_.filename().c_str(), destinationParent->get(),
          retainedDestination.filename().c_str());
      if (result != 0 && errno == EACCES && ::fchmod(root_.get(), 0700) == 0) {
        result = skinRenameDirectoryNoReplace(
            parent_.get(), path_.filename().c_str(), destinationParent->get(),
            retainedDestination.filename().c_str());
      }
      if (result != 0) {
        return false;
      }
      struct stat retainedStatus{};
      struct stat destinationStatus{};
      const bool destinationMatches =
          ::fstat(root_.get(), &retainedStatus) == 0 &&
          ::fstatat(destinationParent->get(),
                    retainedDestination.filename().c_str(), &destinationStatus,
                    AT_SYMLINK_NOFOLLOW) == 0 &&
          S_ISDIR(destinationStatus.st_mode) &&
          retainedStatus.st_dev == destinationStatus.st_dev &&
          retainedStatus.st_ino == destinationStatus.st_ino &&
          retainedStatus.st_dev == device_ && retainedStatus.st_ino == inode_;
      const bool sourceSynced = ::fsync(parent_.get()) == 0;
      const bool destinationSynced =
          path_.parent_path() == retainedDestination.parent_path() ||
          ::fsync(destinationParent->get()) == 0;
      parent_ = std::move(*destinationParent);
      path_ = std::move(retainedDestination);
      return destinationMatches && sourceSynced && destinationSynced;
    } catch (...) {
      return false;
    }
  }

  bool removeTreeExact() noexcept {
    try {
      if (!existed_ || !matchesIssuedIdentity() ||
          !clearDirectoryDescriptor(root_.get())) {
        return false;
      }
      struct stat retainedStatus{};
      struct stat currentStatus{};
      if (::fstat(root_.get(), &retainedStatus) != 0 ||
          ::fstatat(parent_.get(), path_.filename().c_str(), &currentStatus,
                    AT_SYMLINK_NOFOLLOW) != 0 ||
          !S_ISDIR(currentStatus.st_mode) || retainedStatus.st_dev != device_ ||
          retainedStatus.st_ino != inode_ || currentStatus.st_dev != device_ ||
          currentStatus.st_ino != inode_ ||
          ::unlinkat(parent_.get(), path_.filename().c_str(), AT_REMOVEDIR) !=
              0 ||
          ::fsync(parent_.get()) != 0) {
        return false;
      }
      existed_ = false;
      return true;
    } catch (...) {
      return false;
    }
  }

private:
  explicit RetainedTreeCapability(fs::path path) : path_(std::move(path)) {}
  RetainedTreeCapability(fs::path path, UniqueDirectoryDescriptor parent)
      : path_(std::move(path)), parent_(std::move(parent)) {}
  RetainedTreeCapability(fs::path path, UniqueDirectoryDescriptor parent,
                         UniqueDirectoryDescriptor root, dev_t device,
                         ino_t inode)
      : path_(std::move(path)), parent_(std::move(parent)),
        root_(std::move(root)), device_(device), inode_(inode), existed_(true) {
  }

  fs::path path_;
  UniqueDirectoryDescriptor parent_;
  UniqueDirectoryDescriptor root_;
  dev_t device_ = 0;
  ino_t inode_ = 0;
  bool existed_ = false;
};
#endif
#endif

class RetainedEntryCapability {
public:
  RetainedEntryCapability(const RetainedEntryCapability &) = delete;
  RetainedEntryCapability &operator=(const RetainedEntryCapability &) = delete;
#if defined(_WIN32)
  RetainedEntryCapability(RetainedEntryCapability &&other) noexcept
      : path_(std::move(other.path_)), tree_(std::move(other.tree_)),
        parents_(std::move(other.parents_)),
        file_(std::exchange(other.file_, INVALID_HANDLE_VALUE)),
        volume_(other.volume_), fileIndex_(other.fileIndex_) {}
  ~RetainedEntryCapability() {
    if (file_ != INVALID_HANDLE_VALUE) {
      CloseHandle(file_);
    }
    closeAll(parents_);
  }
#else
  RetainedEntryCapability(RetainedEntryCapability &&) noexcept = default;
#endif

  static std::optional<RetainedEntryCapability> issue(const fs::path &path) {
    std::error_code error;
    const auto status = fs::symlink_status(path, error);
    if (error || (status.type() != fs::file_type::directory &&
                  status.type() != fs::file_type::regular)) {
      return std::nullopt;
    }
    if (status.type() == fs::file_type::directory) {
      auto tree = RetainedTreeCapability::issue(path);
      if (!tree || !tree->existed()) {
        return std::nullopt;
      }
      return RetainedEntryCapability(path, std::move(*tree));
    }
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
    return RetainedEntryCapability(path);
#elif defined(_WIN32)
    std::vector<HANDLE> parents;
    if (!openDirectoryChain(path.parent_path(), parents)) {
      return std::nullopt;
    }
    HANDLE file = CreateFileW(
        path.c_str(), DELETE | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    BY_HANDLE_FILE_INFORMATION identity{};
    FILE_ATTRIBUTE_TAG_INFO tags{};
    if (file == INVALID_HANDLE_VALUE ||
        !GetFileInformationByHandle(file, &identity) ||
        !GetFileInformationByHandleEx(file, FileAttributeTagInfo, &tags,
                                      sizeof(tags)) ||
        (tags.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
        (tags.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ||
        GetFileType(file) != FILE_TYPE_DISK) {
      if (file != INVALID_HANDLE_VALUE) {
        CloseHandle(file);
      }
      closeAll(parents);
      return std::nullopt;
    }
    const std::uint64_t fileIndex =
        (static_cast<std::uint64_t>(identity.nFileIndexHigh) << 32U) |
        identity.nFileIndexLow;
    return RetainedEntryCapability(path, std::move(parents), file,
                                   identity.dwVolumeSerialNumber, fileIndex);
#else
    if (!safeLeaf(path)) {
      return std::nullopt;
    }
    auto parent = openDirectoryNoFollow(path.parent_path());
    if (!parent) {
      return std::nullopt;
    }
    struct stat pathStatus{};
    if (::fstatat(parent->get(), path.filename().c_str(), &pathStatus,
                  AT_SYMLINK_NOFOLLOW) != 0 ||
        !S_ISREG(pathStatus.st_mode)) {
      return std::nullopt;
    }
    UniqueDirectoryDescriptor file(::openat(parent->get(),
                                            path.filename().c_str(),
                                            O_RDONLY | O_CLOEXEC | O_NOFOLLOW));
    struct stat retainedStatus{};
    if (!file || ::fstat(file.get(), &retainedStatus) != 0 ||
        !S_ISREG(retainedStatus.st_mode) ||
        retainedStatus.st_dev != pathStatus.st_dev ||
        retainedStatus.st_ino != pathStatus.st_ino) {
      return std::nullopt;
    }
    return RetainedEntryCapability(path, std::move(*parent), std::move(file),
                                   pathStatus.st_dev, pathStatus.st_ino);
#endif
  }

  bool matchesIssuedIdentity() const noexcept {
    if (tree_) {
      return tree_->matchesIssuedIdentity();
    }
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
    std::error_code error;
    return fs::is_regular_file(path_, error) && !error;
#elif defined(_WIN32)
    HANDLE probe = CreateFileW(
        path_.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    BY_HANDLE_FILE_INFORMATION identity{};
    FILE_ATTRIBUTE_TAG_INFO tags{};
    const bool matches =
        probe != INVALID_HANDLE_VALUE &&
        GetFileInformationByHandle(probe, &identity) &&
        GetFileInformationByHandleEx(probe, FileAttributeTagInfo, &tags,
                                     sizeof(tags)) &&
        (tags.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0 &&
        (tags.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 &&
        identity.dwVolumeSerialNumber == volume_ &&
        ((static_cast<std::uint64_t>(identity.nFileIndexHigh) << 32U) |
         identity.nFileIndexLow) == fileIndex_;
    if (probe != INVALID_HANDLE_VALUE) {
      CloseHandle(probe);
    }
    return matches;
#else
    struct stat retainedStatus{};
    struct stat pathStatus{};
    return file_ && parent_ && ::fstat(file_.get(), &retainedStatus) == 0 &&
           ::fstatat(parent_.get(), path_.filename().c_str(), &pathStatus,
                     AT_SYMLINK_NOFOLLOW) == 0 &&
           S_ISREG(pathStatus.st_mode) && retainedStatus.st_dev == device_ &&
           retainedStatus.st_ino == inode_ && pathStatus.st_dev == device_ &&
           pathStatus.st_ino == inode_;
#endif
  }

  bool renameTo(const fs::path &destination) noexcept {
    if (tree_) {
      return tree_->renameTo(destination);
    }
    try {
      if (!matchesIssuedIdentity()) {
        return false;
      }
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
      std::error_code error;
      if (fs::exists(destination, error) || error) {
        return false;
      }
      fs::rename(path_, destination, error);
      if (error) {
        return false;
      }
      path_ = destination;
      return matchesIssuedIdentity();
#elif defined(_WIN32)
      std::vector<HANDLE> destinationParents;
      std::error_code destinationError;
      const fs::path retainedDestination =
          fs::absolute(destination, destinationError).lexically_normal();
      const fs::path destinationLeaf = retainedDestination.filename();
      const std::wstring destinationLeafNative = destinationLeaf.native();
      if (destinationError || !retainedDestination.is_absolute() ||
          destinationLeaf.empty() || destinationLeaf == "." ||
          destinationLeaf == ".." ||
          destinationLeafNative.find(L'/') != std::wstring::npos ||
          destinationLeafNative.find(L'\\') != std::wstring::npos ||
          !openDirectoryChain(retainedDestination.parent_path(),
                              destinationParents)) {
        return false;
      }
      const std::wstring target = retainedDestination.native();
      const std::size_t leafBytes = target.size() * sizeof(wchar_t);
      std::vector<std::byte> storage(sizeof(FILE_RENAME_INFO) + leafBytes);
      auto *rename = reinterpret_cast<FILE_RENAME_INFO *>(storage.data());
      rename->ReplaceIfExists = FALSE;
      rename->RootDirectory = nullptr;
      rename->FileNameLength = static_cast<DWORD>(leafBytes);
      std::memcpy(rename->FileName, target.data(), leafBytes);
      if (!SetFileInformationByHandle(file_, FileRenameInfo, rename,
                                      static_cast<DWORD>(storage.size()))) {
        closeAll(destinationParents);
        return false;
      }
      closeAll(parents_);
      parents_ = std::move(destinationParents);
      path_ = retainedDestination;
      return matchesIssuedIdentity();
#else
      if (!safeLeaf(destination)) {
        return false;
      }
      auto destinationParent = openDirectoryNoFollow(destination.parent_path());
      if (!destinationParent) {
        return false;
      }
#if defined(__APPLE__)
      int result = ::renameatx_np(parent_.get(), path_.filename().c_str(),
                                  destinationParent->get(),
                                  destination.filename().c_str(), RENAME_EXCL);
#elif defined(__linux__)
      int result = static_cast<int>(
          ::syscall(SYS_renameat2, parent_.get(), path_.filename().c_str(),
                    destinationParent->get(), destination.filename().c_str(),
                    RENAME_NOREPLACE));
#else
      int result = -1;
#endif
      if (result != 0 && errno == EACCES && ::fchmod(file_.get(), 0600) == 0) {
#if defined(__APPLE__)
        result = ::renameatx_np(parent_.get(), path_.filename().c_str(),
                                destinationParent->get(),
                                destination.filename().c_str(), RENAME_EXCL);
#elif defined(__linux__)
        result = static_cast<int>(
            ::syscall(SYS_renameat2, parent_.get(), path_.filename().c_str(),
                      destinationParent->get(), destination.filename().c_str(),
                      RENAME_NOREPLACE));
#endif
      }
      if (result != 0) {
        return false;
      }
      const bool sourceSynced = ::fsync(parent_.get()) == 0;
      const bool destinationSynced =
          path_.parent_path() == destination.parent_path() ||
          ::fsync(destinationParent->get()) == 0;
      parent_ = std::move(*destinationParent);
      path_ = destination;
      return sourceSynced && destinationSynced && matchesIssuedIdentity();
#endif
    } catch (...) {
      return false;
    }
  }

  bool removeExact() noexcept {
    if (tree_) {
      return tree_->removeTreeExact();
    }
    try {
      if (!matchesIssuedIdentity()) {
        return false;
      }
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
      std::error_code error;
      return fs::remove(path_, error) && !error;
#elif defined(_WIN32)
      FILE_BASIC_INFO basic{};
      if (GetFileInformationByHandleEx(file_, FileBasicInfo, &basic,
                                       sizeof(basic))) {
        basic.FileAttributes &= ~FILE_ATTRIBUTE_READONLY;
        if (basic.FileAttributes == 0) {
          basic.FileAttributes = FILE_ATTRIBUTE_NORMAL;
        }
        (void)SetFileInformationByHandle(file_, FileBasicInfo, &basic,
                                         sizeof(basic));
      }
      FILE_DISPOSITION_INFO disposition{.DeleteFile = TRUE};
      if (!SetFileInformationByHandle(file_, FileDispositionInfo, &disposition,
                                      sizeof(disposition))) {
        return false;
      }
      CloseHandle(file_);
      file_ = INVALID_HANDLE_VALUE;
      const DWORD attributes = GetFileAttributesW(path_.c_str());
      const DWORD deletionError = GetLastError();
      return attributes == INVALID_FILE_ATTRIBUTES &&
             (deletionError == ERROR_FILE_NOT_FOUND ||
              deletionError == ERROR_PATH_NOT_FOUND);
#else
      if (::unlinkat(parent_.get(), path_.filename().c_str(), 0) != 0 ||
          ::fsync(parent_.get()) != 0) {
        return false;
      }
      return true;
#endif
    } catch (...) {
      return false;
    }
  }

private:
  RetainedEntryCapability(fs::path path, RetainedTreeCapability tree)
      : path_(std::move(path)), tree_(std::move(tree)) {}
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  explicit RetainedEntryCapability(fs::path path) : path_(std::move(path)) {}

  fs::path path_;
  std::optional<RetainedTreeCapability> tree_;
#elif defined(_WIN32)
  RetainedEntryCapability(fs::path path, std::vector<HANDLE> parents,
                          HANDLE file, DWORD volume, std::uint64_t fileIndex)
      : path_(std::move(path)), parents_(std::move(parents)), file_(file),
        volume_(volume), fileIndex_(fileIndex) {}

  static void closeAll(std::vector<HANDLE> &handles) noexcept {
    for (HANDLE handle : handles) {
      if (handle != INVALID_HANDLE_VALUE) {
        CloseHandle(handle);
      }
    }
    handles.clear();
  }

  static bool openDirectoryChain(const fs::path &path,
                                 std::vector<HANDLE> &handles) {
    std::error_code error;
    const fs::path absolute = fs::absolute(path, error).lexically_normal();
    if (error || !absolute.is_absolute()) {
      return false;
    }
    fs::path current = absolute.root_path();
    HANDLE root = CreateFileW(
        current.c_str(),
        FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    FILE_ATTRIBUTE_TAG_INFO rootTags{};
    if (root == INVALID_HANDLE_VALUE || GetFileType(root) != FILE_TYPE_DISK ||
        !GetFileInformationByHandleEx(root, FileAttributeTagInfo, &rootTags,
                                      sizeof(rootTags)) ||
        (rootTags.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
        (rootTags.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
      if (root != INVALID_HANDLE_VALUE) {
        CloseHandle(root);
      }
      return false;
    }
    handles.push_back(root);
    for (const fs::path &component : absolute.lexically_relative(current)) {
      current /= component;
      HANDLE next = CreateFileW(
          current.c_str(),
          FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES,
          FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
          FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
      FILE_ATTRIBUTE_TAG_INFO tags{};
      if (next == INVALID_HANDLE_VALUE ||
          !GetFileInformationByHandleEx(next, FileAttributeTagInfo, &tags,
                                        sizeof(tags)) ||
          (tags.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
          (tags.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        if (next != INVALID_HANDLE_VALUE) {
          CloseHandle(next);
        }
        closeAll(handles);
        return false;
      }
      handles.push_back(next);
    }
    return true;
  }

  fs::path path_;
  std::optional<RetainedTreeCapability> tree_;
  std::vector<HANDLE> parents_;
  HANDLE file_ = INVALID_HANDLE_VALUE;
  DWORD volume_ = 0;
  std::uint64_t fileIndex_ = 0;
#else
  RetainedEntryCapability(fs::path path, UniqueDirectoryDescriptor parent,
                          UniqueDirectoryDescriptor file, dev_t device,
                          ino_t inode)
      : path_(std::move(path)), parent_(std::move(parent)),
        file_(std::move(file)), device_(device), inode_(inode) {}

  fs::path path_;
  std::optional<RetainedTreeCapability> tree_;
  UniqueDirectoryDescriptor parent_;
  UniqueDirectoryDescriptor file_;
  dev_t device_ = 0;
  ino_t inode_ = 0;
#endif
};

bool renameTreeNoReplace(const fs::path &source, const fs::path &destination) {
  auto capability = RetainedEntryCapability::issue(source);
  return capability && capability->renameTo(destination);
}

std::string nextOperationId();

bool quarantineTree(const fs::path &path, const fs::path &quarantineRoot,
                    std::string_view operationId, std::string_view label,
                    fs::path *quarantined = nullptr) {
  (void)operationId;
  (void)label;
  std::error_code error;
  const fs::file_status status = fs::symlink_status(path, error);
  if (status.type() == fs::file_type::not_found ||
      error == std::errc::no_such_file_or_directory) {
    return true;
  }
  if (error) {
    return false;
  }
  if (!ensureDirectoryNoFollow(quarantineRoot)) {
    return false;
  }
  for (int attempt = 0; attempt < 32; ++attempt) {
    const fs::path destination =
        quarantineRoot / ("q-" + nextOperationId().substr(3));
    if (renameTreeNoReplace(path, destination)) {
      if (quarantined) *quarantined = destination;
      return true;
    }
    const auto destinationStatus = fs::symlink_status(destination, error);
    if (error || destinationStatus.type() == fs::file_type::not_found) {
      return false;
    }
  }
  return false;
}

// Run on the storage worker only after the journal deletion is durable.
// Keep rollback evidence intact on any prior failure. Failed removals are
// still recognized by the existing bounded cleanup at the next startup.
void reclaimCommittedBackups(RetainedTreeCapability &visible,
                             const std::array<fs::path, 2> &metadata,
                             std::vector<SkinDiagnostic> &diagnostics) {
  bool clean = !visible.existed() || visible.removeTreeExact();
  for (const auto &path : metadata) {
    if (path.empty()) continue;
    auto retained = RetainedEntryCapability::issue(path);
    if (!retained || !retained->removeExact()) clean = false;
  }
  if (!clean) {
    diagnostics.push_back(storeDiagnostic(
        "skin_package_owned_cleanup_failed",
        "some committed skin backup files will be cleaned at the next startup"));
  }
}

bool quarantineTree(RetainedTreeCapability &capability,
                    const fs::path &quarantineRoot,
                    std::string_view operationId, std::string_view label) {
  (void)operationId;
  (void)label;
  if (!capability.existed()) {
    return true;
  }
  if (!ensureDirectoryNoFollow(quarantineRoot)) {
    return false;
  }
  for (int attempt = 0; attempt < 32; ++attempt) {
    const fs::path destination =
        quarantineRoot / ("q-" + nextOperationId().substr(3));
    if (capability.renameTo(destination)) {
      return true;
    }
    std::error_code error;
    const auto destinationStatus = fs::symlink_status(destination, error);
    if (error || destinationStatus.type() == fs::file_type::not_found) {
      return false;
    }
  }
  return false;
}

std::string nextOperationId() {
  static std::atomic_uint64_t serial{0};
  static std::mutex entropyMutex;
  std::string entropy =
      std::to_string(
          std::chrono::system_clock::now().time_since_epoch().count()) +
      ":" +
      std::to_string(
          std::chrono::steady_clock::now().time_since_epoch().count()) +
      ":" + std::to_string(++serial);
#if defined(_WIN32)
  entropy += ":" + std::to_string(GetCurrentProcessId());
#else
  entropy += ":" + std::to_string(::getpid());
#endif
  try {
    std::scoped_lock lock(entropyMutex);
    std::random_device random;
    for (int index = 0; index < 8; ++index) {
      entropy += ":" + std::to_string(random());
    }
  } catch (...) {
  }
  return "op-" + file_checksum::sha256(entropy).substr(0, 32);
}

class OperationReservation {
public:
  OperationReservation(std::string operationId,
                       RetainedTreeCapability capability)
      : operationId_(std::move(operationId)),
        capability_(std::move(capability)) {}
  OperationReservation(const OperationReservation &) = delete;
  OperationReservation &operator=(const OperationReservation &) = delete;
  OperationReservation(OperationReservation &&) noexcept = default;
  ~OperationReservation() {
    if (releaseOnDestruction_) {
      (void)release();
    }
  }

  const std::string &operationId() const noexcept { return operationId_; }
  void retainForRecovery() noexcept { releaseOnDestruction_ = false; }
  bool release() noexcept {
    if (released_) {
      return true;
    }
    released_ = capability_.removeTreeExact();
    return released_;
  }

private:
  std::string operationId_;
  RetainedTreeCapability capability_;
  bool releaseOnDestruction_ = true;
  bool released_ = false;
};

std::optional<OperationReservation>
reserveOperation(const fs::path &privateCatalog) {
  const fs::path reservationRoot = privateCatalog / ".operation-reservations";
  if (!ensureDirectoryNoFollow(reservationRoot)) {
    return std::nullopt;
  }
  for (int attempt = 0; attempt < 32; ++attempt) {
    const std::string operationId = nextOperationId();
    const fs::path reservation = reservationRoot / operationId;
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
    std::error_code error;
    if (!fs::create_directory(reservation, error)) {
      if (error == std::errc::file_exists) {
        continue;
      }
      return std::nullopt;
    }
#elif defined(_WIN32)
    if (!CreateDirectoryW(reservation.c_str(), nullptr)) {
      if (GetLastError() == ERROR_ALREADY_EXISTS) {
        continue;
      }
      return std::nullopt;
    }
#else
    auto retainedRoot = openDirectoryNoFollow(reservationRoot);
    if (!retainedRoot) {
      return std::nullopt;
    }
    if (::mkdirat(retainedRoot->get(), operationId.c_str(), 0700) != 0) {
      if (errno == EEXIST) {
        continue;
      }
      return std::nullopt;
    }
    if (::fsync(retainedRoot->get()) != 0) {
      return std::nullopt;
    }
#endif
    auto capability = RetainedTreeCapability::issue(reservation);
    if (!capability || !capability->existed() ||
        !capability->matchesIssuedIdentity()) {
      return std::nullopt;
    }
    return OperationReservation(operationId, std::move(*capability));
  }
  return std::nullopt;
}

bool releaseOperationReservation(const fs::path &privateCatalog,
                                 std::string_view operationId) {
  auto capability = RetainedTreeCapability::issue(
      privateCatalog / ".operation-reservations" / operationId);
  return capability &&
         (!capability->existed() || capability->removeTreeExact());
}

bool hasLowerHexSuffix(std::string_view value, std::string_view prefix,
                       std::size_t suffixSize) {
  return value.starts_with(prefix) &&
         value.size() == prefix.size() + suffixSize &&
         std::ranges::all_of(value.substr(prefix.size()),
                             [](unsigned char character) {
                               return std::isdigit(character) != 0 ||
                                      (character >= 'a' && character <= 'f');
                             });
}

template <typename Predicate>
void cleanupOwnedEntries(const fs::path &root, Predicate &&owned,
                         std::vector<SkinDiagnostic> &diagnostics) {
  constexpr std::size_t maximumOwnedEntriesPerRoot = 256;
  std::error_code error;
  const auto status = fs::symlink_status(root, error);
  if (status.type() == fs::file_type::not_found ||
      error == std::errc::no_such_file_or_directory) {
    return;
  }
  if (error || status.type() != fs::file_type::directory) {
    return;
  }
  std::size_t ownedEntries = 0;
  for (fs::directory_iterator entry(root, error), end; !error && entry != end;
       ++entry) {
    const std::string name = filenameUtf8(entry->path());
    if (!owned(name)) {
      continue;
    }
    if (ownedEntries++ >= maximumOwnedEntriesPerRoot) {
      break;
    }
    const auto entryStatus = fs::symlink_status(entry->path(), error);
    if (error) {
      break;
    }
    if (entryStatus.type() != fs::file_type::directory &&
        entryStatus.type() != fs::file_type::regular) {
      continue;
    }
    auto capability = RetainedEntryCapability::issue(entry->path());
    if (!capability || !capability->removeExact()) {
      diagnostics.push_back(storeDiagnostic(
          "skin_package_owned_cleanup_failed",
          "a recognizable abandoned skin artifact could not be cleaned"));
    }
  }
  if (error) {
    diagnostics.push_back(storeDiagnostic(
        "skin_package_owned_cleanup_failed",
        "abandoned skin artifact cleanup could not be enumerated safely"));
  }
}

void cleanupAbandonedOwnedDirectories(
    const SkinStorageRoots &roots, std::vector<SkinDiagnostic> &diagnostics) {
  const auto operation = [](std::string_view name) {
    return hasLowerHexSuffix(name, "op-", 32);
  };
  const auto quarantine = [](std::string_view name) {
    return hasLowerHexSuffix(name, "q-", 32);
  };
  const auto catalogNew = [](std::string_view name) {
    constexpr std::string_view suffix = "-new.json";
    return name.ends_with(suffix) &&
           hasLowerHexSuffix(name.substr(0, name.size() - suffix.size()), "op-",
                             32);
  };
  const auto catalogOld = [](std::string_view name) {
    constexpr std::string_view suffix = "-old.json";
    return name.ends_with(suffix) &&
           hasLowerHexSuffix(name.substr(0, name.size() - suffix.size()), "op-",
                             32);
  };
  cleanupOwnedEntries(roots.privateCatalog / ".operation-reservations",
                      operation, diagnostics);
  cleanupOwnedEntries(roots.privateCatalog / ".recovery-quarantine", quarantine,
                      diagnostics);
  cleanupOwnedEntries(roots.privateRevisions / ".recovery-quarantine",
                      quarantine, diagnostics);
  cleanupOwnedEntries(roots.visiblePackages.parent_path() /
                          ".skin-recovery-quarantine",
                      quarantine, diagnostics);
  cleanupOwnedEntries(roots.visiblePackages.parent_path() /
                          ".skin-publication-backups",
                      operation, diagnostics);
  cleanupOwnedEntries(roots.visiblePackages.parent_path() /
                          ".skin-removal-staging",
                      operation, diagnostics);
  cleanupOwnedEntries(roots.privateRevisions / ".gc-quarantine", operation,
                      diagnostics);
  cleanupOwnedEntries(roots.privateCatalog / ".publication-staging", catalogNew,
                      diagnostics);
  cleanupOwnedEntries(roots.privateCatalog / ".publication-backups", catalogOld,
                      diagnostics);
  cleanupOwnedEntries(roots.privateCatalog / ".removal-staging", catalogNew,
                      diagnostics);
  cleanupOwnedEntries(roots.privateCatalog / ".removal-backups", catalogOld,
                      diagnostics);
}

bool writeJournal(const fs::path &path, const PublicationJournal &journal,
                  std::vector<SkinDiagnostic> &diagnostics) {
  OrderedJson root = OrderedJson::object();
  root["schemaVersion"] = kJournalSchemaVersion;
  root["operation"] = "replace-package";
  root["operationId"] = journal.operationId;
  root["phase"] = journal.phase;
  root["package"] =
      OrderedJson{{"directoryName", journal.package.directoryName},
                  {"collisionKey", journal.package.collisionKey}};
  root["visible"] =
      OrderedJson{{"destinationDirectory", journal.destinationDirectory},
                  {"oldDirectory", journal.oldVisibleDirectory},
                  {"stagingToken", journal.visibleStagingToken},
                  {"backupToken", journal.visibleBackupToken},
                  {"oldPresent", journal.oldPresent},
                  {"newTreeDigest", journal.newTreeDigest}};
  if (journal.oldPresent) {
    root["visible"]["oldTreeDigest"] = journal.oldTreeDigest;
  }
  root["revision"] =
      OrderedJson{{"newDigest", journal.newRevisionDigest},
                  {"stagingToken", journal.revisionStagingToken}};
  if (journal.oldPresent) {
    root["revision"]["oldDigest"] = journal.oldRevisionDigest;
    root["revision"]["oldStagingToken"] = journal.oldRevisionStagingToken;
  }
  root["catalog"] =
      OrderedJson{{"fileName", journal.catalogFileName},
                  {"stagingToken", journal.catalogStagingToken},
                  {"backupToken", journal.catalogBackupToken},
                  {"oldGeneration", journal.oldCatalogGeneration},
                  {"newGeneration", journal.newCatalogGeneration},
                  {"oldSourceGeneration", journal.oldSourceGeneration},
                  {"newSourceGeneration", journal.newSourceGeneration},
                  {"oldSnapshotDigest", journal.oldCatalogDigest},
                  {"newSnapshotDigest", journal.newCatalogDigest}};
  const std::string bytes = root.dump() + "\n";
  const auto operations = atomic_file::privateFileOperations();
  std::string error;
  if (!atomic_file::writeWithBackup(path, std::as_bytes(std::span(bytes)),
                                    error, &operations)) {
    diagnostics.push_back(storeDiagnostic(
        "skin_package_journal_write_failed",
        "unable to durably update skin package publication journal"));
    return false;
  }
  return true;
}

bool writeRemovalJournal(const fs::path &path, const RemovalJournal &journal,
                         std::vector<SkinDiagnostic> &diagnostics) {
  OrderedJson root = OrderedJson::object();
  root["schemaVersion"] = kJournalSchemaVersion;
  root["operation"] = "remove-package";
  root["operationId"] = journal.operationId;
  root["package"] =
      OrderedJson{{"directoryName", journal.package.directoryName},
                  {"collisionKey", journal.package.collisionKey}};
  root["retainedToken"] = journal.retainedToken;
  root["oldTreeDigest"] = journal.oldTreeDigest;
  root["revision"] =
      OrderedJson{{"oldDigest", journal.oldRevisionDigest},
                  {"stagingToken", journal.oldRevisionStagingToken}};
  root["catalog"] =
      OrderedJson{{"stagingToken", journal.catalogStagingToken},
                  {"backupToken", journal.catalogBackupToken},
                  {"oldGeneration", journal.oldCatalogGeneration},
                  {"newGeneration", journal.newCatalogGeneration},
                  {"oldSourceGeneration", journal.oldSourceGeneration},
                  {"newSourceGeneration", journal.newSourceGeneration},
                  {"oldSnapshotDigest", journal.oldCatalogDigest},
                  {"newSnapshotDigest", journal.newCatalogDigest}};
  const std::string bytes = root.dump() + "\n";
  const auto operations = atomic_file::privateFileOperations();
  std::string error;
  if (!atomic_file::writeWithBackup(path, std::as_bytes(std::span(bytes)),
                                    error, &operations)) {
    diagnostics.push_back(storeDiagnostic(
        "skin_package_removal_journal_write_failed",
        "unable to durably update skin package removal journal"));
    return false;
  }
  return true;
}

struct VerifiedCatalogBytes {
  std::string bytes;
  std::string digest;
};

std::optional<VerifiedCatalogBytes>
readCatalogCapability(const fs::path &path) {
  auto bytes = package_metadata::readFile(path);
  if (!bytes) {
    return std::nullopt;
  }
  const auto digest = file_checksum::sha256(*bytes);
  return VerifiedCatalogBytes{.bytes = std::move(*bytes), .digest = digest};
}

bool installCatalogBytes(std::string_view bytes, const fs::path &destination,
                         std::vector<SkinDiagnostic> &diagnostics) {
  const auto operations = atomic_file::privateFileOperations();
  std::string error;
  if (!atomic_file::writeWithBackup(
          destination, std::as_bytes(std::span(bytes)), error, &operations)) {
    diagnostics.push_back(
        storeDiagnostic("skin_package_catalog_repair_failed",
                        "unable to restore verified skin catalog metadata"));
    return false;
  }
  return true;
}

std::string revisionKey(const SkinPackageId &package, std::string_view digest) {
  return package.collisionKey + ":" + std::string(digest);
}

std::string orientationActivationPrefix(const SkinProfileId &profile, PresentationOrientation orientation) {
  return profile.opaque + std::string(1, '\0') +
         player_settings::presentationOrientationName(orientation) + std::string(1, '\0');
}

std::string activationKey(const SkinProfileId &profile,
                          const SkinEntryId &entry,
                          std::string_view configurationDigest, PresentationOrientation orientation) {
  std::string result;
  result.reserve(profile.opaque.size() + entry.collisionKey.size() +
                 configurationDigest.size() + 2);
  result.append(orientationActivationPrefix(profile, orientation));
  result.append(entry.collisionKey);
  result.push_back('\0');
  result.append(configurationDigest);
  return result;
}

// A replacement may remove option declarations. Keep only their configuration
// maps, scoped to the original profile, orientation, target and entry. Viewport
// and judgement display preferences continue to come from the current profile.
constexpr std::size_t maxChoiceRevisions = 4;

fs::path revisionChoicePath(const SkinStorageRoots &roots,
                            const VersionedSkinProfileSettings &profile,
                            int target, const SkinEntryId &entry) {
  const auto scope = activationKey(profile.profileId, entry, std::to_string(target),
                                   profile.orientation);
  return roots.privateCatalog / ("choices-" + file_checksum::sha256(scope) + ".json");
}

Json readRevisionChoices(const fs::path &path) {
  bool missing = false;
  const auto bytes = package_metadata::readFile(path, &missing);
  if (!bytes) {
    return missing ? Json::array() : Json(nullptr);
  }
  Json document = Json::parse(*bytes, nullptr, false);
  if (!package_metadata::hasSchemaVersion(document, 1) ||
      !document["records"].is_array() ||
      document["records"].size() > maxChoiceRevisions) {
    return nullptr;
  }
  return std::move(document["records"]);
}

std::optional<EntryProfileSettings> previousRevisionChoices(
    const fs::path &path, const SkinEntryId &entry, std::string_view revision,
    const EntryProfileSettings &current) {
  try {
    const auto records = readRevisionChoices(path);
    for (const auto &record : records) {
      if (record.at("revision") != revision ||
          record.at("replacementDigest") != skinConfigurationDigest(current)) {
        continue;
      }
      EntryProfileSettings restored = current;
      restored.options = record.at("options").get<decltype(restored.options)>();
      restored.filePaths = record.at("filePaths").get<decltype(restored.filePaths)>();
      restored.offsets.clear();
      for (const auto &[name, offset] : record.at("offsets").items()) {
        const auto values = offset.get<std::array<int, 6>>();
        restored.offsets.emplace(name, ConfigOffset{
            values[0], values[1], values[2], values[3], values[4], values[5]});
      }
      SkinProfileSettings checked;
      checked.entries.emplace(entry, restored);
      checked.sanitize();
      if (checked.entries.contains(entry) && checked.entries.at(entry) == restored &&
          record.at("digest") == skinConfigurationDigest(restored)) {
        return restored;
      }
    }
  } catch (const Json::exception &) {
    // Damaged auxiliary metadata must not replace the user's current settings.
  }
  return std::nullopt;
}

struct RevisionChoiceBackup {
  fs::path path;
  std::string revision;
  EntryProfileSettings settings;
  std::string replacementDigest;
};

bool saveRevisionChoices(const RevisionChoiceBackup &backup) {
  try {
    auto records = readRevisionChoices(backup.path);
    if (!records.is_array()) {
      return false;
    }
    Json offsets = Json::object();
    for (const auto &[name, value] : backup.settings.offsets) {
      offsets[name] = {value.x, value.y, value.w, value.h, value.r, value.a};
    }
    const auto digest = skinConfigurationDigest(backup.settings);
    Json next = Json::array();
    next.push_back({{"revision", backup.revision},
                    {"digest", digest},
                    {"replacementDigest", backup.replacementDigest},
                    {"options", backup.settings.options},
                    {"filePaths", backup.settings.filePaths},
                    {"offsets", std::move(offsets)}});
    for (auto &record : records) {
      if (record.at("revision") != backup.revision && next.size() < maxChoiceRevisions) {
        next.push_back(std::move(record));
      }
    }
    const auto bytes = Json{{"schemaVersion", 1}, {"records", std::move(next)}}.dump();
    auto operations = atomic_file::privateFileOperations();
    std::string error;
    return bytes.size() <= package_metadata::maximumBytes &&
           atomic_file::writeWithBackup(backup.path, std::as_bytes(std::span(bytes)),
                                        error, &operations);
  } catch (const Json::exception &) {
    return false;
  }
}

class LockedFlagReset {
public:
  LockedFlagReset(std::mutex &mutex, bool &flag) noexcept
      : mutex_(mutex), flag_(flag) {}
  LockedFlagReset(const LockedFlagReset &) = delete;
  ~LockedFlagReset() { reset(); }
  void dismiss() noexcept { active_ = false; }
  void reset() noexcept {
    if (!active_) {
      return;
    }
    std::scoped_lock lock(mutex_);
    flag_ = false;
    active_ = false;
  }

private:
  std::mutex &mutex_;
  bool &flag_;
  bool active_ = true;
};

template <typename Callback> class ScopeRollback {
public:
  explicit ScopeRollback(Callback &callback) noexcept : callback_(callback) {}
  ScopeRollback(const ScopeRollback &) = delete;
  ~ScopeRollback() noexcept {
    if (active_) {
      callback_();
    }
  }
  void dismiss() noexcept { active_ = false; }

private:
  Callback &callback_;
  bool active_ = true;
};

void appendDiagnosticNoThrow(std::vector<SkinDiagnostic> &diagnostics,
                             std::string_view code,
                             std::string_view message) noexcept {
  try {
    diagnostics.push_back(
        storeDiagnostic(std::string(code), std::string(message)));
  } catch (...) {
  }
}

ValidatedSkinActivation cloneActivation(const ValidatedSkinActivation &value) {
  return {.revision = value.revision.clone(),
          .entry = value.entry,
          .reconciledSettings = value.reconciledSettings,
          .configurationDigest = value.configurationDigest};
}

std::optional<std::vector<SkinEntryId>>
discoverEntries(SkinRevisionReadView view, std::stop_token stop,
                std::vector<SkinDiagnostic> &diagnostics) {
  std::vector<SkinEntryId> entries;
  std::error_code error;
  for (fs::recursive_directory_iterator iterator(view.root(), error), end;
       !error && iterator != end; ++iterator) {
    if (stop.stop_requested()) {
      return std::nullopt;
    }
    if (!iterator->is_regular_file(error)) {
      continue;
    }
    const fs::path relative = iterator->path().lexically_relative(view.root());
    const auto utf8 = relative.generic_u8string();
    const std::string path(reinterpret_cast<const char *>(utf8.data()),
                           utf8.size());
    if (!gameplaySkinSourceFormatForPath(path)) {
      continue;
    }
    auto normalized = normalizeEntryPath(view.revision().package, path);
    if (!normalized.entry) {
      diagnostics.push_back(storeDiagnostic(
          "skin_entry_path_invalid",
          "a discovered skin entry has an invalid virtual path"));
      return std::nullopt;
    }
    entries.push_back(std::move(*normalized.entry));
  }
  if (error) {
    diagnostics.push_back(storeDiagnostic(
        "skin_entry_inventory_failed",
        "unable to inventory entries in a stable skin revision"));
    return std::nullopt;
  }
  std::ranges::sort(entries, {}, &SkinEntryId::collisionKey);
  return entries;
}

} // namespace

SkinPackageStore::SkinPackageStore(
    SkinStorageRoots roots, SkinPackageCatalog &catalog,
    SkinAliasDetector &aliases, ISkinProfileSnapshotProvider &profileSnapshots,
    std::shared_ptr<const SkinPackageStoreIoObserver> ioObserver)
    : roots_(std::move(roots)), catalog_(catalog), aliases_(aliases),
      profileSnapshots_(profileSnapshots), ioObserver_(std::move(ioObserver)) {}

bool SkinPackageStore::materializeStableRevision(
    const fs::path &revisionRoot, const fs::path &destination,
    const SkinPackageId &package, std::string_view expectedDigest,
    std::vector<SkinDiagnostic> &diagnostics) {
  SkinArchiveImporter importer(roots_, aliases_);
  auto prepared = importer.prepareFolder(revisionRoot, package, {}, {});
  diagnostics.insert(diagnostics.end(),
                     std::make_move_iterator(prepared.diagnostics.begin()),
                     std::make_move_iterator(prepared.diagnostics.end()));
  if (!prepared.prepared ||
      prepared.prepared->candidateRevision().lowercaseSha256 !=
          expectedDigest ||
      !prepared.prepared->renameVisibleStagingTo(destination, diagnostics)) {
    return false;
  }
  prepared.prepared->releaseVisibleOwnership();
  return treeDigestMatches(destination, package, expectedDigest, roots_,
                           aliases_,
                           SkinSnapshotSourceRootPin::RetainedByCaller);
}

SkinRecoveryResult SkinPackageStore::recoverBeforeServiceStart() {
  std::uint8_t expected = 0;
  if (!recoveryState_.compare_exchange_strong(expected, 1)) {
    return {.disposition = expected == 1
                               ? SkinRecoveryDisposition::ConcurrentCallRejected
                               : SkinRecoveryDisposition::AlreadyRecovered};
  }
  struct FinishRecovery {
    std::atomic_uint8_t &state;
    ~FinishRecovery() { state.store(2); }
  } finish{recoveryState_};

  SkinRecoveryResult result;
  try {
    std::error_code directoryError;
    if (!ensureDirectoryNoFollow(roots_.visiblePackages) ||
        (!roots_.liveSources &&
         !ensureDirectoryNoFollow(roots_.privateRevisions)) ||
        !ensureDirectoryNoFollow(roots_.privateCatalog)) {
      result.diagnostics.push_back(
          storeDiagnostic("skin_package_recovery_storage_unavailable",
                          "skin package storage roots are unavailable"));
      return result;
    }

    const auto hydrateRevisionLeases = [&]() -> bool {
      std::map<std::string, SkinRevisionLease, std::less<>> hydrated;
      std::map<std::string, SkinRevisionWeakPin, std::less<>> pins;
      const auto snapshot = catalog_.snapshot();
      for (const SkinCatalogEntrySnapshot &entry : snapshot->entries) {
        const std::string key =
            revisionKey(entry.entry.package, entry.revisionDigest);
        if (hydrated.contains(key)) {
          continue;
        }
        std::optional<SkinRevisionLease> lease;
        if (roots_.liveSources) {
          // Catalog metadata is enough to restore a live-source lease. Do not
          // hash, validate, or copy every Documents/Skins package at startup;
          // explicit Rescan and activation own that work.
          lease = SkinRevisionLease::fromLiveSource(
              {.package = entry.entry.package,
               .lowercaseSha256 = entry.revisionDigest},
              roots_.visiblePackages /
                  pathFromUtf8(entry.entry.package.directoryName));
        } else {
          const fs::path revisionRoot =
              roots_.privateRevisions / entry.revisionDigest;
          SkinTreeSnapshotter snapshotter(roots_, aliases_);
          auto prepared =
              snapshotter.snapshot(revisionRoot, entry.entry.package, {}, {});
          if (prepared.prepared &&
              prepared.prepared->revision().lowercaseSha256 ==
                  entry.revisionDigest) {
            std::string publicationError;
            lease = std::move(*prepared.prepared).publish(publicationError);
          }
        }
        if (!lease) {
          result.diagnostics.push_back(
              storeDiagnostic("skin_package_recovery_revision_lease_failed",
                              "cataloged skin source cannot be retained"));
          return false;
        }
        pins.emplace(key, lease->weakPin());
        hydrated.emplace(key, std::move(*lease));
      }
      std::scoped_lock lock(stateMutex_);
      revisionLeases_ = std::move(hydrated);
      revisionPins_ = std::move(pins);
      stateCatalogGeneration_ = snapshot->catalogGeneration;
      stateSourceGeneration_ = snapshot->sourceGeneration;
      return true;
    };

    const fs::path journalPath =
        roots_.privateCatalog / "publication-journal.json";
    const fs::path removalJournalPath =
        roots_.privateCatalog / "removal-journal.json";
    // A dangling journal symlink is invalid intent, never an absent journal.
    const auto journalType = [](const fs::path &path) {
      std::error_code error;
      return fs::symlink_status(path, error).type();
    };
    const auto publicationType = journalType(journalPath);
    const auto removalType = journalType(removalJournalPath);
    const bool journalExists = publicationType != fs::file_type::not_found;
    const bool removalJournalExists = removalType != fs::file_type::not_found;
    if ((journalExists && publicationType != fs::file_type::regular) ||
        (removalJournalExists && removalType != fs::file_type::regular)) {
      result.diagnostics.push_back(storeDiagnostic(
          "skin_package_recovery_journal_unavailable",
          "skin package transaction journal cannot be inspected"));
      return result;
    }
    if (journalExists && removalJournalExists) {
      result.diagnostics.push_back(storeDiagnostic(
          "skin_package_recovery_journal_conflict",
          "skin package transaction journals are inconsistent"));
      return result;
    }

    struct RecoveryCatalog {
      SkinPackageCatalogSnapshot snapshot;
      std::optional<std::string> replacement;
    };
    const auto verifyCatalogGeneration =
        [&](const std::optional<VerifiedCatalogBytes> &installed,
            const fs::path &fallback, std::string_view expectedDigest,
            std::uint64_t expectedCatalogGeneration,
            std::uint64_t expectedSourceGeneration,
            std::string_view pinnedRevision = {})
        -> std::optional<RecoveryCatalog> {
      RecoveryCatalog candidate;
      std::string_view bytes;
      if (installed && installed->digest == expectedDigest) {
        bytes = installed->bytes;
      } else {
        candidate.replacement = package_metadata::readFile(fallback);
        if (!candidate.replacement ||
            file_checksum::sha256(*candidate.replacement) != expectedDigest) {
          return std::nullopt;
        }
        bytes = *candidate.replacement;
      }
      auto &decoded = candidate.snapshot;
      if (!catalog_.decodeSnapshotBytes(bytes, decoded) ||
          decoded.catalogGeneration != expectedCatalogGeneration ||
          decoded.sourceGeneration != expectedSourceGeneration) {
        return std::nullopt;
      }
      // Live installations have no private revision trees. Verify the
      // transaction's installed / retained directories below. Other live
      // packages, just like normal startup, are checked on activation.
      if (roots_.liveSources) {
        return candidate;
      }
      std::set<std::string, std::less<>> verified;
      for (const SkinCatalogEntrySnapshot &entry : decoded.entries) {
        const auto key = revisionKey(entry.entry.package, entry.revisionDigest);
        const auto pin = entry.revisionDigest == pinnedRevision
                             ? SkinSnapshotSourceRootPin::RetainedByCaller
                             : SkinSnapshotSourceRootPin::None;
        if (verified.insert(key).second &&
            !treeDigestMatches(roots_.privateRevisions / entry.revisionDigest,
                               entry.entry.package, entry.revisionDigest,
                               roots_, aliases_, pin)) {
          return std::nullopt;
        }
      }
      return candidate;
    };
    if (removalJournalExists) {
      auto journal = loadRemovalJournal(removalJournalPath, result.diagnostics);
      if (!journal) {
        return result;
      }
      const fs::path visible =
          roots_.visiblePackages / pathFromUtf8(journal->package.directoryName);
      const fs::path retained =
          roots_.visiblePackages.parent_path() / ".skin-removal-staging" /
          journal->retainedToken /
          pathFromUtf8(journal->package.directoryName);
      const fs::path oldRevision =
          roots_.privateRevisions / journal->oldRevisionDigest;
      const fs::path oldRevisionStaging =
          journal->oldRevisionStagingToken.empty()
              ? fs::path{}
              : roots_.privateRevisions / ".staging" /
                    journal->oldRevisionStagingToken;
      const fs::path catalogFile = roots_.privateCatalog / "catalog.json";
      const fs::path catalogStaging = roots_.privateCatalog /
                                      ".removal-staging" /
                                      journal->catalogStagingToken;
      const fs::path catalogBackup = roots_.privateCatalog /
                                     ".removal-backups" /
                                     journal->catalogBackupToken;
      auto visibleCapability = RetainedTreeCapability::issue(visible);
      auto retainedCapability = RetainedTreeCapability::issue(retained);
      if (!visibleCapability || !retainedCapability) {
        result.diagnostics.push_back(storeDiagnostic(
            "skin_package_removal_recovery_capability_failed",
            "skin package removal recovery could not retain exact tree "
            "identities"));
        return result;
      }
      const bool visibleOld =
          treeDigestMatches(visible, journal->package, journal->oldTreeDigest,
                            roots_, aliases_,
                            SkinSnapshotSourceRootPin::RetainedByCaller) &&
          visibleCapability->matchesIssuedIdentity();
      const bool retainedOld =
          treeDigestMatches(retained, journal->package, journal->oldTreeDigest,
                            roots_, aliases_,
                            SkinSnapshotSourceRootPin::RetainedByCaller) &&
          retainedCapability->matchesIssuedIdentity();
      const bool oldRevisionValid =
          !roots_.liveSources && treeDigestMatches(oldRevision, journal->package,
                            journal->oldRevisionDigest, roots_, aliases_);
      std::error_code visibleError;
      const auto visibleStatus = fs::symlink_status(visible, visibleError);
      const bool visibleMissing =
          visibleStatus.type() == fs::file_type::not_found ||
          visibleError == std::errc::no_such_file_or_directory;
      const auto finalCatalog = readCatalogCapability(catalogFile);
      const auto oldCatalog = verifyCatalogGeneration(
          finalCatalog, catalogBackup, journal->oldCatalogDigest,
          journal->oldCatalogGeneration, journal->oldSourceGeneration);
      const auto newCatalog = verifyCatalogGeneration(
          finalCatalog, catalogStaging, journal->newCatalogDigest,
          journal->newCatalogGeneration, journal->newSourceGeneration);
      const bool oldComplete =
          (visibleOld || retainedOld || oldRevisionValid) &&
          oldCatalog.has_value();
      const bool newComplete = visibleMissing && newCatalog.has_value();
      if (!oldComplete && !newComplete) {
        result.diagnostics.push_back(storeDiagnostic(
            "skin_package_removal_recovery_incomplete",
            "skin package removal has no complete recoverable generation"));
        return result;
      }
      const bool selectNew =
          newComplete && (!newCatalog->replacement || !oldComplete);
      if (!selectNew && !visibleOld) {
        const bool visibleCleared =
            !visibleCapability->existed() ||
            quarantineTree(*visibleCapability,
                           roots_.visiblePackages.parent_path() /
                               ".skin-recovery-quarantine",
                           journal->operationId, "removal-corrupt-visible");
        const bool restoredFromRetained = visibleCleared && retainedOld &&
                                          retainedCapability->renameTo(visible);
        const bool restoredFromRevision =
            !restoredFromRetained && visibleCleared && oldRevisionValid &&
            materializeStableRevision(oldRevision, visible, journal->package,
                                      journal->oldRevisionDigest,
                                      result.diagnostics);
        if (!restoredFromRetained && !restoredFromRevision) {
          result.diagnostics.push_back(storeDiagnostic(
              "skin_package_removal_recovery_visible_failed",
              "unable to restore the removed visible skin package"));
          return result;
        }
      }
      const auto &selected = selectNew ? *newCatalog : *oldCatalog;
      if (selected.replacement &&
          !installCatalogBytes(*selected.replacement, catalogFile,
                               result.diagnostics)) {
        return result;
      }
      if (!catalog_.recover(selectNew ? journal->newCatalogDigest
                                      : journal->oldCatalogDigest)) {
        result.diagnostics.push_back(storeDiagnostic(
            "skin_package_removal_recovery_catalog_failed",
            "restored removal catalog cannot be decoded safely"));
        return result;
      }
      const auto recovered = catalog_.snapshot();
      const bool packagePresent = std::ranges::any_of(
          recovered->packages, [&](const SkinPackageId &package) {
            return package == journal->package;
          });
      const bool selectedPackagePresent = std::ranges::any_of(
          selected.snapshot.packages, [&](const SkinPackageId &package) {
            return package == journal->package;
          });
      const std::uint64_t generation = selectNew
                                           ? journal->newCatalogGeneration
                                           : journal->oldCatalogGeneration;
      const std::uint64_t sourceGeneration = selectNew
                                                 ? journal->newSourceGeneration
                                                 : journal->oldSourceGeneration;
      if (recovered->catalogGeneration != generation ||
          recovered->sourceGeneration != sourceGeneration ||
          packagePresent != selectedPackagePresent ||
          (selectNew && packagePresent) || !hydrateRevisionLeases()) {
        result.diagnostics.push_back(storeDiagnostic(
            "skin_package_removal_recovery_catalog_failed",
            "restored removal catalog has inconsistent typed identity"));
        return result;
      }
      if (retainedCapability->currentPath() != visible &&
          !quarantineTree(*retainedCapability,
                          roots_.visiblePackages.parent_path() /
                              ".skin-recovery-quarantine",
                          journal->operationId, "recovered-removal")) {
        return result;
      }
      const bool stagingClean = quarantineTree(
          catalogStaging, roots_.privateCatalog / ".recovery-quarantine",
          journal->operationId, "removal-catalog-staging");
      const bool backupClean = quarantineTree(
          catalogBackup, roots_.privateCatalog / ".recovery-quarantine",
          journal->operationId, "removal-catalog-backup");
      const bool oldRevisionStagingClean =
          roots_.liveSources || oldRevisionStaging.empty() ||
          quarantineTree(oldRevisionStaging,
                         roots_.privateRevisions / ".recovery-quarantine",
                         journal->operationId, "removal-revision-staging");
      const bool reservationClean = releaseOperationReservation(
          roots_.privateCatalog, journal->operationId);
      if (!stagingClean || !backupClean || !oldRevisionStagingClean ||
          !reservationClean) {
        result.diagnostics.push_back(storeDiagnostic(
            "skin_package_removal_recovery_cleanup_failed",
            "unable to finalize recovered skin package removal"));
        return result;
      }
      fs::remove(removalJournalPath, directoryError);
      std::string syncError;
      if (directoryError ||
          !atomic_file::syncDirectory(roots_.privateCatalog, syncError)) {
        result.diagnostics.push_back(storeDiagnostic(
            "skin_package_removal_recovery_cleanup_failed",
            "unable to finalize recovered skin package removal"));
        return result;
      }
      result.disposition = SkinRecoveryDisposition::Recovered;
      recoverySucceeded_.store(true);
      return result;
    }
    if (!journalExists) {
      if (roots_.liveSources) {
        // Builds before live sources kept only catalog metadata under the
        // Files-visible Documents/_runtime directory. Preserve that small
        // cache across the storage migration, but never copy its revision
        // payloads into the new private area.
        const fs::path catalogFile = roots_.privateCatalog / "catalog.json";
        std::error_code catalogExistsError;
        const bool catalogExists = fs::exists(catalogFile, catalogExistsError);
        if (catalogExistsError) {
          result.diagnostics.push_back(storeDiagnostic(
              "skin_package_recovery_catalog_unavailable",
              "private skin catalog metadata cannot be inspected"));
          return result;
        }
        if (!catalogExists) {
          const fs::path legacyCatalog = roots_.visiblePackages.parent_path() /
                                         "_runtime" / "catalog" /
                                         "catalog.json";
          if (const auto legacy = package_metadata::readFile(legacyCatalog);
              legacy && !installCatalogBytes(*legacy, catalogFile,
                                             result.diagnostics)) {
            return result;
          }
        }
      }
      if (!catalog_.recover()) {
        result.diagnostics.push_back(
            storeDiagnostic("skin_package_recovery_catalog_failed",
                            "private skin catalog metadata is malformed"));
        return result;
      }
      if (!hydrateRevisionLeases()) {
        return result;
      }
      cleanupAbandonedOwnedDirectories(roots_, result.diagnostics);
      recoverySucceeded_.store(true);
      result.disposition = SkinRecoveryDisposition::Recovered;
      return result;
    }

    auto journal = loadJournal(journalPath, result.diagnostics);
    if (!journal) {
      return result;
    }
    const fs::path visible =
        roots_.visiblePackages / pathFromUtf8(journal->destinationDirectory);
    const fs::path oldVisible =
        roots_.visiblePackages / pathFromUtf8(journal->oldVisibleDirectory);
    const fs::path visibleStaging =
        roots_.visiblePackages / journal->visibleStagingToken;
    const fs::path visibleBackup =
        roots_.visiblePackages.parent_path() / ".skin-publication-backups" /
        journal->visibleBackupToken /
        pathFromUtf8(journal->oldVisibleDirectory);
    const fs::path newRevision =
        roots_.privateRevisions / journal->newRevisionDigest;
    const fs::path oldRevision =
        roots_.privateRevisions / journal->oldRevisionDigest;
    const fs::path revisionStaging =
        roots_.privateRevisions / ".staging" / journal->revisionStagingToken;
    const fs::path oldRevisionStaging =
        journal->oldRevisionStagingToken.empty()
            ? fs::path{}
            : roots_.privateRevisions / ".staging" /
                  journal->oldRevisionStagingToken;
    const fs::path catalogFile =
        roots_.privateCatalog / journal->catalogFileName;
    const fs::path catalogStaging = roots_.privateCatalog /
                                    ".publication-staging" /
                                    journal->catalogStagingToken;
    const fs::path catalogBackup = roots_.privateCatalog /
                                   ".publication-backups" /
                                   journal->catalogBackupToken;

    std::error_code equivalentError;
    const bool sameVisibleEntry =
        visible == oldVisible ||
        fs::equivalent(visible, oldVisible, equivalentError);
    auto visibleCapability = RetainedTreeCapability::issue(visible);
    auto distinctOldVisibleCapability =
        sameVisibleEntry ? std::optional<RetainedTreeCapability>{}
                         : RetainedTreeCapability::issue(oldVisible);
    auto backupCapability = RetainedTreeCapability::issue(visibleBackup);
    auto stagingCapability = RetainedTreeCapability::issue(visibleStaging);
    auto newRevisionCapability = roots_.liveSources
                                     ? std::optional<RetainedTreeCapability>{}
                                     : RetainedTreeCapability::issue(newRevision);
    if (!visibleCapability ||
        (!sameVisibleEntry && !distinctOldVisibleCapability) ||
        !backupCapability || !stagingCapability ||
        (!roots_.liveSources && !newRevisionCapability)) {
      result.diagnostics.push_back(storeDiagnostic(
          "skin_package_recovery_capability_failed",
          "skin package recovery could not retain exact tree identities"));
      return result;
    }
    RetainedTreeCapability &oldVisibleCapability =
        sameVisibleEntry ? *visibleCapability : *distinctOldVisibleCapability;
    if (ioObserver_) {
      ioObserver_->reached(
          SkinPackageStoreIoOperation::RecoveryPhysicalVerification,
          oldVisible);
    }
    const bool oldVisibleIsOld =
        journal->oldPresent && oldVisibleCapability.existed() &&
        treeDigestMatches(oldVisible, journal->package, journal->oldTreeDigest,
                          roots_, aliases_,
                          SkinSnapshotSourceRootPin::RetainedByCaller) &&
        oldVisibleCapability.matchesIssuedIdentity();
    const bool visibleIsNew =
        visibleCapability->existed() &&
        treeDigestMatches(visible, journal->package, journal->newTreeDigest,
                          roots_, aliases_,
                          SkinSnapshotSourceRootPin::RetainedByCaller) &&
        visibleCapability->matchesIssuedIdentity();
    const bool backupIsOld =
        journal->oldPresent && backupCapability->existed() &&
        treeDigestMatches(visibleBackup, journal->package,
                          journal->oldTreeDigest, roots_, aliases_,
                          SkinSnapshotSourceRootPin::RetainedByCaller) &&
        backupCapability->matchesIssuedIdentity();
    const bool stagingIsNew =
        stagingCapability->existed() &&
        treeDigestMatches(visibleStaging, journal->package,
                          journal->newTreeDigest, roots_, aliases_,
                          SkinSnapshotSourceRootPin::RetainedByCaller) &&
        stagingCapability->matchesIssuedIdentity();
    const bool newRevisionValid = roots_.liveSources ||
        (newRevisionCapability->existed() &&
        treeDigestMatches(newRevision, journal->package,
                          journal->newRevisionDigest, roots_, aliases_,
                          SkinSnapshotSourceRootPin::RetainedByCaller) &&
        newRevisionCapability->matchesIssuedIdentity());
    const bool oldRevisionValid =
        !roots_.liveSources && journal->oldPresent &&
        treeDigestMatches(oldRevision, journal->package,
                          journal->oldRevisionDigest, roots_, aliases_);
    std::error_code visibleStatusError;
    const auto visibleStatus = fs::symlink_status(visible, visibleStatusError);
    const bool visibleMissing =
        visibleStatus.type() == fs::file_type::not_found ||
        visibleStatusError == std::errc::no_such_file_or_directory;

    const auto finalCatalog = readCatalogCapability(catalogFile);
    const auto oldCatalog = verifyCatalogGeneration(
        finalCatalog, catalogBackup, journal->oldCatalogDigest,
        journal->oldCatalogGeneration, journal->oldSourceGeneration,
        journal->newRevisionDigest);
    const auto newCatalog = verifyCatalogGeneration(
        finalCatalog, catalogStaging, journal->newCatalogDigest,
        journal->newCatalogGeneration, journal->newSourceGeneration,
        journal->newRevisionDigest);
    const bool oldVisibleComplete =
        journal->oldPresent
            ? (oldVisibleIsOld || backupIsOld || oldRevisionValid)
            : (visibleMissing || visibleIsNew);
    const bool oldComplete = oldVisibleComplete && oldCatalog;
    const bool newComplete =
        (visibleIsNew || stagingIsNew) && newRevisionValid && newCatalog;
    if (!oldComplete && !newComplete) {
      result.diagnostics.push_back(storeDiagnostic(
          "skin_package_recovery_incomplete",
          "skin package publication has no complete recoverable generation"));
      return result;
    }
    const bool selectNew =
        newComplete && ((visibleIsNew && newRevisionValid) || !oldComplete);

    if (!newRevisionValid) {
      std::error_code newRevisionError;
      const auto newRevisionStatus =
          fs::symlink_status(newRevision, newRevisionError);
      if (newRevisionStatus.type() != fs::file_type::not_found &&
          !quarantineTree(*newRevisionCapability,
                          roots_.privateRevisions / ".recovery-quarantine",
                          journal->operationId, "invalid-revision")) {
        result.diagnostics.push_back(storeDiagnostic(
            "skin_package_recovery_cleanup_failed",
            "invalid journal-owned skin revision cannot be quarantined"));
        return result;
      }
    }

    if (!selectNew && journal->oldPresent && !oldVisibleIsOld) {
      const bool destinationCleared =
          !visibleCapability->existed() ||
          quarantineTree(*visibleCapability,
                         roots_.visiblePackages.parent_path() /
                             ".skin-recovery-quarantine",
                         journal->operationId, "rolled-back-visible");
      const bool oldDestinationCleared =
          sameVisibleEntry || !oldVisibleCapability.existed() ||
          quarantineTree(oldVisibleCapability,
                         roots_.visiblePackages.parent_path() /
                             ".skin-recovery-quarantine",
                         journal->operationId,
                         "rolled-back-corrupt-old-visible");
      const bool restoredFromBackup = destinationCleared &&
                                      oldDestinationCleared && backupIsOld &&
                                      backupCapability->renameTo(oldVisible);
      const bool restoredFromRevision =
          !restoredFromBackup && destinationCleared && oldDestinationCleared &&
          oldRevisionValid &&
          materializeStableRevision(oldRevision, oldVisible, journal->package,
                                    journal->oldRevisionDigest,
                                    result.diagnostics);
      if (!restoredFromBackup && !restoredFromRevision) {
        result.diagnostics.push_back(storeDiagnostic(
            "skin_package_recovery_visible_failed",
            "unable to restore the previous visible skin package"));
        return result;
      }
    } else if (!selectNew && journal->oldPresent && !sameVisibleEntry &&
               visibleCapability->existed() &&
               !quarantineTree(*visibleCapability,
                               roots_.visiblePackages.parent_path() /
                                   ".skin-recovery-quarantine",
                               journal->operationId,
                               "rolled-back-alias-visible")) {
      result.diagnostics.push_back(
          storeDiagnostic("skin_package_recovery_visible_failed",
                          "unable to remove the replacement package alias"));
      return result;
    } else if (!selectNew && !journal->oldPresent && !visibleMissing) {
      if (!visibleIsNew ||
          !quarantineTree(*visibleCapability,
                          roots_.visiblePackages.parent_path() /
                              ".skin-recovery-quarantine",
                          journal->operationId,
                          "rolled-back-created-visible")) {
        result.diagnostics.push_back(storeDiagnostic(
            "skin_package_recovery_visible_failed",
            "unable to restore absence before skin package creation"));
        return result;
      }
    } else if (selectNew && !visibleIsNew) {
      if ((!visibleMissing &&
           !quarantineTree(*visibleCapability,
                           roots_.visiblePackages.parent_path() /
                               ".skin-recovery-quarantine",
                           journal->operationId, "replaced-visible")) ||
          !stagingIsNew || !stagingCapability->renameTo(visible)) {
        result.diagnostics.push_back(storeDiagnostic(
            "skin_package_recovery_visible_failed",
            "unable to complete visible skin package publication"));
        return result;
      }
    }
    if (selectNew && !sameVisibleEntry && oldVisibleCapability.existed() &&
        !quarantineTree(oldVisibleCapability,
                        roots_.visiblePackages.parent_path() /
                            ".skin-recovery-quarantine",
                        journal->operationId, "replaced-alias-visible")) {
      result.diagnostics.push_back(storeDiagnostic(
          "skin_package_recovery_visible_failed",
          "unable to remove the prior normalized package alias"));
      return result;
    }

    const auto &selectedCatalog = selectNew ? *newCatalog : *oldCatalog;
    if (selectedCatalog.replacement &&
        !installCatalogBytes(*selectedCatalog.replacement, catalogFile,
                             result.diagnostics)) {
      result.diagnostics.push_back(storeDiagnostic(
          "skin_package_recovery_catalog_incomplete",
          "skin package publication has no digest-matched catalog generation"));
      return result;
    }
    if (!catalog_.recover(selectNew ? journal->newCatalogDigest
                                    : journal->oldCatalogDigest)) {
      result.diagnostics.push_back(
          storeDiagnostic("skin_package_recovery_catalog_failed",
                          "restored skin catalog cannot be decoded safely"));
      return result;
    }
    const auto recoveredCatalog = catalog_.snapshot();
    const std::uint64_t selectedGeneration =
        selectNew ? journal->newCatalogGeneration
                  : journal->oldCatalogGeneration;
    const std::uint64_t selectedSourceGeneration =
        selectNew ? journal->newSourceGeneration : journal->oldSourceGeneration;
    const bool selectedPackagePresent = std::ranges::any_of(
        recoveredCatalog->packages, [&](const SkinPackageId &package) {
          return package == journal->package;
        });
    const bool oldPackagePresent =
        oldCatalog &&
        std::ranges::any_of(oldCatalog->snapshot.packages,
                            [&](const SkinPackageId &package) {
                              return package == journal->package;
                            });
    if (recoveredCatalog->catalogGeneration != selectedGeneration ||
        recoveredCatalog->sourceGeneration != selectedSourceGeneration ||
        (selectNew && !selectedPackagePresent) ||
        (!selectNew && selectedPackagePresent != oldPackagePresent)) {
      result.diagnostics.push_back(storeDiagnostic(
          "skin_package_recovery_catalog_identity_mismatch",
          "digest-matched skin catalog has inconsistent typed identity"));
      return result;
    }
    // The selected revision has already been verified while its exact identity
    // was pinned. Release that transaction handle before the ordinary lease
    // hydrator reopens and re-verifies the immutable content-addressed tree.
    newRevisionCapability.reset();
    if (!hydrateRevisionLeases()) {
      return result;
    }

    const fs::path visibleQuarantine =
        roots_.visiblePackages.parent_path() / ".skin-recovery-quarantine";
    const fs::path revisionQuarantine =
        roots_.privateRevisions / ".recovery-quarantine";
    const fs::path catalogQuarantine =
        roots_.privateCatalog / ".recovery-quarantine";
    const bool visibleStagingCleaned =
        stagingCapability->currentPath() == visibleStaging
            ? quarantineTree(*stagingCapability, visibleQuarantine,
                             journal->operationId, "visible-staging")
            : quarantineTree(visibleStaging, visibleQuarantine,
                             journal->operationId, "visible-staging");
    const bool visibleBackupCleaned =
        backupCapability->currentPath() == visibleBackup
            ? quarantineTree(*backupCapability, visibleQuarantine,
                             journal->operationId, "visible-backup")
            : quarantineTree(visibleBackup, visibleQuarantine,
                             journal->operationId, "visible-backup");
    const bool revisionStagingCleaned =
        roots_.liveSources || quarantineTree(revisionStaging, revisionQuarantine,
                       journal->operationId, "revision-staging");
    const bool oldRevisionStagingCleaned =
        roots_.liveSources || oldRevisionStaging.empty() ||
        quarantineTree(oldRevisionStaging, revisionQuarantine,
                       journal->operationId, "old-revision-staging");
    const bool catalogStagingCleaned =
        quarantineTree(catalogStaging, catalogQuarantine, journal->operationId,
                       "catalog-staging");
    const bool catalogBackupCleaned =
        quarantineTree(catalogBackup, catalogQuarantine, journal->operationId,
                       "catalog-backup");
    const bool reservationCleaned = releaseOperationReservation(
        roots_.privateCatalog, journal->operationId);
    if (!visibleStagingCleaned || !visibleBackupCleaned ||
        !revisionStagingCleaned || !oldRevisionStagingCleaned ||
        !catalogStagingCleaned || !catalogBackupCleaned ||
        !reservationCleaned) {
      result.diagnostics.push_back(storeDiagnostic(
          "skin_package_recovery_cleanup_failed",
          "unable to clean journal-owned skin package staging"));
      return result;
    }
    fs::remove(journalPath, directoryError);
    std::string syncError;
    if (directoryError ||
        !atomic_file::syncDirectory(roots_.privateCatalog, syncError)) {
      result.diagnostics.push_back(
          storeDiagnostic("skin_package_recovery_journal_cleanup_failed",
                          "unable to finalize skin package journal recovery"));
      return result;
    }
    result.disposition = SkinRecoveryDisposition::Recovered;
    recoverySucceeded_.store(true);
    return result;
  } catch (...) {
    result.disposition = SkinRecoveryDisposition::Failed;
    result.diagnostics.push_back(storeDiagnostic(
        "skin_package_recovery_exception",
        "skin package recovery failed without exposing filesystem details"));
    return result;
  }
}

bool SkinPackageStore::operationServiceReady() const noexcept {
  return recoveryState_.load() == 2 && recoverySucceeded_.load() &&
         !poisoned_.load();
}

PreparePackageResult SkinPackageStore::prepareArchive(
    const std::filesystem::path &zip, const SkinPackageId &package,
    std::stop_token stop, SkinProgressCallback progress,
    SkinSafetyPolicy) {
  return SkinArchiveImporter(roots_, aliases_, {},
                             beatorajaSourceCompatibilityPolicy())
      .prepareArchive(zip, package, stop, std::move(progress));
}

PreparePackageResult SkinPackageStore::prepareFolder(
    const std::filesystem::path &folder, const SkinPackageId &package,
    std::stop_token stop, SkinProgressCallback progress,
    SkinSafetyPolicy) {
  return SkinArchiveImporter(roots_, aliases_, {},
                             beatorajaSourceCompatibilityPolicy())
      .prepareFolder(folder, package, stop, std::move(progress));
}

PublishPackageResult SkinPackageStore::publish(
    PreparedPackage &&prepared, PackageCollisionPolicy collisionPolicy,
    ProfileInventorySnapshot inventory, SkinEntryValidator &validator,
    std::stop_token stop, SkinProgressCallback progress) {
  PublishPackageResult result;
  result.package = prepared.packageId();
  result.entries.assign(prepared.entries().begin(), prepared.entries().end());
  if (poisoned_.load() || stop.stop_requested()) {
    if (poisoned_.load()) {
      result.diagnostics.push_back(storeDiagnostic(
          "skin_package_store_poisoned",
          "skin package storage requires a successful restart recovery"));
    }
    return result;
  }

  std::vector<SkinCatalogEntrySnapshot> validatedEntries;
  validatedEntries.reserve(prepared.entries().size());
  for (const SkinEntryId &entry : prepared.entries()) {
    if (progress) {
      try {
        progress({.phase = SkinProgressPhase::Validating});
      } catch (...) {
        result.diagnostics.push_back(
            storeDiagnostic("skin_package_progress_failed",
                            "skin package progress reporting failed"));
        return result;
      }
    }
    auto validation = validator.validate(
        prepared.readView(), entry, nullptr, stop,
        beatorajaSourceCompatibilityPolicy());
    (void)failClosedMismatchedConfigurationDigest(entry, validation);
    SkinCatalogEntrySnapshot catalogEntry{
        .entry = entry,
        .revisionDigest = prepared.candidateRevision().lowercaseSha256,
        .validation = validation.disposition,
        .metadata = std::move(validation.metadata)};
    catalogEntry.appendDiagnostics(validation.diagnostics);
    result.diagnostics.insert(
        result.diagnostics.end(),
        std::make_move_iterator(validation.diagnostics.begin()),
        std::make_move_iterator(validation.diagnostics.end()));
    if (validation.cancelled || stop.stop_requested()) {
      return result;
    }
    if (validation.disposition ==
            SkinValidationDisposition::SelectableGameplay &&
        validation.reconciledSettings &&
        lowercaseSha256(validation.configurationDigest)) {
      catalogEntry.validatedConfigurationDigests.push_back(
          std::move(validation.configurationDigest));
    }
    validatedEntries.push_back(std::move(catalogEntry));
  }

  struct ReplacementSelection {
    std::string key;
    SkinEntryId entry;
    EntryProfileSettings settings;
    std::string digest;
  };
  std::vector<ReplacementSelection> unchanged;
  const auto oldCatalog = catalog_.snapshot();
  std::vector<RevisionChoiceBackup> choiceBackups;
  for (const VersionedSkinProfileSettings &profile : inventory.profiles) {
    for (const auto &[skinType, selected] : selectedGameplayEntriesInPackage(
             profile.settings, prepared.packageId())) {
      const auto preparedEntry =
          std::ranges::find(prepared.entries(), selected);
      if (preparedEntry == prepared.entries().end()) {
        result.diagnostics.push_back(storeDiagnostic(
            "skin_package_selected_entry_missing",
            "a selected skin entry is absent from the replacement package"));
        return result;
      }
      const auto &targetEntries = profile.settings.entriesForTarget(skinType);
      const auto settings = targetEntries.find(selected);
      const auto *desired = settings == targetEntries.end() ? nullptr : &settings->second;
      const auto choicePath = revisionChoicePath(roots_, profile, skinType, selected);
      const auto restored = desired
          ? previousRevisionChoices(choicePath, selected,
                                    prepared.candidateRevision().lowercaseSha256, *desired)
          : std::nullopt;
      auto validation = validator.validate(
          prepared.readView(), selected, restored ? &*restored : desired, stop,
          skinType == 5 ? beatorajaSourceCompatibilityPolicy()
                        : SkinSafetyPolicy(profile.settings.safetyLevel));
      (void)failClosedMismatchedConfigurationDigest(selected, validation);
      result.diagnostics.insert(
          result.diagnostics.end(),
          std::make_move_iterator(validation.diagnostics.begin()),
          std::make_move_iterator(validation.diagnostics.end()));
      if (validation.cancelled || stop.stop_requested()) {
        return result;
      }
      if (!validatesGameplayTrait(validation, skinType) ||
          !validation.reconciledSettings ||
          !lowercaseSha256(validation.configurationDigest)) {
        result.diagnostics.push_back(storeDiagnostic(
            "skin_package_selected_configuration_invalid",
            "a selected skin configuration rejects the replacement package"));
        return result;
      }
      auto catalogEntry = std::ranges::find_if(
          validatedEntries,
          [&selected](const SkinCatalogEntrySnapshot &candidate) {
            return candidate.entry == selected;
          });
      if (desired && *validation.reconciledSettings == *desired) {
        unchanged.push_back({
            .key = activationKey(profile.profileId, selected, validation.configurationDigest,
                                 profile.orientation),
            .entry = selected,
            .settings = *desired,
            .digest = validation.configurationDigest});
      } else if (desired && skinConfigurationDigest(*desired) != validation.configurationDigest) {
        const auto previous = std::ranges::find(
            oldCatalog->entries, selected, &SkinCatalogEntrySnapshot::entry);
        if (previous != oldCatalog->entries.end() &&
            previous->revisionDigest != prepared.candidateRevision().lowercaseSha256) {
          choiceBackups.push_back({choicePath, previous->revisionDigest, *desired,
                                   validation.configurationDigest});
        }
      }
      if (catalogEntry != validatedEntries.end() &&
          std::ranges::find(catalogEntry->validatedConfigurationDigests,
                            validation.configurationDigest) ==
              catalogEntry->validatedConfigurationDigests.end()) {
        catalogEntry->validatedConfigurationDigests.push_back(
            std::move(validation.configurationDigest));
      }
    }
  }

  if (!ensureDirectoryNoFollow(roots_.visiblePackages)) {
    result.diagnostics.push_back(
        storeDiagnostic("skin_package_destination_unavailable",
                        "visible skin package storage cannot be inspected"));
    return result;
  }
  struct PhysicalCollision {
    fs::path path;
    std::optional<RetainedTreeCapability> capability;
  };
  std::vector<PhysicalCollision> physicalCollisions;
  std::error_code inventoryError;
  for (fs::directory_iterator child(roots_.visiblePackages, inventoryError),
       end;
       !inventoryError && child != end; ++child) {
    std::error_code typeError;
    if (!child->is_directory(typeError) || typeError ||
        aliases_.inspectNoFollow(child->path()) != SkinRejectedLinkKind::None) {
      continue;
    }
    const auto name = child->path().filename().generic_u8string();
    const std::string directoryName(reinterpret_cast<const char *>(name.data()),
                                    name.size());
    const auto normalized = normalizePackageId(directoryName);
    if (normalized.package &&
        normalized.package->collisionKey == prepared.packageId().collisionKey) {
      auto capability = RetainedTreeCapability::issue(child->path());
      if (!capability || !capability->existed() ||
          !capability->matchesIssuedIdentity()) {
        inventoryError = std::make_error_code(std::errc::io_error);
        break;
      }
      physicalCollisions.push_back(PhysicalCollision{
          .path = child->path(), .capability = std::move(capability)});
    }
  }
  if (inventoryError || physicalCollisions.size() > 1) {
    result.diagnostics.push_back(storeDiagnostic(
        "skin_package_physical_identity_ambiguous",
        "visible skin storage contains ambiguous normalized package roots"));
    return result;
  }
  if (!physicalCollisions.empty() &&
      collisionPolicy == PackageCollisionPolicy::Reject) {
    result.diagnostics.push_back(storeDiagnostic(
        "skin_package_collision",
        "a skin package with this normalized identity already exists"));
    return result;
  }

  const fs::path visible =
      roots_.visiblePackages /
      pathFromUtf8(prepared.packageId().directoryName);
  const fs::path oldVisible =
      physicalCollisions.empty() ? visible : physicalCollisions.front().path;
  auto visibleCapability =
      physicalCollisions.empty()
          ? RetainedTreeCapability::issue(oldVisible)
          : std::move(physicalCollisions.front().capability);
  if (!visibleCapability) {
    result.diagnostics.push_back(storeDiagnostic(
        "skin_package_destination_unavailable",
        "visible skin package destination cannot be inspected"));
    return result;
  }
  const bool destinationExists = !physicalCollisions.empty();

  SkinPackageCatalogSnapshot newCatalog = *oldCatalog;
  ++newCatalog.catalogGeneration;
  ++newCatalog.sourceGeneration;
  std::erase_if(newCatalog.packages, [&](const SkinPackageId &package) {
    return package.collisionKey == prepared.packageId().collisionKey;
  });
  std::erase_if(newCatalog.entries, [&](const SkinCatalogEntrySnapshot &entry) {
    return entry.entry.package.collisionKey ==
           prepared.packageId().collisionKey;
  });
  newCatalog.packages.push_back(prepared.packageId());
  newCatalog.entries.insert(newCatalog.entries.end(),
                            std::make_move_iterator(validatedEntries.begin()),
                            std::make_move_iterator(validatedEntries.end()));

  std::string oldTreeDigest;
  std::optional<std::vector<TreeMetadataRecord>> oldTreeManifest;
  std::optional<PreparedSkinRevision> oldRevisionPrepared;
  if (destinationExists) {
    oldTreeManifest = treeMetadataManifest(oldVisible, aliases_, true);
    SkinTreeSnapshotter snapshotter(roots_, aliases_, {},
                                    beatorajaSourceCompatibilityPolicy());
    auto oldSnapshot = snapshotter.snapshot(
        oldVisible, prepared.packageId(), stop, progress,
        SkinSnapshotSourceRootPin::RetainedByCaller);
    result.diagnostics.insert(
        result.diagnostics.end(),
        std::make_move_iterator(oldSnapshot.diagnostics.begin()),
        std::make_move_iterator(oldSnapshot.diagnostics.end()));
    if (!oldTreeManifest || !oldSnapshot.prepared) {
      return result;
    }
    oldTreeDigest = oldSnapshot.prepared->revision().lowercaseSha256;
    if (!visibleCapability->matchesIssuedIdentity() ||
        treeMetadataManifest(oldVisible, aliases_, true) != oldTreeManifest) {
      result.diagnostics.push_back(
          storeDiagnostic("skin_package_source_changed",
                          "visible skin package changed during inspection"));
      return result;
    }
    oldRevisionPrepared = std::move(*oldSnapshot.prepared);
  }
  auto operationReservation = reserveOperation(roots_.privateCatalog);
  if (!operationReservation) {
    result.diagnostics.push_back(
        storeDiagnostic("skin_package_operation_reservation_failed",
                        "skin package publication could not reserve unique "
                        "transaction storage"));
    return result;
  }
  const std::string operationId = operationReservation->operationId();
  const fs::path backup = roots_.visiblePackages.parent_path() /
                          ".skin-publication-backups" / operationId /
                          oldVisible.filename();
  PublicationJournal journal{
      .operationId = operationId,
      .phase = "intent-written",
      .package = prepared.packageId(),
      .destinationDirectory = prepared.packageId().directoryName,
      .oldVisibleDirectory = filenameUtf8(oldVisible),
      .visibleStagingToken = prepared.visibleStagingRoot().filename().string(),
      .visibleBackupToken = operationId,
      .oldPresent = destinationExists,
      .oldTreeDigest = oldTreeDigest,
      .newTreeDigest = prepared.candidateRevision().lowercaseSha256,
      .oldRevisionDigest = oldTreeDigest,
      .newRevisionDigest = prepared.candidateRevision().lowercaseSha256,
      .oldRevisionStagingToken =
          oldRevisionPrepared ? filenameUtf8(oldRevisionPrepared->stagingRoot())
                              : std::string{},
      .revisionStagingToken = prepared.readView().root().filename().string(),
      .catalogFileName = "catalog.json",
      .catalogStagingToken = operationId + "-new.json",
      .catalogBackupToken = operationId + "-old.json",
      .oldCatalogGeneration = oldCatalog->catalogGeneration,
      .newCatalogGeneration = newCatalog.catalogGeneration,
      .oldSourceGeneration = oldCatalog->sourceGeneration,
      .newSourceGeneration = newCatalog.sourceGeneration,
      .oldCatalogDigest = catalog_.snapshotDigest(*oldCatalog),
      .newCatalogDigest = catalog_.snapshotDigest(newCatalog)};
  const fs::path catalogStaging = roots_.privateCatalog /
                                  ".publication-staging" /
                                  journal.catalogStagingToken;
  const fs::path catalogBackup = roots_.privateCatalog /
                                 ".publication-backups" /
                                 journal.catalogBackupToken;
  const fs::path journalPath =
      roots_.privateCatalog / "publication-journal.json";

  auto fence = profileSnapshots_.tryAcquireInventoryCommitFence(inventory);
  if (!fence) {
    result.retryableInventoryRace = true;
    result.retryPrepared = std::move(prepared);
    result.diagnostics.push_back(storeDiagnostic(
        "skin_package_profile_inventory_changed",
        "profile inventory changed before skin package publication"));
    return result;
  }
  {
    std::scoped_lock lock(stateMutex_);
    if (catalogMutationInFlight_ ||
        stateCatalogGeneration_ != oldCatalog->catalogGeneration ||
        stateSourceGeneration_ != oldCatalog->sourceGeneration) {
      result.retryableInventoryRace = true;
      result.retryPrepared = std::move(prepared);
      result.diagnostics.push_back(storeDiagnostic(
          "skin_package_catalog_changed",
          "skin catalog changed before skin package publication"));
      return result;
    }
    catalogMutationInFlight_ = true;
  }
  LockedFlagReset mutationReset(stateMutex_, catalogMutationInFlight_);
  const auto clearMutation = [&] { mutationReset.reset(); };

  const bool physicalMatches =
      visibleCapability->matchesIssuedIdentity() &&
      (!destinationExists ||
       treeMetadataManifest(oldVisible, aliases_, true) == oldTreeManifest);
  if (!physicalMatches || stop.stop_requested()) {
    clearMutation();
    result.retryableInventoryRace = !stop.stop_requested();
    result.retryPrepared = std::move(prepared);
    result.diagnostics.push_back(
        storeDiagnostic("skin_package_source_changed",
                        "visible skin package changed before publication"));
    return result;
  }

  std::error_code directoryError;
  if (!ensureDirectoryNoFollow(backup.parent_path()) ||
      !ensureDirectoryNoFollow(roots_.privateCatalog)) {
    directoryError = std::make_error_code(std::errc::io_error);
  }
  if (directoryError) {
    clearMutation();
    result.diagnostics.push_back(
        storeDiagnostic("skin_package_publication_storage_failed",
                        "skin package publication storage cannot be prepared"));
    return result;
  }
  // No replacement may become visible until its superseded preferences
  // are durable. A rollback still has its original profile digest.
  for (const auto &choice : choiceBackups) {
    if (!saveRevisionChoices(choice)) {
      clearMutation();
      result.diagnostics.push_back(storeDiagnostic(
          "skin_package_choice_backup_failed", "Unable to preserve the previous skin choices"));
      return result;
    }
  }
  if (!writeJournal(journalPath, journal, result.diagnostics)) {
    clearMutation();
    return result;
  }

  bool rollbackAttempted = false;
  bool rollbackSucceeded = false;
  const auto rollback = [&]() noexcept -> bool {
    if (rollbackAttempted) {
      return rollbackSucceeded;
    }
    rollbackAttempted = true;
    try {
      std::vector<SkinDiagnostic> rollbackDiagnostics;
      bool visibleRestored = true;
      const bool newVisible =
          treeDigestMatches(visible, prepared.packageId(),
                            journal.newTreeDigest, roots_, aliases_,
                            SkinSnapshotSourceRootPin::RetainedByCaller);
      if (newVisible) {
        const fs::path rollbackQuarantine =
            roots_.visiblePackages.parent_path() / ".skin-recovery-quarantine" /
            ("q-" + nextOperationId().substr(3));
        std::vector<SkinDiagnostic> relocationDiagnostics;
        visibleRestored =
            ensureDirectoryNoFollow(rollbackQuarantine.parent_path()) &&
            prepared.relocateVisibleOwnershipTo(rollbackQuarantine,
                                                relocationDiagnostics);
      }
      if (destinationExists &&
          !treeDigestMatches(oldVisible, prepared.packageId(), oldTreeDigest,
                             roots_, aliases_,
                             SkinSnapshotSourceRootPin::RetainedByCaller)) {
        const bool restoredFromBackup =
            treeDigestMatches(backup, prepared.packageId(), oldTreeDigest,
                              roots_, aliases_,
                              SkinSnapshotSourceRootPin::RetainedByCaller) &&
            visibleCapability->matchesIssuedIdentity() &&
            visibleCapability->renameTo(oldVisible);
        const fs::path stableOldRevision =
            roots_.privateRevisions / oldTreeDigest;
        const bool restoredFromRevision =
            !restoredFromBackup &&
            treeDigestMatches(stableOldRevision, prepared.packageId(),
                              oldTreeDigest, roots_, aliases_) &&
            materializeStableRevision(stableOldRevision, oldVisible,
                                      prepared.packageId(), oldTreeDigest,
                                      rollbackDiagnostics);
        visibleRestored =
            (restoredFromBackup || restoredFromRevision) && visibleRestored;
      }
      if (!destinationExists) {
        std::error_code visibleError;
        const auto status = fs::symlink_status(visible, visibleError);
        visibleRestored =
            (status.type() == fs::file_type::not_found ||
             visibleError == std::errc::no_such_file_or_directory) &&
            visibleRestored;
      }
      const bool catalogRestored =
          catalog_.replaceSnapshotDurably(*oldCatalog, rollbackDiagnostics);
      const bool generationRestored = visibleRestored && catalogRestored;
      bool finalized = false;
      if (generationRestored) {
        const bool stagingClean = quarantineTree(
            catalogStaging, roots_.privateCatalog / ".recovery-quarantine",
            operationId, "in-process-catalog-staging");
        const bool backupClean = quarantineTree(
            catalogBackup, roots_.privateCatalog / ".recovery-quarantine",
            operationId, "in-process-catalog-backup");
        const bool oldVisibleBackupClean =
            !destinationExists ||
            visibleCapability->currentPath() == oldVisible ||
            quarantineTree(*visibleCapability,
                           roots_.visiblePackages.parent_path() /
                               ".skin-recovery-quarantine",
                           operationId, "in-process-visible-backup");
        if (stagingClean && backupClean && oldVisibleBackupClean &&
            operationReservation->release()) {
          std::error_code removeError;
          fs::remove(journalPath, removeError);
          std::string syncError;
          finalized = !removeError && atomic_file::syncDirectory(
                                          roots_.privateCatalog, syncError);
        }
      }
      rollbackSucceeded = generationRestored && finalized;
    } catch (...) {
      rollbackSucceeded = false;
    }
    clearMutation();
    if (!rollbackSucceeded) {
      // Keep the journal and every still-useful generation copy. Restart
      // recovery is the only authority allowed to choose a complete
      // generation after an incomplete in-process rollback.
      poisoned_.store(true);
      appendDiagnosticNoThrow(
          result.diagnostics, "skin_package_publication_rollback_failed",
          "skin package publication could not restore and finalize a complete "
          "generation");
    }
    return rollbackSucceeded;
  };
  ScopeRollback rollbackGuard(rollback);

  operationReservation->retainForRecovery();
  if (!catalog_.writeSnapshotFile(catalogStaging, newCatalog,
                                  result.diagnostics) ||
      !catalog_.writeSnapshotFile(catalogBackup, *oldCatalog,
                                  result.diagnostics)) {
    rollback();
    return result;
  }
  std::optional<SkinRevisionLease> stableOldRevisionLease;
  if (oldRevisionPrepared) {
    std::string oldRevisionError;
    stableOldRevisionLease =
        std::move(*oldRevisionPrepared).publish(oldRevisionError);
    if (!stableOldRevisionLease) {
      result.diagnostics.push_back(
          storeDiagnostic("skin_package_old_revision_publication_failed",
                          "unable to publish stable rollback evidence for the "
                          "visible package"));
      rollback();
      return result;
    }
    journal.phase = "old-revision-parent-synced";
    if (!writeJournal(journalPath, journal, result.diagnostics)) {
      rollback();
      return result;
    }
  }

  if (destinationExists) {
    if (!visibleCapability->renameTo(backup)) {
      result.diagnostics.push_back(storeDiagnostic(
          "skin_package_backup_failed",
          "unable to retain the previous visible skin package"));
      rollback();
      return result;
    }
    journal.phase = "visible-backup-parent-synced";
    if (!writeJournal(journalPath, journal, result.diagnostics)) {
      rollback();
      return result;
    }
  }
  if (!prepared.renameVisibleStagingTo(visible, result.diagnostics)) {
    rollback();
    return result;
  }
  journal.phase = "visible-parent-synced";
  if (!writeJournal(journalPath, journal, result.diagnostics)) {
    rollback();
    return result;
  }

  std::string revisionError;
  auto revisionLease = prepared.publishRevision(revisionError);
  if (!revisionLease) {
    result.diagnostics.push_back(
        storeDiagnostic("skin_package_revision_publication_failed",
                        "unable to publish immutable skin package revision"));
    rollback();
    return result;
  }
  using RevisionNode = decltype(revisionLeases_)::node_type;
  using RevisionPinNode = decltype(revisionPins_)::node_type;
  RevisionNode revisionNode;
  RevisionPinNode revisionPinNode;
  ActivationMap replacementActivations;
  try {
    for (auto &selection : unchanged) {
      replacementActivations.emplace(
          std::move(selection.key),
          ValidatedSkinActivation{.revision = revisionLease->clone(),
                                  .entry = std::move(selection.entry),
                                  .reconciledSettings = std::move(selection.settings),
                                  .configurationDigest = std::move(selection.digest)});
    }
    const std::string key =
        revisionKey(revisionLease->revision().package,
                    revisionLease->revision().lowercaseSha256);
    decltype(revisionLeases_) reservedRevision;
    decltype(revisionPins_) reservedPin;
    reservedPin.emplace(key, revisionLease->weakPin());
    reservedRevision.emplace(key, std::move(*revisionLease));
    revisionPinNode = reservedPin.extract(reservedPin.begin());
    revisionNode = reservedRevision.extract(reservedRevision.begin());
  } catch (...) {
    rollback();
    return result;
  }
  journal.phase = "revision-parent-synced";
  if (!writeJournal(journalPath, journal, result.diagnostics)) {
    rollback();
    return result;
  }

  if (!catalog_.replaceSnapshotDurably(std::move(newCatalog),
                                       result.diagnostics)) {
    rollback();
    return result;
  }
  journal.phase = "catalog-parent-synced";
  if (!writeJournal(journalPath, journal, result.diagnostics)) {
    rollback();
    return result;
  }

  prepared.releaseVisibleOwnership();
  {
    std::scoped_lock lock(stateMutex_);
    std::erase_if(revisionLeases_, [&](const auto &item) {
      return item.second.revision().package.collisionKey ==
             prepared.packageId().collisionKey;
    });
    revisionLeases_.insert(std::move(revisionNode));
    revisionPins_.insert(std::move(revisionPinNode));
    std::erase_if(activations_, [&](const auto &item) {
      return item.second.entry.package.collisionKey ==
             prepared.packageId().collisionKey;
    });
    activations_.merge(replacementActivations);
    stateCatalogGeneration_ = oldCatalog->catalogGeneration + 1;
    stateSourceGeneration_ = oldCatalog->sourceGeneration + 1;
    catalogMutationInFlight_ = false;
  }
  mutationReset.dismiss();
  rollbackGuard.dismiss();
  std::array<fs::path, 2> quarantinedMetadata;
  const bool cleanupComplete =
      quarantineTree(*visibleCapability,
                     roots_.visiblePackages.parent_path() /
                         ".skin-recovery-quarantine",
                     operationId, "committed-backup") &&
      quarantineTree(catalogStaging,
                     roots_.privateCatalog / ".recovery-quarantine",
                     operationId, "committed-catalog-staging", &quarantinedMetadata[0]) &&
      quarantineTree(catalogBackup,
                     roots_.privateCatalog / ".recovery-quarantine",
                     operationId, "committed-catalog-backup", &quarantinedMetadata[1]) &&
      operationReservation->release();
  bool journalRemoved = false;
  if (cleanupComplete) {
    fs::remove(journalPath, directoryError);
    std::string syncError;
    journalRemoved = !directoryError && atomic_file::syncDirectory(
                                            roots_.privateCatalog, syncError);
  }
  if (!journalRemoved) {
    poisoned_.store(true);
    result.diagnostics.push_back(
        storeDiagnostic("skin_package_journal_cleanup_failed",
                        "published package retained a recovery journal"));
  } else {
    reclaimCommittedBackups(*visibleCapability, quarantinedMetadata, result.diagnostics);
  }
  result.published = true;
  return result;
}

ScanPackagesResult SkinPackageStore::rescanVisibleSources(
    std::stop_token stop, SkinProgressCallback progress,
    ProfileInventorySnapshot inventory, SkinEntryValidator &validator) {
  ScanPackagesResult result;
  if (poisoned_.load()) {
    result.diagnostics.push_back(storeDiagnostic(
        "skin_package_store_poisoned",
        "skin package storage requires a successful restart recovery"));
    return result;
  }

  struct ScannedPackage {
    SkinPackageId package;
    std::optional<PreparedSkinRevision> revision;
    std::vector<SkinCatalogEntrySnapshot> entries;
    std::vector<SkinDiagnostic> diagnostics;
  };
  struct VisibleInventoryEntry {
    SkinPackageId package;
    fs::path path;
  };
  std::vector<ScannedPackage> scanned;
  std::vector<VisibleInventoryEntry> visibleInventory;
  std::map<std::string, std::size_t, std::less<>> collisionCounts;
  const auto oldCatalog = catalog_.snapshot();
  // A live lease points at the edited path itself. Only a private revision
  // can still supply the bytes that passed the previous validation.
  const auto rejectEntry = [&](SkinCatalogEntrySnapshot &row) {
    row.validatedConfigurationDigests.clear();
    if (row.validation == SkinValidationDisposition::SelectableGameplay) {
      row.validation = SkinValidationDisposition::Invalid;
    }
    if (roots_.liveSources) {
      return;
    }
    const auto previous = std::ranges::find(
        oldCatalog->entries, row.entry, &SkinCatalogEntrySnapshot::entry);
    if (previous != oldCatalog->entries.end() &&
        previous->validation == SkinValidationDisposition::SelectableGameplay) {
      auto current = std::move(row.diagnostics);
      row = *previous;
      row.diagnostics.clear();
      row.diagnostics.push_back(storeDiagnostic(
          "skin_package_last_known_good_retained",
          "an invalid visible edit retained the last validated revision"));
      row.appendDiagnostics(current);
    }
  };
  std::error_code iteratorError;
  if (!ensureDirectoryNoFollow(roots_.visiblePackages)) {
    iteratorError = std::make_error_code(std::errc::io_error);
  }
  for (fs::directory_iterator iterator(roots_.visiblePackages, iteratorError),
       end;
       !iteratorError && iterator != end; ++iterator) {
    if (stop.stop_requested()) {
      result.cancelled = true;
      return result;
    }
    const auto nameUtf8 = iterator->path().filename().generic_u8string();
    const std::string directoryName(
        reinterpret_cast<const char *>(nameUtf8.data()), nameUtf8.size());
    // Older iOS builds placed mutable catalog state below Documents/Skins.
    // Never treat that migration residue as a user skin package.
    if (directoryName == "_runtime") {
      continue;
    }
    if (SkinArchiveImporter::isPendingImport(roots_, directoryName) &&
        std::ranges::none_of(oldCatalog->packages, [&](const auto &package) {
          return package.directoryName == directoryName;
        }) &&
        std::ranges::none_of(inventory.profiles, [&](const auto &profile) {
          const auto &settings = profile.settings;
          return (settings.selected7KeyEntry &&
                  settings.selected7KeyEntry->package.directoryName == directoryName) ||
                 std::ranges::any_of(settings.selectedSkinEntries, [&](const auto &item) {
                   return item.second.package.directoryName == directoryName;
                 });
        })) {
      continue;
    }
    const auto packageResult = normalizePackageId(directoryName);
    std::error_code typeError;
    // Files.isDirectory and Files.list in SkinConfiguration scan an authored
    // skin root through a directory symlink.  The snapshotter owns cycle
    // detection and materializes the target into the private revision.
    if (!iterator->is_directory(typeError) || typeError) {
      result.diagnostics.push_back(storeDiagnostic(
          "skin_package_loose_root_entry",
          "the Skins root contains a loose or unsupported entry"));
      continue;
    }
    if (!packageResult.package) {
      result.diagnostics.push_back(storeDiagnostic(
          "skin_package_directory_invalid",
          "a direct child of the Skins root has an invalid package name"));
      continue;
    }
    ++collisionCounts[packageResult.package->collisionKey];
    visibleInventory.push_back(
        {.package = *packageResult.package, .path = iterator->path()});
  }
  if (iteratorError) {
    result.diagnostics.push_back(
        storeDiagnostic("skin_package_scan_failed",
                        "unable to enumerate the visible skin package root"));
    return result;
  }

  std::set<std::string, std::less<>> reportedAmbiguities;
  for (VisibleInventoryEntry &inventoryEntry : visibleInventory) {
    if (stop.stop_requested()) {
      result.cancelled = true;
      return result;
    }
    if (collisionCounts[inventoryEntry.package.collisionKey] > 1) {
      if (reportedAmbiguities.insert(inventoryEntry.package.collisionKey)
              .second) {
        result.diagnostics.push_back(storeDiagnostic(
            "skin_package_physical_identity_ambiguous",
            "multiple visible directories normalize to one package identity"));
      }
      continue;
    }
    ScannedPackage work{.package = inventoryEntry.package};
    SkinTreeSnapshotter snapshotter(roots_, aliases_);
    auto snapshot =
        snapshotter.snapshot(inventoryEntry.path, work.package, stop, progress);
    work.diagnostics.insert(
        work.diagnostics.end(),
        std::make_move_iterator(snapshot.diagnostics.begin()),
        std::make_move_iterator(snapshot.diagnostics.end()));
    if (snapshot.cancelled || stop.stop_requested()) {
      result.cancelled = true;
      return result;
    }
    if (!snapshot.prepared) {
      scanned.push_back(std::move(work));
      continue;
    }
    auto entries =
        discoverEntries(snapshot.prepared->readView(), stop, work.diagnostics);
    if (!entries) {
      if (stop.stop_requested()) {
        result.cancelled = true;
        return result;
      }
      scanned.push_back(std::move(work));
      continue;
    }
    std::set<std::string, std::less<>> rejected;
    for (const SkinEntryId &entry : *entries) {
      auto validation = validator.validate(
          snapshot.prepared->readView(), entry, nullptr, stop,
          beatorajaSourceCompatibilityPolicy());
      (void)failClosedMismatchedConfigurationDigest(entry, validation);
      if (validation.cancelled || stop.stop_requested()) {
        result.cancelled = true;
        return result;
      }
      SkinCatalogEntrySnapshot catalogEntry{
          .entry = entry,
          .revisionDigest = snapshot.prepared->revision().lowercaseSha256,
          .validation = validation.disposition,
          .metadata = std::move(validation.metadata)};
      catalogEntry.appendDiagnostics(validation.diagnostics);
      if (validation.disposition ==
              SkinValidationDisposition::SelectableGameplay &&
          validation.reconciledSettings &&
          lowercaseSha256(validation.configurationDigest)) {
        catalogEntry.validatedConfigurationDigests.push_back(
            std::move(validation.configurationDigest));
      } else {
        rejectEntry(catalogEntry);
        rejected.insert(entry.collisionKey);
      }
      work.entries.push_back(std::move(catalogEntry));
      result.discoveredEntries.push_back(entry);
    }

    for (const VersionedSkinProfileSettings &profile : inventory.profiles) {
      for (const auto &[skinType, selected] :
           selectedGameplayEntriesInPackage(profile.settings, work.package)) {
        const auto selectedEntry = std::ranges::find_if(
            work.entries,
            [&selected](const SkinCatalogEntrySnapshot &candidate) {
              return candidate.entry == selected;
            });
        if (selectedEntry == work.entries.end()) {
          work.diagnostics.push_back(storeDiagnostic(
              "skin_package_selected_entry_missing",
              "a selected skin entry is absent from the visible package"));
          continue;
        }
        if (rejected.contains(selected.collisionKey)) {
          continue;
        }
        const auto &targetEntries = profile.settings.entriesForTarget(skinType);
        const auto desired = targetEntries.find(selected);
        auto validation = validator.validate(
            snapshot.prepared->readView(), selected,
            desired == targetEntries.end() ? nullptr
                                                      : &desired->second,
            stop, beatorajaSourceCompatibilityPolicy());
        (void)failClosedMismatchedConfigurationDigest(selected, validation);
        if (validation.cancelled || stop.stop_requested()) {
          result.cancelled = true;
          return result;
        }
        selectedEntry->appendDiagnostics(validation.diagnostics);
        if (validatesGameplayTrait(validation, skinType) &&
            validation.reconciledSettings &&
            lowercaseSha256(validation.configurationDigest)) {
          if (std::ranges::find(selectedEntry->validatedConfigurationDigests,
                                validation.configurationDigest) ==
              selectedEntry->validatedConfigurationDigests.end()) {
            selectedEntry->validatedConfigurationDigests.push_back(
                std::move(validation.configurationDigest));
          }
        } else {
          rejectEntry(*selectedEntry);
          rejected.insert(selected.collisionKey);
        }
      }
    }
    work.revision = std::move(snapshot.prepared);
    scanned.push_back(std::move(work));
  }

  SkinPackageCatalogSnapshot next;
  next.catalogGeneration = oldCatalog->catalogGeneration + 1;
  next.sourceGeneration = oldCatalog->sourceGeneration + 1;
  for (ScannedPackage &work : scanned) {
    next.packages.push_back(work.package);
    if (work.revision) {
      next.entries.insert(next.entries.end(), work.entries.begin(),
                          work.entries.end());
    } else {
      for (const SkinCatalogEntrySnapshot &oldEntry : oldCatalog->entries) {
        if (oldEntry.entry.package != work.package) {
          continue;
        }
        SkinCatalogEntrySnapshot retained = oldEntry;
        retained.diagnostics.clear();
        retained.appendDiagnostics(work.diagnostics);
        rejectEntry(retained);
        next.entries.push_back(std::move(retained));
      }
    }
    result.diagnostics.insert(result.diagnostics.end(),
                              work.diagnostics.begin(), work.diagnostics.end());
  }
  std::ranges::sort(next.packages, {}, &SkinPackageId::collisionKey);
  std::ranges::sort(next.entries, {},
                    [](const SkinCatalogEntrySnapshot &entry) {
                      return entry.entry.collisionKey;
                    });

  std::map<std::string, SkinRevisionLease, std::less<>> published;
  {
    std::scoped_lock lock(stateMutex_);
    for (const SkinCatalogEntrySnapshot &entry : next.entries) {
      const std::string key =
          revisionKey(entry.entry.package, entry.revisionDigest);
      const auto retained = revisionLeases_.find(key);
      if (retained != revisionLeases_.end() && !published.contains(key)) {
        published.emplace(key, retained->second.clone());
      }
    }
  }

  auto fence = profileSnapshots_.tryAcquireInventoryCommitFence(inventory);
  if (!fence) {
    result.retryableInventoryRace = true;
    result.diagnostics.push_back(storeDiagnostic(
        "skin_package_profile_inventory_changed",
        "profile inventory changed before the visible scan commit"));
    return result;
  }
  const auto current = catalog_.snapshot();
  if (current->catalogGeneration != oldCatalog->catalogGeneration ||
      current->sourceGeneration != oldCatalog->sourceGeneration) {
    result.retryableInventoryRace = true;
    result.diagnostics.push_back(
        storeDiagnostic("skin_package_catalog_changed",
                        "skin catalog changed before the visible scan commit"));
    return result;
  }
  {
    std::scoped_lock lock(stateMutex_);
    if (catalogMutationInFlight_ ||
        stateCatalogGeneration_ != oldCatalog->catalogGeneration ||
        stateSourceGeneration_ != oldCatalog->sourceGeneration) {
      result.retryableInventoryRace = true;
      result.diagnostics.push_back(storeDiagnostic(
          "skin_package_catalog_changed",
          "skin catalog changed before the visible scan commit"));
      return result;
    }
    catalogMutationInFlight_ = true;
  }
  LockedFlagReset mutationReset(stateMutex_, catalogMutationInFlight_);

  for (ScannedPackage &work : scanned) {
    if (!work.revision) {
      continue;
    }
    std::string error;
    auto lease = std::move(*work.revision).publish(error);
    if (!lease) {
      {
        std::scoped_lock lock(stateMutex_);
        catalogMutationInFlight_ = false;
      }
      result.diagnostics.push_back(storeDiagnostic(
          "skin_package_revision_publication_failed",
          "unable to publish a scanned immutable skin revision"));
      return result;
    }
    try {
      published.emplace(
          revisionKey(work.package, lease->revision().lowercaseSha256),
          std::move(*lease));
    } catch (...) {
      std::scoped_lock lock(stateMutex_);
      catalogMutationInFlight_ = false;
      return result;
    }
  }
  std::map<std::string, SkinRevisionWeakPin, std::less<>> publishedPins;
  try {
    for (const auto &[key, lease] : published) {
      publishedPins.emplace(key, lease.weakPin());
    }
  } catch (...) {
    std::scoped_lock lock(stateMutex_);
    catalogMutationInFlight_ = false;
    return result;
  }
  if (!catalog_.replaceSnapshotDurably(next, result.diagnostics)) {
    std::scoped_lock lock(stateMutex_);
    catalogMutationInFlight_ = false;
    return result;
  }
  {
    std::scoped_lock lock(stateMutex_);
    revisionLeases_.clear();
    revisionLeases_.merge(published);
    for (const auto &[key, pin] : publishedPins) {
      (void)pin;
      revisionPins_.erase(key);
    }
    revisionPins_.merge(publishedPins);
    stateCatalogGeneration_ = next.catalogGeneration;
    stateSourceGeneration_ = next.sourceGeneration;
    catalogMutationInFlight_ = false;
    std::erase_if(activations_, [&](const auto &item) {
      return !std::ranges::any_of(
          next.entries, [&](const SkinCatalogEntrySnapshot &entry) {
            return entry.entry == item.second.entry &&
                   entry.validation ==
                       SkinValidationDisposition::SelectableGameplay &&
                   entry.revisionDigest ==
                       item.second.revision.revision().lowercaseSha256 &&
                   std::ranges::find(entry.validatedConfigurationDigests,
                                     item.second.configurationDigest) !=
                       entry.validatedConfigurationDigests.end();
          });
    });
  }
  mutationReset.dismiss();
  result.sourceGeneration = next.sourceGeneration;
  return result;
}

PrepareActivationResult SkinPackageStore::prepareActivation(
    const VersionedSkinProfileSettings &base, const SkinEntryId &entry,
    SkinProfileSettings candidateProfileSettings, SkinEntryValidator &validator,
    std::stop_token stop, std::optional<int> targetSkinType) {
  PrepareActivationResult result;
  if (poisoned_.load()) {
    result.diagnostics.push_back(storeDiagnostic(
        "skin_package_store_poisoned",
        "skin package storage requires a successful restart recovery"));
    return result;
  }
  const auto catalogSnapshot = catalog_.snapshot();
  const auto catalogEntry =
      std::ranges::find_if(catalogSnapshot->entries,
                           [&entry](const SkinCatalogEntrySnapshot &candidate) {
                             return candidate.entry == entry;
                           });
  {
    std::scoped_lock lock(stateMutex_);
    for (const auto &[key, activation] : activations_) {
      const std::string prefix = orientationActivationPrefix(base.profileId, base.orientation);
      if (key.starts_with(prefix) && activation.entry == entry) {
        result.previousActivation = cloneActivation(activation);
        break;
      }
    }
  }
  if (catalogEntry == catalogSnapshot->entries.end()) {
    result.diagnostics.push_back(storeDiagnostic(
        "skin_activation_entry_missing",
        "the requested skin entry is not present in the current catalog"));
    return result;
  }
  if (catalogEntry->validation != SkinValidationDisposition::SelectableGameplay) {
    result.diagnostics = catalogEntry->diagnostics;
    result.diagnostics.push_back(storeDiagnostic(
        "skin_activation_entry_invalid", "the requested skin needs a successful rescan"));
    return result;
  }

  std::optional<SkinRevisionLease> lease;
  std::uint64_t capturedCatalogGeneration = 0;
  std::uint64_t capturedSourceGeneration = 0;
  {
    std::scoped_lock lock(stateMutex_);
    capturedCatalogGeneration = stateCatalogGeneration_;
    capturedSourceGeneration = stateSourceGeneration_;
    const auto revision = revisionLeases_.find(
        revisionKey(entry.package, catalogEntry->revisionDigest));
    if (revision != revisionLeases_.end()) {
      lease = revision->second.clone();
    }
  }
  if (!lease) {
    result.diagnostics.push_back(storeDiagnostic(
        "skin_activation_revision_missing",
        "the requested immutable skin revision is unavailable"));
    return result;
  }
  if (stop.stop_requested()) {
    result.cancelled = true;
    return result;
  }
  candidateProfileSettings.sanitize();
  const int target = targetSkinType.value_or(
      catalogEntry->metadata ? catalogEntry->metadata->skinType : -1);
  if (!skinTargetTraitForType(target) || !catalogEntry->metadata ||
      skinSourceTypeForTarget(target) != catalogEntry->metadata->skinType) {
    result.diagnostics.push_back(storeDiagnostic(
        "skin_activation_target_incompatible", "the skin does not support this gameplay mode"));
    return result;
  }
  auto &targetEntries = candidateProfileSettings.entriesForTarget(target);
  const auto desired = targetEntries.find(entry);
  if (desired != targetEntries.end() && candidateProfileSettings == base.settings) {
    if (auto restored = previousRevisionChoices(
            revisionChoicePath(roots_, base, target, entry), entry,
            catalogEntry->revisionDigest, desired->second)) {
      desired->second = std::move(*restored);
    }
  }
  const SkinSafetyPolicy validationPolicy =
      catalogEntry->metadata && catalogEntry->metadata->skinType == 5
          ? beatorajaSourceCompatibilityPolicy()
          : SkinSafetyPolicy(candidateProfileSettings.safetyLevel);
  auto validation = validator.validate(
      lease->readView(), entry,
      desired == targetEntries.end() ? nullptr : &desired->second,
      stop, validationPolicy);
  (void)failClosedMismatchedConfigurationDigest(entry, validation);
  result.diagnostics.insert(
      result.diagnostics.end(),
      std::make_move_iterator(validation.diagnostics.begin()),
      std::make_move_iterator(validation.diagnostics.end()));
  if (validation.cancelled || stop.stop_requested()) {
    result.cancelled = true;
    return result;
  }
  if (validation.disposition != SkinValidationDisposition::SelectableGameplay ||
      !validation.reconciledSettings || !validation.metadata ||
      !skinTargetTraitForType(validation.metadata->skinType) ||
      skinSourceTypeForTarget(target) != validation.metadata->skinType ||
      !lowercaseSha256(validation.configurationDigest)) {
    result.diagnostics.push_back(
        storeDiagnostic("skin_activation_configuration_invalid",
                        "the requested skin configuration is not selectable"));
    return result;
  }
  candidateProfileSettings.selectedSkinEntries.insert_or_assign(
      target, entry);
  targetEntries.insert_or_assign(
      entry, *validation.reconciledSettings);
  candidateProfileSettings.sanitize();
  const auto &durableEntries = candidateProfileSettings.entriesForTarget(target);
  const auto durableSettings = durableEntries.find(entry);
  if (durableSettings == durableEntries.end() ||
      durableSettings->second != *validation.reconciledSettings ||
      skinConfigurationDigest(durableSettings->second) !=
          validation.configurationDigest) {
    result.diagnostics.push_back(storeDiagnostic(
        "skin_configuration_digest_mismatch",
        "validated skin settings do not match their durable profile digest"));
    return result;
  }
  std::optional<ProfileInventorySnapshot> evictionInventory;
  const auto &digests = catalogEntry->validatedConfigurationDigests;
  if (digests.size() == SkinCatalogEntrySnapshot::maxConfigurations &&
      std::ranges::find(digests, validation.configurationDigest) == digests.end()) {
    // Only the preparation worker waits for the independent profile reader.
    // Never discard a configuration on the basis of the current user alone.
    const auto ticket = profileSnapshots_.beginSnapshotAllProfiles();
    while (ticket && !stop.stop_requested()) {
      auto inventory = profileSnapshots_.pollSnapshotAllProfiles(ticket);
      if (inventory) {
        if (inventory->complete && !inventory->cancelled) {
          evictionInventory = std::move(inventory->inventory);
        }
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (ticket) {
      profileSnapshots_.cancelSnapshotAllProfiles(ticket);
    }
    if (!evictionInventory || stop.stop_requested()) {
      result.cancelled = stop.stop_requested();
      result.diagnostics.push_back(storeDiagnostic(
          "skin_activation_inventory_incomplete",
          "Cannot check which saved skin configurations are still selected"));
      return result;
    }
  }
  result.prepared = PreparedSkinActivation{
      .sourceGeneration = capturedSourceGeneration,
      .catalogGeneration = capturedCatalogGeneration,
      .expectedProfileGeneration = base.generation,
      .profileId = base.profileId,
      .activation =
          ValidatedSkinActivation{
              .revision = std::move(*lease),
              .entry = entry,
              .reconciledSettings = *validation.reconciledSettings,
              .configurationDigest = std::move(validation.configurationDigest)},
      .candidateProfileSettings = std::move(candidateProfileSettings),
      .orientation = base.orientation,
      .evictionInventory = std::move(evictionInventory)};
  return result;
}

CommitActivationResult SkinPackageStore::beginPreparedActivationCommit(
    PreparedSkinActivation &&prepared, ISkinProfileSettingsOwner &owner) {
  CommitActivationResult result;
  if (poisoned_.load()) {
    result.diagnostics.push_back(storeDiagnostic(
        "skin_package_store_poisoned",
        "skin package storage requires a successful restart recovery"));
    return result;
  }
  {
    std::scoped_lock lock(stateMutex_);
    if (stateSourceGeneration_ != prepared.sourceGeneration ||
        stateCatalogGeneration_ != prepared.catalogGeneration) {
      result.disposition = ActivationCommitDisposition::SourceGenerationChanged;
      result.diagnostics.push_back(
          storeDiagnostic("skin_activation_source_changed",
                          "skin source changed after activation validation"));
      return result;
    }
  }
  const VersionedSkinProfileSettings ownerSnapshot =
      owner.snapshot(prepared.profileId, prepared.orientation);
  if (ownerSnapshot.generation != prepared.expectedProfileGeneration) {
    result.disposition = ActivationCommitDisposition::ProfileGenerationChanged;
    result.profileSnapshot = ownerSnapshot;
    return result;
  }
  SkinProfileSettings ownerCandidate = prepared.candidateProfileSettings;
  const SkinProfileId profile = prepared.profileId;
  const std::uint64_t expectedProfileGeneration =
      prepared.expectedProfileGeneration;
  const std::uint64_t sourceGeneration = prepared.sourceGeneration;
  const std::uint64_t catalogGeneration = prepared.catalogGeneration;
  const auto currentCatalog = catalog_.snapshot();
  std::optional<SkinPackageCatalog::PreparedWrite> catalogUpdate;
  const auto catalogEntry = std::ranges::find_if(
      currentCatalog->entries, [&](const SkinCatalogEntrySnapshot &entry) {
        return entry.entry == prepared.activation.entry &&
               entry.revisionDigest ==
                   prepared.activation.revision.revision().lowercaseSha256;
      });
  if (catalogEntry == currentCatalog->entries.end() ||
      currentCatalog->catalogGeneration != catalogGeneration ||
      currentCatalog->sourceGeneration != sourceGeneration) {
    result.disposition = ActivationCommitDisposition::SourceGenerationChanged;
    return result;
  }
  if (std::ranges::find(catalogEntry->validatedConfigurationDigests,
                        prepared.activation.configurationDigest) ==
          catalogEntry->validatedConfigurationDigests.end()) {
    auto update = *currentCatalog;
    auto &digests = update.entries[static_cast<std::size_t>(
        catalogEntry - currentCatalog->entries.begin())].validatedConfigurationDigests;
    if (digests.size() == SkinCatalogEntrySnapshot::maxConfigurations) {
      auto fence = prepared.evictionInventory
                       ? profileSnapshots_.tryAcquireInventoryCommitFence(*prepared.evictionInventory)
                       : std::nullopt;
      if (!fence) {
        result.diagnostics.push_back(storeDiagnostic(
            "skin_activation_inventory_changed",
            "Profile selections changed during skin validation"));
        return result;
      }
      const auto &entry = prepared.activation.entry;
      std::set<std::string, std::less<>> retained;
      const auto retainSelections = [&](const SkinProfileSettings &settings) {
        for (const auto &[target, selected] :
             selectedGameplayEntriesInPackage(settings, entry.package)) {
          if (selected != entry) continue;
          const auto &entries = settings.entriesForTarget(target);
          const auto saved = entries.find(entry);
          retained.insert(saved == entries.end()
                              ? skinConfigurationDigest({})
                              : skinConfigurationDigest(saved->second));
        }
      };
      for (const auto &snapshot : prepared.evictionInventory->profiles) {
        retainSelections(snapshot.settings);
      }
      retainSelections(ownerCandidate);
      {
        std::scoped_lock lock(stateMutex_);
        for (const auto &[_, activation] : activations_) {
          if (activation.entry == entry) retained.insert(activation.configurationDigest);
        }
        for (const auto &[_, pending] : pendingActivationCommits_) {
          if (pending.terminalActivation.entry == entry) {
            retained.insert(pending.terminalActivation.configurationDigest);
          }
        }
      }
      // Digests are sorted for serialization, not by recency. Removing only
      // unused entries also amortizes the all-profile scan across many edits.
      std::erase_if(digests, [&](const auto &digest) { return !retained.contains(digest); });
    }
    digests.push_back(prepared.activation.configurationDigest);
    ++update.catalogGeneration;
    catalogUpdate = SkinPackageCatalog::prepareWrite(std::move(update));
    if (!catalogUpdate) {
      result.diagnostics.push_back(storeDiagnostic(
          "skin_activation_catalog_full",
          "The skin catalog cannot hold another configuration"));
      return result;
    }
  }
  ValidatedSkinActivation terminalActivation =
      cloneActivation(prepared.activation);
  std::vector<std::string> retainedActivationKeys;
  for (const auto &[target, entry] : ownerCandidate.selectedSkinEntries) {
    if (entry != prepared.activation.entry) continue;
    const auto &entries = ownerCandidate.entriesForTarget(target);
    if (const auto settings = entries.find(entry); settings != entries.end()) {
      retainedActivationKeys.push_back(
          activationKey(profile, entry, skinConfigurationDigest(settings->second), prepared.orientation));
    }
  }
  ActivationMap reservedActivation;
  const std::string key =
      activationKey(profile, prepared.activation.entry,
                    prepared.activation.configurationDigest, prepared.orientation);
  reservedActivation.emplace(key, std::move(prepared.activation));
  auto activationNode = reservedActivation.extract(reservedActivation.begin());
  std::uint64_t ticket = 0;
  {
    std::scoped_lock lock(stateMutex_);
    do {
      ++nextActivationCommitTicket_;
    } while (nextActivationCommitTicket_ == 0 ||
             pendingActivationCommits_.contains(nextActivationCommitTicket_));
    ticket = nextActivationCommitTicket_;
    pendingActivationCommits_.emplace(
        ticket, PendingActivationCommit{
                    .ownerTicket = 0,
                    .sourceGeneration = sourceGeneration,
                    .catalogGeneration = catalogGeneration,
                    .profileId = profile,
                    .retainedActivationKeys = std::move(retainedActivationKeys),
                    .activationNode = std::move(activationNode),
                    .terminalActivation = std::move(terminalActivation),
                    .catalogUpdate = std::move(catalogUpdate),
                    .orientation = prepared.orientation});
  }
  SkinProfileCommitResult ownerResult;
  try {
    ownerResult = owner.beginCommit(profile, prepared.orientation, expectedProfileGeneration,
                                    std::move(ownerCandidate));
  } catch (...) {
    {
      std::scoped_lock lock(stateMutex_);
      pendingActivationCommits_.erase(ticket);
    }
    appendDiagnosticNoThrow(
        result.diagnostics, "skin_activation_owner_begin_failed",
        "profile persistence rejected the activation commit before admission");
    return result;
  }
  if (ownerResult.status ==
          SkinProfileCommitResult::Status::GenerationChanged ||
      ownerResult.generationChanged) {
    {
      std::scoped_lock lock(stateMutex_);
      pendingActivationCommits_.erase(ticket);
    }
    result.disposition = ActivationCommitDisposition::ProfileGenerationChanged;
    result.profileSnapshot = std::move(ownerResult.snapshot);
    return result;
  }
  if (ownerResult.status == SkinProfileCommitResult::Status::RetryableFailure) {
    if (ownerResult.failure) {
      result.diagnostics.push_back(std::move(*ownerResult.failure));
    }
    {
      std::scoped_lock lock(stateMutex_);
      pendingActivationCommits_.erase(ticket);
    }
    result.disposition = ActivationCommitDisposition::RetainedPrevious;
    return result;
  }
  if (ownerResult.ticket == 0) {
    result.diagnostics.push_back(storeDiagnostic(
        "skin_activation_owner_ticket_invalid",
        "profile persistence did not issue a valid commit ticket"));
    {
      std::scoped_lock lock(stateMutex_);
      pendingActivationCommits_.erase(ticket);
    }
    return result;
  }
  {
    std::scoped_lock lock(stateMutex_);
    pendingActivationCommits_.at(ticket).ownerTicket = ownerResult.ticket;
  }
  result.disposition = ActivationCommitDisposition::PendingProfileSave;
  result.ticket = ticket;
  return result;
}

CommitActivationResult SkinPackageStore::pollPreparedActivationCommit(
    std::uint64_t ticket, ISkinProfileSettingsOwner &owner) {
  CommitActivationResult result;
  result.ticket = ticket;
  std::uint64_t ownerTicket = 0;
  {
    std::scoped_lock lock(stateMutex_);
    const auto pending = pendingActivationCommits_.find(ticket);
    if (pending == pendingActivationCommits_.end()) {
      result.diagnostics.push_back(
          storeDiagnostic("skin_activation_ticket_unknown",
                          "the activation commit ticket is no longer pending"));
      return result;
    }
    ownerTicket = pending->second.ownerTicket;
  }
  SkinProfileCommitResult ownerResult;
  try {
    ownerResult = owner.pollCommit(ownerTicket);
  } catch (...) {
    result.disposition = ActivationCommitDisposition::PendingProfileSave;
    appendDiagnosticNoThrow(
        result.diagnostics, "skin_activation_owner_poll_failed",
        "profile persistence status could not be read; the commit remains "
        "pending");
    return result;
  }
  if (ownerResult.status == SkinProfileCommitResult::Status::Pending) {
    result.disposition = ActivationCommitDisposition::PendingProfileSave;
    return result;
  }
  if (ownerResult.status ==
          SkinProfileCommitResult::Status::GenerationChanged ||
      ownerResult.generationChanged) {
    {
      std::scoped_lock lock(stateMutex_);
      pendingActivationCommits_.erase(ticket);
    }
    result.disposition = ActivationCommitDisposition::ProfileGenerationChanged;
    result.profileSnapshot = std::move(ownerResult.snapshot);
    owner.acknowledgeCommit(ownerTicket);
    return result;
  }
  if (ownerResult.status == SkinProfileCommitResult::Status::RetryableFailure) {
    if (ownerResult.failure) {
      result.diagnostics.push_back(std::move(*ownerResult.failure));
    }
    {
      std::scoped_lock lock(stateMutex_);
      pendingActivationCommits_.erase(ticket);
    }
    result.disposition = ActivationCommitDisposition::RetainedPrevious;
    owner.acknowledgeCommit(ownerTicket);
    return result;
  }

  bool sourceChanged = false;
  bool catalogRejected = false;
  {
    std::scoped_lock lock(stateMutex_);
    const auto pending = pendingActivationCommits_.find(ticket);
    if (pending == pendingActivationCommits_.end()) {
      result.diagnostics.push_back(
          storeDiagnostic("skin_activation_ticket_unknown",
                          "the activation commit ticket is no longer pending"));
      return result;
    }
    PendingActivationCommit &commit = pending->second;
    sourceChanged = catalogMutationInFlight_ ||
                    stateSourceGeneration_ != commit.sourceGeneration ||
                    stateCatalogGeneration_ != commit.catalogGeneration;
    if (!sourceChanged && commit.catalogUpdate) {
      if (!catalog_.replaceSnapshotAsyncIfGeneration(
              commit.catalogGeneration, commit.sourceGeneration,
              std::move(*commit.catalogUpdate))) {
        catalogRejected = true;
      } else {
        stateCatalogGeneration_ = commit.catalogGeneration + 1;
      }
    }
    if (!sourceChanged && !catalogRejected) {
      // Modes can select the same entry with independent configurations.
      // Retain configurations still selected elsewhere in this profile.
      const std::string entryPrefix =
          orientationActivationPrefix(commit.profileId, commit.orientation) +
          commit.terminalActivation.entry.collisionKey + std::string(1, '\0');
      std::erase_if(activations_, [&](const auto &item) {
        return item.first.starts_with(entryPrefix) &&
               (item.first == commit.activationNode.key() ||
                std::ranges::find(commit.retainedActivationKeys, item.first) ==
                    commit.retainedActivationKeys.end());
      });
      activations_.insert(std::move(commit.activationNode));
      result.activation = std::move(commit.terminalActivation);
    }
    pendingActivationCommits_.erase(pending);
  }
  if (catalogRejected) {
    result.disposition = ActivationCommitDisposition::RetainedPrevious;
    appendDiagnosticNoThrow(result.diagnostics, "skin_activation_catalog_rejected",
                            "Unable to register the validated skin configuration");
  } else if (sourceChanged) {
    result.disposition =
        ActivationCommitDisposition::ProfileCommittedNeedsRevalidation;
    result.profileSnapshot = std::move(ownerResult.snapshot);
  } else {
    result.disposition = ActivationCommitDisposition::ActivatedRequested;
    result.profileSnapshot = std::move(ownerResult.snapshot);
  }
  owner.acknowledgeCommit(ownerTicket);
  return result;
}

AcquireActivationResult SkinPackageStore::acquireValidatedActivation(
    const SkinProfileId &profile, const SkinEntryId &entry,
    std::string_view configurationDigest, PresentationOrientation orientation) {
  AcquireActivationResult result;
  const auto current = catalog_.snapshot();
  const auto catalogEntry = std::ranges::find_if(
      current->entries,
      [&entry, configurationDigest](const SkinCatalogEntrySnapshot &candidate) {
        return candidate.entry == entry &&
               candidate.validation ==
                   SkinValidationDisposition::SelectableGameplay &&
               std::ranges::find(candidate.validatedConfigurationDigests,
                                 configurationDigest) !=
                   candidate.validatedConfigurationDigests.end();
      });
  if (catalogEntry == current->entries.end()) {
    return result;
  }
  std::scoped_lock lock(stateMutex_);
  if (catalogMutationInFlight_ ||
      stateCatalogGeneration_ != current->catalogGeneration ||
      stateSourceGeneration_ != current->sourceGeneration) {
    return result;
  }
  const auto activation =
      activations_.find(activationKey(profile, entry, configurationDigest, orientation));
  if (activation != activations_.end() &&
      activation->second.revision.revision().lowercaseSha256 ==
          catalogEntry->revisionDigest) {
    result.activation = cloneActivation(activation->second);
  }
  return result;
}

RemovePackageResult
SkinPackageStore::removePackage(const SkinPackageId &package,
                                std::stop_token stop) {
  RemovePackageResult result{.package = package};
  const auto normalized = normalizePackageId(package.directoryName);
  if (!normalized.package || *normalized.package != package) {
    result.diagnostics.push_back(
        storeDiagnostic("skin_package_identity_invalid",
                        "the requested skin package identity is invalid"));
    return result;
  }
  if (poisoned_.load() || stop.stop_requested()) {
    if (poisoned_.load()) {
      result.diagnostics.push_back(storeDiagnostic(
          "skin_package_store_poisoned",
          "skin package storage requires a successful restart recovery"));
    }
    result.cancelled = true;
    return result;
  }
  const auto oldCatalog = catalog_.snapshot();
  SkinPackageCatalogSnapshot next = *oldCatalog;
  const bool cataloged =
      std::ranges::any_of(next.packages, [&](const SkinPackageId &candidate) {
        return candidate.collisionKey == package.collisionKey;
      });
  std::erase_if(next.packages, [&](const SkinPackageId &candidate) {
    return candidate.collisionKey == package.collisionKey;
  });
  std::erase_if(next.entries, [&](const SkinCatalogEntrySnapshot &entry) {
    return entry.entry.package.collisionKey == package.collisionKey;
  });
  ++next.catalogGeneration;
  ++next.sourceGeneration;

  const fs::path visible =
      roots_.visiblePackages / pathFromUtf8(package.directoryName);
  auto operationReservation = reserveOperation(roots_.privateCatalog);
  if (!operationReservation) {
    result.diagnostics.push_back(storeDiagnostic(
        "skin_package_operation_reservation_failed",
        "skin package removal could not reserve unique transaction storage"));
    return result;
  }
  const std::string operation = operationReservation->operationId();
  const fs::path retained = roots_.visiblePackages.parent_path() /
                            ".skin-removal-staging" / operation /
                            pathFromUtf8(package.directoryName);
  auto visibleCapability = RetainedTreeCapability::issue(visible);
  if (!visibleCapability) {
    result.diagnostics.push_back(
        storeDiagnostic("skin_package_remove_inspection_failed",
                        "the visible skin package cannot be inspected"));
    return result;
  }
  const bool exists = visibleCapability->existed();
  std::error_code error;
  std::string oldTreeDigest;
  std::optional<std::vector<TreeMetadataRecord>> oldTreeManifest;
  std::optional<PreparedSkinRevision> oldRevisionPrepared;
  if (exists) {
    oldTreeManifest = treeMetadataManifest(visible, aliases_, true);
    SkinTreeSnapshotter snapshotter(roots_, aliases_);
    auto oldSnapshot = snapshotter.snapshot(
        visible, package, stop, {},
        SkinSnapshotSourceRootPin::RetainedByCaller);
    result.diagnostics.insert(
        result.diagnostics.end(),
        std::make_move_iterator(oldSnapshot.diagnostics.begin()),
        std::make_move_iterator(oldSnapshot.diagnostics.end()));
    if (!oldTreeManifest || !oldSnapshot.prepared) {
      return result;
    }
    oldTreeDigest = oldSnapshot.prepared->revision().lowercaseSha256;
    if (!visibleCapability->matchesIssuedIdentity() ||
        treeMetadataManifest(visible, aliases_, true) != oldTreeManifest) {
      result.diagnostics.push_back(storeDiagnostic(
          "skin_package_source_changed",
          "visible skin package changed during removal inspection"));
      return result;
    }
    oldRevisionPrepared = std::move(*oldSnapshot.prepared);
  }

  {
    std::scoped_lock lock(stateMutex_);
    if (catalogMutationInFlight_ ||
        stateCatalogGeneration_ != oldCatalog->catalogGeneration ||
        stateSourceGeneration_ != oldCatalog->sourceGeneration) {
      result.diagnostics.push_back(
          storeDiagnostic("skin_package_remove_catalog_changed",
                          "skin catalog changed before package removal"));
      return result;
    }
    catalogMutationInFlight_ = true;
  }
  LockedFlagReset mutationReset(stateMutex_, catalogMutationInFlight_);
  const auto clearMutation = [&] { mutationReset.reset(); };

  bool moved = false;
  const fs::path removalJournal =
      roots_.privateCatalog / "removal-journal.json";
  const fs::path catalogStaging =
      roots_.privateCatalog / ".removal-staging" / (operation + "-new.json");
  const fs::path catalogBackup =
      roots_.privateCatalog / ".removal-backups" / (operation + "-old.json");
  RemovalJournal journal{
      .operationId = operation,
      .package = package,
      .retainedToken = operation,
      .oldTreeDigest = oldTreeDigest,
      .oldRevisionDigest = oldTreeDigest,
      .oldRevisionStagingToken =
          oldRevisionPrepared ? filenameUtf8(oldRevisionPrepared->stagingRoot())
                              : std::string{},
      .catalogStagingToken = operation + "-new.json",
      .catalogBackupToken = operation + "-old.json",
      .oldCatalogGeneration = oldCatalog->catalogGeneration,
      .newCatalogGeneration = next.catalogGeneration,
      .oldSourceGeneration = oldCatalog->sourceGeneration,
      .newSourceGeneration = next.sourceGeneration,
      .oldCatalogDigest = catalog_.snapshotDigest(*oldCatalog),
      .newCatalogDigest = catalog_.snapshotDigest(next)};
  if (exists &&
      !writeRemovalJournal(removalJournal, journal, result.diagnostics)) {
    clearMutation();
    return result;
  }
  if (exists) {
    operationReservation->retainForRecovery();
  }

  bool rollbackAttempted = false;
  bool rollbackSucceeded = false;
  const auto rollback = [&]() noexcept -> bool {
    if (rollbackAttempted) {
      return rollbackSucceeded;
    }
    rollbackAttempted = true;
    try {
      std::vector<SkinDiagnostic> rollbackDiagnostics;
      bool visibleRestored = true;
      if (exists && !treeDigestMatches(visible, package, oldTreeDigest, roots_,
                                       aliases_,
                                       SkinSnapshotSourceRootPin::RetainedByCaller)) {
        const bool restoredFromRetained =
            treeDigestMatches(retained, package, oldTreeDigest, roots_,
                              aliases_,
                              SkinSnapshotSourceRootPin::RetainedByCaller) &&
            visibleCapability->matchesIssuedIdentity() &&
            visibleCapability->renameTo(visible);
        const fs::path stableOldRevision =
            roots_.privateRevisions / oldTreeDigest;
        const bool restoredFromRevision =
            !restoredFromRetained &&
            treeDigestMatches(stableOldRevision, package, oldTreeDigest, roots_,
                              aliases_) &&
            materializeStableRevision(stableOldRevision, visible, package,
                                      oldTreeDigest, rollbackDiagnostics);
        visibleRestored = restoredFromRetained || restoredFromRevision;
      }
      const bool catalogRestored =
          catalog_.replaceSnapshotDurably(*oldCatalog, rollbackDiagnostics);
      const bool generationRestored = visibleRestored && catalogRestored;
      bool finalized = false;
      if (generationRestored) {
        const bool stagingClean = quarantineTree(
            catalogStaging, roots_.privateCatalog / ".recovery-quarantine",
            operation, "failed-removal-catalog-staging");
        const bool backupClean = quarantineTree(
            catalogBackup, roots_.privateCatalog / ".recovery-quarantine",
            operation, "failed-removal-catalog-backup");
        const bool retainedClean =
            !exists || visibleCapability->currentPath() == visible ||
            quarantineTree(*visibleCapability,
                           roots_.visiblePackages.parent_path() /
                               ".skin-recovery-quarantine",
                           operation, "failed-removal-retained");
        if (stagingClean && backupClean && retainedClean &&
            operationReservation->release()) {
          std::error_code cleanupError;
          fs::remove(removalJournal, cleanupError);
          std::string syncError;
          finalized = !cleanupError && atomic_file::syncDirectory(
                                           roots_.privateCatalog, syncError);
        }
      }
      rollbackSucceeded = generationRestored && finalized;
    } catch (...) {
      rollbackSucceeded = false;
    }
    clearMutation();
    if (!rollbackSucceeded) {
      poisoned_.store(true);
      appendDiagnosticNoThrow(
          result.diagnostics, "skin_package_remove_rollback_failed",
          "skin package removal could not restore and finalize a complete "
          "generation");
    }
    return rollbackSucceeded;
  };
  ScopeRollback rollbackGuard(rollback);
  std::optional<SkinRevisionLease> stableOldRevisionLease;
  if (oldRevisionPrepared) {
    std::string oldRevisionError;
    stableOldRevisionLease =
        std::move(*oldRevisionPrepared).publish(oldRevisionError);
    if (!stableOldRevisionLease) {
      result.diagnostics.push_back(storeDiagnostic(
          "skin_package_old_revision_publication_failed",
          "unable to publish stable rollback evidence for package removal"));
      rollback();
      return result;
    }
  }
  if (exists &&
      (!catalog_.writeSnapshotFile(catalogStaging, next, result.diagnostics) ||
       !catalog_.writeSnapshotFile(catalogBackup, *oldCatalog,
                                   result.diagnostics))) {
    rollback();
    return result;
  }
  if (exists) {
    if (!ensureDirectoryNoFollow(retained.parent_path())) {
      error = std::make_error_code(std::errc::io_error);
    }
    if (error || !visibleCapability->matchesIssuedIdentity() ||
        treeMetadataManifest(visible, aliases_, true) != oldTreeManifest ||
        !visibleCapability->renameTo(retained)) {
      result.diagnostics.push_back(storeDiagnostic(
          "skin_package_remove_failed",
          "the visible skin package cannot be retained for removal"));
      return result;
    }
    moved = true;
    if (ioObserver_) {
      ioObserver_->reached(SkinPackageStoreIoOperation::RemovalVisibleRetained,
                           retained);
    }
  }
  if (!catalog_.replaceSnapshotDurably(next, result.diagnostics)) {
    rollback();
    return result;
  }
  {
    std::scoped_lock lock(stateMutex_);
    std::erase_if(revisionLeases_, [&](const auto &item) {
      return item.second.revision().package.collisionKey ==
             package.collisionKey;
    });
    std::erase_if(activations_, [&](const auto &item) {
      return item.second.entry.package.collisionKey == package.collisionKey;
    });
    stateCatalogGeneration_ = next.catalogGeneration;
    stateSourceGeneration_ = next.sourceGeneration;
    catalogMutationInFlight_ = false;
  }
  mutationReset.dismiss();
  rollbackGuard.dismiss();
  bool cleaned = true;
  if (moved) {
    std::array<fs::path, 2> quarantinedMetadata;
    cleaned = quarantineTree(*visibleCapability,
                             roots_.visiblePackages.parent_path() /
                                 ".skin-recovery-quarantine",
                             operation, "removed-package") &&
              quarantineTree(catalogStaging,
                             roots_.privateCatalog / ".recovery-quarantine",
                             operation, "removed-catalog-staging", &quarantinedMetadata[0]) &&
              quarantineTree(catalogBackup,
                             roots_.privateCatalog / ".recovery-quarantine",
                             operation, "removed-catalog-backup", &quarantinedMetadata[1]) &&
              operationReservation->release();
    if (cleaned) {
      fs::remove(removalJournal, error);
      std::string syncError;
      cleaned = !error &&
                atomic_file::syncDirectory(roots_.privateCatalog, syncError);
      if (cleaned) {
        reclaimCommittedBackups(*visibleCapability, quarantinedMetadata, result.diagnostics);
      }
    }
  }
  if (!cleaned) {
    poisoned_.store(true);
    result.diagnostics.push_back(
        storeDiagnostic("skin_package_remove_cleanup_failed",
                        "removed skin package data could not be quarantined"));
  }
  result.removed = moved || cataloged;
  return result;
}

void SkinPackageStore::removeProfileActivations(const SkinProfileId &profile) {
  const std::string prefix = profile.opaque + std::string(1, '\0');
  std::scoped_lock lock(stateMutex_);
  std::erase_if(activations_, [&](const auto &item) {
    return item.first.starts_with(prefix);
  });
}

void SkinPackageStore::reconcileProfileActivations(
    std::span<const SkinProfileId> existingProfiles) {
  std::set<std::string, std::less<>> retained;
  for (const SkinProfileId &profile : existingProfiles) {
    retained.insert(profile.opaque);
  }
  std::scoped_lock lock(stateMutex_);
  std::erase_if(activations_, [&](const auto &item) {
    const auto separator = item.first.find('\0');
    return separator == std::string::npos ||
           !retained.contains(item.first.substr(0, separator));
  });
}

GarbageCollectionResult SkinPackageStore::collectGarbage() {
  GarbageCollectionResult result;
  if (poisoned_.load()) {
    result.diagnostics.push_back(storeDiagnostic(
        "skin_package_store_poisoned",
        "skin package storage requires a successful restart recovery"));
    return result;
  }
  if (roots_.liveSources) {
    // Live-source stores own no revision payloads, so garbage collection must
    // not create an otherwise-unused private revision directory.
    return result;
  }
  {
    std::scoped_lock lock(stateMutex_);
    if (catalogMutationInFlight_) {
      result.diagnostics.push_back(
          storeDiagnostic("skin_package_gc_catalog_busy",
                          "skin catalog mutation is already in progress"));
      return result;
    }
    catalogMutationInFlight_ = true;
  }
  LockedFlagReset mutationReset(stateMutex_, catalogMutationInFlight_);
  std::error_code error;
  if (!ensureDirectoryNoFollow(roots_.privateRevisions)) {
    error = std::make_error_code(std::errc::io_error);
  }
  const fs::path gcRoot = roots_.privateRevisions / ".gc-quarantine";
  if (ensureDirectoryNoFollow(gcRoot)) {
    for (fs::directory_iterator stale(gcRoot, error), staleEnd;
         !error && stale != staleEnd; ++stale) {
      if (!hasLowerHexSuffix(filenameUtf8(stale->path()), "op-", 32)) {
        continue;
      }
      std::error_code typeError;
      const auto status = fs::symlink_status(stale->path(), typeError);
      bool removed = false;
      if (!typeError && status.type() == fs::file_type::directory) {
        auto staleCapability = RetainedTreeCapability::issue(stale->path());
        removed = staleCapability && staleCapability->existed() &&
                  staleCapability->removeTreeExact();
      }
      if (!removed) {
        result.diagnostics.push_back(storeDiagnostic(
            "skin_package_gc_retry_failed",
            "a prior quarantined revision could not be cleaned"));
      }
    }
    error.clear();
  }
  for (fs::directory_iterator iterator(roots_.privateRevisions, error), end;
       !error && iterator != end; ++iterator) {
    const auto nameUtf8 = iterator->path().filename().generic_u8string();
    const std::string digest(reinterpret_cast<const char *>(nameUtf8.data()),
                             nameUtf8.size());
    if (!lowercaseSha256(digest)) {
      continue;
    }
    bool retained = false;
    {
      std::scoped_lock lock(stateMutex_);
      retained = std::ranges::any_of(revisionLeases_, [&](const auto &item) {
        return item.second.revision().lowercaseSha256 == digest;
      });
      if (!retained) {
        for (const auto &[key, pin] : revisionPins_) {
          if (key.ends_with(":" + digest) && pin.hasLiveLease()) {
            retained = true;
            break;
          }
        }
      }
    }
    if (retained) {
      continue;
    }
    auto capability = RetainedTreeCapability::issue(iterator->path());
    const auto manifest =
        treeMetadataManifest(iterator->path(), aliases_, true);
    if (!capability || !capability->existed() || !manifest ||
        !capability->matchesIssuedIdentity()) {
      result.diagnostics.push_back(storeDiagnostic(
          "skin_package_gc_inspection_failed",
          "an unreferenced skin revision could not be inspected"));
      continue;
    }
    std::uint64_t bytes = 0;
    for (const TreeMetadataRecord &record : *manifest) {
      if (!record.directory) {
        bytes += record.size;
      }
    }
    auto operationReservation = reserveOperation(roots_.privateCatalog);
    if (!operationReservation) {
      result.diagnostics.push_back(storeDiagnostic(
          "skin_package_gc_reservation_failed",
          "an unreferenced revision could not reserve quarantine storage"));
      continue;
    }
    const std::string operation = operationReservation->operationId();
    const fs::path quarantine = gcRoot / operation / digest;
    if (!ensureDirectoryNoFollow(quarantine.parent_path())) {
      error = std::make_error_code(std::errc::io_error);
    }
    if (error || !capability->renameTo(quarantine)) {
      result.diagnostics.push_back(storeDiagnostic(
          "skin_package_gc_quarantine_failed",
          "an unreferenced skin revision could not be quarantined"));
      error.clear();
      continue;
    }
    const bool deleted = capability->removeTreeExact();
    if (!deleted) {
      result.diagnostics.push_back(
          storeDiagnostic("skin_package_gc_delete_failed",
                          "a quarantined skin revision could not be deleted"));
      continue;
    }
    {
      std::scoped_lock lock(stateMutex_);
      std::erase_if(revisionPins_, [&](const auto &item) {
        return item.first.ends_with(":" + digest) &&
               !item.second.hasLiveLease();
      });
    }
    ++result.revisionsRemoved;
    result.bytesRemoved += bytes;
  }
  if (error) {
    result.diagnostics.push_back(
        storeDiagnostic("skin_package_gc_enumeration_failed",
                        "private skin revisions could not be enumerated"));
  }
  return result;
}

std::shared_ptr<const SkinPackageCatalogSnapshot>
SkinPackageStore::catalogSnapshot() const noexcept {
  return catalog_.snapshot();
}

} // namespace skin
