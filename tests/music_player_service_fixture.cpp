#include "../src/audio/MusicPlayerService.h"
#include "../src/repositories/SqliteRAII.h"

#include <cassert>

// Playlist tests use the real databases and a deterministic, silent player.
// Chart favorites are independent of these tests.
struct ChartRepository::Impl {};
struct ChartRepository::Session::Impl {};
ChartRepository::ChartRepository() = default;
ChartRepository::~ChartRepository() = default;
ChartRepository::Session::~Session() = default;
std::optional<ChartRepository::Session> ChartRepository::OpenSession(ScoreRepository *) {
  return std::nullopt;
}
bool ChartRepository::Session::SetFavorite(const bms_parser::ChartMeta &, bool) {
  return false;
}
void ChartRepository::Session::SelectFavoriteMusicTracks(std::vector<MusicTrackRecord> &) {}

namespace music_preparation {
std::atomic_bool block{false}, fail{false}, lastClub{false};
std::atomic_int calls{0};
std::atomic_uint lastSeed{0};
PreparedMusic PrepareMusicForPlayback(const bms_parser::ChartMeta &meta, std::atomic_bool &cancelled,
                                      bool club, chart_audio::LogCallback) {
  lastSeed = meta.RandomSeed.value_or(0);
  lastClub = club;
  ++calls;
  while (block && !cancelled) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  if (cancelled || fail) return {.message = "Synthetic failure"};
  return {.success = true, .durationMicros = 10000000, .randomValues = {2}};
}
} // namespace music_preparation

namespace native_music_player {
std::atomic<PlaybackIntent> intent{PlaybackIntent::Play};
void SetPlaybackIntent(PlaybackIntent value) { intent = value; }
PlaybackIntent RequestedPlaybackIntent() { return intent.load(); }
namespace {
PlaybackState playback;
bool failUnload = false;
std::atomic_uint64_t epoch{0}, mediaRevision{0};
std::mutex eventsMutex;
std::vector<ControlMessage> events;
std::condition_variable eventReady;
bool suspendDrain = false, draining = false;
QueueMetadata published;
int queuePublishes = 0, positionPublishes = 0;
}
bool IsSupported() { return true; }
bool SetQueueMetadata(const QueueMetadata &queue, std::string &) {
  ++queuePublishes;
  published = queue;
  return true;
}
bool SetQueuePosition(int index, std::string &) {
  ++positionPublishes;
  published.currentIndex = index;
  return true;
}
bool LoadStream(std::shared_ptr<music_stream::Source>, const TrackMetadata &, std::string &) {
  playback = {.supported = true, .loaded = true};
  return true;
}
bool Play(std::string &) { return playback.playing = playback.loaded; }
bool Pause(std::string &) { playback.playing = false; return true; }
bool ApplyPlaybackIntent(std::string &error) {
  return intent == PlaybackIntent::Play ? Play(error) : Pause(error);
}
bool Stop(std::string &error) { return Pause(error); }
bool Unload(std::string &error) {
  if (failUnload) { error = "synthetic unload failure"; return false; }
  playback = {};
  return true;
}
bool Seek(long long, std::string &) { return true; }
bool SetPlaybackRate(audio::PlaybackRate, std::string &) { return true; }
PlaybackState GetState() { return playback; }
void SetControlEventsEnabled(bool) {
  std::lock_guard lock(eventsMutex);
  ++epoch;
  events.clear();
  eventReady.notify_all();
}
void InvalidateFinishedEvents() { ++mediaRevision; }
bool IsCurrentControlMessage(const ControlMessage &message) {
  return message.epoch == epoch &&
         (message.event != ControlEvent::Finished || message.mediaRevision == mediaRevision);
}
std::vector<ControlMessage> DrainControlEvents() {
  std::unique_lock lock(eventsMutex);
  auto drained = std::exchange(events, {});
  if (!drained.empty() && suspendDrain) {
    draining = true;
    eventReady.notify_all();
    eventReady.wait(lock, [] { return !suspendDrain; });
  }
  return drained;
}
std::vector<std::string> DrainPlaybackErrors() { return {}; }
} // namespace native_music_player

