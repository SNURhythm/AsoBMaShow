#pragma once

#include "../CourseIdentity.h"
#include "../recap/PlayRecap.h"
#include "../ModernResult.h"
#include "../ScoreProvenance.h"
#include "../ir/IrRemoteScoreModels.h"
#include "ChartRepository.h"
#include "ScoreRepositoryModels.h"
#include "../kombo/KomboModel.h"
#include "../goals/ChartGoal.h"
#include "../goals/FolderGoal.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct CoursePlaySession;

namespace result_persistence {
struct PendingChartScoreWrite;

struct PendingCourseScoreWrite {
  std::string attemptId;
  int modernResultId = 0;
  std::string createdAt;
  ModernCourseResult result;

  bool operator==(const PendingCourseScoreWrite &) const = default;
};

enum class ProjectionStatus {
  Inserted,
  AlreadyPresent,
  StorageFailure,
  IntegrityConflict,
};

struct ProjectionOutcome {
  ProjectionStatus status = ProjectionStatus::StorageFailure;
  std::string diagnostic;
};
} // namespace result_persistence

class ScoreRepository {
public:
  static constexpr int kCurrentSchemaVersion = 15;

  class [[nodiscard]] PreparedScoreQueryDatabase {
  public:
    PreparedScoreQueryDatabase(const ScoreRepository &,
                               ChartRepository::Session &);
    ~PreparedScoreQueryDatabase();
    PreparedScoreQueryDatabase(PreparedScoreQueryDatabase &&) = delete;
    PreparedScoreQueryDatabase &
    operator=(PreparedScoreQueryDatabase &&) noexcept = delete;

    PreparedScoreQueryDatabase(const PreparedScoreQueryDatabase &) = delete;
    PreparedScoreQueryDatabase &
    operator=(const PreparedScoreQueryDatabase &) = delete;

    [[nodiscard]] const std::optional<std::string> &error() const;

  private:
    friend class ScoreRepository;
    struct State;

    std::unique_ptr<State> state_;
  };

  ScoreRepository();
  explicit ScoreRepository(std::filesystem::path databasePath);
  ~ScoreRepository();
  ScoreRepository(const ScoreRepository &) = delete;
  ScoreRepository &operator=(const ScoreRepository &) = delete;

