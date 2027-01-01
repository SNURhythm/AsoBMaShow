#include "rendering/ResponsiveUi.h"
#include "view/ScrollView.h"
#include "view/ResultRecordListView.h"
#include "rendering/UniformCache.h"
#include "rendering/common.h"
#include "scene/ReplayRecordsModal.h"
#include "view/View.h"
#include "view/Button.h"
#include "view/TextView.h"
#include "ReplayVideoExporter.h"
#include "scene/MusicSelectRecords.h"
#include "scene/MusicSelectGhostBattle.h"

#include <SDL3/SDL.h>
#include <bgfx/bgfx.h>

#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace rendering {
bgfx::VertexLayout PosTexCoord0Vertex::ms_decl;
bgfx::VertexLayout PosColorVertex::ms_decl;
bgfx::VertexLayout PosTexVertex::ms_decl;
int window_width = design_width;
int window_height = design_height;
int render_width = design_width;
int render_height = design_height;
float widthScale = 1.0F;
float heightScale = 1.0F;
float ui_scale_x = 1.0F;
float ui_scale_y = 1.0F;
int ui_offset_x = 0;
int ui_offset_y = 0;
int ui_view_width = design_width;
int ui_view_height = design_height;
} // namespace rendering

namespace {
int failures = 0;

void expect(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
  }
}

ResultRecordSummary modernChartRecord() {
  ModernChartResultRecord modern{
      .result = {.resultId = 19, .attemptId = "selector-modal-attempt"}};
  return {
      .identity = ModernChartRecordId{.attemptId = modern.result.attemptId},
      .capabilities = {.watch = true, .videoExport = true},
      .modern = std::move(modern),
  };
}

void testSelectedModernRecordDispatchesWatchAndExport() {
  ChartMetaRecord chart;
  chart.meta.Title = "Selected chart";
  const auto summary = modernChartRecord();
  std::string watched;
  std::string exported;
  const ReplayRecordsModalCallbacks callbacks{
      .watchModernChart = [&](const ChartMetaRecord &record,
                              const ModernChartResultRecord &modern) {
        watched = record.meta.Title + ":" + modern.result.attemptId;
      },
      .exportModernChart = [&](const ChartMetaRecord &record,
                               const ModernChartResultRecord &modern,
                               ReplayVideoExportOptions) {
        exported = record.meta.Title + ":" + modern.result.attemptId;
      },
  };

  expect(ReplayRecordsModal::dispatchAction(ReplayRecordsModalAction::Watch,
                                             chart, summary, callbacks) &&
             watched == "Selected chart:selector-modal-attempt",
         "selected modern record requests replay watch through its owner");
  expect(ReplayRecordsModal::dispatchAction(
             ReplayRecordsModalAction::VideoExport, chart, summary,
             callbacks) &&
             exported == "Selected chart:selector-modal-attempt",
         "selected modern record requests video export through its owner");
}

void testNonModernRecordCannotCrossTheActionBoundary() {
  auto summary = modernChartRecord();
  summary.identity = LegacyChartRecordId{.legacyReplayId = 19};
  ChartMetaRecord chart;
  bool called = false;
  const ReplayRecordsModalCallbacks callbacks{
      .watchModernChart = [&](const ChartMetaRecord &,
                              const ModernChartResultRecord &) {
        called = true;
      },
  };
  expect(!ReplayRecordsModal::dispatchAction(ReplayRecordsModalAction::Watch,
                                              chart, summary, callbacks) &&
             !called,
         "forged legacy identity cannot dispatch a modern selector replay");
}

