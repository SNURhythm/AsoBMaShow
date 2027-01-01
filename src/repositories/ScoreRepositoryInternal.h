#pragma once

#include "ScoreRepository.h"
#include "ScoreMigrationStatus.h"
#include "../goals/FolderGoalStore.h"
#include "SqliteRAII.h"
#include "../ResultPersistenceModel.h"
#include "../ProfileDatabaseActivity.h"
#include "../sqlite3.h"

#include <mutex>

struct ScoreRepository::Impl {
  explicit Impl(std::filesystem::path path = {});

  mutable std::mutex sessionMutex;
  std::filesystem::path databasePath;
  std::filesystem::path chartDatabasePath;
  sqlite3 *sessionDatabase = nullptr;
  std::optional<kombo::PlayProgress> komboProgress;
  std::string chartGoalAchievementAttempt;
  std::vector<chart_goals::Goal> chartGoalAchievements;
  std::string folderGoalAchievementAttempt;
  std::vector<folder_goals::Goal> folderGoalAchievements;
  SqliteConnectionHandle folderGoalCharts;
  std::unique_ptr<folder_goals::Projector> folderGoalProjector;
  struct SessionStamp {
    int dataVersion = 0, schemaVersion = 0, userVersion = 0;
    sqlite3_int64 localChanges = 0;
    bool operator==(const SessionStamp &) const = default;
  };
  std::optional<SessionStamp> validatedStamp;
  struct RecentHistory {
    SessionStamp stamp;
    std::uint64_t revision;
    std::array<std::int64_t, 31> dayStarts;
    int longNoteMode;
    RecentScoreImprovements result;
  };
  std::optional<RecentHistory> recentHistory;
  struct PlayerHistory {
    SessionStamp stamp;
    std::uint64_t revision;
    PlayerScoreHistorySnapshot result;
    SqliteConnectionHandle library;
    std::optional<int> libraryVersion;
  };
  std::optional<PlayerHistory> playerHistory;
  bool currentSchema();
  std::uint64_t lastMigrationScan = 0;
  bool sessionSuspended = false;
  folder_goals::Projector &folderProjector();
  folder_goals::PlaySnapshot folderGoalsBeforePlay(std::string_view hash);
  std::vector<folder_goals::Goal> folderGoalsAfterPlay(folder_goals::PlaySnapshot &before, std::string_view createdAt);

};

struct ScoreRepository::PreparedScoreQueryDatabase::State {
  State(const ScoreRepository &repository, sqlite3 *chartDatabase);

  profile_database_activity::WriteGuard operation;
  std::unique_lock<std::mutex> sessionLock;
  std::optional<std::string> error;
};

namespace score_repository_detail {

enum class ScoreWriteStatus {
  Inserted,
  AttemptIdentityCollision,
  StorageFailure,
};

struct ScoreWriteOutcome {
  ScoreWriteStatus status = ScoreWriteStatus::StorageFailure;
  std::string diagnostic;
};

struct ScoreStorageMetadata {
  ScoreStorageSource source = ScoreStorageSource::LocalGameplay;
  std::optional<std::string_view> providerId;
  std::optional<std::string_view> serverOrigin;
  std::optional<std::string_view> remoteScoreId;
  std::optional<std::int64_t> syncGeneration;
  std::optional<int> badPoints;
  std::optional<std::int64_t> averageJudgeMicros;
};

sqlite3 *OpenDatabase(const std::filesystem::path &path,
                      std::string &errorMessage);
void LogDatabaseOpenFailure(const std::filesystem::path &path,
                            const std::string &errorMessage);
std::filesystem::path
ResolvedDatabasePath(const std::filesystem::path &databasePath);
bool EquivalentDatabasePaths(const std::filesystem::path &first,
                             const std::filesystem::path &second);
bool CurrentSchemaIsValid(sqlite3 *database);
void IncrementRevision();
// Durable projections require atomic goal credit; legacy/import writes remain best effort.
std::vector<chart_goals::Goal> RecordChartGoalAchievementsOnConnection(
    sqlite3 *, std::string_view sha256, std::string_view createdAt = {},
    std::string_view attemptId = {}, bool requireSuccess = false);
ScoreWriteOutcome InsertScoreWriteOnConnection(
    sqlite3 *database, const result_persistence::ChartScoreWrite &score,
    std::optional<std::string_view> attemptId,
    std::optional<std::string_view> createdAt,
    const std::string &provenanceJson,
    const ScoreStorageMetadata &storage = {});

bool CreateScoreTableOnConnection(
    sqlite3 *database, const std::filesystem::path &chartDatabasePath);
bool CreateCourseScoreTableOnConnection(sqlite3 *database);
bool EnsureSchemaOnConnection(
    sqlite3 *database, const std::filesystem::path &chartDatabasePath);
bool InsertCourseScoreOnConnection(
    sqlite3 *database, const CoursePlaySession &session,
    const RhythmState &state, int completedCharts, int totalCharts,
    const ScoreProvenance &provenance, const std::string &provenanceJson);
std::optional<ScoreBestSnapshot> LoadBestScoreOnConnection(
    sqlite3 *database, const bms_parser::ChartMeta &chartMeta,
    const std::optional<std::string> &beforeCreatedAt,
    const std::optional<std::string> &excludeAttemptId,
    int selectedLongNoteMode = 0,
    const RulesetDescriptor *requiredRuleset = nullptr,
    const std::optional<std::string> &beforeAttemptId = std::nullopt,
    bool includeImported = true);
std::optional<ChartScoreHistorySnapshot> LoadChartScoreHistoryOnConnection(
    sqlite3 *database, const bms_parser::ChartMeta &chartMeta,
    int selectedLongNoteMode = 0);
std::optional<ScoreBestSnapshot> LoadBestClearScoreOnConnection(
    sqlite3 *database, const bms_parser::ChartMeta &chartMeta,
    const std::optional<std::string> &beforeCreatedAt,
    const std::optional<std::string> &excludeAttemptId,
    int selectedLongNoteMode = 0,
    const std::optional<std::string> &beforeAttemptId = std::nullopt,
    bool includeImported = false);
std::optional<ScoreBestSnapshot>
LoadBestCourseScoreOnConnection(sqlite3 *database,
                                const CoursePlaySession &session,
                                const std::optional<std::string> &beforeCreatedAt = std::nullopt,
                                const std::optional<std::string> &beforeAttemptId = std::nullopt,
                                bool preferClear = false);
CourseScoreRecoveryResult RecoverCourseRecordsOnConnection(
    sqlite3 *database,
    std::span<const course_identity::Definition> definitions);
ScoreClearRankCache LoadBestClearRanksOnConnection(
    sqlite3 *database, std::string_view schema = {});
ScoreClearRankCache LoadLocalBestClearRanksOnConnection(
    sqlite3 *database, std::string_view schema = {});
ScoreBestCache LoadBestScoresOnConnection(sqlite3 *database,
                                          std::string_view schema = {});

} // namespace score_repository_detail
