#include "CoursePlaySession.h"
#include "scene/ReplayRecordsModal.h"
#include "scene/ResultPresentationModel.h"
#include "rendering/UniformCache.h"
#include "rendering/common.h"
#include "view/ResultRecordListView.h"
#include <chrono>
#include <iostream>

static ResultRecordListView *findList(View *root) {
  if (auto *list = dynamic_cast<ResultRecordListView *>(root)) return list;
  for (auto *child : root->getChildren()) {
    if (auto *found = findList(child)) return found;
  }
  return nullptr;
}

static void rows() {
  auto score = ir::IrRemoteScore{.remoteUserId=1, .game="bms-14k", .remoteScoreId="R",
      .remoteChartId="C", .chartMd5=std::string(32,'a'), .title="A", .artist="B",
      .service="S", .noteCount=100, .score=195, .lampRank=kClearTypeHardClearRank,
      .timeAddedUnixMillis=1, .random="RANDOM / MIRROR"};
  const auto dp = makeRemoteResultRecord(ir::kTachiProviderId,ir::kDefaultTachiServerOrigin,score);
  for (const auto &option : {"RANDOM", "MIRROR", "NORMAL"})
    std::cout << *score.random << " in " << option << ": "
              << replay_record_filters::matchesPlayOption(dp,option) << '\n';
  std::cout << "195/200 row=" << result_record_ui::secondaryScoreLabel(dp)
            << " filter AAA=" << replay_record_filters::matches(dp,{.scoreRank="AAA"})
            << " MAX -=" << replay_record_filters::matches(dp,{.scoreRank="MAX -"}) << '\n';
  ResultRecordListItemView view;
  for (const auto &summary : {makeLegacyChartResultRecord({.legacyReplayId=1}),
                              makeLegacyCourseResultRecord({.legacyCourseReplayId=2})}) {
    view.setSummary(summary);
    std::cout << summary.stableKey() << " local=" << summary.isLocal()
              << " title=" << dynamic_cast<TextView *>(view.findViewByName("recordTitle"))->getText()
              << " badge=" << view.findViewByName("irUploadBadge")->getVisible() << '\n';
  }
}

static void stage() {
  CoursePlaySession session;
  bms_parser::ChartMeta meta{.Title="Failed chart", .TotalNotes=5};
  session.entries = {{meta}};
  RhythmState state(nullptr,false);
  state.judgeCount[PGreat]=1;
  state.judgeCount[Bad]=1;
  state.stagePassedNotes=2;
  state.currentGauge=0;
  session.completedResults.emplace_back(meta,state);
  const auto shown = makeCourseStagePresentations(session);
  std::cout << "failed stage BP shown=" << *shown.front().result->badPoints
            << " counted+unpassed=" << 1 + meta.TotalNotes - state.stagePassedNotes << '\n';
}

static void modal() {
  View parent(0,0,rendering::window_width,rendering::window_height);
  auto modal=ReplayRecordsModal::Create(&parent,{.loadRecords=[](const ChartMetaRecord &) {
    std::vector<ResultRecordSummary> summaries;
    summaries.reserve(kMaximumModernChartHistoryRows);
    for (int i=0; i<static_cast<int>(kMaximumModernChartHistoryRows); ++i) {
      ModernChartResultRecord record;
      record.result.resultId=i+1;
      record.result.attemptId="test-"+std::to_string(i);
      record.result.adoptedGaugeHistory.assign(1000,100);
      summaries.push_back(makeModernChartResultRecord(std::move(record),replay::ReplayState::Verified,
                                                       ir::IrRecordState::Hidden));
    }
    return summaries;
  }});
  modal->showChart({});
  auto *list=findList(modal->root());
  if (!list) std::abort();
  const auto &outer=modal->records(), &inner=list->getItems();
  std::size_t distinct=0;
  for (std::size_t i=0; i<outer.size(); ++i)
    distinct+=outer[i].modern->result.adoptedGaugeHistory.data()
               !=inner[i].modern->result.adoptedGaugeHistory.data();
  modal->hide();
  std::cout << "hidden sizes=" << outer.size() << "," << inner.size()
            << " independent histories=" << distinct
            << " sizeof(summary)=" << sizeof(ResultRecordSummary)
            << " bytes for 3 arrays and histories=" << 3*outer.size()*(sizeof(ResultRecordSummary)+4000)
            << '\n';
  using Clock=std::chrono::steady_clock;
  const auto start=Clock::now();
  for (int i=0; i<1000; ++i) modal->resize(rendering::window_width,rendering::window_height);
  std::cout << "1000 hidden resizes ms="
            << std::chrono::duration<double,std::milli>(Clock::now()-start).count() << '\n';
}

int main() {
  bgfx::Init init;
  init.type=bgfx::RendererType::Noop;
  init.resolution.width=64;
  init.resolution.height=64;
  if (!bgfx::init(init)) return 1;
  rows();
  stage();
  modal();
  rendering::UniformCache::getInstance().destroyAll();
  bgfx::shutdown();
}
