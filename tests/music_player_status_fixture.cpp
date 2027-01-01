#include "ThreadCompat.h"
#include "i18n/Localization.h"
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <type_traits>
#include <vector>
#include <utility>

namespace music_playlist {
struct MusicTrack {
  std::string title = "Cleared My Playlist.", artist = "Raw artist";
  int representativeChart = 1;
  long long durationMicros = 10000000;
};
struct Metadata { long long durationMicros = 0; };
Metadata MakeNativeMetadata(const MusicTrack &) { return {}; }
}
namespace native_music_player {
enum class PlaybackIntent { Play, Pause, Stop };
std::atomic<PlaybackIntent> intent{PlaybackIntent::Play};
void SetPlaybackIntent(PlaybackIntent value) { intent = value; }
PlaybackIntent RequestedPlaybackIntent() { return intent.load(); }
int loads = 0, starts = 0, streamLoads = 0;
int stops = 0, pauses = 0;
struct State { bool playing = false, loaded = false; } state;
enum class ControlEvent { Previous, Next, Finished };
struct ControlMessage {
  ControlMessage(ControlEvent event) : event(event) {}
  ControlEvent event;
};
bool currentMessage = true;
bool IsCurrentControlMessage(const ControlMessage &) { return currentMessage; }
void InvalidateFinishedEvents() {}
std::vector<ControlMessage> events;
std::vector<ControlMessage> DrainControlEvents() { return std::exchange(events, {}); }
std::vector<std::string> playbackErrors;
std::vector<std::string> DrainPlaybackErrors() { return std::exchange(playbackErrors, {}); }
bool Pause(std::string &) { ++pauses; state.playing = false; return true; }
State GetState() { return state; }
bool Play(std::string &);
bool ApplyPlaybackIntent(std::string &error) {
  return intent == PlaybackIntent::Play ? Play(error) : Pause(error);
}
bool Stop(std::string &) { ++stops; state.playing = false; return true; }
bool LoadStream(std::shared_ptr<int>, const music_playlist::Metadata &, std::string &) {
  ++streamLoads;
  return true;
}
bool Load(const std::filesystem::path &, const music_playlist::Metadata &, std::string &) {
  ++loads;
  return true;
}
bool SetPlaybackRate(int, std::string &) { return true; }
bool Play(std::string &) { ++starts; state.playing = true; return true; }
}
namespace music_preparation {
struct PreparedMusic {
  bool success = false;
  std::string message;
  long long durationMicros = 0;
  std::shared_ptr<int> stream;
};
PreparedMusic nextResult{.success = true, .durationMicros = 10000000,
                         .stream = std::make_shared<int>(1)};
PreparedMusic PrepareMusicForPlayback(int, std::atomic_bool &, bool) {
  return nextResult;
}
}

class MusicPlayerService {
public:
  bool stopping = false;
  std::optional<music_playlist::MusicTrack> pendingSelection;
  std::mutex transportResetMutex;
  using Status = STATUS_TYPE;
  void PlaybackWorker(music_playlist::MusicTrack, std::uint64_t, bool,
                      Status, const std::stop_token &);
  bool ProcessNativeControlEvents(Status &);
  bool queueCanAdvance = false, storageMaintenance = false;
  enum class PlaybackRequest { Current, Next, Previous };
  int starts = 0;
  bool StartPlaybackAsyncAdmitted(PlaybackRequest, Status &, Status) {
    ++starts;
    return queueCanAdvance;
  }
  void PublishNativeControlStatus(const Status &);
  bool ConsumeNativeControlStatus(Status &);
  void CommitPlaybackTrackLocked(music_playlist::MusicTrack track,
                                 music_preparation::PreparedMusic &, bool) {
    loadedTrack = std::move(track);
  }
  void EnsureNativeControlEventPump() {}
  std::atomic<std::uint64_t> playbackRequestRevision{1};
  std::atomic_bool renderCancelled{false};
  std::mutex stateMutex, nativeControlStatusMutex, playbackAdmissionMutex;
  int playbackRate = 100;
  std::optional<music_playlist::MusicTrack> loadedTrack;
  Status nativeControlStatusMessage;
  std::uint64_t nativeControlStatusRevision = 0, consumedNativeControlStatusRevision = 0;
};
SERVICE_METHODS

