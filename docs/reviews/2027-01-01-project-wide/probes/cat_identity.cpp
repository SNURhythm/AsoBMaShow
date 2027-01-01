#include "repositories/ChartRepository.h"
#include <filesystem>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;
void check(bool ok) {
  if (!ok) throw std::runtime_error("fixture setup failed");
}

int main() {
  const auto root = fs::current_path();
  const auto path = root / "cat_identity.db";
  check(!fs::exists(path));
  ChartRepository charts(path);
  auto session = charts.OpenSession();
  check(session.has_value());
  auto rows = [&](const ChartMetaQuery &q) {
    std::vector<ChartMetaRecord> result;
    session->QueryChartMeta(q, result);
    return result;
  };
  bms_parser::ChartMeta a;
  a.Folder = root / "first";
  a.BmsPath = a.Folder / "song.bms";
  a.MD5.assign(32, '1');
  a.SHA256.assign(64, 'a');
  a.Title = "A_B";
  a.TotalNotes = 100;
  auto b = a;
  b.MD5.assign(32, '2');
  b.SHA256.assign(64, 'b');
  b.Title = "AxB";
  check(session->InsertChartMeta(a) && session->SetFavorite(a, true));
  check(session->InsertChartMeta(b));
  auto moved = a;
  moved.Folder = root / "second";
  moved.BmsPath = moved.Folder / "song.bms";
  check(session->InsertChartMeta(moved));
  std::vector<MusicTrackRecord> tracks;
  session->SelectFavoriteMusicTracks(tracks);
  std::cout << "one favorite: PLAY=" << session->CountFavoriteCharts()
            << " MUSIC=" << tracks.size() << '\n';
  for (auto &r : rows({.favoritesOnly = true})) {
    std::cout << "favorite " << r.meta.Title << " review=" << r.songReviewFavorite << '\n';
  }
  check(session->SetFavorite(b, false));
  for (auto &r : rows({})) {
    std::cout << "after removing B: " << r.meta.Title << " favorite=" << r.favorite
              << " review=" << r.songReviewFavorite << '\n';
  }
  std::cout << "A_B matches " << session->CountChartMeta({.keyword = "A_B"}) << '\n';

  auto copy = moved;
  copy.Folder = root / "third";
  copy.BmsPath = copy.Folder / "song.bms";
  check(session->InsertChartMeta(copy));
  ChartSelectorQuery selector{.recursiveFolder = copy.Folder};
  auto count = session->ResolveChartSelectorQuery(selector);
  const auto page = session->SelectChartSelectorPage(selector, 0, 1);
  std::cout << "physical selector=" << count << " selectedCopy="
            << (page.at(0).meta.BmsPath == copy.BmsPath) << " song favorite targets="
            << rows({.exactFolder = copy.Folder}).size() << " raw="
            << rows({.exactFolder = copy.Folder, .rawSongData = true}).size() << '\n';

  difficulty_table::Document document;
  document.name = "Example";
  document.symbol = "*";
  document.sourceUrl = "https://example.invalid/table";
  document.charts.push_back({.level = "1", .md5 = b.MD5, .sha256 = moved.SHA256});
  check(session->ReplaceDifficultyTable(document));
  const int id = session->SelectDifficultyTables().at(0).id;
  auto listed = rows({.tableId = id}).at(0);
  auto actual = session->SelectChartMetaByPaths(std::array{listed.meta.BmsPath}).records.at(0);
  std::cout << "table title=" << listed.meta.Title << " table sha=" << listed.meta.SHA256.front()
            << " file sha=" << actual.meta.SHA256.front()
            << " raw title=" << rows({.tableId = id, .rawSongData = true}).at(0).meta.Title
            << " SHA index=" << session->FindDifficultyEntryIndex({.tableId = id}, moved.SHA256) << '\n';

  auto counts = session->LoadFolderClearDataByLongNoteMode({}, {}).clearMarkCounts[1];
  std::cout << "all badge=" << session->CountAllChartMeta() << " rows=" << session->CountChartMeta({})
            << " no play=" << counts["all"][-1] << '\n';
  auto best = std::make_shared<ScoreBestCache>();
  auto clears = std::make_shared<ScoreClearRankCache>();
  for (int rank : {50, 100}) {
    auto &hash = rank == 50 ? a.SHA256 : b.SHA256;
    clears->rankBySha256[hash].ranks.fill(rank);
    best->scoreBySha256[hash].snapshots.fill(ScoreBestSnapshot{.clearType = rank});
  }
  ChartSelectorQuery q{.recursiveFolder = root, .sortId = "CLEAR", .best = best, .clears = clears};
  check(session->ResolveChartSelectorQuery(q) == 2);
  for (const auto &r : session->SelectChartSelectorPage(q, 0, 10)) {
    std::cout << "CLEAR rank=" << clears->bestRankFor(r.meta, 1) << '\n';
  }

  check(session->InsertEntry(root) && session->InsertEntry(copy.Folder));
  int deleted = -1;
  check(session->DeleteEntryAndChartMetaInDirectory(root, deleted));
  std::cout << "child registration=" << (session->SelectEffectiveEntries().at(0).path == copy.Folder)
            << " removed=" << deleted << " remaining=" << session->CountAllChartMeta() << '\n';
}
