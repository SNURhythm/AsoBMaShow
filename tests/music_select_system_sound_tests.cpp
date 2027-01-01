#include "audio/SkinSystemSoundService.h"

#include "music_select_skin_ledger_evidence.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {

using skin::MusicSelectSystemSound;
using skin::SkinSystemSoundService;

int failures = 0;

void expect(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
  }
}

class SoundSandbox {
public:
  SoundSandbox() {
    root_ = std::filesystem::temp_directory_path() /
            ("music_select_system_sound_tests_" +
             std::to_string(reinterpret_cast<std::uintptr_t>(this)));
    std::filesystem::create_directories(root_);
  }
  ~SoundSandbox() { std::filesystem::remove_all(root_); }
  SoundSandbox(const SoundSandbox &) = delete;
  SoundSandbox &operator=(const SoundSandbox &) = delete;

  void write(std::string_view filename) {
    std::ofstream stream(root_ / std::filesystem::path(filename));
    stream << "fixture";
  }

  [[nodiscard]] const std::filesystem::path &root() const { return root_; }

private:
  std::filesystem::path root_;
};

void testWiredSoundsRouteToPinnedPaths() {
  SoundSandbox sandbox;
  for (const char *filename :
       {"o-change.wav", "scratch.wav", "f-open.wav", "f-close.wav"}) {
    sandbox.write(filename);
  }
  const std::vector<std::filesystem::path> roots{sandbox.root()};
  std::vector<std::filesystem::path> played;
  SkinSystemSoundService service(
      roots,
      [&played](const std::filesystem::path &path) { played.push_back(path); });
  service.playOptionChange();
  service.playScratch();
  service.playFolderOpen();
  service.playFolderClose();
  const std::vector<std::filesystem::path> expected{
      sandbox.root() / "o-change.wav",
      sandbox.root() / "scratch.wav",
      sandbox.root() / "f-open.wav",
      sandbox.root() / "f-close.wav"};
  expect(played == expected,
         "option-change/scratch/folder-open/folder-close route through the "
         "injected playback boundary to their resolved asset paths");
}

void testRemainingSelectSubsetRoutesToPinnedPaths() {
  SoundSandbox sandbox;
  for (const char *filename :
       {"o-open.wav", "o-close.wav", "select.wav", "decide.wav"}) {
    sandbox.write(filename);
  }
  std::vector<std::filesystem::path> played;
  const std::vector<std::filesystem::path> roots{sandbox.root()};
  SkinSystemSoundService service(
      roots,
      [&played](const std::filesystem::path &path) { played.push_back(path); });
  service.playOptionOpen();
  service.playOptionClose();
  service.playSelect();
  service.playDecide();
  const std::vector<std::filesystem::path> expected{
      sandbox.root() / "o-open.wav",
      sandbox.root() / "o-close.wav",
      sandbox.root() / "select.wav",
      sandbox.root() / "decide.wav"};
  expect(played == expected,
         "the remaining select subset (option-open/close/select/decide) "
         "routes to its pinned Beatoraja filenames");
}

void testFilenameMapMatchesPinnedSystemSoundManager() {
  expect(skin::musicSelectSystemSoundFilename(
             MusicSelectSystemSound::Scratch) == "scratch.wav",
         "SCRATCH maps to scratch.wav");
  expect(skin::musicSelectSystemSoundFilename(
             MusicSelectSystemSound::FolderOpen) == "f-open.wav",
         "FOLDER_OPEN maps to f-open.wav");
  expect(skin::musicSelectSystemSoundFilename(
             MusicSelectSystemSound::FolderClose) == "f-close.wav",
         "FOLDER_CLOSE maps to f-close.wav");
  expect(skin::musicSelectSystemSoundFilename(
             MusicSelectSystemSound::OptionChange) == "o-change.wav",
         "OPTION_CHANGE maps to o-change.wav");
  expect(skin::musicSelectSystemSoundFilename(
             MusicSelectSystemSound::OptionOpen) == "o-open.wav",
         "OPTION_OPEN maps to o-open.wav");
  expect(skin::musicSelectSystemSoundFilename(
             MusicSelectSystemSound::OptionClose) == "o-close.wav",
         "OPTION_CLOSE maps to o-close.wav");
  expect(skin::musicSelectSystemSoundFilename(
             MusicSelectSystemSound::Select) == "select.wav",
         "SELECT maps to select.wav");
  expect(skin::musicSelectSystemSoundFilename(
             MusicSelectSystemSound::Decide) == "decide.wav",
         "DECIDE maps to decide.wav");
}

