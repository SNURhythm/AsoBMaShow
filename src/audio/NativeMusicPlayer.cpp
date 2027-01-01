#include "NativeMusicPlayer.h"

#include "../ArchiveFile.h"
#include "../path.h"
#include "../targets.h"
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
#include "../iOSNatives.hpp"
#endif
#if TARGET_OS_ANDROID
#include "../AndroidNatives.h"
#endif

#include <algorithm>
#include <atomic>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

namespace native_music_player {
namespace {

std::atomic<PlaybackIntent> gPlaybackIntent{PlaybackIntent::Play};
std::mutex gControlEventsMutex;
bool gControlEventsEnabled = true;
std::vector<ControlMessage> gControlEvents;
std::uint64_t gControlEpoch = 0;
std::uint64_t gMediaRevision = 0;
std::vector<std::string> gPlaybackErrors;
// Visibility, raw state and their platform publication are one ordered
// operation. The transport/control callbacks never acquire this mutex.
std::mutex gMetadataMutex;
std::filesystem::path gArtworkSource, gArtworkFile;
MetadataVisibility gMetadataVisibility;
std::optional<TrackMetadata> gLastRawMetadata;
std::optional<QueueMetadata> gLastRawQueue;

TrackMetadata normalizedMetadata(TrackMetadata metadata,
                                 const std::filesystem::path &audioPath) {
  if (metadata.title.empty()) {
    metadata.title = audioPath.stem().string();
  }
  if (metadata.artist.empty()) {
    metadata.artist = "AsoBMaShow";
  }
  if (!metadata.artworkPath.empty()) {
    metadata.artworkPath = metadata.artworkPath.lexically_normal();
  }
  metadata.durationMicros = std::max(0LL, metadata.durationMicros);
  return metadata;
}

TrackMetadata applyMetadataVisibility(TrackMetadata metadata,
                                      MetadataVisibility visibility) {
  if (!visibility.showTitle) {
    metadata.title = "AsoBMaShow";
  }
  if (!visibility.showArtist) {
    metadata.artist.clear();
  }
  if (!visibility.showArtwork) {
    metadata.artworkPath.clear();
  } else if (!metadata.artworkPath.empty()) {
    if (gArtworkSource != metadata.artworkPath || gArtworkFile.empty()) {
      gArtworkSource = metadata.artworkPath;
      gArtworkFile = archive_file::materializeFile(gArtworkSource).value_or(std::filesystem::path{});
    }
    metadata.artworkPath = gArtworkFile;
  }
  return metadata;
}

QueueMetadata normalizedQueueMetadata(QueueMetadata queue) {
  if (queue.title.empty()) {
    queue.title = "Now Playing";
  }
  for (std::size_t i = 0; i < queue.items.size(); ++i) {
    TrackMetadata &metadata = queue.items[i].metadata;
    if (metadata.title.empty()) {
      metadata.title = "Untitled";
    }
    if (metadata.artist.empty()) {
      metadata.artist = "AsoBMaShow";
    }
    if (!metadata.artworkPath.empty()) {
      metadata.artworkPath = metadata.artworkPath.lexically_normal();
    }
    metadata.durationMicros = std::max(0LL, metadata.durationMicros);
    if (queue.items[i].itemId <= 0) {
      queue.items[i].itemId = static_cast<long long>(i + 1);
    }
  }
  if (queue.currentIndex < 0 ||
      static_cast<std::size_t>(queue.currentIndex) >= queue.items.size()) {
    queue.currentIndex = -1;
  }
  return queue;
}

QueueMetadata applyQueueMetadataVisibility(QueueMetadata queue,
                                           MetadataVisibility visibility) {
  for (auto &item : queue.items) {
    item.metadata = applyMetadataVisibility(std::move(item.metadata),
                                            visibility);
  }
  return queue;
}

bool updatePlatformMetadata(const TrackMetadata &metadata,
                            std::string &errorMessage) {
  errorMessage.clear();
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  IOSNativeMusicMetadata iosMetadata{.title = metadata.title,
                                     .artist = metadata.artist,
                                     .album = metadata.album,
                                     .artworkPath =
                                         fspath_to_utf8(metadata.artworkPath),
                                     .durationMicros =
                                         metadata.durationMicros};
  return UpdateIOSNativeMusicMetadata(iosMetadata, errorMessage);
#elif TARGET_OS_ANDROID
  AndroidNativeMusicMetadata androidMetadata{.title = metadata.title,
                                             .artist = metadata.artist,
                                             .album = metadata.album,
                                             .artworkPath =
                                                 fspath_to_utf8(
                                                     metadata.artworkPath),
                                             .durationMicros =
                                                 metadata.durationMicros};
  return UpdateAndroidNativeMusicMetadata(androidMetadata, errorMessage);
#else
  (void)metadata;
  return true;
#endif
}

bool updatePlatformQueue(const QueueMetadata &queue,
                         std::string &errorMessage) {
  errorMessage.clear();
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  IOSNativeMusicQueue iosQueue;
  iosQueue.title = queue.title;
  iosQueue.currentIndex = queue.currentIndex;
  iosQueue.items.reserve(queue.items.size());
  for (const auto &item : queue.items) {
    IOSNativeMusicQueueItem iosItem;
    iosItem.metadata.title = item.metadata.title;
    iosItem.metadata.artist = item.metadata.artist;
    iosItem.metadata.album = item.metadata.album;
    iosItem.metadata.artworkPath = fspath_to_utf8(item.metadata.artworkPath);
    iosItem.metadata.durationMicros = item.metadata.durationMicros;
    iosItem.itemId = item.itemId;
    iosQueue.items.push_back(std::move(iosItem));
  }
  return UpdateIOSNativeMusicQueue(iosQueue, errorMessage);
#elif TARGET_OS_ANDROID
  AndroidNativeMusicQueue androidQueue;
  androidQueue.title = queue.title;
  androidQueue.currentIndex = queue.currentIndex;
  androidQueue.items.reserve(queue.items.size());
  for (const auto &item : queue.items) {
    AndroidNativeMusicQueueItem androidItem;
    androidItem.metadata.title = item.metadata.title;
    androidItem.metadata.artist = item.metadata.artist;
    androidItem.metadata.album = item.metadata.album;
    androidItem.metadata.artworkPath = fspath_to_utf8(item.metadata.artworkPath);
    androidItem.metadata.durationMicros = item.metadata.durationMicros;
    androidItem.itemId = item.itemId;
    androidQueue.items.push_back(std::move(androidItem));
  }
  return UpdateAndroidNativeMusicQueue(androidQueue, errorMessage);
#else
  (void)queue;
  return true;
#endif
}

} // namespace

bool IsSupported() {
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR || TARGET_OS_ANDROID
  return true;
#else
  return false;
#endif
}

bool SetMetadataVisibility(MetadataVisibility visibility,
                           std::string &errorMessage) {
  errorMessage.clear();
  std::lock_guard lock(gMetadataMutex);
  std::optional<TrackMetadata> visibleMetadata;
  std::optional<QueueMetadata> visibleQueue;
  gMetadataVisibility = visibility;
  if (gLastRawMetadata) {
    visibleMetadata = applyMetadataVisibility(*gLastRawMetadata, visibility);
  }
  if (gLastRawQueue) {
    visibleQueue = applyQueueMetadataVisibility(*gLastRawQueue, visibility);
  }
  bool updated = true;
  if (visibleMetadata &&
      !updatePlatformMetadata(*visibleMetadata, errorMessage)) {
    updated = false;
  }
  if (visibleQueue) {
    std::string queueError;
    if (!updatePlatformQueue(*visibleQueue, queueError)) {
      if (errorMessage.empty()) {
        errorMessage = std::move(queueError);
      }
      updated = false;
    }
  }
  return updated;
}

bool SetQueuePosition(int index, std::string &errorMessage) {
  std::lock_guard lock(gMetadataMutex);
  if (!gLastRawQueue || index < -1 ||
      (index >= 0 && static_cast<std::size_t>(index) >= gLastRawQueue->items.size())) {
    return false;
  }
  gLastRawQueue->currentIndex = index;
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  return UpdateIOSNativeMusicQueuePosition(index, errorMessage);
#elif TARGET_OS_ANDROID
  return UpdateAndroidNativeMusicQueuePosition(index, errorMessage);
#else
  errorMessage.clear();
  return true;
#endif
}

bool SetQueueMetadata(const QueueMetadata &queue, std::string &errorMessage) {
  errorMessage.clear();
  std::lock_guard lock(gMetadataMutex);
  gLastRawQueue = normalizedQueueMetadata(queue);
  return updatePlatformQueue(applyQueueMetadataVisibility(*gLastRawQueue, gMetadataVisibility),
                             errorMessage);
}

bool Load(const std::filesystem::path &audioPath,
          const TrackMetadata &metadata, std::string &errorMessage) {
  errorMessage.clear();
  if (audioPath.empty()) {
    errorMessage = "Music audio path is empty.";
    return false;
  }

  const TrackMetadata normalized = normalizedMetadata(metadata, audioPath);
  std::lock_guard lock(gMetadataMutex);
  gArtworkFile.clear();
  const auto visibleMetadata = applyMetadataVisibility(normalized, gMetadataVisibility);
  const std::string audioPathUtf8 = fspath_to_utf8(audioPath);
  bool loaded = false;

#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  IOSNativeMusicMetadata iosMetadata{.title = visibleMetadata.title,
                                     .artist = visibleMetadata.artist,
                                     .album = visibleMetadata.album,
                                     .artworkPath =
                                         fspath_to_utf8(
                                             visibleMetadata.artworkPath),
                                     .durationMicros =
                                         visibleMetadata.durationMicros};
  loaded = LoadIOSNativeMusicFile(audioPathUtf8, iosMetadata, errorMessage);
#elif TARGET_OS_ANDROID
  AndroidNativeMusicMetadata androidMetadata{.title = visibleMetadata.title,
                                             .artist = visibleMetadata.artist,
                                             .album = visibleMetadata.album,
                                             .artworkPath =
                                                 fspath_to_utf8(
                                                     visibleMetadata.artworkPath),
                                             .durationMicros =
                                                 visibleMetadata.durationMicros};
  loaded =
      LoadAndroidNativeMusicFile(audioPathUtf8, androidMetadata, errorMessage);
#else
  (void)audioPathUtf8;
  errorMessage = "Native music playback is not supported on this platform.";
  return false;
#endif
  if (loaded) {
    InvalidateFinishedEvents();
    gLastRawMetadata = normalized;
  }
  return loaded;
}

