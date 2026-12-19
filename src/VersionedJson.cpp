#include "VersionedJson.h"

#include <cstdint>
#include <cstdio>
#include <limits>
#include <memory>

namespace versioned_json {
LoadResult loadObject(const std::filesystem::path &path) {
  LoadResult result;
  std::error_code ec;
  const auto status = std::filesystem::status(path, ec);
  if (status.type() == std::filesystem::file_type::not_found) {
    return result;
  }
  if (ec || !std::filesystem::is_regular_file(status)) {
    result.status = LoadStatus::IoError;
    result.diagnostics.push_back(ec ? "settings path check failed: " + ec.message()
                                    : "settings path must be a regular file");
    return result;
  }

  // The JSON istream adapter reads the streambuf directly and reports EOF
  // even on a failed read. Profile recovery needs to distinguish the two.
  std::unique_ptr<std::FILE, decltype(&std::fclose)> input(
#ifdef _WIN32
      _wfopen(path.c_str(), L"rb"),
#else
      std::fopen(path.c_str(), "rb"),
#endif
      &std::fclose);
  if (!input) {
    result.status = LoadStatus::IoError;
    result.diagnostics.push_back("unable to open versioned JSON file");
    return result;
  }
  try {
    // Stream extraction accepts a single value and ignores a second document.
    // The lexer also treats a raw NUL as end of input, so require real EOF.
    result.document = nlohmann::json::parse(input.get());
  } catch (const nlohmann::json::parse_error &error) {
    result.status = LoadStatus::Malformed;
    // Parser exception messages may quote secrets from the input.
    result.diagnostics.push_back("malformed JSON at byte " +
                                 std::to_string(error.byte));
  } catch (const nlohmann::json::exception &) {
    result.status = LoadStatus::Malformed;
    result.diagnostics.push_back("invalid JSON value");
  }
  if (std::ferror(input.get())) {
    result.status = LoadStatus::IoError;
    result.document = nullptr;
    result.diagnostics = {"I/O failure while reading versioned JSON"};
    return result;
  }
  if (result.status == LoadStatus::Malformed) return result;
  if (!std::feof(input.get())) {
    result.status = LoadStatus::Malformed;
    result.document = nullptr;
    result.diagnostics.push_back("unexpected NUL in versioned JSON");
    return result;
  }
  if (!result.document.is_object()) {
    result.status = LoadStatus::InvalidRoot;
    result.diagnostics.push_back("versioned JSON root must be an object");
    return result;
  }
  result.status = LoadStatus::Loaded;
  return result;
}

LoadResult loadAndMigrate(const std::filesystem::path &path, int currentVersion,
                          std::span<const Migration> migrations) {
  auto result = loadObject(path);
  if (result.status != LoadStatus::Loaded) return result;
  int version = 0;
  const auto versionIt = result.document.find("schemaVersion");
  if (versionIt != result.document.end()) {
    if (!versionIt->is_number_integer()) {
      result.status = LoadStatus::InvalidRoot;
      result.diagnostics.push_back("schemaVersion must be an integer");
      return result;
    }
    if (versionIt->is_number_unsigned()) {
      const std::uint64_t encoded = versionIt->get<std::uint64_t>();
      if (encoded > static_cast<std::uint64_t>(currentVersion)) {
        result.status = LoadStatus::FutureVersion;
        result.diagnostics.push_back(
            "schemaVersion is newer than supported version " +
            std::to_string(currentVersion));
        return result;
      }
      version = static_cast<int>(encoded);
    } else {
      const std::int64_t encoded = versionIt->get<std::int64_t>();
      if (encoded < 0) {
        result.status = LoadStatus::InvalidRoot;
        result.diagnostics.push_back("schemaVersion must be non-negative");
        return result;
      }
      if (encoded > static_cast<std::int64_t>(currentVersion)) {
        result.status = LoadStatus::FutureVersion;
        result.diagnostics.push_back(
            "schemaVersion is newer than supported version " +
            std::to_string(currentVersion));
        return result;
      }
      version = static_cast<int>(encoded);
    }
  }

  while (version < currentVersion) {
    if (static_cast<std::size_t>(version) >= migrations.size() ||
        !migrations[static_cast<std::size_t>(version)]) {
      result.status = LoadStatus::MigrationFailed;
      result.diagnostics.push_back("missing migration from schema version " +
                                   std::to_string(version));
      return result;
    }
    std::string errorMessage;
    if (!migrations[static_cast<std::size_t>(version)](result.document,
                                                       errorMessage)) {
      result.status = LoadStatus::MigrationFailed;
      result.diagnostics.push_back(
          "migration from schema version " + std::to_string(version) +
          " failed" +
          (errorMessage.empty() ? std::string() : ": " + errorMessage));
      return result;
    }
    ++version;
    result.document["schemaVersion"] = version;
  }

  return result;
}

bool saveAtomic(const std::filesystem::path &path,
                const nlohmann::json &document, std::string &errorMessage,
                const atomic_file::Operations *operations) {
  if (!document.is_object()) {
    errorMessage = "versioned JSON root must be an object";
    return false;
  }
  const std::string encoded = document.dump(2) + "\n";
  return atomic_file::writeWithBackup(path, std::as_bytes(std::span(encoded)),
                                      errorMessage, operations);
}

} // namespace versioned_json
