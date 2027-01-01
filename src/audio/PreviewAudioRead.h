#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <optional>
#include <stop_token>
#include <vector>

namespace audio {
// Keep chunk boundaries even for known lengths. A selection change can
// cancel a file while the application-level worker is still running.
template <typename Read>
std::optional<std::vector<unsigned char>> readPreviewBytes(
    std::int64_t reportedSize, std::size_t maximumBytes,
    const std::atomic_bool &cancelled, std::stop_token stop, Read read) {
  if (cancelled || stop.stop_requested() ||
      (reportedSize >= 0 && static_cast<std::uint64_t>(reportedSize) > maximumBytes)) {
    return std::nullopt;
  }
  const auto target = reportedSize >= 0 ? static_cast<std::size_t>(reportedSize) : maximumBytes;
  std::vector<unsigned char> result;
  if (reportedSize >= 0) result.reserve(target);
  std::array<unsigned char, 64U * 1024U> chunk;
  while (!cancelled && !stop.stop_requested()) {
    const auto remaining = target - result.size();
    if (reportedSize >= 0 && remaining == 0) return result;
    const auto count = remaining < chunk.size() && reportedSize < 0 ? remaining + 1
                                                                   : std::min(remaining, chunk.size());
    const auto received = read(chunk.data(), count);
    if (cancelled || stop.stop_requested() || received > remaining || received > count) break;
    if (!received) {
      if (reportedSize < 0) return result;
      break;
    }
    result.insert(result.end(), chunk.begin(), chunk.begin() + received);
  }
  return std::nullopt;
}
} // namespace audio
