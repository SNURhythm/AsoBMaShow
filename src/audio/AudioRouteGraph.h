#pragma once
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace audio {
struct RouteNode {
  std::uint32_t id = 0;
  bool owned = false;
  bool sink = false;
  std::optional<bool> bluetooth;
};

// Resolve only outputs reachable from this application's nodes. An unidentified
// terminal sink or mixed transports cannot safely select a timing profile.
inline std::optional<bool> routeGraphBluetooth(
    const std::vector<RouteNode> &nodes,
    const std::vector<std::pair<std::uint32_t, std::uint32_t>> &links) {
  std::map<std::uint32_t, const RouteNode *> byId;
  std::map<std::uint32_t, std::vector<std::uint32_t>> edges;
  std::map<std::uint32_t, std::vector<std::uint32_t>> inputs;
  std::vector<std::uint32_t> pending, upstream;
  for (const auto &node : nodes) {
    byId[node.id] = &node;
    if (node.owned) pending.push_back(node.id);
    if (node.sink && node.bluetooth) upstream.push_back(node.id);
  }
  for (const auto &[output, input] : links) {
    edges[output].push_back(input);
    inputs[input].push_back(output);
  }
  // A monitor or meter can be connected to any sink. Only a path to
  // another identified output can establish that a virtual sink forwards
  // playback. Walk backwards once so filters and cycles are handled too.
  std::set<std::uint32_t> reachesOutput;
  while (!upstream.empty()) {
    const auto id = upstream.back();
    upstream.pop_back();
    const auto node = byId.find(id);
    if (node == byId.end() || node->second->owned || !reachesOutput.insert(id).second)
      continue;
    if (const auto parents = inputs.find(id); parents != inputs.end())
      upstream.insert(upstream.end(), parents->second.begin(), parents->second.end());
  }
  std::optional<bool> result;
  std::set<std::uint32_t> visited;
  while (!pending.empty()) {
    const auto id = pending.back();
    pending.pop_back();
    if (!visited.insert(id).second) continue;
    const auto found = byId.find(id);
    if (found == byId.end()) return std::nullopt;
    const auto &node = *found->second;
    const auto connections = edges.find(id);
    if (connections != edges.end())
      pending.insert(pending.end(), connections->second.begin(), connections->second.end());
    if (!node.sink) continue;
    if (node.bluetooth) {
      if (result && result != node.bluetooth) return std::nullopt;
      result = node.bluetooth;
    } else if (!reachesOutput.contains(id)) return std::nullopt;
  }
  return result;
}
}
