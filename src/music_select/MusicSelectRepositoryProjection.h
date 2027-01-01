#pragma once

#include "MusicSelectTypes.h"
#include "../repositories/ScoreRepositoryModels.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <vector>

struct MusicSelectDifficultyLevelSource {
  DifficultyLevelInfo info;
  std::vector<ChartMetaRecord> records;
};

struct MusicSelectCourseSource {
  DifficultyCourseInfo info;
  std::vector<ChartMetaRecord> stages;
};

struct MusicSelectDifficultyTableSource {
  DifficultyTableInfo info;
  std::vector<MusicSelectDifficultyLevelSource> levels;
  std::vector<MusicSelectCourseSource> courses;
};

struct MusicSelectRepositoryMetadata {
  std::vector<ChartEntry> entries;
  std::vector<ChartFolderRecord> folders;
  std::vector<MusicSelectDifficultyTableSource> tables;
  int solidArchiveCount = 0;
  std::optional<std::uint64_t> libraryRevision;
};

struct MusicSelectSearchSource {
  std::string text;
  std::vector<ChartMetaRecord> records;
};

using MusicSelectCourseOptionScores = CourseSelectorOptionScores;

struct MusicSelectRepositoryProjectionInput {
  std::span<const ChartMetaRecord> records;
  std::function<std::optional<ScoreBestSnapshot>(const bms_parser::ChartMeta &,
                                                 int)> scoreFor;
  std::function<int(const bms_parser::ChartMeta &, int)> clearFor;
  std::function<std::array<bool, 4>(const ChartMetaRecord &, int)>
      replayExistsFor;
  std::function<MusicSelectCourseOptionScores(std::string_view, int, int, bool)>
      courseScoresFor;
  std::function<std::array<bool, 4>(const MusicSelectBar &, int)>
      courseReplayExistsFor;
  const MusicSelectRepositoryMetadata *metadata = nullptr;
  std::span<const MusicSelectSearchSource> searches;
  const RecentScoreImprovements *recentScoreImprovements = nullptr;
  std::string_view modeFilter = "ALL";
  int selectedLongNoteMode = 0;
  std::uint64_t repositoryRevision = 0;
};

class MusicSelectFolderStatusAccumulator final {
public:
  MusicSelectFolderStatusAccumulator(skin::MusicSelectBarFrame,
                                    MusicSelectRepositoryProjectionInput,
                                    std::stop_token);
  void add(const bms_parser::ChartMeta &, bool available);
  [[nodiscard]] skin::MusicSelectBarFrame finish();

private:
  void checkCancelled() const;
  skin::MusicSelectBarFrame frame_;
  MusicSelectRepositoryProjectionInput input_;
  std::stop_token stop_;
};

class MusicSelectRepositoryProjection final {
public:
  [[nodiscard]] static MusicSelectRepositoryMetadata
  loadMetadata(ChartRepository::Session &, int selectedLongNoteMode);
  [[nodiscard]] static std::shared_ptr<const MusicSelectRepositoryMetadata>
  metadataForRevision(ChartRepository::Session &, int selectedLongNoteMode,
                      std::uint64_t revision,
                      const std::shared_ptr<const MusicSelectRepositoryMetadata> &previous);
  [[nodiscard]] static std::optional<MusicSelectDifficultyTableSource>
  loadTableMetadata(ChartRepository::Session &, int tableId,
                    int selectedLongNoteMode,
                    const MusicSelectRepositoryMetadata *root = nullptr);
  [[nodiscard]] static std::vector<ChartMetaRecord>
  loadDirectoryRecords(ChartRepository::Session &, const MusicSelectBar &,
                       int selectedLongNoteMode,
                       const RecentScoreImprovements * = nullptr,
                       std::stop_token stop = {});
  [[nodiscard]] static std::map<std::string, int>
  loadSongReviewFlags(ChartRepository::Session &, const bms_parser::ChartMeta &);
  [[nodiscard]] static skin::MusicSelectBarFrame
  loadFolderStatus(ChartRepository::Session &, MusicSelectBar,
                    MusicSelectRepositoryProjectionInput,
                    std::stop_token stop = {});

  [[nodiscard]] MusicSelectProjection
  projectRoot(const MusicSelectRepositoryMetadata &,
              std::span<const std::string> searches,
              std::uint64_t repositoryRevision) const;

  [[nodiscard]] MusicSelectProjection
  project(MusicSelectRepositoryProjectionInput) const;

  [[nodiscard]] static MusicSelectBar
  projectSong(const ChartMetaRecord &, std::string_view context,
              MusicSelectRepositoryProjectionInput);

  [[nodiscard]] static MusicSelectBar
  projectSolidArchive(const ChartMetaRecord &);

  [[nodiscard]] static std::vector<MusicSelectBar>
  projectDirectoryFolders(const MusicSelectRepositoryMetadata &,
                          const std::filesystem::path &);

  static void updateFolderStatus(MusicSelectBar &,
                                 MusicSelectRepositoryProjectionInput,
                                 std::stop_token stop = {});
};
