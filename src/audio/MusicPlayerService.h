#pragma once

#include "../ThreadCompat.h"
#include "../i18n/Localization.h"
#include "MusicPreparation.h"
#include "../repositories/ChartRepository.h"
#include "../repositories/MusicPlaylistRepository.h"
#include "MusicPlaylist.h"
#include "NativeMusicPlayer.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace music_player {

enum class PlaylistWriteError { None, SaveFailed, NameTaken, EmptyQueue, NoSelection };

class MusicPlayerService {
public:
  MusicPlayerService(MusicPlaylistRepository &repository,
                     ChartRepository &charts);
  ~MusicPlayerService();
  MusicPlayerService(const MusicPlayerService &) = delete;
  MusicPlayerService &operator=(const MusicPlayerService &) = delete;

  bool ReloadLibrary(std::string &errorMessage);
  bool ReloadLibraryAndPlaylists(std::string &errorMessage,
                                 int preferredSelectedPlaylistId = 0);
  [[nodiscard]] std::uint64_t ContentRevision() const {
    return contentRevision.load(std::memory_order_acquire);
  }
  [[nodiscard]] std::size_t LibraryTrackCount() const;
  [[nodiscard]] std::vector<music_playlist::MusicTrack>
  LibraryTracksSnapshot() const;
  [[nodiscard]] std::vector<music_playlist::MusicTrack>
  FavoriteTracksSnapshot() const;
  bool LoadLibraryGroupTracks(const music_playlist::MusicTrack &groupTrack,
                              std::vector<music_playlist::MusicTrack> &tracks,
                              std::string &errorMessage);
  bool SetFavorite(const bms_parser::ChartMeta &chartMeta, bool favorite,
                   std::string &errorMessage);
  bool ReloadPlaylists(std::string &errorMessage);
  [[nodiscard]] std::vector<MusicPlaylistInfo> PlaylistsSnapshot() const;
  [[nodiscard]] int SelectedPlaylistId() const;
  [[nodiscard]] std::vector<music_playlist::MusicTrack>
  SelectedPlaylistTracksSnapshot() const;
  [[nodiscard]] MusicPlayerStateRecord PlayerStateSnapshot() const;
  int CreatePlaylist(const std::string &name, PlaylistWriteError &error);
  int CreatePlaylistFromTracks(
      const std::string &name,
      const std::vector<music_playlist::MusicTrack> &tracks,
      PlaylistWriteError &error);
  bool RenameSelectedPlaylist(const std::string &name,
                              PlaylistWriteError &error);
  bool SelectPlaylist(int playlistId, std::string &errorMessage);
  bool AddChartToPlaylist(int playlistId,
                          const bms_parser::ChartMeta &chartMeta,
                          std::string &errorMessage);
  bool RemoveChartFromSelectedPlaylist(const bms_parser::ChartMeta &chartMeta,
                                       std::string &errorMessage,
                                       int storedItemId = 0);
  bool MoveChartInSelectedPlaylist(const bms_parser::ChartMeta &chartMeta,
                                   int delta, std::string &errorMessage,
                                   int storedItemId = 0);
  bool ClearSelectedPlaylist(std::string &errorMessage);
  bool DeleteSelectedPlaylist(std::string &errorMessage);
  bool SavePlaylistCursor(int playlistId, int cursorIndex,
                          std::string &errorMessage);
  [[nodiscard]] std::optional<MusicPlaylistInfo>
  DefaultPlaylistSnapshot() const;
  [[nodiscard]] std::vector<music_playlist::MusicTrack>
  DefaultPlaylistTracksSnapshot() const;
  bool AddChartToDefaultPlaylist(const bms_parser::ChartMeta &chartMeta,
                                 std::string &errorMessage);
  bool RemoveChartFromDefaultPlaylist(const bms_parser::ChartMeta &chartMeta,
                                      std::string &errorMessage);
  bool ClearDefaultPlaylist(std::string &errorMessage);

