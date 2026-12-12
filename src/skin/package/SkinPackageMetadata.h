#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace skin::package_metadata {

inline constexpr std::uint64_t maximumBytes = 32ULL * 1024 * 1024;

// Catalogs, diagnostic history and transaction journals share one read policy.
// Only an absent catalog can bootstrap an empty store.
std::optional<std::string> readFile(const std::filesystem::path &path,
                                    bool *missing = nullptr);

inline bool hasSchemaVersion(const nlohmann::json &document,
                             std::uint64_t expected) {
  if (!document.is_object()) {
    return false;
  }
  const auto version = document.find("schemaVersion");
  return version != document.end() && version->is_number_unsigned() &&
         version->get<std::uint64_t>() == expected;
}

} // namespace skin::package_metadata