void testRetainedModalActivatesSelectedRecordThroughOwner() {
  View parent;
  ChartMetaRecord chart;
  chart.meta.Title = "Retained chart";
  const auto summary = modernChartRecord();
  std::string watched;
  std::string exported;
  const ReplayRecordsModalCallbacks callbacks{
      .loadRecords =
          [&](const ChartMetaRecord &) {
            return std::vector<ResultRecordSummary>{summary};
          },
      .watchModernChart = [&](const ChartMetaRecord &record,
                              const ModernChartResultRecord &modern) {
        watched = record.meta.Title + ":" + modern.result.attemptId;
      },
      .exportModernChart = [&](const ChartMetaRecord &record,
                               const ModernChartResultRecord &modern,
                               ReplayVideoExportOptions) {
        exported = record.meta.Title + ":" + modern.result.attemptId;
      },
  };

  auto modal = ReplayRecordsModal::Create(&parent, callbacks);
  expect(modal != nullptr, "shared records modal is created in the parent view");
  modal->showChart(chart);
  expect(modal->isVisible(), "showChart presents the retained records modal");
  modal->selectRecord(summary);
  expect(modal->activate(ReplayRecordsModalAction::Watch) &&
             watched == "Retained chart:selector-modal-attempt",
         "selected modern record requests replay watch through its owner");
  expect(modal->activate(ReplayRecordsModalAction::VideoExport) &&
             exported == "Retained chart:selector-modal-attempt",
         "selected modern record requests video export through its owner");
  modal->hide();
  expect(!modal->isVisible(), "hide dismisses the retained records modal");
}
ResultRecordListView *findRecordList(View *view) {
  if (auto *list = dynamic_cast<ResultRecordListView *>(view)) return list;
  for (auto *child : view->getChildren())
    if (auto *found = findRecordList(child)) return found;
  return nullptr;
}