  void SetDatabasePath(std::filesystem::path databasePath);
  void SetChartDatabasePath(std::filesystem::path chartDatabasePath);
  [[nodiscard]] std::filesystem::path GetDatabasePath() const;
  [[nodiscard]] std::filesystem::path GetResolvedDatabasePath() const;
  [[nodiscard]] PreparedScoreQueryDatabase
  PrepareScoreQueryDatabase(ChartRepository::Session &chartSession) const;
  bool BindDatabasePath(std::filesystem::path databasePath,
                        std::string &errorMessage);
  [[nodiscard]] static bool HasActiveReads();
  [[nodiscard]] static bool HasActiveWrites();
  bool EnsureSchema();
  std::optional<kombo::State> LoadKombo(std::string &error);
  std::optional<kombo::PlayProgress> TakeKomboProgress(std::string_view attemptId = {});
  bool AdjustKomboAssignment(const kombo::Assignment &, kombo::DayId expectedDay, std::string &error);
  bool ResetKomboExtraChallenge(const std::string &assignmentId, kombo::DayId expectedDay, std::string &error);
  bool ConfigureKombo(const kombo::Config &, kombo::DayId &effectiveDay, std::string &error);
  bool BuyKomboFreeze(std::string &error);
  std::optional<chart_goals::GoalProgress> PreviewChartGoal(
      const chart_goals::Goal &goal, std::string &error);
  std::optional<chart_goals::ProgressPage> LoadChartGoals(int offset, std::string &error);
  std::optional<std::vector<chart_goals::GoalProgress>> LoadChartGoalsForChart(
      const bms_parser::ChartMeta &, std::string &error);
  std::optional<chart_goals::Index> LoadChartGoalIndex(std::string &error);
  std::vector<chart_goals::Goal> TakeChartGoalAchievements(std::string_view attemptId);
  std::optional<chart_goals::GoalProgress> LoadChartGoal(
      const bms_parser::ChartMeta &, int selectedMode, std::string &error, std::int64_t goalId = 0);
  // Returns the persisted ID and dates in the goal only after a successful commit.
  bool SaveChartGoal(chart_goals::Goal &, std::string &error);
  bool RemoveChartGoal(const bms_parser::ChartMeta &, int selectedMode, std::string &error, std::int64_t goalId = 0);
  // Atomically remove only confirmed, unchanged goals that are still achieved.
  bool RemoveAchievedChartGoals(std::span<const chart_goals::Goal> confirmed, std::string &error);
  std::optional<folder_goals::GoalProgress> PreviewFolderGoal(const folder_goals::Goal &, std::string &error);
  std::optional<std::vector<folder_goals::GoalProgress>> LoadFolderGoals(std::string &error);
  // Returns the persisted ID and dates only after a successful commit.
  bool SaveFolderGoal(folder_goals::Goal &, std::string &error);
  bool RemoveFolderGoal(const folder_goals::Goal &, std::string &error);
  bool RemoveAchievedFolderGoals(std::span<const folder_goals::Goal> confirmed, std::string &error);
  std::vector<folder_goals::Goal> TakeFolderGoalAchievements(std::string_view attemptId);
  void Shutdown();
  bool SaveScore(const bms_parser::ChartMeta &chartMeta,
                 const RhythmState &state,
                 const ScoreProvenance &provenance = ScoreProvenance::Legacy());
  result_persistence::ProjectionOutcome
  SaveProjectedScore(const result_persistence::PendingChartScoreWrite &pending);
  result_persistence::ProjectionOutcome SaveProjectedCourseScore(
      const result_persistence::PendingCourseScoreWrite &pending);
  [[nodiscard]] ImportedIrScoreProjectionOutcome ReplaceImportedIrScores(
      std::string_view providerId, std::string_view serverOrigin,
      std::int64_t syncGeneration, std::span<const ir::IrRemoteScore> scores);
  [[nodiscard]] ImportedIrScoreProjectionOutcome
  ClearImportedIrScores(std::string_view providerId);
  static bool ClearImportedIrScoresSnapshot(
      const std::filesystem::path &snapshotDatabasePath,
      std::string &errorMessage);
  [[nodiscard]] bool ImportedIrScoresAreCurrent(std::string_view providerId,
                                                std::string_view serverOrigin,
                                                std::int64_t syncGeneration,
                                                std::size_t scoreCount);
  bool SaveCourseScore(
      const CoursePlaySession &session, const RhythmState &state,
      int completedCharts, int totalCharts,
      const ScoreProvenance &provenance = ScoreProvenance::Legacy());
  // beforeAttemptId selects history strictly before that stored attempt,
  // including earlier rows in the same second. If its projection is missing,
  // beforeCreatedAt is the exclusive fallback; no fallback means no history.
  std::optional<ScoreBestSnapshot> LoadBestScore(
      const bms_parser::ChartMeta &chartMeta,
      const std::optional<std::string> &beforeCreatedAt = std::nullopt,
      const std::optional<std::string> &excludeAttemptId = std::nullopt,
      int selectedLongNoteMode = 0,
      const std::optional<std::string> &beforeAttemptId = std::nullopt,
      bool includeImported = true);
  std::optional<ChartScoreHistorySnapshot> LoadChartScoreHistory(
      const bms_parser::ChartMeta &chartMeta,
      int selectedLongNoteMode = 0);
  PlayerScoreHistorySnapshot LoadPlayerScoreHistory();
  recap::Snapshot LoadPlayRecap(recap::Range range, bool session = false,
      const std::filesystem::path &expectedDatabase = {});
  RecentScoreImprovements
  LoadRecentScoreImprovements(std::int64_t nowUnixSeconds,
                              int selectedLongNoteMode);
  std::optional<ScoreBestSnapshot> LoadBestClearScore(
      const bms_parser::ChartMeta &chartMeta,
      const std::optional<std::string> &beforeCreatedAt = std::nullopt,
      const std::optional<std::string> &excludeAttemptId = std::nullopt,
      int selectedLongNoteMode = 0,
      const std::optional<std::string> &beforeAttemptId = std::nullopt);
  std::optional<ScoreBestSnapshot>
  LoadBestScoreForRuleset(const bms_parser::ChartMeta &chartMeta,
      const RulesetDescriptor &requiredRuleset,
      int selectedLongNoteMode = 0);
  std::optional<ScoreBestSnapshot>
  LoadBestCourseScore(const CoursePlaySession &session,
      const std::optional<std::string> &beforeCreatedAt = std::nullopt,
      const std::optional<std::string> &beforeAttemptId = std::nullopt);
  std::optional<ScoreBestSnapshot>
  LoadBestCourseClearScore(const CoursePlaySession &session,
      const std::optional<std::string> &beforeCreatedAt = std::nullopt,
      const std::optional<std::string> &beforeAttemptId = std::nullopt);
  CourseSelectorOptionScores LoadCourseSelectorOptionScores(
      std::string_view courseKey, int legacyCourseId, int longNoteMode,
      bool doublePlay);
  CourseScoreRecoveryResult RecoverCourseRecords(
      std::span<const course_identity::Definition> definitions);
  ScoreClearRankCache LoadBestClearRanks();
  ScoreClearRankCache LoadLocalBestClearRanks();
  ScoreClearRankCache
  LoadLocalBestClearRanks(ChartRepository::Session &chartSession,
                          std::string_view schema);
  ScoreClearRankCache LoadBestClearRanks(ChartRepository::Session &chartSession,
                                         std::string_view schema);
  ScoreBestCache LoadBestScores();
  ScoreBestCache LoadBestScores(ChartRepository::Session &chartSession,
                                std::string_view schema);
  [[nodiscard]] std::uint64_t GetRevision() const;

private:
  friend class ProfileSessionCoordinator;
  void SetSessionSuspended(bool suspended);
  struct Impl;
  std::unique_ptr<PreparedScoreQueryDatabase::State>
  PrepareScoreQueryState(ChartRepository::Session &chartSession) const;
  [[nodiscard]] std::filesystem::path GetResolvedDatabasePathLocked() const;
  bool EnsureSessionDatabaseLocked();
  void CloseSessionDatabaseLocked();
  std::unique_ptr<Impl> impl_;
};
