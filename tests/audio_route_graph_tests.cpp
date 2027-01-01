#include "audio/AudioRouteGraph.h"
#include <cassert>
#if !defined(_WIN32)
#include "support/FixtureCheck.h"
#include "targets.h"
#undef TARGET_OS_LINUX
#define TARGET_OS_LINUX 1
#include "audio/LinuxAudioRoute.cpp"

void testRetainedRegistry() {
  using namespace fake_pipewire;
  using audio::linuxProcessOutputIsBluetooth;
  for (int i = 0; i < 100; ++i) CHECK_FIXTURE(linuxProcessOutputIsBluetooth() == false);
  CHECK_FIXTURE(connects == 1 && bindings == 3 && syncs == 101);
  bluetooth = change = true;
  CHECK_FIXTURE(linuxProcessOutputIsBluetooth() == true && connects == 1);
  removeSink = true;
  CHECK_FIXTURE(!linuxProcessOutputIsBluetooth() && connects == 1 && disposed == 1);
  restart = true;
  CHECK_FIXTURE(linuxProcessOutputIsBluetooth() == true && connects == 2 && disposed == 4);
  restart = true;
  bluetooth = false;
  CHECK_FIXTURE(linuxProcessOutputIsBluetooth() == false && connects == 3 && disposed == 8);
}
#endif

int main() {
#if !defined(_WIN32)
  testRetainedRegistry();
#endif
  using namespace audio;
  std::vector<RouteNode> nodes{{.id=1, .owned=true},
      {.id=2, .sink=true, .bluetooth=false}, {.id=3, .sink=true, .bluetooth=true},
      {.id=4}, {.id=5, .sink=true}};
  assert(routeGraphBluetooth(nodes, {{1,2}}) == false); // Connected BT is unused.
  assert(routeGraphBluetooth(nodes, {{1,3}}) == true);
  assert(!routeGraphBluetooth(nodes, {}));
  assert(!routeGraphBluetooth(nodes, {{1,2}, {1,3}})); // Mixed outputs.
  assert(routeGraphBluetooth(nodes, {{1,4}, {4,3}}) == true); // Filter in path.
  assert(!routeGraphBluetooth(nodes, {{1,5}})); // Unknown virtual sink.
  assert(!routeGraphBluetooth(nodes, {{1,2}, {1,5}}));
  assert(!routeGraphBluetooth(nodes, {{1,3}, {1,5}, {5,4}})); // Monitor only.
  assert(!routeGraphBluetooth(nodes, {{1,3}, {1,5}, {5,4}, {4,5}})); // Monitor cycle.
  assert(routeGraphBluetooth(nodes, {{1,5}, {5,4}, {4,3}}) == true);
  assert(routeGraphBluetooth(nodes, {{1,5}, {5,3}}) == true);
  assert(!routeGraphBluetooth(nodes, {{1,4}, {4,1}})); // Cycle terminates.
  assert(!routeGraphBluetooth(nodes, {{1,999}})); // Removed target.
}
