// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "../CourseIdentity.h"
#include "../DifficultyTableModel.h"
#include "../LibraryFolderClearData.h"
#include "../bms_parser.hpp"
#include "../path.h"
#include "ChartScanStore.h"
#include "ScoreRepositoryModels.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <stop_token>
#include <stdexcept>
#include <vector>
#include <unordered_set>

class ScoreRepository;

struct ChartLibraryChanges {
  std::uint64_t revision = 0;
  // Includes maintenance scans so every consumer sees committed metadata
  // changes, even when storage sizes were already updated by a transaction.
  bool unknown = false;
  std::vector<std::filesystem::path> roots;
};

struct ArchiveUnzipRecoveryRecord {
  std::filesystem::path archivePath, outputFolder;
  std::string archiveKey;
  bool deleteOriginal = false;
};

enum class ChartRecordSortCriterion {
  Default,
  ClearMark,
  Rate,
  Title,
  MinBpm,
  MaxBpm,
  MainBpm,
  Difficulty,
};

enum class ChartRecordSortDirection {
  Ascending,
  Descending,
};

struct ChartRecordSortState {
  ChartRecordSortCriterion criterion = ChartRecordSortCriterion::Default;
  ChartRecordSortDirection direction = ChartRecordSortDirection::Descending;
};

struct ChartMetaQuery {
  std::string keyword;
  int tableId = 0;
  std::string tableLevel;
  bool exactTableLevel = false; // Also filter when the level name is empty.
  bool coursesOnly = false;
  bool solidArchivesOnly = false;
  int courseId = 0;
  int courseTableId = 0;
  // No group includes the entire table. An empty group is the ungrouped folder.
  std::optional<std::string> courseGroupName;
  bool clearMarkFilter = false;
  int clearMarkRank = -1;
  bool clearMarkOrAbove = false;
  bool clearMarkOrBelow = false;
  std::optional<std::string> scoreRank;
  bool scoreRankOrAbove = false;
  bool scoreRankOrBelow = false;
  std::optional<double> bpmMin;
  std::optional<double> bpmMax;
  // Skin-category identity: -5/-7 are scratchless; 5/7 require scratch notes.
  std::optional<int> keyMode;
  std::optional<std::string> difficultyMinLevel;
  std::optional<std::string> difficultyMaxLevel;
  std::optional<std::filesystem::path> exactFolder;
  std::optional<std::filesystem::path> parentFolder;
  std::optional<std::filesystem::path> recursiveFolder;
  bool rawSongData = false;
  ChartRecordSortCriterion sortCriterion = ChartRecordSortCriterion::Default;
  ChartRecordSortDirection sortDirection =
      ChartRecordSortDirection::Descending;
  int selectedLongNoteMode = 1;
  bool favoritesOnly = false;
  // An engaged empty list matches no charts; absent means unrestricted.
  std::optional<std::vector<std::string>> allowedSha256;
  int limit = 0;
  int offset = 0;

  bool operator==(const ChartMetaQuery &) const = default;
};

enum class ChartSelectorRandomFilter : std::size_t { Any, NoPlay, Failed };

struct ChartMetaRecord {
  bms_parser::ChartMeta meta;
  // SongData.adddate is the library-update time in Unix seconds.
  std::int64_t addDateSeconds = 0;
  // SongData.CONTENT_TEXT as established by Beatoraja's library scan. This
  // is a folder-level fact, separate from BMS header metadata.
  bool hasDocument = false;
  // SongData.CONTENT_BGA, computed from BMSModel#getBgaList while scanning.
  bool hasBga = false;
  // SongData's FEATURE_STOPSEQUENCE and FEATURE_SCROLL bits are derived from
  // every timeline while Beatoraja scans a chart.
  bool hasBpmStop = false;
  bool hasScrollChange = false;
  // SongData.FEATURE_RANDOM is a normalized chart feature. Parser random
  // choices must not be retained merely to reconstruct this selector fact.
  bool hasRandomSequence = false;
  std::string difficultyTableLabels;
  bool courseStart = false;
  bool unzipAll = false;
  bool addRecommendedGoals = false;
  bool unavailable = false;
  bool solidArchive = false;
  std::uint64_t archiveSize = 0;
  std::uint64_t archiveUncompressedSize = 0;
  int archiveFileCount = 0;
  bool favorite = false;
  // SongReview.favorite is persisted by the pinned Beatoraja review table
  // under this chart's SHA-256 identity.  Its bit assignments are consumed by
  // gameplay skin image indexes 89 and 90.
  int songReviewFavorite = 0;
  // Difficulty-table SongData fields used by Beatoraja's download-site
  // selector event. Physical library rows leave both values empty.
  std::string downloadUrl;
  std::string appendDownloadUrl;
  std::optional<std::vector<std::string>> originalMd5s;
  std::optional<ChartSelectorRandomFilter> randomSelect;
};