void testMusicPlayerService(const std::filesystem::path &path,
                            const bms_parser::ChartMeta &meta) {
  using namespace music_playlist;
  const auto track = [&](std::string name) {
    MusicTrackRecord record;
    auto &chart = record.representativeChart;
    chart.Folder = path / name;
    chart.BmsPath = chart.Folder / "chart.bms";
    chart.Title = name;
    return MakeTrack(record);
  };
  auto a = track("a"), b = track("b"), c = track("c"), d = track("d");
  MusicQueue queue;
  queue.SetRepeatMode(QueueRepeatMode::None);
  queue.SetPlaylistAfterCurrentRemoved({a, b}, 2);
  assert(!queue.Next() && !queue.Next() && queue.Previous()->title == "b");
  queue.SetPlaylistAfterCurrentRemoved({b, c}, 0);
  assert(!queue.Previous() && !queue.Previous() && queue.Next()->title == "b");

  ChartRepository charts;
  const auto dbPath = path / "music.db";
  MusicPlaylistRepository music(dbPath, path / "charts.db");
  music_player::MusicPlayerService service(music, charts);
  std::string error;
  assert(service.ReloadPlaylists(error));
  service.SetNowPlaying({a, b, c}, 1);
  assert(service.PlayCurrent(error));
  service.SetPlaylistAfterCurrentRemoved({a, c}, 1);
  assert(service.AppendToQueue(d, 2, "", error));
  assert(service.QueueSnapshot().detachedCurrentNextIndex == 1);
  assert(service.PlayNext(error) && service.CurrentTrackSnapshot()->title == "c");
  service.SetPlaylistAfterCurrentRemoved({a, b}, 2);
  assert(service.AppendToQueue(d, 2, "", error));
  assert(service.PlayNext(error) && service.CurrentTrackSnapshot()->title == "d");

  service.SetNowPlaying({a, b, a}, 2);
  const int fullBefore = native_music_player::queuePublishes;
  assert(service.PlayCurrent(error));
  assert(service.PlayPrevious(error));
  assert(service.PlayNext(error));
  service.SetRepeatMode(QueueRepeatMode::All);
  assert(native_music_player::queuePublishes == fullBefore);
  assert(native_music_player::positionPublishes >= 4);
  assert(native_music_player::published.items[0].itemId != native_music_player::published.items[2].itemId);
  assert(native_music_player::published.currentIndex == 2);
  assert(service.AppendToQueue(c, 0, "", error));
  assert(service.QueueSnapshot().currentIndex == 2);
  assert(music.SelectPlayerState().queueCursorIndex == 2);
  assert(service.ShuffleQueue(error));
  assert(service.QueueSnapshot().currentIndex == 2);
  assert(service.AppendToQueue(d, 0, "", error));
  assert(service.QueueSnapshot().currentIndex == 2);

  sqlite3 *raw = nullptr;
  assert(sqlite3_open(dbPath.string().c_str(), &raw) == SQLITE_OK);
  SqliteConnectionHandle database(raw);
  const auto exec = [&](const char *sql) {
    assert(sqlite3_exec(raw, sql, nullptr, nullptr, nullptr) == SQLITE_OK);
  };
  const auto count = [&](const char *sql) {
    SqliteStatementHandle statement;
    assert(prepareSqliteStatement(raw, sql, statement) == SQLITE_OK);
    assert(sqlite3_step(statement.get()) == SQLITE_ROW);
    return sqlite3_column_int(statement.get(), 0);
  };
  assert(count("SELECT count(*) FROM music_now_playing_items") == 5);
  assert(count("SELECT count(*) FROM music_now_playing_items WHERE position=1 AND chart_path LIKE '%b/chart.bms'") == 1);
  exec("CREATE TRIGGER reject_insert BEFORE INSERT ON music_now_playing_items BEGIN SELECT RAISE(ABORT,'synthetic'); END");
  assert(!service.AppendToQueue(a, 0, "", error) && !error.empty());
  assert(service.QueueSnapshot().tracks.size() == 5);
  assert(native_music_player::published.items.size() == 5);
  assert(count("SELECT count(*) FROM music_now_playing_items") == 5);
  exec("DROP TRIGGER reject_insert");
  exec("CREATE TRIGGER reject_state BEFORE INSERT ON music_player_state BEGIN SELECT RAISE(ABORT,'synthetic'); END");
  assert(!service.AppendToQueue(a, 0, "", error) && !error.empty());
  assert(service.QueueSnapshot().tracks.size() == 5);
  assert(count("SELECT count(*) FROM music_now_playing_items") == 5);
  exec("DROP TRIGGER reject_state");
  assert(service.Stop(error));
  assert(service.Resume(error));
  assert(service.PlaybackState().playing);
  native_music_player::failUnload = true;
  assert(!service.ClearQueue(error) && !error.empty());
  assert(service.QueueSnapshot().tracks.size() == 5 && service.PlaybackState().loaded);
  native_music_player::failUnload = false;
  assert(service.ClearQueue(error));
  assert(!service.PlaybackState().loaded && !service.Resume(error));
  assert(service.QueueSnapshot().tracks.empty());
  assert(count("SELECT count(*) FROM music_now_playing_items") == 0);

  // Freeze a remote Next between dequeue and admission. A stop or timer
  // expiration must close the gate before waiting for that callback.
  for (bool timer : {false, true}) {
    using namespace native_music_player;
    using namespace std::chrono_literals;
    service.SetNowPlaying({a, b});
    assert(service.PlayCurrent(error));
    std::unique_lock lock(eventsMutex);
    const auto previousEpoch = epoch.load();
    suspendDrain = true;
    draining = false;
    events.push_back({ControlEvent::Next, previousEpoch, mediaRevision});
    assert(eventReady.wait_for(lock, 2s, [] { return draining; }));
    std::jthread stop;
    if (timer) {
      assert(service.SetSleepTimer(1000, error));
    } else {
      stop = std::jthread([&] { assert(service.Stop(error)); });
    }
    assert(eventReady.wait_for(lock, 2s, [&] { return epoch > previousEpoch; }));
    suspendDrain = false;
    eventReady.notify_all();
    assert(eventReady.wait_for(lock, 2s, [&] { return epoch > previousEpoch + 1; }));
    lock.unlock();
    if (stop.joinable()) stop.join();
    assert(!service.PlaybackState().playing);
    assert(service.QueueSnapshot().currentIndex == 0);
    assert(service.Resume(error));
    assert(service.ClearQueue(error));
  }

  const auto await = [](auto predicate) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!predicate()) {
      assert(std::chrono::steady_clock::now() < deadline);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  };
  const auto complete = [&] {
    await([&] { return service.ConsumeNativeControlStatus(error); });
  };
  while (service.ConsumeNativeControlStatus(error)) {}
  using namespace music_preparation;
  service.SetNowPlaying({a, b, c, d});
  block = true;
  const int first = calls;
  assert(service.PlayCurrentAsync(error));
  await([&] { return calls > first; });
  const unsigned seed = lastSeed;
  assert(service.SetClubMode(true, error));
  await([&] { return calls > first + 1; });
  assert(lastSeed == seed && lastClub);
  block = false;
  complete();
  assert(service.ClubMode() && service.CurrentTrackSnapshot()->title == "a");
  assert(service.CurrentTrackSnapshot()->representativeChart.RandomValues == std::vector<int>{2});
  fail = true;
  assert(!service.PlayNext(error));
  assert(service.PlayNextAsync(error));
  complete();
  assert(service.QueueSnapshot().currentIndex == 0 && music.SelectPlayerState().queueCursorIndex == 0);
  assert(service.PlaybackState().playing && service.CurrentTrackSnapshot()->title == "a");
  assert(native_music_player::published.currentIndex == 0);
  fail = false;
  block = true;
  assert(service.PlayNextAsync(error));
  assert(service.SetClubMode(false, error));
  assert(service.QueueSnapshot().currentIndex == 0);
  block = false;
  complete();
  assert(service.CurrentTrackSnapshot()->title == "b" && !service.ClubMode());
  block = true;
  assert(service.PlayNextAsync(error));
  assert(service.PlayNextAsync(error));
  assert(service.QueueSnapshot().currentIndex == 1);
  block = false;
  complete();
  assert(service.CurrentTrackSnapshot()->title == "d" && service.QueueSnapshot().currentIndex == 3);
  for (bool remote : {false, true}) {
    block = true;
    assert(service.PlayNextAsync(error));
    if (remote) {
      native_music_player::SetPlaybackIntent(native_music_player::PlaybackIntent::Pause);
      assert(native_music_player::Pause(error));
    } else {
      assert(service.Pause(error));
    }
    block = false;
    complete();
    assert(service.PlaybackState().loaded && !service.PlaybackState().playing);
    assert(service.Resume(error) && service.PlaybackState().playing);
    block = true;
    assert(service.PlayPreviousAsync(error));
    assert(service.Pause(error));
    assert(service.Resume(error));
    block = false;
    complete();
    assert(service.PlaybackState().playing);
  }
  assert(service.ShuffleQueue(error));
  const auto order = service.QueueSnapshot();
  assert(service.PlayQueueItemAsync(1, error, {}));
  complete();
  assert(service.CurrentTrackSnapshot()->queueItemId == order.tracks[1].queueItemId);
  assert(music.SelectPlayerState().queueCursorIndex == 3);
  assert(count("SELECT count(*) FROM music_now_playing_items WHERE position=1 AND chart_path LIKE '%b/chart.bms'") == 1);
  assert(service.ClearQueue(error));

  MusicTrackRecord available;
  available.representativeChart = meta;
  const auto installed = MakeTrack(available);
  using music_player::PlaylistWriteError;
  PlaylistWriteError writeError;
  const int ordinary = service.CreatePlaylist(kNowPlayingDisplayName, writeError);
  assert(ordinary > 0);
  service.SetNowPlaying({installed});
  assert(service.AddChartToPlaylist(ordinary, meta, error));
  assert(service.QueueSnapshot().tracks.size() == 1);
  assert(music.SelectPlayerState().queueSourcePlaylistId == 0);
  assert(service.StartSelectedPlaylist(error));
  assert(music.SelectPlayerState().queueSourcePlaylistId == ordinary);
  assert(service.AddChartToPlaylist(ordinary, meta, error));
  assert(service.QueueSnapshot().tracks.size() == 1);
  assert(count("SELECT count(*) FROM music_now_playing_items") == 1);
  assert(!service.RenameSelectedPlaylist("My Playlist", writeError));
  assert(writeError == PlaylistWriteError::NameTaken);
  assert(!service.CreatePlaylist("My Playlist", writeError));
  assert(writeError == PlaylistWriteError::NameTaken && service.SelectedPlaylistId() == ordinary);
  assert(!service.CreatePlaylistFromTracks("My Playlist", {installed}, writeError));
  assert(writeError == PlaylistWriteError::NameTaken);
  exec("CREATE TRIGGER reject_name BEFORE UPDATE OF name ON music_playlists BEGIN SELECT RAISE(ABORT,'synthetic'); END");
  assert(!service.RenameSelectedPlaylist("Other", writeError));
  assert(writeError == PlaylistWriteError::SaveFailed);
  exec("DROP TRIGGER reject_name");
  assert(service.RenameSelectedPlaylist("music_player.playlist.name_taken.message", writeError));
  assert(service.QueueSnapshot().displayName == "music_player.playlist.name_taken.message");
  assert(service.RenameSelectedPlaylist("Original", writeError));
  assert(writeError == PlaylistWriteError::None);
  assert(service.QueueSnapshot().displayName == "Original");
  exec("CREATE TRIGGER reject_insert BEFORE INSERT ON music_now_playing_items BEGIN SELECT RAISE(ABORT,'synthetic'); END");
  assert(!service.AddChartToPlaylist(ordinary, b.representativeChart, error));
  assert(count("SELECT count(*) FROM music_playlist_items") == 1);
  exec("DROP TRIGGER reject_insert");
  {
    database.reset();
    music.Shutdown();
    MusicPlaylistRepository reopened(dbPath, path / "charts.db");
    music_player::MusicPlayerService restored(reopened, charts);
    assert(restored.ReloadLibraryAndPlaylists(error));
    assert(restored.PlayerStateSnapshot().queueSourcePlaylistId == ordinary);
    assert(restored.AddChartToPlaylist(ordinary, meta, error));
    assert(restored.QueueSnapshot().tracks.size() == 1);
    assert(restored.AddChartToPlaylist(ordinary, b.representativeChart, error));
    assert(restored.QueueSnapshot().tracks.size() == 2);
    assert(restored.DeleteSelectedPlaylist(error));
    assert(restored.PlayerStateSnapshot().queueSourcePlaylistId == 0);
    const int replaced = restored.CreatePlaylist("Original", writeError);
    assert(replaced > 0 && replaced != ordinary);
    assert(restored.AddChartToPlaylist(replaced, meta, error));
    assert(restored.QueueSnapshot().tracks.size() == 2);
    const int saved = restored.CreatePlaylistFromTracks("Saved", {installed, installed}, writeError);
    assert(saved > 0 && restored.StartSelectedPlaylist(error));
    assert(restored.AddChartToPlaylist(saved, meta, error));
    assert(restored.QueueSnapshot().tracks.size() == 3);
    assert(reopened.SelectTracks(saved).size() == 3);
    assert(reopened.SelectNowPlayingTracks().size() == 3);
  }
  assert(service.ReloadPlaylists(error));
  assert(sqlite3_open(dbPath.string().c_str(), &raw) == SQLITE_OK);
  database.reset(raw);

  // Simulate temporarily unavailable charts. Appending must retain raw rows.
  service.SetNowPlaying({a, MakeTrack(available)});
  exec("CREATE TABLE changes (action TEXT)");
  exec("CREATE TRIGGER count_add AFTER INSERT ON music_now_playing_items BEGIN INSERT INTO changes VALUES ('add'); END");
  {
    database.reset();
    music.Shutdown();
    MusicPlaylistRepository reopened(dbPath, path / "charts.db");
    music_player::MusicPlayerService restored(reopened, charts);
    assert(restored.ReloadLibraryAndPlaylists(error));
    assert(restored.QueueSnapshot().tracks.size() == 1);
    assert(sqlite3_open(dbPath.string().c_str(), &raw) == SQLITE_OK);
    database.reset(raw);
    for (int i = 0; i < 100; ++i) {
      assert(restored.AppendToQueue(a, 0, "", error));
    }
    assert(count("SELECT count(*) FROM music_now_playing_items") == 102);
    assert(count("SELECT count(*) FROM changes") == 100);
  }
  MusicPlaylistRepository invalid(path, path / "charts.db");
  music_player::MusicPlayerService unavailable(invalid, charts);
  assert(!unavailable.AppendToQueue(a, 0, "", error) && !error.empty());
  assert(unavailable.QueueSnapshot().tracks.empty());
}
