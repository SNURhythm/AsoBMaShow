#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>

struct sqlite3;

namespace score_migration {
// A full chart scan publishes completion only after its transaction commits.
// Each score session independently retries its own pending duration backfill.
inline std::atomic<std::uint64_t> completedScans{0};
bool durationBackfillPending(sqlite3 *database);
bool durationBackfillPending(const std::filesystem::path &database);
} // namespace score_migration
