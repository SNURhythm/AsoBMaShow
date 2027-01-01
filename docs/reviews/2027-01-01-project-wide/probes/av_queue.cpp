#include "audio/MusicPlayerService.h"
#include <sqlite3.h>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;
using namespace music_playlist;

MusicTrack makeTrack(int n) {
  MusicTrackRecord record;
  auto &meta = record.representativeChart;
  meta.Title = "Track " + std::to_string(n);
  meta.Folder = fs::current_path() / std::to_string(n);
  meta.BmsPath = meta.Folder / "chart.bms";
  return MakeTrack(record);
}

static int inserts = 0;
static int capture(unsigned, void *, void *statement, void *) {
  const std::string_view sql = sqlite3_sql(static_cast<sqlite3_stmt *>(statement));
  if (sql.starts_with("INSERT INTO music_now_playing_items ")) ++inserts;
  return 0;
}
static int attach(sqlite3 *db, char **, const sqlite3_api_routines *) {
  return sqlite3_trace_v2(db, SQLITE_TRACE_STMT, capture, nullptr);
}

int main() {
  const auto a = makeTrack(1), b = makeTrack(2), c = makeTrack(3);
  MusicQueue queue;
  queue.SetRepeatMode(QueueRepeatMode::None);
  queue.SetPlaylistAfterCurrentRemoved({a,b}, 2);
  const auto title = [](const MusicTrack *p) { return p ? p->title : "none"; };
  std::cout << "before previous=" << title(queue.PeekPrevious())
            << " next=" << title(queue.Next())
            << " after previous=" << title(queue.PeekPrevious())
            << " next=" << title(queue.Next()) << '\n';
  const auto db = fs::current_path() / "music.db";
  const auto charts = fs::current_path() / "charts.db";
  if (fs::exists(db) || fs::exists(charts)) throw std::runtime_error("use empty directory");
  if (sqlite3_auto_extension(reinterpret_cast<void(*)()>(attach)) != SQLITE_OK) return 1;
  ChartRepository chartRepo(charts);
  MusicPlaylistRepository repo(db, charts);
  if (!chartRepo.EnsureReady() || !repo.EnsureReady()) return 2;
  music_player::MusicPlayerService service(repo, chartRepo);
  std::string error;
  for (int n : {10,100,300}) {
    service.SetNowPlaying({});
    inserts = 0;
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < n; ++i)
      if (!service.AppendToQueue(makeTrack(i), 0, "", error)) return 3;
    auto us = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - start).count();
    std::cout << "append n=" << n << " inserts=" << inserts << " us=" << us << '\n';
  }
  service.SetNowPlaying({a,b});
  sqlite3 *other = nullptr;
  if (sqlite3_open(db.c_str(), &other) != SQLITE_OK) return 4;
  if (sqlite3_exec(other, "CREATE TRIGGER reject_insert BEFORE INSERT ON music_now_playing_items "
                          "BEGIN SELECT RAISE(ABORT,'synthetic'); END;",
                   nullptr,nullptr,nullptr) != SQLITE_OK) return 5;
  const bool ok = service.AppendToQueue(c, 0, "", error);
  sqlite3_stmt *stmt = nullptr;
  if (sqlite3_prepare_v2(other,"SELECT count(*) FROM music_now_playing_items",-1,&stmt,nullptr)
          != SQLITE_OK || sqlite3_step(stmt) != SQLITE_ROW) return 6;
  std::cout << "append=" << ok << " error=[" << error << "] memory=" << service.QueueSnapshot().tracks.size()
            << " db=" << sqlite3_column_int(stmt,0) << '\n';
  sqlite3_finalize(stmt);
  sqlite3_close(other);
}
