#pragma once

#include "ChartReplayContext.h"
#include "ReplayPlaybackMaterializer.h"

#include "../ReplayData.h"
#include "../bms_parser.hpp"

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace replay {

enum class ChartReplayConsumerState {
  Ready,
  InvalidRequest,
  ChartUnavailable,
  ReplayUnavailable,
  StaleResult,
  SetupUnavailable,
  PreparedChartMismatch,
  MaterializationFailed,
  ResultMismatch,
};

struct ChartReplayConsumerOutcome {
  ChartReplayConsumerState state = ChartReplayConsumerState::InvalidRequest;
  ChartReplayContextOutcome context;
  std::unique_ptr<bms_parser::Chart> chart;
  std::shared_ptr<ReplayData> replayData;
  // The prepared chart can already contain the replay's effective mode.
  int authoredLongNoteMode = 0;
  std::string diagnostic;

  [[nodiscard]] bool ready() const noexcept {
    return state == ChartReplayConsumerState::Ready && chart != nullptr &&
           replayData != nullptr;
  }
  [[nodiscard]] ReplayState replayState() const noexcept {
    return context.replayState();
  }
};

struct ChartReplayConsumerDependencies {
  std::function<ChartReplayContextOutcome(std::string_view)> loadContext;
  std::function<std::unique_ptr<bms_parser::Chart>(
      const std::filesystem::path &, const ReplaySetup &,
      const ScoreProvenance &, std::atomic_bool &, std::string &, int &)>
      prepareChart;
  std::function<ReplayPlaybackMaterializationOutcome(
      const ReplayChartDocument &, const result_persistence::ModernChartResult &,
      const bms_parser::Chart &)>
      materialize;
};

// The sole modern chart replay preparation pipeline. Consumers receive an
// in-memory compatibility track after selected-chart identity, BRD setup, and
// replay judging produce a reproducible track. Result drift is marked stale;
// the saved result and original replay remain unchanged.
class ChartReplayConsumer {
public:
  explicit ChartReplayConsumer(ChartReplayConsumerDependencies dependencies);

  [[nodiscard]] ChartReplayConsumerOutcome
  load(const ModernChartResultRecord &listedRecord,
       const std::filesystem::path &selectedChartPath,
       std::atomic_bool &cancelled) const noexcept;

private:
  ChartReplayConsumerDependencies dependencies_;
};

[[nodiscard]] ChartReplayConsumer makeRuntimeChartReplayConsumer(
    ReplayRepository &repository,
    ReplayLimits limits = kReplayLimits);

} // namespace replay
