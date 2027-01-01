#include "ChartLibraryPlatform.h"

#include "ChartLibraryTaskService.h"
#include "../RAII.h"
#include "../path.h"
#include "../targets.h"
#include "../archive/ArchiveSourceAccess.h"

#include <SDL3/SDL.h>

#include <atomic>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
#include "../iOSNatives.hpp"

#include <mutex>
#include <unordered_map>
#elif TARGET_OS_ANDROID
#include "../AndroidNatives.h"
#else
#include "../tinyfiledialogs.h"
#include "../NativeDialogMutex.h"
#endif

namespace chart_library_platform {

#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
namespace {
std::mutex folderAccessMutex;
std::vector<void *> folderAccessHandles;
std::unordered_map<path_t, path_t> resolvedFolderPaths;

void clearFolderAccessLocked() {
  for (void *handle : folderAccessHandles) {
    StopIOSSecurityScopedResource(handle);
  }
  folderAccessHandles.clear();
  resolvedFolderPaths.clear();
}
} // namespace
#endif

void clearFolderAccess() {
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  std::lock_guard<std::mutex> lock(folderAccessMutex);
  clearFolderAccessLocked();
#endif
}

void removeFolderAccess(const ChartEntry &entry) {
#if TARGET_OS_ANDROID
  if (archive_source::validReference(entry.path) && entry.iosBookmark.starts_with("android-archive-uri:"))
    DiscardAndroidArchiveReference(entry.path, entry.iosBookmark.substr(20));
  else
    RetireAndroidChartFolder(entry.path, entry.iosBookmark);
#else
  (void)entry;
#endif
}

void refreshFolderAccess(const std::vector<ChartEntry> &entries) {
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  std::lock_guard<std::mutex> lock(folderAccessMutex);
  clearFolderAccessLocked();

  for (const auto &entry : entries) {
    if (entry.iosBookmark.empty()) {
      continue;
    }
    std::string resolvedPath;
    std::string errorMessage;
    void *handle = StartIOSSecurityScopedResource(path_t_to_utf8(entry.path),
                                                  entry.iosBookmark,
                                                  resolvedPath, errorMessage);
    if (!errorMessage.empty()) {
      SDL_Log("Failed to open folder access for %s: %s",
              path_t_to_utf8(entry.path).c_str(), errorMessage.c_str());
    }
    if (!resolvedPath.empty()) {
      resolvedFolderPaths[entry.path] = utf8_to_path_t(resolvedPath);
    }
    if (handle != nullptr) {
      folderAccessHandles.push_back(handle);
    }
  }
#elif TARGET_OS_ANDROID
  for (const auto &entry : entries) {
    if (archive_source::validReference(entry.path) && entry.iosBookmark.starts_with("android-archive-uri:"))
      RegisterAndroidArchiveReference(entry.path, entry.iosBookmark.substr(20), true);
  }
#else
  (void)entries;
#endif
}

std::filesystem::path resolveFolderEntryPath(const ChartEntry &entry) {
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  std::lock_guard<std::mutex> lock(folderAccessMutex);
  const auto resolved = resolvedFolderPaths.find(entry.path);
  if (resolved != resolvedFolderPaths.end()) {
    return std::filesystem::path(resolved->second);
  }
  return std::filesystem::path(entry.path);
#elif TARGET_OS_ANDROID
  std::filesystem::path root(entry.path);
  if (archive_source::validReference(root) && entry.iosBookmark.starts_with("android-archive-uri:"))
    RegisterAndroidArchiveReference(root, entry.iosBookmark.substr(20));
  else
    RegisterAndroidChartFolder(root, entry.iosBookmark);
  return root;
#else
  return std::filesystem::path(entry.path);
#endif
}

std::optional<std::filesystem::path> selectInitialDesktopFolder() {
#if !TARGET_OS_IOS && !TARGET_OS_SIMULATOR && !TARGET_OS_ANDROID
  std::lock_guard dialogLock(platform_native_dialog::operationMutex());
  const char *selected = tinyfd_selectFolderDialog("Select Folder", nullptr);
  if (selected && *selected) {
    auto path = utf8_to_path_t(selected);
    if (!path.empty()) return std::filesystem::path(std::move(path));
  }
#endif
  return std::nullopt;
}

struct FolderActionService::Impl {
  ChartRepository *repository = nullptr;
  chart_library_tasks::ChartLibraryTaskService *tasks = nullptr;
  std::jthread pickerThread;
  std::atomic_bool pickerActive = false;
#if !TARGET_OS_IOS && !TARGET_OS_SIMULATOR && !TARGET_OS_ANDROID
  struct DesktopPickerState {
    std::atomic_bool active = false;
    std::mutex mutex;
    std::optional<std::string> folder;
  };
  std::shared_ptr<DesktopPickerState> desktopPicker =
      std::make_shared<DesktopPickerState>();
#endif

