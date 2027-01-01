#include "PlayOptionUtils.h"
#include <fstream>
#include <iostream>

int main(int, char **) {
  const std::string input = "#PLAYER 3\n#BPM 120\n#00011:01\n#00022:02\n#00119:03\n";
  std::atomic_bool cancelled = false;
  const auto path = std::filesystem::current_path() / "replaced.bms";
  if (std::filesystem::exists(path)) return 2;
  std::ofstream(path) << input;
  auto original = play_options::parseChart(path, cancelled, "synthetic");
  if (!original) return 3;
  ReplayData replay;
  replay.chartMeta = original->Meta;
  std::ofstream(path) << "#PLAYER 1\n#BPM 130\n#00011:01\n";
  auto retry = play_options::parseChartForRetry(replay, original->Meta, cancelled, false);
  if (!retry) return 4;
  std::cout << "retry sha changed=" << (retry->Meta.SHA256 != original->Meta.SHA256)
            << " mode=" << original->Meta.KeyMode << "->" << retry->Meta.KeyMode << '\n';
  std::filesystem::remove(path);
  try {
    auto missing = play_options::parseChartForRetry(replay, original->Meta, cancelled, false);
    std::cout << "missing file retry chart=" << bool(missing) << " cancelled=" << cancelled << '\n';
  } catch (const std::exception &e) {
    std::cout << "missing file exception=" << e.what() << '\n';
  }
  // Reparse the same two-way branch using preview choices and the catalog metadata.
  std::ofstream(path) << "#BPM 120\n#RANDOM 2\n"
                         "#IF 1\n#00011:01\n#ENDIF\n"
                         "#IF 2\n#00012:01\n#00013:01\n#ENDIF\n#ENDRANDOM\n";
  bms_parser::ChartMeta catalog;
  catalog.BmsPath = path;
  const auto preload = play_options::parseChart(catalog, cancelled, "music-select preload");
  if (!preload) return 5;
  auto preview = catalog;
  preview.RandomValues = preload->Meta.RandomValues;
  preview.RandomSeed = preload->Meta.RandomSeed;
  preview.RandomPrng = preload->Meta.RandomPrng;
  const auto autoplay = play_options::parseChart(preview, cancelled, "autoplay");
  if (!autoplay || autoplay->Meta.TotalNotes != preload->Meta.TotalNotes) return 6;
  int different = 0;
  for (int i = 0; i < 32; ++i) {
    const auto exported = play_options::parseChart(catalog, cancelled, "autoplay export");
    if (!exported || exported->Meta.SHA256 != autoplay->Meta.SHA256) return 7;
    different += autoplay->Meta.TotalNotes != exported->Meta.TotalNotes;
  }
  std::cout << "preload notes=" << preload->Meta.TotalNotes
            << " autoplay notes=" << autoplay->Meta.TotalNotes
            << " different exports=" << different << "/32\n";
}
