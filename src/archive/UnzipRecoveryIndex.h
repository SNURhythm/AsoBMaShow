#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>

namespace archive_file {
// Null size denotes a directory. Partial files and zero-byte reservations
// are possible before a successful extraction closes all writers.
using UnzipEntryCheck = std::function<bool(
    const std::filesystem::path &, std::optional<std::uintmax_t>)>;

UnzipEntryCheck makeUnzipEntryCheck(const std::filesystem::path &archivePath,
                                     const std::function<bool()> &checkpoint);
}
