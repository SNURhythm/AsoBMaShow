#include "MusicPlaylist.h"

#include "../ArchiveFile.h"
#include "../BmsMetadataText.h"
#include "../path.h"

#include <algorithm>
#include <random>
#include <utility>
#include <unordered_set>

namespace music_playlist {
namespace {

std::string lowerTrimmed(std::string value) {
  return asobmshow::bms_metadata::lowerCopy(
      asobmshow::bms_metadata::trimCopy(value));
}

std::string normalizedPathString(std::filesystem::path path) {
  if (path.empty()) {
    return {};
  }
  path = path.lexically_normal();
  return fspath_to_utf8(path);
}

std::string fallbackTitle(const bms_parser::ChartMeta &meta) {
  if (!meta.Title.empty()) {
    return meta.Title;
  }
  if (!meta.BmsPath.empty()) {
    return fspath_to_utf8(meta.BmsPath.stem());
  }
  return "Untitled";
}

std::string combineArtists(const std::string &artist,
                           const std::string &subArtist) {
  if (artist.empty()) {
    return subArtist;
  }
  if (subArtist.empty() || lowerTrimmed(artist) == lowerTrimmed(subArtist)) {
    return artist;
  }
  return artist + " / " + subArtist;
}

std::filesystem::path nativeArtworkPathForTrack(const MusicTrack &track) {
  if (track.artworkPath.empty()) {
    return {};
  }
  std::string errorMessage;
  const auto materialized =
      archive_file::materializeFile(track.artworkPath, &errorMessage);
  return materialized.value_or(std::filesystem::path{});
}

std::uint64_t generateSeed() {
  static std::random_device device;
  const auto high = static_cast<std::uint64_t>(device()) << 32u;
  return high ^ static_cast<std::uint64_t>(device());
}

} // namespace

std::string TrackIdForChart(const bms_parser::ChartMeta &meta) {
  const std::string folder = normalizedPathString(meta.Folder);
  if (!folder.empty()) {
    return "folder:" + folder;
  }
  return "path:" + normalizedPathString(meta.BmsPath);
}

std::string ChartTrackIdForChart(const bms_parser::ChartMeta &meta) {
  return "path:" + normalizedPathString(meta.BmsPath);
}

std::string ChartIdForChart(const bms_parser::ChartMeta &meta) {
  const std::string sha256 =
      asobmshow::bms_metadata::normalizedHash(meta.SHA256);
  if (!sha256.empty()) {
    return "sha256:" + sha256;
  }
  const std::string md5 = asobmshow::bms_metadata::normalizedHash(meta.MD5);
  if (!md5.empty()) {
    return "md5:" + md5;
  }
  return "path:" + normalizedPathString(meta.BmsPath);
}

std::filesystem::path ArtworkPathForChart(const bms_parser::ChartMeta &meta) {
  const std::filesystem::path candidates[] = {
      meta.StageFile,
      meta.Banner,
      meta.BackBmp,
  };
  for (const auto &candidate : candidates) {
    if (candidate.empty()) {
      continue;
    }
    return meta.Folder / candidate;
  }
  return {};
}

MusicTrack MakeTrack(const MusicTrackRecord &record) {
  const auto &meta = record.representativeChart;
  const std::string groupId = TrackIdForChart(meta);
  const bool expandedChart = record.useChartPathIdentity;
  return {
      .trackId = expandedChart ? ChartTrackIdForChart(meta) : groupId,
      .storedItemId = record.storedItemId,
      .chartId = ChartIdForChart(meta),
      .groupId = groupId,
      .representativeChart = meta,
      .title = fallbackTitle(meta),
      .subtitle = meta.SubTitle,
      .artist = meta.Artist,
      .subArtist = meta.SubArtist,
      .genre = meta.Genre,
      .artworkPath = ArtworkPathForChart(meta),
      .chartCount = std::max(1, record.chartCount),
      .durationMicros = 0,
      .groupRepresentative = !expandedChart && record.chartCount > 1,
      .expandedChart = expandedChart,
  };
}

std::vector<MusicTrack>
MakeTracks(const std::vector<MusicTrackRecord> &records) {
  std::vector<MusicTrack> tracks;
  tracks.reserve(records.size());
  for (const auto &record : records) {
    tracks.push_back(MakeTrack(record));
  }
  return tracks;
}

bool SameTrackIdentity(const MusicTrack &a, const MusicTrack &b) {
  return a.trackId == b.trackId && a.chartId == b.chartId;
}

std::optional<std::size_t> FindTrackIndex(
    const std::vector<MusicTrack> &tracks, const MusicTrack &track) {
  if (track.queueItemId != 0) {
    bool queueItems = false;
    for (std::size_t i = 0; i < tracks.size(); ++i) {
      queueItems |= tracks[i].queueItemId != 0;
      if (tracks[i].queueItemId == track.queueItemId) {
        return i;
      }
    }
    if (queueItems) {
      return std::nullopt;
    }
  }
  if (track.storedItemId != 0) {
    for (std::size_t i = 0; i < tracks.size(); ++i) {
      if (tracks[i].storedItemId == track.storedItemId && SameTrackIdentity(tracks[i], track)) {
        return i;
      }
    }
  }
  for (std::size_t i = 0; i < tracks.size(); ++i) {
    if (SameTrackIdentity(tracks[i], track)) {
      return i;
    }
  }
  return std::nullopt;
}

std::vector<MusicTrack>
ShuffledTracks(std::vector<MusicTrack> tracks,
               std::optional<std::uint64_t> seed) {
  std::mt19937_64 engine(seed.value_or(generateSeed()));
  std::shuffle(tracks.begin(), tracks.end(), engine);
  return tracks;
}

native_music_player::TrackMetadata MakeNativeMetadata(const MusicTrack &track,
                                                      bool includeArtwork) {
  std::string title = track.title;
  if (!track.subtitle.empty()) {
    title += " " + track.subtitle;
  }
  return {
      .title = std::move(title),
      .artist = combineArtists(track.artist, track.subArtist),
      .album = track.genre,
      .artworkPath = includeArtwork ? nativeArtworkPathForTrack(track)
                                    : std::filesystem::path{},
      .durationMicros = track.durationMicros,
  };
}

native_music_player::TrackMetadata MakeNativeMetadata(const MusicTrack &track) {
  return MakeNativeMetadata(track, true);
}

void MusicQueue::ReplaceTracks(std::vector<MusicTrack> newTracks) {
  std::unordered_set<std::uint64_t> seen;
  for (auto &track : newTracks) {
    if (track.queueItemId == 0 || !seen.insert(track.queueItemId).second) {
      track.queueItemId = nextItemId++;
    }
  }
  tracks = std::move(newTracks);
}

void MusicQueue::Append(MusicTrack track, std::string newDisplayName) {
  track.queueItemId = nextItemId++;
  tracks.push_back(std::move(track));
  displayName = std::move(newDisplayName);
  if (!currentIndex && !detachedCurrentNextIndex) {
    currentIndex = 0;
  }
}

void MusicQueue::RefreshTrack(MusicTrack track) {
  for (auto &item : tracks) {
    if (item.chartId == track.chartId ||
        item.representativeChart.BmsPath == track.representativeChart.BmsPath) {
      track.queueItemId = item.queueItemId;
      item = std::move(track);
      return;
    }
  }
}

void MusicQueue::SetPlaylist(std::vector<MusicTrack> newTracks,
                             std::size_t startIndex,
                             std::string newDisplayName) {
  displayName = std::move(newDisplayName);
  ReplaceTracks(std::move(newTracks));
  currentIndex.reset();
  detachedCurrentNextIndex.reset();
  if (!tracks.empty()) {
    currentIndex = std::min(startIndex, tracks.size() - 1);
  }
}

void MusicQueue::SetPlaylistAfterCurrentRemoved(
    std::vector<MusicTrack> newTracks, std::size_t nextIndex,
    std::string newDisplayName) {
  displayName = std::move(newDisplayName);
  ReplaceTracks(std::move(newTracks));
  currentIndex.reset();
  detachedCurrentNextIndex = std::min(nextIndex, tracks.size());
}

void MusicQueue::Clear() {
  tracks.clear();
  currentIndex.reset();
  detachedCurrentNextIndex.reset();
  displayName.clear();
}

const MusicTrack *MusicQueue::Current() const {
  if (!currentIndex || *currentIndex >= tracks.size()) {
    return nullptr;
  }
  return &tracks[*currentIndex];
}

const MusicTrack *MusicQueue::TrackAt(std::size_t index) const {
  if (index >= tracks.size()) {
    return nullptr;
  }
  return &tracks[index];
}

const MusicTrack *MusicQueue::PeekNext() const {
  if (tracks.empty()) {
    return nullptr;
  }

  if (detachedCurrentNextIndex) {
    const std::size_t nextIndex = *detachedCurrentNextIndex;
    if (nextIndex >= tracks.size()) {
      return repeatMode == QueueRepeatMode::All ? TrackAt(0) : nullptr;
    }
    return TrackAt(nextIndex);
  }

  if (repeatMode == QueueRepeatMode::One) {
    return Current();
  }

  if (!currentIndex) {
    return TrackAt(0);
  }
  if (*currentIndex + 1 >= tracks.size()) {
    return repeatMode == QueueRepeatMode::All ? TrackAt(0) : nullptr;
  }
  return TrackAt(*currentIndex + 1);
}

const MusicTrack *MusicQueue::PeekPrevious() const {
  if (tracks.empty()) {
    return nullptr;
  }

  if (detachedCurrentNextIndex) {
    const std::size_t nextIndex = *detachedCurrentNextIndex;
    if (nextIndex == 0) {
      return repeatMode == QueueRepeatMode::All ? TrackAt(tracks.size() - 1)
                                                : nullptr;
    }
    return TrackAt(nextIndex - 1);
  }

  if (repeatMode == QueueRepeatMode::One) {
    return Current();
  }

  if (!currentIndex) {
    return TrackAt(0);
  }
  if (*currentIndex == 0) {
    return repeatMode == QueueRepeatMode::All ? TrackAt(tracks.size() - 1)
                                              : nullptr;
  }
  return TrackAt(*currentIndex - 1);
}

MusicQueueSnapshot MusicQueue::Snapshot() const {
  MusicQueueSnapshot snapshot;
  snapshot.repeatMode = repeatMode;
  snapshot.displayName = displayName;
  snapshot.tracks = tracks;
  snapshot.currentIndex = currentIndex;
  snapshot.detachedCurrentNextIndex = detachedCurrentNextIndex;
  return snapshot;
}

const MusicTrack *MusicQueue::Next() {
  if (tracks.empty()) {
    return nullptr;
  }

  if (detachedCurrentNextIndex) {
    const std::size_t nextIndex = *detachedCurrentNextIndex;
    if (nextIndex >= tracks.size()) {
      if (repeatMode != QueueRepeatMode::All) {
        return nullptr;
      }
      return SelectIndex(0);
    }
    return SelectIndex(nextIndex);
  }

  if (repeatMode == QueueRepeatMode::One) {
    return Current();
  }

  if (!currentIndex) {
    return SelectIndex(0);
  }
  if (*currentIndex + 1 >= tracks.size()) {
    if (repeatMode != QueueRepeatMode::All) {
      return nullptr;
    }
    return SelectIndex(0);
  }
  const std::size_t index = *currentIndex + 1;
  return SelectIndex(index);
}

const MusicTrack *MusicQueue::Previous() {
  if (tracks.empty()) {
    return nullptr;
  }

  if (detachedCurrentNextIndex) {
    const std::size_t nextIndex = *detachedCurrentNextIndex;
    if (nextIndex == 0) {
      if (repeatMode != QueueRepeatMode::All) {
        return nullptr;
      }
      return SelectIndex(tracks.size() - 1);
    }
    return SelectIndex(nextIndex - 1);
  }

  if (repeatMode == QueueRepeatMode::One) {
    return Current();
  }

  if (!currentIndex) {
    return SelectIndex(0);
  }
  if (*currentIndex == 0) {
    if (repeatMode != QueueRepeatMode::All) {
      return nullptr;
    }
    return SelectIndex(tracks.size() - 1);
  }
  const std::size_t index = *currentIndex - 1;
  return SelectIndex(index);
}

const MusicTrack *MusicQueue::SelectIndex(std::size_t index) {
  if (index >= tracks.size()) {
    currentIndex.reset();
    detachedCurrentNextIndex.reset();
    return nullptr;
  }
  currentIndex = index;
  detachedCurrentNextIndex.reset();
  return TrackAt(index);
}

} // namespace music_playlist
