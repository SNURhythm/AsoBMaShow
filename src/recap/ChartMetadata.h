#pragma once
#include "PlayRecap.h"
#include "../bms_parser.hpp"
#include "../ClearLampOrder.h"
#include "../sqlite3.h"
#include <algorithm>
#include <tuple>
#include <sstream>

namespace recap {
struct ChartMetadata {
  std::string title, difficulty = "Lv. —";
  std::filesystem::path jacket;
};
inline ChartMetadata chartMetadata(const bms_parser::ChartMeta &meta,
                                   std::string tableLabels, bool artworkAvailable) {
  ChartMetadata result;
  result.title = meta.Title + (meta.SubTitle.empty() ? "" : " " + meta.SubTitle);
  if (!tableLabels.empty()) result.difficulty = std::move(tableLabels);
  else if (meta.PlayLevel > 0) {
    std::ostringstream level;
    level << "Lv. " << meta.PlayLevel;
    result.difficulty = level.str();
  }
  const auto artwork = !meta.StageFile.empty() ? meta.StageFile : meta.Banner;
  if (artworkAvailable && !artwork.empty()) result.jacket = meta.Folder / artwork;
  return result;
}
inline void applyChartMetadata(Upgrade &upgrade, const ChartMetadata &metadata) {
  if (!metadata.title.empty()) upgrade.title = metadata.title;
  upgrade.difficulty = metadata.difficulty;
  upgrade.jacket = metadata.jacket;
}
// Match the original NOCASE, hash and mode ordering after applying the
// library's current title and subtitle. Both screen and receipt use this list.
inline void sortDisplayedLamps(Snapshot &snapshot) {
  auto &lamps = snapshot.sections[static_cast<int>(Kind::Lamp)];
  std::ranges::sort(lamps, [](const Upgrade &a, const Upgrade &b) {
    if (clearLampOrder(a.after) != clearLampOrder(b.after))
      return clearLampOrder(a.after) > clearLampOrder(b.after);
    const int title = sqlite3_stricmp(a.title.c_str(), b.title.c_str());
    if (title != 0) return title < 0;
    return std::tie(a.hash, a.lnMode) < std::tie(b.hash, b.lnMode);
  });
}
} // namespace recap