  bool StartRandomLibrary(std::string &errorMessage,
                          std::optional<std::uint64_t> seed = std::nullopt);
  bool StartSelectedPlaylist(std::string &errorMessage);
  bool StartDefaultPlaylist(std::string &errorMessage);
  void SetNowPlaying(std::vector<music_playlist::MusicTrack> tracks,
                     std::size_t startIndex = 0);
  void SetPlaylist(std::vector<music_playlist::MusicTrack> tracks,
                   std::size_t startIndex = 0,
                   std::string displayName = {}, int sourcePlaylistId = 0);
  void SetPlaylistAfterCurrentRemoved(
      std::vector<music_playlist::MusicTrack> tracks, std::size_t nextIndex = 0,
      std::string displayName = {}, int sourcePlaylistId = 0);
  bool AppendToQueue(const music_playlist::MusicTrack &track,
                     std::size_t preferredIndex, std::string displayName,
                     std::string &errorMessage);
  bool ShuffleQueue(std::string &errorMessage);

  [[nodiscard]] std::optional<music_playlist::MusicTrack>
  CurrentTrackSnapshot() const;
  [[nodiscard]] music_playlist::MusicQueueSnapshot QueueSnapshot() const;
  [[nodiscard]] music_playlist::QueueRepeatMode RepeatMode() const;
  void SetRepeatMode(music_playlist::QueueRepeatMode mode);
  [[nodiscard]] native_music_player::PlaybackState PlaybackState() const {
    return native_music_player::GetState();
  }

  bool SetStorageMaintenance(bool active, std::string &errorMessage);
  bool PlayCurrent(std::string &errorMessage);
  bool PlayNext(std::string &errorMessage);
  bool PlayPrevious(std::string &errorMessage);
  bool PlayQueueItemAsync(std::size_t index, std::string &statusMessage,
                          i18n::Text successMessage);
  bool PlayCurrentAsync(i18n::Text &statusMessage,
                        i18n::Text successMessage = i18n::message(
                            "music_player.service.playing.message"));
  bool PlayNextAsync(i18n::Text &statusMessage,
                     i18n::Text successMessage = i18n::message(
                         "music_player.playing_next_track.message"));
  bool PlayPreviousAsync(i18n::Text &statusMessage,
                         i18n::Text successMessage = i18n::message(
                             "music_player.playing_previous_track.message"));
  // Legacy display consumers can resolve immediately while queued completion
  // messages still retain their explicitly supplied catalog identity.
  bool PlayCurrentAsync(std::string &statusMessage,
                        i18n::Text successMessage = i18n::message(
                            "music_player.service.playing.message"));
  bool PlayNextAsync(std::string &statusMessage,
                     i18n::Text successMessage = i18n::message(
                         "music_player.playing_next_track.message"));
  bool PlayPreviousAsync(std::string &statusMessage,
                         i18n::Text successMessage = i18n::message(
                             "music_player.playing_previous_track.message"));
  bool Resume(std::string &errorMessage);
  bool Pause(std::string &errorMessage);
  bool Stop(std::string &errorMessage);
  bool ClearQueue(std::string &errorMessage);
  bool Seek(long long positionMicros, std::string &errorMessage);
  bool SetPlaybackRate(audio::PlaybackRate rate, std::string &errorMessage);
  [[nodiscard]] audio::PlaybackRate PlaybackRate() const;
  bool SetClubMode(bool enabled, std::string &statusMessage);
  [[nodiscard]] bool ClubMode() const;
  bool SetSleepTimer(long long durationMicros, std::string &statusMessage);
  void ClearSleepTimer();
  [[nodiscard]] long long SleepTimerRemainingMicros() const;
  bool ProcessNativeControlEvents(i18n::Text &statusMessage);
  bool ProcessNativeControlEvents(std::string &statusMessage);
  bool ConsumeNativeControlStatus(i18n::Text &statusMessage);
  bool ConsumeNativeControlStatus(std::string &statusMessage);
  void CancelRender();

private:
  enum class PlaybackRequest { Current, Next, Previous };

