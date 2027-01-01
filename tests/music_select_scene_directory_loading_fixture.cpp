#include "REPOSITORY_ROOT/src/music_select/MusicSelectDirectoryRequest.h"
#include "REPOSITORY_ROOT/src/music_select/MusicSelectExternalActions.h"
#include "REPOSITORY_ROOT/src/goals/FolderGoal.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

void expect(bool condition, const char *message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}

void SDL_Log(const char *, ...) {}

namespace long_note_mode {
int valueFromId(const std::string &id) { return id=="CN" ? 2 : id=="HCN" ? 3 : 1; }
std::string idFromValue(int value) { return value==2 ? "CN" : value==3 ? "HCN" : "LN"; }
}
path_t utf8_to_path_t(const std::string &path) { return std::filesystem::path(path).native(); }
namespace chart_storage_identity {
void ToAbsolutePath(std::filesystem::path &path) { path=std::filesystem::absolute(path); }
}

namespace skin {
enum class MusicSelectSkinActionKind { Event };
struct MusicSelectSkinAction {
  MusicSelectSkinActionKind kind;
  struct { int value; } selector;
  std::array<int, 2> arguments;
};
struct MusicSelectSkinPointerResult {
  std::optional<int> focusedStringWriter;
  bool closeDirectory = false;
  std::optional<std::size_t> selectIndex;
};
}

MusicSelectBar folder(std::string id, std::string title) {
  return {.id = {std::move(id)},
          .kind = skin::MusicSelectBarKind::Folder,
          .title = std::move(title),
          .childrenLoaded = false};
}

MusicSelectProjection rootProjection() {
  MusicSelectProjection projection;
  projection.bars = {folder("folder:a", "A"), folder("folder:b", "B")};
  projection.root = {{"folder:a"}, {"folder:b"}};
  return projection;
}

MusicSelectBar song() {
  MusicSelectBar result{.id = {"song:loaded"},
                         .kind = skin::MusicSelectBarKind::Song,
                         .title = "Loaded song",
                         .chart = ChartMetaRecord{}};
  result.chart->meta.BmsPath = "/songs/loaded.bms";
  result.presentation.exists = true;
  return result;
}

struct MusicSelectRepositoryMetadata {
  struct Table { struct Info { int id; std::string sourceUrl; } info; };
  std::vector<Table> tables;
};

struct GoalSession {
  std::vector<ChartMetaRecord> records;
  void QueryChartMeta(const ChartMetaQuery &query, std::vector<ChartMetaRecord> &result) {
    expect(query.limit==1 && query.rawSongData && query.allowedSha256 &&
               *query.allowedSha256==std::vector<std::string>{std::string(64,'a')},
           "restoring a goal uses a bounded hash metadata query");
    result=records;
  }
};

struct FixtureRepository {
  int normalLoads = 0;
  int autoplayLoads = 0;
  bool emptyAutoplay = false;
  bool failNormal = false;
  bool pagedPhysical = false;
  std::map<std::string, std::vector<MusicSelectBar>> directoryChildren;
  std::string songTitle = "Loaded song";
  int loadedMode = 0;
};

struct FailedRows : MusicSelectRowProvider {
  MusicSelectBar unavailable{.id = {"unavailable:0"}};
  std::string error = "transient middle page failure";
  std::shared_ptr<MusicSelectRowProvider> clone() const override {
    return std::make_shared<FailedRows>(*this);
  }
  std::size_t size() const noexcept override { return 1; }
  const MusicSelectBar &at(std::size_t) const override { return unavailable; }
  std::optional<std::size_t> indexOf(const MusicSelectBarId &) const override {
    return std::nullopt;
  }
  std::pair<std::string, std::string> configure(
      const std::string &, const std::string &, const std::string &) override {
    return {"ALL", "ALL"};
  }
  const std::string &diagnostic() const noexcept { return error; }
};

struct PagedRows : MusicSelectRowProvider {
  MusicSelectBar row=song();
  std::string error;
  std::shared_ptr<MusicSelectRowProvider> clone() const override { return std::make_shared<PagedRows>(*this); }
  std::size_t size() const noexcept override { return 1; }
  const MusicSelectBar &at(std::size_t) const override { return row; }
  std::optional<std::size_t> indexOf(const MusicSelectBarId &id) const override {
    return id==row.id ? std::optional<std::size_t>{0} : std::nullopt;
  }
  std::pair<std::string,std::string> configure(const std::string &,const std::string &,const std::string &) override {
    return {"ALL","ALL"};
  }
  const std::string &diagnostic() const noexcept override { return error; }
};

class MusicSelectDirectoryLoader {
public:
  struct Content {
    std::vector<MusicSelectBar> children;
    std::shared_ptr<MusicSelectRowProvider> provider;
  };
  struct Result {
    MusicSelectBarId id;
    std::uint64_t generation = 0;
    Content content;
    std::string error;
  };
  using Processor = std::function<Content(std::stop_token)>;

  std::uint64_t request(MusicSelectBarId id, Processor process) {
    ++requests;
    pending_ = Pending{std::move(id), ++generation_, std::move(process)};
    results_.clear();
    return generation_;
  }

  void cancel() {
    ++generation_;
    pending_.reset();
    results_.clear();
  }