void testRecordProviderFollowsSelectionAndReleasesOnHide() {
  View parent(0, 0, rendering::window_width, rendering::window_height);
  int loads = 0;
  std::string watched;
  auto modal = ReplayRecordsModal::Create(&parent, {
      .loadRecords = [&](const ChartMetaRecord &) {
        ++loads;
        std::vector<ResultRecordSummary> records;
        for (int i = 0; i < 1'024; ++i) {
          auto row = modernChartRecord();
          const auto id = "stage-" + std::to_string(i);
          row.identity = ModernChartRecordId{.attemptId = id};
          row.modern->result.attemptId = id;
          row.modern->result.adoptedGaugeHistory.assign(1'000, 25.0F);
          row.displayedTimeUnixMillis = loads == 1 ? i : -i;
          records.push_back(std::move(row));
        }
        return records;
      },
      .watchModernChart = [&](const ChartMetaRecord &, const ModernChartResultRecord &record) {
        watched = record.result.attemptId;
      }});
  modal->showChart({});
  auto *list = findRecordList(modal->root());
  expect(list && list->size() == 1'024, "all loaded rows are addressable");
  if (!list || list->size() != 1'024) return;
  expect(list->getItems().empty() && &list->get(4) == &modal->records()[1'019],
         "newest ordering uses the original history via an index provider");
  modal->selectRecord(list->get(4));
  list->scrollOffset = 296.0F;
  modal->reloadRecords(true);
  expect(list->selectedResultRecordIndex() == 1'019 &&
             list->scrollOffset == 296.0F &&
             modal->activate(ReplayRecordsModalAction::Watch) && watched == "stage-1019",
         "a reordered provider restores the same action target and viewport");
  modal->hide();
  const auto width = modal->root()->getWidth();
  for (int i = 0; i < 100; ++i) modal->resize(500 + i, 600);
  modal->reloadRecords(true);
  expect(modal->root()->getWidth() == width, "a hidden dialog ignores size changes");
  expect(modal->records().empty() && list->size() == 0 && !modal->selection() && loads == 2,
         "hide drops the loaded page and ignores late refreshes");
  modal->showChart({});
  expect(list->size() == 1'024 && loads == 3 && list->selectedResultRecordIndex() < 0,
         "reopening uses fresh rows without restoring stale selection");
}

Button *findVisibleButton(View *view, const std::string &label) {
  if (!view->getVisible()) return nullptr;
  if (auto *button = dynamic_cast<Button *>(view)) {
    auto *content = button->getContentView();
    auto *text = dynamic_cast<TextView *>(content);
    if (!text && content)
      text = dynamic_cast<TextView *>(content->findViewByName("actionCaption"));
    if (text && text->getText() == label) return button;
  }
  if (auto *scroll = dynamic_cast<ScrollView *>(view)) {
    if (auto *found = findVisibleButton(scroll->getContentView(), label)) return found;
  }
  for (auto *child : view->getChildren()) {
    if (auto *found = findVisibleButton(child, label)) return found;
  }
  return nullptr;
}

void clickButton(Button *button) {
  expect(button != nullptr, "requested option button is visible");
  if (!button) return;
  SDL_Event event{};
  event.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
  event.button.button = SDL_BUTTON_LEFT;
  event.button.x = button->getX() + button->getWidth() / 2;
  event.button.y = button->getY() + button->getHeight() / 2;
  button->handleEvents(event);
  event.type = SDL_EVENT_MOUSE_BUTTON_UP;
  button->handleEvents(event);
}

void clickModalButton(ReplayRecordsModal &modal, const char *key) {
  clickButton(findVisibleButton(modal.root(), i18n::tr(key)));
}

View *findVisibleOptionRow(View *view, const std::string &label) {
  if (!view->getVisible()) return nullptr;
  if (auto *scroll = dynamic_cast<ScrollView *>(view)) {
    if (auto *row = findVisibleOptionRow(scroll->getContentView(), label)) return row;
  }
  for (auto *child : view->getChildren()) {
    if (auto *text = dynamic_cast<TextView *>(child);
        text && text->getText() == label) return view;
    if (auto *row = findVisibleOptionRow(child, label)) return row;
  }
  return nullptr;
}

void hideReplayOption(ReplayRecordsModal &modal, const char *label) {
  auto *row = findVisibleOptionRow(modal.root(), i18n::tr(label));
  expect(row != nullptr, "visualization option row is visible");
  if (row) clickButton(findVisibleButton(row, i18n::tr("records.hide.label")));
}

void testReplayPreferencesRestoreAcrossModalInstances() {
  player_settings::ReplayPreferences saved;
  const auto record = modernChartRecord();
  ReplayVideoExportOptions exported;
  int saves = 0;
  auto callbacks = [&] {
    return ReplayRecordsModalCallbacks{
        .loadRecords = [&](const ChartMetaRecord &) {
          return std::vector<ResultRecordSummary>{record};
        },
        .exportModernChart = [&](const ChartMetaRecord &,
                                 const ModernChartResultRecord &,
                                 ReplayVideoExportOptions options) { exported = options; },
        .loadPreferences = [&] { return saved; },
        .savePreferences = [&](const player_settings::ReplayPreferences &preferences) {
          saved = preferences;
          ++saves;
        }};
  };
  {
    View parent(0, 0, rendering::design_width, rendering::design_height);
    auto modal = ReplayRecordsModal::Create(&parent, callbacks());
    modal->showChart({});
    modal->selectRecord(record);
    clickModalButton(*modal, "records.export_video.label");
    clickButton(findVisibleButton(modal->root(), "60 fps"));
    clickButton(findVisibleButton(modal->root(), "1080p"));
    hideReplayOption(*modal, "records.touch_points.label");
    hideReplayOption(*modal, "records.ghosts.label");
    clickModalButton(*modal, "settings.controls.keysound.auto_timed.label");
    expect(saves == 5 && saved.exportFps == 60 && !saved.exportFullResolution &&
               !saved.renderTouchPoints && !saved.renderGhosts && saved.autoKeySound,
           "each replay option change is saved immediately");
  }
  {
    View parent(0, 0, rendering::design_width, rendering::design_height);
    auto modal = ReplayRecordsModal::Create(&parent, callbacks());
    modal->showChart({});
    modal->selectRecord(record);
    expect(modal->autoKeySound() && !modal->renderTouchPoints() &&
               !modal->renderReplayGhosts(),
           "a new modal restores watch preferences from shared settings");
    clickModalButton(*modal, "records.export_video.label");
    clickModalButton(*modal, "records.export_video.label");
    expect(exported.fps == 60 && exported.height == 1080 &&
               !exported.renderTouchPoints && !exported.renderReplayGhosts &&
               exported.autoKeySound,
           "a new modal restores all five preferences for export");
    modal->returnToList();
    clickModalButton(*modal, "records.export_video.label");
    clickModalButton(*modal, "records.export_video.label");
    expect(exported.fps == 60 && exported.height == 1080,
           "reopening the export page preserves FPS and resolution");
    expect(saves == 5, "loading and navigating options does not rewrite settings");

    // Reloading a retained modal must use the active profile's preferences.
    saved = {};
    modal->hide();
    modal->showChart({});
    modal->selectRecord(record);
    const ResultRecordSummary autoPlay{
        .identity = AutoPlayRecordId{},
        .capabilities = {.watch = true, .videoExport = true},
        .autoPlay = true};
    modal->selectRecord(autoPlay);
    expect(modal->autoKeySound() && !modal->renderTouchPoints() &&
               !modal->renderReplayGhosts(), "autoplay applies its temporary overrides");
    modal->selectRecord(record);
    expect(!modal->autoKeySound() && modal->renderTouchPoints() &&
               modal->renderReplayGhosts(),
           "autoplay leaves the active profile's saved visualization choices intact");
    expect(saves == 5, "autoplay overrides are never persisted");
  }
}

void testKeysoundSelectionFlowsThroughWatchAndExport() {
  View parent(0, 0, rendering::design_width, rendering::design_height);
  auto record = modernChartRecord();
  bool exportedAuto = false;
  auto modal = ReplayRecordsModal::Create(&parent, {
      .loadRecords = [&](const ChartMetaRecord &) {
        return std::vector<ResultRecordSummary>{record};
      },
      .exportModernChart = [&](const ChartMetaRecord &,
                               const ModernChartResultRecord &,
                               ReplayVideoExportOptions options) {
        exportedAuto = options.autoKeySound;
      }});
  modal->showChart({});
  modal->selectRecord(record);
  expect(!modal->autoKeySound(), "saved replays default to input timing");
  clickModalButton(*modal, "records.watch.label");
  clickModalButton(*modal, "settings.controls.keysound.auto_timed.label");
  expect(modal->autoKeySound(), "watch uses the selected automatic timing");
  modal->returnToList();
  clickModalButton(*modal, "records.export_video.label");
  clickModalButton(*modal, "records.export_video.label");
  expect(exportedAuto, "export receives the same selected automatic timing");
  clickModalButton(*modal, "settings.controls.keysound.input_trigger.label");
  clickModalButton(*modal, "records.export_video.label");
  expect(!exportedAuto && !modal->autoKeySound(),
         "export selector switches both consumers back to input timing");
  clickModalButton(*modal, "settings.controls.keysound.auto_timed.label");
  modal->hide();
  ChartMetaRecord nextChart;
  nextChart.meta.Title = "Another chart";
  modal->showChart(nextChart);
  modal->selectRecord(record);
  expect(modal->autoKeySound(), "reopening records retains the keysound choice");
  clickModalButton(*modal, "records.export_video.label");
  clickModalButton(*modal, "records.export_video.label");
  expect(exportedAuto, "reopened export reuses the saved keysound choice");
}

void testSelectorAutoPlayGaugeFilters() {
  ChartMetaRecord record;
  record.meta.KeyMode = 7;
  record.meta.TotalNotes = 2;
  record.meta.TotalLongNotes = 2;
  record.meta.Total = 40;
  record.meta.HasTotal = true;
  for (const int mode : {2, 3}) {
    record.meta.LnMode = mode;
    const auto result = makeAutoPlayResultRecord(musicSelectAutoPlaySummary(record, {}, {}));
    expect(!replay_record_filters::matches(result, {.clearMarkRank = kClearTypeMaxRank}) &&
               replay_record_filters::matches(result, {.clearMarkRank = kClearTypeFailedRank}) ==
                   (mode == 2) &&
               result.clearRankAvailable == (mode == 2),
           "a failed CN is filtered as failed, while an estimated HCN carries no lamp");
  }
}

void testSelectorAutoPlayLayout() {
  ChartMetaRecord record;
  record.meta.KeyMode = 14;
  record.meta.IsDP = true;
  record.meta.TotalNotes = 2;
  main_menu_profile::Selections selections;
  selections.playOption = "NORMAL";
  const auto layout = musicSelectAutoPlayLayout(record, selections, 1, true);
  const auto summary = musicSelectAutoPlaySummary(record, selections, {}, layout);
  expect(layout.flip && layout.player2 == "MIRROR" && !summary.playOption &&
             summary.playOption2 == "MIRROR",
         "selector autoplay advertises the selected second-side modifier");

  bms_parser::Chart chart;
  chart.Meta = record.meta;
  auto *measure = new bms_parser::Measure();
  chart.Measures.push_back(measure);
  auto *row = new bms_parser::TimeLine(16, false);
  measure->TimeLines.push_back(row);
  auto *left = new bms_parser::Note(1);
  auto *right = new bms_parser::Note(2);
  row->SetNote(0, left);
  row->SetNote(9, right);
  const auto info = play_options::applySelectedPlayOptions(
      chart, selections.playOption, layout.player2, layout.flip);
  const auto data = replay_autoplay::BuildReplayData(
      chart, GaugeType::Normal, GaugeAutoShiftMode::None, {}, info.option,
      info.seed, info.option2, info.seed2, assist_options::kOff, false,
      GaugeType::AssistedEasy, selections.ruleset, layout.flip);
  expect(left->Lane == 14 && right->Lane == 1 && data.playOption2 == "MIRROR" &&
             data.provenance.doublePlayFlip,
         "prepared lanes, exported autoplay and result skin agree on the flip");
  selections.playOption = "ASSIGN:custom";
  expect(musicSelectAutoPlayLayout(record, selections, 1, true).player2 == "NORMAL",
         "manual assignment already covers both sides");
  record.meta.IsDP = false;
  selections.playOption = "NORMAL";
  const auto single = musicSelectAutoPlayLayout(record, selections, 1, true);
  expect(!single.flip && single.player2 == "NORMAL", "single play ignores DP controls");
}

void testCourseTargetsHaveIndependentIdentity() {
  MusicSelectBar course;
  course.kind = skin::MusicSelectBarKind::Grade;
  course.title = "Saved course";
  course.courseKey = "course-identity";
  ChartMetaRecord stage;
  stage.meta.SHA256 = "stage-hash";
  stage.meta.BmsPath = "stage.bms";
  course.courseCharts.push_back(stage);
  const auto target = musicSelectRecordsTarget(course);
  expect(target && target->courseStart && target->meta.Title == "Saved course" &&
             target->meta.SHA256.empty() && target->meta.BmsPath.empty(),
         "saved courses browse course records without inheriting stage identity");
  course.courseCharts.front().unavailable = true;
  expect(musicSelectRecordsTarget(course).has_value(),
         "missing course stages do not hide result history");
  course.courseKey.clear();
  expect(!musicSelectRecordsTarget(course), "anonymous courses have no saved record identity");
  course.courseId = 27;
  expect(musicSelectRecordsTarget(course).has_value(), "legacy course identity remains browsable");
  MusicSelectBar song;
  song.chart = stage;
  expect(musicSelectRecordsTarget(song).has_value(), "available songs open chart records");
  song.chart->solidArchive = true;
  expect(!musicSelectRecordsTarget(song), "solid archive targets cannot open chart records");
}

} // namespace

void testPhoneRecordDialogFitsAndRotates() {
  rendering::compactMenuCanvasActive = true;
  const int oldWidth = rendering::window_width;
  const int oldHeight = rendering::window_height;
  rendering::window_width = 585;
  rendering::window_height = 1266;
  View root(0, 0, 585, 1266);
  auto record = modernChartRecord();
  record.capabilities.gBattle = true;
  record.capabilities.resultRecall = true;
  auto modal = ReplayRecordsModal::Create(&root, {
      .loadRecords = [&](const ChartMetaRecord &) { return std::vector<ResultRecordSummary>{record}; },
      .gbattle = [](const ChartMetaRecord &, const ModernChartResultRecord &) {},
      .recallModernChart = [](const ChartMetaRecord &, const ModernChartResultRecord &) {}});
  modal->showChart({});
  modal->selectRecord(record);
  for (const auto size : {std::pair{585, 1266}, std::pair{1266, 585}, std::pair{480, 1000}}) {
    rendering::window_width = size.first;
    rendering::window_height = size.second;
    root.setSize(size.first, size.second);
    modal->resize(size.first, size.second);
    modal->root()->applyYogaLayout();
    auto *panel = modal->root()->findViewByName("recordsPanel");
    expect(panel->getX() >= 0 && panel->getY() >= 0 &&
               panel->getX() + panel->getWidth() <= size.first &&
               panel->getY() + panel->getHeight() <= size.second,
           "phone records panel stays inside both orientations");
    auto *watch = findVisibleButton(modal->root(), i18n::tr("records.watch.label"));
    auto *exportVideo = findVisibleButton(modal->root(), i18n::tr("records.export_video.label"));
    auto *gbattle = findVisibleButton(modal->root(), "G-BATTLE");
    auto *result = findVisibleButton(modal->root(), i18n::tr("records.view_result.label"));
    for (auto *button : {watch, gbattle, result, exportVideo}) {
      expect(button && button->getX() >= panel->getX() &&
                 button->getY() >= panel->getY() &&
                 button->getX() + button->getWidth() <= panel->getX() + panel->getWidth() &&
                 button->getY() + button->getHeight() <= panel->getY() + panel->getHeight(),
             "every compact records action fits inside the panel");
    }
    expect(watch && gbattle && result && exportVideo &&
               watch->getY() == gbattle->getY() &&
               result->getY() == exportVideo->getY() &&
               result->getY() == watch->getY() &&
               gbattle->getX() >= watch->getX() + watch->getWidth() &&
               result->getX() >= gbattle->getX() + gbattle->getWidth() &&
               exportVideo->getX() >= result->getX() + result->getWidth(),
           "four compact records actions share one row without overlap");
  }
  rendering::compactMenuCanvasActive = false;
  rendering::window_width = 1920;
  rendering::window_height = 1080;
  root.setSize(1920, 1080);
  modal->resize(1920, 1080);
  modal->root()->applyYogaLayout();
  auto *panel = modal->root()->findViewByName("recordsPanel");
  expect(panel->getWidth() == 760 && panel->getHeight() == 660,
         "expanding a retained compact records modal restores desktop geometry");
  auto *footer = modal->root()->findViewByName("recordsFooter");
  expect(footer->getHeight() == 72, "expansion restores a single-row records footer");
  auto *watch = findVisibleButton(modal->root(), i18n::tr("records.watch.label"));
  expect(watch && watch->getWidth() == 124, "expansion restores action widths");
  rendering::window_width = oldWidth;
  rendering::window_height = oldHeight;
}

void testWideCreatedExportOptionsRemainScrollableAfterShrinking() {
  rendering::compactMenuCanvasActive = false;
  const int oldWidth = rendering::window_width;
  const int oldHeight = rendering::window_height;
  rendering::window_width = 1920;
  rendering::window_height = 1080;
  View root(0, 0, 1920, 1080);
  const auto record = modernChartRecord();
  auto modal = ReplayRecordsModal::Create(&root, {
      .loadRecords = [&](const ChartMetaRecord &) { return std::vector<ResultRecordSummary>{record}; }});
  modal->showChart({});
  modal->selectRecord(record);
  clickModalButton(*modal, "records.export_video.label");
  const auto findExportScroll = [](auto &&self, View *view) -> ScrollView * {
    if (auto *scroll = dynamic_cast<ScrollView *>(view)) {
      if (findVisibleButton(scroll->getContentView(), "60 fps")) return scroll;
    }
    for (auto *child : view->getChildren())
      if (auto *scroll = self(self, child)) return scroll;
    return nullptr;
  };
  rendering::compactMenuCanvasActive = true;
  rendering::window_width = 1266;
  rendering::window_height = 585;
  root.setSize(1266, 585);
  modal->resize(1266, 585);
  modal->root()->applyYogaLayout();
  auto *scroll = findExportScroll(findExportScroll, modal->root());
  expect(scroll != nullptr, "wide-created export options gain a scroll viewport when shrunk");
  if (scroll) {
    scroll->scrollToBottom();
    auto *lastOption = findVisibleButton(scroll->getContentView(),
        i18n::tr("settings.controls.keysound.input_trigger.label"));
    expect(scroll->getScrollOffset() > 0 && lastOption &&
               lastOption->getY() >= scroll->getY() &&
               lastOption->getY() + lastOption->getHeight() <= scroll->getY() + scroll->getHeight(),
           "scrolling exposes the last compact export option inside its viewport");
  }
  rendering::compactMenuCanvasActive = false;
  if (scroll) {
    rendering::window_width = 1920;
    rendering::window_height = 1080;
    root.setSize(1920, 1080);
    modal->resize(1920, 1080);
    modal->root()->applyYogaLayout();
    auto *firstOption = findVisibleButton(scroll->getContentView(), "60 fps");
    expect(scroll->getScrollOffset() == 0 && firstOption && firstOption->getHeight() == 58,
           "expanding options restores regular touch sizes and clears unnecessary scrolling");
  }
  rendering::window_width = oldWidth;
  rendering::window_height = oldHeight;
}

int main() {
  bgfx::Init init;
  init.type = bgfx::RendererType::Noop;
  init.resolution.width = 64;
  init.resolution.height = 64;
  if (!bgfx::init(init)) {
    std::cerr << "FAIL: headless bgfx did not initialize\n";
    return 1;
  }
  testRecordProviderFollowsSelectionAndReleasesOnHide();
  testPhoneRecordDialogFitsAndRotates();
  testWideCreatedExportOptionsRemainScrollableAfterShrinking();
  testReplayPreferencesRestoreAcrossModalInstances();
  testKeysoundSelectionFlowsThroughWatchAndExport();
  testSelectorAutoPlayGaugeFilters();
  testSelectorAutoPlayLayout();
  testCourseTargetsHaveIndependentIdentity();
  testSelectedModernRecordDispatchesWatchAndExport();
  testNonModernRecordCannotCrossTheActionBoundary();
  testRetainedModalActivatesSelectedRecordThroughOwner();
  {
    auto replay = std::make_shared<ReplayData>();
    replay->playOption = "RANDOM";
    replay->playOptionSeed = 123;
    replay->playOption2 = "MIRROR";
    replay->playOption2Seed = 456;
    replay->provenance.doublePlayFlip = true;
    replay->chartMeta.LnMode = 2;
    replay->assistOption = "LEGACY";
    replay->initialGaugeType = GaugeType::Normal;
    main_menu_profile::Selections selections;
    selections.gaugeType = GaugeType::Hard;
    result_persistence::ChartScoreWrite score;
    score.score = 1234;
    auto *returnScene = reinterpret_cast<Scene *>(std::uintptr_t{0x1234});
    const auto options = musicSelectGhostBattleOptions(
        replay, score, selections, true, {.percent = 80}, returnScene);
    expect(options.gbattleRecordData == replay && !options.replayData &&
               !options.autoPlay && options.targetScore &&
               options.targetScore->score == 1234,
           "G-BATTLE plays live against the saved score, not as replay autoplay");
    expect(options.gaugeType == GaugeType::Hard && options.autoKeySound &&
               options.playback.percent == 80 &&
               options.playOption == replay->playOption &&
               options.playOptionSeed == replay->playOptionSeed &&
               options.playOption2 == replay->playOption2 &&
               options.playOption2Seed == replay->playOption2Seed &&
               options.doublePlayFlip &&
               options.longNoteMode == 2 &&
               options.assistOption == replay->assistOption &&
               options.pacemakerTarget == pacemaker::kTargetOff &&
               options.replayGhostRenderingEnabled == false &&
               options.returnScene == returnScene,
           "selector G-BATTLE retains its owner and Main Menu play-option parity");
  }
  {
    ChartMetaRecord chart;
    chart.meta.Title = "Unplayed selector chart";
    chart.meta.TotalNotes = 100;
    main_menu_profile::Selections selections;
    selections.longNoteMode = "CN";
    const auto records = musicSelectChartRecords(chart, selections, {}, {});
    expect(records.size() == 1 &&
               std::holds_alternative<AutoPlayRecordId>(records.front().identity) &&
               records.front().capabilities.watch &&
               records.front().capabilities.videoExport,
           "selector loader exposes watchable and exportable autoplay without history");
    View root(0, 0, 640, 480);
    bool watched = false;
    bool exported = false;
    std::vector<ResultRecordSummary> loaded;
    auto modal = std::unique_ptr<ReplayRecordsModal>(ReplayRecordsModal::Create(
        &root, {.loadRecords = [&](const ChartMetaRecord &selected) {
                  loaded = musicSelectChartRecords(selected, selections, {}, {});
                  return loaded;
                },
                .watchAutoPlay = [&](const ChartMetaRecord &) { watched = true; },
                .exportAutoPlay = [&](const ChartMetaRecord &,
                                      ReplayVideoExportOptions) { exported = true; }}));
    modal->showChart(chart);
    if (!loaded.empty()) modal->selectRecord(loaded.front());
    expect(modal->autoKeySound(), "autoplay exposes automatic keysound timing");
    modal->selectRecord(modernChartRecord());
    expect(!modal->autoKeySound(), "autoplay does not overwrite the saved replay timing choice");
    if (!loaded.empty()) modal->selectRecord(loaded.front());
    expect(modal->activate(ReplayRecordsModalAction::Watch) && watched,
           "unplayed selector chart watches autoplay through the actual modal loader");
    expect(modal->activate(ReplayRecordsModalAction::VideoExport) && exported,
           "unplayed selector chart exports autoplay through the actual modal loader");
  }
  rendering::UniformCache::getInstance().destroyAll();
  bgfx::shutdown();
  return failures == 0 ? 0 : 1;
}