bool LoadStream(std::shared_ptr<music_stream::Source> source,
                const TrackMetadata &metadata, std::string &errorMessage) {
  errorMessage.clear();
  if (!source) {
    errorMessage = "Music stream is missing.";
    return false;
  }
  const auto normalized = normalizedMetadata(metadata, {});
  std::lock_guard lock(gMetadataMutex);
  gArtworkFile.clear();
  const auto visible = applyMetadataVisibility(normalized, gMetadataVisibility);
  bool loaded = false;
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  IOSNativeMusicMetadata platformMetadata{.title = visible.title,
      .artist = visible.artist, .album = visible.album,
      .artworkPath = fspath_to_utf8(visible.artworkPath),
      .durationMicros = visible.durationMicros};
  loaded = LoadIOSNativeMusicStream(std::move(source), platformMetadata, errorMessage);
#elif TARGET_OS_ANDROID
  AndroidNativeMusicMetadata platformMetadata{.title = visible.title,
      .artist = visible.artist, .album = visible.album,
      .artworkPath = fspath_to_utf8(visible.artworkPath),
      .durationMicros = visible.durationMicros};
  loaded = LoadAndroidNativeMusicStream(std::move(source), platformMetadata, errorMessage);
#else
  errorMessage = "Native music playback is not supported on this platform.";
#endif
  if (loaded) {
    InvalidateFinishedEvents();
    gLastRawMetadata = normalized;
  }
  return loaded;
}