  std::vector<Result> takeResults() { return std::exchange(results_, {}); }

  void completePending() {
    expect(pending_.has_value(), "fixture requires a pending asynchronous request");
    const auto pending = std::exchange(pending_, std::nullopt);
    try {
      results_.push_back({pending->id, pending->generation, pending->process({}), {}});
    } catch (const std::exception &error) {
      results_.push_back({pending->id, pending->generation, {}, error.what()});
    }
  }

  int requests = 0;

private:
  struct Pending {
    MusicSelectBarId id;
    std::uint64_t generation;
    Processor process;
  };
  std::uint64_t generation_ = 0;
  std::optional<Pending> pending_;
  std::vector<Result> results_;
};

MusicSelectDirectoryLoader::Content loadMusicSelectPhysicalDirectory(
    FixtureRepository &repository, const MusicSelectRepositoryMetadata &,
    const MusicSelectBar &directory, int, int, const std::filesystem::path &,
    const MusicSelectBarManagerConfig &, int mode, std::stop_token = {}) {
  ++repository.normalLoads;
  repository.loadedMode = mode;
  if (repository.failNormal) throw std::runtime_error("retry failed");
  if (repository.pagedPhysical) return {.provider=std::make_shared<PagedRows>()};
  if (const auto found=repository.directoryChildren.find(directory.id.value);
      found!=repository.directoryChildren.end()) return {.children=found->second};
  auto child=song(); child.title=repository.songTitle;
  return {.children = {child}};
}

MusicSelectDirectoryLoader::Content loadMusicSelectPhysicalDirectoryAutoplay(
    FixtureRepository &repository, const MusicSelectBar &, int, std::stop_token) {
  ++repository.autoplayLoads;
  if (repository.emptyAutoplay) return {};
  return {.children = {song()}};
}

struct SystemSound {
  void playFolderOpen() {}
  void playFolderClose() {}
};

struct FixturePreview {
  void reset() {}
  void silence() {}
  void resumeDefaultBgm() {}
};

struct FixtureUnzipModal {
  bool visible = false;
  void cancelAndWait() { visible = false; }
  bool isVisible() const { return visible; }
};

struct MusicSelectScene {
  struct Overlay {
    Overlay *skin() { return nullptr; }
    void backgroundChanged(bool) {}
  } *decideOverlay_ = nullptr;
  struct RevealMenu {
    void dismiss() {}
    void setViewportSize(int, int) {}
    bool isOpen() const { return false; }
  };
  std::unique_ptr<RevealMenu> revealContextMenu_;

  struct { bool active() const { return false; } } recordsTask_;
  struct { bool inProgress() const { return false; } } recordsExportJob_;
  struct Context {
    std::atomic_bool appInBackground = false;
    std::atomic_bool storageMaintenanceActive = false;
    FixtureRepository chartRepository;
    struct Profiles { struct Profile { std::string id = "one"; } current; const Profile &activeProfile() const { return current; } } profileManager;
    struct Replay {
      std::filesystem::path GetResolvedProfileRoot() const { return "/profile"; }
    } replayRepository;
    struct Settings {
      std::string skinModeFilterName = "ALL";
      std::string skinDifficultyFilterName = "ALL";
      std::string skinSortId = "TITLE";
      std::string selectedLnMode = "LN";
    } settings;
    bool saveSettings() { return true; }
  } context;

  MusicSelectBarManager bars_{rootProjection()};
  std::optional<MusicSelectProjection> reloadProjection;
  std::optional<GoalSession> chartSession_=GoalSession{};
  bool launching_ = false;
  bool failed_ = false;
  bool sceneActive_ = true;
  std::unique_ptr<FixtureUnzipModal> archiveUnzipModal_;
  std::vector<std::filesystem::path> unzippedArchives;
  int unzipAllPrompts = 0;
  bool selectorInputBlocked() const {
    return launching_ || (archiveUnzipModal_ && archiveUnzipModal_->isVisible());
  }
  void startArchiveUnzip(const ChartMetaRecord &record) {
    if (record.unzipAll) {
      ++unzipAllPrompts;
      return;
    }
    unzippedArchives.push_back(record.meta.BmsPath);
  }
  FixturePreview previewController_;
  FixturePreview *previewAudio_ = nullptr;
  int scoreCache_ = 0;
  int clearRankCache_ = 0;
  std::uint64_t libraryRevision_ = 20;
  std::uint64_t scoreRevision_ = 30;
  std::shared_ptr<MusicSelectRepositoryMetadata> repositoryMetadata_ =
      std::make_shared<MusicSelectRepositoryMetadata>();
  std::unique_ptr<MusicSelectDirectoryLoader> directoryLoader_;
  std::optional<MusicSelectDirectoryRequest> directoryRequest_;
  std::vector<MusicSelectBarId> restoreDirectories_;
  std::vector<MusicSelectBar> restoreDirectoryBars_;
  std::optional<MusicSelectBarId> restoreSelection_;
  SystemSound *systemSound_ = nullptr;
  i18n::Text directoryStatusMessage_;
  std::vector<MusicSelectBar> launchedPlaylists;

