#pragma once

#if TARGET_OS_ANDROID

#include "ThreadCompat.h"
#include "AndroidTreeAccess.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <memory>

std::optional<bool> AndroidAudioOutputIsBluetooth(int deviceId);

namespace music_stream { class Source; }

struct PlatformDirectoryImportProgress;
#include <string>
#include <string_view>
#include <vector>

using AndroidDownloadProgressCallback =
    std::function<void(std::uint64_t downloadedBytes,
                       std::uint64_t totalBytes)>;
using AndroidDownloadCheckpoint = std::function<bool()>;
using AndroidDownloadPauseProbe = std::function<bool()>;

namespace chart_library_tasks {
class ChartLibraryTaskService;
}

std::shared_ptr<void> ReserveAndroidStorageSubtrees(
    const std::vector<std::filesystem::path> &paths, std::string &error);

void RegisterAndroidImportTasks(chart_library_tasks::ChartLibraryTaskService &tasks);
void UnregisterAndroidImportTasks(chart_library_tasks::ChartLibraryTaskService &tasks);

struct AndroidNativeMusicMetadata {
  std::string title;
  std::string artist;
  std::string album;
  std::string artworkPath;
  long long durationMicros = 0;
};

struct AndroidNativeMusicQueueItem {
  AndroidNativeMusicMetadata metadata;
  long long itemId = 0;
};

struct AndroidNativeMusicQueue {
  std::string title;
  std::vector<AndroidNativeMusicQueueItem> items;
  int currentIndex = -1;
};

struct AndroidNativeMusicState {
  bool loaded = false;
  bool playing = false;
  long long positionMicros = 0;
  long long durationMicros = 0;
};

std::string GetAndroidExternalFilesDir();
std::string GetAndroidInternalFilesDir();
std::string GetAndroidCacheDir();
bool ShareAndroidResultImage(const std::string &path, const std::string &text,
                             std::string &error);
std::string GetAndroidPreferredLanguageTags();
std::optional<std::string> ConvertAndroidMs932ToUtf8(std::string_view value);
bool AndroidBuildHasManageExternalStorage();
bool PickAndroidChartFolder(std::filesystem::path &rootPath,
                            std::string &treeUri,
                            std::string &errorMessage,
                            std::stop_token stopToken = {});
bool PickAndroidArchiveForImport(std::filesystem::path &archivePath,
                                 std::string &errorMessage,
                                 std::stop_token stopToken = {});
bool PickAndroidFolderForImport(std::filesystem::path &folderPath,
                                std::string &errorMessage,
                                bool moveSource = false,
                                std::stop_token stopToken = {});
bool RegisterAndroidDocumentHandoff(std::uint64_t operationToken,
                                    std::string &errorMessage);
void RetireAndroidDocumentHandoff(std::uint64_t operationToken);
bool RegisterAndroidDocumentCommit(std::uint64_t operationToken,
                                   std::function<bool()> commitHandler);
void UnregisterAndroidDocumentCommit(std::uint64_t operationToken);
std::string ImportAndroidDocument(std::uint64_t operationToken,
                                  const std::string &mimeType,
                                  std::uint64_t maxBytes,
                                  std::string *originalSourceName);
std::string ImportAndroidDirectory(std::uint64_t operationToken,
                                   std::uint64_t maxBytes, std::uint64_t maxFiles,
                                   std::uint64_t maxDepth, std::uint64_t maxPathBytes,
                                   std::uint64_t maxRegularFileBytes,
                                   std::string *originalSourceName,
                                   std::shared_ptr<PlatformDirectoryImportProgress> progress);
bool ValidateAndroidTemporaryDirectory(const std::filesystem::path &localPath,
                                       std::string &errorMessage);
bool CleanupAndroidTemporaryDirectory(const std::filesystem::path &localPath,
                                      std::string &errorMessage);
std::string ExportAndroidDocument(std::uint64_t operationToken,
                                  const std::filesystem::path &localPath,
                                  const std::string &mimeType,
                                  const std::string &suggestedName,
                                  std::uint64_t maxBytes);
void CancelAndroidDocument(std::uint64_t operationToken);
bool ValidateAndroidTemporaryDocument(const std::filesystem::path &localPath,
                                      std::string &errorMessage);
bool CleanupAndroidTemporaryDocument(const std::filesystem::path &localPath,
                                     std::string &errorMessage);
void RegisterAndroidArchiveReference(const std::filesystem::path &path,
                                     const std::string &uri, bool refresh = false);