void testMissingAssetRootWarnsAndSkipsPlayback() {
  std::vector<std::filesystem::path> played;
  std::vector<std::string> warnings;
  const std::vector<std::filesystem::path> roots{"/does/not/exist"};
  SkinSystemSoundService service(
      roots,
      [&played](const std::filesystem::path &path) { played.push_back(path); },
      [&warnings](std::string_view message) { warnings.emplace_back(message); });
  service.playOptionChange();
  service.playScratch();
  service.playFolderOpen();
  service.playFolderClose();
  expect(played.empty(),
         "missing assets never reach the playback boundary");
  expect(warnings.size() == 4,
         "every missing sound logs a warning instead of failing");
}

void testMissingAssetWarnsEvenWithoutPlaybackBoundary() {
  std::vector<std::string> warnings;
  const std::vector<std::filesystem::path> roots{"/does/not/exist"};
  SkinSystemSoundService service(
      roots, {},
      [&warnings](std::string_view message) { warnings.emplace_back(message); });
  service.playOptionChange();
  service.playScratch();
  service.playFolderOpen();
  service.playFolderClose();
  expect(warnings.size() == 4,
         "missing assets warn even when no playback boundary is injected");
}

void testResolutionHelperFindsOggInConfiguredSet() {
  SoundSandbox setDir;
  setDir.write("f-open.ogg");
  const std::vector<std::filesystem::path> roots{setDir.root()};
  const auto resolved = skin::musicSelectSystemSoundPath(
      roots, MusicSelectSystemSound::FolderOpen);
  expect(resolved && *resolved == setDir.root() / "f-open.ogg",
         "a configured sound-set dir with only f-open.ogg resolves FolderOpen "
         "to that .ogg");
}

void testResolutionHelperPicksWavOverOgg() {
  SoundSandbox setDir;
  setDir.write("scratch.wav");
  setDir.write("scratch.ogg");
  const std::vector<std::filesystem::path> roots{setDir.root()};
  const auto resolved =
      skin::musicSelectSystemSoundPath(roots, MusicSelectSystemSound::Scratch);
  expect(resolved && *resolved == setDir.root() / "scratch.wav",
         "Beatoraja extension order resolves scratch.wav over scratch.ogg");
}

void testResolutionHelperPrefersConfiguredSetOverBundled() {
  SoundSandbox setDir;
  SoundSandbox bundled;
  setDir.write("o-change.flac");
  bundled.write("o-change.wav");
  const std::vector<std::filesystem::path> roots{setDir.root(), bundled.root()};
  const auto resolved = skin::musicSelectSystemSoundPath(
      roots, MusicSelectSystemSound::OptionChange);
  expect(resolved && *resolved == setDir.root() / "o-change.flac",
         "the configured sound-set dir wins over a bundled root even when the "
         "bundled root has a higher-priority extension");
}

void testResolutionHelperFallsBackToBundledRoot() {
  SoundSandbox setDir;
  SoundSandbox bundled;
  bundled.write("o-change.flac");
  const std::vector<std::filesystem::path> roots{setDir.root(), bundled.root()};
  const auto resolved = skin::musicSelectSystemSoundPath(
      roots, MusicSelectSystemSound::OptionChange);
  expect(resolved && *resolved == bundled.root() / "o-change.flac",
         "a sound-set dir with nothing falls back to the bundled root");
}