void SetPlaybackIntent(PlaybackIntent intent) {
  gPlaybackIntent.store(intent);
}

PlaybackIntent RequestedPlaybackIntent() {
  return gPlaybackIntent.load();
}

bool ApplyPlaybackIntent(std::string &errorMessage) {
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  return ApplyIOSNativeMusicIntent(errorMessage);
#elif TARGET_OS_ANDROID
  return ApplyAndroidNativeMusicIntent(errorMessage);
#else
  return RequestedPlaybackIntent() == PlaybackIntent::Play ? Play(errorMessage) : Pause(errorMessage);
#endif
}

bool Play(std::string &errorMessage) {
  errorMessage.clear();
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  return PlayIOSNativeMusic(errorMessage);
#elif TARGET_OS_ANDROID
  return PlayAndroidNativeMusic(errorMessage);
#else
  errorMessage = "Native music playback is not supported on this platform.";
  return false;
#endif
}

bool Pause(std::string &errorMessage) {
  errorMessage.clear();
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  return PauseIOSNativeMusic(errorMessage);
#elif TARGET_OS_ANDROID
  return PauseAndroidNativeMusic(errorMessage);
#else
  errorMessage = "Native music playback is not supported on this platform.";
  return false;
#endif
}

bool Stop(std::string &errorMessage) {
  errorMessage.clear();
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  return StopIOSNativeMusic(errorMessage);
#elif TARGET_OS_ANDROID
  return StopAndroidNativeMusic(errorMessage);
#else
  errorMessage = "Native music playback is not supported on this platform.";
  return false;
#endif
}

