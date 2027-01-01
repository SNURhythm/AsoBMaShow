#include "targets.h"
#include "AndroidNatives.h"

#if TARGET_OS_ANDROID

#include "StableHash.h"
#include "AppSettingsStore.h"
#include "nlohmann/json.hpp"
#include "ArchiveFile.h"
#include "archive/ArchiveReferenceRegistry.h"
#include "i18n/Localization.h"
#include <fcntl.h>
#include <sys/stat.h>
#include <thread>
#include "PlatformDocumentHandoff.h"
#include "platform/AndroidFilePublication.h"
#include <sys/syscall.h>
#include "skin/package/SkinDirectoryRename.h"
#include "audio/NativeMusicPlayer.h"
#include "audio/ProgressiveMusicSource.h"
#include "library/ChartLibraryTaskService.h"
#include "library/DocumentsLibraryRefresh.h"
#include "repositories/ChartRepository.h"
#include "platform/ScreenOrientation.h"
#include "platform/SDLApplicationRuntime.h"
#include "input/AndroidInputTimestamp.h"
#include "input/AndroidRawTouchInput.h"
#include "input/InputTimestamp.h"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_system.h>
#include <SDL3/SDL_timer.h>
#include <ares.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <jni.h>
#include <limits>
#include <mutex>
#include <optional>
#include <span>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
#include <vector>
#include <unistd.h>
#include <time.h>

extern "C" JNIEXPORT jint JNICALL
Java_com_snurhythm_asobmashow_AsoBMaShowActivity_nativeInitializeDns(
    JNIEnv *env, jclass, jobject connectivityManager) {
  // Called from loadLibraries(), before SDL starts native application workers.
  // c-ares owns a global reference to the application-context manager and asks
  // it for the current network's DNS servers whenever it creates a channel.
  static std::once_flag initialized;
  static int result = ARES_ENOTINITIALIZED;
  try {
    std::call_once(initialized, [&] {
      JavaVM *vm = nullptr;
      if (connectivityManager == nullptr || env->GetJavaVM(&vm) != JNI_OK) return;
      result = ares_library_init(ARES_LIB_INIT_ALL);
      if (result != ARES_SUCCESS) return;
      ares_library_init_jvm(vm);
      result = ares_library_init_android(connectivityManager);
      // Keep our library reference for the process lifetime: Activity teardown
      // must not clear c-ares JNI state while native HTTP workers still use it.
      if (result != ARES_SUCCESS) ares_library_cleanup();
    });
  } catch (...) {
    return ARES_ENOTINITIALIZED;
  }
  return result;
}

extern "C" JNIEXPORT void JNICALL
Java_com_snurhythm_asobmashow_AsoBMaShowSurface_nativeSetInputTimestamp(
    JNIEnv *, jclass, jlong uptimeNanos) {
  timespec now{};
  if (uptimeNanos <= 0 || clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
    input::android::setInputTimestamp(0, 0, 0);
    return;
  }
  const Uint64 nativeNow = static_cast<Uint64>(now.tv_sec) * 1'000'000'000ULL +
                           static_cast<Uint64>(now.tv_nsec);
  input::android::setInputTimestamp(static_cast<Uint64>(uptimeNanos), nativeNow,
                                    SDL_GetTicksNS());
}

extern "C" JNIEXPORT void JNICALL
Java_com_snurhythm_asobmashow_AsoBMaShowSurface_nativeOnRawTouch(
    JNIEnv *, jclass, jlong epoch, jint pointer, jint action, jfloat x, jfloat y,
    jlong uptimeNanos) {
  using namespace input::android;
  TouchPhase phase;
  switch (action) {
  case 0: phase = TouchPhase::Down; break;
  case 1: phase = TouchPhase::Up; break;
  case 2: phase = TouchPhase::Move; break;
  case 3: phase = TouchPhase::Cancel; break;
  default: return;
  }
  if (epoch <= 0 || pointer < 0 || uptimeNanos <= 0) return;
  // MotionEvent and CLOCK_MONOTONIC both exclude deep sleep. Anchor once so
  // simultaneous/historical samples retain a single clock epoch and order.
  static const input::TimestampEpochMapping mapping = [] {
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return input::TimestampEpochMapping{
        static_cast<std::uint64_t>(now.tv_sec) * 1'000'000ULL +
            static_cast<std::uint64_t>(now.tv_nsec) / 1000,
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count()};
  }();
  const auto timestampMicros =
      mapping.toSteadyMicros(static_cast<std::uint64_t>(uptimeNanos) / 1000);
  RawTouchRegistration::dispatch(static_cast<TouchEpoch>(epoch),
      {pointer, phase, x, y, timestampMicros});
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_snurhythm_asobmashow_AsoBMaShowSurface_nativeAcquireRawTouchGesture(
    JNIEnv *, jclass) {
  return static_cast<jlong>(input::android::RawTouchRegistration::activeEpoch());
}

std::optional<bool> AndroidAudioOutputIsBluetooth(int deviceId) {
  if (deviceId <= 0) return std::nullopt;
  auto *env = static_cast<JNIEnv *>(SDL_GetAndroidJNIEnv());
  if (!env) return std::nullopt;
  auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
  if (!activity) return std::nullopt;
  auto cls = env->GetObjectClass(activity);
  const auto method = cls ? env->GetMethodID(cls, "audioOutputBluetoothType", "(I)I") : nullptr;
  int result = -1;
  if (method) result = env->CallIntMethod(activity, method, deviceId);
  if (env->ExceptionCheck()) { env->ExceptionClear(); result = -1; }
  if (cls) env->DeleteLocalRef(cls);
  env->DeleteLocalRef(activity);
  return result < 0 ? std::nullopt : std::optional<bool>(result != 0);
}

namespace {

std::mutex gMusicStreamMutex;
struct MusicStreamHandle {
  std::shared_ptr<music_stream::Source> source;
  std::string readError;
};
std::unordered_map<jlong, MusicStreamHandle> gMusicStreams;
jlong gNextMusicStreamHandle = 1;

std::shared_ptr<music_stream::Source> musicStream(jlong handle) {
  std::lock_guard lock(gMusicStreamMutex);
  const auto found = gMusicStreams.find(handle);
  return found == gMusicStreams.end() ? nullptr : found->second.source;
}

void releaseMusicStream(jlong handle) {
  std::shared_ptr<music_stream::Source> source;
  {
    std::lock_guard lock(gMusicStreamMutex);
    const auto found = gMusicStreams.find(handle);
    if (found == gMusicStreams.end()) return;
    source = std::move(found->second.source);
    gMusicStreams.erase(found);
  }
  // Cancelling or destroying a source never holds the registry mutex.
  source->Cancel();
}

constexpr const char *kAndroidTreeSentinel = "@androidtree@";
constexpr const char *kErrorPrefix = "__ERROR__:";
constexpr const char *kSuccessResult = "__OK__";
constexpr const char *kPendingImportResult = "__PENDING_ARCHIVE_IMPORT__";

android_tree_access::Registry gAndroidTrees;
std::atomic_bool gRestoreTreeReleases{true};
std::mutex gExternalActivityPauseMutex;
std::condition_variable gExternalActivityPauseCv;
unsigned gExternalActivityPauseRequests = 0;
bool gExternalActivityPauseAcknowledged = false;
bool gAndroidRendererActive = false;
bool gAndroidSurfacePauseRequested = false;
bool gAndroidSurfacePauseAcknowledged = false;
constexpr Sint32 kExternalActivityPauseWakeCode = 0x41535050;
std::mutex gAndroidDocumentCommitMutex;
std::unordered_map<std::string, std::function<bool()>>
    gAndroidDocumentCommitHandlers;
struct DocumentPickerPause {
  std::string token;
  struct Entry {
    std::shared_ptr<PlatformDirectoryImportProgress> progress;
    bool paused = true;
  };
  static inline std::mutex mutex;
  static inline std::unordered_map<std::string, Entry> active;

  explicit DocumentPickerPause(std::uint64_t operationToken,
                               std::shared_ptr<PlatformDirectoryImportProgress> progress = {})
      : token(std::to_string(operationToken)) {
    {
      std::lock_guard lock(mutex);
      active.emplace(token, Entry{std::move(progress)});
    }
    RequestAndroidExternalActivityRenderPause();
  }

  DocumentPickerPause(const DocumentPickerPause &) = delete;
  DocumentPickerPause &operator=(const DocumentPickerPause &) = delete;

  ~DocumentPickerPause() {
    returned(token);
    std::lock_guard lock(mutex);
    active.erase(token);
  }

  static void returned(const std::string &token) {
    {
      std::lock_guard lock(mutex);
      const auto found = active.find(token);
      if (found == active.end() || !found->second.paused) return;
      found->second.paused = false;
    }
    FinishAndroidExternalActivityRenderPause();
  }
};
std::mutex gAndroidImportTasksMutex;
chart_library_tasks::ChartLibraryTaskService *gAndroidImportTasks = nullptr;

std::string pathToUtf8(const std::filesystem::path &path) {
  const auto value = path.u8string();
  return {reinterpret_cast<const char *>(value.data()), value.size()};
}

struct AndroidDownloadProgressBridge {
  std::atomic_bool *cancelled = nullptr;
  AndroidDownloadProgressCallback *progressCallback = nullptr;
  AndroidDownloadCheckpoint *checkpoint = nullptr;
  AndroidDownloadPauseProbe *pauseRequested = nullptr;
  long *httpStatus = nullptr;
};

std::mutex gAndroidDownloadProgressMutex;
std::unordered_map<jlong, AndroidDownloadProgressBridge *>
    gAndroidDownloadProgressBridges;
jlong gNextAndroidDownloadProgressToken = 1;

std::mutex gAndroidFolderPickerMutex;
std::unordered_map<std::string, std::stop_token> gAndroidFolderPickerStops;
std::uint64_t gNextAndroidFolderPickerToken = 1;

struct AndroidFolderPickerCancellation {
  explicit AndroidFolderPickerCancellation(std::stop_token stopToken) {
    std::lock_guard lock(gAndroidFolderPickerMutex);
    token = std::to_string(gNextAndroidFolderPickerToken++);
    gAndroidFolderPickerStops.emplace(token, stopToken);
  }

  ~AndroidFolderPickerCancellation() {
    std::lock_guard lock(gAndroidFolderPickerMutex);
    gAndroidFolderPickerStops.erase(token);
  }

  AndroidFolderPickerCancellation(const AndroidFolderPickerCancellation &) = delete;
  AndroidFolderPickerCancellation &operator=(const AndroidFolderPickerCancellation &) = delete;

  std::string token;
};

struct UniqueFd {
  explicit UniqueFd(int fd) : value(fd) {}
  ~UniqueFd() {
    if (value >= 0) {
      close(value);
    }
  }
  UniqueFd(const UniqueFd &) = delete;
  UniqueFd &operator=(const UniqueFd &) = delete;

  int value;
};

std::string sanitizePathComponent(std::string value) {
  for (char &c : value) {
    if (c == '/' || c == '\\' || c == '\0') {
      c = '_';
    }
  }
  if (value.empty()) {
    value = "Library";
  }
  return value;
}

std::filesystem::path makeAndroidTreeRootPath(const std::string &treeUri,
                                              const std::string &displayName) {
  return std::filesystem::path(kAndroidTreeSentinel) /
         stable_hash::hex64(stable_hash::fnv1a64(treeUri)) /
         sanitizePathComponent(displayName);
}

bool splitAndroidTreePath(const std::filesystem::path &path,
                          std::string &treeId,
                          std::filesystem::path &relativePath) {
  treeId.clear();
  relativePath.clear();
  std::vector<std::string> parts;
  for (const auto &part : path.lexically_normal()) {
    parts.push_back(part.generic_string());
  }
  if (parts.size() < 3 || parts[0] != kAndroidTreeSentinel ||
      parts[1].empty()) {
    return false;
  }
  treeId = parts[1];
  for (std::size_t i = 3; i < parts.size(); ++i) {
    relativePath /= parts[i];
  }
  return true;
}

void appendUtf8(std::string &output, std::uint32_t codePoint) {
  if (codePoint <= 0x7f) {
    output.push_back(static_cast<char>(codePoint));
  } else if (codePoint <= 0x7ff) {
    output.push_back(static_cast<char>(0xc0 | (codePoint >> 6)));
    output.push_back(static_cast<char>(0x80 | (codePoint & 0x3f)));
  } else if (codePoint <= 0xffff) {
    output.push_back(static_cast<char>(0xe0 | (codePoint >> 12)));
    output.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3f)));
    output.push_back(static_cast<char>(0x80 | (codePoint & 0x3f)));
  } else {
    output.push_back(static_cast<char>(0xf0 | (codePoint >> 18)));
    output.push_back(static_cast<char>(0x80 | ((codePoint >> 12) & 0x3f)));
    output.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3f)));
    output.push_back(static_cast<char>(0x80 | (codePoint & 0x3f)));
  }
}

