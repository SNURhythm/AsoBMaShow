// Run in an empty temporary directory. No native output and no audio file.
#include "PlayOptionUtils.h"
#include "audio/MusicPlayerService.h"
#include <sqlite3.h>
#include <filesystem>
#include <fstream>
#include <iostream>

int main() {
  namespace fs = std::filesystem;
  using namespace music_playlist;
  const auto root = fs::current_path();
  if (!fs::is_empty(root)) return 1;
  const auto path = root / "random.bms";
  std::ofstream(path) << "#BPM 120\n#RANDOM 2\n"
      "#IF 1\n#WAV01 a.wav\n#BMP01 a.bmp\n#00011:01\n#00004:01\n#ENDIF\n"
      "#IF 2\n#WAV02 b.wav\n#BMP02 b.bmp\n#00011:02\n#00004:02\n#ENDIF\n#ENDRANDOM\n";
  bms_parser::ChartMeta meta;
  meta.BmsPath = path;
  meta.RandomValues = {2};
  std::atomic_bool cancelled{false};
  int differences = 0;
  int videoBranch2 = 0;
  for (int i = 0; i < 32; ++i) {
    const auto audio = play_options::parseChart(meta.BmsPath, cancelled, "music stream");
    const auto video = play_options::parseChart(meta, cancelled, "music video");
    if (!audio || !video || audio->Meta.RandomValues.empty() || video->Meta.RandomValues.empty()) return 2;
    differences += audio->Meta.RandomValues != video->Meta.RandomValues;
    videoBranch2 += video->Meta.RandomValues.front() == 2;
  }
  std::cout << "runs=32 video2=" << videoBranch2 << " different=" << differences << '\n';

  ChartRepository charts(root / "charts.db");
  MusicPlaylistRepository music(root / "music.db", root / "charts.db");
  if (!charts.EnsureReady() || !music.EnsureReady()) return 3;
  music_player::MusicPlayerService service(music, charts);
  std::vector<MusicTrack> tracks;
  for (int i = 0; i < 5; ++i) {
    MusicTrackRecord record;
    record.representativeChart.Title = std::to_string(i);
    record.representativeChart.Folder = root / std::to_string(i);
    record.representativeChart.BmsPath = record.representativeChart.Folder / "chart.bms";
    tracks.push_back(MakeTrack(record));
  }
  std::string error;
  const int playlist = service.CreatePlaylist(kNowPlayingDisplayName, error);
  std::cout << "created playlist id=" << playlist << " error=" << error << '\n';
  service.SetNowPlaying(tracks, 0);
  sqlite3 *db = nullptr;
  if (sqlite3_open_v2((root / "music.db").c_str(), &db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK)
    return 4;
  auto savedOrder = [&] {
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT chart_path FROM music_now_playing_items ORDER BY position",
                           -1, &stmt, nullptr) != SQLITE_OK)
      throw std::runtime_error("cannot inspect saved order");
    std::string order;
    while (sqlite3_step(stmt) == SQLITE_ROW) {
      const auto *text = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 0));
      order += fs::path(text).parent_path().filename().string();
    }
    sqlite3_finalize(stmt);
    return order;
  };
  for (int i = 0; i < 32; ++i) {
    if (!service.ShuffleQueue(error)) return 5;
    auto shuffled = service.QueueSnapshot();
    std::string order;
    for (const auto &track : shuffled.tracks) order += track.title;
    if (order == "01234") continue;
    std::cout << "visible=" << order << " saved=" << savedOrder();
    // MusicPlayerScene::playSelectedQueueTrack, before PlayCurrentAsync.
    service.SetPlaylist(shuffled.tracks, 2, shuffled.displayName);
    std::cout << " savedAfterSelect=" << savedOrder() << '\n';
    break;
  }
  const int saved = service.CreatePlaylistFromTracks("AB-A", {tracks[0], tracks[1], tracks[0]}, error);
  if (saved <= 0) return 6;
  auto rowCount = [&](std::string table) {
    sqlite3_stmt *stmt = nullptr;
    const auto sql = "SELECT COUNT(*) FROM " + table;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK ||
        sqlite3_step(stmt) != SQLITE_ROW) throw std::runtime_error("cannot count");
    const auto value = sqlite3_column_int(stmt, 0);
    sqlite3_finalize(stmt);
    return value;
  };
  std::cout << "save input=3 playlistRows=" << rowCount("music_playlist_items")
            << " error=[" << error << "]\n";
  service.SetPlaylist({tracks[0], tracks[1]}, 0, "AB-A");
  if (!service.AddChartToPlaylist(saved, tracks[0].representativeChart, error) ||
      !service.AppendToQueue(tracks[0], 0, "AB-A", error)) return 7;
  std::cout << "append duplicate playlistRows=" << rowCount("music_playlist_items")
            << " queueRows=" << rowCount("music_now_playing_items") << '\n';
  sqlite3_close(db);
}
