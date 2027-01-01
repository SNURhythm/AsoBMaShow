#pragma once

#include <map>
#include <set>
#include <span>
#include <string>

namespace input {

struct WinMidiDeviceDescriptor {
  unsigned deviceId = 0;
  std::string baseId;
  std::string displayName;
  std::string stableId;
};

// WinMM numbers can move when ports disappear. Reserve the IDs of open
// handles before assigning the historical one-based ordinals to new ports.
inline void assignWinMidiDeviceIds(
    std::span<WinMidiDeviceDescriptor> devices,
    const std::map<unsigned, std::string> &liveIds) {
  std::map<std::string, std::size_t> totals;
  std::set<std::string> reserved;
  for (auto &device : devices) {
    ++totals[device.baseId];
    device.stableId.clear();
    const auto live = liveIds.find(device.deviceId);
    if (live != liveIds.end() &&
        (live->second == device.baseId || live->second.starts_with(device.baseId + ":")) &&
        reserved.insert(live->second).second) {
      device.stableId = live->second;
    }
  }
  std::map<std::string, std::size_t> ordinals;
  for (auto &device : devices) {
    const auto ordinal = ++ordinals[device.baseId];
    if (!device.stableId.empty()) continue;
    device.stableId = device.baseId;
    if (totals[device.baseId] > 1) {
      device.stableId += ":" + std::to_string(ordinal);
    }
    for (std::size_t next = 1; reserved.contains(device.stableId); ++next) {
      device.stableId = device.baseId + ":" + std::to_string(next);
    }
    reserved.insert(device.stableId);
  }
}

} // namespace input