  std::function<bool()> deferredGoal;
  bool openedRecommendations = false;
  void defer(std::function<bool()> action, int, bool) { deferredGoal = std::move(action); }
  void openChartGoals(std::optional<ChartMetaRecord>, bool recommendations) { openedRecommendations = recommendations; }
  void requestDirectoryLoad(const MusicSelectBar &, bool autoplay = false);
  void openSelected();
  void applyDirectoryLoads();
  void cancelBrowsingPreload() {}
  void suspendDirectoryLoad();
  void cancelDirectoryLoad();
  void continueDirectoryRestore();
  void onApplicationBackgroundChanged(bool background);
  bool openDirectory(const MusicSelectBar &);
  void launchSelectedDirectoryAutoplay();
  void launchDirectoryAutoplay(const MusicSelectBar &);
  void applySkinPointerResult(const skin::MusicSelectSkinPointerResult &,
                              MusicSelectPointerOrigin);

  void showDirectoryStatus(i18n::Text message) {
    directoryStatusMessage_ = std::move(message);
  }
  void executeEvent(const skin::MusicSelectSkinAction &) {}
  void syncResolvedFilters() {}
  void configureSoundServices() {}
  void beginSkinTextEditing(int) {}
  int downloadPrompts = 0;
  void openDownload() { ++downloadPrompts; }
  void launchSelected(bool autoplay = false, bool practice = false);
  bool openSameFolder(bool) { return false; }
  bool restoreGoalDirectory(const MusicSelectBar &);
  void applyFolderGoalSelection(const folder_goals::Source &, int);
  void applyGoalSelection(const ChartMetaRecord &record, int mode) {
    expect(mode==0, "restoration preserves the current LN setting");
    auto directory=folder("personal-goal:"+record.meta.SHA256, "Personal goals");
    directory.kind=skin::MusicSelectBarKind::SameFolder;
    auto child=song(); child.chart=record; directory.children={child.id};
    bars_.openTransient(std::move(directory),{child});
  }
  bool loadDirectoryChildren(const MusicSelectBar &directory) {
    if (directory.kind==skin::MusicSelectBarKind::Table) {
      auto level=folder("hash:table:7:1", "Level 1");
      level.kind=skin::MusicSelectBarKind::Hash; level.tableId=7; level.tableLevel="1";
      return bars_.installChildren(directory.id,{level});
    }
    if (directory.kind==skin::MusicSelectBarKind::Hash) {
      auto child=song();
      const auto mode=long_note_mode::valueFromId(context.settings.selectedLnMode);
      child.score=ScoreBestSnapshot{.score=mode*100,.clearType=mode==1 ? 200 : 300};
      child.replayExists[0]=mode==2;
      return bars_.installChildren(directory.id,{child});
    }
    return bars_.installChildren(directory.id, {song()});
  }
  void launchCourse(const MusicSelectBar &playlist, bool autoplay) {
    expect(autoplay, "directory completion must request autoplay");
    launchedPlaylists.push_back(playlist);
  }
  void closeDirectory();
  void selectedBarMoved() {
    const auto snapshot = bars_.readView();
    SELECTED_MOVE_GUARD
  }
  void reloadLibrary(bool preserveDirectory) {
    RELOAD_CAPTURE
    bars_.refresh(reloadProjection.value_or(rootProjection()));
    RELOAD_RESTORE
  }
};

SCENE_METHODS

void testMissingChartActivationOffersDownload() {
  MusicSelectScene scene;
  auto missing = song();
  missing.chart->unavailable = true;
  missing.presentation.exists = false;
  missing.chart->meta.BmsPath.clear();
  scene.bars_.refresh({.bars = {missing}, .root = {missing.id}});
  scene.selectedBarMoved();
  expect(scene.downloadPrompts == 0, "browsing a missing chart does not prompt");
  scene.launchSelected();
  expect(scene.downloadPrompts == 1, "activating a missing chart opens confirmation");
}

void testArchiveConfirmation() {
  MusicSelectScene scene;
  auto first = song();
  first.id = {"archive:first"};
  first.kind = skin::MusicSelectBarKind::Executable;
  first.chart->solidArchive = true;
  first.chart->meta.BmsPath = "/songs/first.7z";
  auto second = first;
  second.id = {"archive:second"};
  second.chart->meta.BmsPath = "/songs/second.7z";
  scene.bars_.refresh({.bars = {first, second}, .root = {first.id, second.id}});
  scene.bars_.select(second.id);
  scene.selectedBarMoved();
  expect(scene.unzippedArchives.empty(), "highlighting an archive must not unzip it");
  scene.bars_.select(first.id);
  scene.applySkinPointerResult({.selectIndex = 1}, MusicSelectPointerOrigin::Mouse);
  expect(scene.unzippedArchives == std::vector<std::filesystem::path>{second.chart->meta.BmsPath},
         "pointer confirmation must unzip the clicked archive instead of centered archive");
  scene.unzippedArchives.clear();
  scene.launchSelected(true, false);
  scene.launchSelected(false, true);
  expect(scene.unzippedArchives.empty(), "autoplay and practice must not extract archives");
  scene.openSelected();
  expect(scene.unzippedArchives.size() == 1, "keyboard confirmation must unzip selected archive");
  scene.archiveUnzipModal_ = std::make_unique<FixtureUnzipModal>();
  scene.archiveUnzipModal_->visible = true;
  scene.launchSelected();
  expect(scene.unzippedArchives.size() == 1, "visible modal must block duplicate confirmation");
  scene.archiveUnzipModal_->visible = false;
  scene.unzippedArchives.clear();
  scene.bars_.select(first.id);
  scene.applySkinPointerResult({.selectIndex = 1}, MusicSelectPointerOrigin::Touch);
  expect(scene.unzippedArchives == std::vector<std::filesystem::path>{second.chart->meta.BmsPath},
         "touch confirmation must target the touched archive");
  scene.unzippedArchives.clear();
  second.chart->unavailable = true;
  scene.bars_.refresh({.bars = {first, second}, .root = {first.id, second.id}});
  scene.bars_.select(first.id);
  scene.applySkinPointerResult({.selectIndex = 1}, MusicSelectPointerOrigin::Mouse);
  expect(scene.unzippedArchives.empty(), "unavailable clicked archive must not unzip the centered archive");
}

