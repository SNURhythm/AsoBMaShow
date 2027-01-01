#include "REPOSITORY_ROOT/src/scene/MusicSelectSoundRoots.h"
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cctype>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <stop_token>
#include <vector>

namespace audio {
PREVIEW_GAIN_TYPES
}
constexpr const char *kSkinSoundAssetRoot = "assets";
int previewCreated = 0;
int previewAlive = 0;
int systemAlive = 0;
int scopesClosed = 0;
void SDL_Log(const char *, ...) {}
std::string fspath_to_utf8(const std::filesystem::path &path) { return path.string(); }
void *StartIOSSecurityScopedResource(const std::string &, const std::string &bookmark,
                                    std::string &resolved, std::string &) {
  if (bookmark == "relocated") resolved = "moved";
  return &scopesClosed;
}
bool IsAndroidTreePath(const std::filesystem::path &path) { return path == "@androidtree@"; }
std::string registeredBookmark;
void RegisterAndroidChartFolder(const std::filesystem::path &, const std::string &bookmark) {
  registeredBookmark = bookmark;
}
void StopIOSSecurityScopedResource(void *) {
  assert(previewAlive == 0 && systemAlive == 0);
  ++scopesClosed;
}
struct MusicSelectPreviewAudioService {
  std::filesystem::path path;
  MusicSelectPreviewAudioService(int, const std::filesystem::path &value) : path(value) {
    ++previewCreated;
    ++previewAlive;
  }
  ~MusicSelectPreviewAudioService() { --previewAlive; }
  void silenceAndWait() {}
};
template <typename Play, typename Stop>
int musicSelectPreviewAudioPort(int, const std::filesystem::path &, Play, Stop) { return 0; }
int musicSelectSkinSoundPlayback(int) { return 0; }
namespace skin {
enum class MusicSelectSystemSound { Select };
std::optional<std::filesystem::path> musicSelectSystemSoundPath(
    const std::vector<std::filesystem::path> &roots, MusicSelectSystemSound) {
  return roots.front() / "select.wav";
}
struct SkinSystemSoundService {
  int refreshes = 0;
  void refreshPaths() { ++refreshes; }
  std::vector<std::filesystem::path> roots;
  SkinSystemSoundService(const std::vector<std::filesystem::path> &value, int) : roots(value) {
    ++systemAlive;
  }
  ~SkinSystemSoundService() { --systemAlive; }
};
}
struct MusicSelectScene {
  struct Context {
    int systemAudio() { return 0; }
    struct Settings {
      std::string skinSelectSoundSetPath, skinSelectSoundSetBookmark;
      struct {
        struct {
          bool monoAudio = false;
          float masterVolume = 1.0f, bgmVolume = 0.4f, keysoundVolume = 0.6f;
        } audio;
      } audioVideo;
    } settings;
    struct Jukebox {
      struct Rate { int percent = 100; bool neutral() const { return percent == 100; } } rate;
      struct Result { bool success = true; };
      int stops = 0;
      Rate playbackRate() const { return rate; }
      Result stop() { ++stops; return {}; }
      bool setPlaybackRate(Rate value, std::string &) { rate = value; return true; }
    } jukebox;
    std::atomic_bool appInBackground = false;
    std::atomic_bool storageMaintenanceActive = false;
  } context;
  struct Controller { void reset() {} } previewController_;
  std::unique_ptr<MusicSelectPreviewAudioService> previewAudio_;
  std::unique_ptr<skin::SkinSystemSoundService> systemSound_;
  std::string soundSetPath_, soundSetBookmark_;
  MusicSelectSoundRoots soundRoots_;
  void onApplicationBackgroundChanged(bool) {}
  const std::shared_ptr<audio::LivePreviewGains> previewGains_ =
      std::make_shared<audio::LivePreviewGains>();
  void publishPreviewGains() PUBLISH_PREVIEW_GAINS
  struct {
    bool mono = false;
    void SetMonoAudio(bool value) { mono = value; }
    void Stop() {}
  } chartPreviewPlayer_;
  bool playChartPreview(const std::filesystem::path &, bool,
                        const std::shared_ptr<std::atomic_bool> &, std::stop_token) { return false; }
  void configureSoundServices();
};
SCENE_METHODS
int main() {
#if TARGET_OS_IOS
  {
    const auto roots = openMusicSelectSoundRoots("old", "relocated");
    assert(roots.paths.front() == "moved" && roots.paths.back() == "assets");
    assert(scopesClosed == 0);
  }
  assert(scopesClosed == 1);
#elif TARGET_OS_ANDROID
  const auto roots = openMusicSelectSoundRoots(" @androidtree@ ", "uri");
  assert(roots.paths.front() == "@androidtree@" && roots.paths.back() == "assets");
  assert(registeredBookmark == "uri");
#endif
  MusicSelectScene scene;
  scene.context.settings = {" first ", "bookmark1"};
  scene.context.jukebox.rate.percent = 150;
  scene.configureSoundServices();
  assert(scene.previewAudio_->path == std::filesystem::path("first/select.wav"));
  assert(scene.context.jukebox.rate.percent == 150 && scene.context.jukebox.stops == 0 &&
         "system sound setup does not reset or stop gameplay");
  assert(scene.systemSound_->roots.front() == "first");
  assert(!scene.chartPreviewPlayer_.mono && scene.previewGains_->load().bgm == 0.4f);
  scene.context.settings.audioVideo.audio.monoAudio = true;
  scene.context.settings.audioVideo.audio.masterVolume = 0.5f;
  scene.configureSoundServices();
  assert(scene.chartPreviewPlayer_.mono && scene.previewGains_->load().bgm == 0.2f &&
         scene.previewGains_->load().keysound == 0.3f && "retained services consume the new mix");
  assert(previewCreated == 1 && "unchanged settings must preserve the services");
  assert(scene.systemSound_->refreshes == 1);
  scene.context.jukebox.rate.percent = 200;
  scene.configureSoundServices();
  assert(scene.context.jukebox.rate.percent == 200 && scene.context.jukebox.stops == 0 &&
         previewCreated == 1 && "resuming sound services is independent of retained gameplay rate");
  scene.context.settings = {"second", "bookmark2"};
  scene.configureSoundServices();
  assert(previewCreated == 2 && previewAlive == 1 && systemAlive == 1);
  assert(scene.previewAudio_->path == std::filesystem::path("second/select.wav"));
  assert(scene.systemSound_->roots.front() == "second");
  scene.context.settings.skinSelectSoundSetBookmark = "renewed";
  scene.configureSoundServices();
  assert(previewCreated == 3);
  scene.context.settings = {};
  scene.configureSoundServices();
  assert(scene.previewAudio_->path == std::filesystem::path("assets/select.wav"));
  assert(scene.systemSound_->roots.size() == 1 && scene.systemSound_->roots.front() == "assets");
#if TARGET_OS_IOS
  assert(scopesClosed == 4);
#endif
}