inline constexpr std::array kChartSelectorRandomFilters{
    ChartSelectorRandomFilter::Any, ChartSelectorRandomFilter::NoPlay,
    ChartSelectorRandomFilter::Failed};

[[nodiscard]] inline bool chartSelectorRandomFilterMatches(
    ChartSelectorRandomFilter filter, int playCount, int lamp) noexcept {
  switch (filter) {
  case ChartSelectorRandomFilter::Any: return true;
  case ChartSelectorRandomFilter::NoPlay: return playCount == 0;
  case ChartSelectorRandomFilter::Failed: return lamp == 1;
  }
  return false;
}

struct ChartSelectorQueryResolution;

struct ChartFolderStatisticsRow {
  std::string_view sha256;
  int keyMode = 0;
  int longNoteMode = 0;
  int totalLongNotes = 0;
  int totalBackSpinNotes = 0;
  bool hasPath = false;
};

struct ChartSelectorQuery {
  std::filesystem::path recursiveFolder;
  std::string keyword;
  std::string modeFilter = "ALL";
  std::string difficultyFilter = "ALL";
  std::string sortId = "TITLE";
  int selectedLongNoteMode = 0;
  std::shared_ptr<const ScoreBestCache> best;
  std::shared_ptr<const ScoreClearRankCache> clears;
  bool includeHidden = false;
  std::shared_ptr<const ChartSelectorQueryResolution> resolution;
};

class ChartSelectorDurationCompatibilityRequired : public std::runtime_error {
public:
  ChartSelectorDurationCompatibilityRequired()
      : std::runtime_error("selector DURATION ordering requires legacy overflow compatibility") {}
};

struct ChartSequenceFeatures {
  bool hasBpmStop = false;
  bool hasScrollChange = false;
  bool hasBga = false;
};

// FolderData's persisted date and adddate fields. The library scanner owns
// the tree-walk rules which decide which physical folders reach this store.
struct ChartFolderRecord {
  path_t path;
  std::int64_t dateSeconds = 0;
  std::int64_t addDateSeconds = 0;
};

struct ChartFolderScanNode {
  path_t path;
  std::int64_t dateSeconds = 0;
  bool containsBms = false;
};

enum class ChartMetaPathBatchReadStatus { Loaded, Invalid, StorageFailure };

struct ChartMetaPathBatchReadOutcome {
  ChartMetaPathBatchReadStatus status =
      ChartMetaPathBatchReadStatus::StorageFailure;
  std::vector<ChartMetaRecord> records;
  std::size_t missingPaths = 0;
  std::string diagnostic;
};

struct MusicTrackRecord {
  bms_parser::ChartMeta representativeChart;
  int storedItemId = 0;
  int chartCount = 0;
  bool useChartPathIdentity = false;
};

struct ChartEntry {
  path_t path;
  std::string iosBookmark;
  bool removable = true;
  bool primaryStorageFolder = false;
  bool primaryStorageEligible = false;
};

struct DifficultyTableInfo {
  int id = 0;
  std::string name;
  std::string symbol;
  std::string sourceUrl;
  int chartCount = 0;
};

struct DifficultyLevelInfo {
  int tableId = 0;
  std::string tableName;
  std::string tableSymbol;
  std::string level;
  int chartCount = 0;
};

struct DifficultyCourseGroupInfo {
  int tableId = 0;
  std::string tableName;
  std::string groupName;
  int courseCount = 0;
  int singletonCourseId = 0;
  std::string singletonCourseKey;
  std::string singletonCourseLevel;
  std::string singletonCourseName;
  std::string singletonCourseConstraintJson;
};

struct DifficultyCourseTableInfo {
  int tableId = 0;
  std::string tableName;
  std::string tableSymbol;
};

struct DifficultyCourseInfo {
  int id = 0;
  std::string courseKey;
  int tableId = 0;
  std::string tableName;
  std::string groupName;
  std::string level;
  std::string name;
  std::string constraintJson;
  std::vector<difficulty_table::Trophy> trophies;
};

