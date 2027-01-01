#include "StorageArchiveList.h"
#include "../path.h"
#include <algorithm>

storage_management::FolderSelection StorageFolderForTrack(
    const music_playlist::MusicTrack &track, const StorageGroupArchives &archives) {
  using storage_management::StorageSourceKind;
  const auto &meta = track.representativeChart;
  const bool fallback = meta.Folder.empty();
  const auto &path = fallback ? meta.BmsPath : meta.Folder;
  // The header map resolves both Folder and BmsPath. For a root chart only
  // the latter is a virtual path and the folder is the container itself.
  if (archives.contains(track.groupId))
    return {track.groupId, path, false, fallback, StorageSourceKind::Archive};
  const auto name = fspath_to_utf8(path);
  const bool local = path.is_absolute() && !name.starts_with("@androidtree@") && !name.starts_with("content:");
  return {track.groupId, path, local, fallback, local ? StorageSourceKind::Local : StorageSourceKind::Unsupported};
}
bool IncludeStorageArchiveDescendants(const std::vector<music_playlist::MusicTrack> &groups,
    const StorageGroupArchives &archives, StorageGroupSelection &selection) {
  std::set<std::filesystem::path> whole;
  for (const auto &track : groups) {
    if (!selection.Contains(track.groupId)) continue;
    const auto found = archives.find(track.groupId);
    if (found == archives.end()) continue;
    const auto &meta = track.representativeChart;
    const auto folder = meta.Folder.empty() ? meta.BmsPath.parent_path() : meta.Folder;
    if (folder.lexically_normal() == found->second) whole.insert(found->second);
  }
  if (whole.empty()) return false;
  const auto previous = selection.Count();
  for (const auto &track : groups) {
    const auto found = archives.find(track.groupId);
    if (found != archives.end() && whole.contains(found->second) && !selection.Contains(track.groupId))
      selection.Toggle(track);
  }
  return previous != selection.Count();
}
void StorageArchiveSelectionCounts::SetVisible(const std::vector<music_playlist::MusicTrack> &visible) {
  visible_.clear();
  for (const auto &row : visible) visible_.insert(row.groupId);
}
void StorageArchiveSelectionCounts::Update(const StorageGroupArchives &archives, const StorageGroupSelection &selection) {
  counts_.clear(); hidden_ = 0;
  for (const auto &id : selection.SelectedIds()) {
    const bool visible = visible_.contains(id);
    if (!visible) ++hidden_;
    if (const auto found = archives.find(id); found != archives.end()) {
      auto &counts = counts_[found->second];
      ++counts.selected;
      if (visible) ++counts.matching;
    }
  }
}
StorageArchiveSelectionCounts::Counts StorageArchiveSelectionCounts::ForArchive(const std::filesystem::path &path) const {
  const auto found = counts_.find(path);
  return found == counts_.end() ? Counts{} : found->second;
}
unsigned StorageArchiveRow::IndentLevel() const {
  return archiveHeader ? 0 : (!archivePath.empty() ? 1 : 0) + (track.expandedChart && !songLeader ? 1 : 0);
}
std::vector<StorageArchiveRow> MakeStorageArchiveRows(
    const std::vector<music_playlist::MusicTrack> &visible,
    const StorageGroupArchives &archives, const StorageGroupSelection &selection,
    const std::set<std::filesystem::path> &expandedArchives, const StorageArchiveSizeLookup &sizeOrder) {
  struct Section {
    StorageArchiveRow header;
    std::vector<const music_playlist::MusicTrack *> tracks;
    std::set<std::string> visibleGroups;
    std::optional<std::uint64_t> bytes;
  };
  std::vector<Section> sections;
  std::map<std::filesystem::path, std::size_t> positions;
  // Songs keep their sorted order. Section size ordering happens separately.
  for (const auto &track : visible) {
    const auto archive = archives.find(track.groupId);
    if (archive == archives.end()) {
      sections.push_back({.tracks = {&track}});
      continue;
    }
    const auto [position, added] = positions.emplace(archive->second, sections.size());
    if (added) sections.push_back({.header = {.archivePath = archive->second, .archiveHeader = true,
        .expanded = expandedArchives.contains(archive->second)}});
    auto &section = sections[position->second];
    section.tracks.push_back(&track);
    if (section.visibleGroups.insert(track.groupId).second) {
      ++section.header.visibleCount;
      if (selection.Contains(track.groupId)) ++section.header.visibleSelectedCount;
    }
  }
  for (const auto &[id, archive] : archives) {
    const auto position = positions.find(archive);
    if (position == positions.end()) continue;
    auto &header = sections[position->second].header;
    ++header.songCount;
    if (selection.Contains(id)) ++header.selectedCount;
  }
  if (sizeOrder) {
    for (auto &section : sections)
      section.bytes = sizeOrder(section.header.archivePath, section.tracks.front()->groupId);
    std::stable_sort(sections.begin(), sections.end(), [](const auto &a, const auto &b) {
      return a.bytes > b.bytes; // Unknown sizes follow known sizes, including zero.
    });
  }
  std::vector<StorageArchiveRow> result;
  std::size_t rowCount = 0;
  for (const auto &section : sections)
    rowCount += section.header.archiveHeader ? 1 + (section.header.expanded ? section.tracks.size() : 0) : section.tracks.size();
  result.reserve(rowCount);
  std::set<std::string> shownSongs;
  for (const auto &section : sections) {
    if (section.header.archiveHeader) {
      result.push_back(section.header);
      if (!section.header.expanded) continue;
    }
    for (const auto *track : section.tracks)
      result.push_back({.track = *track, .archivePath = section.header.archivePath,
          .songLeader = shownSongs.insert(track->groupId).second});
  }
  return result;
}
void ToggleStorageArchiveSelection(const std::filesystem::path &archive,
    const std::vector<music_playlist::MusicTrack> &visible,
    const StorageGroupArchives &archives, StorageGroupSelection &selection) {
  std::map<std::string, const music_playlist::MusicTrack *> groups;
  for (const auto &track : visible) {
    const auto found = archives.find(track.groupId);
    if (found != archives.end() && found->second == archive) groups.emplace(track.groupId, &track);
  }
  const bool allSelected = std::all_of(groups.begin(), groups.end(),
      [&](const auto &group) { return selection.Contains(group.first); });
  for (const auto &[id, track] : groups)
    if (selection.Contains(id) == allSelected) selection.Toggle(*track);
}
