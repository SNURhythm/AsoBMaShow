#include "ChartStorageIdentity.h"

#include "../ArchiveFile.h"
#include "../Utils.h"
#include "../targets.h"

#include <cctype>
#include <optional>
#include <vector>

namespace chart_storage_identity {
namespace {

bool isUuidPathComponent(const std::string &value) {
  if (value.size() != 36) {
    return false;
  }
  for (std::size_t index = 0; index < value.size(); ++index) {
    if (index == 8 || index == 13 || index == 18 || index == 23) {
      if (value[index] != '-') {
        return false;
      }
    } else if (std::isxdigit(static_cast<unsigned char>(value[index])) == 0) {
      return false;
    }
  }
  return true;
}

#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
std::optional<std::filesystem::path>
relativeFromStoredDocumentsPath(const std::filesystem::path &path) {
  if (path.empty() || path.is_absolute()) {
    return std::nullopt;
  }

  auto it = path.begin();
  if (it == path.end() || *it != std::filesystem::path("Documents")) {
    return std::nullopt;
  }
  ++it;

  std::filesystem::path relative;
  for (; it != path.end(); ++it) {
    relative /= *it;
  }
  return relative;
}
#endif

} // namespace

std::optional<std::filesystem::path> RebaseLegacyIOSDocumentsPath(
    const std::filesystem::path &path,
    const std::filesystem::path &currentDocumentsRoot) {
  if (path.empty() || !path.is_absolute() || currentDocumentsRoot.empty()) {
    return std::nullopt;
  }

  std::vector<std::string> components;
  for (const auto &component : path.lexically_normal()) {
    const std::string text = component.generic_string();
    if (!text.empty() && text != "/") {
      components.push_back(text);
    }
  }
  for (std::size_t index = 0; index + 4 < components.size(); ++index) {
    if (components[index] != "Containers" ||
        components[index + 1] != "Data" ||
        components[index + 2] != "Application" ||
        !isUuidPathComponent(components[index + 3]) ||
        components[index + 4] != "Documents") {
      continue;
    }

    std::filesystem::path rebased = currentDocumentsRoot.lexically_normal();
    for (std::size_t relativeIndex = index + 5;
         relativeIndex < components.size(); ++relativeIndex) {
      rebased /= components[relativeIndex];
    }
    return rebased.lexically_normal();
  }
  return std::nullopt;
}

std::optional<std::filesystem::path> StoredIOSDocumentsPath(
    const std::filesystem::path &path,
    const std::filesystem::path &currentDocumentsRoot) {
  if (!path.is_absolute() || !currentDocumentsRoot.is_absolute()) {
    return std::nullopt;
  }
  // GetDocumentsPath() may end in a separator. Compare path components so
  // the container UUID never becomes part of a stored Documents key.
  const auto relative = path.lexically_normal().lexically_relative(
      currentDocumentsRoot.lexically_normal());
  const std::filesystem::path documents("Documents");
  if (!relative.empty() && *relative.begin() != "..") {
    return relative == "." ? documents : documents / relative;
  }
  return RebaseLegacyIOSDocumentsPath(path, documents);
}

std::string StoredPathText(std::filesystem::path path) {
  if (path.empty()) {
    return "";
  }
  ToRelativePath(path);
  path = path.lexically_normal();
  return fspath_to_utf8(path);
}

std::string StoredFolderPathText(std::filesystem::path path) {
  if (path.empty()) {
    return "";
  }
  ToRelativePath(path);
  path = path.lexically_normal();
  if (path.has_relative_path() && !path.has_filename()) {
    path = path.parent_path();
  }
  return fspath_to_utf8(path);
}

void ToRelativePath([[maybe_unused]] std::filesystem::path &path) {
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  if (path.empty() || path.is_relative()) {
    return;
  }

  if (auto stored = StoredIOSDocumentsPath(path, Utils::GetDocumentsPath())) {
    path = *stored;
  }
#endif
}

void ToAbsolutePath([[maybe_unused]] std::filesystem::path &path) {
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  if (path.empty()) {
    return;
  }

  if (path.is_absolute()) {
    if (auto rebased = RebaseLegacyIOSDocumentsPath(
            path, Utils::GetDocumentsPath())) {
      path = *rebased;
    }
    return;
  }

  if (auto relative = relativeFromStoredDocumentsPath(path)) {
    path = Utils::GetDocumentsPath() / *relative;
  } else {
    path = Utils::GetDocumentsPath("BMS") / path;
  }
#endif
}

void ConfigureArchiveCachePathNormalization() {
  archive_file::setCachePathNormalizer([](std::filesystem::path &path) {
    ToRelativePath(path);
  });
}

} // namespace chart_storage_identity
