#pragma once

#include "../repositories/ChartRepository.h"
#include "../targets.h"
#if TARGET_OS_ANDROID
#include "../AndroidTreeAccess.h"
#include <functional>
#endif

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace chart_library_tasks {
class ChartLibraryTaskService;
}

namespace chart_library_platform {

std::optional<std::filesystem::path> selectInitialDesktopFolder();
void clearFolderAccess();
void removeFolderAccess(const ChartEntry &entry);
void refreshFolderAccess(const std::vector<ChartEntry> &entries);
std::filesystem::path resolveFolderEntryPath(const ChartEntry &entry);

// Result of a platform folder pick for an app-owned settings folder. `path`
// is a resolved absolute filesystem path (on Android it may be a SAF tree
// root), and `bookmark` carries the access token needed to re-access the
// folder after relaunch: an iOS security-scoped bookmark or an Android SAF
// tree URI.
struct SoundSetFolderPick {
  std::string path;
  std::string bookmark;
  bool succeed = false;
};

// Off-main-thread folder picker for the music-select sound-set folder. iOS
// requires the native picker to run off the main thread, so request() spawns a
// fresh std::jthread (guarded by an active flag) and the result is consumed by
// a later poll on the main thread — the same pattern as FolderActionService's
// picker thread. Desktop has no gate-less picker here and is a no-op.
class SoundSetFolderPicker final {
public:
  SoundSetFolderPicker();
  ~SoundSetFolderPicker();
  SoundSetFolderPicker(const SoundSetFolderPicker &) = delete;
  SoundSetFolderPicker &operator=(const SoundSetFolderPicker &) = delete;
  SoundSetFolderPicker(SoundSetFolderPicker &&) = delete;
  SoundSetFolderPicker &operator=(SoundSetFolderPicker &&) = delete;

  // Launches the platform folder picker off the main thread. Ignored while a
  // pick is active or a result awaits consume.
  void request();

  // True while the native picker is displayed (a pick is genuinely in flight).
  // False once the pick thread publishes a result that awaits consume(), so the
  // main-thread consumer can fall through to consume() on the next poll.
  [[nodiscard]] bool active() const noexcept;

  // Consumes a finished pick; returns std::nullopt when no result is pending.
  [[nodiscard]] std::optional<SoundSetFolderPick> consume() noexcept;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

class FolderActionService final {
public:
  FolderActionService(
      ChartRepository &, chart_library_tasks::ChartLibraryTaskService &);
  ~FolderActionService();

  FolderActionService(const FolderActionService &) = delete;
  FolderActionService &operator=(const FolderActionService &) = delete;

#if TARGET_OS_ANDROID
  using TreeUsers = std::function<std::optional<android_tree_access::ProfileUsers>()>;
  void setTreeUsers(TreeUsers users);
#endif
  void requestAddFolder();
  void requestImportFolder(bool moveSource = false);
  void requestImportArchive();
  void poll();
  [[nodiscard]] bool active() const noexcept;
  // A completed desktop selection still needs registration and a library scan.
  [[nodiscard]] bool hasPendingSelection() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace chart_library_platform
