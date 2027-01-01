// Use the regular monitor loop with a fake Linux graph provider.
#include "targets.h"
#include "audio/AudioRouteGraph.h"
#include <atomic>
#include <iostream>
#undef TARGET_OS_OSX
#undef TARGET_OS_LINUX
#define TARGET_OS_OSX 0
#define TARGET_OS_LINUX 1
#define desktopOutputIsBluetooth fakeDesktopRoute
#define linuxProcessOutputIsBluetooth fakeLinuxRoute
#include "audio/DesktopAudioRoute.cpp"

namespace audio {
std::atomic_int probes = 0;
std::optional<bool> fakeLinuxRoute() {
  ++probes;
  return true;
}
}

int main() {
  using namespace audio;
  const std::vector<RouteNode> nodes{
    {.id = 1, .owned = true},
    {.id = 2, .sink = true, .bluetooth = true},
    {.id = 3, .sink = true},
    {.id = 4}};
  for (const auto &edges : std::vector<std::vector<std::pair<unsigned, unsigned>>>{
           {{1,2},{1,3}}, {{1,2},{1,3},{3,4}}, {{1,3},{3,2}}}) {
    auto route = routeGraphBluetooth(nodes, edges);
    std::cout << "route=" << (route ? (*route ? "bluetooth" : "other") : "unknown") << '\n';
  }
  int fakeStream = 0;
  const auto value = fakeDesktopRoute(&fakeStream, true);
  const auto first = probes.load();
  std::this_thread::sleep_for(std::chrono::milliseconds(1650));
  std::cout << "first=" << first << " extraCalls=" << probes.load() - first << '\n';
  return value != true;
}