void testSolidArchiveDirectory() {
  MusicSelectScene scene;
  auto directory = folder("container:solid-archives", "Solid Archives (2)");
  directory.kind = skin::MusicSelectBarKind::Container;
  scene.bars_.refresh({.bars = {directory}, .root = {directory.id}});
  scene.launchSelectedDirectoryAutoplay();
  expect(!scene.directoryRequest_ && scene.launchedPlaylists.empty(),
         "archive pseudo-folder cannot be autoplayed");
  scene.openSelected();
  expect(scene.directoryRequest_ && scene.context.chartRepository.normalLoads == 0,
         "pseudo-folder must load archive rows asynchronously");
  scene.cancelDirectoryLoad();
  scene.restoreDirectories_ = {directory.id};
  scene.continueDirectoryRestore();
  expect(scene.directoryRequest_.has_value(), "pseudo-folder restoration must also load asynchronously");
}

void testUnzipAllConfirmation() {
  MusicSelectScene scene;
  const MusicSelectBar action{
      .id = {"action:unzip-all-archives"},
      .kind = skin::MusicSelectBarKind::Executable,
      .title = "Unzip All (2)",
      .sortable = false};
  const auto ordinary = song();
  scene.bars_.refresh({.bars = {ordinary, action}, .root = {ordinary.id, action.id}});
  scene.bars_.select(action.id);
  scene.selectedBarMoved();
  expect(scene.unzipAllPrompts == 0, "highlighting unzip-all must not open a prompt");
  scene.launchSelected(true, false);
  scene.launchSelected(false, true);
  expect(scene.unzipAllPrompts == 0, "autoplay/practice must not start unzip-all");
  scene.bars_.select(ordinary.id);
  scene.applySkinPointerResult({.selectIndex = 1}, MusicSelectPointerOrigin::Mouse);
  expect(scene.unzipAllPrompts == 1 && scene.unzippedArchives.empty(),
         "clicked unzip-all opens the batch prompt instead of activating centered song");
  scene.bars_.select(ordinary.id);
  scene.applySkinPointerResult({.selectIndex = 1}, MusicSelectPointerOrigin::Touch);
  expect(scene.unzipAllPrompts == 2, "touch confirmation opens unzip-all prompt");
  scene.openSelected();
  expect(scene.unzipAllPrompts == 3, "keyboard confirmation opens unzip-all prompt");
  scene.archiveUnzipModal_ = std::make_unique<FixtureUnzipModal>();
  scene.archiveUnzipModal_->visible = true;
  scene.launchSelected();
  expect(scene.unzipAllPrompts == 3, "existing modal blocks another unzip-all prompt");
}

