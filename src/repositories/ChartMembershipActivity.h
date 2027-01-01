#pragma once

#include <atomic>

// Prevent a new first-achievement timestamp while membership is changing.
// Interrupted scans additionally persist their affected roots at checkpoints.
class ChartMembershipActivity {
public:
  ChartMembershipActivity() { ++writers_; }
  ~ChartMembershipActivity() { --writers_; }
  ChartMembershipActivity(const ChartMembershipActivity &) = delete;
  ChartMembershipActivity &operator=(const ChartMembershipActivity &) = delete;
  static bool active() { return writers_.load() != 0; }

private:
  inline static std::atomic_uint writers_{};
};