void DiscardAndroidArchiveReference(const std::filesystem::path &path,
                                    const std::string &newGrantUri = {});
void RegisterAndroidChartFolder(const std::filesystem::path &rootPath,
                                const std::string &treeUri);
class ChartRepository;
void RetireAndroidChartFolder(const std::filesystem::path &rootPath,
                              const std::string &treeUri);
bool AndroidTreeReleasesPending();
void ReleaseUnusedAndroidTrees(ChartRepository &repository,
                               const android_tree_access::ProfileUsers &users,
                               std::stop_token stop);
bool IsAndroidTreePath(const std::filesystem::path &path);
bool ExistsAndroidTreeFile(const std::filesystem::path &path,
                           std::string &errorMessage);
struct AndroidTreeChartFile {
  std::filesystem::path path;
  bool hasDocument = false;
};
// Visits on the calling thread. Returning false aborts the entire traversal.
bool VisitAndroidTreeChartFiles(
    const std::filesystem::path &rootPath,
    const std::function<bool(const AndroidTreeChartFile &)> &visit,
    std::string &errorMessage, const std::stop_token *stopToken = nullptr);
bool ListAndroidTreeTextFiles(const std::filesystem::path &directoryPath,
                              std::vector<std::filesystem::path> &files,
                              std::string &errorMessage);
bool ClearAndroidTreeTransientFileCache(std::string &errorMessage);
bool CacheAndroidTreeDirectory(const std::filesystem::path &directoryPath,
                               const std::vector<std::string> &requestedNames,
                               std::string &errorMessage);
bool ReadAndroidTreeFile(const std::filesystem::path &path,
                         std::vector<unsigned char> &bytes,
                         std::string &errorMessage);
std::optional<int> OpenAndroidTreeFileDescriptor(const std::filesystem::path &path,
                                                 std::string &errorMessage);
bool OpenAndroidDocumentsFolder(std::string &errorMessage);
bool OpenURLInAndroidBrowser(const std::string &url,
                             std::string &errorMessage);
bool DownloadURLTextAndroid(const std::string &url, std::string &body,
                            std::string &errorMessage,
                            AndroidDownloadCheckpoint checkpoint = nullptr,
                            AndroidDownloadPauseProbe pauseRequested = nullptr);
bool PostURLTextAndroid(const std::string &url, std::string &body,
                        std::string &errorMessage,
                        AndroidDownloadCheckpoint checkpoint = nullptr);
bool DownloadURLToFileAndroid(const std::string &url,
                              const std::filesystem::path &path,
                              std::atomic_bool &cancelled,
                              AndroidDownloadProgressCallback progressCallback,
                              std::string &errorMessage,
                              long *httpStatus = nullptr);
bool LoadAndroidNativeMusicStream(std::shared_ptr<music_stream::Source> source,
                                  const AndroidNativeMusicMetadata &metadata,
                                  std::string &errorMessage);
bool LoadAndroidNativeMusicFile(const std::string &filePath,
                                const AndroidNativeMusicMetadata &metadata,
                                std::string &errorMessage);
bool UpdateAndroidNativeMusicMetadata(
    const AndroidNativeMusicMetadata &metadata, std::string &errorMessage);
bool UpdateAndroidNativeMusicQueuePosition(int index, std::string &errorMessage);
bool UpdateAndroidNativeMusicQueue(const AndroidNativeMusicQueue &queue,
                                   std::string &errorMessage);
bool ApplyAndroidNativeMusicIntent(std::string &errorMessage);
bool PlayAndroidNativeMusic(std::string &errorMessage);
bool PauseAndroidNativeMusic(std::string &errorMessage);
bool StopAndroidNativeMusic(std::string &errorMessage);
bool UnloadAndroidNativeMusic(std::string &errorMessage);
bool SeekAndroidNativeMusic(long long positionMicros,
                            std::string &errorMessage);
bool SetAndroidNativeMusicPlaybackRate(int percent, bool timeStretch,
                                       std::string &errorMessage);
AndroidNativeMusicState GetAndroidNativeMusicState();
void RequestAndroidExternalActivityRenderPause();
void FinishAndroidExternalActivityRenderPause();
bool IsAndroidExternalActivityRenderPauseRequested();
void NotifyAndroidExternalActivityRenderPaused();
void SetAndroidRendererActive(bool active);
bool IsAndroidSurfaceRenderPauseRequested();
void NotifyAndroidSurfaceRenderPaused();

#endif