std::string jstringToUtf8(JNIEnv *env, jstring value) {
  if (env == nullptr || value == nullptr) {
    return {};
  }
  const jsize length = env->GetStringLength(value);
  const jchar *chars = env->GetStringChars(value, nullptr);
  if (chars == nullptr) {
    return {};
  }
  std::string result;
  result.reserve(static_cast<std::size_t>(length) * 3);
  for (jsize index = 0; index < length; ++index) {
    std::uint32_t codePoint = chars[index];
    if (codePoint >= 0xd800 && codePoint <= 0xdbff) {
      if (index + 1 < length && chars[index + 1] >= 0xdc00 &&
          chars[index + 1] <= 0xdfff) {
        codePoint =
            0x10000 + ((codePoint - 0xd800) << 10) + (chars[++index] - 0xdc00);
      } else {
        codePoint = 0xfffd;
      }
    } else if (codePoint >= 0xdc00 && codePoint <= 0xdfff) {
      codePoint = 0xfffd;
    }
    appendUtf8(result, codePoint);
  }
  env->ReleaseStringChars(value, chars);
  return result;
}

jstring utf8ToJString(JNIEnv *env, const char *value) {
  if (env == nullptr) {
    return nullptr;
  }
  const auto *bytes =
      reinterpret_cast<const unsigned char *>(value != nullptr ? value : "");
  const std::size_t length =
      std::char_traits<char>::length(value != nullptr ? value : "");
  std::vector<jchar> utf16;
  utf16.reserve(length);
  for (std::size_t index = 0; index < length;) {
    std::uint32_t codePoint = 0xfffd;
    std::size_t count = 1;
    const unsigned char first = bytes[index];
    if (first <= 0x7f) {
      codePoint = first;
    } else if (first >= 0xc2 && first <= 0xdf && index + 1 < length &&
               (bytes[index + 1] & 0xc0) == 0x80) {
      codePoint = ((first & 0x1f) << 6) | (bytes[index + 1] & 0x3f);
      count = 2;
    } else if (first >= 0xe0 && first <= 0xef && index + 2 < length &&
               (bytes[index + 1] & 0xc0) == 0x80 &&
               (bytes[index + 2] & 0xc0) == 0x80) {
      const std::uint32_t candidate = ((first & 0x0f) << 12) |
                                      ((bytes[index + 1] & 0x3f) << 6) |
                                      (bytes[index + 2] & 0x3f);
      if (candidate >= 0x800 && !(candidate >= 0xd800 && candidate <= 0xdfff)) {
        codePoint = candidate;
        count = 3;
      }
    } else if (first >= 0xf0 && first <= 0xf4 && index + 3 < length &&
               (bytes[index + 1] & 0xc0) == 0x80 &&
               (bytes[index + 2] & 0xc0) == 0x80 &&
               (bytes[index + 3] & 0xc0) == 0x80) {
      const std::uint32_t candidate =
          ((first & 0x07) << 18) | ((bytes[index + 1] & 0x3f) << 12) |
          ((bytes[index + 2] & 0x3f) << 6) | (bytes[index + 3] & 0x3f);
      if (candidate >= 0x10000 && candidate <= 0x10ffff) {
        codePoint = candidate;
        count = 4;
      }
    }
    index += count;
    if (codePoint <= 0xffff) {
      utf16.push_back(static_cast<jchar>(codePoint));
    } else {
      codePoint -= 0x10000;
      utf16.push_back(static_cast<jchar>(0xd800 + (codePoint >> 10)));
      utf16.push_back(static_cast<jchar>(0xdc00 + (codePoint & 0x3ff)));
    }
  }
  static constexpr jchar empty = 0;
  return env->NewString(utf16.empty() ? &empty : utf16.data(),
                        static_cast<jsize>(utf16.size()));
}

bool clearPendingJavaException(JNIEnv *env, std::string &errorMessage) {
  if (env == nullptr || !env->ExceptionCheck()) {
    return false;
  }
  env->ExceptionDescribe();
  env->ExceptionClear();
  errorMessage = "Android Java call failed.";
  return true;
}

jlong registerAndroidDownloadProgressBridge(
    AndroidDownloadProgressBridge &bridge) {
  std::lock_guard<std::mutex> lock(gAndroidDownloadProgressMutex);
  const jlong token = gNextAndroidDownloadProgressToken++;
  if (gNextAndroidDownloadProgressToken <= 0) {
    gNextAndroidDownloadProgressToken = 1;
  }
  gAndroidDownloadProgressBridges[token] = &bridge;
  return token;
}

void unregisterAndroidDownloadProgressBridge(jlong token) {
  std::lock_guard<std::mutex> lock(gAndroidDownloadProgressMutex);
  gAndroidDownloadProgressBridges.erase(token);
}

AndroidDownloadProgressBridge *androidDownloadProgressBridge(jlong token) {
  std::lock_guard<std::mutex> lock(gAndroidDownloadProgressMutex);
  const auto it = gAndroidDownloadProgressBridges.find(token);
  return it == gAndroidDownloadProgressBridges.end() ? nullptr : it->second;
}

std::string callActivityStringMethod(const char *methodName,
                                     const char *signature,
                                     const char *argument,
                                     std::string &errorMessage) {
  errorMessage.clear();
  auto *env = static_cast<JNIEnv *>(SDL_GetAndroidJNIEnv());
  auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
  if (env == nullptr || activity == nullptr) {
    errorMessage = "Android activity is not available.";
    return {};
  }

  jclass activityClass = env->GetObjectClass(activity);
  if (activityClass == nullptr) {
    errorMessage = "Android activity class is not available.";
    env->DeleteLocalRef(activity);
    return {};
  }

  jmethodID method = env->GetMethodID(activityClass, methodName, signature);
  if (method == nullptr) {
    errorMessage = std::string("Android activity method missing: ") +
                   methodName;
    env->DeleteLocalRef(activityClass);
    env->DeleteLocalRef(activity);
    return {};
  }

  jstring javaArgument = nullptr;
  jobject javaResult = nullptr;
  if (argument != nullptr) {
    javaArgument = utf8ToJString(env, argument);
    javaResult = env->CallObjectMethod(activity, method, javaArgument);
  } else {
    javaResult = env->CallObjectMethod(activity, method);
  }

  if (clearPendingJavaException(env, errorMessage)) {
    if (javaArgument != nullptr) {
      env->DeleteLocalRef(javaArgument);
    }
    env->DeleteLocalRef(activityClass);
    env->DeleteLocalRef(activity);
    return {};
  }

  std::string result = jstringToUtf8(env, static_cast<jstring>(javaResult));
  if (javaResult != nullptr) {
    env->DeleteLocalRef(javaResult);
  }
  if (javaArgument != nullptr) {
    env->DeleteLocalRef(javaArgument);
  }
  env->DeleteLocalRef(activityClass);
  env->DeleteLocalRef(activity);
  return result;
}

std::string callActivityStringMethod2(const char *methodName,
                                      const char *signature,
                                      const char *argument1,
                                      const char *argument2,
                                      std::string &errorMessage) {
  errorMessage.clear();
  auto *env = static_cast<JNIEnv *>(SDL_GetAndroidJNIEnv());
  auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
  if (env == nullptr || activity == nullptr) {
    errorMessage = "Android activity is not available.";
    return {};
  }

  jclass activityClass = env->GetObjectClass(activity);
  if (activityClass == nullptr) {
    errorMessage = "Android activity class is not available.";
    env->DeleteLocalRef(activity);
    return {};
  }

  jmethodID method = env->GetMethodID(activityClass, methodName, signature);
  if (method == nullptr) {
    errorMessage = std::string("Android activity method missing: ") +
                   methodName;
    env->DeleteLocalRef(activityClass);
    env->DeleteLocalRef(activity);
    return {};
  }

  jstring javaArgument1 =
      utf8ToJString(env, argument1 != nullptr ? argument1 : "");
  jstring javaArgument2 =
      utf8ToJString(env, argument2 != nullptr ? argument2 : "");
  jobject javaResult =
      env->CallObjectMethod(activity, method, javaArgument1, javaArgument2);

  if (clearPendingJavaException(env, errorMessage)) {
    env->DeleteLocalRef(javaArgument1);
    env->DeleteLocalRef(javaArgument2);
    env->DeleteLocalRef(activityClass);
    env->DeleteLocalRef(activity);
    return {};
  }

  std::string result = jstringToUtf8(env, static_cast<jstring>(javaResult));
  if (javaResult != nullptr) {
    env->DeleteLocalRef(javaResult);
  }
  env->DeleteLocalRef(javaArgument1);
  env->DeleteLocalRef(javaArgument2);
  env->DeleteLocalRef(activityClass);
  env->DeleteLocalRef(activity);
  return result;
}

std::string callActivityStringMethod2Long(const char *methodName,
                                          const char *signature,
                                          const char *argument1,
                                          const char *argument2,
                                          jlong argument3,
                                          std::string &errorMessage) {
  errorMessage.clear();
  auto *env = static_cast<JNIEnv *>(SDL_GetAndroidJNIEnv());
  auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
  if (env == nullptr || activity == nullptr) {
    errorMessage = "Android activity is not available.";
    return {};
  }

  jclass activityClass = env->GetObjectClass(activity);
  if (activityClass == nullptr) {
    errorMessage = "Android activity class is not available.";
    env->DeleteLocalRef(activity);
    return {};
  }

  jmethodID method = env->GetMethodID(activityClass, methodName, signature);
  if (method == nullptr) {
    errorMessage = std::string("Android activity method missing: ") +
                   methodName;
    env->DeleteLocalRef(activityClass);
    env->DeleteLocalRef(activity);
    return {};
  }

  jstring javaArgument1 =
      utf8ToJString(env, argument1 != nullptr ? argument1 : "");
  jstring javaArgument2 =
      utf8ToJString(env, argument2 != nullptr ? argument2 : "");
  jobject javaResult = env->CallObjectMethod(
      activity, method, javaArgument1, javaArgument2, argument3);

  if (clearPendingJavaException(env, errorMessage)) {
    env->DeleteLocalRef(javaArgument1);
    env->DeleteLocalRef(javaArgument2);
    env->DeleteLocalRef(activityClass);
    env->DeleteLocalRef(activity);
    return {};
  }

  std::string result = jstringToUtf8(env, static_cast<jstring>(javaResult));
  if (javaResult != nullptr) {
    env->DeleteLocalRef(javaResult);
  }
  env->DeleteLocalRef(javaArgument1);
  env->DeleteLocalRef(javaArgument2);
  env->DeleteLocalRef(activityClass);
  env->DeleteLocalRef(activity);
  return result;
}

std::string callActivityStringMethodLong(const char *methodName,
                                         const char *signature,
                                         const char *argument,
                                         jlong longArgument,
                                         std::string &errorMessage) {
  errorMessage.clear();
  auto *env = static_cast<JNIEnv *>(SDL_GetAndroidJNIEnv());
  auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
  if (env == nullptr || activity == nullptr) {
    errorMessage = "Android activity is not available.";
    return {};
  }

  jclass activityClass = env->GetObjectClass(activity);
  if (activityClass == nullptr) {
    errorMessage = "Android activity class is not available.";
    env->DeleteLocalRef(activity);
    return {};
  }

  jmethodID method = env->GetMethodID(activityClass, methodName, signature);
  if (method == nullptr) {
    errorMessage = std::string("Android activity method missing: ") +
                   methodName;
    env->DeleteLocalRef(activityClass);
    env->DeleteLocalRef(activity);
    return {};
  }

  jstring javaArgument =
      utf8ToJString(env, argument != nullptr ? argument : "");
  jobject javaResult =
      env->CallObjectMethod(activity, method, javaArgument, longArgument);

  if (clearPendingJavaException(env, errorMessage)) {
    env->DeleteLocalRef(javaArgument);
    env->DeleteLocalRef(activityClass);
    env->DeleteLocalRef(activity);
    return {};
  }

  std::string result = jstringToUtf8(env, static_cast<jstring>(javaResult));
  if (javaResult != nullptr) {
    env->DeleteLocalRef(javaResult);
  }
  env->DeleteLocalRef(javaArgument);
  env->DeleteLocalRef(activityClass);
  env->DeleteLocalRef(activity);
  return result;
}