  void enqueueFolder(const std::filesystem::path &folder,
                     const std::string &bookmark) {
    if (folder.empty() || repository == nullptr || tasks == nullptr) return;
    bool registered = false;
    if (auto session = repository->OpenSession()) {
      registered = session->InsertEntry(folder, bookmark);
      if (!registered) {
        SDL_Log("Failed to add chart folder entry %s",
                fspath_to_utf8(folder).c_str());
      }
    } else {
      SDL_Log("Failed to open chart database while adding folder %s",
              fspath_to_utf8(folder).c_str());
    }
    std::string name = folder.filename().empty()
                           ? fspath_to_utf8(folder)
                           : fspath_to_utf8(folder.filename());
    const i18n::Text folderName = name.empty()
        ? i18n::message("library.tasks.unnamed_folder.label") : i18n::Text(name);
    tasks->enqueue({.kind = chart_library_tasks::TaskKind::RefreshLibrary,
                    .title = i18n::message("library.tasks.add_folder.message",
                                           {{"name", folderName}}),
                    .folderToAdd = folder,
                    .iosBookmark = bookmark,
                    .folderRegistrationCompleted = registered});
  }

#if TARGET_OS_ANDROID
  TreeUsers treeUsers;
  std::chrono::steady_clock::time_point nextTreeCheck;
  std::atomic_bool checkingTrees{false};
  std::jthread treeCleanup;

  void cleanUnusedTrees() {
    if (!treeUsers || checkingTrees || pickerActive || !AndroidTreeReleasesPending()) return;
    const auto now = std::chrono::steady_clock::now();
    if (now < nextTreeCheck) return;
    nextTreeCheck = now + std::chrono::seconds(2);
    if (tasks->maintenanceReserved() || tasks->snapshot().activeCount != 0) return;
    auto users = treeUsers();
    if (!users) return;
    nextTreeCheck = now + std::chrono::seconds(30);
    checkingTrees = true;
    try {
      treeCleanup = std::jthread([this, users = std::move(*users)](std::stop_token stop) {
        ScopeExit reset([this] { checkingTrees = false; });
        try {
          ReleaseUnusedAndroidTrees(*repository, users, stop);
        } catch (...) {
          SDL_Log("Could not verify Android folder references; will retry");
        }
      });
    } catch (...) {
      checkingTrees = false;
    }
  }

