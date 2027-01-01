#pragma once

#include <atomic>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>

namespace archive_file {

// Callers hold one browsing index for a batch of extension candidates. Each
// lookup prefers the authored case, then falls back to the folded index.
using EntryLookup = std::function<std::optional<std::filesystem::path>(const std::filesystem::path &)>;
EntryLookup openEntryLookup(const std::filesystem::path &archivePath,
                            std::string *errorMessage = nullptr,
                            const std::atomic_bool *cancelled = nullptr);

} // namespace archive_file