struct TextView {
  std::string text;
  void setText(const std::string &value) { text = value; }
  void setLocalizedText(const i18n::Text &value) { text = value.resolve(); }
};
struct Playlist { std::string name = "Cleared My Playlist."; int trackCount = 3; };
struct Player {
  struct Playback { bool supported = true, loaded = true, playing = true;
    long long positionMicros = 2000000, durationMicros = 10000000; };
  bool failClear = false;
  int clears = 0;
  std::size_t libraryTrackCount = 0, playlistTrackCount = 1;
  std::optional<music_playlist::MusicTrack> CurrentTrackSnapshot() { return music_playlist::MusicTrack{}; }
  Playback PlaybackState() { return {}; }
  std::optional<Playlist> DefaultPlaylistSnapshot() { return Playlist{}; }
  std::size_t LibraryTrackCount() { return libraryTrackCount; }
  std::vector<music_playlist::MusicTrack> DefaultPlaylistTracksSnapshot() { return std::vector<music_playlist::MusicTrack>(playlistTrackCount); }
  bool ClearDefaultPlaylist(std::string &error) {
    ++clears;
    if (failClear) error = "Cleared My Playlist.";
    return !failClear;
  }
};
namespace app_theme {
int primaryAction, primaryActionHover, primaryActionPressed, accentBorderStrong,
    control, controlHover, controlPressed, hairlineStrong, warningAction,
    warningActionHover, warningActionPressed, accentBorder, successAction,
    successActionHover, successActionPressed, infoAction, infoActionHover, infoActionPressed;
}
template<class... Args> void styleThemedActionButton(Args...) {}
class MainMenuScene {
public:
  struct { Player musicPlayer; } context;
  MENU_STATUS_TYPE musicStatusMessage;
  TextView root, track, status, playlist, buttonText;
  TextView *musicModalRoot = &root, *musicTrackText = &track,
           *musicStatusText = &status, *musicPlaylistText = &playlist;
  TextView *musicPlayPauseButtonText = &buttonText;
  TextView *musicSelectedButtonText = nullptr, *musicAddSelectedButtonText = nullptr,
           *musicRemoveSelectedButtonText = nullptr, *musicPlaylistButtonText = nullptr,
           *musicClearPlaylistButtonText = nullptr, *musicRandomButtonText = nullptr,
           *musicPreviousButtonText = nullptr, *musicSeekBackwardButtonText = nullptr,
           *musicSeekForwardButtonText = nullptr, *musicNextButtonText = nullptr,
           *musicStopButtonText = nullptr, *musicCloseButtonText = nullptr;
  int musicSelectedButton = 0, musicAddSelectedButton = 0, musicRemoveSelectedButton = 0,
      musicPlaylistButton = 0, musicClearPlaylistButton = 0, musicRandomButton = 0,
      musicPreviousButton = 0, musicSeekBackwardButton = 0, musicPlayPauseButton = 0,
      musicSeekForwardButton = 0, musicNextButton = 0, musicStopButton = 0, musicCloseButton = 0;
  void refreshMusicModal();
  void clearSavedMusicPlaylist();
};
SCENE_METHODS

int failures = 0;
void expect(bool value, const char *message) {
  if (!value) { ++failures; std::cerr << message << '\n'; }
}
std::string resolve(const std::string &value) { return value; }
std::string resolve(const i18n::Text &value) { return value.resolve(); }
template<class Status> Status successMessage() {
  if constexpr (std::is_same_v<Status, std::string>)
    return i18n::tr("menu.playing_selected_chart.message");
  else
    return i18n::message("menu.playing_selected_chart.message");
}