/**
 *
 */
struct GoalRecommendation {
  std::string sha256;
  int longNoteMode = 0, target = 0, score = 0, maxScore = 0, remaining = 0;
  float gaugeValue = 0, gaugeBorder = 0;
  int deathNotes = 0, totalNotes = 0;
};

class ChartRepository {
public:
  class Session {
  public:
    class ScanBatch {
    public:
      ~ScanBatch();
      ScanBatch(ScanBatch &&) noexcept;
      ScanBatch &operator=(ScanBatch &&) noexcept;
      ScanBatch(const ScanBatch &) = delete;
      ScanBatch &operator=(const ScanBatch &) = delete;

      bool UpsertChart(
          const bms_parser::ChartMeta &meta,
          std::optional<ChartSourcePreference> sourcePreference,
          bool hasDocument = false,
          ChartSequenceFeatures sequenceFeatures = {},
          ChartScanFileState file = {});
      bool UpdateChartFolderMetadata(const std::filesystem::path &path,
                                     bool hasDocument, std::string_view preview,
                                     const ChartScanFileState &file);
      bool DeleteChart(const std::filesystem::path &path);
      bool DeleteCharts(std::span<const std::filesystem::path> paths);
      bool DeleteChartsInArchive(const std::filesystem::path &path);
      bool DeleteSolidArchive(const std::filesystem::path &path);
      bool DeleteArchiveCache(const std::filesystem::path &path);
      bool UpsertSolidArchive(const SolidArchiveUpdate &update);
      bool UpsertArchiveCache(const ArchiveScanCacheUpdate &update);
      bool UpdateSourcePreference(
          const ChartSourcePreferenceUpdate &update);
      // Sets source_priority/source_archive_size for every chart under the
      // given archive in one UPDATE. The path column is a PRIMARY KEY, so a
      // bounded range scan (path >= prefix AND path < upper) seeks into the
      // index instead of a LIKE scan over the whole table. All charts in an
      // archive share the same preference, so this replaces per-chart UPDATEs
      // on a large library.
      bool UpdateSourcePreferenceInArchive(
          const std::filesystem::path &archivePath, int priority,
          std::uint64_t archiveSize);
      bool SynchronizeFolders(std::span<const ChartFolderScanNode> nodes,
                              std::span<const std::filesystem::path> roots,
                              const std::function<bool()> &checkpoint = {},
                              ChartFolderSyncStats *stats = nullptr);
      std::optional<int>
      CountChartsInArchive(const std::filesystem::path &path);
      // Records that the given archive's charts were fully parsed and
      // committed. Written in the same scan transaction as the archive-phase
      // checkpoint so that a mid-scan crash can resume by identity (path +
      // size + mtime) even if other archives were added or removed.
      bool RecordCompletedArchive(const std::filesystem::path &archivePath,
                                  std::int64_t size, std::int64_t mtimeNs);
      bool CheckpointAndContinue(const ChartScanCheckpoint &checkpoint);
      // Upserts the checkpoint row into the current open scan transaction
      // without committing it. A reset and its associated delete then remain
      // pending together until the next requested durability boundary.
      bool SaveCheckpointInPlace(const ChartScanCheckpoint &checkpoint);
      // Commits the current scan transaction and starts a fresh one, so
      // progress (e.g. regular-file parses) becomes durable without recording a
      // resume checkpoint. Safe to call repeatedly; used for periodic commits
      // that do not need a saved position.
      bool CommitForProgress();
      bool SetScanPending(std::span<const std::filesystem::path> roots, bool pending);
      bool CommitLibraryRefresh(std::span<const std::filesystem::path> unresolved = {});
      bool Commit();
      int ChangedCount() const;

    private:
      friend class Session;
      struct Impl;
      explicit ScanBatch(std::unique_ptr<Impl> impl);
      std::unique_ptr<Impl> impl_;
    };

    ~Session();
    Session(Session &&) noexcept;
    Session &operator=(Session &&) noexcept;
    Session(const Session &) = delete;
    Session &operator=(const Session &) = delete;

