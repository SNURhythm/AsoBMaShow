// Offline synthetic benchmark for planScoreReconciliation.
#include "ir/IrScoreReconciliation.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

int main() {
  for (const int count : {100, 500, 1000, 2000}) {
    for (const bool repeated : {false, true}) {
      std::vector<ir::IrLocalReceiptCandidate> local;
      std::vector<ir::IrRemoteScore> remote;
      for (int i = 1; i <= count; ++i) {
        char id[40]{};
        std::snprintf(id, sizeof(id), "00000000-0000-4000-8000-%012x", unsigned(i));
        const auto sha = std::string(64, 'a');
        const auto md5 = std::string(32, 'b');
        const int score = repeated ? 100 : i;
        local.push_back({.modernChartResultId = i, .attemptId = id, .keyMode = 7,
                         .chartMd5 = md5, .chartSha256 = sha, .score = score,
                         .lampRank = 300, .eligible = true});
        remote.push_back({.remoteUserId = 1, .game = "bms-7k",
                          .remoteScoreId = std::to_string(i), .remoteChartId = "chart",
                          .chartMd5 = md5, .chartSha256 = sha, .noteCount = 1000,
                          .score = score, .lampRank = 300, .timeAddedUnixMillis = 1000 + i});
      }
      std::array<double, 3> elapsed{};
      for (auto &ms : elapsed) {
        auto start = std::chrono::steady_clock::now();
        const auto result = ir::planScoreReconciliation(
            "tachi", "https://example.invalid", local, remote, 10000);
        ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count();
        if (result.status != ir::IrScoreReconciliationPlan::Status::Planned ||
            result.upsertedReceipts.size() != (repeated ? 0 : local.size())) return EXIT_FAILURE;
      }
      std::sort(elapsed.begin(), elapsed.end());
      std::printf("%d rows per side, %s, median %.2f ms\n", count,
                  repeated ? "same score" : "distinct scores", elapsed[1]);
      std::fflush(stdout);
    }
  }
}
