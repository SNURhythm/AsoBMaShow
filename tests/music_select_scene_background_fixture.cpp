#include <memory>
#include <atomic>
#include <cassert>
#include <initializer_list>
#include <optional>
#include <thread>
#include <string>
#include <utility>

#define TARGET_OS_ANDROID 1
namespace rendering { constexpr int window_width = 1280, window_height = 720; }
namespace downloads {
bool pending = false;
bool takeDownloadsPresentation() { return std::exchange(pending, false); }
}

struct Preview {
  bool suppressed = false;
  bool playing = true;
  int resumes = 0;
  void reset() {}
  void silence() { suppressed = true; playing = false; }
  void resumeDefaultBgm() { suppressed = false; playing = true; ++resumes; }
  void switchToPreview() { if (!suppressed) playing = true; }
};

struct Skin {
  bool playing = true;
  bool pendingInput = true;
  void discardPendingInput() { pendingInput = false; }
  void suspendAudio() { playing = false; }
  void resumeAudio() { playing = true; }
};

struct Input {
  void endEditing() {}
  void cancel() {}
};

struct ExternalUrlService {
  void close(int) {}
};

struct MusicSelectScene {
  struct Overlay {
    Overlay *skin() { return nullptr; }
    bool getVisible() const { return true; }
    void backgroundChanged(bool) {}
  } *decideOverlay_ = nullptr;
  struct Tasks {
    int refreshes = 0;
    void setLibraryCount(int) {}
    void resize(int, int) {}
    void update() { ++refreshes; }
    int notificationCount() { return 1; }
    void setTaskCount(int) {}
    struct Counts { int activeCount = 0; };
    Counts snapshot() { return {}; }
  } tasks, *tasksDialog_ = &tasks, *toolbar_ = nullptr;
  int presentations = 0;
  void showTasksModal(bool downloads) { assert(downloads); ++presentations; }
  void refreshTaskNotifications();
  // These lifecycle cases have no pending kombo assignment.
  std::string pendingKomboAssignment_;
  void openKomboAssignment(const std::string &) { assert(false); }

  void closeRankings() {}

  struct RevealMenu {
    void dismiss() {}
    void setViewportSize(int, int) {}
    bool isOpen() const { return false; }
  };
  std::unique_ptr<RevealMenu> revealContextMenu_;

  struct { void cancelAndWait() {} bool active() const { return false; } } recordsTask_;
  struct { bool active = false; bool inProgress() const { return active; } } recordsExportJob_;
  void finishRecordsLoading() {}
  struct UnzipModal { void hide() {} void cancelAndWait() {} };
  UnzipModal *archiveUnzipModal_ = nullptr, *findBmsModal_ = nullptr, *readmeModal_ = nullptr;
  std::atomic_bool launchCancelled_ = false;
  std::uint64_t launchGeneration_ = 0;
  std::jthread launchThread_;
  struct FolderStatusLoader { void cancel() {} };
  FolderStatusLoader *folderStatusLoader_ = nullptr;
  std::optional<int> folderStatusRowsRevision_, folderStatusRetryAt_;
  struct Lifecycle { bool presentationReady() const { return true; } };
  struct Context {
    Tasks *chartLibraryTasks = nullptr;
    std::atomic_bool appInBackground = false;
    std::atomic_bool storageMaintenanceActive = false;
    Lifecycle *gameplaySkinLifecycle = nullptr;
  } context;
  bool sceneActive_ = true;
  bool failed_ = false;
  bool launching_ = false;
  bool reactivateSkinOnResume_ = false;
  bool presentationSkinRefreshPending = false;
  Preview previewController_;
  Preview preview;
  Preview *previewAudio_ = &preview;
  Skin skin;
  Skin *skinSession_ = &skin;
  Input *skinTextInput_ = nullptr;
  Input skinTouchGesture_;
  int irExternalUrlGeneration_ = 0;
  ExternalUrlService *irExternalUrlService_ = nullptr;
  int preloadStops = 0;
  int selectionChanges = 0;
  int soundConfigurations = 0;
  bool retainedGameplayRate = false;
  void configureSoundServices() {
    ++soundConfigurations;
    if (retainedGameplayRate) {
      skin.playing = false;
      retainedGameplayRate = false;
    }
  }
  void stopPreloadWorker() { ++preloadStops; }
  void stopInputListening() {}
  void cancelBrowsingPreload() {}
  void suspendDirectoryLoad() {}
  void cancelDirectoryLoad() {}
  void continueDirectoryRestore() {}
  void startInputListening() {}
  void hideDecideOverlay() { decideOverlay_ = nullptr; }
  void resetLogicalInput() {}
  void suspendForDecide();
  void resetFailedLaunch(std::uint64_t generation);
  void syncToolbar() {}
  void reloadLibrary(bool restoreSelection) { assert(restoreSelection); }
  void selectedBarMoved() { ++selectionChanges; }
  bool reactivateSkinAfterSettings() { return true; }
  void buildSkinLoadingView() {}
  void onPause();
  void resumeGoalNavigation() {}
  void onResume();
  void onApplicationBackgroundChanged(bool background);
};