void testFailedPageRecovery() {
  MusicSelectScene scene;
  const auto directory = scene.bars_.readView().rowAt(0);
  auto failed = std::make_shared<FailedRows>();
  failed->error += std::string(91, '-') + "진단{detail}";
  expect(scene.bars_.installRowProvider(directory.id, failed) &&
             scene.bars_.open(directory.id), "fixture opens failed provider");
  const auto retained = scene.bars_.songListFrame();
  for (int frame = 0; frame < 100; ++frame) scene.applyDirectoryLoads();
  expect(scene.directoryStatusMessage_.resolve().find("retry") != std::string::npos &&
             !scene.directoryLoader_, "page diagnosis is visible without automatic retry storms");
  i18n::setLanguage(i18n::Language::Japanese);
  const auto translated = scene.directoryStatusMessage_.resolve();
  expect(translated.starts_with("譜面") && translated.ends_with(failed->error) &&
             !scene.directoryLoader_,
         "language switches preserve the complete raw page diagnostic and pending work");
  scene.applySkinPointerResult({.selectIndex = 0}, MusicSelectPointerOrigin::Mouse);
  expect(scene.directoryRequest_ && scene.directoryLoader_->requests == 1,
         "activating unavailable row requests fresh asynchronous snapshot");
  i18n::setLanguage(i18n::Language::Korean);
  expect(scene.directoryStatusMessage_.resolve() == "폴더 여는 중 · " + directory.title &&
             scene.directoryLoader_->requests == 1, "the loading hint changes without a new request");
  scene.openSelected();
  expect(scene.directoryLoader_->requests == 1, "pending explicit retries coalesce");
  scene.context.chartRepository.failNormal = true;
  scene.directoryLoader_->completePending();
  scene.applyDirectoryLoads();
  for (int frame = 0; frame < 100; ++frame) scene.applyDirectoryLoads();
  expect(scene.directoryLoader_->requests == 1 && !scene.directoryStatusMessage_.empty(),
         "repeated storage failure waits for another explicit retry");
  expect(scene.directoryStatusMessage_.resolve().starts_with("폴더"), "folder failure is translated");
  i18n::setLanguage(i18n::Language::English);
  expect(scene.directoryStatusMessage_.resolve().find("retry") != std::string::npos &&
             scene.directoryLoader_->requests == 1, "the retry message retains its language binding");
  scene.openSelected();
  scene.closeDirectory();
  expect(!scene.directoryRequest_ && scene.bars_.readView().rowProvider == failed,
         "back cancels reload without replacing the retained failed view");
  scene.openSelected();
  ++scene.libraryRevision_;
  scene.directoryLoader_->completePending();
  scene.applyDirectoryLoads();
  expect(scene.bars_.readView().rowProvider == failed,
         "stale-revision retry completion cannot replace visible rows");
  scene.context.chartRepository.failNormal = false;
  scene.openSelected();
  scene.directoryLoader_->completePending();
  scene.applyDirectoryLoads();
  const auto recovered = scene.bars_.readView();
  expect(recovered.directory == std::vector<MusicSelectBarId>{directory.id} &&
             recovered.rowAt(0).chart && scene.directoryStatusMessage_.empty(),
         "retry publishes fresh rows without duplicating the directory stack");
  expect(!retained.at(0).exists && retained.rowProvider == failed,
         "retained frame keeps original failed provider after replacement");
  expect(scene.bars_.installRowProvider(directory.id, failed), "restore failed provider");
  scene.closeDirectory();
  const auto root = scene.bars_.readView();
  expect(!root.rowAt(root.selectedIndex).childrenLoaded,
         "leaving failed provider invalidates cached directory content");
  expect(scene.directoryStatusMessage_.empty(), "leaving clears stale failure diagnosis");
  scene.openSelected();
  expect(scene.directoryRequest_.has_value(), "reopening requests a fresh snapshot");
}

void testPersonalGoalDirectoryRestores() {
  MusicSelectScene scene;
  scene.bars_.refresh(rootProjection());
  auto directory=folder("personal-goal:" + std::string(64,'a'), "Personal goals");
  directory.kind=skin::MusicSelectBarKind::SameFolder;
  directory.childrenLoaded=true;
  auto child=song(); child.chart->meta.SHA256=std::string(64,'a'); directory.children={child.id};
  scene.chartSession_->records={*child.chart};
  scene.chartSession_->records.front().meta.Title="Fresh metadata";
  expect(scene.bars_.openTransient(directory,{child}), "open goal chart before leaving selector");
  scene.reloadLibrary(true);
  const auto restored=scene.bars_.readView();
  expect(restored.directory==std::vector<MusicSelectBarId>{directory.id} &&
             restored.selectedIndex<restored.rowCount() && restored.rowAt(restored.selectedIndex).id==child.id,
         "selector resume must restore personal goal directory and selected chart");
  expect(restored.rowAt(restored.selectedIndex).chart->meta.Title=="Fresh metadata",
         "restored goal must use current library metadata");
  scene.chartSession_->records.front().unavailable=true;
  scene.reloadLibrary(true);
  expect(scene.bars_.readView().directory.empty(), "missing goal chart must not restore a playable stale record");
}

void testFolderGoalOpensEagerChildren() {
  MusicSelectScene scene;
  const folder_goals::Source source{.kind=folder_goals::SourceKind::Directory,.identity="/charts",.name="Charts"};
  auto nested=folder("folder:nested", "Nested"); nested.directoryPath="/charts/nested";
  scene.context.chartRepository.directoryChildren["folder-goal:/charts"]={nested};
  scene.applyFolderGoalSelection(source,1);
  const auto opened=scene.bars_.readView();
  expect(opened.directory==std::vector<MusicSelectBarId>{{"folder-goal:/charts"}} &&
             opened.rowCount()==1 && opened.rowAt(0).id==nested.id,
         "opening a folder goal must install eager child IDs and enter the folder");
}

void testFolderGoalReopenDoesNotDuplicateProvider() {
  MusicSelectScene scene;
  scene.context.chartRepository.pagedPhysical=true;
  const folder_goals::Source source{.kind=folder_goals::SourceKind::Directory,.identity="/charts",.name="Charts"};
  scene.applyFolderGoalSelection(source,1);
  expect(scene.bars_.readView().rowCount()==1, "initial folder goal uses a paged provider");
  scene.reloadLibrary(true); // Resume restores the open folder before applying Open folder again.
  scene.applyFolderGoalSelection(source,1);
  const auto reopened=scene.bars_.readView();
  expect(reopened.directory==std::vector<MusicSelectBarId>{{"folder-goal:/charts"}} && reopened.rowCount()==1,
         "reopening a physical goal must keep one directory entry and its provider rows");
  expect(scene.bars_.close(), "Back closes the reopened goal");
  expect(scene.bars_.readView().directory.empty() && scene.bars_.readView().rowCount()==2,
         "Back returns to root instead of leaving an empty ancestor sharing the provider ID");
}