  void requestImport(bool folder, bool moveSource = false) {
    if (pickerActive.exchange(true)) return;
    try {
      if (pickerThread.joinable()) pickerThread.join();
      pickerThread = std::jthread(
          [this, folder, moveSource](const std::stop_token &stopToken) {
            ScopeExit reset([this] { pickerActive.store(false); });
            std::filesystem::path path;
            std::string error;
            const bool picked = folder
                                    ? PickAndroidFolderForImport(path, error, moveSource, stopToken)
                                    : PickAndroidArchiveForImport(path, error, stopToken);
            if (!picked) {
              if (!error.empty()) {
                SDL_Log("Failed to pick Android %s: %s",
                        folder ? "folder" : "archive", error.c_str());
              }
              return;
            }
          });
    } catch (...) {
      pickerActive.store(false, std::memory_order_release);
      throw;
    }
  }
#endif
};

FolderActionService::FolderActionService(
    ChartRepository &repository,
    chart_library_tasks::ChartLibraryTaskService &tasks)
    : impl_(std::make_unique<Impl>()) {
  impl_->repository = &repository;
  impl_->tasks = &tasks;
#if TARGET_OS_ANDROID
  RegisterAndroidImportTasks(tasks);
#endif
}

FolderActionService::~FolderActionService() {
#if TARGET_OS_ANDROID
  if (impl_ && impl_->tasks) {
    UnregisterAndroidImportTasks(*impl_->tasks);
  }
#endif
  if (impl_ && impl_->pickerThread.joinable()) {
    impl_->pickerThread.request_stop();
#if !TARGET_OS_IOS && !TARGET_OS_SIMULATOR && !TARGET_OS_ANDROID
    // The native dialog cannot be interrupted. Its worker owns only result
    // state, so abandoning it cannot access the repository or task service.
    impl_->pickerThread.detach();
#else
    impl_->pickerThread.join();
#endif
  }
}

void FolderActionService::requestAddFolder() {
  if (!impl_ || impl_->tasks->maintenanceReserved()) return;
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  if (impl_->pickerActive.exchange(true)) return;
  try {
    if (impl_->pickerThread.joinable()) impl_->pickerThread.join();
    impl_->pickerThread = std::jthread(
        [state = impl_.get()](const std::stop_token &stopToken) {
          ScopeExit reset([state] { state->pickerActive.store(false); });
          std::string folder;
          std::string bookmark;
          std::string error;
          if (!PickIOSFolder(folder, bookmark, error, stopToken)) {
            if (!error.empty()) {
              SDL_Log("Failed to pick iOS library folder: %s", error.c_str());
            }
            return;
          }
          if (!stopToken.stop_requested()) {
            state->enqueueFolder(std::filesystem::path(folder), bookmark);
          }
        });
  } catch (...) {
    impl_->pickerActive.store(false, std::memory_order_release);
    throw;
  }
#elif TARGET_OS_ANDROID
  if (AndroidBuildHasManageExternalStorage()) {
    if (impl_->pickerActive.exchange(true)) return;
    try {
      if (impl_->pickerThread.joinable()) impl_->pickerThread.join();
      impl_->pickerThread = std::jthread(
          [state = impl_.get()](const std::stop_token &stopToken) {
            ScopeExit reset([state] { state->pickerActive.store(false); });
            std::filesystem::path folder;
            std::string treeUri;
            std::string error;
            if (!PickAndroidChartFolder(folder, treeUri, error, stopToken)) {
              if (!error.empty()) {
                SDL_Log("Failed to pick Android library folder: %s",
                        error.c_str());
              }
              return;
            }
            if (!stopToken.stop_requested()) {
              state->enqueueFolder(folder, treeUri);
            }
          });
    } catch (...) {
      impl_->pickerActive.store(false, std::memory_order_release);
      throw;
    }
  } else {
    impl_->requestImport(true);
  }
#else
  const auto state = impl_->desktopPicker;
  if (state->active.exchange(true)) return;
  try {
    const std::string title = i18n::tr("menu.add_folder.label");
    if (impl_->pickerThread.joinable()) impl_->pickerThread.join();
    poll();
    impl_->pickerThread = std::jthread(
        [state, title](const std::stop_token &stopToken) {
          ScopeExit reset([state] { state->active.store(false); });
          std::unique_lock dialogLock(platform_native_dialog::operationMutex(),
                                      std::defer_lock);
          while (!stopToken.stop_requested() &&
                 !dialogLock.try_lock_for(std::chrono::milliseconds(50))) {}
          if (!dialogLock.owns_lock() || stopToken.stop_requested()) return;
          const char *selected = tinyfd_selectFolderDialog(title.c_str(), nullptr);
          const std::string folder = selected ? selected : "";
          dialogLock.unlock();
          if (!folder.empty() && !stopToken.stop_requested()) {
            std::lock_guard lock(state->mutex);
            state->folder = folder;
          }
        });
  } catch (...) {
    state->active.store(false, std::memory_order_release);
    throw;
  }
#endif
}

void FolderActionService::requestImportFolder(bool moveSource) {
#if TARGET_OS_ANDROID
  if (impl_ && !impl_->tasks->maintenanceReserved()) impl_->requestImport(true, moveSource);
#else
  (void)moveSource;
#endif
}

void FolderActionService::requestImportArchive() {
#if TARGET_OS_ANDROID
  if (impl_ && !impl_->tasks->maintenanceReserved()) impl_->requestImport(false);
#endif
}

#if TARGET_OS_ANDROID
void FolderActionService::setTreeUsers(TreeUsers users) {
  impl_->treeUsers = std::move(users);
}
#endif

void FolderActionService::poll() {
#if TARGET_OS_ANDROID
  if (impl_) impl_->cleanUnusedTrees();
#elif !TARGET_OS_IOS && !TARGET_OS_SIMULATOR
  if (!impl_ || impl_->tasks->maintenanceReserved()) return;
  std::optional<std::string> folder;
  {
    std::lock_guard lock(impl_->desktopPicker->mutex);
    folder = std::exchange(impl_->desktopPicker->folder, std::nullopt);
  }
  if (folder) {
    impl_->enqueueFolder(std::filesystem::path(utf8_to_path_t(*folder)), "");
  }
#endif
}

bool FolderActionService::active() const noexcept {
  if (!impl_) return false;
#if !TARGET_OS_IOS && !TARGET_OS_SIMULATOR && !TARGET_OS_ANDROID
  return impl_->desktopPicker->active.load(std::memory_order_acquire);
#else
  if (impl_->pickerActive.load(std::memory_order_acquire)) return true;
  return false;
#endif
}

bool FolderActionService::hasPendingSelection() const {
#if !TARGET_OS_IOS && !TARGET_OS_SIMULATOR && !TARGET_OS_ANDROID
  if (!impl_) return false;
  std::lock_guard lock(impl_->desktopPicker->mutex);
  return impl_->desktopPicker->folder.has_value();
#else
  return false;
#endif
}

struct SoundSetFolderPicker::Impl {
  std::jthread pickerThread;
  std::atomic_bool pickerActive = false;
  std::atomic_bool resultReady = false;
  std::mutex resultMutex;
  SoundSetFolderPick pendingResult;