std::string
callActivityStringMethod4Long(const char *methodName, const char *signature,
                              const char *argument1, const char *argument2,
                              const char *argument3, const char *argument4,
                              jlong argument5, std::string &errorMessage) {
  errorMessage.clear();
  auto *env = static_cast<JNIEnv *>(SDL_GetAndroidJNIEnv());
  auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
  if (env == nullptr || activity == nullptr) {
    errorMessage = "Android activity is not available.";
    return {};
  }

  jclass activityClass = env->GetObjectClass(activity);
  if (activityClass == nullptr) {
    errorMessage = "Android activity class is not available.";
    env->DeleteLocalRef(activity);
    return {};
  }
  jmethodID method = env->GetMethodID(activityClass, methodName, signature);
  if (method == nullptr) {
    errorMessage =
        std::string("Android activity method missing: ") + methodName;
    env->DeleteLocalRef(activityClass);
    env->DeleteLocalRef(activity);
    return {};
  }

  jstring javaArguments[] = {
      utf8ToJString(env, argument1 != nullptr ? argument1 : ""),
      utf8ToJString(env, argument2 != nullptr ? argument2 : ""),
      utf8ToJString(env, argument3 != nullptr ? argument3 : ""),
      utf8ToJString(env, argument4 != nullptr ? argument4 : ""),
  };
  jobject javaResult = env->CallObjectMethod(activity, method, javaArguments[0],
                                             javaArguments[1], javaArguments[2],
                                             javaArguments[3], argument5);
  const bool exception = clearPendingJavaException(env, errorMessage);
  std::string result;
  if (!exception) {
    result = jstringToUtf8(env, static_cast<jstring>(javaResult));
  }
  if (javaResult != nullptr) {
    env->DeleteLocalRef(javaResult);
  }
  for (jstring argument : javaArguments) {
    if (argument != nullptr) {
      env->DeleteLocalRef(argument);
    }
  }
  env->DeleteLocalRef(activityClass);
  env->DeleteLocalRef(activity);
  return result;
}

std::optional<int> callActivityIntMethod2(const char *methodName,
                                          const char *signature,
                                          const char *argument1,
                                          const char *argument2,
                                          std::string &errorMessage) {
  errorMessage.clear();
  auto *env = static_cast<JNIEnv *>(SDL_GetAndroidJNIEnv());
  auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
  if (env == nullptr || activity == nullptr) {
    errorMessage = "Android activity is not available.";
    return std::nullopt;
  }

  jclass activityClass = env->GetObjectClass(activity);
  if (activityClass == nullptr) {
    errorMessage = "Android activity class is not available.";
    env->DeleteLocalRef(activity);
    return std::nullopt;
  }

  jmethodID method = env->GetMethodID(activityClass, methodName, signature);
  if (method == nullptr) {
    errorMessage = std::string("Android activity method missing: ") +
                   methodName;
    env->DeleteLocalRef(activityClass);
    env->DeleteLocalRef(activity);
    return std::nullopt;
  }

  jstring javaArgument1 =
      utf8ToJString(env, argument1 != nullptr ? argument1 : "");
  jstring javaArgument2 =
      utf8ToJString(env, argument2 != nullptr ? argument2 : "");
  const jint javaResult =
      env->CallIntMethod(activity, method, javaArgument1, javaArgument2);

  if (clearPendingJavaException(env, errorMessage)) {
    env->DeleteLocalRef(javaArgument1);
    env->DeleteLocalRef(javaArgument2);
    env->DeleteLocalRef(activityClass);
    env->DeleteLocalRef(activity);
    return std::nullopt;
  }

  env->DeleteLocalRef(javaArgument1);
  env->DeleteLocalRef(javaArgument2);
  env->DeleteLocalRef(activityClass);
  env->DeleteLocalRef(activity);
  return static_cast<int>(javaResult);
}

bool parseBridgeResult(const std::string &result, std::string &value,
                       std::string &errorMessage) {
  if (result.rfind(kErrorPrefix, 0) == 0) {
    errorMessage = result.substr(std::char_traits<char>::length(kErrorPrefix));
    return false;
  }
  if (result.empty()) {
    errorMessage = "Android operation was cancelled.";
    return false;
  }
  value = result;
  return true;
}

std::vector<std::string> splitLines(const std::string &value) {
  std::vector<std::string> lines;
  std::stringstream stream(value);
  std::string line;
  while (std::getline(stream, line)) {
    if (!line.empty()) {
      lines.push_back(std::move(line));
    }
  }
  return lines;
}

std::string sanitizeMusicPayloadField(std::string value) {
  std::replace(value.begin(), value.end(), '\n', ' ');
  std::replace(value.begin(), value.end(), '\r', ' ');
  std::replace(value.begin(), value.end(), '\t', ' ');
  return value;
}

std::string musicMetadataPayload(const AndroidNativeMusicMetadata &metadata) {
  return sanitizeMusicPayloadField(metadata.title) + "\n" +
         sanitizeMusicPayloadField(metadata.artist) + "\n" +
         sanitizeMusicPayloadField(metadata.album) + "\n" +
         sanitizeMusicPayloadField(metadata.artworkPath);
}

std::string musicQueuePayload(const AndroidNativeMusicQueue &queue) {
  std::ostringstream stream;
  for (std::size_t i = 0; i < queue.items.size(); ++i) {
    if (i > 0) {
      stream << '\n';
    }
    const auto &item = queue.items[i];
    stream << item.itemId << '\t'
           << sanitizeMusicPayloadField(item.metadata.title) << '\t'
           << sanitizeMusicPayloadField(item.metadata.artist) << '\t'
           << sanitizeMusicPayloadField(item.metadata.album) << '\t'
           << sanitizeMusicPayloadField(item.metadata.artworkPath) << '\t'
           << std::max(0LL, item.metadata.durationMicros);
  }
  return stream.str();
}

long long parseLongLongOrZero(const std::string &value) {
  try {
    return std::stoll(value);
  } catch (...) {
    return 0;
  }
}

} // namespace

void screen_orientation::apply(Mode mode, bool lockCurrent) {
  auto *env = static_cast<JNIEnv *>(SDL_GetAndroidJNIEnv());
  if (env == nullptr) return;
  auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
  if (activity == nullptr) return;
  jclass activityClass = env->GetObjectClass(activity);
  if (activityClass != nullptr) {
    jmethodID method = env->GetMethodID(activityClass, "setScreenOrientation", "(IZ)V");
    if (method != nullptr) {
      env->CallVoidMethod(activity, method, static_cast<jint>(mode),
                          lockCurrent ? JNI_TRUE : JNI_FALSE);
    }
    env->DeleteLocalRef(activityClass);
  }
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    SDL_Log("Could not apply Android screen orientation");
  }
  env->DeleteLocalRef(activity);
}

namespace {
std::mutex androidArchiveLifecycleMutex;
archive_source::Registry &androidArchiveSources() {
  static archive_source::Registry sources([](const std::string &uri) -> archive_source::Access {
    std::string error;
    const auto descriptor = callActivityIntMethod2("openArchiveFileDescriptor",
        "(Ljava/lang/String;Ljava/lang/String;)I", uri.c_str(), "", error);
    if (!descriptor || *descriptor < 0) return {{}, {}, error.empty() ? "Could not open archive source." : error};
    auto owner = std::shared_ptr<int>(new int(*descriptor), [](int *fd) { ::close(*fd); delete fd; });
    struct stat state{};
    if (::fstat(*descriptor, &state) != 0 || !S_ISREG(state.st_mode) ||
        ::lseek(*descriptor, 0, SEEK_SET) < 0) {
      return {{}, {}, "__STREAM_ONLY__:This provider does not support direct archive reads."};
    }
    const auto path = std::filesystem::path("/proc/self/fd") / std::to_string(*descriptor);
    // A fresh open, unlike dup(), owns an independent offset for every decoder.
    const int probe = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (probe < 0) return {{}, {}, "__STREAM_ONLY__:This provider cannot reopen archive readers."};
    ::close(probe);
    return {path, std::move(owner), {}};
  });
  return sources;
}
}

void RegisterAndroidArchiveReference(const std::filesystem::path &path,
                                     const std::string &uri, bool refresh) {
  std::lock_guard lock(androidArchiveLifecycleMutex);
  androidArchiveSources().registerSource(path, uri);
  if (refresh) androidArchiveSources().invalidate(path);
  archive_source::setResolver([](const auto &source) { return androidArchiveSources().acquire(source); });
}