void testFolderGoalDirectoryRestores() {
  MusicSelectScene scene;
  auto directory=folder("folder-goal:/charts", "Charts"); directory.directoryPath="/charts";
  auto nested=folder("folder:nested", "Nested"); nested.directoryPath="/charts/nested";
  directory.children={nested.id}; directory.childrenLoaded=true;
  scene.context.chartRepository.directoryChildren[directory.id.value]={nested};
  expect(scene.bars_.openTransient(directory,{nested}), "open folder goal before leaving selector");
  scene.openSelected();
  scene.directoryLoader_->completePending(); scene.applyDirectoryLoads();
  scene.context.settings.selectedLnMode="CN";
  scene.context.chartRepository.songTitle="Fresh chart";
  scene.reloadLibrary(true);
  expect(scene.directoryRequest_ && scene.directoryRequest_->directory.id==nested.id,
         "resume restores the synthetic goal folder and continues restoring its nested directory");
  scene.directoryLoader_->completePending(); scene.applyDirectoryLoads();
  const auto restored=scene.bars_.readView();
  expect(restored.directory==std::vector<MusicSelectBarId>{directory.id,nested.id} &&
             restored.rowAt(restored.selectedIndex).id==song().id &&
             restored.rowAt(restored.selectedIndex).title=="Fresh chart" &&
             scene.context.chartRepository.loadedMode==2,
         "folder goal resume preserves collection and selection with fresh rows in the current mode");
}

void testFolderGoalChangesTableMode() {
  MusicSelectScene scene;
  auto table=folder("table:7", "Table"); table.kind=skin::MusicSelectBarKind::Table; table.tableId=7;
  scene.reloadProjection=MusicSelectProjection{.bars={table},.root={table.id}};
  scene.repositoryMetadata_->tables.push_back({.info={.id=7,.sourceUrl="https://table"}});
  scene.bars_.refresh(*scene.reloadProjection);
  expect(scene.openDirectory(table), "open initial table");
  expect(scene.openDirectory(scene.bars_.readView().rowAt(0)), "open initial LN level");
  expect(scene.bars_.readView().rowAt(0).score->score==100, "initial level projects LN evidence");
  scene.reloadLibrary(true); // Resume restores the previously selected mode first.
  scene.applyFolderGoalSelection({.kind=folder_goals::SourceKind::Level,.identity="https://table",.level="1",.name="Level 1"},2);
  const auto opened=scene.bars_.readView();
  expect(scene.context.settings.selectedLnMode=="CN" &&
             opened.directory==std::vector<MusicSelectBarId>{table.id,{"hash:table:7:1"}} &&
             opened.rowAt(0).score->score==200 && opened.rowAt(0).score->clearType==300 && opened.rowAt(0).replayExists[0],
         "opening a goal in another LN mode must rebuild cached score, lamp and replay projections");
}

void testSearchOpensAsynchronouslyAndRestores() {
  MusicSelectScene scene;
  auto search = folder("search:S", "Search : 'S'");
  search.kind = skin::MusicSelectBarKind::SearchWord;
  MusicSelectProjection projection{.bars = {search}, .root = {search.id}};
  scene.bars_.refresh(projection);
  expect(!scene.openDirectory(search) && scene.directoryRequest_ &&
             scene.context.chartRepository.normalLoads == 0,
         "opening a search must enqueue bounded worker loading, not project on UI");
  scene.directoryLoader_->completePending();
  scene.applyDirectoryLoads();
  expect(scene.bars_.readView().directory == std::vector<MusicSelectBarId>{search.id},
         "search worker completion opens the original stable search identity");
  scene.cancelDirectoryLoad();
  scene.bars_.refresh(projection);
  scene.restoreDirectories_ = {search.id};
  scene.continueDirectoryRestore();
  expect(scene.directoryRequest_ && !scene.bars_.readView().directory.size(),
         "restoring SearchWord must use the asynchronous loader too");
  scene.context.appInBackground = true;
  scene.onApplicationBackgroundChanged(true);
  expect(!scene.directoryRequest_, "background cancels pending search load");
  scene.context.appInBackground = false;
  scene.launchSelectedDirectoryAutoplay();
  expect(scene.directoryRequest_ && scene.directoryRequest_->autoplay,
         "explicit search autoplay must retain its worker intent");
}

void testAutoplayCompletion() {
  MusicSelectScene scene;
  scene.launchSelectedDirectoryAutoplay();
  expect(scene.directoryLoader_ && scene.directoryLoader_->requests == 1,
         "unloaded directory autoplay must begin one asynchronous request");
  expect(scene.launchedPlaylists.empty(), "autoplay must wait for directory results");
  scene.directoryLoader_->completePending();
  scene.applyDirectoryLoads();
  expect(scene.launchedPlaylists.size() == 1 &&
             scene.directoryLoader_->requests == 1 && !scene.directoryRequest_,
         "completed directory autoplay must launch once instead of requesting another load");
  const auto &playlist = scene.launchedPlaylists.front();
  expect(playlist.courseCharts.size() == 1 &&
             playlist.courseCharts.front().meta.BmsPath == "/songs/loaded.bms",
         "autoplay must launch the installed directory's actual chart records");
  scene.applyDirectoryLoads();
  expect(scene.launchedPlaylists.size() == 1,
         "a completed autoplay result must not launch twice");
}

