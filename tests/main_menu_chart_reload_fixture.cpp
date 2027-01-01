// Production page-cache and reload methods are inserted by main_menu_tabs_tests.py.
#include "repositories/ChartMetaPageCache.h"
#include <cassert>
#include <atomic>
#include <array>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_set>
constexpr int kNoClearTypeRank=-1;
using path_t = std::filesystem::path;
path_t fspath_to_path_t(const std::filesystem::path &path) { return path; }
namespace bms_parser {
struct ChartMeta {
  std::filesystem::path BmsPath;
  std::string Title, Artist, SubTitle, SHA256, MD5;
};
}
struct BmsSearchService {
  static bool canDownload(const std::string &hash) { return hash.size()==32; }
};
struct ChartMetaRecord {
  bms_parser::ChartMeta meta;
  std::string difficultyTableLabels;
  bool unzipAll=false, courseStart=false, unavailable=false, solidArchive=false, addRecommendedGoals=false;
  std::optional<int> randomSelect;
};
enum class ChartRecordSortCriterion { Default, ClearMark, Rate };
enum class ChartRecordSortDirection { Ascending, Descending };
struct ChartMetaQuery {
  int limit=0, offset=0;
  bool scopeAllowed=true;
  ChartRecordSortCriterion sortCriterion=ChartRecordSortCriterion::Default;
  ChartRecordSortDirection sortDirection=ChartRecordSortDirection::Descending;
  int selectedLongNoteMode=1;
  bool operator==(const ChartMetaQuery &) const = default;
};
namespace i18n { std::string tr(const char *key) { return key; } }
namespace kombo { int today() { return 1; } }
namespace archive_file { void appendDebugLogLine(const char *) {} }
struct ImageView { static void dropAllCache() {} };
void SDL_Log(const char *, ...) {}
namespace main_menu_library {
// AVAILABILITY_CACHE
// IDENTITY_HELPERS
std::optional<ChartMetaRecord> findBmsUnfilteredHandoffRecord(
    const std::optional<ChartMetaRecord> &row, const std::filesystem::path &path) {
  return row && row->meta.BmsPath==path ? row : std::nullopt;
}
// SELECTION_HELPERS
ChartMetaRecord unzipAllRecord(int) { return {.unzipAll=true}; }
constexpr std::array kChartSelectorRandomFilters{0, 1, 2};
// RANDOM_RECORDS
}
struct ChartRepository {
  struct Session {
    std::vector<ChartMetaRecord> rows;
    std::array<int, 3> randomIndices{-1, -1, -1};
    int availabilityCalls=0;
    std::array<bool, 3> RandomChartMetaAvailability(const ChartMetaQuery &query, const auto &, const auto &) {
      ++availabilityCalls;
      return {query.scopeAllowed && randomIndices[0]>=0,
              query.scopeAllowed && randomIndices[1]>=0,
              query.scopeAllowed && randomIndices[2]>=0};
    }
    std::array<int, 3> RandomChartMetaIndices(const ChartMetaQuery &query, const auto &, const auto &) {
      return query.scopeAllowed ? randomIndices : std::array<int,3>{-1,-1,-1};
    }
    int CountChartMeta(const ChartMetaQuery &query) const {
      return query.scopeAllowed ? int(rows.size()) : 0;
    }
    void QueryChartMeta(const ChartMetaQuery &query, std::vector<ChartMetaRecord> &out) const {
      if (!query.scopeAllowed) return;
      for (int i=query.offset; i<int(rows.size()) && i<query.offset+query.limit; ++i)
        out.push_back(rows[i]);
    }
    int FindChartMetaIndex(const ChartMetaQuery &query, const std::filesystem::path &path) const {
      if (!query.scopeAllowed) return -1;
      for (int i=0; i<int(rows.size()); ++i)
        if (rows[i].meta.BmsPath==path) return i;
      return -1;
    }
    int FindDifficultyEntryIndex(const ChartMetaQuery &query, const std::string &hash) const {
      if (!query.scopeAllowed) return -1;
      for (int i=0; i<int(rows.size()); ++i)
        if (rows[i].meta.MD5==hash || rows[i].meta.SHA256==hash) return i;
      return -1;
    }
    std::vector<bms_parser::ChartMeta> SelectChartMetaByHash(
        const std::string &sha, const std::string &md5) const {
      for (const auto &row : rows)
        if (!row.unavailable && main_menu_library::identityMatches({sha,md5},row.meta))
          return {row.meta};
      return {};
    }
    std::optional<ChartMetaRecord> SelectChartMetaByPaths(
        const std::array<std::filesystem::path,1> &paths) const {
      for (const auto &row : rows) if (row.meta.BmsPath==paths.front()) return row;
      return std::nullopt;
    }
  };
};
struct Recycler {
  int count=0, selectedIndex=-1, itemHeight=100;
  float scrollOffset=0;
  std::function<const ChartMetaRecord &(int)> provider;
  std::function<void(const ChartMetaRecord &, int)> onSelected;
  int size() const { return count; }
  int height=300;
  int getHeight() const { return height; }
  const ChartMetaRecord &get(int i) const { return provider(i); }
  void setItemProvider(int size, decltype(provider) value) {
    count=size; provider=std::move(value); selectedIndex=-1; scrollOffset=0;
  }
  int boundSelection = -1;
  void rebindVisibleItems() { boundSelection=selectedIndex; }
};
namespace long_note_mode { int valueFromId(int mode) { return mode; } }
std::string formatGaugeTotal(const auto &, int) { return ""; }
struct MainMenuScene {
  enum class LaunchMode { Play, Practice, Autoplay };
  enum class Tab { Play, Course };
  Tab selectorTab_=Tab::Play;
  // CACHE_TYPE
  ChartListPageCache chartListCache;
  ChartMetaRecord recommendedGoalsRow_;
  main_menu_library::RandomAvailabilityCache randomAvailabilityCache;
  Recycler list;
  Recycler *recyclerView=&list;
  Recycler *folderRecyclerView=nullptr;
  std::optional<ChartRepository::Session> chartSession{std::in_place};
  std::optional<ChartMetaRecord> selectedChartRecord;
  std::optional<std::filesystem::path> temporaryChartFolder;
  struct LibraryFolderItem {
    enum class Type { AllSongs, Course, CoursesRoot, SolidArchives, DifficultyClearMark, Goals };
    Type type=Type::AllSongs;
    int courseId=0;
    std::string label, courseGroupName, key;
    bool expandable=false;
  } activeFolder;
  struct { int solidArchiveCount=0; } folderMetadataCache;
  bool assignmentAllowlistReady=true;
  std::unordered_set<std::string> expandedLibraryFolders;
  ChartMetaQuery activeQuery;
  ChartMetaQuery chartQueryForActiveFolder() const {
    auto query=activeQuery;
    query.scopeAllowed=query.scopeAllowed && assignmentAllowlistReady;
    return query;
  }
  bool clearSameFolderScope() { return false; }
  void refreshChartFilterPanel() {}
  void selectFolder(LibraryFolderItem, bool=true);
  void reloadChartListForFolderSelection() { reloadChartList(); }
  std::atomic_bool willStart=false;
  std::optional<std::filesystem::path> pendingSelectChartPath;
  struct PendingFindBmsSelectionHandoff {
    std::filesystem::path chartPath;
    main_menu_library::FindBmsChartIdentity targetIdentity;
    std::uint64_t selectionGeneration;
  };
  struct Tasks {
    std::vector<PendingFindBmsSelectionHandoff> completions;
    auto takeDownloadedIndexCompletions() { return std::exchange(completions, {}); }
  } tasks;
  std::mutex findBmsSelectionHandoffMutex;
  std::optional<PendingFindBmsSelectionHandoff> pendingFindBmsSelectionHandoff;
  std::atomic_bool tasksModalOpenRequested=false;
  int assignmentDayId=kombo::today();
  bool selectorTabActive() const { return true; }
  void showTasksModal() {}
  void reloadScoreClearRanks() {}
  void requestLibraryReload(bool);
  void applyPendingUiUpdates();
  enum class AutoSelectionPreview { Suppress, Load };
  void selectChartByPathAfterReload(const std::filesystem::path &, AutoSelectionPreview) {
    assert(false && "a stale completion must not take over a resolved selection");
  }
  int downloadRequests=0;
  void showFindBmsModal(const ChartMetaRecord &) { ++downloadRequests; }
  void openFindBmsForSelection();
  struct {
    Tasks *chartLibraryTasks=nullptr;
    std::atomic_bool chartLibraryListReloadRequested=false,
                     chartLibraryFoldersReloadRequested=false;
    struct Repository {
      unsigned revision=1;
      unsigned GetLibraryRevision() const { return revision; }
      unsigned GetRevision() const { return revision; }
    } chartRepository, scoreRepository;
  } context;
  unsigned libraryRevision=1, scoreClearRanksRevision=1;
  std::uint64_t chartSelectionGeneration=0, findBmsSelectionGenerationAtDownloadStart=0;
  struct { bool inProgress() const { return false; } } replayExportJob_;
  bool archiveUnzipInProgress() const { return false; }
  std::filesystem::path playedPath, previewPath, artworkForChart;
  bool loadChartArtworkIfAllowed(const bms_parser::ChartMeta &meta) {
    artworkForChart=meta.BmsPath;
    return true;
  }
  void requestChartPreview(const bms_parser::ChartMeta &meta, bool bypassDebounce) {
    assert(bypassDebounce && previewPath.empty());
    previewPath=meta.BmsPath;
  }
  struct Records { std::filesystem::path path;
    void showChart(const ChartMetaRecord &record) { path=record.meta.BmsPath; }
  } records;
  Records *recordsModal_=&records;
  std::vector<int> replayIrObservedRevisions;
  void setReplayButtonVisible(bool) {}
  void startChartDirect(const ChartMetaRecord &record, LaunchMode mode) {
    playedPath=record.meta.BmsPath;
    launched=mode;
  }
  LaunchMode launched=LaunchMode::Play;
  bool openedRecommendations = false;
  void openChartGoals(std::optional<ChartMetaRecord>, std::optional<int>, bool recommended) { openedRecommendations = recommended; }
  void defer(std::function<bool()> callback, int, bool) { callback(); }
  struct Details { std::filesystem::path path;
    std::string sha256;
    void setChart(const ChartMetaRecord *record, const auto &, int, const std::string &, std::optional<int>) {
      path=record ? record->meta.BmsPath : std::filesystem::path{};
      sha256=record ? record->meta.SHA256 : "";
    }
  } details;
  Details *chartDetailsView_=&details;
  struct { std::optional<int> bestFor(const auto &, int) { return {}; } } scoreBestScores;
  struct { int longNoteMode=1, ruleset=0; } profileSelections;
  struct { std::optional<int> fallbackModeFor(const auto &, int) { return {}; } } scoreClearRanks;
  struct {
    std::optional<int> clearMarkRank, scoreRank;
    struct { ChartRecordSortCriterion criterion=ChartRecordSortCriterion::Default; } sort;
  } chartRecordFilters;
  int clearRankForChart(const ChartMetaRecord &) { return 0; }
  std::optional<ChartMetaRecord> selectedRecordSnapshot() const;
  void reselectCurrentChart();
  void openReplayRecordsForSelection();
  void startSelectedChart(LaunchMode mode=LaunchMode::Play);
  void activateSelection(LaunchMode mode=LaunchMode::Play);
  void clickPlayButton() PLAY_BUTTON_CALLBACK
  void startSelectedCourse(bool) {}
  void startRandomChart(const ChartMetaRecord &, LaunchMode mode=LaunchMode::Play);
  void refreshSelectedChartDetails();
  void refreshPlayOptionButtons() {}
  void refreshLongNoteModeButtons() {}
  void refreshAssistOptionButtons() {}
  bool downloadVisible=false, playable=false;
  void refreshRankingsButton() {}
  void refreshReplayAvailability(const ChartMetaRecord *) {}
  void setPlayableChartActionsVisible(bool visible, bool=true) { playable=visible; }
  void setUnzipButtonVisible(bool) {}
  void refreshUnzipButtonForSelection(const ChartMetaRecord *) {}
  void setFindBmsButtonVisible(bool visible) { downloadVisible=visible; }
  void refreshStartButtonForActiveFolder() {}
  void refreshSelectedChartActionState();
  void refreshChartListActions(int) {}
  void reloadFolderItems(bool) { assignmentAllowlistReady=false; }
  void refreshLongNoteModeClearRankViews();
  void prepareAssignmentChartQuery() { assignmentAllowlistReady=true; }
  void reloadChartList(bool preserveViewState=false);
  int restoreMissingChartSelection(const ChartMetaQuery &, ChartMetaRecord &);
};
// PRODUCTION_METHODS
void checkDownloadReload() {
  enum class Move { None, ToPlayable, ToMissing, AwayAndBack, ScrolledAway,
                    RebuiltList, BeforeLayout, FilteredOut, Untracked };
  for (auto move : {Move::None, Move::ToPlayable, Move::ToMissing, Move::AwayAndBack,
                    Move::ScrolledAway, Move::RebuiltList, Move::BeforeLayout,
                    Move::FilteredOut, Move::Untracked}) {
    MainMenuScene scene;
    auto &rows=scene.chartSession->rows;
    constexpr int available=148; // Cross a page boundary on installation.
    for (int i=0; i<available; ++i) {
      ChartMetaRecord song;
      song.meta.BmsPath=std::to_string(i)+".bms";
      rows.push_back(song);
    }
    ChartMetaRecord target;
    target.meta.Title="Missing";
    target.meta.MD5=std::string(32, 'a');
    target.unavailable=true;
    auto other=target;
    other.meta.MD5=std::string(32, 'b');
    rows.push_back(other);
    rows.push_back(target);
    scene.reloadChartList();
    scene.list.onSelected=[&](const ChartMetaRecord &record, int) {
      scene.chartSelectionGeneration=main_menu_library::chartSelectionGenerationAfter(
          scene.chartSelectionGeneration, scene.selectedChartRecord, record);
      scene.selectedChartRecord=record;
      scene.loadChartArtworkIfAllowed(record.meta);
      scene.refreshSelectedChartActionState();
    };
    const auto select=[&](int index) {
      scene.list.selectedIndex=index;
      scene.list.onSelected(scene.list.get(index),index);
    };
    scene.list.scrollOffset=(available-1)*scene.list.itemHeight;
    select(available+1);
    assert(scene.downloadVisible && !scene.playable);
    scene.openFindBmsForSelection();
    assert(scene.downloadRequests==1);
    if (move!=Move::Untracked)
      scene.findBmsSelectionGenerationAtDownloadStart=scene.chartSelectionGeneration;
    // The transfer finished. A manual selection can still arrive before the
    // queued library refresh, including a move to another pathless row.
    scene.requestLibraryReload(true);
    if (move==Move::ToPlayable) select(available-1);
    if (move==Move::ToMissing || move==Move::AwayAndBack) select(available);
    if (move==Move::AwayAndBack) select(available+1);
    if (move==Move::ScrolledAway) {
      scene.list.scrollOffset=650;
      // Populate the visible page, as the real recycler does while scrolling.
      assert(scene.list.get(6).meta.BmsPath=="6.bms");
    }
    if (move==Move::RebuiltList) {
      // A sort rebuilds the provider without changing the selected song.
      scene.activeQuery.sortCriterion=ChartRecordSortCriterion::Rate;
      scene.reloadChartList();
      assert(scene.list.selectedIndex==-1 && scene.selectedChartRecord->unavailable);
    }
    if (move==Move::BeforeLayout) {
      // Even when the scroll offset falls inside the row, a collapsed
      // viewport cannot show that row or provide a center for scrolling.
      scene.list.height=0;
      scene.list.scrollOffset=(available+1)*scene.list.itemHeight+5;
    }
    scene.list.onSelected=[](const auto &, int) {
      assert(false && "finishing a download must not synthesize a row selection");
    };
    if (move!=Move::ScrolledAway && move!=Move::BeforeLayout) scene.chartListCache.releasePages();
    rows.pop_back();
    target.meta.BmsPath="installed.bms";
    target.meta.Title="Installed";
    target.meta.SHA256=std::string(64,'c');
    target.unavailable=false;
    rows.insert(rows.begin()+2,target);
    if (move==Move::FilteredOut) scene.activeQuery.scopeAllowed=false;
    scene.chartSession->randomIndices={0,0,-1};
    ++scene.context.chartRepository.revision;
    if (move==Move::None) {
      // A tap can be dispatched before the next frame consumes the refresh.
      scene.openFindBmsForSelection();
      assert(scene.downloadRequests==1 && "do not request an already indexed chart");
    }
    scene.context.chartLibraryTasks=&scene.tasks;
    const MainMenuScene::PendingFindBmsSelectionHandoff completion{
        target.meta.BmsPath,{{},target.meta.MD5},scene.findBmsSelectionGenerationAtDownloadStart};
    if (move==Move::FilteredOut || move==Move::ToPlayable)
      scene.tasks.completions.push_back(completion);
    scene.applyPendingUiUpdates();
    if (move==Move::ToPlayable) {
      assert(scene.list.selectedIndex==available+2 && scene.details.path=="147.bms");
      assert(scene.artworkForChart=="147.bms");
      assert(!scene.downloadVisible && scene.playable && scene.previewPath.empty());
    } else if (move==Move::ToMissing) {
      assert(scene.list.selectedIndex==available+3 && scene.selectedChartRecord->meta.MD5==other.meta.MD5);
      assert(scene.artworkForChart.empty());
      assert(scene.downloadVisible && !scene.playable && scene.previewPath.empty());
    } else {
      const int expectedIndex=move==Move::FilteredOut ? -1 : 4;
      assert(scene.list.selectedIndex==expectedIndex && scene.list.boundSelection==expectedIndex);
      assert(scene.selectedChartRecord->meta.Title=="Installed");
      assert(scene.details.path=="installed.bms" && !scene.downloadVisible && scene.playable);
      assert(scene.artworkForChart=="installed.bms");
      if (move==Move::AwayAndBack || move==Move::Untracked) {
        assert(scene.previewPath.empty());
      } else {
        assert(scene.previewPath=="installed.bms" && "unchanged selection must preview without another tap");
      }
      if (move==Move::None) {
        assert(scene.list.scrollOffset==300);
      } else if (move==Move::FilteredOut) {
        assert(scene.list.size()==0 && !scene.activeQuery.scopeAllowed);
      } else if (move==Move::ScrolledAway) {
        assert(scene.list.scrollOffset==950 && scene.list.get(9).meta.BmsPath=="6.bms");
      } else if (move==Move::BeforeLayout) {
        assert(scene.list.scrollOffset==(available+1)*scene.list.itemHeight+5);
      } else if (move==Move::RebuiltList) {
        assert(scene.list.get(int(scene.list.scrollOffset / scene.list.itemHeight)).meta.BmsPath=="0.bms");
      } else {
        assert(scene.list.scrollOffset==(available+1)*scene.list.itemHeight);
      }
      scene.clickPlayButton();
      assert(scene.playedPath=="installed.bms");
    }
    scene.previewPath.clear();
    scene.tasks.completions.push_back(completion);
    scene.requestLibraryReload(true);
    scene.applyPendingUiUpdates();
    assert(scene.previewPath.empty() && "another refresh must not restart the preview");
  }
}
int main() {
  checkDownloadReload();
  {
    MainMenuScene scene;
    ChartMetaRecord selected;
    selected.meta.BmsPath = "same.bms";
    selected.meta.Title = "Old";
    selected.meta.SHA256 = std::string(64, 'a');
    scene.chartSession->rows = {selected};
    scene.reloadChartList();
    scene.list.selectedIndex = 0;
    scene.selectedChartRecord = selected;
    auto &replacement = scene.chartSession->rows[0];
    replacement.meta.Title = "New";
    replacement.meta.SHA256 = std::string(64, 'b');
    scene.requestLibraryReload(true);
    scene.applyPendingUiUpdates();
    assert(scene.list.selectedIndex == 0 && scene.list.scrollOffset == 0);
    assert(scene.list.get(0).meta.Title == "New");
    assert(scene.selectedRecordSnapshot()->meta.SHA256 == replacement.meta.SHA256);
    assert(scene.details.sha256 == replacement.meta.SHA256);
    assert(scene.previewPath.empty());
  }
  {
    MainMenuScene scene;
    scene.activeFolder.type = MainMenuScene::LibraryFolderItem::Type::Goals;
    scene.chartSession->rows = {{{"goal1.bms"}}, {{"goal2.bms"}}};
    scene.reloadChartList();
    assert(scene.list.size() == 3 && scene.list.get(2).addRecommendedGoals);
    assert(scene.list.get(1).meta.BmsPath == "goal2.bms");
    scene.list.selectedIndex = 2;
    scene.startSelectedChart();
    assert(scene.openedRecommendations);
    scene.chartSession->rows.clear();
    scene.reloadChartList();
    assert(scene.list.size() == 1 && scene.list.get(0).addRecommendedGoals);
    scene.activeFolder.type = MainMenuScene::LibraryFolderItem::Type::AllSongs;
    scene.reloadChartList();
    assert(scene.list.size() == 0);
  }
  {
    MainMenuScene scene;
    scene.chartSession->rows = {{{"eligible.bms"}}};
    scene.chartSession->randomIndices = {0, -1, -1};
    scene.activeFolder.key = "container:assignments";
    scene.activeFolder.expandable = true;
    scene.reloadChartList();
    scene.selectFolder(scene.activeFolder); // Expansion-only reload must retain a usable query.
    scene.startRandomChart(scene.list.get(0));
    assert(scene.playedPath == "eligible.bms");
  }

  {
    MainMenuScene scene;
    scene.chartSession->rows = {{{"first.bms"}}, {{"second.bms"}}};
    scene.chartSession->randomIndices = {0, 0, 1};
    scene.reloadChartList();
    assert(scene.list.size()==5 && "three random rows precede the scoped charts");
    assert(scene.chartSession->availabilityCalls==1);
    scene.activeQuery.sortCriterion=ChartRecordSortCriterion::Rate;
    scene.reloadChartList();
    assert(scene.chartSession->availabilityCalls==1 && "sort-only reload reuses availability");
    scene.assignmentAllowlistReady=false;
    scene.reloadChartList();
    assert(scene.assignmentAllowlistReady && "reload prepares the assignment query before use");
    assert(scene.list.size()==5 && scene.chartSession->availabilityCalls==1);
    scene.activeQuery.scopeAllowed=false; // A prepared, empty assignment allowlist changes membership.
    scene.reloadChartList();
    assert(scene.list.size()==0 && scene.chartSession->availabilityCalls==2);
    scene.activeQuery.scopeAllowed=true;
    scene.reloadChartList();
    assert(scene.list.size()==5 && scene.chartSession->availabilityCalls==3);
    for (int i=0; i<3; ++i) assert(scene.list.get(i).randomSelect==i);
    assert(scene.list.get(3).meta.BmsPath=="first.bms");
    for (int i=0; i<3; ++i) {
      scene.list.selectedIndex=i;
      scene.selectedChartRecord=scene.list.get(i);
      scene.clickPlayButton();
      assert(scene.playedPath==(i==2 ? "second.bms" : "first.bms"));
      assert(scene.list.selectedIndex==i && scene.selectedChartRecord->randomSelect==i);
    }
    scene.playedPath.clear();
    scene.list.selectedIndex=1;
    scene.selectedChartRecord=scene.list.get(1);
    scene.context.chartRepository.revision=2;
    scene.chartSession->rows[0].meta.BmsPath="updated.bms";
    scene.clickPlayButton();
    assert(scene.playedPath.empty() && "do not use stale library or score caches");
    scene.libraryRevision=2;
    scene.context.scoreRepository.revision=2;
    scene.clickPlayButton();
    assert(scene.playedPath.empty());
    scene.scoreClearRanksRevision=2;
    scene.clickPlayButton();
    assert(scene.playedPath=="updated.bms" && scene.previewPath.empty());
    assert(scene.list.selectedIndex==1 && scene.selectedChartRecord->randomSelect==1);
    scene.reloadChartList();
    assert(scene.list.boundSelection==1 && scene.list.get(1).randomSelect==1);
    scene.chartListCache.releasePages();
    scene.reloadChartList(true);
    assert(scene.list.selectedIndex==1 && scene.selectedChartRecord->randomSelect==1);
    scene.chartSession->randomIndices={0, -1, 1};
    ++scene.activeQuery.selectedLongNoteMode;
    scene.refreshLongNoteModeClearRankViews();
    assert(!scene.selectedChartRecord && scene.list.selectedIndex==-1);
    assert(scene.list.size()==4 && scene.list.get(1).randomSelect==2);
    scene.chartSession->randomIndices={0, 0, 1};
    ++scene.scoreClearRanksRevision;
    scene.refreshLongNoteModeClearRankViews();
    assert(scene.list.size()==5 && scene.list.get(1).randomSelect==1);
  }
  for (bool releasePages : {true, false}) {
    for (bool selectionWasVisible : {false, true}) {
      MainMenuScene scene;
      for (int i=0; i<20; ++i) {
        ChartMetaRecord chart;
        chart.meta.BmsPath=std::to_string(i)+".bms";
        scene.chartSession->rows.push_back(chart);
      }
      scene.reloadChartList();
      scene.list.selectedIndex=2;
      scene.selectedChartRecord=scene.list.get(2);
      scene.list.scrollOffset=selectionWasVisible ? 150.0F : 1500.0F;
      // MainMenuScene::onPause drops pages before gameplay writes a new score.
      if (releasePages) scene.chartListCache.releasePages();
      auto &rows=scene.chartSession->rows;
      const auto played=rows[2];
      rows.erase(rows.begin()+2);
      rows.insert(rows.begin()+12, played);
      scene.reloadChartList(true);
      assert(scene.list.selectedIndex==12 &&
             "a score reorder must retain the played chart, not its old row index");
      assert(scene.list.get(scene.list.selectedIndex).meta.BmsPath=="2.bms");
      assert(scene.list.scrollOffset==(selectionWasVisible ? 1150.0F : 1500.0F) &&
             "visible selection follows its new row; offscreen selection does not steal scroll");
      rows[12].meta.Title="Updated chart metadata";
      scene.chartListCache.releasePages();
      scene.list.onSelected=[&](const ChartMetaRecord &record, int) {
        scene.selectedChartRecord=record;
      };
      scene.reselectCurrentChart();
      assert(scene.selectedChartRecord->meta.Title=="Updated chart metadata" &&
             "a matching visible row refreshes retained metadata after library changes");
    }
  }
  for (bool emptyList : {false, true}) {
    MainMenuScene scene;
    ChartMetaRecord played, other;
    played.meta.BmsPath="played.bms";
    other.meta.BmsPath="other.bms";
    scene.chartSession->rows={played, other};
    scene.reloadChartList();
    scene.list.selectedIndex=0;
    scene.selectedChartRecord=played;
    scene.list.onSelected=[&](const ChartMetaRecord &record, int) {
      scene.previewPath=record.meta.BmsPath;
      scene.selectedChartRecord=record;
    };
    scene.chartListCache.releasePages();
    // The updated clear/score rank removes the played chart from this query.
    scene.chartSession->rows=emptyList ? std::vector<ChartMetaRecord>{}
                                       : std::vector<ChartMetaRecord>{other};
    scene.reloadChartList(true);
    assert(scene.list.selectedIndex==-1);
    scene.refreshSelectedChartDetails();
    assert(scene.details.path=="played.bms" && "filtered-out selection keeps its details");
    scene.reselectCurrentChart();
    assert(scene.previewPath=="played.bms" && "resume restores the retained chart preview");
    scene.openReplayRecordsForSelection();
    assert(scene.records.path=="played.bms" && "Records targets the retained chart outside the filter");
    scene.clickPlayButton();
    assert(scene.playedPath=="played.bms" && "Play targets the retained chart outside the filter");
  }
}
