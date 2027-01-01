#pragma once

#include "PlaybackRate.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace music_stream { class Source; }

namespace native_music_player {

enum class PlaybackIntent { Play, Pause, Stop };
void SetPlaybackIntent(PlaybackIntent intent);
PlaybackIntent RequestedPlaybackIntent();
// Read the latest intent under the same platform lock as remote controls.
bool ApplyPlaybackIntent(std::string &errorMessage);

enum class ControlEvent {
  Previous,
  Next,
  Finished,
};

struct ControlMessage {
  ControlEvent event;
  std::uint64_t epoch;
  std::uint64_t mediaRevision;
};

struct TrackMetadata {
  std::string title;
  std::string artist;
  std::string album;
  std::filesystem::path artworkPath;
  long long durationMicros = 0;
};

struct QueueItemMetadata {
  TrackMetadata metadata;
  long long itemId = 0;
};

struct QueueMetadata {
  std::string title;
  std::vector<QueueItemMetadata> items;
  int currentIndex = -1;
};

struct MetadataVisibility {
  bool showTitle = true;
  bool showArtist = true;
  bool showArtwork = true;
};

struct PlaybackState {
  bool supported = false;
  bool loaded = false;
  bool playing = false;
  long long positionMicros = 0;
  long long durationMicros = 0;
};

bool IsSupported();
bool SetMetadataVisibility(MetadataVisibility visibility,
                           std::string &errorMessage);
bool SetQueuePosition(int index, std::string &errorMessage);
bool SetQueueMetadata(const QueueMetadata &queue, std::string &errorMessage);
bool Load(const std::filesystem::path &audioPath,
          const TrackMetadata &metadata, std::string &errorMessage);
bool LoadStream(std::shared_ptr<music_stream::Source> source,
                const TrackMetadata &metadata, std::string &errorMessage);
bool Play(std::string &errorMessage);
bool Pause(std::string &errorMessage);
bool Stop(std::string &errorMessage);
// Discards all retained media so platform remote Play cannot resume stale data.
bool Unload(std::string &errorMessage);
bool Seek(long long positionMicros, std::string &errorMessage);
bool SetPlaybackRate(audio::PlaybackRate rate, std::string &errorMessage);
PlaybackState GetState();
void SetControlEventsEnabled(bool enabled);
void NotifyControlEvent(ControlEvent event);
std::vector<ControlMessage> DrainControlEvents();
bool IsCurrentControlMessage(const ControlMessage &message);
void InvalidateFinishedEvents();
void NotifyPlaybackError(std::string message);
std::vector<std::string> DrainPlaybackErrors();

} // namespace native_music_player
