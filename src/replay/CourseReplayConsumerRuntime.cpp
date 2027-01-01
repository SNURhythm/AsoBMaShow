#include "CourseReplayConsumer.h"

#include "ReplaySetupAdapter.h"

#include "../PlayOptionUtils.h"

#include <memory>
#include <utility>

namespace replay {

CourseReplayConsumer makeRuntimeCourseReplayConsumer(
    ReplayRepository &repository, ReplayLimits limits) {
  auto context = std::make_shared<CourseReplayContext>(repository, limits);
  return CourseReplayConsumer({
      .parseBaseChart = [](const std::filesystem::path &path,
                           const ReplayChartIdentity &identity,
                           const ScoreProvenance &provenance,
                           std::atomic_bool &cancelled,
                           std::string &diagnostic) {
        ReplayData saved;
        saved.chartMeta.MD5 = identity.md5;
        saved.chartMeta.SHA256 = identity.sha256;
        saved.chartMeta.KeyMode = identity.keyMode;
        saved.chartMeta.BmsPath = path;
        saved.provenance = provenance;
        auto setup = score_provenance::savedChartRandomParseSetup(
            provenance, saved.chartMeta, diagnostic);
        if (!setup) {
          return std::unique_ptr<bms_parser::Chart>{};
        }
        saved.randomSeed = setup->randomSeed;
        saved.randomPrng = std::move(setup->randomPrng);
        if (setup->randomValues)
          saved.randomValues = std::move(*setup->randomValues);
        return play_options::parseChartForReplay(path, saved, cancelled,
                                                &diagnostic);
      },
      .loadContext = [context](std::string_view attemptId,
                               const ParsedCourseReplayFacts &facts) {
        return context->load(attemptId, facts);
      },
      .prepareChart = [](bms_parser::Chart &chart, const ReplaySetup &setup,
                         const ScoreProvenance &provenance,
                         std::atomic_bool &cancelled,
                         std::string &diagnostic) {
        auto runtimeSetup =
            makeReplayDataFromSetup(setup, provenance, chart.Meta, diagnostic);
        const bool prepared = runtimeSetup &&
            play_options::applyReplayChartSetup(chart, *runtimeSetup, cancelled);
        if (!prepared && diagnostic.empty()) {
          diagnostic = "The course replay stage setup could not be applied.";
        }
        return prepared;
      },
      .materializeStage = [](const ReplayChartDocument &document,
                             const result_persistence::ModernChartResult &result,
                             const bms_parser::Chart &chart,
                             const ReplayPlaybackCarryState &carry) {
        return ReplayPlaybackMaterializer::materializeForConsumers(
            document, result, chart, carry);
      },
  });
}

} // namespace replay