void testEachBeatorajaExtensionResolvesAlone() {
  for (const std::string_view extension : skin::kBeatorajaSoundExtensions) {
    const std::string filename = std::string("decide") + std::string(extension);
    SoundSandbox setDir;
    setDir.write(filename);
    const std::vector<std::filesystem::path> roots{setDir.root()};
    const auto resolved =
        skin::musicSelectSystemSoundPath(roots, MusicSelectSystemSound::Decide);
    expect(resolved && *resolved == setDir.root() / filename,
           filename + " alone resolves Decide to that path");
  }
}

void testMissingEverywhereReturnsNulloptWithWarningAndNoPlayback() {
  SoundSandbox setDir;
  SoundSandbox bundled;
  std::vector<std::filesystem::path> played;
  std::vector<std::string> warnings;
  const std::vector<std::filesystem::path> roots{setDir.root(), bundled.root()};
  SkinSystemSoundService service(
      roots,
      [&played](const std::filesystem::path &path) { played.push_back(path); },
      [&warnings](std::string_view message) { warnings.emplace_back(message); });
  service.playOptionChange();
  expect(played.empty(),
         "a sound-set sound missing everywhere never reaches playback");
  expect(warnings.size() == 1,
         "a sound-set sound missing everywhere warns once per call without "
         "throwing");
}

void testServiceIntegrationRoutsConfiguredOggThroughPlayback() {
  SoundSandbox setDir;
  SoundSandbox bundled;
  setDir.write("f-open.ogg");
  std::vector<std::filesystem::path> played;
  const std::vector<std::filesystem::path> roots{setDir.root(), bundled.root()};
  SkinSystemSoundService service(
      roots,
      [&played](const std::filesystem::path &path) { played.push_back(path); });
  service.playFolderOpen();
  const std::vector<std::filesystem::path> expected{
      setDir.root() / "f-open.ogg"};
  expect(played == expected,
         "the service routes a configured-set .ogg to the playback boundary");
}

void testBundleRelativeRootSkipsFilesystemPreflight() {
  // `assets` is a bundle-relative root on iOS/macOS where
  // std::filesystem::is_regular_file cannot see sandbox assets. The resolver
  // must return the candidate so the loader attempts the bundle-aware SDL read
  // and warns only when that actually fails; the filesystem preflight runs
  // only for absolute paths.
  const std::vector<std::filesystem::path> roots{"assets"};
  const auto select = skin::musicSelectSystemSoundPath(
      roots, MusicSelectSystemSound::Select);
  expect(select && *select == std::filesystem::path("assets") / "select.wav",
         "a bundle-relative root returns its select.wav candidate without a "
         "filesystem existence preflight");
  const auto scratch = skin::musicSelectSystemSoundPath(
      roots, MusicSelectSystemSound::Scratch);
  expect(scratch &&
             *scratch == std::filesystem::path("assets") / "scratch.wav",
         "a bundle-relative root returns every pinned candidate so the "
         "bundle-aware loader can attempt it");
}

void testMissingRelativeSetFallsBackToBundled() {
  SoundSandbox sandbox;
  const auto missingRoot = std::filesystem::relative(sandbox.root()) / "missing";
  const std::vector<std::filesystem::path> roots{missingRoot, "assets"};
  const auto select = skin::musicSelectSystemSoundPath(
      roots, MusicSelectSystemSound::FolderOpen);
  expect(select &&
             *select == std::filesystem::path("assets") / "f-open.wav",
         "a missing relative configured sound falls back to the bundle");
}

void testRelativeSetSearchesExtensionsAndFallsBackPerSound() {
  SoundSandbox sandbox;
  sandbox.write("select.ogg");
  const auto relativeRoot = std::filesystem::relative(sandbox.root());
  const std::vector<std::filesystem::path> roots{relativeRoot, "assets"};
  const auto select = skin::musicSelectSystemSoundPath(
      roots, MusicSelectSystemSound::Select);
  expect(select && *select == relativeRoot / "select.ogg",
         "a relative set searches past missing wav to existing ogg");
  const auto scratch = skin::musicSelectSystemSoundPath(
      roots, MusicSelectSystemSound::Scratch);
  expect(scratch && *scratch == std::filesystem::path("assets/scratch.wav"),
         "a missing FX falls back independently of a present select BGM");
  const std::vector<std::filesystem::path> missingRoots{relativeRoot / "absent"};
  expect(!skin::musicSelectSystemSoundPath(missingRoots,
                                         MusicSelectSystemSound::Select),
         "an arbitrary missing relative root is not treated as bundled");
}