int main() {
  i18n::setLanguage(i18n::Language::English);
  MainMenuScene menu;
  menu.clearSavedMusicPlaylist();
  i18n::setLanguage(i18n::Language::Korean);
  menu.refreshMusicModal();
  expect(menu.status.text.starts_with("내 재생 목록을 비웠습니다.\n"),
         "retained menu status must resolve in the newly selected language");
  expect(menu.context.musicPlayer.clears == 1,
         "refresh must not repeat the playlist operation");
  expect(menu.track.text == "Cleared My Playlist. / Raw artist",
         "chart metadata matching English UI copy stays raw");
  expect(menu.status.text.find("Cleared My Playlist.: 3") != std::string::npos,
         "playlist names matching English UI copy stay raw");
  menu.context.musicPlayer.libraryTrackCount = 42;
  menu.context.musicPlayer.playlistTrackCount = 8;
  menu.refreshMusicModal();
  expect(menu.status.text.find("라이브러리 곡: 42") != std::string::npos,
         "music summary localizes the library count in Korean");
  expect(menu.playlist.text.ends_with("+3곡 더") &&
             menu.playlist.text.find("Cleared My Playlist. / Raw artist") != std::string::npos,
         "playlist overflow localizes the hidden count while preserving track metadata");
  i18n::setLanguage(i18n::Language::Japanese);
  menu.refreshMusicModal();
  expect(menu.status.text.find("ライブラリの曲: 42") != std::string::npos &&
             menu.playlist.text.ends_with("ほか3曲"),
         "music summaries follow a later language change without changing tracks");
  menu.context.musicPlayer.failClear = true;
  menu.clearSavedMusicPlaylist();
  i18n::setLanguage(i18n::Language::Japanese);
  menu.refreshMusicModal();
  expect(menu.status.text.starts_with("Cleared My Playlist.\n"),
         "raw provider diagnostics must not acquire a message binding");

  i18n::setLanguage(i18n::Language::English);
  auto queued = successMessage<MusicPlayerService::Status>();
  MusicPlayerService service;
  i18n::setLanguage(i18n::Language::Korean);
  service.PlaybackWorker({}, 1, false, std::move(queued), {});
  MusicPlayerService::Status completion;
  expect(service.ConsumeNativeControlStatus(completion), "worker publishes completion once");
  expect(resolve(completion) == "선택한 채보를 재생합니다.",
         "completion queued before a language change retains its message ID");
  i18n::setLanguage(i18n::Language::Japanese);
  expect(resolve(completion) == "選択した譜面を再生します。",
         "consumed completion remains localizable after another language change");
  expect(!service.ConsumeNativeControlStatus(completion), "refresh does not consume completion twice");
  expect(native_music_player::loads == 0 && native_music_player::streamLoads == 1 &&
             native_music_player::starts == 1,
         "language changes do not restart native playback");

  music_preparation::nextResult = {.success = false, .message = "Playing selected chart."};
  native_music_player::state.playing = false;
  service.PlaybackWorker({}, 1, false, successMessage<MusicPlayerService::Status>(), {});
  expect(native_music_player::stops == 1 && !service.loadedTrack,
         "failed queue preparation releases the idle foreground playback session");
  expect(service.ConsumeNativeControlStatus(completion), "failed rendering publishes its diagnostic");
  i18n::setLanguage(i18n::Language::Korean);
  expect(resolve(completion) == "Playing selected chart.",
         "async diagnostics matching catalog copy stay raw");
  music_preparation::nextResult = {.success = true, .durationMicros = 10000000,
                                    .stream = std::make_shared<int>(2)};
  const int previousLoads = native_music_player::loads;
  service.PlaybackWorker({}, 1, false, successMessage<MusicPlayerService::Status>(), {});
  expect(native_music_player::streamLoads == 2 && native_music_player::loads == previousLoads,
         "cold music playback loads its prepared stream without waiting for a completed WAV");
  for (auto event : {native_music_player::ControlEvent::Previous,
                     native_music_player::ControlEvent::Next}) {
    native_music_player::state = {.playing = false, .loaded = true};
    const int pauses = native_music_player::pauses;
    native_music_player::events = {event};
    service.ProcessNativeControlEvents(completion);
    expect(native_music_player::pauses == pauses + 1,
           "queue boundary restores paused session after notification promotion");
    native_music_player::state = {};
    const int stops = native_music_player::stops;
    native_music_player::events = {event};
    service.ProcessNativeControlEvents(completion);
    expect(native_music_player::stops == stops + 1,
           "queue boundary releases notification foreground service without a backend");
    native_music_player::state = {.playing = true, .loaded = true};
    native_music_player::events = {event};
    service.ProcessNativeControlEvents(completion);
    expect(native_music_player::stops == stops + 1 &&
               native_music_player::pauses == pauses + 1,
           "queue boundary leaves active playback running");
  }
  const int requests = service.starts;
  const int stopCount = native_music_player::stops;
  native_music_player::currentMessage = false;
  native_music_player::events = {native_music_player::ControlEvent::Finished};
  service.ProcessNativeControlEvents(completion);
  native_music_player::currentMessage = true;
  service.pendingSelection.emplace();
  native_music_player::events = {native_music_player::ControlEvent::Finished};
  service.ProcessNativeControlEvents(completion);
  service.pendingSelection.reset();
  expect(service.starts == requests && native_music_player::stops == stopCount,
         "a stale finish or a finish during selection must not skip or stop the new track");
  service.loadedTrack = music_playlist::MusicTrack{.title = "Failed track"};
  native_music_player::state = {};
  native_music_player::playbackErrors = {"Native decoder failed."};
  expect(service.ProcessNativeControlEvents(completion),
         "native playback failures are handled even without control events");
  expect(!service.loadedTrack,
         "native backend failure clears stale loaded track metadata");
  expect(resolve(completion) == "Native decoder failed.",
         "clearing a failed backend preserves its diagnostic");
  expect(!service.ProcessNativeControlEvents(completion),
         "native failure is drained only once");

  for (bool playing : {false, true}) {
    service.loadedTrack = music_playlist::MusicTrack{.title = "Replacement track"};
    native_music_player::state = {.playing = playing, .loaded = true};
    native_music_player::playbackErrors = {"Previous backend failed."};
    service.ProcessNativeControlEvents(completion);
    expect(service.loadedTrack && service.loadedTrack->title == "Replacement track",
           "queued old failure must not clear a newer loaded or paused track");
  }
  i18n::setLanguage(i18n::Language::English);
  return failures == 0 ? 0 : 1;
}