  void pickOnBackgroundThread(const std::stop_token &stopToken) {
    ScopeExit reset([this] { pickerActive.store(false); });
    SoundSetFolderPick result;
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
    std::string error;
    if (PickIOSFolder(result.path, result.bookmark, error, stopToken)) {
      result.succeed = true;
    } else if (!error.empty()) {
      SDL_Log("Failed to pick the music-select sound-set folder: %s",
              error.c_str());
    }
#elif TARGET_OS_ANDROID
    std::filesystem::path folder;
    std::string treeUri;
    std::string error;
    if (PickAndroidChartFolder(folder, treeUri, error, stopToken)) {
      result.path = fspath_to_utf8(folder);
      result.bookmark = treeUri;
      result.succeed = true;
    } else if (!error.empty()) {
      SDL_Log("Failed to pick the music-select sound-set folder: %s",
              error.c_str());
    }
#endif
    if (stopToken.stop_requested()) {
      return;
    }
    {
      std::lock_guard<std::mutex> lock(resultMutex);
      pendingResult = std::move(result);
      resultReady.store(true, std::memory_order_release);
    }
  }
};

SoundSetFolderPicker::SoundSetFolderPicker()
    : impl_(std::make_unique<Impl>()) {}

SoundSetFolderPicker::~SoundSetFolderPicker() {
  if (impl_ != nullptr && impl_->pickerThread.joinable()) {
    impl_->pickerThread.request_stop();
    impl_->pickerThread.join();
  }
}

void SoundSetFolderPicker::request() {
  if (impl_ == nullptr) return;
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR || TARGET_OS_ANDROID
  if (impl_->pickerActive.exchange(true)) {
    return;
  }
  // Acquire active ownership before checking the previous worker's publication.
  if (impl_->resultReady.load(std::memory_order_acquire)) {
    impl_->pickerActive.store(false, std::memory_order_release);
    return;
  }
  try {
    if (impl_->pickerThread.joinable()) {
      impl_->pickerThread.join();
    }
    impl_->pickerThread = std::jthread(
        [state = impl_.get()](const std::stop_token &stopToken) {
          state->pickOnBackgroundThread(stopToken);
        });
  } catch (...) {
    impl_->pickerActive.store(false, std::memory_order_release);
    throw;
  }
#endif
}

bool SoundSetFolderPicker::active() const noexcept {
  if (impl_ == nullptr) return false;
  return impl_->pickerActive.load(std::memory_order_acquire);
}

std::optional<SoundSetFolderPick> SoundSetFolderPicker::consume() noexcept {
  if (impl_ == nullptr ||
      !impl_->resultReady.load(std::memory_order_acquire)) {
    return std::nullopt;
  }
  std::lock_guard<std::mutex> lock(impl_->resultMutex);
  impl_->resultReady.store(false, std::memory_order_release);
  return std::move(impl_->pendingResult);
}

} // namespace chart_library_platform