void testPointerTargetsClickedFolder() {
  MusicSelectScene scene;
  scene.applySkinPointerResult({.selectIndex = 1}, MusicSelectPointerOrigin::Mouse);
  expect(scene.directoryRequest_.has_value() &&
             scene.directoryRequest_->directory.id.value == "folder:b" &&
             scene.bars_.readView().selectedIndex == 1,
         "non-center folder activation must select the clicked folder before requesting its load");
  scene.directoryLoader_->completePending();
  scene.applyDirectoryLoads();
  expect(scene.bars_.readView().directory == std::vector<MusicSelectBarId>{{"folder:b"}},
         "the clicked directory result must survive request validation and open");
}

void testEmptyCategoryAutoplay() {
  MusicSelectScene scene;
  scene.context.chartRepository.emptyAutoplay = true;
  scene.launchSelectedDirectoryAutoplay();
  scene.directoryLoader_->completePending();
  scene.applyDirectoryLoads();
  expect(scene.launchedPlaylists.empty(), "empty category autoplay must not launch a playlist");
  expect(scene.bars_.select({"folder:b"}) && scene.bars_.open({"folder:b"}) == false,
         "rebuilding the visible root must keep the unrelated unloaded folder closed");
  const auto root = scene.bars_.readView();
  expect(!root.rowAt(0).childrenLoaded,
         "empty category autoplay must not mark its unqueried child folders loaded");
  scene.cancelDirectoryLoad();
  expect(scene.bars_.select({"folder:a"}), "category remains selectable after empty autoplay");
  const auto category = scene.bars_.readView().rowAt(0);
  (void)scene.openDirectory(category);
  expect(scene.directoryRequest_ && !scene.directoryRequest_->autoplay,
         "normal category opening must still request directory children after empty autoplay");
}

void testLatestRequestIntent() {
  for (const bool firstAutoplay : {false, true}) {
    MusicSelectScene scene;
    const auto directory = scene.bars_.readView().rowAt(0);
    scene.requestDirectoryLoad(directory, firstAutoplay);
    const auto initialGeneration = scene.directoryRequest_->generation;
    scene.requestDirectoryLoad(directory, firstAutoplay);
    expect(scene.directoryRequest_->generation == initialGeneration,
           "identical directory request intent must not restart an in-flight load");
    scene.requestDirectoryLoad(directory, !firstAutoplay);
    expect(scene.directoryRequest_->autoplay == !firstAutoplay,
           "same-directory requests must retain the latest open-versus-autoplay intent");
    scene.directoryLoader_->completePending();
    expect(scene.context.chartRepository.autoplayLoads == (firstAutoplay ? 0 : 1) &&
               scene.context.chartRepository.normalLoads == (firstAutoplay ? 1 : 0),
           "the pending worker must execute the latest intent's physical-directory query");
  }
}

void testRestoreSurvivesAnotherRevision() {
  for (const bool partiallyOpened : {false, true}) {
    MusicSelectScene scene;
    const auto ancestor = folder("folder:a", "A");
    const auto nested = folder("folder:a/nested", "Nested");
    const auto leaf = folder("folder:a/nested/leaf", "Leaf");
    scene.restoreDirectoryBars_ = {ancestor, nested, leaf};
    scene.restoreDirectories_ = {ancestor.id, nested.id, leaf.id};
    scene.restoreSelection_ = MusicSelectBarId{"song:remembered"};
    if (partiallyOpened) {
      expect(scene.bars_.installChildren(ancestor.id, {nested}) &&
                 scene.bars_.open(ancestor.id), "restore fixture opens its first ancestor");
      scene.restoreDirectories_.erase(scene.restoreDirectories_.begin());
    }
    scene.continueDirectoryRestore();
    expect(scene.directoryRequest_.has_value(),
           "restore must be waiting for asynchronous directory content");
    ++scene.libraryRevision_;
    scene.reloadLibrary(true);
    expect(scene.restoreSelection_ == MusicSelectBarId{"song:remembered"},
           "a second revision must preserve the original song selection during asynchronous restore");
    expect(scene.restoreDirectories_ ==
               std::vector<MusicSelectBarId>{ancestor.id, nested.id, leaf.id} &&
               scene.restoreDirectoryBars_.size() == 3,
           "a second revision must preserve both opened ancestors and queued restore descendants");
    expect(scene.directoryRequest_ && scene.directoryRequest_->directory.id == ancestor.id,
           "restoration after another revision must restart at the fresh root ancestor");
  }
}