bool Unload(std::string &errorMessage) {
  errorMessage.clear();
  std::lock_guard lock(gMetadataMutex);
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  if (!UnloadIOSNativeMusic(errorMessage)) return false;
#elif TARGET_OS_ANDROID
  if (!UnloadAndroidNativeMusic(errorMessage)) return false;
#endif
  gLastRawMetadata.reset();
  gLastRawQueue.reset();
  gArtworkFile.clear();
  gArtworkSource.clear();
  return true;
}

bool Seek(long long positionMicros, std::string &errorMessage) {
  errorMessage.clear();
  positionMicros = std::max(0LL, positionMicros);
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  return SeekIOSNativeMusic(positionMicros, errorMessage);
#elif TARGET_OS_ANDROID
  return SeekAndroidNativeMusic(positionMicros, errorMessage);
#else
  errorMessage = "Native music playback is not supported on this platform.";
  return false;
#endif
}

bool SetPlaybackRate(audio::PlaybackRate rate, std::string &errorMessage) {
  errorMessage.clear();
  if (!rate.valid()) {
    errorMessage = "Music playback rate must be 50-200% in 5% steps.";
    return false;
  }
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  return SetIOSNativeMusicPlaybackRate(
      rate.percent, rate.mode == audio::PlaybackMode::TimeStretch,
      errorMessage);
#elif TARGET_OS_ANDROID
  return SetAndroidNativeMusicPlaybackRate(
      rate.percent, rate.mode == audio::PlaybackMode::TimeStretch,
      errorMessage);
#else
  errorMessage = "Native music playback is not supported on this platform.";
  return false;
#endif
}

PlaybackState GetState() {
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  const IOSNativeMusicState state = GetIOSNativeMusicState();
  return {.supported = true,
          .loaded = state.loaded,
          .playing = state.playing,
          .positionMicros = state.positionMicros,
          .durationMicros = state.durationMicros};
#elif TARGET_OS_ANDROID
  const AndroidNativeMusicState state = GetAndroidNativeMusicState();
  return {.supported = true,
          .loaded = state.loaded,
          .playing = state.playing,
          .positionMicros = state.positionMicros,
          .durationMicros = state.durationMicros};
#else
  return {};
#endif
}

void SetControlEventsEnabled(bool enabled) {
  std::lock_guard lock(gControlEventsMutex);
  ++gControlEpoch;
  gControlEventsEnabled = enabled;
  gControlEvents.clear();
  gPlaybackErrors.clear();
}

void NotifyControlEvent(ControlEvent event) {
  std::lock_guard<std::mutex> lock(gControlEventsMutex);
  if (gControlEventsEnabled && gControlEvents.size() < 32) {
    gControlEvents.push_back({event, gControlEpoch, gMediaRevision});
  }
}

void InvalidateFinishedEvents() {
  std::lock_guard lock(gControlEventsMutex);
  ++gMediaRevision;
}

bool IsCurrentControlMessage(const ControlMessage &message) {
  std::lock_guard lock(gControlEventsMutex);
  return gControlEventsEnabled && gControlEpoch == message.epoch &&
         (message.event != ControlEvent::Finished || message.mediaRevision == gMediaRevision);
}

std::vector<ControlMessage> DrainControlEvents() {
  std::vector<ControlMessage> events;
  std::lock_guard<std::mutex> lock(gControlEventsMutex);
  events.swap(gControlEvents);
  return events;
}

void NotifyPlaybackError(std::string message) {
  std::lock_guard lock(gControlEventsMutex);
  if (gControlEventsEnabled && gPlaybackErrors.size() < 32) gPlaybackErrors.push_back(std::move(message));
}

std::vector<std::string> DrainPlaybackErrors() {
  std::vector<std::string> errors;
  std::lock_guard lock(gControlEventsMutex);
  errors.swap(gPlaybackErrors);
  return errors;
}

} // namespace native_music_player