SCENE_METHODS

int main() {
  {
    MusicSelectScene selector;
    MusicSelectScene::Overlay overlay;
    selector.decideOverlay_ = &overlay;
    selector.launching_ = true;
    downloads::pending = true;
    selector.refreshTaskNotifications();
    assert(selector.tasks.refreshes == 1 && selector.presentations == 0 && downloads::pending);
    selector.resetFailedLaunch(0);
    selector.context.appInBackground = true;
    selector.refreshTaskNotifications();
    assert(downloads::pending);
    selector.context.appInBackground = false;
    selector.refreshTaskNotifications();
    selector.refreshTaskNotifications();
    assert(selector.presentations == 1 && !downloads::pending);
  }
  {
    MusicSelectScene selector;
    selector.launching_ = true;
    selector.suspendForDecide();
    assert(!selector.preview.playing);
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
    assert(!selector.skin.playing && !selector.skin.pendingInput);
    selector.onApplicationBackgroundChanged(false);
    assert(!selector.skin.playing);
#endif
    selector.resetFailedLaunch(0);
    assert(selector.skin.playing && selector.preview.playing);
    selector.launching_ = true;
    selector.suspendForDecide();
    selector.context.appInBackground = true;
    selector.resetFailedLaunch(0);
    assert(!selector.preview.playing);
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
    assert(!selector.skin.playing);
#endif
    selector.context.appInBackground = false;
    selector.onApplicationBackgroundChanged(false);
    assert(selector.skin.playing && selector.preview.playing);
  }
  MusicSelectScene scene;
  scene.context.appInBackground = true;
  scene.onApplicationBackgroundChanged(true);
  assert(!scene.preview.playing && scene.preview.suppressed);
  scene.preview.switchToPreview();
  assert(!scene.preview.playing);
  assert(scene.preloadStops == 0);
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  assert(!scene.skin.playing);
#endif
  scene.onApplicationBackgroundChanged(false);
  assert(scene.preview.resumes == 0);
  scene.context.appInBackground = false;
  scene.recordsExportJob_.active = true;
  scene.onApplicationBackgroundChanged(false);
  assert(scene.preview.resumes == 0 && !scene.preview.playing);
  scene.recordsExportJob_.active = false;
  scene.onApplicationBackgroundChanged(false);
  assert(scene.preview.playing && !scene.preview.suppressed);
  assert(scene.soundConfigurations == 1);
  assert(scene.selectionChanges == 1);
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  assert(scene.skin.playing);
#endif
  scene.preview.switchToPreview();
  scene.context.appInBackground = true;
  scene.onApplicationBackgroundChanged(true);
  assert(!scene.preview.playing);
  scene.onPause();
  assert(scene.preloadStops == 1);
  scene.context.appInBackground = false;
  scene.onApplicationBackgroundChanged(false);
  assert(!scene.preview.playing && scene.preview.resumes == 1);
  scene.context.appInBackground = true;
  scene.onResume();
  assert(!scene.preview.playing && scene.preview.suppressed);
  assert(scene.soundConfigurations == 1);
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  assert(!scene.skin.playing);
#endif
  scene.context.appInBackground = false;
  scene.onApplicationBackgroundChanged(false);
  assert(scene.preview.playing && scene.preview.resumes == 2);
  for (bool failed : {false, true}) {
    scene.onApplicationBackgroundChanged(true);
    scene.failed_ = failed;
    scene.launching_ = !failed;
    scene.onApplicationBackgroundChanged(false);
    assert(!scene.preview.playing && scene.preview.resumes == 2);
  }
  scene.failed_ = false;
  scene.launching_ = false;
  scene.onPause();
  scene.retainedGameplayRate = true;
  scene.onResume();
  assert(scene.preview.playing && scene.preview.resumes == 3);
  assert(scene.soundConfigurations == 3);
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  assert(scene.skin.playing && "resume skin loops after normalizing gameplay rate");
#endif
}