void testForegroundResumesDirectoryRestore() {
  MusicSelectScene scene;
  const auto directory = scene.bars_.readView().rowAt(0);
  expect(scene.bars_.installChildren(directory.id, {song()}) &&
             scene.bars_.open(directory.id) && scene.bars_.select(song().id),
         "background restore fixture starts inside the remembered directory");
  scene.context.appInBackground = true;
  scene.onApplicationBackgroundChanged(true);
  scene.reloadLibrary(true);
  expect(!scene.directoryRequest_ && !scene.directoryLoader_ &&
             scene.restoreDirectories_ == std::vector<MusicSelectBarId>{directory.id} &&
             scene.restoreSelection_ == song().id,
         "background reload must defer the original directory and selection without loading");
  scene.context.appInBackground = false;
  scene.onApplicationBackgroundChanged(false);
  expect(scene.directoryRequest_ && scene.directoryLoader_ &&
             scene.directoryRequest_->directory.id == directory.id,
         "foreground must restart the directory restore deferred while backgrounded");
  const auto generation = scene.directoryRequest_->generation;
  scene.context.appInBackground = true;
  scene.onApplicationBackgroundChanged(true);
  expect(!scene.directoryRequest_ && scene.restoreSelection_ == song().id,
         "suspending an in-flight restore must retain its song");
  scene.context.appInBackground = false;
  scene.onApplicationBackgroundChanged(false);
  expect(scene.directoryRequest_ && scene.directoryRequest_->generation != generation &&
             scene.directoryRequest_->directory.id == directory.id,
         "the restore must resume with a fresh request generation");
  scene.directoryLoader_->completePending();
  scene.applyDirectoryLoads();
  const auto restored = scene.bars_.readView();
  expect(restored.directory == std::vector<MusicSelectBarId>{directory.id} &&
             restored.selectedIndex < restored.rowCount() &&
             restored.rowAt(restored.selectedIndex).id == song().id &&
             scene.restoreDirectories_.empty() && !scene.restoreSelection_ &&
             !scene.directoryRequest_,
         "foreground completion must restore the original directory and selected song");
  scene.reloadLibrary(true);
  expect(scene.directoryRequest_.has_value(), "next restore enqueued");
  scene.closeDirectory();
  scene.onApplicationBackgroundChanged(true);
  scene.onApplicationBackgroundChanged(false);
  expect(scene.restoreDirectories_.empty() && !scene.directoryRequest_,
         "explicit back must not be retried on resume");
}

void testFailedSceneCancelsReadyAutoplay() {
  MusicSelectScene scene;
  scene.launchSelectedDirectoryAutoplay();
  expect(scene.directoryRequest_ && scene.directoryLoader_,
         "error fixture starts with a pending directory autoplay request");
  scene.directoryLoader_->completePending();
  scene.failed_ = true;
  scene.applyDirectoryLoads();
  expect(scene.launchedPlaylists.empty(),
         "a failed scene must not launch an already completed directory autoplay");
  expect(!scene.directoryRequest_ && scene.directoryStatusMessage_.empty() &&
             scene.directoryLoader_->takeResults().empty(),
         "a failed scene must cancel its directory request and discard ready results");
  expect(!scene.bars_.readView().rowAt(0).childrenLoaded &&
             scene.bars_.childrenOf({"folder:a"}).empty(),
         "a failed scene must not install completed directory content");
  scene.applyDirectoryLoads();
  expect(scene.launchedPlaylists.empty(),
         "discarded autoplay results must not launch on later updates");
}

int main(int argc, char **argv) {
  if (argc != 2) return 2;
  const std::string test = argv[1];
  if (test == "testMissingChartActivationOffersDownload") testMissingChartActivationOffersDownload();
  else if (test == "testArchiveConfirmation") testArchiveConfirmation();
  else if (test == "testSolidArchiveDirectory") testSolidArchiveDirectory();
  else if (test == "testUnzipAllConfirmation") testUnzipAllConfirmation();
  else if (test == "testFailedPageRecovery") testFailedPageRecovery();
  else if (test == "testPersonalGoalDirectoryRestores") testPersonalGoalDirectoryRestores();
  else if (test == "testFolderGoalOpensEagerChildren") testFolderGoalOpensEagerChildren();
  else if (test == "testFolderGoalReopenDoesNotDuplicateProvider") testFolderGoalReopenDoesNotDuplicateProvider();
  else if (test == "testFolderGoalDirectoryRestores") testFolderGoalDirectoryRestores();
  else if (test == "testFolderGoalChangesTableMode") testFolderGoalChangesTableMode();
  else if (test == "testSearchOpensAsynchronouslyAndRestores") testSearchOpensAsynchronouslyAndRestores();
  else if (test == "testRecommendedGoalAction") {
    MusicSelectScene scene;
    MusicSelectBar action{.id={"action:add-recommended-goals"}, .kind=skin::MusicSelectBarKind::Container};
    expect(!scene.openDirectory(action) && bool(scene.deferredGoal), "recommendations action is deferred");
    scene.deferredGoal();
    expect(scene.openedRecommendations, "recommendations action opens the recommendations tab");
  }
  else if (test == "testAutoplayCompletion") testAutoplayCompletion();
  else if (test == "testPointerTargetsClickedFolder") testPointerTargetsClickedFolder();
  else if (test == "testEmptyCategoryAutoplay") testEmptyCategoryAutoplay();
  else if (test == "testLatestRequestIntent") testLatestRequestIntent();
  else if (test == "testRestoreSurvivesAnotherRevision") testRestoreSurvivesAnotherRevision();
  else if (test == "testForegroundResumesDirectoryRestore") testForegroundResumesDirectoryRestore();
  else if (test == "testFailedSceneCancelsReadyAutoplay") testFailedSceneCancelsReadyAutoplay();
  else return 2;
}
