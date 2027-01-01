#pragma once
#include "GroupedChartListModel.h"
#include "../storage/ChartResourceInventory.h"
#include <functional>
#include <optional>

// Archive identity comes from library paths, without opening archive contents.
using StorageGroupArchives = std::map<std::string, std::filesystem::path>;
storage_management::FolderSelection StorageFolderForTrack(
    const music_playlist::MusicTrack &, const StorageGroupArchives &);
bool IncludeStorageArchiveDescendants(const std::vector<music_playlist::MusicTrack> &groups,
    const StorageGroupArchives &, StorageGroupSelection &);
// Independent of row layout, so checkbox updates need no MusicTrack copies.
class StorageArchiveSelectionCounts {
public:
  struct Counts { std::size_t selected = 0, matching = 0; };
  void SetVisible(const std::vector<music_playlist::MusicTrack> &);
  void Update(const StorageGroupArchives &, const StorageGroupSelection &);
  Counts ForArchive(const std::filesystem::path &) const;
  std::size_t Hidden() const { return hidden_; }
private:
  std::set<std::string> visible_;
  std::map<std::filesystem::path, Counts> counts_;
  std::size_t hidden_ = 0;
};
using StorageArchiveSizeLookup = std::function<std::optional<std::uint64_t>(
    const std::filesystem::path &archive, const std::string &groupId)>;
struct StorageArchiveRow {
  music_playlist::MusicTrack track;
  std::filesystem::path archivePath;
  bool archiveHeader = false;
  bool expanded = false;
  bool songLeader = true;
  std::size_t songCount = 0, selectedCount = 0, visibleCount = 0, visibleSelectedCount = 0;
  unsigned IndentLevel() const;
};
std::vector<StorageArchiveRow> MakeStorageArchiveRows(
    const std::vector<music_playlist::MusicTrack> &visible,
    const StorageGroupArchives &, const StorageGroupSelection &,
    const std::set<std::filesystem::path> &expandedArchives = {},
    const StorageArchiveSizeLookup &sizeOrder = {});
void ToggleStorageArchiveSelection(const std::filesystem::path &,
    const std::vector<music_playlist::MusicTrack> &visible,
    const StorageGroupArchives &, StorageGroupSelection &);