  bool EnsureRepositoryReadyLocked(std::string &errorMessage);
  bool PlayCurrentLocked(std::string &errorMessage);
  bool PlayNextLocked(std::string &errorMessage);
  bool PlayPreviousLocked(std::string &errorMessage);
  bool PlayTrackLocked(const music_playlist::MusicTrack &track,
                       std::string &errorMessage);
  bool StopPlaybackInternal(std::string &errorMessage, bool clearQueue = false);
  bool StartPlaybackAsync(PlaybackRequest request, i18n::Text &statusMessage,
                          i18n::Text successMessage);
  bool StartPlaybackAsyncAdmitted(PlaybackRequest request, i18n::Text &statusMessage,
                                  i18n::Text successMessage,
                                  std::optional<std::size_t> index = {});
  music_playlist::MusicTrack NewPlaybackTrackLocked(music_playlist::MusicTrack track);
  void StartSelectionAdmitted(music_playlist::MusicTrack track, bool requestedClubMode,
                              i18n::Text successMessage);
  void CommitPlaybackTrackLocked(music_playlist::MusicTrack track,
                                 music_preparation::PreparedMusic &prepared,
                                 bool requestedClubMode);
  void PlaybackWorker(music_playlist::MusicTrack track,
                      std::uint64_t requestRevision,
                      bool requestedClubMode,
                      i18n::Text successMessage,
                      const std::stop_token &stopToken);
  void ClubModeSwitchWorker(music_playlist::MusicTrack track,
                            std::uint64_t requestRevision,
                            bool requestedClubMode,
                            const std::stop_token &stopToken);
  void RefreshPlaylistCachesLocked(int preferredSelectedPlaylistId);
  void RestoreQueueFromPersistedStateLocked();
  void PersistPlayerStateLocked();
  bool PersistQueueTracksLocked(int sourcePlaylistId = 0);
  bool AddChartToPlaylistLocked(int playlistId,
                                const bms_parser::ChartMeta &meta,
                                std::string &errorMessage);
  void PersistQueueCursorLocked();
  void SyncNativeQueueLocked();
  void StopPlaybackWorker();
  void EnsureSleepTimerWorker();
  void StopSleepTimerWorker();
  void SleepTimerWorker(const std::stop_token &stopToken);
  void EnsureNativeControlEventPump();
  void StopNativeControlEventPump();
  void NativeControlEventLoop(const std::stop_token &stopToken);
  void PublishNativeControlStatus(const i18n::Text &statusMessage);

  MusicPlaylistRepository &repository;
  ChartRepository &charts;
  mutable std::mutex stateMutex;
  std::mutex playbackAdmissionMutex;
  std::mutex transportResetMutex;
  std::atomic_bool stopping{false};
  std::optional<music_playlist::MusicTrack> pendingSelection;
  bool pendingClubMode = false;
  std::uint64_t nextPlaybackId = 1;
  bool storageMaintenance = false;
  std::atomic<std::uint64_t> contentRevision{0};
  mutable std::mutex nativeControlStatusMutex;
  std::mutex nativeControlThreadMutex;
  std::mutex playbackThreadMutex;
  mutable std::mutex sleepTimerMutex;
  std::condition_variable sleepTimerCv;
  std::mutex sleepTimerThreadMutex;
  std::vector<music_playlist::MusicTrack> libraryTracks;
  std::vector<music_playlist::MusicTrack> favoriteTracks;
  std::vector<MusicPlaylistInfo> playlists;
  std::vector<music_playlist::MusicTrack> defaultPlaylistTracks;
  std::vector<music_playlist::MusicTrack> selectedPlaylistTracks;
  std::optional<music_playlist::MusicTrack> loadedTrack;
  audio::PlaybackRate playbackRate{};
  bool clubMode = false;
  int defaultPlaylistId = 0;
  int selectedPlaylistId = 0;
  MusicPlayerStateRecord persistedState;
  music_playlist::MusicQueue queue;
  bool sessionOnlyQueueOrder = false;
  std::jthread playbackThread;
  std::jthread sleepTimerThread;
  std::jthread nativeControlEventThread;
  std::optional<std::chrono::steady_clock::time_point> sleepTimerDeadline;
  bool nativeControlEventThreadStopping = false;
  i18n::Text nativeControlStatusMessage;
  std::uint64_t nativeControlStatusRevision = 0;
  std::uint64_t consumedNativeControlStatusRevision = 0;
  std::atomic_bool renderCancelled{false};
  std::atomic<std::uint64_t> playbackRequestRevision{0};
};

} // namespace music_player
