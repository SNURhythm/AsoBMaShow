#include "input/GyroscopeInputBackendCore.h"
#include "scene/play/RhythmLaneInputController.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <new>

namespace {
struct Requests {
  std::size_t count = 0;
  std::size_t bytes = 0;
};
thread_local Requests *tracking = nullptr;
}

void *operator new(std::size_t size) {
  void *p = std::malloc(size ? size : 1);
  if (!p) throw std::bad_alloc();
  if (tracking) {
    ++tracking->count;
    tracking->bytes += size;
  }
  return p;
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }

void gyro(bool newSamples) {
  using namespace input;
  int updates = 0;
  GyroscopeInputBackendCore core({.enqueueInput = [&](auto) { ++updates; },
                                .enqueueDevice = [&](auto) { ++updates; }});
  core.start(true, 0);
  core.setEnabled(true, 0);
  if (core.takeCommand() != GyroscopeSensorCommand::Start) std::abort();
  core.sensorStartSucceeded(0);
  core.observe({.sensorTimestampSeconds = 0.0, .usableAccuracy = true}, 0);
  updates = 0;
  Requests requests;
  tracking = &requests;
  for (int i = 1; i <= 12000; ++i)
    core.observe({.sensorTimestampSeconds = newSamples ? i / 120.0 : 0.0, .usableAccuracy = true},
                 i * 1000000LL / 120);
  tracking = nullptr;
  std::cout << "gyro fresh=" << newSamples << " updates=" << updates
            << " calls=" << requests.count << " bytes=" << requests.bytes << '\n';
}

void chartSize(int n) {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = n;
  for (int i = 0; i < n; ++i) {
    if (i % 16 == 0) chart.Measures.push_back(new bms_parser::Measure);
    auto *line = new bms_parser::TimeLine(8, false);
    line->Timing = 50000LL * i;
    line->SetNote(i % 7, new bms_parser::Note(1));
    chart.Measures.back()->TimeLines.push_back(line);
  }

  std::unordered_map<int, bool> lanes;
  Judge judge(3);
  std::array<long long, 9> buildUs{}, releaseNs{};
  Requests requests;
  for (int k = -1; k < 9; ++k) {
    requests = {};
    auto start = std::chrono::steady_clock::now();
    tracking = &requests;
    RhythmLaneInputController controller(&chart, nullptr, lanes, judge);
    tracking = nullptr;
    auto after = std::chrono::steady_clock::now();
    for (int i = 0; i < 16; ++i) {
      lanes[0] = true;
      controller.releaseLane(0, {.songTimeMicros = 50000LL * (i + 1)});
    }
    auto end = std::chrono::steady_clock::now();
    if (k >= 0) {
      buildUs[k] = std::chrono::duration_cast<std::chrono::microseconds>(after - start).count();
      releaseNs[k] = std::chrono::duration_cast<std::chrono::nanoseconds>(end - after).count() / 16;
    }
  }
  std::sort(buildUs.begin(), buildUs.end());
  std::sort(releaseNs.begin(), releaseNs.end());
  auto minimum = (n + 1) * (sizeof(RhythmLaneInputController::Result) + sizeof(bms_parser::Note *)
                            + sizeof(gameplay::JudgeCandidateDescriptor) + sizeof(std::size_t));
  std::cout << "notes=" << n << " reserved_vectors=" << minimum
            << " new_calls=" << requests.count << " new_bytes=" << requests.bytes
            << " ctor_us=" << buildUs[4] << " release_ns=" << releaseNs[4] << '\n';
}

int main() {
  for (bool fresh : {true, false}) gyro(fresh);
  for (int n : {1000, 10000, 50000}) chartSize(n);
}