void DiscardAndroidArchiveReference(const std::filesystem::path &path,
                                    const std::string &newGrantUri) {
  std::lock_guard lock(androidArchiveLifecycleMutex);
  const auto removedUri = androidArchiveSources().remove(path);
  const auto &uri = removedUri.empty() ? newGrantUri : removedUri;
  if (!uri.empty() && !androidArchiveSources().referencesUri(uri)) {
    std::string error;
    callActivityStringMethod("releaseArchivePermission", "(Ljava/lang/String;)Ljava/lang/String;",
                             uri.c_str(), error);
  }
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_snurhythm_asobmashow_AsoBMaShowActivity_nativeInspectArchiveImport(
    JNIEnv *env, jclass, jstring tokenValue, jstring pathValue, jstring uriValue) {
  try {
    const auto token = jstringToUtf8(env, tokenValue);
    const auto path = std::filesystem::path(jstringToUtf8(env, pathValue));
    const auto uri = jstringToUtf8(env, uriValue);
    if (!uri.empty()) {
      if (!archive_source::validReference(path)) return utf8ToJString(env, "__ERROR__:Invalid archive reference.");
      RegisterAndroidArchiveReference(path, uri);
    }
    const auto source = archive_source::resolve(path);
    if (!source) return utf8ToJString(env, (source.error.starts_with("__STREAM_ONLY__:")
        ? source.error : "__ERROR__:" + source.error).c_str());
    const auto checkpoint = [&] {
      for (;;) {
        int state;
        {
          std::lock_guard lock(gAndroidImportTasksMutex);
          state = gAndroidImportTasks ? gAndroidImportTasks->androidImportCopyState(token) : -1;
        }
        if (state != 0) return state > 0;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
      }
    };
    std::vector<archive_file::Entry> entries;
    std::string error;
    if (!archive_file::listEntriesBounded(path, entries, 1'000'000, &error, checkpoint))
      return utf8ToJString(env, ("__ERROR__:" + error).c_str());
    const bool solid = std::any_of(entries.begin(), entries.end(), [](const auto &entry) { return !entry.directory && entry.solid; });
    return utf8ToJString(env, solid ? "solid" : "non-solid");
  } catch (const std::exception &error) {
    return utf8ToJString(env, (std::string("__ERROR__:") + error.what()).c_str());
  } catch (...) {
    return utf8ToJString(env, "__ERROR__:Could not inspect archive.");
  }
}

extern "C" JNIEXPORT void JNICALL
Java_com_snurhythm_asobmashow_AsoBMaShowActivity_nativeDiscardArchiveImport(
    JNIEnv *env, jclass, jstring path, jstring grantUri) {
  try { DiscardAndroidArchiveReference(jstringToUtf8(env, path), jstringToUtf8(env, grantUri)); }
  catch (...) { SDL_Log("Could not retire archive import source"); }
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_snurhythm_asobmashow_AsoBMaShowActivity_nativeArchiveImportText(
    JNIEnv *env, jclass, jstring key) {
  return utf8ToJString(env, i18n::tr(jstringToUtf8(env, key)).c_str());
}

void RegisterAndroidImportTasks(chart_library_tasks::ChartLibraryTaskService &tasks) {
  std::lock_guard lock(gAndroidImportTasksMutex);
  gAndroidImportTasks = &tasks;
}

void UnregisterAndroidImportTasks(chart_library_tasks::ChartLibraryTaskService &tasks) {
  std::lock_guard lock(gAndroidImportTasksMutex);
  if (gAndroidImportTasks == &tasks) {
    tasks.cancelAndroidImports();
    gAndroidImportTasks = nullptr;
  }
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_snurhythm_asobmashow_AsoBMaShowActivity_nativeRefreshDocumentsLibrary(
    JNIEnv *, jclass) {
  std::lock_guard lock(gAndroidImportTasksMutex);
  if (gAndroidImportTasks == nullptr) return 0;
  try {
    const auto id = chart_library_tasks::enqueueDocumentsLibraryRefresh(
        *gAndroidImportTasks, ChartRepository::DefaultBmsFolderPath());
    if (id != 0) {
      SDL_Log("Android Documents library refresh queued: %llu", static_cast<unsigned long long>(id));
    }
    return static_cast<jlong>(id);
  } catch (...) {
    return 0;
  }
}

extern "C" JNIEXPORT jint JNICALL
Java_com_snurhythm_asobmashow_AsoBMaShowActivity_nativeDocumentsRefreshStatus(
    JNIEnv *, jclass, jlong taskId) {
  std::lock_guard lock(gAndroidImportTasksMutex);
  if (gAndroidImportTasks == nullptr) return -1;
  try {
    for (const auto &task : gAndroidImportTasks->snapshot().tasks) {
      if (task.id != static_cast<std::uint64_t>(taskId)) continue;
      if (task.status == chart_library_tasks::TaskStatus::Complete) return 1;
      if (task.status == chart_library_tasks::TaskStatus::Failed) return -1;
      return 0;
    }
  } catch (...) {
  }
  return -1;
}

extern "C" JNIEXPORT jint JNICALL
Java_com_snurhythm_asobmashow_AsoBMaShowActivity_nativeBeginChartImport(
    JNIEnv *env, jclass, jstring token, jboolean folder, jboolean moveSource) {
  std::lock_guard lock(gAndroidImportTasksMutex);
  if (gAndroidImportTasks == nullptr) {
    return 0;
  }
  return gAndroidImportTasks->beginAndroidImport(jstringToUtf8(env, token),
                                                folder == JNI_TRUE, moveSource == JNI_TRUE) ? 1 : -1;
}

extern "C" JNIEXPORT void JNICALL
Java_com_snurhythm_asobmashow_AsoBMaShowActivity_nativeChartImportProgress(
    JNIEnv *env, jclass, jstring token, jint files, jint totalFiles,
    jlong bytes, jlong totalBytes, jstring name, jint phase) {
  std::lock_guard lock(gAndroidImportTasksMutex);
  if (gAndroidImportTasks == nullptr) return;
  try {
    gAndroidImportTasks->updateAndroidImportProgress(jstringToUtf8(env, token),
        files, totalFiles, bytes > 0 ? static_cast<std::uint64_t>(bytes) : 0,
        totalBytes, jstringToUtf8(env, name), phase);
  } catch (...) {
    SDL_Log("Could not publish Android import progress");
  }
}

extern "C" JNIEXPORT jint JNICALL
Java_com_snurhythm_asobmashow_AsoBMaShowActivity_nativeChartImportCopyState(
    JNIEnv *env, jclass, jstring token) {
  std::lock_guard lock(gAndroidImportTasksMutex);
  return gAndroidImportTasks == nullptr
             ? -1
             : gAndroidImportTasks->androidImportCopyState(jstringToUtf8(env, token));
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_snurhythm_asobmashow_AsoBMaShowActivity_nativeFinishChartImport(
    JNIEnv *env, jclass, jstring token, jboolean folder, jstring path,
    jstring error, jstring retainedError, jstring archiveUri, jboolean newGrant) {
  try {
    const auto sourcePath = std::filesystem::path(jstringToUtf8(env, path));
    const auto uri = jstringToUtf8(env, archiveUri);
    std::shared_ptr<chart_library_tasks::AndroidArchiveImportOwner> owner;
    if (folder != JNI_TRUE && archive_source::isReference(sourcePath)) {
      owner = std::make_shared<chart_library_tasks::AndroidArchiveImportOwner>();
      owner->cleanup = [sourcePath, grant = newGrant == JNI_TRUE ? uri : std::string{}](bool retained) {
        if (!retained) DiscardAndroidArchiveReference(sourcePath, grant);
      };
    }
    std::lock_guard lock(gAndroidImportTasksMutex);
    return gAndroidImportTasks != nullptr && gAndroidImportTasks->finishAndroidImport(
        jstringToUtf8(env, token), folder == JNI_TRUE, sourcePath,
        jstringToUtf8(env, error), jstringToUtf8(env, retainedError), uri,
        newGrant == JNI_TRUE, std::move(owner)) ? JNI_TRUE : JNI_FALSE;
  } catch (...) { return JNI_FALSE; }
}

extern "C" JNIEXPORT void JNICALL
Java_com_snurhythm_asobmashow_AsoBMaShowActivity_nativeDownloadUrlToFileResponse(
    JNIEnv *, jclass, jlong progressToken, jint statusCode) {
  std::lock_guard lock(gAndroidDownloadProgressMutex);
  const auto found = gAndroidDownloadProgressBridges.find(progressToken);
  if (found != gAndroidDownloadProgressBridges.end() &&
      found->second->httpStatus != nullptr) {
    *found->second->httpStatus = statusCode;
  }
}

extern "C" JNIEXPORT void JNICALL
Java_com_snurhythm_asobmashow_AsoBMaShowActivity_nativeDownloadUrlToFileProgress(
    JNIEnv *, jclass, jlong progressToken, jlong downloadedBytes,
    jlong totalBytes) {
  AndroidDownloadProgressCallback *progressCallback = nullptr;
  if (AndroidDownloadProgressBridge *bridge =
          androidDownloadProgressBridge(progressToken);
      bridge != nullptr) {
    progressCallback = bridge->progressCallback;
  }
  if (progressCallback == nullptr || !*progressCallback) {
    return;
  }
  (*progressCallback)(downloadedBytes > 0
                          ? static_cast<std::uint64_t>(downloadedBytes)
                          : 0,
                      totalBytes > 0 ? static_cast<std::uint64_t>(totalBytes)
                                     : 0);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_snurhythm_asobmashow_AsoBMaShowActivity_nativeDownloadUrlToFileCancelled(
    JNIEnv *, jclass, jlong progressToken) {
  if (AndroidDownloadProgressBridge *bridge =
          androidDownloadProgressBridge(progressToken);
      bridge != nullptr && bridge->cancelled != nullptr &&
      bridge->cancelled->load()) {
    return JNI_TRUE;
  }
  return JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_snurhythm_asobmashow_AsoBMaShowActivity_nativeChartFolderPickerCancelled(
    JNIEnv *env, jclass, jstring cancellationToken) {
  const std::string token = jstringToUtf8(env, cancellationToken);
  std::lock_guard lock(gAndroidFolderPickerMutex);
  const auto found = gAndroidFolderPickerStops.find(token);
  return found == gAndroidFolderPickerStops.end() || found->second.stop_requested()
             ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_snurhythm_asobmashow_AsoBMaShowActivity_nativeDownloadUrlTextCheckpoint(
    JNIEnv *, jclass, jlong checkpointToken) {
  AndroidDownloadCheckpoint *checkpoint = nullptr;
  if (AndroidDownloadProgressBridge *bridge =
          androidDownloadProgressBridge(checkpointToken);
      bridge != nullptr) {
    checkpoint = bridge->checkpoint;
  }
  return checkpoint == nullptr || !*checkpoint || (*checkpoint)() ? JNI_TRUE
                                                                  : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_snurhythm_asobmashow_AsoBMaShowActivity_nativeDownloadUrlTextPauseRequested(
    JNIEnv *, jclass, jlong checkpointToken) {
  AndroidDownloadPauseProbe *pauseRequested = nullptr;
  if (AndroidDownloadProgressBridge *bridge =
          androidDownloadProgressBridge(checkpointToken);
      bridge != nullptr) {
    pauseRequested = bridge->pauseRequested;
  }
  return pauseRequested != nullptr && *pauseRequested && (*pauseRequested)()
             ? JNI_TRUE
             : JNI_FALSE;
}

extern "C" JNIEXPORT jint JNICALL
Java_com_snurhythm_asobmashow_AndroidMusicStream_read(
    JNIEnv *env, jclass, jlong handle, jlong firstFrame, jshortArray samples) {
  auto source = musicStream(handle);
  if (!source) return -2;
  if (firstFrame < 0 || samples == nullptr) return -3;
  const jsize size = env->GetArrayLength(samples);
  if (size < 2 || size > 8192 || size % music_stream::kChannels != 0) return -3;
  try {
    thread_local std::array<short, 8192> scratch;
    auto buffer = std::span(scratch).first(static_cast<std::size_t>(size));
    const auto result = source->ReadFrames(static_cast<std::uint64_t>(firstFrame), buffer);
    switch (result.status) {
    case music_stream::ReadStatus::Data:
      if (result.frames > buffer.size() / music_stream::kChannels) return -3;
      env->SetShortArrayRegion(samples, 0,
          static_cast<jsize>(result.frames * music_stream::kChannels), buffer.data());
      return env->ExceptionCheck() ? -3 : static_cast<jint>(result.frames);
    case music_stream::ReadStatus::Pending: return 0;
    case music_stream::ReadStatus::End: return -1;
    case music_stream::ReadStatus::Cancelled: return -2;
    case music_stream::ReadStatus::Error: {
      std::lock_guard lock(gMusicStreamMutex);
      if (const auto found = gMusicStreams.find(handle); found != gMusicStreams.end())
        found->second.readError = result.error;
      return -3;
    }
    }
  } catch (...) { return -3; }
  return -3;
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_snurhythm_asobmashow_AndroidMusicStream_duration(
    JNIEnv *, jclass, jlong handle) {
  auto source = musicStream(handle);
  if (!source) return 0;
  try { return static_cast<jlong>(std::min<std::uint64_t>(
      source->GetState().durationFrames, std::numeric_limits<jlong>::max())); }
  catch (...) { return 0; }
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_snurhythm_asobmashow_AndroidMusicStream_error(
    JNIEnv *env, jclass, jlong handle) {
  auto source = musicStream(handle);
  std::string message = "Music preparation failed.";
  {
    std::lock_guard lock(gMusicStreamMutex);
    if (const auto found = gMusicStreams.find(handle); found != gMusicStreams.end()
        && !found->second.readError.empty()) message = found->second.readError;
  }
  try {
    if (source) {
      auto state = source->GetState();
      if (!state.error.empty()) message = std::move(state.error);
    }
  } catch (...) { }
  return utf8ToJString(env, message.c_str());
}

extern "C" JNIEXPORT void JNICALL
Java_com_snurhythm_asobmashow_AndroidMusicStream_enable(
    JNIEnv *, jclass, jlong handle, jboolean enabled) {
  if (auto source = musicStream(handle)) source->SetRenderingEnabled(enabled == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_com_snurhythm_asobmashow_AndroidMusicStream_seek(
    JNIEnv *, jclass, jlong handle, jlong firstFrame) {
  if (auto source = musicStream(handle))
    source->RequestSeek(static_cast<std::uint64_t>(std::max<jlong>(0, firstFrame)));
}

extern "C" JNIEXPORT void JNICALL
Java_com_snurhythm_asobmashow_AndroidMusicStream_release(
    JNIEnv *, jclass, jlong handle) {
  releaseMusicStream(handle);
}

extern "C" JNIEXPORT void JNICALL
Java_com_snurhythm_asobmashow_AndroidMusicStream_reportError(
    JNIEnv *env, jclass, jstring message) {
  native_music_player::NotifyPlaybackError(jstringToUtf8(env, message));
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_snurhythm_asobmashow_AsoBMaShowActivity_nativeMusicWantsPlayback(JNIEnv *, jclass) {
  return native_music_player::RequestedPlaybackIntent() == native_music_player::PlaybackIntent::Play
             ? JNI_TRUE
             : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_snurhythm_asobmashow_AsoBMaShowActivity_nativeMusicControlEvent(
    JNIEnv *env, jclass, jstring eventName) {
  const std::string event = jstringToUtf8(env, eventName);
  if (event == "pause") {
    native_music_player::SetPlaybackIntent(native_music_player::PlaybackIntent::Pause);
  } else if (event == "stop") {
    native_music_player::SetPlaybackIntent(native_music_player::PlaybackIntent::Stop);
  } else if (event == "play") {
    native_music_player::SetPlaybackIntent(native_music_player::PlaybackIntent::Play);
  } else if (event == "previous") {
    native_music_player::NotifyControlEvent(
        native_music_player::ControlEvent::Previous);
  } else if (event == "next") {
    native_music_player::NotifyControlEvent(
        native_music_player::ControlEvent::Next);
  } else if (event == "finished") {
    native_music_player::NotifyControlEvent(
        native_music_player::ControlEvent::Finished);
  }
}

// Android's public Os.fcntlInt is unavailable before API 30. Use the same
// descriptor for the advisory lock, empty-file check and append-only writes.
// O_APPEND avoids overwriting bytes from a writer that ignores the lock.
static bool prepareDocumentExport(int descriptor) {
  struct flock lock {};
  lock.l_type = F_WRLCK;
  lock.l_whence = SEEK_SET;
  struct stat status {};
  const int flags = ::fcntl(descriptor, F_GETFL);
  if (flags < 0 || ::fcntl(descriptor, F_SETLK, &lock) != 0 ||
      ::fstat(descriptor, &status) != 0 || !S_ISREG(status.st_mode) ||
      status.st_size != 0 || ::fcntl(descriptor, F_SETFL, flags | O_APPEND) != 0) {
    return false;
  }
  const int prepared = ::fcntl(descriptor, F_GETFL);
  return prepared >= 0 && (prepared & O_APPEND) != 0;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_snurhythm_asobmashow_AsoBMaShowActivity_nativePrepareDocumentExport(
    JNIEnv *, jclass, jint descriptor) {
  return prepareDocumentExport(descriptor) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_snurhythm_asobmashow_AsoBMaShowActivity_nativeCommitDocumentHandoff(
    JNIEnv *env, jclass, jstring operationToken) {
  const std::string token = jstringToUtf8(env, operationToken);
  std::function<bool()> commitHandler;
  {
    std::lock_guard lock(gAndroidDocumentCommitMutex);
    const auto found = gAndroidDocumentCommitHandlers.find(token);
    if (found == gAndroidDocumentCommitHandlers.end()) {
      return JNI_FALSE;
    }
    commitHandler = found->second;
  }
  try {
    return commitHandler && commitHandler() ? JNI_TRUE : JNI_FALSE;
  } catch (...) {
    return JNI_FALSE;
  }
}

std::string GetAndroidExternalFilesDir() {
  // Application publishes the exact canonical container used by Files before
  // SDL starts. Never fall through to a different profile root on disconnect.
  static const std::string container = [] {
    const char *value = std::getenv("ASOBMSHOW_DOCUMENTS_CONTAINER");
    if (value == nullptr || *value != '/') {
      throw std::runtime_error("Android Documents storage is unavailable.");
    }
    return std::string(value);
  }();
  return container;
}

std::string GetAndroidInternalFilesDir() {
  if (const char *internal = SDL_GetAndroidInternalStoragePath();
      internal != nullptr && internal[0] != '\0') {
    return internal;
  }

  std::string callError;
  const std::string result = callActivityStringMethod(
      "getInternalFilesDirPath", "()Ljava/lang/String;", nullptr, callError);
  if (callError.empty() && !result.empty() &&
      result.rfind(kErrorPrefix, 0) != 0) {
    return result;
  }
  return {};
}

bool ShareAndroidResultImage(const std::string &path, const std::string &text,
                             std::string &error) {
  const auto message = callActivityStringMethod2(
      "shareResultImage", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;",
      path.c_str(), text.c_str(), error);
  if (!error.empty()) return false;
  error = message;
  return error.empty();
}

std::string GetAndroidCacheDir() {
  const char *cache = SDL_GetAndroidCachePath();
  if (cache == nullptr || cache[0] == '\0') return {};
  // Preserve the Java bridge's canonical private-container path and fail-closed
  // behavior. SDL caches the Context.getCacheDir() lookup for this process.
  std::error_code error;
  const auto directory = std::filesystem::canonical(cache, error);
  return error ? std::string{} : directory.string();
}

std::string GetAndroidPreferredLanguageTags() {
  std::string callError;
  const std::string result = callActivityStringMethod(
      "getPreferredLanguageTags", "()Ljava/lang/String;", nullptr, callError);
  if (!callError.empty()) {
    auto *env = static_cast<JNIEnv *>(SDL_GetAndroidJNIEnv());
    if (env != nullptr && env->ExceptionCheck()) env->ExceptionClear();
    return {};
  }
  return result;
}

std::optional<std::string> ConvertAndroidMs932ToUtf8(std::string_view value) {
  auto *env = static_cast<JNIEnv *>(SDL_GetAndroidJNIEnv());
  if (env == nullptr ||
      value.size() > static_cast<std::size_t>(std::numeric_limits<jsize>::max())) {
    return std::nullopt;
  }
  jbyteArray bytes = env->NewByteArray(static_cast<jsize>(value.size()));
  jclass stringClass = env->FindClass("java/lang/String");
  jstring charset = env->NewStringUTF("MS932");
  if (bytes == nullptr || stringClass == nullptr || charset == nullptr) {
    env->ExceptionClear();
    if (bytes != nullptr) env->DeleteLocalRef(bytes);
    if (stringClass != nullptr) env->DeleteLocalRef(stringClass);
    if (charset != nullptr) env->DeleteLocalRef(charset);
    return std::nullopt;
  }
  env->SetByteArrayRegion(
      bytes, 0, static_cast<jsize>(value.size()),
      reinterpret_cast<const jbyte *>(value.data()));
  const jmethodID constructor =
      env->GetMethodID(stringClass, "<init>", "([BLjava/lang/String;)V");
  jobject decoded = constructor != nullptr
                        ? env->NewObject(stringClass, constructor, bytes, charset)
                        : nullptr;
  std::optional<std::string> result;
  if (!env->ExceptionCheck() && decoded != nullptr) {
    result = jstringToUtf8(env, static_cast<jstring>(decoded));
  } else {
    env->ExceptionClear();
  }
  if (decoded != nullptr) env->DeleteLocalRef(decoded);
  env->DeleteLocalRef(charset);
  env->DeleteLocalRef(stringClass);
  env->DeleteLocalRef(bytes);
  return result;
}

bool AndroidBuildHasManageExternalStorage() {
  std::string callError;
  const std::string result = callActivityStringMethod(
      "hasManageExternalStorageBuildVariant", "()Ljava/lang/String;", nullptr,
      callError);
  return callError.empty() && result == "1";
}

bool PickAndroidChartFolder(std::filesystem::path &rootPath,
                            std::string &treeUri,
                            std::string &errorMessage,
                            std::stop_token stopToken) {
  rootPath.clear();
  treeUri.clear();
  if (stopToken.stop_requested()) return false;
  AndroidFolderPickerCancellation cancellation(stopToken);
  RequestAndroidExternalActivityRenderPause();
  struct ExternalActivityPauseReset {
    ~ExternalActivityPauseReset() { FinishAndroidExternalActivityRenderPause(); }
  } externalActivityPauseReset;

  {
    std::string permissionError;
    const std::string permissionResult = callActivityStringMethod(
        "ensureManageExternalStorageAccess", "(Ljava/lang/String;)Ljava/lang/String;",
        cancellation.token.c_str(),
        permissionError);
    if (stopToken.stop_requested() || permissionResult == "__CANCELLED__") {
      return false;
    }
    if (!permissionError.empty()) {
      SDL_Log("Android all-files permission request failed: %s",
              permissionError.c_str());
    } else if (permissionResult.rfind(kErrorPrefix, 0) == 0) {
      SDL_Log("Android all-files permission unavailable: %s",
              permissionResult
                  .substr(std::char_traits<char>::length(kErrorPrefix))
                  .c_str());
    }
  }

  std::string callError;
  const std::string result =
      callActivityStringMethod("pickChartFolder", "(Ljava/lang/String;)Ljava/lang/String;",
                               cancellation.token.c_str(), callError);
  if (stopToken.stop_requested() || result == "__CANCELLED__") return false;
  if (!callError.empty()) {
    errorMessage = callError;
    return false;
  }
  std::string value;
  if (!parseBridgeResult(result, value, errorMessage)) {
    return false;
  }
  const std::size_t separator = value.find('\n');
  const auto secondSeparator = separator == std::string::npos
                                   ? std::string::npos
                                   : value.find('\n', separator + 1);
  if (separator == 0 || secondSeparator == std::string::npos ||
      value.find('\0') != std::string::npos) {
    errorMessage = "Android folder picker returned invalid data.";
    return false;
  }
  const std::filesystem::path directPath(value.substr(secondSeparator + 1));
  if (!directPath.empty()) {
    if (!directPath.is_absolute()) {
      errorMessage = "Android folder picker returned a relative storage path.";
      return false;
    }
    rootPath = directPath.lexically_normal();
    return true;
  }
  treeUri = value.substr(0, separator);
  const auto displayName = value.substr(separator + 1, secondSeparator - separator - 1);
  const auto proposed = makeAndroidTreeRootPath(treeUri, displayName);
  rootPath = gAndroidTrees.remember(proposed.parent_path().filename().string(),
                                    treeUri, proposed, true);
  if (rootPath.empty()) {
    errorMessage = "Android folder conflicts with an existing registration.";
    return false;
  }
  return true;
}

bool PickAndroidArchiveForImport(std::filesystem::path &archivePath,
                                 std::string &errorMessage,
                                 std::stop_token stopToken) {
  archivePath.clear();
  if (stopToken.stop_requested()) return false;
  AndroidFolderPickerCancellation cancellation(stopToken);
  RequestAndroidExternalActivityRenderPause();
  struct ExternalActivityPauseReset {
    ~ExternalActivityPauseReset() { FinishAndroidExternalActivityRenderPause(); }
  } externalActivityPauseReset;

  std::string callError;
  const std::string result = callActivityStringMethod(
      "pickArchiveForImport", "(Ljava/lang/String;)Ljava/lang/String;",
      cancellation.token.c_str(), callError);
  if (stopToken.stop_requested() || result == "__CANCELLED__") return false;
  if (!callError.empty()) {
    errorMessage = callError;
    return false;
  }
  std::string value;
  if (!parseBridgeResult(result, value, errorMessage)) {
    return false;
  }
  if (value == kPendingImportResult) {
    archivePath.clear();
    return true;
  }
  archivePath = std::filesystem::path(value).lexically_normal();
  return true;
}

bool PickAndroidFolderForImport(std::filesystem::path &folderPath,
                                std::string &errorMessage, bool moveSource,
                                std::stop_token stopToken) {
  folderPath.clear();
  if (stopToken.stop_requested()) return false;
  AndroidFolderPickerCancellation cancellation(stopToken);
  RequestAndroidExternalActivityRenderPause();
  struct ExternalActivityPauseReset {
    ~ExternalActivityPauseReset() { FinishAndroidExternalActivityRenderPause(); }
  } externalActivityPauseReset;

  std::string callError;
  const std::string result = callActivityStringMethod2(
      "pickFolderForImport", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;",
      moveSource ? "move" : "copy", cancellation.token.c_str(), callError);
  if (stopToken.stop_requested() || result == "__CANCELLED__") return false;
  if (!callError.empty()) {
    errorMessage = callError;
    return false;
  }
  std::string value;
  if (!parseBridgeResult(result, value, errorMessage)) {
    return false;
  }
  if (value == kPendingImportResult) {
    folderPath.clear();
    return true;
  }
  folderPath = std::filesystem::path(value).lexically_normal();
  return true;
}

bool RegisterAndroidDocumentHandoff(std::uint64_t operationToken,
                                    std::string &errorMessage) {
  const auto tokenText = std::to_string(operationToken);
  const std::string result = callActivityStringMethod(
      "registerDocumentHandoff", "(Ljava/lang/String;)Ljava/lang/String;",
      tokenText.c_str(), errorMessage);
  if (!errorMessage.empty()) {
    return false;
  }
  if (result == kSuccessResult) {
    return true;
  }
  errorMessage =
      result.rfind(kErrorPrefix, 0) == 0
          ? result.substr(std::char_traits<char>::length(kErrorPrefix))
          : "Android could not register the document handoff.";
  return false;
}

void RetireAndroidDocumentHandoff(std::uint64_t operationToken) {
  const auto tokenText = std::to_string(operationToken);
  std::string ignoredError;
  (void)callActivityStringMethod("retireDocumentHandoff",
                                 "(Ljava/lang/String;)Ljava/lang/String;",
                                 tokenText.c_str(), ignoredError);
}

bool RegisterAndroidDocumentCommit(std::uint64_t operationToken,
                                   std::function<bool()> commitHandler) {
  if (!commitHandler) {
    return false;
  }
  std::lock_guard lock(gAndroidDocumentCommitMutex);
  return gAndroidDocumentCommitHandlers
      .emplace(std::to_string(operationToken), std::move(commitHandler))
      .second;
}

void UnregisterAndroidDocumentCommit(std::uint64_t operationToken) {
  std::lock_guard lock(gAndroidDocumentCommitMutex);
  gAndroidDocumentCommitHandlers.erase(std::to_string(operationToken));
}

extern "C" JNIEXPORT void JNICALL
Java_com_snurhythm_asobmashow_AsoBMaShowActivity_nativeDocumentPickerReturned(
    JNIEnv *env, jclass, jstring token) {
  DocumentPickerPause::returned(jstringToUtf8(env, token));
}

static void splitDocumentImportName(std::string &result, std::string *originalSourceName) {
  const auto separator = result.find('\n');
  if (!result.empty() && result.front() == '/' && separator != std::string::npos) {
    if (originalSourceName) *originalSourceName = result.substr(separator + 1);
    result.resize(separator);
  }
}

std::string ImportAndroidDocument(std::uint64_t operationToken,
                                  const std::string &mimeType,
                                  std::uint64_t maxBytes,
                                  std::string *originalSourceName) {
  DocumentPickerPause pause(operationToken);
  std::string callError;
  const auto &tokenText = pause.token;
  std::string result = callActivityStringMethod2Long(
      "importDocument",
      "(Ljava/lang/String;Ljava/lang/String;J)Ljava/lang/String;",
      tokenText.c_str(), mimeType.c_str(), static_cast<jlong>(maxBytes),
      callError);
  if (!callError.empty()) {
    return std::string(kErrorPrefix) + callError;
  }
  splitDocumentImportName(result, originalSourceName);
  return result.empty() ? std::string(kErrorPrefix) +
                              "Android document import returned no result."
                        : result;
}

std::shared_ptr<void> ReserveAndroidStorageSubtrees(
    const std::vector<std::filesystem::path> &paths, std::string &error) {
  auto *env = static_cast<JNIEnv *>(SDL_GetAndroidJNIEnv());
  auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
  if (!env || !activity) { error = "Android storage service is unavailable."; return {}; }
  jclass activityClass = env->GetObjectClass(activity);
  jclass stringClass = env->FindClass("java/lang/String");
  jmethodID method = activityClass ? env->GetMethodID(activityClass,
      "reserveStorageSubtrees", "([Ljava/lang/String;)Ljava/lang/AutoCloseable;") : nullptr;
  jobjectArray array = stringClass ? env->NewObjectArray(static_cast<jsize>(paths.size()), stringClass, nullptr) : nullptr;
  bool complete = array && method;
  if (complete) {
    for (std::size_t i = 0; i < paths.size() && !env->ExceptionCheck(); ++i) {
      auto value = utf8ToJString(env, pathToUtf8(paths[i]).c_str());
      if (!value || env->ExceptionCheck()) {
        if (value) env->DeleteLocalRef(value);
        complete = false;
        break;
      }
      env->SetObjectArrayElement(array, static_cast<jsize>(i), value);
      env->DeleteLocalRef(value);
    }
  }
  jobject lease = complete && !env->ExceptionCheck() ? env->CallObjectMethod(activity, method, array) : nullptr;
  jobject retained = lease && !env->ExceptionCheck() ? env->NewGlobalRef(lease) : nullptr;
  if (env->ExceptionCheck()) env->ExceptionClear();
  if (lease && !retained) {
    jclass type = env->GetObjectClass(lease);
    jmethodID close = type ? env->GetMethodID(type, "close", "()V") : nullptr;
    if (close) env->CallVoidMethod(lease, close);
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (type) env->DeleteLocalRef(type);
  }
  if (lease) env->DeleteLocalRef(lease);
  if (array) env->DeleteLocalRef(array);
  if (stringClass) env->DeleteLocalRef(stringClass);
  if (activityClass) env->DeleteLocalRef(activityClass);
  env->DeleteLocalRef(activity);
  if (!retained) { error = "A document writer or import is using this folder, or folder access is unavailable."; return {}; }
  return std::shared_ptr<void>(retained, [](void *value) {
    auto *jni = static_cast<JNIEnv *>(SDL_GetAndroidJNIEnv());
    if (!jni) return;
    auto object = static_cast<jobject>(value);
    jclass type = jni->GetObjectClass(object);
    jmethodID close = type ? jni->GetMethodID(type, "close", "()V") : nullptr;
    if (close) jni->CallVoidMethod(object, close);
    if (jni->ExceptionCheck()) jni->ExceptionClear();
    if (type) jni->DeleteLocalRef(type);
    jni->DeleteGlobalRef(object);
  });
}

namespace {
template <typename Rename>
int withDocumentsMutationLock(Rename &&rename) {
  auto *env = static_cast<JNIEnv *>(SDL_GetAndroidJNIEnv());
  auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
  if (env == nullptr || activity == nullptr) {
    errno = EIO;
    return -1;
  }
  jclass activityClass = env->GetObjectClass(activity);
  jmethodID method = activityClass == nullptr ? nullptr : env->GetMethodID(
      activityClass, "getDocumentsMutationLock", "()Ljava/lang/Object;");
  jobject monitor = method == nullptr ? nullptr : env->CallObjectMethod(activity, method);
  if (activityClass) env->DeleteLocalRef(activityClass);
  env->DeleteLocalRef(activity);
  if (env->ExceptionCheck() || monitor == nullptr) {
    env->ExceptionClear();
    if (monitor) env->DeleteLocalRef(monitor);
    errno = EIO;
    return -1;
  }
  if (env->MonitorEnter(monitor) != JNI_OK) {
    if (env->ExceptionCheck()) env->ExceptionClear();
    env->DeleteLocalRef(monitor);
    errno = EIO;
    return -1;
  }
  // Release the monitor even if path allocation or canonicalization throws.
  struct MonitorScope {
    JNIEnv *env;
    jobject monitor;
    ~MonitorScope() { env->MonitorExit(monitor); env->DeleteLocalRef(monitor); }
  } scope{env, monitor};
  return rename();
}
} // namespace

namespace android_file {
bool renameNoReplace(const std::filesystem::path &from,
                     const std::filesystem::path &to, std::error_code &error) {
  error.clear();
  const int result = withDocumentsMutationLock([&] {
    if (::syscall(SYS_renameat2, AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), 1) == 0) return 0;
    const int failure = errno;
    if (failure != EINVAL && failure != EOPNOTSUPP && failure != ENOSYS) {
      error = std::error_code(failure, std::generic_category());
      return -1;
    }
    // Do not extend the check-then-rename fallback to arbitrary all-files
    // folders: their writers do not participate in our JVM monitor.
    const auto roots = publicationRoots(SDL_GetAndroidSDKVersion(),
        GetAndroidExternalFilesDir(), GetAndroidInternalFilesDir());
    return renameUnderMutationLock(from, to, roots, error) ? 0 : -1;
  });
  if (result != 0 && !error) error = std::make_error_code(std::errc::io_error);
  return result == 0;
}
} // namespace android_file

namespace skin {
int renameAndroidSkinDirectoryWithMutationLock(int sourceParent,
                                               const char *sourceName,
                                               int destinationParent,
                                               const char *destinationName) noexcept {
  int renameError = EIO;
  const int result = withDocumentsMutationLock([&] {
    const int renamed = skinRenameDirectoryUnderMutationLock(
        sourceParent, sourceName, destinationParent, destinationName);
    renameError = errno;
    return renamed;
  });
  errno = renameError;
  return result;
}
} // namespace skin

extern "C" JNIEXPORT void JNICALL
Java_com_snurhythm_asobmashow_AsoBMaShowActivity_nativeSkinDirectoryImportProgress(
    JNIEnv *env, jclass, jstring token, jlong bytes, jlong files) {
  std::lock_guard lock(DocumentPickerPause::mutex);
  const auto found = DocumentPickerPause::active.find(jstringToUtf8(env, token));
  if (found == DocumentPickerPause::active.end()) return;
  auto &bridge = found->second;
  if (bridge.progress) {
    bridge.progress->completedBytes.store(std::max<jlong>(0, bytes));
    bridge.progress->completedFiles.store(std::max<jlong>(0, files));
    bridge.progress->started.store(true, std::memory_order_release);
  }
}

std::string ImportAndroidDirectory(std::uint64_t operationToken,
                                   std::uint64_t maxBytes, std::uint64_t maxFiles,
                                   std::uint64_t maxDepth, std::uint64_t maxPathBytes,
                                   std::uint64_t maxRegularFileBytes,
                                   std::string *originalSourceName,
                                   std::shared_ptr<PlatformDirectoryImportProgress> progress) {
  DocumentPickerPause pause(operationToken, std::move(progress));
  const auto &tokenText = pause.token;
  const auto limits = std::to_string(maxBytes) + "," + std::to_string(maxFiles) +
                      "," + std::to_string(maxDepth) + "," +
                      std::to_string(maxPathBytes) + "," +
                      std::to_string(maxRegularFileBytes);
  std::string callError;
  auto result = callActivityStringMethod2(
      "importDirectory", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;",
      tokenText.c_str(), limits.c_str(), callError);
  if (!callError.empty()) {
    return std::string(kErrorPrefix) + callError;
  }
  splitDocumentImportName(result, originalSourceName);
  return result.empty() ? std::string(kErrorPrefix) +
                              "Android folder import returned no result."
                        : result;
}

std::string ExportAndroidDocument(std::uint64_t operationToken,
                                  const std::filesystem::path &localPath,
                                  const std::string &mimeType,
                                  const std::string &suggestedName,
                                  std::uint64_t maxBytes) {
  DocumentPickerPause pause(operationToken);
  std::string callError;
  const auto &tokenText = pause.token;
  const std::string pathText = pathToUtf8(localPath);
  const std::string result = callActivityStringMethod4Long(
      "exportDocument",
      "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;"
      "Ljava/lang/String;J)Ljava/lang/String;",
      tokenText.c_str(), pathText.c_str(), mimeType.c_str(),
      suggestedName.c_str(), static_cast<jlong>(maxBytes), callError);
  if (!callError.empty()) {
    return std::string(kErrorPrefix) + callError;
  }
  return result.empty() ? std::string(kErrorPrefix) +
                              "Android document export returned no result."
                        : result;
}

void CancelAndroidDocument(std::uint64_t operationToken) {
  const auto tokenText = std::to_string(operationToken);
  std::string ignoredError;
  (void)callActivityStringMethod("cancelDocumentHandoff",
                                 "(Ljava/lang/String;)Ljava/lang/String;",
                                 tokenText.c_str(), ignoredError);
}

bool ValidateAndroidTemporaryDocument(const std::filesystem::path &localPath,
                                      std::string &errorMessage) {
  const std::string pathText = pathToUtf8(localPath);
  const std::string result = callActivityStringMethod(
      "validateDocumentHandoffImport", "(Ljava/lang/String;)Ljava/lang/String;",
      pathText.c_str(), errorMessage);
  if (!errorMessage.empty()) {
    return false;
  }
  if (result == kSuccessResult) {
    return true;
  }
  errorMessage =
      result.rfind(kErrorPrefix, 0) == 0
          ? result.substr(std::char_traits<char>::length(kErrorPrefix))
          : "Android rejected temporary document ownership.";
  return false;
}

bool CleanupAndroidTemporaryDocument(const std::filesystem::path &localPath,
                                     std::string &errorMessage) {
  const std::string pathText = pathToUtf8(localPath);
  const std::string result = callActivityStringMethod(
      "cleanupDocumentHandoffImport", "(Ljava/lang/String;)Ljava/lang/String;",
      pathText.c_str(), errorMessage);
  if (!errorMessage.empty()) {
    return false;
  }
  if (result == kSuccessResult) {
    return true;
  }
  errorMessage =
      result.rfind(kErrorPrefix, 0) == 0
          ? result.substr(std::char_traits<char>::length(kErrorPrefix))
          : "Android could not clean up the temporary document.";
  return false;
}

bool ValidateAndroidTemporaryDirectory(const std::filesystem::path &localPath,
                                      std::string &errorMessage) {
  const std::string pathText = pathToUtf8(localPath);
  const std::string result = callActivityStringMethod(
      "validateDirectoryHandoffImport", "(Ljava/lang/String;)Ljava/lang/String;",
      pathText.c_str(), errorMessage);
  if (!errorMessage.empty()) {
    return false;
  }
  if (result == kSuccessResult) {
    return true;
  }
  errorMessage =
      result.rfind(kErrorPrefix, 0) == 0
          ? result.substr(std::char_traits<char>::length(kErrorPrefix))
          : "Android rejected temporary directory ownership.";
  return false;
}

bool CleanupAndroidTemporaryDirectory(const std::filesystem::path &localPath,
                                     std::string &errorMessage) {
  const std::string pathText = pathToUtf8(localPath);
  const std::string result = callActivityStringMethod(
      "cleanupDirectoryHandoffImport", "(Ljava/lang/String;)Ljava/lang/String;",
      pathText.c_str(), errorMessage);
  if (!errorMessage.empty()) {
    return false;
  }
  if (result == kSuccessResult) {
    return true;
  }
  errorMessage =
      result.rfind(kErrorPrefix, 0) == 0
          ? result.substr(std::char_traits<char>::length(kErrorPrefix))
          : "Android could not clean up the temporary directory.";
  return false;
}

void RegisterAndroidChartFolder(const std::filesystem::path &rootPath,
                                const std::string &treeUri) {
  std::string treeId;
  std::filesystem::path relativePath;
  if (!splitAndroidTreePath(rootPath, treeId, relativePath) ||
      !relativePath.empty() || treeUri.empty()) {
    return;
  }
  gAndroidTrees.remember(treeId, treeUri, rootPath);
}

void RetireAndroidChartFolder(const std::filesystem::path &rootPath,
                              const std::string &treeUri) {
  std::string id;
  std::filesystem::path relative;
  if (splitAndroidTreePath(rootPath, id, relative) && relative.empty() &&
      id == stable_hash::hex64(stable_hash::fnv1a64(treeUri))) {
    std::string error;
    const auto result = callActivityStringMethod2("deferTreePermissionRelease",
        "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;",
        treeUri.c_str(), rootPath.generic_string().c_str(), error);
    if (!error.empty() || result != kSuccessResult)
      SDL_Log("Could not persist pending Android tree cleanup");
    gAndroidTrees.retire(id, treeUri);
  }
}

bool AndroidTreeReleasesPending() {
  return gRestoreTreeReleases.load() || gAndroidTrees.pending();
}

void ReleaseUnusedAndroidTrees(ChartRepository &repository,
                               const android_tree_access::ProfileUsers &users,
                               std::stop_token stop) {
  if (gRestoreTreeReleases.load()) {
    std::string error;
    const auto encoded = callActivityStringMethod("pendingTreePermissionReleases",
        "()Ljava/lang/String;", nullptr, error);
    const auto pending = nlohmann::json::parse(encoded, nullptr, false);
    if (!error.empty() || !pending.is_object()) return;
    for (const auto &[uri, saved] : pending.items()) {
      if (!saved.is_string() || !uri.starts_with("content://")) continue;
      const std::filesystem::path root(saved.get<std::string>());
      std::filesystem::path relative;
      std::string id;
      if (!splitAndroidTreePath(root, id, relative) || !relative.empty() ||
          id != stable_hash::hex64(stable_hash::fnv1a64(uri))) continue;
      // The journal identifies candidates only. Check all current users again.
      gAndroidTrees.remember(id, uri, root);
      gAndroidTrees.retire(id, uri);
    }
    gRestoreTreeReleases = false;
  }
  if (!gAndroidTrees.pending()) return;
  auto session = repository.OpenSession();
  if (!session) return;
  for (const auto &candidate : gAndroidTrees.candidates()) {
    if (stop.stop_requested()) return;
    if (!session->FolderBookmarkUnused(candidate.uri) ||
        !android_tree_access::profilesAllowRelease(candidate, users,
            [&](const auto &path) -> std::optional<AppSettings> {
              if (stop.stop_requested()) return {};
              auto loaded = AppSettingsStore::Load(path);
              if (loaded.status != AppSettingsLoadStatus::Loaded || !loaded.diagnostics.empty())
                return {};
              return std::move(loaded.settings);
            }))
      continue;
    // Do not race a picker adopting an existing grant before registering it.
    std::lock_guard pickerLock(gAndroidFolderPickerMutex);
    if (!gAndroidFolderPickerStops.empty() || stop.stop_requested()) return;
    gAndroidTrees.release(candidate, [&] {
      std::string error;
      const auto result = callActivityStringMethod("releaseTreePermission",
          "(Ljava/lang/String;)Ljava/lang/String;", candidate.uri.c_str(), error);
      return error.empty() && result == kSuccessResult;
    });
  }
}

bool IsAndroidTreePath(const std::filesystem::path &path) {
  std::string treeId;
  std::filesystem::path relativePath;
  return splitAndroidTreePath(path, treeId, relativePath);
}

bool ExistsAndroidTreeFile(const std::filesystem::path &path,
                           std::string &errorMessage) {
  std::string treeId;
  std::filesystem::path relativePath;
  if (!splitAndroidTreePath(path, treeId, relativePath) ||
      relativePath.empty()) {
    errorMessage = "Android file path is invalid.";
    return false;
  }
  const auto treeUri = gAndroidTrees.acquire(treeId);
  if (!treeUri) {
    errorMessage = "Android file permission is not registered.";
    return false;
  }

  std::string callError;
  const std::string result = callActivityStringMethod2(
      "existsTreeFile", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;",
      treeUri->c_str(), relativePath.generic_string().c_str(), callError);
  if (!callError.empty()) {
    errorMessage = callError;
    return false;
  }
  std::string value;
  if (!parseBridgeResult(result, value, errorMessage)) {
    return false;
  }
  return value == "1";
}

namespace {

// Java calls back synchronously on the scanner thread. Never hand a native
// pointer to Java or hold a registry lock while the visitor queues work.
struct ChartTreeVisit;
thread_local ChartTreeVisit *activeChartTreeVisit = nullptr;

struct ChartTreeVisit {
  const std::string prefix;
  const std::function<bool(const AndroidTreeChartFile &)> &visit;
  const std::stop_token *stopToken;
  const char *error = nullptr;

  ChartTreeVisit(std::string prefix,
                 const std::function<bool(const AndroidTreeChartFile &)> &visit,
                 const std::stop_token *stopToken)
      : prefix(std::move(prefix)), visit(visit), stopToken(stopToken) {
    activeChartTreeVisit = this;
  }

  ChartTreeVisit(const ChartTreeVisit &) = delete;
  ChartTreeVisit &operator=(const ChartTreeVisit &) = delete;
  ~ChartTreeVisit() { activeChartTreeVisit = previous; }

  bool stopped() const {
    return error || (stopToken && stopToken->stop_requested());
  }

private:
  ChartTreeVisit *previous = activeChartTreeVisit;
};

} // namespace

extern "C" JNIEXPORT jboolean JNICALL
Java_com_snurhythm_asobmashow_AsoBMaShowActivity_nativeChartScanCancelled(
    JNIEnv *, jclass) {
  return !activeChartTreeVisit || activeChartTreeVisit->stopped();
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_snurhythm_asobmashow_AsoBMaShowActivity_nativeVisitChartFile(
    JNIEnv *env, jclass, jstring relativePath, jboolean hasDocument) {
  auto *scan = activeChartTreeVisit;
  if (!scan || scan->stopped()) return JNI_FALSE;
  try {
    // Only native code supplies the authorized prefix. Compare the full path
    // so even a leading "../" in the relative part fails validation.
    const std::string name = scan->prefix + jstringToUtf8(env, relativePath);
    std::filesystem::path path(name);
    if (name.find('\0') != std::string::npos ||
        name.find_first_of("\\\n") != std::string::npos ||
        !path.has_filename() || path.lexically_normal().native() != name) {
      scan->error = "Invalid Android chart listing.";
    } else if (!scan->visit({.path = std::move(path),
                             .hasDocument = hasDocument == JNI_TRUE})) {
      scan->error = "Scan cancelled.";
    }
  } catch (...) {
    // No C++ exception may cross the JNI boundary.
    scan->error = "Android chart visitor failed.";
  }
  return !scan->stopped();
}

bool VisitAndroidTreeChartFiles(
    const std::filesystem::path &rootPath,
    const std::function<bool(const AndroidTreeChartFile &)> &visit,
    std::string &errorMessage, const std::stop_token *stopToken) {
  std::string treeId;
  std::filesystem::path relativePath;
  if (!splitAndroidTreePath(rootPath, treeId, relativePath) ||
      !relativePath.empty()) {
    errorMessage = "Android chart folder path is invalid.";
    return false;
  }
  const auto treeUri = gAndroidTrees.acquire(treeId);
  if (!treeUri) {
    errorMessage = "Android chart folder permission is not registered.";
    return false;
  }
  if (stopToken && stopToken->stop_requested()) {
    errorMessage = "Scan cancelled.";
    return false;
  }
  auto prefix = rootPath.generic_string();
  if (!prefix.ends_with('/')) prefix.push_back('/');
  ChartTreeVisit scan(std::move(prefix), visit, stopToken);
  const auto result = callActivityStringMethod(
      "visitChartFiles", "(Ljava/lang/String;)Ljava/lang/String;",
      treeUri->c_str(), errorMessage);
  if (!errorMessage.empty()) return false;
  if (scan.stopped()) {
    errorMessage = scan.error ? scan.error : "Scan cancelled.";
    return false;
  }
  if (result == kSuccessResult) return true;
  errorMessage = result.starts_with(kErrorPrefix)
                     ? result.substr(std::char_traits<char>::length(kErrorPrefix))
                     : "Invalid Android chart scan result.";
  return false;
}

bool ListAndroidTreeTextFiles(const std::filesystem::path &directoryPath,
                              std::vector<std::filesystem::path> &files,
                              std::string &errorMessage) {
  files.clear();
  std::string treeId;
  std::filesystem::path relativePath;
  if (!splitAndroidTreePath(directoryPath, treeId, relativePath)) {
    errorMessage = "Android directory path is invalid.";
    return false;
  }
  const auto uri = gAndroidTrees.acquire(treeId);
  if (!uri) { errorMessage = "Android directory permission is not registered."; return false; }
  const auto result = callActivityStringMethod2(
      "listTreeTextFiles", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;",
      uri->c_str(), relativePath.generic_string().c_str(), errorMessage);
  std::string value;
  if (!errorMessage.empty() || !parseBridgeResult(result, value, errorMessage)) return false;
  const auto names = nlohmann::json::parse(value, nullptr, false);
  if (!names.is_array() || names.size() > 1025) {
    errorMessage = "Invalid Android readme listing.";
    return false;
  }
  for (const auto &item : names) {
    if (!item.is_string()) { files.clear(); return false; }
    const auto name = item.get<std::string>();
    if (name.empty() || name == "." || name == ".." || name.find_first_of("/\\") != std::string::npos) {
      files.clear(); errorMessage = "Invalid Android readme filename."; return false;
    }
    files.push_back(directoryPath / std::filesystem::u8path(name));
  }
  return true;
}

bool ClearAndroidTreeTransientFileCache(std::string &errorMessage) {
  std::string callError;
  const std::string result = callActivityStringMethod(
      "clearTransientTreeFileCache", "()Ljava/lang/String;", nullptr,
      callError);
  if (!callError.empty()) {
    errorMessage = callError;
    return false;
  }
  std::string value;
  return parseBridgeResult(result, value, errorMessage);
}

bool CacheAndroidTreeDirectory(const std::filesystem::path &directoryPath,
                               const std::vector<std::string> &requestedNames,
                               std::string &errorMessage) {
  std::string treeId;
  std::filesystem::path relativePath;
  if (!splitAndroidTreePath(directoryPath, treeId, relativePath)) {
    errorMessage = "Android directory path is invalid.";
    return false;
  }
  const auto treeUri = gAndroidTrees.acquire(treeId);
  if (!treeUri) {
    errorMessage = "Android directory permission is not registered.";
    return false;
  }

  auto paths = nlohmann::json::array({relativePath.generic_string()});
  for (const auto &name : requestedNames) paths.push_back(name);
  const auto encoded = paths.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
  std::string callError;
  const std::string result = callActivityStringMethod2(
      "cacheTreeDirectory", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;",
      treeUri->c_str(), encoded.c_str(), callError);
  if (!callError.empty()) {
    errorMessage = callError;
    return false;
  }
  std::string ignored;
  return parseBridgeResult(result, ignored, errorMessage);
}

bool ReadAndroidTreeFile(const std::filesystem::path &path,
                         std::vector<unsigned char> &bytes,
                         std::string &errorMessage) {
  bytes.clear();
  const auto fd = OpenAndroidTreeFileDescriptor(path, errorMessage);
  if (!fd.has_value()) {
    return false;
  }

  UniqueFd fdGuard(*fd);
  std::array<unsigned char, 64 * 1024> buffer{};
  while (true) {
    const ssize_t readCount = read(fdGuard.value, buffer.data(), buffer.size());
    if (readCount > 0) {
      bytes.insert(bytes.end(), buffer.begin(),
                   buffer.begin() + static_cast<std::ptrdiff_t>(readCount));
      continue;
    }
    if (readCount == 0) {
      return true;
    }
    if (errno == EINTR) {
      continue;
    }
    errorMessage = "Android file descriptor read failed.";
    bytes.clear();
    return false;
  }
}

std::optional<int> OpenAndroidTreeFileDescriptor(const std::filesystem::path &path,
                                                 std::string &errorMessage) {
  std::string treeId;
  std::filesystem::path relativePath;
  if (!splitAndroidTreePath(path, treeId, relativePath) ||
      relativePath.empty()) {
    errorMessage = "Android file path is invalid.";
    return std::nullopt;
  }
  const auto treeUri = gAndroidTrees.acquire(treeId);
  if (!treeUri) {
    errorMessage = "Android file permission is not registered.";
    return std::nullopt;
  }

  std::string callError;
  const auto fd = callActivityIntMethod2(
      "openTreeFileDescriptor", "(Ljava/lang/String;Ljava/lang/String;)I",
      treeUri->c_str(), relativePath.generic_string().c_str(), callError);
  if (!callError.empty()) {
    errorMessage = callError;
    return std::nullopt;
  }
  if (!fd.has_value() || *fd < 0) {
    errorMessage = "Android file descriptor open failed.";
    return std::nullopt;
  }
  return fd;
}

bool OpenAndroidDocumentsFolder(std::string &errorMessage) {
  std::string callError;
  const auto result = callActivityStringMethod(
      "openDocumentsFolder", "()Ljava/lang/String;", nullptr, callError);
  if (!callError.empty()) {
    errorMessage = callError;
    return false;
  }
  std::string ignored;
  return parseBridgeResult(result, ignored, errorMessage);
}

bool OpenURLInAndroidBrowser(const std::string &url,
                             std::string &errorMessage) {
  std::string callError;
  const std::string result =
      callActivityStringMethod("openExternalUrl", "(Ljava/lang/String;)"
                                                  "Ljava/lang/String;",
                               url.c_str(), callError);
  if (!callError.empty()) {
    errorMessage = callError;
    return false;
  }
  std::string ignored;
  return parseBridgeResult(result, ignored, errorMessage);
}

bool DownloadURLTextAndroid(const std::string &url, std::string &body,
                            std::string &errorMessage,
                            AndroidDownloadCheckpoint checkpoint,
                            AndroidDownloadPauseProbe pauseRequested) {
  body.clear();
  AndroidDownloadProgressBridge bridge;
  jlong checkpointToken = 0;
  if (checkpoint || pauseRequested) {
    bridge.checkpoint = &checkpoint;
    bridge.pauseRequested = &pauseRequested;
    checkpointToken = registerAndroidDownloadProgressBridge(bridge);
  }
  struct CheckpointBridgeCleanup {
    jlong token;
    ~CheckpointBridgeCleanup() {
      if (token != 0) unregisterAndroidDownloadProgressBridge(token);
    }
  } cleanup{checkpointToken};

  std::string callError;
  const std::string result = callActivityStringMethodLong(
      "downloadUrlText", "(Ljava/lang/String;J)Ljava/lang/String;",
      url.c_str(), checkpointToken, callError);
  if (!callError.empty()) {
    errorMessage = callError;
    return false;
  }
  return parseBridgeResult(result, body, errorMessage);
}

bool PostURLTextAndroid(const std::string &url, std::string &body,
                        std::string &errorMessage,
                        AndroidDownloadCheckpoint checkpoint) {
  body.clear();
  AndroidDownloadProgressBridge bridge;
  jlong checkpointToken = 0;
  if (checkpoint) {
    bridge.checkpoint = &checkpoint;
    checkpointToken = registerAndroidDownloadProgressBridge(bridge);
  }
  struct CheckpointBridgeCleanup {
    jlong token;
    ~CheckpointBridgeCleanup() {
      if (token != 0) unregisterAndroidDownloadProgressBridge(token);
    }
  } cleanup{checkpointToken};

  std::string callError;
  const std::string result = callActivityStringMethodLong(
      "postUrlText", "(Ljava/lang/String;J)Ljava/lang/String;",
      url.c_str(), checkpointToken, callError);
  if (!callError.empty()) {
    errorMessage = callError;
    return false;
  }
  return parseBridgeResult(result, body, errorMessage);
}

bool DownloadURLToFileAndroid(const std::string &url,
                              const std::filesystem::path &path,
                              std::atomic_bool &cancelled,
                              AndroidDownloadProgressCallback progressCallback,
                              std::string &errorMessage,
                              long *httpStatus) {
  if (httpStatus != nullptr) {
    *httpStatus = 0;
  }
  AndroidDownloadProgressBridge bridge{.cancelled = &cancelled,
                                       .progressCallback = &progressCallback,
                                       .httpStatus = httpStatus};
  const jlong progressToken = registerAndroidDownloadProgressBridge(bridge);
  struct ProgressBridgeCleanup {
    jlong token;
    ~ProgressBridgeCleanup() {
      unregisterAndroidDownloadProgressBridge(token);
    }
  } cleanup{progressToken};

  std::string callError;
  const std::string pathText = pathToUtf8(path);
  const std::string result = callActivityStringMethod2Long(
      "downloadUrlToFile",
      "(Ljava/lang/String;Ljava/lang/String;J)Ljava/lang/String;", url.c_str(),
      pathText.c_str(), progressToken, callError);
  if (!callError.empty()) {
    errorMessage = callError;
    return false;
  }
  std::string ignored;
  return parseBridgeResult(result, ignored, errorMessage);
}

bool LoadAndroidNativeMusicStream(std::shared_ptr<music_stream::Source> source,
                                  const AndroidNativeMusicMetadata &metadata,
                                  std::string &errorMessage) {
  if (!source) {
    errorMessage = "No music stream was supplied.";
    return false;
  }
  jlong handle;
  {
    std::lock_guard lock(gMusicStreamMutex);
    if (gNextMusicStreamHandle == std::numeric_limits<jlong>::max()) {
      errorMessage = "Music stream handles exhausted.";
      return false;
    }
    handle = gNextMusicStreamHandle++;
    gMusicStreams.emplace(handle, MusicStreamHandle{std::move(source), {}});
  }
  const std::string payload = musicMetadataPayload(metadata);
  const std::string handleText = std::to_string(handle);
  std::string callError;
  const auto result = callActivityStringMethod2Long(
      "loadNativeMusicStream",
      "(Ljava/lang/String;Ljava/lang/String;J)Ljava/lang/String;",
      handleText.c_str(), payload.c_str(), metadata.durationMicros, callError);
  std::string ignored;
  if (callError.empty() && parseBridgeResult(result, ignored, errorMessage)) return true;
  if (!callError.empty()) errorMessage = callError;
  releaseMusicStream(handle);
  return false;
}

bool LoadAndroidNativeMusicFile(const std::string &filePath,
                                const AndroidNativeMusicMetadata &metadata,
                                std::string &errorMessage) {
  const std::string payload = musicMetadataPayload(metadata);
  std::string callError;
  const std::string result = callActivityStringMethod2Long(
      "loadNativeMusic",
      "(Ljava/lang/String;Ljava/lang/String;J)Ljava/lang/String;",
      filePath.c_str(), payload.c_str(), metadata.durationMicros, callError);
  if (!callError.empty()) {
    errorMessage = callError;
    return false;
  }
  std::string ignored;
  return parseBridgeResult(result, ignored, errorMessage);
}

bool UpdateAndroidNativeMusicMetadata(
    const AndroidNativeMusicMetadata &metadata, std::string &errorMessage) {
  const std::string payload = musicMetadataPayload(metadata);
  std::string callError;
  const std::string result = callActivityStringMethodLong(
      "updateNativeMusicMetadata", "(Ljava/lang/String;J)Ljava/lang/String;",
      payload.c_str(), metadata.durationMicros, callError);
  if (!callError.empty()) {
    errorMessage = callError;
    return false;
  }
  std::string ignored;
  return parseBridgeResult(result, ignored, errorMessage);
}

bool UpdateAndroidNativeMusicQueuePosition(int index, std::string &errorMessage) {
  std::string callError;
  const auto result = callActivityStringMethod("updateNativeMusicQueuePosition",
      "(Ljava/lang/String;)Ljava/lang/String;", std::to_string(index).c_str(), callError);
  if (!callError.empty()) {
    errorMessage = callError;
    return false;
  }
  std::string ignored;
  return parseBridgeResult(result, ignored, errorMessage);
}

bool UpdateAndroidNativeMusicQueue(const AndroidNativeMusicQueue &queue,
                                   std::string &errorMessage) {
  const std::string payload = musicQueuePayload(queue);
  std::string callError;
  const std::string result = callActivityStringMethod2Long(
      "updateNativeMusicQueue",
      "(Ljava/lang/String;Ljava/lang/String;J)Ljava/lang/String;",
      queue.title.c_str(), payload.c_str(),
      static_cast<jlong>(queue.currentIndex), callError);
  if (!callError.empty()) {
    errorMessage = callError;
    return false;
  }
  std::string ignored;
  return parseBridgeResult(result, ignored, errorMessage);
}

static bool playAndroidNativeMusic(const char *method, std::string &errorMessage) {
  std::string callError;
  const std::string result =
      callActivityStringMethod(method, "()Ljava/lang/String;",
                               nullptr, callError);
  if (!callError.empty()) {
    errorMessage = callError;
    return false;
  }
  std::string ignored;
  return parseBridgeResult(result, ignored, errorMessage);
}

bool ApplyAndroidNativeMusicIntent(std::string &errorMessage) {
  return playAndroidNativeMusic("applyNativeMusicIntent", errorMessage);
}

bool PlayAndroidNativeMusic(std::string &errorMessage) {
  return playAndroidNativeMusic("playNativeMusic", errorMessage);
}

bool PauseAndroidNativeMusic(std::string &errorMessage) {
  std::string callError;
  const std::string result =
      callActivityStringMethod("pauseNativeMusic", "()Ljava/lang/String;",
                               nullptr, callError);
  if (!callError.empty()) {
    errorMessage = callError;
    return false;
  }
  std::string ignored;
  return parseBridgeResult(result, ignored, errorMessage);
}

bool StopAndroidNativeMusic(std::string &errorMessage) {
  std::string callError;
  const std::string result =
      callActivityStringMethod("stopNativeMusic", "()Ljava/lang/String;",
                               nullptr, callError);
  if (!callError.empty()) {
    errorMessage = callError;
    return false;
  }
  std::string ignored;
  return parseBridgeResult(result, ignored, errorMessage);
}

bool UnloadAndroidNativeMusic(std::string &errorMessage) {
  std::string callError;
  const auto result = callActivityStringMethod("unloadNativeMusic", "()Ljava/lang/String;", nullptr, callError);
  if (!callError.empty()) { errorMessage = callError; return false; }
  std::string ignored;
  return parseBridgeResult(result, ignored, errorMessage);
}

bool SeekAndroidNativeMusic(long long positionMicros,
                            std::string &errorMessage) {
  std::string callError;
  const std::string positionText = std::to_string(std::max(0LL, positionMicros));
  const std::string result =
      callActivityStringMethod("seekNativeMusic", "(Ljava/lang/String;)"
                                                  "Ljava/lang/String;",
                               positionText.c_str(), callError);
  if (!callError.empty()) {
    errorMessage = callError;
    return false;
  }
  std::string ignored;
  return parseBridgeResult(result, ignored, errorMessage);
}

bool SetAndroidNativeMusicPlaybackRate(int percent, bool timeStretch,
                                       std::string &errorMessage) {
  std::string callError;
  const std::string rateText = std::to_string(percent) + "\n" +
                               (timeStretch ? "time-stretch" : "pitch-shift");
  const std::string result = callActivityStringMethod(
      "setNativeMusicPlaybackRate",
      "(Ljava/lang/String;)Ljava/lang/String;", rateText.c_str(),
      callError);
  if (!callError.empty()) {
    errorMessage = callError;
    return false;
  }
  std::string ignored;
  return parseBridgeResult(result, ignored, errorMessage);
}

AndroidNativeMusicState GetAndroidNativeMusicState() {
  AndroidNativeMusicState state;
  std::string callError;
  const std::string result =
      callActivityStringMethod("nativeMusicState", "()Ljava/lang/String;",
                               nullptr, callError);
  if (!callError.empty() || result.rfind(kErrorPrefix, 0) == 0) {
    return state;
  }

  const std::vector<std::string> lines = splitLines(result);
  if (lines.size() < 4) {
    return state;
  }
  state.loaded = lines[0] == "1";
  state.playing = lines[1] == "1";
  state.positionMicros = parseLongLongOrZero(lines[2]);
  state.durationMicros = parseLongLongOrZero(lines[3]);
  return state;
}

void RequestAndroidExternalActivityRenderPause() {
  {
    std::lock_guard<std::mutex> lock(gExternalActivityPauseMutex);
    if (gExternalActivityPauseRequests++ == 0) gExternalActivityPauseAcknowledged = false;
  }

  SDL_Event event{};
  event.type = SDL_EVENT_USER;
  event.user.code = kExternalActivityPauseWakeCode;
  SDL_PushEvent(&event);

  std::unique_lock<std::mutex> lock(gExternalActivityPauseMutex);
  if (!gExternalActivityPauseCv.wait_for(lock, std::chrono::seconds(2), [] {
        return gExternalActivityPauseAcknowledged;
      })) {
    SDL_Log("Timed out waiting for Android render pause before external activity");
  }
}

void FinishAndroidExternalActivityRenderPause() {
  {
    std::lock_guard<std::mutex> lock(gExternalActivityPauseMutex);
    if (gExternalActivityPauseRequests == 0 || --gExternalActivityPauseRequests != 0) return;
  }

  SDL_Event event{};
  event.type = SDL_EVENT_USER;
  event.user.code = kExternalActivityPauseWakeCode;
  SDL_PushEvent(&event);
  gExternalActivityPauseCv.notify_all();
}

bool IsAndroidExternalActivityRenderPauseRequested() {
  std::lock_guard<std::mutex> lock(gExternalActivityPauseMutex);
  return gExternalActivityPauseRequests != 0;
}

void NotifyAndroidExternalActivityRenderPaused() {
  {
    std::lock_guard<std::mutex> lock(gExternalActivityPauseMutex);
    if (gExternalActivityPauseRequests == 0) {
      return;
    }
    gExternalActivityPauseAcknowledged = true;
  }
  gExternalActivityPauseCv.notify_all();
}

void SetAndroidRendererActive(bool active) {
  {
    std::lock_guard<std::mutex> lock(gExternalActivityPauseMutex);
    gAndroidRendererActive = active;
  }
  gExternalActivityPauseCv.notify_all();
}

bool IsAndroidSurfaceRenderPauseRequested() {
  std::lock_guard<std::mutex> lock(gExternalActivityPauseMutex);
  return gAndroidSurfacePauseRequested;
}

void NotifyAndroidSurfaceRenderPaused() {
  {
    std::lock_guard<std::mutex> lock(gExternalActivityPauseMutex);
    if (!gAndroidSurfacePauseRequested) return;
    gAndroidSurfacePauseAcknowledged = true;
  }
  gExternalActivityPauseCv.notify_all();
}

extern "C" JNIEXPORT void JNICALL
Java_com_snurhythm_asobmashow_AsoBMaShowSurface_nativePauseBeforeSurfaceDestroyed(
    JNIEnv *, jclass) {
  platform::setApplicationSurfaceAvailable(false);
  {
    std::lock_guard<std::mutex> lock(gExternalActivityPauseMutex);
    gAndroidSurfacePauseRequested = true;
    gAndroidSurfacePauseAcknowledged = false;
    if (!gAndroidRendererActive) return;
  }
  SDL_Event event{};
  event.type = SDL_EVENT_USER;
  event.user.code = kExternalActivityPauseWakeCode;
  SDL_PushEvent(&event);
  std::unique_lock<std::mutex> lock(gExternalActivityPauseMutex);
  if (!gExternalActivityPauseCv.wait_for(lock, std::chrono::seconds(2), [] {
        return gAndroidSurfacePauseAcknowledged || !gAndroidRendererActive;
      })) {
    SDL_Log("Timed out waiting for Android rendering before surface destruction");
  }
}

extern "C" JNIEXPORT void JNICALL
Java_com_snurhythm_asobmashow_AsoBMaShowSurface_nativeSurfaceReady(
    JNIEnv *, jclass) {
  {
    std::lock_guard<std::mutex> lock(gExternalActivityPauseMutex);
    gAndroidSurfacePauseRequested = false;
    gAndroidSurfacePauseAcknowledged = false;
  }
  platform::setApplicationSurfaceAvailable(true);
  SDL_Event event{};
  event.type = SDL_EVENT_USER;
  event.user.code = kExternalActivityPauseWakeCode;
  SDL_PushEvent(&event);
}

#endif