void testSuccessfulPathsAreReusedUntilFailureOrRefresh() {
  const std::vector<std::filesystem::path> roots{"set", "assets"};
  int probes = 0, plays = 0;
  std::string available = "scratch.mp3";
  std::filesystem::path last;
  bool working = true;
  SkinSystemSoundService service(roots, [&](const auto &path) {
    ++plays;
    last = path;
    return working;
  }, {}, [&](const auto &path) {
    ++probes;
    return path == roots.front() / available;
  });
  for (int i = 0; i < 100; ++i) service.playScratch();
  expect(probes == 4 && plays == 100 && last == "set/scratch.mp3",
         "scrolling only resolves a successfully played sound once");
  working = false;
  service.playScratch();
  available = "scratch.flac";
  working = true;
  service.playScratch();
  expect(probes == 6 && last == "set/scratch.flac", "playback failure discards a stale path");
  available = "scratch.wav";
  service.refreshPaths();
  service.playScratch();
  expect(probes == 7 && last == "set/scratch.wav", "refresh restores the preferred extension");
}

void testProviderRelativeSetUsesExistenceAndExtensionOrder() {
  const std::filesystem::path providerRoot("@androidtree@/sound-set");
  const std::vector<std::filesystem::path> roots{providerRoot, "assets"};
  std::vector<std::filesystem::path> probes;
  const auto exists = [&](const std::filesystem::path &path) {
    probes.push_back(path);
    return path == providerRoot / "select.ogg";
  };
  const auto select = skin::musicSelectSystemSoundPath(
      roots, MusicSelectSystemSound::Select, exists);
  expect(select && *select == providerRoot / "select.ogg",
         "provider existence resolves a relative SAF sound to its real extension");
  expect(probes == std::vector<std::filesystem::path>{
                       providerRoot / "select.wav", providerRoot / "select.flac",
                       providerRoot / "select.ogg"},
         "provider paths are checked in Beatoraja extension order");
  std::vector<std::filesystem::path> played;
  SkinSystemSoundService service(
      roots, [&](const auto &path) { played.push_back(path); }, {}, exists);
  service.playSelect();
  service.playScratch();
  expect(played == std::vector<std::filesystem::path>{
                       providerRoot / "select.ogg", "assets/scratch.wav"},
         "provider-backed service preserves per-sound bundled fallback");
}

} // namespace

int main(int argc, char **argv) {
  testWiredSoundsRouteToPinnedPaths();
  testRemainingSelectSubsetRoutesToPinnedPaths();
  testFilenameMapMatchesPinnedSystemSoundManager();
  testMissingAssetRootWarnsAndSkipsPlayback();
  testMissingAssetWarnsEvenWithoutPlaybackBoundary();
  testResolutionHelperFindsOggInConfiguredSet();
  testResolutionHelperPicksWavOverOgg();
  testResolutionHelperPrefersConfiguredSetOverBundled();
  testResolutionHelperFallsBackToBundledRoot();
  testEachBeatorajaExtensionResolvesAlone();
  testMissingEverywhereReturnsNulloptWithWarningAndNoPlayback();
  testServiceIntegrationRoutsConfiguredOggThroughPlayback();
  testBundleRelativeRootSkipsFilesystemPreflight();
  testMissingRelativeSetFallsBackToBundled();
  testRelativeSetSearchesExtensionsAndFallsBackPerSound();
  testProviderRelativeSetUsesExistenceAndExtensionOrder();
  testSuccessfulPathsAreReusedUntilFailureOrRefresh();
  return music_select_skin_ledger_evidence::finish(
      argc, argv, "music_select_system_sound_tests", failures,
      {"select.sound.effect.option-change", "select.sound.effect.scratch",
       "select.sound.folder-open", "select.sound.folder-close"},
      "music-select system sound assertion(s) failed",
      "music-select system sound tests passed");
}