    bool EnsureSchema();
    bool InsertChartMeta(bms_parser::ChartMeta &chartMeta);
    int CountAllChartMeta();
    int CountSolidArchives();
    void SelectAllChartMeta(std::vector<bms_parser::ChartMeta> &chartMetas);
    std::vector<ChartFolderRecord> SelectFolderRecords();
    std::vector<std::filesystem::path> SelectChartMetaFolders();
    std::vector<std::filesystem::path> SelectRawChartMetaFolders();
    void SelectFavoriteMusicTracks(std::vector<MusicTrackRecord> &tracks);
    int CountFavoriteCharts();
    bool SetFavorite(const bms_parser::ChartMeta &chartMeta, bool favorite);
    bool SetSongReviewFavorite(std::string_view sha256, int favorite);
    void QueryChartMeta(const ChartMetaQuery &query,
                        std::vector<ChartMetaRecord> &chartMetas,
                        std::stop_token stop = {});
    bool HasChartMetaMatchingKeyword(const std::string &keyword,
                                     std::stop_token stop = {});
    void VisitChartMetaSelection(
        const std::filesystem::path &recursiveFolder,
        const std::function<void(const ChartMetaRecord &)> &visitor,
        std::stop_token stop = {}, const std::string &keyword = {});
    void VisitRawPhysicalFolderStatistics(
        const std::filesystem::path &recursiveFolder,
        const std::function<void(const ChartFolderStatisticsRow &)> &visitor,
        std::stop_token stop = {}, const std::string &keyword = {});
    std::size_t ResolveChartSelectorQuery(ChartSelectorQuery &query,
                                           std::stop_token stop = {});
    std::vector<ChartMetaRecord> SelectChartSelectorPage(
        const ChartSelectorQuery &query, std::size_t offset, std::size_t limit,
        std::stop_token stop = {});
    std::array<std::size_t, 3> CountChartSelectorRandomCandidates(
        const ChartSelectorQuery &, std::stop_token stop = {});
    // The same category thresholds as random selection, without ordering or
    // sampling. Stops once all categories are available; pagination is ignored.
    std::array<bool, 3> RandomChartMetaAvailability(
        const ChartMetaQuery &, const ScoreBestCache &, const ScoreClearRankCache &,
        std::stop_token = {});
    // One uniformly sampled row per category in the built-in selector's query.
    // Any needs two candidates; the other categories need one. Unavailable
    // categories are -1; pagination is ignored and no rich rows are loaded.
    std::array<int, 3> RandomChartMetaIndices(
        const ChartMetaQuery &, const ScoreBestCache &, const ScoreClearRankCache &,
        std::stop_token stop = {});
    std::optional<ChartMetaRecord> SelectChartSelectorRandomCandidate(
        const ChartSelectorQuery &, ChartSelectorRandomFilter, std::size_t offset,
        std::stop_token stop = {});
    std::optional<std::size_t> FindChartSelectorIndex(
        const ChartSelectorQuery &query, std::string_view identity,
        std::stop_token stop = {});
    bool HasChartMetaForFolderOrParentFolder(
        const std::filesystem::path &folder, std::stop_token stop = {});
    bool HasChartMetaForParentFolder(const std::filesystem::path &folder,
                                     std::stop_token stop = {});
    ChartMetaPathBatchReadOutcome SelectChartMetaByPaths(
        std::span<const std::filesystem::path> paths, std::stop_token stop = {});
    std::vector<bms_parser::ChartMeta>
    SelectChartMetaByHash(const std::string &sha256,
                          const std::string &md5, std::stop_token stop = {});
    std::map<int, int> GoalRecommendationCounts(int tableId = 0, const std::string &chartSha256 = {}, int lnMode = 0);
    std::unordered_set<std::string> GoalRecommendationHashes();
    std::vector<GoalRecommendation> GoalRecommendations(int target, int offset, int tableId = 0, bool sortTable = false, const std::string &chartSha256 = {}, int lnMode = 0);
    int CountChartMeta(const ChartMetaQuery &query);
    int FindChartMetaIndex(const ChartMetaQuery &query,
                           const std::filesystem::path &path);
    // Lookup across missing and installed table/course entries in display order.
    int FindDifficultyEntryIndex(const ChartMetaQuery &query,
                                 const std::string &hash);
    bool DeleteChartMeta(std::filesystem::path path);
    int DeleteChartMetaInDirectory(const std::filesystem::path &directory);
    bool DeleteArchiveRecords(const std::filesystem::path &archivePath);
    bool SaveUnzipRecovery(const ArchiveUnzipRecoveryRecord &record);
    std::optional<std::vector<ArchiveUnzipRecoveryRecord>> LoadUnzipRecovery();
    bool ClearUnzipRecovery(std::span<const std::filesystem::path> folders);
    bool ClearChartMeta();
    bool InsertEntry(const std::filesystem::path &path,
                     const std::string &iosBookmark = "");
    std::vector<ChartEntry> SelectAllEntries();
    bool FolderBookmarkUnused(const std::string &bookmark);
    std::vector<ChartEntry> SelectEffectiveEntries();
    bool SetPrimaryStorageEntry(const std::filesystem::path &path);
    std::optional<ChartEntry> SelectPrimaryStorageEntry();
    bool DeleteEntry(const std::filesystem::path &path);
    bool DeleteEntryAndChartMetaInDirectory(
        const std::filesystem::path &path, int &removedChartCount);
    bool ClearEntries();
    ChartScanSnapshot LoadScanSnapshot(
        ChartScanSnapshotLoad load = ChartScanSnapshotLoad::Full,
        const std::vector<std::filesystem::path> &roots = {});
    // Empty roots select the whole library; scoped roots use indexed path ranges.
    // Loads chart identities and reconciliation flags without full metadata.
    std::vector<ChartScanReconcileIdentity> LoadScanReconcileIdentities(const std::vector<std::filesystem::path> &roots = {});
    std::optional<ScanBatch> BeginScanBatch();
    bool ClearScanCheckpoint();
    bool ClearChartMetadataRebuildRequired();
    bool ReplaceDifficultyTable(const difficulty_table::Document &document);
    bool NeedsLocalDifficultyTable(const std::string &source,
                                   const std::string &fingerprint);
    bool ReplaceLocalDifficultyTable(const difficulty_table::Document &document,
                                     const std::string &fingerprint,
                                     bool automatic);
    bool DeleteDifficultyTable(int tableId);
    std::vector<DifficultyTableInfo> SelectDifficultyTables();
    std::optional<DifficultyTableInfo> SelectDifficultyTable(int tableId);
    std::vector<std::string>
    DifficultyTableSourcesForChart(const bms_parser::ChartMeta &meta);
    std::vector<DifficultyLevelInfo> SelectDifficultyLevels(int tableId);
    std::vector<DifficultyCourseTableInfo> SelectDifficultyCourseTables();
    std::vector<DifficultyCourseGroupInfo>
    SelectDifficultyCourseGroups(int tableId);
    std::vector<DifficultyCourseInfo>
    SelectDifficultyCourses(int tableId, const std::string &groupName);
    std::vector<DifficultyCourseInfo> SelectDifficultyCourses(int tableId);
    std::map<int, std::vector<ChartMetaRecord>>
    SelectDifficultyCourseStages(int tableId, int selectedLongNoteMode);
    std::vector<course_identity::Definition>
    SelectDifficultyCourseDefinitions();
    std::string
    DifficultyTableLabelsForChart(const bms_parser::ChartMeta &meta);
    using DifficultyMatch = std::function<void(const ChartMetaRecord &, int, const std::string &)>;
    // Accepts hash-only rows for charts no longer installed. The visitor
    // receives every matching table and level, including duplicate labels.
    void PopulateDifficultyTableLabels(std::span<ChartMetaRecord> records,
                                       const DifficultyMatch &visit = {});
    chart_library::FolderClearDataByLongNoteMode
    LoadFolderClearDataByLongNoteMode(
        const ScoreClearRankCache &projectedChartRanks,
        const ScoreClearRankCache &localCourseRanks);
    ScoreRankByLongNoteMode
    LoadFavoriteClearRanks(const ScoreClearRankCache &scoreRanks);

  private:
    friend class ChartRepository;
    friend class ScoreRepository;
    struct Impl;
    explicit Session(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
  };

  ChartRepository();
  explicit ChartRepository(std::filesystem::path databasePath);
  ~ChartRepository();
  ChartRepository(const ChartRepository &) = delete;
  ChartRepository &operator=(const ChartRepository &) = delete;

  bool EnsureReady();
  std::optional<Session> OpenSession(ScoreRepository *scores = nullptr);
  [[nodiscard]] const std::filesystem::path &DatabasePath() const;
  [[nodiscard]] std::uint64_t GetLibraryRevision() const;
  [[nodiscard]] ChartLibraryChanges GetLibraryChangesSince(std::uint64_t revision) const;
  void NotifyStorageSourceRefresh(const std::vector<std::filesystem::path> &roots);
  static std::filesystem::path DefaultBmsFolderPath();
  static bool IsDefaultBmsFolderPath(const std::filesystem::path &path);

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
